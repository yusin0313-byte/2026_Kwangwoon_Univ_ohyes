#define _POSIX_C_SOURCE 200809L

#include "policy_eval.h"
#include "room_match.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

static int is_no_condition(const char *value)
{
    return value == NULL || value[0] == '\0' ||
           ((value[0] == 'X' || value[0] == 'x') && value[1] == '\0');
}

static int equals_ignore_case(const char *left, const char *right)
{
    if (!left || !right) return 0;
    while (*left && *right) {
        if (tolower((unsigned char)*left) != tolower((unsigned char)*right)) return 0;
        left++;
        right++;
    }
    return *left == '\0' && *right == '\0';
}

static char *trim_spaces(char *value)
{
    while (*value == ' ' || *value == '\t' || *value == '\n' || *value == '\r') {
        value++;
    }

    char *end = value + strlen(value);
    while (end > value && (end[-1] == ' ' || end[-1] == '\t' ||
                           end[-1] == '\n' || end[-1] == '\r')) {
        end--;
    }
    *end = '\0';
    return value;
}

static int value_in_csv(const char *csv, const char *value)
{
    if (is_no_condition(csv) || value == NULL || value[0] == '\0') {
        return 0;
    }

    char list_buf[4096];
    snprintf(list_buf, sizeof(list_buf), "%s", csv);

    char *saveptr = NULL;
    for (char *token = strtok_r(list_buf, ",", &saveptr);
         token != NULL;
         token = strtok_r(NULL, ",", &saveptr)) {
        if (strcmp(trim_spaces(token), value) == 0) {
            return 1;
        }
    }
    return 0;
}
static int parse_time_token(const char *token, int *out_minutes)
{
    size_t length = strlen(token);
    int hour = 0, minute = 0;

    /* 분을 안 적은 옛 값(H / HH)은 00분으로 읽는다 — 시작·끝이 같은 규칙이다. */
    if ((length == 1 || length == 2) && strspn(token, "0123456789") == length) {
        hour = atoi(token);
        if (hour < 0 || hour > 23) return 0;
        *out_minutes = hour * 60;
        return 1;
    }

    /* H:MM / HH:MM — 분은 1분 단위로 0~59 를 모두 받는다. */
    const char *colon = strchr(token, ':');
    if (colon == NULL) return 0;

    size_t hour_length = (size_t)(colon - token);
    if (hour_length < 1 || hour_length > 2) return 0;
    if (strspn(token, "0123456789") != hour_length) return 0;   /* 시 자리가 전부 숫자인가 */
    if (strlen(colon + 1) != 2 || strspn(colon + 1, "0123456789") != 2) return 0;

    hour = atoi(token);                       /* atoi 는 콜론에서 멈춘다 */
    minute = atoi(colon + 1);
    if (hour > 23 || minute > 59) return 0;
    *out_minutes = hour * 60 + minute;
    return 1;
}

/* Context fields support only a positive CSV (A,B). */
static int parse_context_condition(const char *raw, const char **values)
{
    *values = NULL;
    if (is_no_condition(raw)) return 1;

    char validation_buf[4096];
    snprintf(validation_buf, sizeof(validation_buf), "%s", raw);
    char *value = trim_spaces(validation_buf);
    if (is_no_condition(value)) return 1;
    char *item = validation_buf;
    while (1) {
        char *comma = strchr(item, ',');
        if (comma != NULL) *comma = '\0';
        item = trim_spaces(item);
        /* X may only represent the whole field, never a CSV item. */
        if (item[0] == '\0' || strchr(item, '!') != NULL || is_no_condition(item)) {
            return 0;
        }
        if (comma == NULL) break;
        item = comma + 1;
    }
    *values = raw;
    return 1;
}

static int parse_weekday_condition(const char *weekdays,
                                   int *has_weekday_condition, char wanted[8])
{
    *has_weekday_condition = 0;
    memset(wanted, 0, 8);
    if (is_no_condition(weekdays)) return 1;

    char weekdays_buf[128];
    snprintf(weekdays_buf, sizeof(weekdays_buf), "%s", weekdays);
    char *values = trim_spaces(weekdays_buf);
    if (is_no_condition(values)) {
        return 1;
    }

    /* Do not use strtok_r here: it collapses consecutive delimiters and
     * would turn !1,,2 into a valid !1,2 policy. */
    char *token = values;
    while (1) {
        char *comma = strchr(token, ',');
        if (comma != NULL) *comma = '\0';
        int day = 0;
        char extra = '\0';
        token = trim_spaces(token);
        if (token[0] == '\0' || sscanf(token, "%d%c", &day, &extra) != 1 ||
            day < 1 || day > 7) {
            return 0;
        }
        wanted[day] = 1;
        if (comma == NULL) break;
        token = comma + 1;
    }
    *has_weekday_condition = 1;
    return 1;
}

