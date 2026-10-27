/*
 * policy_eval_bench.c — 정책 판정 함수 단독 비용(FUSE 없이)
 *
 * QA-LEVEL: L1
 * QA-WHAT:  조건 종류별 정책 한 줄의 파싱(policy_parse_line)과 판정(policy_eval_parsed_line_at)
 *           호출당 ns
 * QA-NEEDS: gcc, gio-2.0 헤더. 빌드는 make -C QA/benchmark
 * QA-RUN:   QA/benchmark/bin/policy_eval_bench --csv out.csv
 *
 * 왜 둘로 나누나:
 *   데몬은 정책 캐시가 켜져 있으면 줄을 한 번 파싱해 두고(캐시 miss 때만 policy_parse_line)
 *   매 접근에는 policy_eval_parsed_line_at 만 부른다. 그래서 "평소 비용" 은 eval,
 *   "정책을 바꾼 직후 첫 접근" 비용은 parse+eval 이다.
 *
 * 왜 batch 로 재나:
 *   호출 하나가 수십~수백 ns 라 clock_gettime 자체 비용(수십 ns)과 비슷하다. 그래서
 *   BATCH 회를 묶어 한 번에 재고 ns/회 로 나눈다. batch 하나가 표본 하나다.
 *
 * 문맥: bench_context.py 와 같은 값(WiFi 16, BT 20, 프로세스 150, 장치 3). 비교는
 *   "조건 목록 × 문맥 목록" 을 훑으므로 문맥이 비면 비용이 과소평가된다.
 *   batch 마다 *_updated_at 을 현재로 다시 찍는다 — 프로세스 축 임계가 5초라,
 *   안 찍으면 도중부터 CONTEXT_TIMEOUT 지름길을 재게 된다.
 *
 * 방 조건(room:)은 데몬의 상태 있는 판정기(최근 3회 중앙값)를 등록하지 않으므로
 *   "지금 스캔 한 번의 거리" 로 판정한다. 데몬보다 약간 가볍게 나올 수 있다.
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "caafs_struct.h"
#include "policy_eval.h"

#define BATCHES 30
#define BATCH   20000

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* bench_context.py 와 같은 문맥 */
static void fill_context(Context *c)
{
    memset(c, 0, sizeof(*c));
    for (int i = 0; i < 16; i++) {
        snprintf(c->Wifis[i].bssid, sizeof(c->Wifis[i].bssid), "aa:bb:cc:00:00:%02x", i);
        c->Wifis[i].signal = -40 - i * 2;
        snprintf(c->Wifis[i].ssid, sizeof(c->Wifis[i].ssid), "QA_AP_%d", i);
    }
    snprintf(c->connected_Wifi.bssid, sizeof(c->connected_Wifi.bssid), "aa:bb:cc:00:00:00");
    c->connected_Wifi.signal = -40;
    for (int i = 0; i < 20; i++) {
        snprintf(c->bt[i].mac, sizeof(c->bt[i].mac), "11:22:33:00:00:%02x", i);
        c->bt[i].rssi = -60;
    }
    snprintf(c->connected_bt[0].mac, sizeof(c->connected_bt[0].mac), "11:22:33:00:00:00");
    c->connected_bt[0].rssi = -60;
    snprintf(c->GW.gw_mac, sizeof(c->GW.gw_mac), "00:11:22:33:44:55");
    snprintf(c->GW.subnet, sizeof(c->GW.subnet), "192.168.10.20");
    for (int i = 0; i < 3; i++) {
        DeviceInfo *d = &c->Devices.list[i];
        snprintf(d->subsystem, sizeof(d->subsystem), "usb");
        snprintf(d->model, sizeof(d->model), "BenchModel%d", i);
        snprintf(d->serial, sizeof(d->serial), "SN%04d", i);
        snprintf(d->name, sizeof(d->name), "benchdev%d", i);
    }
    c->Devices.count = 3;
    for (int i = 0; i < 150; i++) {
        ProcessInfo *p = &c->process.list[i];
        p->pid = 10000 + i;
        snprintf(p->name, sizeof(p->name), "bench_proc_%03d", i);
        snprintf(p->path, sizeof(p->path), "/usr/bin/bench_proc_%03d", i);
    }
    c->process.count = 150;
}

