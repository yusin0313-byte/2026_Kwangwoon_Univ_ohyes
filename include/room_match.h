#ifndef CAAFS_ROOM_MATCH_H
#define CAAFS_ROOM_MATCH_H

/*
 * 방 조건(room:)의 계산 — 순수 함수만 둔다(파일·공유 메모리·상태 없음).
 *
 *   정책 network 칸의 토큰
 *     room:<이름>~<범위>~<BSSID12자리>=<dBm>;<BSSID>=<dBm>;...
 *     예) room:연구실~보통~88366c45d3d8=-17;5886941590a8=-50
 *
 *   거리 = 지문과 지금 스캔의 AP 별 세기 차이 평균(절댓값, 30 에서 자름, 없는 쪽은 -90)
 *   판정 = 거리 ≤ T_in 안 / ≥ T_out 밖 / 사이는 직전 상태 유지
 *
 * 상태(직전 안/밖)와 최근 스캔 이력은 데몬(fuse_passthrough.c)이 들고 있다.
 * 같은 계산이 src/room_match.py 에 있다 — 바꾸면 둘 다 맞춘다.
 * 설계와 측정 근거: plans/PLAN_wifi_방등록_2026-09-30.md
 */

#include "caafs_struct.h"

#define ROOM_TOKEN_PREFIX     "room:"
#define ROOM_NAME_MAX         32       /* UTF-8 31바이트 + '\0' (한글 약 10자) */
#define ROOM_MAX_APS          16       /* 지문 AP 수 상한 = 공유 메모리 WiFi 칸 수 */
#define ROOM_HISTORY          3        /* 중앙값을 낼 최근 스캔 수 */

#define ROOM_MISSING_DBM      (-90)    /* 한쪽에서 안 잡힌 AP 의 세기로 칠 값.
                                          감지기 하한(-80) 근처 AP 가 스캔마다 들락거려 -95 면 거리가 크게 튄다(2026-10-14 집 측정) */
#define ROOM_DIFF_CAP         30.0     /* AP 하나의 차이 상한 — 한 AP 가 거리를 독차지하지 않게 */
#define ROOM_NEW_AP_DBM       (-75)    /* 지문에 없어도 이보다 세게 보이면 거리에 넣는다 */
#define ROOM_FLOOR_DBM        (-80)    /* 이보다 약한 AP 는 쓰지 않는다(WIFI_SIGNAL_FLOOR 와 같음) */

/* 범위 — 등록 때 고른다. 측정 근거는 계획서 "범위" 절 */
enum RoomRange {
    ROOM_RANGE_NARROW = 0,   /* 좁게 8 / 12 */
    ROOM_RANGE_NORMAL = 1,   /* 보통 10 / 14 (기본) */
    ROOM_RANGE_WIDE   = 2    /* 넓게 12 / 16 */
};

typedef struct {
    char   bssid[13];        /* 콜론 없는 소문자 12자리 */
    double dbm;              /* 중앙값이 -51.5 처럼 소수가 될 수 있어 double — 정수 나눗셈은
                                C(0 쪽)와 파이썬(-∞ 쪽)의 반올림이 달라 두 판정이 어긋난다 */
} RoomAp;

/* 지문 — 정책 토큰 하나를 풀어 놓은 것 */
typedef struct {
    char   name[ROOM_NAME_MAX];
    int    range;            /* enum RoomRange */
    double t_in;             /* 이하면 "안" 으로 바꾼다 */
    double t_out;            /* 이상이면 "밖" 으로 바꾼다 */
    int    ap_count;
    RoomAp aps[ROOM_MAX_APS];
} RoomFingerprint;

/* 스캔 한 번(또는 중앙값으로 합친 결과) */
typedef struct {
    int    ap_count;
    RoomAp aps[WIFI_SCAN_MAX];
} RoomScan;

/* "aa:bb:cc:dd:ee:ff" 또는 "aabbccddeeff" → 소문자 12자리. 형식이 틀리면 0 */
int room_bssid_normalize(const char *in, char out[13]);

/* 첫 바이트의 로컬 관리 비트(0x02). 휴대폰 핫스팟·가전·가상 BSSID — 방 판정에 쓰지 않는다 */
int room_bssid_is_locally_administered(const char *bssid12);

/* 범위 이름("좁게"/"보통"/"넓게") → enum. 모르면 -1 */
int room_range_from_name(const char *name);

/* 범위 → T_in / T_out */
void room_range_thresholds(int range, double *t_in, double *t_out);

/* 방 이름 검사 — 비어 있지 않고 31바이트 이하, 구분자(, | : ~ ; =)와 탭·줄바꿈이 없어야 한다 */
int room_name_is_valid(const char *name);

/* "room:..." 토큰 하나를 지문으로 푼다. 형식이 틀리면 0(그 정책 줄은 잘못된 조건으로 무시된다) */
int room_parse_token(const char *token, RoomFingerprint *out);

/* 공유 메모리 문맥의 주변 WiFi → 스캔(로컬 관리 MAC·하한 미만 제외) */
void room_scan_from_context(const Context *context, RoomScan *out);

/* 최근 스캔 n(1~ROOM_HISTORY)개 → AP 별 중앙값. n>=2 면 2회 이상 보인 AP 만 남긴다 */
void room_scan_median(const RoomScan *scans, int n, RoomScan *out);

/* 지문과 지금 스캔의 거리 */
double room_distance(const RoomFingerprint *fp, const RoomScan *now);

/* 3상태 판정 — 거리 ≤ T_in 이면 1(안), ≥ T_out 이면 0(밖), 사이면 직전 값 그대로 */
int room_next_inside(int prev_inside, double distance, const RoomFingerprint *fp);

#endif