static int schedule_matches_ranges(const char *start_list, const char *end_list,
                                   const char *weekdays, int current_hour,
                                   int current_minute, int iso_weekday)
{
    int has_weekday_condition = 0;
    char wanted_weekdays[8];
    if (!parse_weekday_condition(weekdays, &has_weekday_condition, wanted_weekdays)) {
        return 0;
    }
    if (is_no_condition(start_list)) {
        if (!is_no_condition(end_list)) return 0;
        if (!has_weekday_condition) return 1;
        int schedule_matches = iso_weekday >= 1 && iso_weekday <= 7 && wanted_weekdays[iso_weekday];
        return schedule_matches;
    }
    if (is_no_condition(end_list)) return 0;
    if (current_hour < 0 || current_hour > 23 ||
        current_minute < 0 || current_minute > 59) {
        return 0;
    }

    char start_buf[1024];
    char end_buf[1024];
    snprintf(start_buf, sizeof(start_buf), "%s", start_list);
    snprintf(end_buf, sizeof(end_buf), "%s", end_list);

    char *start_saveptr = NULL;
    char *end_saveptr = NULL;
    char *start_token = strtok_r(start_buf, ",", &start_saveptr);
    char *end_token = strtok_r(end_buf, ",", &end_saveptr);
    int matched_any = 0;

    while (start_token != NULL && end_token != NULL) {
        start_token = trim_spaces(start_token);
        end_token = trim_spaces(end_token);

        int start = 0, end = 0;
        if (!parse_time_token(start_token, &start) ||
            !parse_time_token(end_token, &end)) {
            return 0;
        }
        {
            int now = current_hour * 60 + current_minute;
            int anchored_weekday = iso_weekday;
            int matches = 0;
            if (start <= end) {
                matches = now >= start && now <= end;
            } else if (now >= start) {
                matches = 1;
            } else if (now <= end) {
                matches = 1;
                anchored_weekday = iso_weekday == 1 ? 7 : iso_weekday - 1;
            }
            if (matches && (!has_weekday_condition ||
                            (anchored_weekday >= 1 && anchored_weekday <= 7 &&
                             wanted_weekdays[anchored_weekday]))) {
                matched_any = 1;
            }
        }
        start_token = strtok_r(NULL, ",", &start_saveptr);
        end_token = strtok_r(NULL, ",", &end_saveptr);
    }
    if (start_token != NULL || end_token != NULL) return 0;
    return matched_any;
}

/* Whole-policy mismatch must not turn a malformed stored schedule into an
 * active policy. This validates the schedule structure independently of
 * whether it happens to match the current clock. */
static int schedule_condition_is_valid(const char *start_list, const char *end_list,
                                       const char *weekdays)
{
    int has_weekday_condition = 0;
    char wanted_weekdays[8];
    if (!parse_weekday_condition(weekdays, &has_weekday_condition, wanted_weekdays)) return 0;
    if (is_no_condition(start_list)) return is_no_condition(end_list);
    if (is_no_condition(end_list)) return 0;

    char start_buf[1024];
    char end_buf[1024];
    snprintf(start_buf, sizeof(start_buf), "%s", start_list);
    snprintf(end_buf, sizeof(end_buf), "%s", end_list);
    char *start_saveptr = NULL;
    char *end_saveptr = NULL;
    char *start_token = strtok_r(start_buf, ",", &start_saveptr);
    char *end_token = strtok_r(end_buf, ",", &end_saveptr);
    while (start_token && end_token) {
        int start = 0, end = 0;
        if (!parse_time_token(trim_spaces(start_token), &start) ||
            !parse_time_token(trim_spaces(end_token), &end)) return 0;
        start_token = strtok_r(NULL, ",", &start_saveptr);
        end_token = strtok_r(NULL, ",", &end_saveptr);
    }
    return start_token == NULL && end_token == NULL;
}

/*
 * wifi 필드 첫 항목의 min<K> 토큰.
 *   "min3" → 3 / min 토큰이 아님 → 0 / min 인데 형식이 틀림 → -1
 * K 는 1 ~ WIFI_CONTEXT_NEEDED. 공유 메모리에 그 개수까지만 있어 그 이상은 채울 수 없다.
 */
static int parse_min_token(const char *token)
{
    if (token == NULL || strncmp(token, "min", 3) != 0) return 0;
    const char *digits = token + 3;
    if (*digits == '\0') return -1;
    int k = 0;
    for (const char *p = digits; *p; p++) {
        if (!isdigit((unsigned char)*p)) return -1;
        k = k * 10 + (*p - '0');
        if (k > WIFI_CONTEXT_NEEDED) return -1;
    }
    return k >= 1 ? k : -1;
}

