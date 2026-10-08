/*
 * QA-LEVEL: L0
 * QA-WHAT:  방 조건(room:) 계산 — 토큰 파싱·BSSID 정규화·스캔 만들기·중앙값·거리·3상태
 * QA-NEEDS: 빌드만 (동글·마운트 없음)
 * QA-RUN:   make test-c
 * QA-COVERS: D20
 *
 * 같은 표를 파이썬판(src/room_match.py, tests/test_room_match.py)에서도 쓴다 — 바꾸면 둘 다 맞춘다.
 * BSSID 는 첫 바이트가 0x00 인 값을 쓴다(0xAA 같은 값은 로컬 관리 비트가 켜져 있어 빠진다).
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "room_match.h"

/* 부동소수 비교 — 거리는 평균이라 소수가 나온다 */
static int near(double a, double b)
{
    double d = a - b;
    return d < 1e-6 && d > -1e-6;
}

#define AP1 "001122334401"
#define AP2 "001122334402"
#define AP3 "001122334403"
#define APX "0011223344ff"   /* 지문에 없는 AP */

/* 지문: AP1 -50, AP2 -60, AP3 -70, 보통(10/14) */
static const char *FP_TOKEN = "room:연구실~보통~" AP1 "=-50;" AP2 "=-60;" AP3 "=-70";

static RoomScan scan_of(int count, const char *const *bssids, const double *dbms)
{
    RoomScan s;
    memset(&s, 0, sizeof(s));
    for (int i = 0; i < count; i++) {
        snprintf(s.aps[i].bssid, sizeof(s.aps[i].bssid), "%s", bssids[i]);
        s.aps[i].dbm = dbms[i];
    }
    s.ap_count = count;
    return s;
}

static void test_bssid_helpers(void)
{
    char out[13];
    assert(room_bssid_normalize("00:11:22:33:44:01", out) && strcmp(out, AP1) == 0);
    assert(room_bssid_normalize("00112233440A", out) && strcmp(out, "00112233440a") == 0);
    assert(!room_bssid_normalize("00:11:22:33:44", out));        /* 짧다 */
    assert(!room_bssid_normalize("0011223344zz", out));          /* 16진수 아님 */
    assert(!room_bssid_normalize("00112233440102", out));        /* 길다 */

    assert(!room_bssid_is_locally_administered(AP1));
    assert(room_bssid_is_locally_administered("zz1122334401"));   /* 형식이 이상하면 1(세지 않는다) */
    assert(room_bssid_is_locally_administered("1e39292155d3"));   /* 0x1e — 로컬 관리 */
    assert(room_bssid_is_locally_administered("aabbccddeeff"));   /* 0xaa — 로컬 관리 */
}

static void test_range_and_name(void)
{
    double t_in, t_out;
    room_range_thresholds(room_range_from_name("좁게"), &t_in, &t_out);
    assert(near(t_in, 8) && near(t_out, 12));
    room_range_thresholds(room_range_from_name("보통"), &t_in, &t_out);
    assert(near(t_in, 10) && near(t_out, 14));
    room_range_thresholds(room_range_from_name("넓게"), &t_in, &t_out);
    assert(near(t_in, 12) && near(t_out, 16));
    assert(room_range_from_name("normal") == ROOM_RANGE_NORMAL);
    assert(room_range_from_name("크게") == -1);

    assert(room_name_is_valid("연구실"));
    assert(!room_name_is_valid(""));
    assert(!room_name_is_valid("a:b"));
    assert(!room_name_is_valid("a,b"));
    assert(!room_name_is_valid("a~b"));
    assert(!room_name_is_valid("a\tb"));
    assert(room_name_is_valid("0123456789012345678901234567890"));     /* 31바이트 */
    assert(!room_name_is_valid("01234567890123456789012345678901"));   /* 32바이트 */
}

