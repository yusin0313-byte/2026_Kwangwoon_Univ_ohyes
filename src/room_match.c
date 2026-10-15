/*
 * 방 조건(room:) 계산 — 순수 함수. 설명은 include/room_match.h 머리 주석.
 * 같은 계산이 src/room_match.py 에 있다 — 바꾸면 둘 다 맞춘다.
 */
#define _POSIX_C_SOURCE 200809L   /* strtok_r — policy_eval.c 와 같은 값(Makefile 의 -D 와 같아 경고 없음) */

#include "room_match.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int room_bssid_normalize(const char *in, char out[13])
{
    if (in == NULL) return 0;
    int n = 0;
    for (const char *p = in; *p; p++) {
        if (*p == ':') continue;                  /* "aa:bb:…" 도 받는다 */
        if (!isxdigit((unsigned char)*p)) return 0;
        if (n >= 12) return 0;
        out[n++] = (char)tolower((unsigned char)*p);
    }
    if (n != 12) return 0;
    out[12] = '\0';
    return 1;
}

int room_bssid_is_locally_administered(const char *bssid12)
{
    if (bssid12 == NULL || !isxdigit((unsigned char)bssid12[0]) ||
        !isxdigit((unsigned char)bssid12[1])) {
        return 1;                                 /* 이상한 값은 세지 않는다(안전 쪽) */
    }
    char byte_text[3] = { bssid12[0], bssid12[1], '\0' };
    return (strtol(byte_text, NULL, 16) & 0x02) != 0;
}

int room_range_from_name(const char *name)
{
    if (name == NULL) return -1;
    /* 정책에는 한글로 저장한다. 영문도 받아 둔다(손으로 쓰는 경우) */
    if (strcmp(name, "좁게") == 0 || strcmp(name, "narrow") == 0) return ROOM_RANGE_NARROW;
    if (strcmp(name, "보통") == 0 || strcmp(name, "normal") == 0) return ROOM_RANGE_NORMAL;
    if (strcmp(name, "넓게") == 0 || strcmp(name, "wide") == 0)   return ROOM_RANGE_WIDE;
    return -1;
}

void room_range_thresholds(int range, double *t_in, double *t_out)
{
    /* 2026-09-30 연구실·집 측정 — 보통(10/14)이면 연구실 방 안 ≤7.6·밖 ≥17.1,
       집 방 안 ≤8.9·몸 가림 9.9~12.7(사이 구간 → 직전 유지)·밖 ≥14.3 이 모두 맞는다 */
    switch (range) {
    case ROOM_RANGE_NARROW: *t_in = 8.0;  *t_out = 12.0; break;
    case ROOM_RANGE_WIDE:   *t_in = 12.0; *t_out = 16.0; break;
    default:                *t_in = 10.0; *t_out = 14.0; break;
    }
}

int room_name_is_valid(const char *name)
{
    if (name == NULL || name[0] == '\0') return 0;
    size_t len = strlen(name);
    if (len >= ROOM_NAME_MAX) return 0;
    /* 정책 구분자(, |), 토큰 구분자(: ~ ; =), 탭·줄바꿈 금지 */
    return strpbrk(name, ",|:~;=\t\r\n") == NULL;
}

/* "hex=dbm" 하나를 푼다 */
static int parse_ap(char *item, RoomAp *out)
{
    char *eq = strchr(item, '=');
    if (eq == NULL) return 0;
    *eq = '\0';
    if (!room_bssid_normalize(item, out->bssid)) return 0;

    char *end = NULL;
    long dbm = strtol(eq + 1, &end, 10);
    if (end == eq + 1 || *end != '\0' || dbm < -100 || dbm > -1) return 0;
    out->dbm = (double)dbm;
    return 1;
}

int room_parse_token(const char *token, RoomFingerprint *out)
{
    if (token == NULL || out == NULL) return 0;
    if (strncmp(token, ROOM_TOKEN_PREFIX, strlen(ROOM_TOKEN_PREFIX)) != 0) return 0;

    char buf[1024];
    int written = snprintf(buf, sizeof(buf), "%s", token + strlen(ROOM_TOKEN_PREFIX));
    if (written < 0 || (size_t)written >= sizeof(buf)) return 0;   /* 너무 길다 */

    /* 이름 ~ 범위 ~ AP목록 — 정확히 세 부분 */
    char *first = strchr(buf, '~');
    if (first == NULL) return 0;
    char *second = strchr(first + 1, '~');
    if (second == NULL || strchr(second + 1, '~') != NULL) return 0;
    *first = '\0';
    *second = '\0';

    memset(out, 0, sizeof(*out));
    if (!room_name_is_valid(buf)) return 0;
    /* 길이는 위에서 31바이트 이하로 확인했다. "%.31s" 로 적어야 컴파일러도 잘림이 없음을 안다
       (-Werror=format-truncation) */
    snprintf(out->name, sizeof(out->name), "%.31s", buf);

    out->range = room_range_from_name(first + 1);
    if (out->range < 0) return 0;
    room_range_thresholds(out->range, &out->t_in, &out->t_out);

    char *saveptr = NULL;
    for (char *item = strtok_r(second + 1, ";", &saveptr);
         item != NULL;
         item = strtok_r(NULL, ";", &saveptr)) {
        RoomAp ap;
        if (!parse_ap(item, &ap)) return 0;
        /* 로컬 관리 MAC 은 지문에 넣지 않는다 — 들어 있으면 조용히 뺀다 */
        if (room_bssid_is_locally_administered(ap.bssid)) continue;
        /* 같은 BSSID 가 두 번이면 잘못된 토큰 — 두 번 세면 거리가 달라진다(파이썬판과 같은 규칙) */
        for (int i = 0; i < out->ap_count; i++) {
            if (strcmp(out->aps[i].bssid, ap.bssid) == 0) return 0;
        }
        if (out->ap_count >= ROOM_MAX_APS) return 0;
        out->aps[out->ap_count++] = ap;
    }
    return out->ap_count > 0;
}