/*
 * BSSID 첫 바이트의 로컬 관리 비트(0x02).
 * 휴대폰 핫스팟·Wi-Fi Direct 프린터·공기청정기, 공유기의 게스트(가상) BSSID 가 대부분 이 비트를 켠다.
 * K-of-N 에서는 이런 AP 를 세지 않는다 — 들고 다닐 수 있거나 같은 기기의 중복이기 때문이다.
 * 형식이 이상한 값도 1 을 돌려 세지 않는다(세지 않는 쪽이 잠기는 쪽 = 안전 방향).
 */
static int bssid_is_locally_administered(const char *bssid)
{
    if (bssid == NULL || !isxdigit((unsigned char)bssid[0]) ||
        !isxdigit((unsigned char)bssid[1])) {
        return 1;
    }
    char byte_text[3] = { bssid[0], bssid[1], '\0' };
    long first = strtol(byte_text, NULL, 16);
    return (first & 0x02) != 0;
}

/* 같은 기기로 보는 키 — BSSID 앞 5바이트 "aa:bb:cc:dd:ee"(14자)가 대소문자 무시로 같으면 같은 AP */
#define WIFI_DEVICE_KEY_LEN 14

static int same_device_key(const char *left, const char *right)
{
    for (int i = 0; i < WIFI_DEVICE_KEY_LEN; i++) {
        if (left[i] == '\0' || right[i] == '\0') return 0;
        if (tolower((unsigned char)left[i]) != tolower((unsigned char)right[i])) return 0;
    }
    return 1;
}

/* 대소문자를 무시하고 CSV 에 값이 있는지 — K-of-N 경로 전용. 옛 OR 경로는 value_in_csv() 그대로 */
static int value_in_csv_nocase(const char *csv, const char *value)
{
    if (csv == NULL || value == NULL || value[0] == '\0') return 0;
    char list_buf[4096];
    snprintf(list_buf, sizeof(list_buf), "%s", csv);
    char *saveptr = NULL;
    for (char *token = strtok_r(list_buf, ",", &saveptr);
         token != NULL;
         token = strtok_r(NULL, ",", &saveptr)) {
        if (equals_ignore_case(trim_spaces(token), value)) return 1;
    }
    return 0;
}

/*
 * wifi 필드 값(CSV)에서 K 를 읽는다.
 *   토큰 없음 → 0 / "min3,aa:.." → 3
 *   잘못됨 → -1 : min 형식 오류, min 토큰이 두 번째 이후에 있음, 토큰만 있고 BSSID 가 없음
 * 잘못된 wifi 필드는 다른 잘못된 조건처럼 줄 전체를 무시한다(모드와 무관하게 ALLOW) —
 * 호출자 context_condition_is_valid() 계열에서 먼저 거른다.
 */
static int wifi_min_k(const char *values)
{
    if (values == NULL) return 0;
    char scan_buf[4096];
    snprintf(scan_buf, sizeof(scan_buf), "%s", values);
    int k = 0;
    int index = 0;
    char *saveptr = NULL;
    for (char *token = strtok_r(scan_buf, ",", &saveptr);
         token != NULL;
         token = strtok_r(NULL, ",", &saveptr), index++) {
        int token_k = parse_min_token(trim_spaces(token));
        if (index == 0) {
            if (token_k < 0) return -1;
            k = token_k;
        } else if (token_k != 0) {
            return -1;   /* min 토큰은 첫 항목에만 올 수 있다 */
        }
    }
    if (k > 0 && index < 2) return -1;   /* 토큰만 있고 BSSID 가 없다 */
    return k;
}

static int wifi_condition_is_valid(const char *list)
{
    const char *values = NULL;
    if (!parse_context_condition(list, &values)) return 0;
    return wifi_min_k(values) >= 0;
}

/*
 * wifi 필드 판정.
 *   토큰 없음  "aa:..,bb:.."       → 스캔 목록에 하나라도 있으면 참 (옛 OR, 그대로)
 *   토큰 있음  "min3,aa:..,bb:.."  → K-of-N
 *       1. 등록 BSSID 중 로컬 관리 MAC 은 세지 않는다
 *       2. 스캔 목록(세기 상위 WIFI_CONTEXT_NEEDED 개, 연결 AP 는 원래 안 봄)에 보이는 것만
 *       3. 앞 5바이트가 같은 BSSID 는 한 대로 센다(같은 AP 의 SSID 별 BSSID)
 *       4. 센 대수 >= K 면 참
 * 같은 규칙이 api_server.py·external_app.py·frontend wifiCondition.js 에 있다 — 바꾸면 넷 다 맞춘다.
 */