static void test_parse_token(void)
{
    RoomFingerprint fp;
    assert(room_parse_token(FP_TOKEN, &fp));
    assert(strcmp(fp.name, "연구실") == 0);
    assert(fp.range == ROOM_RANGE_NORMAL && near(fp.t_in, 10) && near(fp.t_out, 14));
    assert(fp.ap_count == 3 && strcmp(fp.aps[2].bssid, AP3) == 0 && near(fp.aps[2].dbm, -70));

    /* 콜론 형식·대문자도 받는다 */
    assert(room_parse_token("room:a~넓게~00:11:22:33:44:0A=-55", &fp));
    assert(strcmp(fp.aps[0].bssid, "00112233440a") == 0 && near(fp.t_in, 12));

    /* 로컬 관리 MAC 은 조용히 뺀다. 그것만 있으면 잘못된 토큰 */
    assert(room_parse_token("room:a~보통~1e39292155d3=-40;" AP1 "=-50", &fp) && fp.ap_count == 1);
    assert(!room_parse_token("room:a~보통~1e39292155d3=-40", &fp));

    /* 잘못된 토큰들 */
    assert(!room_parse_token("gw:00:11:22:33:44:55", &fp));            /* 접두어 아님 */
    assert(!room_parse_token("room:a~보통", &fp));                      /* 부분이 둘 */
    assert(!room_parse_token("room:a~보통~" AP1 "=-50~x", &fp));        /* 부분이 넷 */
    assert(!room_parse_token("room:~보통~" AP1 "=-50", &fp));           /* 이름 없음 */
    assert(!room_parse_token("room:a~크게~" AP1 "=-50", &fp));          /* 범위 */
    assert(!room_parse_token("room:a~보통~", &fp));                     /* AP 없음 */
    assert(!room_parse_token("room:a~보통~" AP1, &fp));                 /* = 없음 */
    assert(!room_parse_token("room:a~보통~" AP1 "=0", &fp));            /* dBm 범위 */
    assert(!room_parse_token("room:a~보통~" AP1 "=-101", &fp));
    assert(!room_parse_token("room:a~보통~" AP1 "=-5x", &fp));
    assert(!room_parse_token("room:a~보통~zz1122334401=-50", &fp));     /* BSSID */
    assert(!room_parse_token("room:a~보통~" AP1 "=-50;" AP1 "=-52", &fp));   /* 같은 BSSID 두 번 */
    assert(!room_parse_token("room:a~보통~" AP1 "=-50 ", &fp));         /* 세기 뒤 공백 */
    assert(!room_parse_token("room:a~NORMAL~" AP1 "=-50", &fp));        /* 범위는 대소문자 구분 */
}

static void test_scan_from_context(void)
{
    Context context;
    memset(&context, 0, sizeof(context));
    const char *bssids[] = { "00:11:22:33:44:01", "1e:39:29:21:55:d3", "00:11:22:33:44:02", "00:11:22:33:44:03" };
    const int signals[] = { -50, -45, -60, -85 };
    for (int i = 0; i < 4; i++) {
        snprintf(context.Wifis[i].bssid, sizeof(context.Wifis[i].bssid), "%s", bssids[i]);
        context.Wifis[i].signal = signals[i];
    }
    RoomScan s;
    room_scan_from_context(&context, &s);
    /* 로컬 관리 MAC(1e:…)과 하한 미만(-85)은 빠진다 */
    assert(s.ap_count == 2);
    assert(strcmp(s.aps[0].bssid, AP1) == 0 && near(s.aps[0].dbm, -50));
    assert(strcmp(s.aps[1].bssid, AP2) == 0 && near(s.aps[1].dbm, -60));

    room_scan_from_context(NULL, &s);
    assert(s.ap_count == 0);
}

