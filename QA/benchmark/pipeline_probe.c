/*
 * pipeline_probe.c — 문맥 반응 파이프라인 지연(M6)
 *
 * QA-LEVEL: L2
 * QA-WHAT:  가짜 감지기 이벤트 sendto() → aggregator 가 공유 메모리에 반영 → 데몬 판정이
 *           바뀌어 open() 결과가 뒤집히기까지를 구간별로 잰다. 차단·해제 두 방향.
 * QA-NEEDS: 실제 context_aggregator + caafs_daemon (pipeline.sh 가 띄운다)
 * QA-RUN:   pipeline.sh 가 부른다
 *
 * 구간
 *   send_to_shm   : sendto() 직전 → 공유 메모리 Wifis[0].bssid 가 보낸 값으로 바뀐 것을 관측
 *                   (aggregator 의 epoll 깨어남 + 세마포어 + memcpy)
 *   shm_to_access : 그 관측 → open() 이 처음으로 기대한 결과(차단이면 EACCES, 해제면 성공)
 *                   (데몬은 매 판정마다 공유 메모리 스냅샷을 뜨므로 보통 open 한 번이다)
 *
 * 해상도: 두 폴링 모두 sleep 없이 돈다. 공유 메모리 폴링은 세마포어 없이 읽는다 —
 *   aggregator 가 쓰는 중에 읽으면 문자열이 섞여 "아직 안 바뀜" 으로 보일 뿐이고, 다음
 *   폴링에서 잡히므로 측정을 왜곡하지 않는다(늦게 잡혀도 수백 ns 다).
 *   open 폴링 해상도는 open 한 번(FUSE 왕복, 수십~수백 µs)이다.
 *
 * 이 측정에는 감지기 주기가 들어 있지 않다. 실제 종단 시간은 여기에 감지 지연
 * (WiFi 스캔 주기 등)을 더한 것이다 — reaction.sh 가 그 부분을 실측한다.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "caafs_socket.h"
#include "caafs_struct.h"

#define SHM_PATH      "/caafs_context"       /* include/shm_context.h 의 SHM_NAME 과 같다 */
#define BSSID_BLOCK   "aa:bb:cc:dd:ee:01"    /* pipeline.sh 의 정책이 이 BSSID 면 deny */
#define BSSID_OTHER   "aa:bb:cc:dd:ee:02"

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void sleep_ms(long ms)
{
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static int send_wifi(int sock, const struct sockaddr_un *addr, const char *bssid)
{
    static DGRAM_Event ev;   /* 크다(수십 KB) — 스택 대신 정적 영역 */
    memset(&ev, 0, sizeof(ev));
    ev.type = WIFI;
    ev.timestamp = time(NULL);               /* aggregator 가 wifi_updated_at 으로 쓴다 */
    snprintf(ev.data.wifi_context.Wifis[0].bssid, sizeof(ev.data.wifi_context.Wifis[0].bssid), "%s", bssid);
    ev.data.wifi_context.Wifis[0].signal = -50;   /* 0 이면 목록 끝으로 읽힌다 */
    snprintf(ev.data.wifi_context.Wifis[0].ssid, sizeof(ev.data.wifi_context.Wifis[0].ssid), "BENCH");
    return (int)sendto(sock, &ev, sizeof(ev), 0, (const struct sockaddr *)addr, sizeof(*addr));
}

/* 기대 결과가 나왔나: 차단이면 EACCES, 해제면 열림 */
static int access_flipped(const char *target, int want_block)
{
    int fd = open(target, O_RDONLY);
    if (fd >= 0) {
        close(fd);
        return !want_block;
    }
    return want_block && errno == EACCES;
}

int main(int argc, char **argv)
{
    const char *csv = NULL, *target = NULL;
    long runs = 200, warmup = 10;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (strcmp(argv[i], "--csv") == 0) csv = argv[i + 1];
        else if (strcmp(argv[i], "--target") == 0) target = argv[i + 1];
        else if (strcmp(argv[i], "--runs") == 0) runs = atol(argv[i + 1]);
        else if (strcmp(argv[i], "--warmup") == 0) warmup = atol(argv[i + 1]);
    }
    if (!csv || !target || runs <= 0) {
        fprintf(stderr, "사용: %s --csv F --target 마운트안의파일 [--runs N] [--warmup W]\n", argv[0]);
        return 2;
    }

    int shm_fd = shm_open(SHM_PATH, O_RDONLY, 0);
    if (shm_fd < 0) { perror("shm_open " SHM_PATH); return 3; }
    const Context *ctx = mmap(NULL, sizeof(Context), PROT_READ, MAP_SHARED, shm_fd, 0);
    if (ctx == MAP_FAILED) { perror("mmap"); return 3; }

    int sock = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (sock < 0) { perror("socket"); return 3; }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", AGGREGATOR_SOCKET);

    FILE *fp = fopen(csv, "a");
    if (!fp) { perror(csv); return 3; }
    fseek(fp, 0, SEEK_END);
    if (ftell(fp) == 0)
        fprintf(fp, "kind,direction,iteration,t_send_ns,t_shm_ns,t_access_ns,"
                    "send_to_shm_ns,shm_to_access_ns,total_ns,opens,status\n");

    srand((unsigned)time(NULL));
    for (long it = -warmup + 1; it <= runs; it++) {
        /* 해제 → 차단 순서로 한 쌍. 이전 상태가 정해져 있어야 "뒤집힘" 을 정의할 수 있다. */
        for (int want_block = 0; want_block <= 1; want_block++) {
            const char *bssid = want_block ? BSSID_BLOCK : BSSID_OTHER;
            const char *status = it <= 0 ? "warmup" : "ok";
            uint64_t t_send = now_ns(), t_shm = 0, t_acc = 0;
            long opens = 0;

            if (send_wifi(sock, &addr, bssid) < 0) {
                perror("sendto");
                status = "send_error";
            } else {
                char seen[18];
                uint64_t deadline = t_send + 2000000000ull;   /* 2초 */
                do {
                    memcpy(seen, ctx->Wifis[0].bssid, sizeof(seen));
                    seen[17] = '\0';
                    if (strcmp(seen, bssid) == 0) { t_shm = now_ns(); break; }
                } while (now_ns() < deadline);
                if (!t_shm) status = "shm_timeout";
                else {
                    deadline = t_shm + 5000000000ull;          /* 5초 */
                    do {
                        opens++;
                        if (access_flipped(target, want_block)) { t_acc = now_ns(); break; }
                    } while (now_ns() < deadline);
                    if (!t_acc) status = "access_timeout";
                }
            }
            fprintf(fp, "pipeline,%s,%ld,%llu,%llu,%llu,%lld,%lld,%lld,%ld,%s\n",
                    want_block ? "block" : "unblock", it,
                    (unsigned long long)t_send, (unsigned long long)t_shm, (unsigned long long)t_acc,
                    t_shm ? (long long)(t_shm - t_send) : -1LL,
                    (t_shm && t_acc) ? (long long)(t_acc - t_shm) : -1LL,
                    t_acc ? (long long)(t_acc - t_send) : -1LL,
                    opens, status);
            /* 다음 이벤트까지 20~80ms 무작위 간격 — 주기에 맞물린 측정을 피한다 */
            sleep_ms(20 + rand() % 61);
        }
    }
    fclose(fp);
    return 0;
}