static int wifi_matches(const char *list, const Context *context)
{
    const char *values = NULL;
    if (!parse_context_condition(list, &values)) return 0;
    if (values == NULL) return 1;
    if (!context) return 0;

    int k = wifi_min_k(values);
    if (k < 0) return 0;
    const char *registered = values;   /* K-of-N 에서 쓸 등록 목록(min 토큰 뒤) */

    if (k == 0) {
        /* 옛 OR 판정 — 스캔 목록에 등록 BSSID 가 하나라도 있으면 참 */
        for (int i = 0; i < WIFI_CONTEXT_NEEDED; i++) {
            if (context->Wifis[i].signal == 0) break;
            if (value_in_csv(values, context->Wifis[i].bssid)) return 1;
        }
        return 0;
    }

    /* 등록 목록은 min 토큰 뒤부터다 (wifi_min_k 가 BSSID 가 있음을 이미 확인) */
    const char *comma = strchr(registered, ',');
    if (comma == NULL) return 0;
    registered = comma + 1;

    /* 스캔 목록을 돌며 "등록돼 있고 로컬 관리 MAC 이 아닌" AP 를 기기 키 단위로 센다 */
    const char *seen_keys[WIFI_CONTEXT_NEEDED];
    int seen = 0;
    for (int i = 0; i < WIFI_CONTEXT_NEEDED; i++) {
        const char *bssid = context->Wifis[i].bssid;
        if (context->Wifis[i].signal == 0) break;
        if (bssid_is_locally_administered(bssid)) continue;
        if (!value_in_csv_nocase(registered, bssid)) continue;

        int duplicate = 0;
        for (int j = 0; j < seen; j++) {
            if (same_device_key(seen_keys[j], bssid)) {
                duplicate = 1;
                break;
            }
        }
        if (!duplicate) seen_keys[seen++] = bssid;
    }
    return seen >= k;
}

static int bt_matches(const char *list, const Context *context)
{
    const char *values = NULL;
    if (!parse_context_condition(list, &values)) return 0;
    if (values == NULL) return 1;
    if (!context) return 0;
    int matched = 0;
    for (int i = 0; i < MAX_BT_DEVICE; i++) {
        if (context->bt[i].rssi == 0) break;
        if (value_in_csv(values, context->bt[i].mac)) {
            matched = 1;
            break;
        }
    }
    return matched;
}

static int process_matches(const char *list, const Context *context)
{
    const char *values = NULL;
    if (!parse_context_condition(list, &values)) return 0;
    if (values == NULL) return 1;
    if (!context) return 0;
    int count = context->process.count;
    if (count > MAX_PROCESS_CONTEXT) count = MAX_PROCESS_CONTEXT;
    int matched = 0;
    for (int i = 0; i < count; i++) {
        if (value_in_csv(values, context->process.list[i].path)) {
            matched = 1;
            break;
        }
    }
    return matched;
}

/*
 * network 토큰 하나가 지금 문맥에 있는가.
 * 토큰은 "gw:<mac>" / "subnet:<cidr>" / "vpn:on|off" / "connected_wifi:<bssid>" / "connected_bt:<mac>"
 * 이고, 문맥에서 같은 모양의 문자열을 만들어 완전 일치로 비교한다(예전 규칙 그대로).
 */
/*
 * 방 조건 판정 — 데몬이 등록한 함수(3상태)가 있으면 그것, 없으면 상태 없는 기본 판정.
 * 기본 판정: 지금 스캔 한 번과 지문의 거리가 T_in 이하면 안. 사이 구간은 "밖" 으로 본다(직전 상태가 없다).
 */
static policy_room_judge_fn room_judge = NULL;

void policy_set_room_judge(policy_room_judge_fn judge)
{
    room_judge = judge;
}

static int room_token_inside(const char *token, const Context *context)
{
    if (room_judge != NULL) return room_judge(token, context);

    RoomFingerprint fp;
    if (!room_parse_token(token, &fp)) return 0;
    RoomScan now;
    room_scan_from_context(context, &now);
    return room_next_inside(0, room_distance(&fp, &now), &fp);
}

/* network 필드의 room: 토큰 형식 검사 — 틀리면 그 줄은 잘못된 조건(모드와 무관하게 무시) */
static int network_condition_is_valid(const char *list)
{
    const char *values = NULL;
    if (!parse_context_condition(list, &values)) return 0;
    if (values == NULL) return 1;

    char buf[4096];
    snprintf(buf, sizeof(buf), "%s", values);
    char *saveptr = NULL;
    for (char *token = strtok_r(buf, ",", &saveptr);
         token != NULL;
         token = strtok_r(NULL, ",", &saveptr)) {
        token = trim_spaces(token);
        if (strncmp(token, ROOM_TOKEN_PREFIX, strlen(ROOM_TOKEN_PREFIX)) == 0) {
            RoomFingerprint fp;
            if (!room_parse_token(token, &fp)) return 0;
        }
    }
    return 1;
}