static void test_median(void)
{
    const char *b0[] = { AP1, AP2 };          const double d0[] = { -50, -60 };
    const char *b1[] = { AP1, AP3 };          const double d1[] = { -54, -70 };
    const char *b2[] = { AP1, AP2 };          const double d2[] = { -52, -62 };
    RoomScan scans[3] = { scan_of(2, b0, d0), scan_of(2, b1, d1), scan_of(2, b2, d2) };
    RoomScan m;

    /* 3회: AP1 중앙값(-50,-54,-52)=-52, AP2 두 번(-60,-62) → -61, AP3 한 번 → 버림 */
    room_scan_median(scans, 3, &m);
    assert(m.ap_count == 2);
    assert(strcmp(m.aps[0].bssid, AP1) == 0 && near(m.aps[0].dbm, -52));
    assert(strcmp(m.aps[1].bssid, AP2) == 0 && near(m.aps[1].dbm, -61));

    /* 2회: 둘 다 보인 AP1 만 — (-50,-54) 평균 -52 */
    room_scan_median(scans, 2, &m);
    assert(m.ap_count == 1 && near(m.aps[0].dbm, -52));

    /* 1회: 그대로 */
    room_scan_median(scans, 1, &m);
    assert(m.ap_count == 2 && near(m.aps[1].dbm, -60));

    /* 0회: 비어 있음 */
    room_scan_median(scans, 0, &m);
    assert(m.ap_count == 0);
}

static void test_distance_and_state(void)
{
    RoomFingerprint fp;
    assert(room_parse_token(FP_TOKEN, &fp));

    /* 똑같으면 0 */
    const char *same_b[] = { AP1, AP2, AP3 }; const double same_d[] = { -50, -60, -70 };
    RoomScan same = scan_of(3, same_b, same_d);
    assert(near(room_distance(&fp, &same), 0));

    /* AP1 -54(차이 4), AP2 -60(0), AP3 안 보임(|-95-(-70)|=25) → 29/3 */
    const char *v2_b[] = { AP1, AP2 }; const double v2_d[] = { -54, -60 };
    RoomScan v2 = scan_of(2, v2_b, v2_d);
    assert(near(room_distance(&fp, &v2), 29.0 / 3.0));

    /* + 지문에 없는 AP 가 -60 으로 셈(|-60-(-95)|=35 → 30) → (4+0+25+30)/4 = 14.75 */
    const char *v3_b[] = { AP1, AP2, APX }; const double v3_d[] = { -54, -60, -60 };
    RoomScan v3 = scan_of(3, v3_b, v3_d);
    assert(near(room_distance(&fp, &v3), 14.75));

    /* 지문에 없는 AP 가 약하면(-78 < -75) 안 센다 → 29/3 */
    const char *v4_b[] = { AP1, AP2, APX }; const double v4_d[] = { -54, -60, -78 };
    RoomScan v4 = scan_of(3, v4_b, v4_d);
    assert(near(room_distance(&fp, &v4), 29.0 / 3.0));

    /* 아무것도 안 보이면 지문 AP 셋 다 차이: 30(cap)·30(cap)·25 → 85/3 */
    RoomScan empty;
    memset(&empty, 0, sizeof(empty));
    assert(near(room_distance(&fp, &empty), 85.0 / 3.0));

    /* 3상태 — 보통(10/14) */
    assert(room_next_inside(0, 29.0 / 3.0, &fp) == 1);   /* ≤10 → 안 */
    assert(room_next_inside(1, 14.75, &fp) == 0);        /* ≥14 → 밖 */
    assert(room_next_inside(1, 12.0, &fp) == 1);         /* 사이 → 직전(안) 유지 */
    assert(room_next_inside(0, 12.0, &fp) == 0);         /* 사이 → 직전(밖) 유지 */
    assert(room_next_inside(0, 10.0, &fp) == 1);         /* 경계 = 안 */
    assert(room_next_inside(1, 14.0, &fp) == 0);         /* 경계 = 밖 */
}

int main(void)
{
    test_bssid_helpers();
    test_range_and_name();
    test_parse_token();
    test_scan_from_context();
    test_median();
    test_distance_and_state();
    puts("PASS: room match tests");
    return 0;
}
