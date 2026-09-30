#define _POSIX_C_SOURCE 200809L

#include "policy_eval.h"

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

static int wifi_matches(const char *list, const Context *context)
{
    const char *values = NULL;
    if (!parse_context_condition(list, &values)) return 0;
    if (values == NULL) return 1;
    if (!context) return 0;
    int matched = 0;
    for (int i = 0; i < WIFI_CONTEXT_NEEDED; i++) {
        if (context->Wifis[i].signal == 0) break;
        if (value_in_csv(values, context->Wifis[i].bssid)) {
            matched = 1;
            break;
        }
    }
    return matched;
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

static int network_matches(const char *list, const Context *context)
{
    const char *values = NULL;
    if (!parse_context_condition(list, &values)) return 0;
    if (values == NULL) return 1;
    if (!context) return 0;

    char value[256];
    int matched = 0;
    if (context->GW.gw_mac[0] != '\0') {
        snprintf(value, sizeof(value), "gw:%s", context->GW.gw_mac);
        if (value_in_csv(values, value)) matched = 1;
    }
    if (context->GW.subnet[0] != '\0') {
        snprintf(value, sizeof(value), "subnet:%s", context->GW.subnet);
        if (value_in_csv(values, value)) matched = 1;
    }
    snprintf(value, sizeof(value), "vpn:%s", context->GW.tun0 ? "on" : "off");
    if (value_in_csv(values, value)) matched = 1;
    if (context->connected_Wifi.bssid[0] != '\0') {
        snprintf(value, sizeof(value), "connected_wifi:%s",
                 context->connected_Wifi.bssid);
        if (value_in_csv(values, value)) matched = 1;
    }
    /* 연결된 BT 는 주변 스캔(bt 필드)과 따로 본다. rssi 가 아니라 MAC 이 비었는지로
       목록의 끝을 판단한다 — 연결된 기기는 rssi 가 0 으로 올라올 수 있다. */
    for (int i = 0; i < MAX_CONNECTED_BT; i++) {
        if (context->connected_bt[i].mac[0] == '\0') break;
        snprintf(value, sizeof(value), "connected_bt:%s",
                 context->connected_bt[i].mac);
        if (value_in_csv(values, value)) matched = 1;
    }
    return matched;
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

    if (!action || !context_condition_is_valid(wifi) || !context_condition_is_valid(bt) ||
        !context_condition_is_valid(process) || !context_condition_is_valid(network) ||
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