static int network_token_present(const char *token, const Context *context)
{
    /* room:<이름>~<범위>~<지문> — 지금 그 방 안인가 */
    if (strncmp(token, ROOM_TOKEN_PREFIX, strlen(ROOM_TOKEN_PREFIX)) == 0) {
        return room_token_inside(token, context);
    }

    char value[256];
    if (context->GW.gw_mac[0] != '\0') {
        snprintf(value, sizeof(value), "gw:%s", context->GW.gw_mac);
        if (strcmp(token, value) == 0) return 1;
    }
    if (context->GW.subnet[0] != '\0') {
        snprintf(value, sizeof(value), "subnet:%s", context->GW.subnet);
        if (strcmp(token, value) == 0) return 1;
    }
    snprintf(value, sizeof(value), "vpn:%s", context->GW.tun0 ? "on" : "off");
    if (strcmp(token, value) == 0) return 1;
    if (context->connected_Wifi.bssid[0] != '\0') {
        snprintf(value, sizeof(value), "connected_wifi:%s",
                 context->connected_Wifi.bssid);
        if (strcmp(token, value) == 0) return 1;
    }
    /* 연결된 BT 는 주변 스캔(bt 필드)과 따로 본다. rssi 가 아니라 MAC 이 비었는지로
       목록의 끝을 판단한다 — 연결된 기기는 rssi 가 0 으로 올라올 수 있다. */
    for (int i = 0; i < MAX_CONNECTED_BT; i++) {
        if (context->connected_bt[i].mac[0] == '\0') break;
        snprintf(value, sizeof(value), "connected_bt:%s",
                 context->connected_bt[i].mac);
        if (strcmp(token, value) == 0) return 1;
    }
    return 0;
}

/*
 * network 필드 판정 — 종류(접두어)가 **다르면 AND, 같으면 OR**.
 *   "gw:aa,vpn:on"   → 그 게이트웨이 이고 VPN 켜짐
 *   "gw:aa,gw:bb"    → 두 게이트웨이 중 하나
 * (2026-09-30 변경 — 전에는 전부 OR 라 "gw:aa,vpn:on" 이 "둘 중 하나" 였다.
 *  같은 규칙이 api_server.py·external_app.py 에 있다 — 바꾸면 셋 다 맞춘다)
 * 종류는 첫 ':' 앞까지. 접두어가 없는 값은 값 전체가 한 종류라, 문맥에 없으면 그 종류가 불일치가 된다.
 */
#define NETWORK_KIND_MAX 16
#define NETWORK_KIND_LEN 32

static int network_matches(const char *list, const Context *context)
{
    const char *values = NULL;
    if (!parse_context_condition(list, &values)) return 0;
    if (values == NULL) return 1;
    if (!context) return 0;

    char kinds[NETWORK_KIND_MAX][NETWORK_KIND_LEN];
    int kind_matched[NETWORK_KIND_MAX] = {0};
    int kind_count = 0;

    char list_buf[4096];
    snprintf(list_buf, sizeof(list_buf), "%s", values);
    char *saveptr = NULL;
    for (char *token = strtok_r(list_buf, ",", &saveptr);
         token != NULL;
         token = strtok_r(NULL, ",", &saveptr)) {
        token = trim_spaces(token);

        /* 종류 = 첫 ':' 앞까지 (없으면 전체) */
        char kind[NETWORK_KIND_LEN];
        const char *colon = strchr(token, ':');
        size_t kind_len = colon ? (size_t)(colon - token) : strlen(token);
        if (kind_len >= sizeof(kind)) kind_len = sizeof(kind) - 1;
        memcpy(kind, token, kind_len);
        kind[kind_len] = '\0';

        int index = -1;
        for (int k = 0; k < kind_count; k++) {
            if (strcmp(kinds[k], kind) == 0) {
                index = k;
                break;
            }
        }
        if (index < 0) {
            if (kind_count >= NETWORK_KIND_MAX) return 0;   /* 종류가 너무 많다 — 불일치(안전 쪽) */
            index = kind_count++;
            snprintf(kinds[index], sizeof(kinds[index]), "%s", kind);
        }
        if (network_token_present(token, context)) kind_matched[index] = 1;
    }

    /* 모든 종류가 하나 이상 맞아야 참 */
    for (int k = 0; k < kind_count; k++) {
        if (!kind_matched[k]) return 0;
    }
    return kind_count > 0;
}