static void touch_context(Context *c)
{
    time_t now = time(NULL);
    c->bt_updated_at = c->connected_bt_updated_at = c->wifi_updated_at =
        c->connected_wifi_updated_at = c->process_updated_at =
        c->gateway_updated_at = c->device_updated_at = now;
}

typedef struct { const char *name; char line[POLICY_SERIALIZED_LINE_MAX]; } Case;

static void build_cases(Case *cases, int *count, int hour, int minute)
{
    char list[2048];
    int n = 0, len;

    /* 지금과 겹치지 않는 시간 구간(2시간 뒤 1분) — 시간 조건만 있는 줄 */
    int s = (hour * 60 + minute + 120) % 1440, e = (s + 1) % 1440;
    cases[n].name = "time_only";
    snprintf(cases[n++].line, POLICY_SERIALIZED_LINE_MAX,
             "t|%02d:%02d|%02d:%02d|X|X|X|X|X|deny|false|mode:match", s / 60, s % 60, e / 60, e % 60);

    /* WiFi 16개(문맥에 없음) — 16 × 16 비교를 다 한다 */
    len = 0;
    for (int i = 0; i < 16; i++)
        len += snprintf(list + len, sizeof(list) - len, "%sde:ad:be:ef:01:%02x", i ? "," : "", i);
    cases[n].name = "wifi16";
    snprintf(cases[n++].line, POLICY_SERIALIZED_LINE_MAX, "w|X|X|%s|X|X|X|X|deny|false|mode:match", list);
    cases[n].name = "wifi16_min3";
    snprintf(cases[n++].line, POLICY_SERIALIZED_LINE_MAX, "w|X|X|min3,%s|X|X|X|X|deny|false|mode:match", list);

    len = 0;
    for (int i = 0; i < 5; i++)
        len += snprintf(list + len, sizeof(list) - len, "%sde:ad:be:ef:02:%02x", i ? "," : "", i);
    cases[n].name = "bt5";
    snprintf(cases[n++].line, POLICY_SERIALIZED_LINE_MAX, "b|X|X|X|%s|X|X|X|deny|false|mode:match", list);

    len = 0;
    for (int i = 0; i < 5; i++)
        len += snprintf(list + len, sizeof(list) - len, "%s/opt/none/proc%d", i ? "," : "", i);
    cases[n].name = "process5";
    snprintf(cases[n++].line, POLICY_SERIALIZED_LINE_MAX, "p|X|X|X|X|%s|X|X|deny|false|mode:match", list);

    cases[n].name = "network3";
    snprintf(cases[n++].line, POLICY_SERIALIZED_LINE_MAX,
             "n|X|X|X|X|X|gw:66:77:88:99:aa:bb,subnet:10.9.9.9,vpn:on|X|deny|false|mode:match");

    cases[n].name = "device2";
    snprintf(cases[n++].line, POLICY_SERIALIZED_LINE_MAX,
             "d|X|X|X|X|X|X|device:usb:NoModel:NOSN:nodev,device:usb:NoModel2:NOSN2:nodev2|deny|false|mode:match");

    len = 0;
    for (int i = 0; i < 8; i++)
        len += snprintf(list + len, sizeof(list) - len, "%sdeadbeef00%02x=%d", i ? ";" : "", i, -40 - i * 5);
    cases[n].name = "room8";
    snprintf(cases[n++].line, POLICY_SERIALIZED_LINE_MAX,
             "r|X|X|X|X|X|room:bench~보통~%s|X|deny|false|mode:match", list);

    /* 모든 조건이 문맥과 일치 + mode:mismatch → 모든 필드를 끝까지 평가하고 ALLOW.
       목록 조건은 문맥 목록의 마지막 항목을 골라 최악 비교 횟수가 되게 했다. */
    cases[n].name = "all_fields_full_eval";
    snprintf(cases[n++].line, POLICY_SERIALIZED_LINE_MAX,
             "a|00:00|23:59|aa:bb:cc:00:00:0f|11:22:33:00:00:13|/usr/bin/bench_proc_149|"
             "gw:00:11:22:33:44:55|device:usb:BenchModel2:SN0002:benchdev2|deny|false|mode:mismatch");

    *count = n;
}