void room_scan_from_context(const Context *context, RoomScan *out)
{
    memset(out, 0, sizeof(*out));
    if (context == NULL) return;
    for (int i = 0; i < WIFI_CONTEXT_NEEDED; i++) {
        if (context->Wifis[i].signal == 0) break;     /* 빈 항목이 목록 끝 */
        RoomAp ap;
        if (!room_bssid_normalize(context->Wifis[i].bssid, ap.bssid)) continue;
        if (room_bssid_is_locally_administered(ap.bssid)) continue;
        if (context->Wifis[i].signal < ROOM_FLOOR_DBM) continue;
        ap.dbm = (double)context->Wifis[i].signal;
        out->aps[out->ap_count++] = ap;
    }
}

static int find_ap(const RoomScan *scan, const char *bssid)
{
    for (int i = 0; i < scan->ap_count; i++) {
        if (strcmp(scan->aps[i].bssid, bssid) == 0) return i;
    }
    return -1;
}

static int compare_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

void room_scan_median(const RoomScan *scans, int n, RoomScan *out)
{
    memset(out, 0, sizeof(*out));
    if (scans == NULL || n <= 0) return;
    if (n > ROOM_HISTORY) n = ROOM_HISTORY;
    int need = (n >= 2) ? 2 : 1;   /* 한 번 튀어 나온 AP 는 버린다 */

    for (int s = 0; s < n; s++) {
        for (int a = 0; a < scans[s].ap_count; a++) {
            const char *bssid = scans[s].aps[a].bssid;
            if (find_ap(out, bssid) >= 0) continue;   /* 이미 처리한 AP */

            double values[ROOM_HISTORY];
            int count = 0;
            for (int t = 0; t < n; t++) {
                int idx = find_ap(&scans[t], bssid);
                if (idx >= 0) values[count++] = scans[t].aps[idx].dbm;
            }
            if (count < need || out->ap_count >= WIFI_SCAN_MAX) continue;

            qsort(values, (size_t)count, sizeof(double), compare_double);
            double median = (count % 2 == 1)
                                ? values[count / 2]
                                : (values[count / 2 - 1] + values[count / 2]) / 2.0;
            /* bssid 는 RoomAp.bssid(13바이트, 끝 '\0' 포함)를 가리킨다 — 통째로 복사 */
            memcpy(out->aps[out->ap_count].bssid, bssid, sizeof(out->aps[0].bssid));
            out->aps[out->ap_count].dbm = median;
            out->ap_count++;
        }
    }
}

static double capped_diff(double a, double b)
{
    double d = (a > b) ? a - b : b - a;   /* fabs 대신 — -lm 링크 없이 */
    return d > ROOM_DIFF_CAP ? ROOM_DIFF_CAP : d;
}

double room_distance(const RoomFingerprint *fp, const RoomScan *now)
{
    if (fp == NULL || fp->ap_count == 0) return ROOM_DIFF_CAP;
    double total = 0.0;
    int keys = 0;

    /* 지문의 AP — 지금 안 보이면 ROOM_MISSING_DBM(-90) 으로 친다 */
    for (int i = 0; i < fp->ap_count; i++) {
        int idx = (now != NULL) ? find_ap(now, fp->aps[i].bssid) : -1;
        double current = (idx >= 0) ? now->aps[idx].dbm : (double)ROOM_MISSING_DBM;
        total += capped_diff(current, fp->aps[i].dbm);
        keys++;
    }

    /* 지문에 없는데 지금 세게(-75 이상) 보이는 AP — 방 밖에서만 보이는 AP 가 증거가 된다 */
    if (now != NULL) {
        for (int i = 0; i < now->ap_count; i++) {
            if (now->aps[i].dbm < ROOM_NEW_AP_DBM) continue;
            int known = 0;
            for (int j = 0; j < fp->ap_count; j++) {
                if (strcmp(fp->aps[j].bssid, now->aps[i].bssid) == 0) {
                    known = 1;
                    break;
                }
            }
            if (known) continue;
            total += capped_diff(now->aps[i].dbm, (double)ROOM_MISSING_DBM);
            keys++;
        }
    }
    return total / keys;
}

int room_next_inside(int prev_inside, double distance, const RoomFingerprint *fp)
{
    if (distance <= fp->t_in) return 1;
    if (distance >= fp->t_out) return 0;
    return prev_inside ? 1 : 0;      /* 사이 구간 — 문 근처에서 깜빡이지 않게 직전 유지 */
}