static int device_matches(const char *list, const Context *context)
{
    const char *values = NULL;
    if (!parse_context_condition(list, &values)) return 0;
    if (values == NULL) return 1;
    if (!context) return 0;
    int count = context->Devices.count;
    if (count > DEVICE_MAX) count = DEVICE_MAX;
    int matched = 0;
    for (int i = 0; i < count; i++) {
        const DeviceInfo *device = &context->Devices.list[i];
        char value[512];
        snprintf(value, sizeof(value), "device:%s:%s:%s:%s",
                 device->subsystem, device->model, device->serial, device->name);
        if (value_in_csv(values, value)) {
            matched = 1;
            break;
        }
    }
    return matched;
}

static int context_condition_is_valid(const char *list)
{
    const char *values = NULL;
    return parse_context_condition(list, &values);
}

static int policy_has_configured_condition(const char *start, const char *end,
                                           const char *weekdays, const char *wifi,
                                           const char *bt, const char *process,
                                           const char *network, const char *device)
{
    return !is_no_condition(start) || !is_no_condition(end) ||
           !is_no_condition(weekdays) || !is_no_condition(wifi) ||
           !is_no_condition(bt) || !is_no_condition(process) ||
           !is_no_condition(network) || !is_no_condition(device);
}

static void set_action(char *out_action, size_t size, const char *value)
{
    if (out_action && size > 0) {
        snprintf(out_action, size, "%s", value);
    }
}

#define BT_TIMEOUT_SEC       30
#define WIFI_TIMEOUT_SEC     90
#define PROCESS_TIMEOUT_SEC   5
#define GATEWAY_TIMEOUT_SEC  90
#define DEVICE_TIMEOUT_SEC   30

static int timestamp_expired(time_t now, time_t updated_at,
                             double timeout_sec)
{
    return now == (time_t)-1 ||
           updated_at <= 0 ||
           updated_at > now ||
           difftime(now, updated_at) > timeout_sec;
}

/* 7축의 낡음 여부를 비트로 모은다.
   판정(아래 policy_context_timeout)은 정책이 참조하는 축만 보지만, 이쪽은
   호출자가 "신선도 상태가 바뀌었나" 만 알면 되므로 전부 계산한다.
   임계와 낡음의 정의는 위 timestamp_expired() 를 그대로 쓴다 — 값을 복사하면
   판정과 어긋나고, 그 어긋남은 로그에도 안 남는다. */
unsigned int policy_context_stale_mask(const Context *context, time_t now)
{
    if (context == NULL) {
        return CTX_STALE_ALL;
    }

    unsigned int mask = 0;

    if (timestamp_expired(now, context->wifi_updated_at, WIFI_TIMEOUT_SEC))
        mask |= CTX_STALE_WIFI;
    if (timestamp_expired(now, context->bt_updated_at, BT_TIMEOUT_SEC))
        mask |= CTX_STALE_BT;
    if (timestamp_expired(now, context->process_updated_at, PROCESS_TIMEOUT_SEC))
        mask |= CTX_STALE_PROCESS;
    if (timestamp_expired(now, context->device_updated_at, DEVICE_TIMEOUT_SEC))
        mask |= CTX_STALE_DEVICE;
    if (timestamp_expired(now, context->gateway_updated_at, GATEWAY_TIMEOUT_SEC))
        mask |= CTX_STALE_GATEWAY;
    if (timestamp_expired(now, context->connected_wifi_updated_at, WIFI_TIMEOUT_SEC))
        mask |= CTX_STALE_CONNECTED_WIFI;
    if (timestamp_expired(now, context->connected_bt_updated_at, BT_TIMEOUT_SEC))
        mask |= CTX_STALE_CONNECTED_BT;

    return mask;
}