int main(int argc, char **argv)
{
    int print_cases = 0;
    const char *csv = NULL;
    int batches = BATCHES;   /* --quick 은 줄여서 부른다(조건당 batch 수 × BATCH 회) */
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--print-cases") == 0) print_cases = 1;
        else if (strcmp(argv[i], "--csv") == 0 && i + 1 < argc) csv = argv[++i];
        else if (strcmp(argv[i], "--batches") == 0 && i + 1 < argc) batches = atoi(argv[++i]);
    }
    if ((csv == NULL && !print_cases) || batches <= 0) {
        fprintf(stderr, "사용: %s --csv out.csv [--batches N] | --print-cases\n", argv[0]);
        return 2;
    }

    static Context ctx;
    fill_context(&ctx);

    time_t t = time(NULL);
    struct tm lt;
    localtime_r(&t, &lt);
    int hour = lt.tm_hour, minute = lt.tm_min;
    int iso_wday = lt.tm_wday == 0 ? 7 : lt.tm_wday;

    static Case cases[16];
    int ncase = 0;
    build_cases(cases, &ncase, hour, minute);

    /* micro.sh 가 같은 정책 줄로 FUSE 측정 픽스처를 만들도록 "이름<TAB>줄" 을 내보낸다.
       조건 문자열을 한 곳(여기)에만 두기 위해서다. */
    if (print_cases) {
        for (int c = 0; c < ncase; c++)
            printf("%s\t%s\n", cases[c].name, cases[c].line);
        return 0;
    }

    FILE *fp = fopen(csv, "a");
    if (fp == NULL) { perror(csv); return 3; }
    fseek(fp, 0, SEEK_END);
    if (ftell(fp) == 0)
        fprintf(fp, "kind,case,phase,batch,calls,ns_per_call,last_status,last_action\n");

    static ParsedPolicyLine parsed;
    volatile int sink = 0;   /* 컴파일러가 호출을 지우지 못하게 */

    for (int c = 0; c < ncase; c++) {
        if (policy_parse_line(cases[c].line, &parsed) != 0) {
            fprintf(fp, "eval,%s,parse,0,0,0,parse_error,\n", cases[c].name);
            fprintf(stderr, "[경고] 파싱 실패: %s\n", cases[c].name);
            continue;
        }
        for (int b = 1; b <= batches; b++) {
            char action[64];
            int status = 0;

            /* 파싱(캐시 miss 비용) */
            uint64_t t0 = now_ns();
            for (int k = 0; k < BATCH; k++)
                sink += policy_parse_line(cases[c].line, &parsed);
            uint64_t t1 = now_ns();
            fprintf(fp, "eval,%s,parse,%d,%d,%.1f,,\n", cases[c].name, b, BATCH,
                    (double)(t1 - t0) / BATCH);

            /* 판정(캐시 hit 때 매 접근 비용) */
            touch_context(&ctx);
            action[0] = '\0';
            t0 = now_ns();
            for (int k = 0; k < BATCH; k++) {
                status = policy_eval_parsed_line_at(&parsed, hour, minute, iso_wday,
                                                    &ctx, action, sizeof(action));
                sink += status;
            }
            t1 = now_ns();
            /* last_status/last_action 으로 "정말 의도한 경로를 쟀나" 를 확인한다.
               nonmatching deny 줄과 all_fields_full_eval 은 0(ALLOW) 이어야 한다.
               CONTEXT_TIMEOUT 이 보이면 측정이 잘못된 것이다. */
            fprintf(fp, "eval,%s,eval,%d,%d,%.1f,%d,%s\n", cases[c].name, b, BATCH,
                    (double)(t1 - t0) / BATCH, status, action);
        }
    }
    fclose(fp);
    if (sink == INT32_MIN)   /* sink 를 쓰는 척 — 사실상 오지 않는 분기 */
        fputs("\n", stderr);
    return 0;
}