static int policy_context_timeout(
    const char *wifi, const char *bt, const char *process,
    const char *network, const char *device,
    const Context *context, time_t now)
{
    const char *wifi_values = NULL;
    const char *bt_values = NULL;
    const char *process_values = NULL;
    const char *network_values = NULL;
    const char *device_values = NULL;

    if (!parse_context_condition(wifi, &wifi_values) ||
        !parse_context_condition(bt, &bt_values) ||
        !parse_context_condition(process, &process_values) ||
        !parse_context_condition(network, &network_values) ||
        !parse_context_condition(device, &device_values)) {
        return 1;
    }

    /* 정책에서 실제로 사용하는 문맥만 갱신시간을 검사한다. */
    if (!wifi_values && !bt_values && !process_values &&
        !network_values && !device_values) {
        return 0;
    }
    if (context == NULL) return 1;

    if (wifi_values &&
        timestamp_expired(now, context->wifi_updated_at, WIFI_TIMEOUT_SEC))
        return 1;
    if (bt_values &&
        timestamp_expired(now, context->bt_updated_at, BT_TIMEOUT_SEC))
        return 1;
    if (process_values &&
        timestamp_expired(now, context->process_updated_at, PROCESS_TIMEOUT_SEC))
        return 1;
    if (device_values &&
        timestamp_expired(now, context->device_updated_at, DEVICE_TIMEOUT_SEC))
        return 1;

    if (network_values) {
        char buf[4096];
        snprintf(buf, sizeof(buf), "%s", network_values);
        char *saveptr = NULL;
        for (char *token = strtok_r(buf, ",", &saveptr);
             token != NULL;
             token = strtok_r(NULL, ",", &saveptr)) {
            token = trim_spaces(token);
            if (strncmp(token, "gw:", 3) == 0 ||
                strncmp(token, "subnet:", 7) == 0 ||
                strncmp(token, "vpn:", 4) == 0) {
                if (timestamp_expired(now, context->gateway_updated_at,
                                      GATEWAY_TIMEOUT_SEC))
                    return 1;
            } else if (strncmp(token, "connected_wifi:", 15) == 0) {
                if (timestamp_expired(now, context->connected_wifi_updated_at,
                                      WIFI_TIMEOUT_SEC))
                    return 1;
            } else if (strncmp(token, "connected_bt:", 13) == 0) {
                if (timestamp_expired(now, context->connected_bt_updated_at,
                                      BT_TIMEOUT_SEC))
                    return 1;
            } else if (strncmp(token, ROOM_TOKEN_PREFIX, strlen(ROOM_TOKEN_PREFIX)) == 0) {
                /* 방 판정은 주변 WiFi 스캔으로 한다 — WiFi 감지기가 멎으면 같이 낡는다 */
                if (timestamp_expired(now, context->wifi_updated_at,
                                      WIFI_TIMEOUT_SEC))
                    return 1;
            }
        }
    }
    return 0;
}

int policy_parse_line(const char *policy_line, ParsedPolicyLine *parsed)
{
    if (!policy_line || !parsed) return -1;

    memset(parsed, 0, sizeof(*parsed));
    int written = snprintf(parsed->storage, sizeof(parsed->storage), "%s", policy_line);
    if (written < 0 || (size_t)written >= sizeof(parsed->storage)) return -1;
    char *normalized_policy = trim_spaces(parsed->storage);

    if (normalized_policy != parsed->storage) {
        memmove(parsed->storage, normalized_policy, strlen(normalized_policy) + 1);
    }

    char *saveptr = NULL;
    char *part = strtok_r(parsed->storage, "|", &saveptr);
    while (part != NULL) {
        if (parsed->part_count >= POLICY_SERIALIZED_PARTS_MAX) return -1;
        part = trim_spaces(part);
        parsed->part_offsets[parsed->part_count++] =
            (uint16_t)(part - parsed->storage);
        part = strtok_r(NULL, "|", &saveptr);
    }

    return 0;
}

int policy_eval_parsed_line_at(const ParsedPolicyLine *parsed, int current_hour,
                               int current_minute, int iso_weekday,
                               const Context *context, char *out_action,
                               size_t out_action_size)
{
    if (!parsed) return POLICY_ALLOW;

    const char *parts[POLICY_SERIALIZED_PARTS_MAX] = {0};
    int part_count = parsed->part_count;

    for (int i = 0; i < part_count; i++) {
        parts[i] = parsed->storage + parsed->part_offsets[i];
    }

    const char *mode = "match";
    int format_part_count = part_count;
    if (part_count > 0 && strncmp(parts[part_count - 1], "mode:", 5) == 0) {
        mode = parts[part_count - 1] + 5;
        if (!equals_ignore_case(mode, "match") && !equals_ignore_case(mode, "mismatch")) {
            return POLICY_ALLOW;
        }
        format_part_count--;
    }

    const char *rule_id = format_part_count > 0 ? parts[0] : NULL;
    const char *start = format_part_count > 1 ? parts[1] : NULL;
    const char *end = format_part_count > 2 ? parts[2] : NULL;
    const char *fourth = format_part_count > 3 ? parts[3] : NULL;
    const char *fifth = format_part_count > 4 ? parts[4] : NULL;
    const char *sixth = format_part_count > 5 ? parts[5] : NULL;
    const char *seventh = format_part_count > 6 ? parts[6] : NULL;
    const char *eighth = format_part_count > 7 ? parts[7] : NULL;
    const char *wifi = "X", *bt = "X", *process = "X", *network = "X", *device = "X";
    const char *action = NULL, *option = NULL, *weekdays = "X";

    if (format_part_count >= 9 && rule_id && start && end) {
        wifi = fourth; bt = fifth; process = sixth; network = seventh; device = eighth;
        action = parts[8];
        if (format_part_count >= 10) {
            if (equals_ignore_case(parts[9], "true") ||
                equals_ignore_case(parts[9], "false")) {
                option = parts[9];
                if (format_part_count >= 11) weekdays = parts[10];
            } else {
                weekdays = parts[9];
            }
        }
    } else if (rule_id && start && end && fourth && fifth && sixth && seventh) {
        wifi = fourth; bt = fifth;
        if (eighth || (!equals_ignore_case(seventh, "true") && !equals_ignore_case(seventh, "false"))) {
            process = sixth; action = seventh; option = eighth;
        } else {
            action = sixth; option = seventh;
        }
    } else if (rule_id && start && end && fourth && fifth && sixth) {
        wifi = fourth; bt = fifth; action = sixth;
    } else if (rule_id && start && end && fourth) {
        action = fourth;
    }

    if (!action || !wifi_condition_is_valid(wifi) || !context_condition_is_valid(bt) ||
        !context_condition_is_valid(process) || !network_condition_is_valid(network) ||
        !context_condition_is_valid(device)) {
        return POLICY_ALLOW;
    }
    if (equals_ignore_case(mode, "mismatch") &&
        !schedule_condition_is_valid(start, end, weekdays)) return POLICY_ALLOW;

    /* 조건 비교와 match/mismatch 적용 전에 문맥 갱신시간을 검사한다. */
    time_t now = time(NULL);
    if (policy_context_timeout(wifi, bt, process, network, device, context, now)) {
        set_action(out_action, out_action_size, POLICY_ACTION_CONTEXT_TIMEOUT);
        return POLICY_DENY;
    }

    int all_conditions_match = schedule_matches_ranges(start, end, weekdays, current_hour,
                                                        current_minute, iso_weekday) &&
                               wifi_matches(wifi, context) && bt_matches(bt, context) &&
                               process_matches(process, context) && network_matches(network, context) &&
                               device_matches(device, context);
    int policy_applies = equals_ignore_case(mode, "mismatch")
        ? (policy_has_configured_condition(start, end, weekdays, wifi, bt, process, network, device) &&
           !all_conditions_match)
        : all_conditions_match;
    if (!policy_applies) return POLICY_ALLOW;

    if (strstr(action, "deny") && strstr(action, "hide")) {
        set_action(out_action, out_action_size, "DENY_ACCESS_HIDE");
        return POLICY_DENY_HIDE;
    }
    if (strstr(action, "deny")) {
        int hide = option && equals_ignore_case(option, "true");
        set_action(out_action, out_action_size,
                   hide ? "DENY_ACCESS_HIDE" : "DENY_ACCESS");
        return hide ? POLICY_DENY_HIDE : POLICY_DENY;
    }
    if (strstr(action, "read_only")) {
        set_action(out_action, out_action_size, "READ_ONLY_MODE");
        return POLICY_READ_ONLY;
    }
    if (strstr(action, "auto_run")) {
        set_action(out_action, out_action_size, "AUTO_RUN_ALLOW");
        return POLICY_AUTO_RUN;
    }
    if (strstr(action, "show")) {
        set_action(out_action, out_action_size, "SHOW_ALLOW");
        return POLICY_SHOW;
    }
    if (strstr(action, "hide")) {
        set_action(out_action, out_action_size, "HIDE");
        return POLICY_HIDE;
    }
    return POLICY_ALLOW;
}

int policy_eval_line(const char *policy_line, int current_minute,
                     const Context *context, char *out_action,
                     size_t out_action_size)
{
    /* 테스트용 래퍼다. 하루 기준 분(0~1439)을 받아 파싱 캐시와 같은
       평가 경로로 넘긴다. 요일은 기존 테스트 호환을 위해 1로 고정한다. */
    ParsedPolicyLine parsed;

    if (policy_parse_line(policy_line, &parsed) != 0) {
        return POLICY_ALLOW;
    }

    return policy_eval_parsed_line(&parsed, current_minute, context,
                                   out_action, out_action_size);
}

int policy_eval_parsed_line(const ParsedPolicyLine *parsed, int current_minute,
                            const Context *context, char *out_action,
                            size_t out_action_size)
{
    int hour = current_minute >= 0 ? current_minute / 60 : -1;
    int minute = current_minute >= 0 ? current_minute % 60 : 0;
    return policy_eval_parsed_line_at(parsed, hour, minute, 1, context,
                                      out_action, out_action_size);
}

int policy_eval_line_at(const char *policy_line, int current_hour,
                        int current_minute, int iso_weekday,
                        const Context *context, char *out_action,
                        size_t out_action_size)
{
    ParsedPolicyLine parsed;

    if (policy_parse_line(policy_line, &parsed) != 0) {
        return POLICY_ALLOW;
    }

    return policy_eval_parsed_line_at(&parsed, current_hour, current_minute,
                                      iso_weekday, context, out_action,
                                      out_action_size);
}
