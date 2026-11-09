/* Keep POSIX localtime_r() while retaining glibc's usleep()/dirent extensions. */
#define FUSE_USE_VERSION 31

/* copy_file_range(2) 선언을 얻으려면 헤더보다 먼저 있어야 한다. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <fuse.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <limits.h>
#include <stdarg.h>
#include <time.h>
#include <locale.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <signal.h>
#include <pthread.h>
#include <sys/un.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdint.h>

/* 사용자 정의 헤더 */
#include "shm_context.h"
#include "context_aggregator.h"
#include "caafs_socket.h"
#include "caafs_struct.h"
#include "policy_eval.h"
#include "tail_latency_trace.h"
#include "room_match.h"

/*=========================== 기타 함수 =================================*/

void print_context(Context *ctx)
{
    printf("=== Context ===\n");

    for (int i = 0; i < MAX_BT_SHOW; i++) {
        if (ctx->bt[i].rssi == 0) {
            break;
        }

        printf("[BT] MAC: %s, RSSI: %d, name: %s\n",
               ctx->bt[i].mac,
               ctx->bt[i].rssi,
               ctx->bt[i].name);
    }

    for (int i = 0; i < WIFI_CONTEXT_NEEDED; i++) {
        if (ctx->Wifis[i].signal == 0) {
            break;
        }

        printf("[WIFI] BSSID: %s, Signal: %d, SSID: %s\n",
               ctx->Wifis[i].bssid,
               ctx->Wifis[i].signal,
               ctx->Wifis[i].ssid);
    }

    /* 연결된 Wi-Fi */
    if (ctx->connected_Wifi.bssid[0] == '\0') {
        printf("[CONN WIFI] (not connected)\n");
    } else {
        printf("[CONN WIFI] BSSID: %s, SSID: %s\n",
               ctx->connected_Wifi.bssid,
               ctx->connected_Wifi.ssid);
    }

    /* 연결된 Bluetooth */
    for (int i = 0; i < MAX_CONNECTED_BT; i++) {
        if (ctx->connected_bt[i].mac[0] == '\0') {
            break;
        }

        printf("[CONN BT] %s [%s]\n",
               ctx->connected_bt[i].name,
               ctx->connected_bt[i].mac);
    }

    printf("[GATEWAY] MAC: %s, Subnet: %s, VPN: %d\n",
           ctx->GW.gw_mac,
           ctx->GW.subnet,
           ctx->GW.tun0);

    printf("[DEVICE] count: %d\n", ctx->Devices.count);

    for (int i = 0; i < ctx->Devices.count; i++) {
        printf("  [%s] %s | %s | %s\n",
               ctx->Devices.list[i].subsystem,
               ctx->Devices.list[i].name,
               ctx->Devices.list[i].model,
               ctx->Devices.list[i].serial);
    }
}

/*=========================== LOGGING =================================*/

static const char *rootdir = "/tmp/fuse_root";

/* 정책을 담는 확장 속성 이름 */
#define POLICY_XATTR_NAME "user.cafs.policy"

static int make_fullpath(char fullpath[PATH_MAX], const char *path)
{
    int written = snprintf(fullpath, PATH_MAX, "%s%s", rootdir, path);

    if (written < 0 || written >= PATH_MAX) {
        fullpath[0] = '\0';
        return written < 0 ? -EIO : -ENAMETOOLONG;
    }

    return 0;
}

/* 로그 파일 경로.
   libfuse 의 fuse_daemonize() 는 -f(포그라운드)를 줘도 chdir("/") 를 한다.
   그래서 fopen("fuse_log.txt") 처럼 상대 경로를 쓰면 로그가 / 에 쌓인다.
   init_log_path() 가 fuse_main 에 들어가기 전에 절대 경로로 굳혀 둔다. */
#define LOG_BASENAME "/fuse_log.txt"   /* getcwd() 뒤에 붙일 파일명 */
#define PREV_SUFFIX   ".1"              /* 직전 실행 로그에 붙일 꼬리 */

static char log_path[PATH_MAX] = "fuse_log.txt";

/* 정책 원문과 항목별 판정은 민감하고 양이 많다. 기본 감사 로그에는 오류·차단·문맥
   변경만 남기고, 원인이 필요할 때만 환경 변수로 상세 추적을 켠다. */
static int policy_trace_enabled = 0;
/* 빈도 높은 콜백(getattr·open·read·write 등)의 성공 줄 기록 여부.
   기본 꺼짐 — 한 줄마다 fopen/fclose 를 해서 콜백당 시스템 콜이 3~4번 늘어난다.
   CAAFS_LOG_SUCCESS=1 이면 예전처럼 남긴다. 실패·차단 줄은 이 값과 무관하게 항상 남는다. */
static int success_log_enabled = 0;
static int readdir_profile_enabled = 0;
static int policy_cache_enabled = 1;
static int policy_cache_profile_enabled = 0;
static char policy_generation_file[PATH_MAX] = "/tmp/caafs-policy-generation";

/* L1 통합 테스트에서만 첫 실제 항목 처리 직후 문맥 세대를 바꾼다. 운영 바이너리에는
   포함되지 않아 readdir의 일반 경로와 정책 의미에 영향을 주지 않는다. */
#ifdef CAAFS_TESTING
static void (*readdir_after_first_entry_hook)(void);
static void (*resolve_after_traversal_hook)(void);
#endif

static void init_policy_runtime_options(void)
{
    const char *trace = getenv("CAAFS_POLICY_TRACE");
    const char *profile = getenv("CAAFS_READDIR_PROFILE");
    const char *cache = getenv("CAAFS_POLICY_CACHE");
    const char *cache_profile = getenv("CAAFS_POLICY_CACHE_PROFILE");
    const char *generation_file = getenv("CAAFS_POLICY_GENERATION_FILE");
    const char *success_log = getenv("CAAFS_LOG_SUCCESS");

    policy_trace_enabled = trace != NULL && strcmp(trace, "1") == 0;
    success_log_enabled = success_log != NULL && strcmp(success_log, "1") == 0;
    readdir_profile_enabled = profile != NULL && strcmp(profile, "1") == 0;
    policy_cache_enabled = cache == NULL || strcmp(cache, "0") != 0;
    policy_cache_profile_enabled =
        cache_profile != NULL && strcmp(cache_profile, "1") == 0;

    if (generation_file != NULL && generation_file[0] != '\0') {
        snprintf(policy_generation_file, sizeof(policy_generation_file),
                 "%s", generation_file);
    }
}

static void init_log_path(void)
{
    const char *env = getenv("CAAFS_LOG_FILE");

    if (env != NULL && env[0] != '\0') {
        /* 실행 스크립트가 위치를 못 박고 싶을 때 쓴다 */
        snprintf(log_path, sizeof(log_path), "%s", env);
    } else {
        char cwd[PATH_MAX];

        /* 아직 chdir("/") 전이므로 여기서 읽은 값이 '데몬을 띄운 디렉터리' 다.
           snprintf("%s/...") 로 붙이면 -Wformat-truncation 이 걸리므로
           길이를 먼저 확인하고 직접 이어 붙인다. */
        if (getcwd(cwd, sizeof(cwd)) != NULL) {
            size_t cwd_len = strlen(cwd);

            if (cwd_len + sizeof(LOG_BASENAME) <= sizeof(log_path)) {
                memcpy(log_path, cwd, cwd_len);
                memcpy(log_path + cwd_len, LOG_BASENAME, sizeof(LOG_BASENAME));
            }
        }
    }

    /* 실행마다 새로 시작한다. 직전 것만 .1 로 한 세대 남긴다.
       예전에는 계속 append 라 실행 경계가 없고 파일이 무한정 커졌다. */
    char prev_path[PATH_MAX];
    size_t log_len = strlen(log_path);

    if (log_len + sizeof(PREV_SUFFIX) <= sizeof(prev_path)) {
        memcpy(prev_path, log_path, log_len);
        memcpy(prev_path + log_len, PREV_SUFFIX, sizeof(PREV_SUFFIX));
        rename(log_path, prev_path);   /* 파일이 없으면 그냥 실패한다 — 무해 */
    }
}

/* 로그 한 줄을 fuse_log.txt 에 덧붙인다. 가변 인자는 호출자가 va_list 로 넘긴다. */
static void vwrite_log(const char *fmt, va_list ap)
{
    FILE *fp = fopen(log_path, "a");

    if (fp == NULL) {
        /* 한 번만 알린다. 예전에는 조용히 return 해서
           로그가 안 남고 있다는 사실 자체를 아무도 몰랐다. */
        static int warned = 0;

        if (!warned) {
            warned = 1;
            fprintf(stderr,
                    "[caafs] 로그 파일을 못 엽니다: %s (%s)\n",
                    log_path,
                    strerror(errno));
        }
        return;
    }

    time_t now = time(NULL);
    struct tm tm_snapshot;
    struct tm *tm_info = now == (time_t)-1 ? NULL : localtime_r(&now, &tm_snapshot);
    pid_t pid = getpid();

    if (tm_info != NULL) {
        fprintf(fp,
                "[%04d-%02d-%02d %02d:%02d:%02d] pid = %d ",
                tm_info->tm_year + 1900,
                tm_info->tm_mon + 1,
                tm_info->tm_mday,
                tm_info->tm_hour,
                tm_info->tm_min,
                tm_info->tm_sec,
                pid);
    } else {
        fprintf(fp, "[TIME_ERROR] pid = %d ", pid);
    }

    vfprintf(fp, fmt, ap);

    fprintf(fp, "\n");
    fclose(fp);
}

/* 항상 남기는 로그(실패·차단·상태 변경 등) */
static void write_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vwrite_log(fmt, ap);
    va_end(ap);
}

/* 빈도 높은 콜백의 성공 줄 전용. 꺼져 있으면 fopen 전에 돌아간다. */
static void write_success_log(const char *fmt, ...)
{
    if (!success_log_enabled) {
        return;
    }

    va_list ap;
    va_start(ap, fmt);
    vwrite_log(fmt, ap);
    va_end(ap);
}

static void log_result(const char *op, const char *path, int result);

/* log_result 의 빈도 높은 콜백판 — 실패는 항상, 성공은 플래그가 켜졌을 때만 남긴다. */
static void log_op_result(const char *op, const char *path, int result)
{
    if (result >= 0 && !success_log_enabled) {
        return;
    }
    log_result(op, path, result);
}

static void log_result(const char *op, const char *path, int result)
{
    if (result < 0) {
        write_log("op=%s path=%s result=%d errno=%d msg=%s",
                  op,
                  path,
                  result,
                  -result,
                  strerror(-result));
    } else {
        write_log("op=%s path=%s result=%d",
                  op,
                  path,
                  result);
    }
}

/* 성공 항목의 상세 추적은 성능 측정 때 기본적으로 파일 I/O를 만들지 않는다. */
static void write_policy_trace(const char *fmt, ...)
{
    if (!policy_trace_enabled) {
        return;
    }

    char message[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(message, sizeof(message), fmt, ap);
    va_end(ap);

    write_log("%s", message);
}

/*===========================================================================
 * 공유 메모리 및 소켓 시스템
 *===========================================================================*/

static Context *shm_context = NULL;
static sem_t *shm_sema = NULL;

/* FUSE worker마다 open 1건의 판정 구간을 보관한다. 다중 worker가 서로 덮어쓰지 않는다. */
struct policy_trace_scope {
    int active;
    int has_state;
    uint64_t start_monotonic_ns;
    uint64_t semaphore_wait_ns;
    TailTraceState state;
    char path[PATH_MAX];
};

static __thread struct policy_trace_scope policy_trace_scope;
static __thread TailTraceState last_snapshot_trace_state;
static __thread int last_snapshot_trace_valid = 0;

static int external_fd = -1;
static struct sockaddr_un external_dst_addr;

static pthread_t ctx_watch_tid;
static int ctx_watch_started = 0;

static int refresh_fd = -1;
static struct sockaddr_un refresh_addr;

/* 공유 메모리 객체를 데몬과 같은 계정이 만들었는가.
   수집기와 데몬은 같은 계정으로 띄운다(test.sh). 소유자가 다르면 다른 계정이
   이름을 먼저 차지해 둔 것이므로 그 문맥을 믿지 않는다. */
static int shm_owner_ok(const struct stat *shm_stat)
{
    return shm_stat->st_uid == getuid();
}

static void shm_attach(void)
{
    int fd_shm = shm_open(SHM_NAME, O_RDONLY, 0600);

    if (fd_shm < 0) {
        write_log("[ERROR] shm_open failed. Context Aggregator is not running.");

        shm_context = NULL;
        shm_sema = NULL;
        return;
    }

    /* 크기 불일치는 main() 의 shm_check_size_before_mount() 가 마운트 전에 걸러
       데몬이 아예 시작하지 않는다. 여기서 다시 보는 것은 그 검사와 이 시점 사이에
       세그먼트가 바뀐 경우(그 사이 수집기가 다시 뜬 경우 등)를 막는 안전장치다.
       이때는 이미 마운트된 뒤라 종료하지 않고 매핑만 하지 않는다 —
       shm_context 가 NULL 이면 shm_snapshot() 이 실패해 정책 걸린 파일은 거부된다. */
    struct stat shm_stat;

    if (fstat(fd_shm, &shm_stat) == -1) {
        write_log("[ERROR] shm fstat failed errno=%d msg=%s",
                  errno,
                  strerror(errno));

        close(fd_shm);
        shm_context = NULL;
        shm_sema = NULL;
        return;
    }

    /* 다른 계정이 만든 객체면 매핑하지 않는다 — 크기 불일치와 같은 처리(정책 걸린 파일은 거부) */
    if (!shm_owner_ok(&shm_stat)) {
        write_log("[ERROR] shm owner mismatch: uid %u != %u (created by another account)",
                  (unsigned)shm_stat.st_uid,
                  (unsigned)getuid());

        close(fd_shm);
        shm_context = NULL;
        shm_sema = NULL;
        return;
    }

    if ((size_t)shm_stat.st_size != sizeof(Context)) {
        write_log("[ERROR] shm size mismatch: %lld != %zu "
                  "(aggregator build mismatch or died before ftruncate)",
                  (long long)shm_stat.st_size,
                  sizeof(Context));

        close(fd_shm);
        shm_context = NULL;
        shm_sema = NULL;
        return;
    }

    shm_context = mmap(NULL,
                       sizeof(Context),
                       PROT_READ,
                       MAP_SHARED,
                       fd_shm,
                       0);

    if (shm_context == MAP_FAILED) {
        write_log("[ERROR] mmap failed errno=%d msg=%s",
                  errno,
                  strerror(errno));

        shm_context = NULL;
    }

    shm_sema = sem_open(SEM_NAME, 0);

    if (shm_sema == SEM_FAILED) {
        write_log("[ERROR] sem_open failed errno=%d msg=%s",
                  errno,
                  strerror(errno));

        shm_sema = NULL;
    }

    close(fd_shm);
}

/* 세마포어를 이 시간 안에 못 얻으면 스냅샷을 포기한다.
   쥔 채 죽은 프로세스가 있으면 무한 대기로 마운트 전체가 멈추기 때문이다.
   ctx_watch 폴링 주기(0.2초)와 같은 눈금이다. */
#define SHM_SEMA_TIMEOUT_MS 200

/* 공유 메모리의 문맥을 세마포어 안에서 복사한다.
   out_context: 복사받을 버퍼
   반환: 0 성공, -1 실패(미연결·세마포어 오류·대기 시간 초과) */
static int shm_snapshot(Context *out_context)
{
    /* 타임아웃이 계속되는 동안 로그를 한 번만 남기기 위한 표시.
       여러 FUSE 스레드가 동시에 건드려도 로그가 한두 줄 더 찍힐 뿐이다. */
    static volatile int sema_timed_out = 0;

    if (out_context == NULL || shm_context == NULL || shm_sema == NULL) {
        return -1;
    }

    int trace_active = tail_trace_enabled();
    uint64_t wait_start = trace_active ? tail_trace_monotonic_ns() : 0;

    /* sem_timedwait 는 절대 시각을 받는다 — "지금 + 200ms" 를 만든다 */
    struct timespec deadline;
    if (clock_gettime(CLOCK_REALTIME, &deadline) == -1) {
        return -1;
    }
    deadline.tv_nsec += (long)SHM_SEMA_TIMEOUT_MS * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {          /* 나노초 자리올림 */
        deadline.tv_sec += 1;
        deadline.tv_nsec -= 1000000000L;
    }

    while (sem_timedwait(shm_sema, &deadline) == -1) {
        if (errno == EINTR) {
            continue;                               /* 시그널에 깨어난 것은 다시 기다린다 */
        }
        if (errno == ETIMEDOUT && !sema_timed_out) {
            sema_timed_out = 1;
            write_log("[SHM] semaphore wait timed out (%d ms) - "
                      "a process may be holding it or died holding it",
                      SHM_SEMA_TIMEOUT_MS);
        }
        return -1;                                  /* 호출부는 문맥 없음(NULL)으로 처리한다 */
    }

    if (sema_timed_out) {
        sema_timed_out = 0;
        write_log("[SHM] semaphore wait recovered");
    }

    uint64_t acquired_at = trace_active ? tail_trace_monotonic_ns() : 0;

    memcpy(out_context, shm_context, sizeof(Context));

    TailTraceState trace_state;
    int trace_state_valid = trace_active &&
        tail_trace_snapshot_shared(&trace_state) == 0;

    if (sem_post(shm_sema) == -1) {
        return -1;
    }

    last_snapshot_trace_valid = trace_state_valid;
    if (trace_state_valid) {
        last_snapshot_trace_state = trace_state;
        if (policy_trace_scope.active && !policy_trace_scope.has_state) {
            policy_trace_scope.state = trace_state;
            policy_trace_scope.has_state = 1;
            policy_trace_scope.semaphore_wait_ns = acquired_at - wait_start;
            tail_trace_emit_at("fuse_context_change_detected", &trace_state,
                               policy_trace_scope.path, -1, "observed", 0,
                               "source=request_snapshot", acquired_at);
        }
    }

    return 0;
}

/* 문맥이 바뀔 때마다 ctx_watch() 가 1 올린다. read 판정 캐시의 유효성 판단용. */
static _Atomic unsigned long ctx_generation = 0;
static _Atomic unsigned long policy_generation = 1;

static void tail_policy_trace_begin(const char *path)
{
    if (!tail_trace_enabled()) {
        return;
    }

    memset(&policy_trace_scope, 0, sizeof(policy_trace_scope));
    policy_trace_scope.active = 1;
    policy_trace_scope.start_monotonic_ns = tail_trace_monotonic_ns();
    snprintf(policy_trace_scope.path, sizeof(policy_trace_scope.path), "%s",
             path == NULL ? "" : path);
}

static void tail_policy_trace_finish(int policy_status)
{
    if (!policy_trace_scope.active) {
        return;
    }

    const TailTraceState *state = policy_trace_scope.has_state
        ? &policy_trace_scope.state : NULL;
    char detail[96];
    snprintf(detail, sizeof(detail), "semaphore_wait_ns=%llu",
             (unsigned long long)policy_trace_scope.semaphore_wait_ns);
    tail_trace_emit_at("policy_resolution_start", state, policy_trace_scope.path,
                       -1, "started", 0, detail,
                       policy_trace_scope.start_monotonic_ns);
    tail_trace_emit("policy_resolution_end", state, policy_trace_scope.path,
                    policy_status, "resolved", 0, detail);
}

static void tail_policy_trace_eacces(int policy_status)
{
    if (!policy_trace_scope.active) {
        return;
    }

    tail_trace_emit("fuse_open_returns_EACCES",
                    policy_trace_scope.has_state ? &policy_trace_scope.state : NULL,
                    policy_trace_scope.path, policy_status, "EACCES", EACCES, "");
    policy_trace_scope.active = 0;
}

/*=========================== 방 조건(room:) =================================*/
/*
 * 방 판정에 필요한 "상태" 를 데몬이 들고 있다 — 계산 자체는 room_match.c 의 순수 함수.
 *   ① 최근 WiFi 스캔 3회 (wifi_updated_at 이 바뀔 때마다 하나씩) → AP 별 중앙값
 *   ② 지문(정책 토큰)별 직전 안/밖 — 거리가 T_in~T_out 사이면 이 값을 유지한다
 * ctx_watch 스레드와 FUSE 요청 스레드가 같이 쓰므로 뮤텍스로 감싼다.
 * 데몬이 새로 뜨면 둘 다 비어 있다 — 처음 보는 지문은 "밖" 에서 시작한다(fail-close).
 */
#define ROOM_STATE_SLOTS 32

typedef struct {
    unsigned long long key;      /* 정책 토큰 문자열의 해시. 0 = 빈 칸 */
    int inside;
    time_t last_used;            /* 칸이 모자라면 가장 오래 안 쓴 것을 비운다 */
} RoomStateSlot;

static pthread_mutex_t room_lock = PTHREAD_MUTEX_INITIALIZER;
static RoomScan room_history[ROOM_HISTORY];   /* [0] 이 가장 최근 */
static int room_history_count = 0;
static time_t room_history_stamp = 0;         /* 마지막으로 넣은 스캔의 wifi_updated_at */
static RoomStateSlot room_states[ROOM_STATE_SLOTS];

/* FNV-1a 64비트 — 지문 토큰을 칸 키로 쓴다(같은 지문 = 같은 상태) */
static unsigned long long room_token_key(const char *token)
{
    unsigned long long hash = 1469598103934665603ULL;
    for (const unsigned char *p = (const unsigned char *)token; *p; p++) {
        hash ^= *p;
        hash *= 1099511628211ULL;
    }
    return hash ? hash : 1;      /* 0 은 빈 칸 표시라 피한다 */
}

/* 새 스캔이면 이력에 넣는다. room_lock 을 쥔 채 부른다 */
static void room_history_observe_locked(const Context *context)
{
    if (context == NULL || context->wifi_updated_at == 0 ||
        context->wifi_updated_at == room_history_stamp) {
        return;
    }
    memmove(&room_history[1], &room_history[0], sizeof(RoomScan) * (ROOM_HISTORY - 1));
    room_scan_from_context(context, &room_history[0]);
    if (room_history_count < ROOM_HISTORY) room_history_count++;
    room_history_stamp = context->wifi_updated_at;
}

/* ctx_watch 가 0.2초마다 부른다 — 파일 접근이 없을 때도 스캔이 빠짐없이 쌓이게 */
static void room_history_observe(const Context *context)
{
    pthread_mutex_lock(&room_lock);
    room_history_observe_locked(context);
    pthread_mutex_unlock(&room_lock);
}

/* policy_eval 에 등록하는 3상태 방 판정. 1 = 안 */
static int daemon_room_judge(const char *token, const Context *context)
{
    RoomFingerprint fp;
    if (!room_parse_token(token, &fp)) return 0;

    pthread_mutex_lock(&room_lock);
    room_history_observe_locked(context);   /* ctx_watch 보다 먼저 판정이 올 수도 있다 */

    RoomScan now;
    room_scan_median(room_history, room_history_count, &now);
    double distance = room_distance(&fp, &now);

    /* 이 지문의 칸 찾기 — 없으면 빈 칸(또는 가장 오래 안 쓴 칸)을 "밖" 으로 시작 */
    unsigned long long key = room_token_key(token);
    RoomStateSlot *slot = NULL;
    RoomStateSlot *oldest = &room_states[0];
    for (int i = 0; i < ROOM_STATE_SLOTS; i++) {
        if (room_states[i].key == key) {
            slot = &room_states[i];
            break;
        }
        if (room_states[i].key == 0 ||
            (oldest->key != 0 && room_states[i].last_used < oldest->last_used)) {
            oldest = &room_states[i];
        }
    }
    if (slot == NULL) {
        slot = oldest;
        slot->key = key;
        slot->inside = 0;
    }

    int was_inside = slot->inside;
    slot->inside = room_next_inside(slot->inside, distance, &fp);
    slot->last_used = time(NULL);
    int inside = slot->inside;
    pthread_mutex_unlock(&room_lock);

    if (inside != was_inside) {
        /* 왜 열렸는지·잠겼는지 추적용. 지문(BSSID)은 남기지 않는다 */
        write_log("[ROOM] %s %s distance=%.1f (in<=%.0f out>=%.0f)",
                  fp.name, inside ? "IN" : "OUT", distance, fp.t_in, fp.t_out);
    }
    return inside;
}

static int notify_external(const char *opcode, const char *path)
{
    if (external_fd < 0) {
        return -1;
    }

    DGRAM_External msg;
    memset(&msg, 0, sizeof(msg));

    strncpy(msg.ops,
            opcode,
            sizeof(msg.ops) - 1);

    strncpy(msg.target_path,
            path,
            sizeof(msg.target_path) - 1);

    ssize_t result = sendto(external_fd,
                            &msg,
                            sizeof(DGRAM_External),
                            0,
                            (struct sockaddr *)&external_dst_addr,
                            sizeof(external_dst_addr));

    if (result == (ssize_t)sizeof(DGRAM_External)) {
        return 0;
    }

    return -1;
}

/* Nautilus 새로고침 신호의 최소 간격(초).
   문맥은 0.2초마다 확인하지만 그 속도로 화면을 새로고침하면
   파일 관리자에서 더블클릭이 씹힌다. 바뀐 사실은 바로 기록해 두고,
   신호만 이 간격으로 몰아서 한 번 보낸다. */
#define REFRESH_MIN_INTERVAL_SEC 3

static void *ctx_watch(void *arg)
{
    (void)arg;

    Context prev;
    memset(&prev, 0, sizeof(prev));

    /* 판정은 문맥 '값' 만이 아니라 '신선도' 와 '현재 시각' 에도 달려 있다.
       값만 비교하면 aggregator 가 멎었을 때 메모리 내용이 그대로라 세대가 안 올라가고,
       read 판정 캐시가 살아 이미 열어 둔 파일이 계속 읽힌다. 셋 다 무효화 조건으로 본다. */
    unsigned int prev_stale = CTX_STALE_ALL;  /* 아직 아무것도 못 읽은 상태 */
    long prev_minute = -1;                    /* 시간 조건용. 정책의 해상도가 1분이다 */

    int pending = 0;        /* 보낼 새로고침이 밀려 있는가 */
    time_t last_sent = 0;   /* 마지막으로 보낸 시각 */

    while (1) {
        Context current;

        time_t now = time(NULL);

        int snapshot_ok = (shm_snapshot(&current) == 0);

        /* 방 판정용 스캔 이력 — 새 WiFi 스캔이 오면 쌓는다 */
        if (snapshot_ok) {
            room_history_observe(&current);
        }

        /* 스냅샷이 실패하면 current 는 안 채워져 있다 — 값 비교와 prev 갱신을 건너뛰고,
           전 축 낡음으로 보아 캐시만 무효화한다. 다음 read 가 정책을 다시 평가하면
           거기서도 문맥을 못 읽어 관문이 차단으로 떨어진다(fail-close). */
        unsigned int stale = snapshot_ok
                                 ? policy_context_stale_mask(&current, now)
                                 : CTX_STALE_ALL;

        long minute = (now == (time_t)-1) ? prev_minute : (long)(now / 60);

        int value_changed = snapshot_ok &&
                            memcmp(&current, &prev, sizeof(Context)) != 0;

        if (value_changed ||
            stale != prev_stale ||
            minute != prev_minute) {

            if (value_changed) {
                prev = current;
                if (last_snapshot_trace_valid) {
                    tail_trace_emit("fuse_context_change_detected",
                                    &last_snapshot_trace_state, NULL, -1,
                                    "observed", 0, "source=watcher");
                }
            }

            prev_stale = stale;
            prev_minute = minute;

            /* 세대는 즉시 올린다. 새로고침 신호만 아래에서 몰아 보낸다. */
            ctx_generation++;

            /* 변화 자체는 빠짐없이 남긴다 */
            write_log("[FUSE] Context changed. generation=%lu stale=0x%02x%s",
                      ctx_generation,
                      stale,
                      snapshot_ok ? "" : " (snapshot failed)");

            pending = 1;
        }

        /* 밀린 변화가 있고 간격이 지났으면 한 번만 보낸다.
           3초 안에 열 번 바뀌어도 pending 이 남아 있어 놓치지 않는다. */
        if (pending && (now - last_sent) >= REFRESH_MIN_INTERVAL_SEC) {
            write_log("[FUSE] Sending refresh signal.");

            if (refresh_fd >= 0) {
                sendto(refresh_fd,
                       "r",
                       1,
                       0,
                       (struct sockaddr *)&refresh_addr,
                       sizeof(refresh_addr));
            }

            pending = 0;
            last_sent = now;
        }

        usleep(200000);
    }

    return NULL;
}

/*=========================== 시간 처리 =================================*/

static int get_current_time(int *hour, int *minute, int *iso_weekday)
{
    time_t now = time(NULL);

    if (now == (time_t)-1) {
        write_log("[ERROR] time() failed");
        return -1;
    }

    struct tm tm_snapshot;
    struct tm *tm_info = localtime_r(&now, &tm_snapshot);
    if (tm_info == NULL) {
        write_log("[ERROR] localtime_r() failed");
        return -1;
    }
    *hour = tm_info->tm_hour;
    *minute = tm_info->tm_min;
    *iso_weekday = tm_info->tm_wday == 0 ? 7 : tm_info->tm_wday;
    return 0;
}

static char *trim_spaces(char *value)
{
    while (*value == ' ' ||
           *value == '\t' ||
           *value == '\n' ||
           *value == '\r') {
        value++;
    }

    char *end = value + strlen(value);

    while (end > value &&
           (end[-1] == ' ' ||
            end[-1] == '\t' ||
            end[-1] == '\n' ||
            end[-1] == '\r')) {
        end--;
    }

    *end = '\0';

    return value;
}

/*=========================== 정책 우선순위 ==============================*/

static int policy_severity(int status)
{
    switch (status) {
        case POLICY_SHOW:
            return 5;

        /* hide 가 붙은 쪽이 안 붙은 쪽을 이긴다. 같은 순위면 작성 순서로 갈린다. */
        case POLICY_DENY_HIDE:
        case POLICY_HIDE:
            return 4;

        case POLICY_DENY:
            return 3;

        case POLICY_READ_ONLY:
            return 2;

        case POLICY_AUTO_RUN:
            return 1;

        default:
            return 0;
    }
}

/*===========================================================================
 * 정책 평가 엔진
 *===========================================================================*/

/* readdir 중에만 쓰는 카운터다. 환경 변수가 꺼져 있으면 profile 포인터가 NULL 이라
   일반 경로에는 조건 분기 하나 외의 계측 비용이 없다. */
struct readdir_profile {
    unsigned long entries;
    unsigned long emitted;
    unsigned long hidden;
    unsigned long node_evaluations;
    unsigned long resolve_nodes;
    unsigned long xattr_size_lookups;
    unsigned long xattr_value_reads;
    unsigned long policy_lines;
    unsigned long snapshot_attempts;
    unsigned long context_refreshes;
    /* 같은 항목 구성을 기존 "자식마다 부모까지 resolve" 방식으로 처리했을 때의
       동등 호출 수다. profile 모드에서만 계산해 현재 수치와 바로 비교한다. */
    unsigned long legacy_xattr_size_lookups;
    unsigned long legacy_xattr_value_reads;
    unsigned long legacy_policy_lines;
    unsigned long legacy_snapshot_attempts;
    unsigned long legacy_parent_resolve_nodes;
};

/* 한 readdir 안에서 일관된 문맥으로 부모와 자식 정책을 평가한다. 문맥 세대가
   달라지면 이 구조체와 부모 경로 결과를 함께 버려 다음 항목부터 재평가한다. */
struct policy_eval_context {
    Context context_snapshot;
    const Context *context;
    int current_hour;
    int current_minute;
    int iso_weekday;
    bool snapshot_attempted;
    bool time_attempted;
    struct readdir_profile *profile;
};

static void policy_eval_context_reset(struct policy_eval_context *eval_context,
                                      struct readdir_profile *profile)
{
    memset(eval_context, 0, sizeof(*eval_context));
    eval_context->current_hour = -1;
    eval_context->current_minute = -1;
    eval_context->iso_weekday = -1;
    eval_context->profile = profile;
}

static const Context *policy_eval_context_snapshot(
    struct policy_eval_context *eval_context)
{
    if (!eval_context->snapshot_attempted) {
        eval_context->snapshot_attempted = true;
        if (eval_context->profile != NULL) {
            eval_context->profile->snapshot_attempts++;
        }
        if (shm_snapshot(&eval_context->context_snapshot) == 0) {
            eval_context->context = &eval_context->context_snapshot;
        }
    }

    return eval_context->context;
}

static int policy_eval_context_time(struct policy_eval_context *eval_context,
                                    int *hour,
                                    int *minute,
                                    int *iso_weekday)
{
    if (eval_context == NULL) {
        return get_current_time(hour, minute, iso_weekday);
    }

    if (!eval_context->time_attempted) {
        eval_context->time_attempted = true;
        if (get_current_time(&eval_context->current_hour,
                             &eval_context->current_minute,
                             &eval_context->iso_weekday) != 0) {
            return -1;
        }
    }

    *hour = eval_context->current_hour;
    *minute = eval_context->current_minute;
    *iso_weekday = eval_context->iso_weekday;
    return eval_context->current_hour >= 0 &&
           eval_context->current_minute >= 0 &&
           eval_context->iso_weekday >= 1 ? 0 : -1;
}

/*===========================================================================
 * 상속 경로·정책 노드 정적 캐시
 *
 * 최종 ALLOW/차단 결과는 저장하지 않는다. 캐시에는 경로별 xattr 존재 여부,
 * 파싱된 정책 줄, 대상 경로에서 정책 노드까지의 탐색 순서만 들어간다. 시간과
 * 문맥은 매 접근마다 아래의 불변 자료에 다시 대입한다.
 *===========================================================================*/

#define POLICY_NODE_CACHE_MAX_ENTRIES 512
#define POLICY_ROUTE_CACHE_MAX_ENTRIES 256
#define POLICY_CACHE_MEMORY_LIMIT (4U * 1024U * 1024U)
#define POLICY_CACHE_MAX_BLOB (256U * 1024U)
#define POLICY_CACHE_MAX_PARSED_RULES 64
/* A valid FUSE path is shorter than PATH_MAX, so PATH_MAX iterations cover
 * even the degenerate one-character-component case. */
#define POLICY_ROUTE_MAX_DEPTH PATH_MAX

struct cached_policy_data {
    size_t refs;
    size_t accounted_bytes;
    size_t raw_size;
    size_t rule_count;
    bool parsed;
    char *raw;
    ParsedPolicyLine rules[];
};

struct policy_node_cache_entry {
    bool occupied;
    uint64_t hash;
    unsigned long generation;
    unsigned long lru;
    char *path;
    struct cached_policy_data *data; /* NULL means the xattr is absent/empty. */
};

struct policy_route_cache_entry {
    bool occupied;
    uint64_t hash;
    unsigned long generation;
    unsigned long lru;
    char *path;
    size_t node_count;
    uint16_t *path_lengths;
    uint16_t *depths;
};

struct policy_route_snapshot {
    size_t node_count;
    uint16_t path_lengths[POLICY_ROUTE_MAX_DEPTH];
    uint16_t depths[POLICY_ROUTE_MAX_DEPTH];
    bool error;
    uint16_t error_path_length;
    uint16_t error_depth;
};

struct policy_cache_counters {
    _Atomic unsigned long node_hits;
    _Atomic unsigned long node_misses;
    _Atomic unsigned long route_hits;
    _Atomic unsigned long route_misses;
    _Atomic unsigned long invalidations;
    _Atomic unsigned long evictions;
    _Atomic unsigned long xattr_size_lookups;
    _Atomic unsigned long xattr_value_reads;
    _Atomic unsigned long parsed_lines;
};

static struct policy_node_cache_entry
    policy_node_cache[POLICY_NODE_CACHE_MAX_ENTRIES];
static struct policy_route_cache_entry
    policy_route_cache[POLICY_ROUTE_CACHE_MAX_ENTRIES];
static struct policy_cache_counters policy_cache_counters;
static pthread_mutex_t policy_cache_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t policy_generation_file_lock = PTHREAD_MUTEX_INITIALIZER;
static size_t policy_cache_memory_bytes;
static unsigned long policy_cache_lru_clock;
static char observed_policy_generation_token[128];
static bool observed_policy_generation_initialized;

/* 마지막으로 내용을 읽은 토큰 파일의 신원. 그 파일을 연 fd 를 닫지 않고 보관해
   inode 가 해제되지 않게 한다 — 그래야 inode 번호가 재사용되지 않아
   "stat 이 같다 = 교체되지 않았다" 가 성립한다. 전부 policy_generation_file_lock 안에서만 만진다. */
static int observed_generation_fd = -1;
static struct stat observed_generation_stat;
static bool observed_generation_present;      /* 지난번에 토큰 파일이 있었나 */
static bool observed_generation_ready = true; /* 지난번 판단: UPDATING 이 아니었나 */
/* 토큰 파일 내용을 실제로 읽은 횟수(느린 경로). 정책 저장 횟수 수준이면 정상이다.
   프로파일 여부와 무관하게 센다 — 테스트가 "다시 안 읽었다" 를 확인하는 데 쓴다. */
static unsigned long generation_file_reads;

static void policy_cache_count(_Atomic unsigned long *counter)
{
    if (policy_cache_profile_enabled) {
        atomic_fetch_add_explicit(counter, 1, memory_order_relaxed);
    }
}

static uint64_t policy_path_hash(const char *path)
{
    uint64_t hash = UINT64_C(1469598103934665603);

    for (const unsigned char *cursor = (const unsigned char *)path;
         *cursor != '\0'; cursor++) {
        hash ^= *cursor;
        hash *= UINT64_C(1099511628211);
    }

    return hash;
}

static void cached_policy_data_free(struct cached_policy_data *data)
{
    if (data == NULL) {
        return;
    }

    free(data->raw);
    free(data);
}

static void cached_policy_data_acquire_locked(struct cached_policy_data *data)
{
    if (data != NULL) {
        data->refs++;
    }
}

static void cached_policy_data_release(struct cached_policy_data *data)
{
    bool should_free = false;

    if (data == NULL) {
        return;
    }

    pthread_mutex_lock(&policy_cache_lock);
    if (--data->refs == 0) {
        should_free = true;
    }
    pthread_mutex_unlock(&policy_cache_lock);

    if (should_free) {
        cached_policy_data_free(data);
    }
}

static void policy_node_cache_clear_locked(size_t slot)
{
    struct policy_node_cache_entry *entry = &policy_node_cache[slot];

    if (!entry->occupied) {
        return;
    }

    size_t bytes = strlen(entry->path) + 1;
    struct cached_policy_data *data = entry->data;

    if (data != NULL) {
        bytes += data->accounted_bytes;
        if (--data->refs == 0) {
            cached_policy_data_free(data);
        }
    }

    free(entry->path);
    memset(entry, 0, sizeof(*entry));
    policy_cache_memory_bytes -= bytes;
}

static void policy_route_cache_clear_locked(size_t slot)
{
    struct policy_route_cache_entry *entry = &policy_route_cache[slot];

    if (!entry->occupied) {
        return;
    }

    size_t bytes = strlen(entry->path) + 1 +
        entry->node_count * (sizeof(uint16_t) * 2);

    free(entry->path);
    free(entry->path_lengths);
    free(entry->depths);
    memset(entry, 0, sizeof(*entry));
    policy_cache_memory_bytes -= bytes;
}

static bool policy_cache_evict_one_locked(void)
{
    bool found = false;
    bool node_victim = false;
    size_t victim = 0;
    unsigned long oldest = ULONG_MAX;

    for (size_t i = 0; i < POLICY_NODE_CACHE_MAX_ENTRIES; i++) {
        if (policy_node_cache[i].occupied && policy_node_cache[i].lru < oldest) {
            found = true;
            node_victim = true;
            victim = i;
            oldest = policy_node_cache[i].lru;
        }
    }

    for (size_t i = 0; i < POLICY_ROUTE_CACHE_MAX_ENTRIES; i++) {
        if (policy_route_cache[i].occupied && policy_route_cache[i].lru < oldest) {
            found = true;
            node_victim = false;
            victim = i;
            oldest = policy_route_cache[i].lru;
        }
    }

    if (!found) {
        return false;
    }

    if (node_victim) {
        policy_node_cache_clear_locked(victim);
    } else {
        policy_route_cache_clear_locked(victim);
    }
    policy_cache_count(&policy_cache_counters.evictions);
    return true;
}

static bool policy_cache_make_room_locked(size_t bytes)
{
    if (bytes > POLICY_CACHE_MEMORY_LIMIT) {
        return false;
    }

    while (policy_cache_memory_bytes + bytes > POLICY_CACHE_MEMORY_LIMIT) {
        if (!policy_cache_evict_one_locked()) {
            return false;
        }
    }

    return true;
}

static void policy_cache_invalidate(const char *reason)
{
    unsigned long generation =
        atomic_fetch_add_explicit(&policy_generation, 1, memory_order_acq_rel) + 1;
    policy_cache_count(&policy_cache_counters.invalidations);

    if (policy_cache_profile_enabled) {
        write_log("[POLICY_CACHE] invalidate generation=%lu reason=%s",
                  generation, reason != NULL ? reason : "unknown");
    }
}

static void policy_cache_destroy(void)
{
    if (policy_cache_profile_enabled) {
        write_log("[POLICY_CACHE_PROFILE] node_hits=%lu node_misses=%lu "
                  "route_hits=%lu route_misses=%lu invalidations=%lu "
                  "evictions=%lu xattr_size=%lu xattr_read=%lu parsed_lines=%lu "
                  "generation_reads=%lu "
                  "memory_limit=%u node_limit=%d route_limit=%d",
                  atomic_load(&policy_cache_counters.node_hits),
                  atomic_load(&policy_cache_counters.node_misses),
                  atomic_load(&policy_cache_counters.route_hits),
                  atomic_load(&policy_cache_counters.route_misses),
                  atomic_load(&policy_cache_counters.invalidations),
                  atomic_load(&policy_cache_counters.evictions),
                  atomic_load(&policy_cache_counters.xattr_size_lookups),
                  atomic_load(&policy_cache_counters.xattr_value_reads),
                  atomic_load(&policy_cache_counters.parsed_lines),
                  generation_file_reads,
                  POLICY_CACHE_MEMORY_LIMIT,
                  POLICY_NODE_CACHE_MAX_ENTRIES,
                  POLICY_ROUTE_CACHE_MAX_ENTRIES);
    }

    pthread_mutex_lock(&policy_cache_lock);
    for (size_t i = 0; i < POLICY_NODE_CACHE_MAX_ENTRIES; i++) {
        policy_node_cache_clear_locked(i);
    }
    for (size_t i = 0; i < POLICY_ROUTE_CACHE_MAX_ENTRIES; i++) {
        policy_route_cache_clear_locked(i);
    }
    pthread_mutex_unlock(&policy_cache_lock);

    /* 보관하던 토큰 파일 fd 를 닫는다. 닫으면 그 inode 번호가 재사용될 수 있으므로
       기억한 신원도 버려, 다음 확인은 반드시 내용을 다시 읽게 한다. */
    pthread_mutex_lock(&policy_generation_file_lock);
    if (observed_generation_fd >= 0) {
        close(observed_generation_fd);
        observed_generation_fd = -1;
    }
    observed_generation_present = false;
    observed_policy_generation_initialized = false;
    pthread_mutex_unlock(&policy_generation_file_lock);
}

/* The API writes a new opaque token after committing an xattr update.  Reading
 * it at resolve boundaries gives the next completed API request a happens-after
 * invalidation without caching a security decision indefinitely.
 *
 * 판정마다 불린다. 평소에는 stat 1번으로 "토큰 파일이 교체됐나" 만 보고, 교체됐을 때만
 * 내용을 읽어 지난번 토큰과 비교한다(토큰 형식·비교 의미는 이전과 같다). 쓰는 쪽은
 * 임시 파일 + rename 으로 교체하므로 갱신마다 inode 가 바뀐다. 마지막으로 읽은 파일의 fd 를
 * 보관해 그 inode 번호가 재사용되지 않게 한다(observed_generation_fd). */
static bool generation_stat_same(const struct stat *a, const struct stat *b)
{
    /* inode 가 같아도 제자리 덮어쓰기(printf > 파일)면 size·시각이 바뀐다 */
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
           a->st_size == b->st_size &&
           a->st_mtim.tv_sec == b->st_mtim.tv_sec &&
           a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
           a->st_ctim.tv_sec == b->st_ctim.tv_sec &&
           a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

static bool policy_cache_sync_external_generation(void)
{
    if (!policy_cache_enabled) {
        return false;
    }

    pthread_mutex_lock(&policy_generation_file_lock);

    /* 1) 빠른 경로: 지난번에 읽은 그 파일 그대로인지 stat 으로만 본다 */
    struct stat current;
    bool present;
    if (stat(policy_generation_file, &current) == 0) {
        present = true;
    } else if (errno == ENOENT) {
        present = false;
    } else {
        /* If the explicit invalidation source cannot be checked, bypass the
         * persistent cache for this decision rather than risk stale policy. */
        pthread_mutex_unlock(&policy_generation_file_lock);
        return false;
    }

    if (observed_policy_generation_initialized &&
        present == observed_generation_present &&
        (!present || generation_stat_same(&current, &observed_generation_stat))) {
        bool remembered_ready = observed_generation_ready;
        pthread_mutex_unlock(&policy_generation_file_lock);
        return remembered_ready;
    }

    /* 2) 느린 경로: 처음이거나 교체됨 → 내용을 읽는다 */
    generation_file_reads++;
    char token[sizeof(observed_policy_generation_token)] = {0};
    int fd = -1;
    struct stat opened;
    memset(&opened, 0, sizeof(opened));

    if (present) {
        fd = open(policy_generation_file, O_RDONLY | O_CLOEXEC);
        if (fd < 0 && errno != ENOENT) {
            pthread_mutex_unlock(&policy_generation_file_lock);
            return false;
        }
        /* fd < 0 && ENOENT: stat 과 open 사이에 지워졌다 → "파일 없음" 으로 처리 */
    }

    if (fd >= 0) {
        /* stat 과 open 사이에 교체됐을 수 있으므로, 실제로 읽는 파일의 신원을 fstat 으로 잡는다 */
        ssize_t length = -1;
        if (fstat(fd, &opened) == 0) {
            length = read(fd, token, sizeof(token) - 1);
        }
        if (length < 0) {
            /* 신원을 갱신하지 않으므로 다음 호출도 느린 경로로 다시 시도한다(fail-close 유지) */
            int saved_errno = errno;
            close(fd);
            errno = saved_errno;
            pthread_mutex_unlock(&policy_generation_file_lock);
            return false;
        }
        token[length] = '\0';
    }

    if (!observed_policy_generation_initialized) {
        snprintf(observed_policy_generation_token,
                 sizeof(observed_policy_generation_token), "%s", token);
        observed_policy_generation_initialized = true;
    } else if (strcmp(observed_policy_generation_token, token) != 0) {
        snprintf(observed_policy_generation_token,
                 sizeof(observed_policy_generation_token), "%s", token);
        /* Publish the in-process generation before another resolver can
         * observe the new token under this mutex. */
        policy_cache_invalidate("external_generation");
    }

    /* A writer publishes UPDATING before touching xattrs and COMMITTED after.
     * If it crashes in between, persistent reuse stays disabled indefinitely;
     * that failure mode is slower but cannot retain an old authorization. */
    bool ready = strncmp(token, "UPDATING:", strlen("UPDATING:")) != 0;

    /* 3) 신원 교체: 옛 fd 를 닫고 방금 읽은 파일의 fd 를 보관한다.
       새 fd 를 먼저 쥔 상태라 옛 inode 번호가 지금 읽은 파일에 재사용됐을 수는 없다. */
    if (observed_generation_fd >= 0) {
        close(observed_generation_fd);
    }
    observed_generation_fd = fd;                 /* 파일이 없으면 -1 */
    observed_generation_present = (fd >= 0);
    if (fd >= 0) {
        observed_generation_stat = opened;
    }
    observed_generation_ready = ready;

    pthread_mutex_unlock(&policy_generation_file_lock);
    return ready;
}

static struct cached_policy_data *cached_policy_data_build(
    const char *raw, size_t raw_size, bool *cacheable)
{
    size_t nonempty_lines = 0;
    char *scratch = malloc(raw_size + 1);

    if (scratch == NULL) {
        return NULL;
    }

    memcpy(scratch, raw, raw_size);
    scratch[raw_size] = '\0';
    char *saveptr = NULL;

    for (char *line = strtok_r(scratch, "\n", &saveptr);
         line != NULL; line = strtok_r(NULL, "\n", &saveptr)) {
        if (trim_spaces(line)[0] != '\0') {
            nonempty_lines++;
        }
    }
    free(scratch);

    bool parse_once = nonempty_lines <= POLICY_CACHE_MAX_PARSED_RULES;
    size_t allocation_size = sizeof(struct cached_policy_data) +
        (parse_once ? nonempty_lines * sizeof(ParsedPolicyLine) : 0);
    struct cached_policy_data *data = calloc(1, allocation_size);

    if (data == NULL) {
        return NULL;
    }

    data->raw = malloc(raw_size + 1);
    if (data->raw == NULL) {
        free(data);
        return NULL;
    }

    memcpy(data->raw, raw, raw_size);
    data->raw[raw_size] = '\0';
    data->refs = 1;
    data->raw_size = raw_size;
    data->rule_count = nonempty_lines;
    data->parsed = parse_once;
    data->accounted_bytes = allocation_size + raw_size + 1;
    *cacheable = parse_once && raw_size <= POLICY_CACHE_MAX_BLOB;

    if (!parse_once) {
        return data;
    }

    scratch = malloc(raw_size + 1);
    if (scratch == NULL) {
        cached_policy_data_free(data);
        return NULL;
    }
    memcpy(scratch, raw, raw_size);
    scratch[raw_size] = '\0';
    saveptr = NULL;
    size_t index = 0;

    for (char *line = strtok_r(scratch, "\n", &saveptr);
         line != NULL; line = strtok_r(NULL, "\n", &saveptr)) {
        line = trim_spaces(line);
        if (line[0] == '\0') {
            continue;
        }
        if (policy_parse_line(line, &data->rules[index]) != 0) {
            free(scratch);
            /* Preserve the legacy evaluator's handling of malformed or
             * oversized lines: cache only the immutable raw blob and parse it
             * again on each access instead of changing the policy result. */
            data->parsed = false;
            *cacheable = raw_size <= POLICY_CACHE_MAX_BLOB;
            return data;
        }
        index++;
        policy_cache_count(&policy_cache_counters.parsed_lines);
    }
    free(scratch);
    return data;
}

static int policy_node_cache_find_locked(const char *path, uint64_t hash,
                                         unsigned long generation)
{
    for (size_t i = 0; i < POLICY_NODE_CACHE_MAX_ENTRIES; i++) {
        struct policy_node_cache_entry *entry = &policy_node_cache[i];
        if (entry->occupied && entry->generation == generation &&
            entry->hash == hash && strcmp(entry->path, path) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static void policy_node_cache_insert(const char *path, uint64_t hash,
                                     unsigned long generation,
                                     struct cached_policy_data *data)
{
    size_t bytes = strlen(path) + 1 +
        (data != NULL ? data->accounted_bytes : 0);
    char *path_copy = strdup(path);

    if (path_copy == NULL) {
        return;
    }

    pthread_mutex_lock(&policy_cache_lock);
    if (generation != atomic_load_explicit(&policy_generation,
                                           memory_order_acquire) ||
        policy_node_cache_find_locked(path, hash, generation) >= 0 ||
        !policy_cache_make_room_locked(bytes)) {
        pthread_mutex_unlock(&policy_cache_lock);
        free(path_copy);
        return;
    }

    size_t slot = POLICY_NODE_CACHE_MAX_ENTRIES;
    unsigned long oldest = ULONG_MAX;
    for (size_t i = 0; i < POLICY_NODE_CACHE_MAX_ENTRIES; i++) {
        if (!policy_node_cache[i].occupied ||
            policy_node_cache[i].generation != generation) {
            slot = i;
            break;
        }
        if (policy_node_cache[i].lru < oldest) {
            oldest = policy_node_cache[i].lru;
            slot = i;
        }
    }

    if (policy_node_cache[slot].occupied) {
        policy_node_cache_clear_locked(slot);
        policy_cache_count(&policy_cache_counters.evictions);
    }
    if (data != NULL) {
        cached_policy_data_acquire_locked(data);
    }
    policy_node_cache[slot] = (struct policy_node_cache_entry) {
        .occupied = true,
        .hash = hash,
        .generation = generation,
        .lru = ++policy_cache_lru_clock,
        .path = path_copy,
        .data = data,
    };
    policy_cache_memory_bytes += bytes;
    pthread_mutex_unlock(&policy_cache_lock);
}

/* Returns 1 for a policy xattr, 0 for absent/empty, and -1 for fail-closed
 * lookup/allocation errors.  A non-NULL data result owns one reference. */
static int policy_node_data_acquire(const char *path,
                                    unsigned long generation,
                                    bool use_cache,
                                    struct policy_eval_context *eval_context,
                                    struct cached_policy_data **out_data)
{
    *out_data = NULL;
    uint64_t hash = policy_path_hash(path);

    if (eval_context != NULL && eval_context->profile != NULL) {
        eval_context->profile->node_evaluations++;
    }

    if (use_cache) {
        pthread_mutex_lock(&policy_cache_lock);
        int slot = policy_node_cache_find_locked(path, hash, generation);
        if (slot >= 0) {
            struct policy_node_cache_entry *entry = &policy_node_cache[slot];
            entry->lru = ++policy_cache_lru_clock;
            cached_policy_data_acquire_locked(entry->data);
            *out_data = entry->data;
            bool has_policy = entry->data != NULL;
            pthread_mutex_unlock(&policy_cache_lock);
            policy_cache_count(&policy_cache_counters.node_hits);
            return has_policy ? 1 : 0;
        }
        pthread_mutex_unlock(&policy_cache_lock);
    }

    policy_cache_count(&policy_cache_counters.node_misses);
    policy_cache_count(&policy_cache_counters.xattr_size_lookups);
    if (eval_context != NULL && eval_context->profile != NULL) {
        eval_context->profile->xattr_size_lookups++;
    }

    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        write_log("[POLICY_NODE] backing path too long path=%s", path);
        return -1;
    }

    errno = 0;
    ssize_t policy_size = lgetxattr(fullpath, POLICY_XATTR_NAME, NULL, 0);

    if (policy_size < 0) {
        if (errno == ENODATA || errno == ENOTSUP || errno == ENOENT) {
            if (use_cache) {
                policy_node_cache_insert(path, hash, generation, NULL);
            }
            return 0;
        }
        write_log("[POLICY_NODE] xattr size lookup failed path=%s errno=%d msg=%s",
                  path, errno, strerror(errno));
        return -1;
    }

    if (policy_size == 0) {
        if (use_cache) {
            policy_node_cache_insert(path, hash, generation, NULL);
        }
        return 0;
    }

    char *raw = malloc((size_t)policy_size + 1);
    if (raw == NULL) {
        write_log("[POLICY_NODE] allocation failed path=%s", path);
        return -1;
    }

    policy_cache_count(&policy_cache_counters.xattr_value_reads);
    if (eval_context != NULL && eval_context->profile != NULL) {
        eval_context->profile->xattr_value_reads++;
    }
    ssize_t result = lgetxattr(fullpath, POLICY_XATTR_NAME,
                               raw, (size_t)policy_size);
    if (result < 0) {
        write_log("[POLICY_NODE] xattr read failed path=%s errno=%d msg=%s",
                  path, errno, strerror(errno));
        free(raw);
        return -1;
    }
    raw[result] = '\0';

    bool cacheable = false;
    struct cached_policy_data *data =
        cached_policy_data_build(raw, (size_t)result, &cacheable);
    free(raw);
    if (data == NULL) {
        write_log("[POLICY_NODE] parse allocation failed path=%s", path);
        return -1;
    }

    if (use_cache && cacheable) {
        policy_node_cache_insert(path, hash, generation, data);
    }
    *out_data = data;
    return 1;
}

static int policy_route_cache_find_locked(const char *path, uint64_t hash,
                                          unsigned long generation)
{
    for (size_t i = 0; i < POLICY_ROUTE_CACHE_MAX_ENTRIES; i++) {
        struct policy_route_cache_entry *entry = &policy_route_cache[i];
        if (entry->occupied && entry->generation == generation &&
            entry->hash == hash && strcmp(entry->path, path) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static void policy_route_cache_insert(const char *path, uint64_t hash,
                                      unsigned long generation,
                                      const struct policy_route_snapshot *route)
{
    size_t path_size = strlen(path) + 1;
    size_t list_size = route->node_count * sizeof(uint16_t);
    size_t bytes = path_size + list_size * 2;
    char *path_copy = strdup(path);
    uint16_t *lengths = list_size != 0 ? malloc(list_size) : NULL;
    uint16_t *depths = list_size != 0 ? malloc(list_size) : NULL;

    if (path_copy == NULL || (list_size != 0 && (lengths == NULL || depths == NULL))) {
        free(path_copy);
        free(lengths);
        free(depths);
        return;
    }
    if (list_size != 0) {
        memcpy(lengths, route->path_lengths, list_size);
        memcpy(depths, route->depths, list_size);
    }

    pthread_mutex_lock(&policy_cache_lock);
    if (generation != atomic_load_explicit(&policy_generation,
                                           memory_order_acquire) ||
        policy_route_cache_find_locked(path, hash, generation) >= 0 ||
        !policy_cache_make_room_locked(bytes)) {
        pthread_mutex_unlock(&policy_cache_lock);
        free(path_copy);
        free(lengths);
        free(depths);
        return;
    }

    size_t slot = POLICY_ROUTE_CACHE_MAX_ENTRIES;
    unsigned long oldest = ULONG_MAX;
    for (size_t i = 0; i < POLICY_ROUTE_CACHE_MAX_ENTRIES; i++) {
        if (!policy_route_cache[i].occupied ||
            policy_route_cache[i].generation != generation) {
            slot = i;
            break;
        }
        if (policy_route_cache[i].lru < oldest) {
            oldest = policy_route_cache[i].lru;
            slot = i;
        }
    }
    if (policy_route_cache[slot].occupied) {
        policy_route_cache_clear_locked(slot);
        policy_cache_count(&policy_cache_counters.evictions);
    }
    policy_route_cache[slot] = (struct policy_route_cache_entry) {
        .occupied = true,
        .hash = hash,
        .generation = generation,
        .lru = ++policy_cache_lru_clock,
        .path = path_copy,
        .node_count = route->node_count,
        .path_lengths = lengths,
        .depths = depths,
    };
    policy_cache_memory_bytes += bytes;
    pthread_mutex_unlock(&policy_cache_lock);
}

static bool policy_route_acquire(const char *path, unsigned long generation,
                                 bool use_cache,
                                 struct policy_eval_context *eval_context,
                                 struct policy_route_snapshot *route)
{
    memset(route, 0, sizeof(*route));
    uint64_t hash = policy_path_hash(path);

    if (use_cache) {
        pthread_mutex_lock(&policy_cache_lock);
        int slot = policy_route_cache_find_locked(path, hash, generation);
        if (slot >= 0) {
            struct policy_route_cache_entry *entry = &policy_route_cache[slot];
            entry->lru = ++policy_cache_lru_clock;
            route->node_count = entry->node_count;
            if (entry->node_count != 0) {
                memcpy(route->path_lengths, entry->path_lengths,
                       entry->node_count * sizeof(uint16_t));
                memcpy(route->depths, entry->depths,
                       entry->node_count * sizeof(uint16_t));
            }
            pthread_mutex_unlock(&policy_cache_lock);
            policy_cache_count(&policy_cache_counters.route_hits);
            return true;
        }
        pthread_mutex_unlock(&policy_cache_lock);
    }

    policy_cache_count(&policy_cache_counters.route_misses);
    char current_path[PATH_MAX];
    snprintf(current_path, sizeof(current_path), "%s", path);
    bool reached_root = false;

    for (int depth = 0; depth < POLICY_ROUTE_MAX_DEPTH; depth++) {
        if (eval_context != NULL && eval_context->profile != NULL) {
            eval_context->profile->resolve_nodes++;
        }
        struct cached_policy_data *data = NULL;
        int state = policy_node_data_acquire(current_path, generation,
                                             use_cache, eval_context, &data);
        cached_policy_data_release(data);

        if (state < 0) {
            route->error = true;
            route->error_path_length = (uint16_t)strlen(current_path);
            route->error_depth = (uint16_t)depth;
            return false;
        }
        if (state > 0) {
            route->path_lengths[route->node_count] =
                (uint16_t)strlen(current_path);
            route->depths[route->node_count] = (uint16_t)depth;
            route->node_count++;
        }

        if (strcmp(current_path, "/") == 0) {
            reached_root = true;
            break;
        }
        char *last_slash = strrchr(current_path, '/');
        if (last_slash == NULL) {
            break;
        }
        if (last_slash == current_path) {
            current_path[1] = '\0';
        } else {
            *last_slash = '\0';
        }
    }

    if (!reached_root) {
        /* Never cache or authorize from a partial ancestor route. */
        route->error = true;
        route->error_path_length = (uint16_t)strlen(current_path);
        route->error_depth = UINT16_MAX;
        write_log("[POLICY_ROUTE] root was not reached path=%s", path);
        return false;
    }

    if (use_cache) {
        policy_route_cache_insert(path, hash, generation, route);
    }
    return true;
}

/*
 * 하나의 파일 또는 폴더 노드에 직접 등록된 정책만 평가한다.
 * 같은 노드에 여러 정책이 존재하면 우선순위가 높은 정책을 반환한다.
 * eval_context 가 있으면 같은 readdir 의 snapshot·시간·계측기를 공유한다.
 */
static int evaluate_policy_node_cached(
    const char *path, char *out_action, struct policy_eval_context *eval_context,
    unsigned long generation, bool use_cache)
{
    struct cached_policy_data *data = NULL;
    int node_state = policy_node_data_acquire(path, generation, use_cache,
                                              eval_context, &data);

    if (node_state < 0) {
        return POLICY_DENY;
    }
    if (node_state == 0) {
        return POLICY_ALLOW;
    }

    /* 시간을 못 읽어도 계속 간다. 시간 조건이 없는 줄은 그대로 평가된다. */
    int current_hour = -1;
    int current_minute = -1;
    int iso_weekday = -1;

    if (policy_eval_context_time(eval_context, &current_hour, &current_minute,
                                 &iso_weekday) != 0) {
        write_log("[POLICY_NODE] time lookup failed path=%s", path);
    }

    write_policy_trace("[POLICY_NODE] path=%s time=%02d:%02d weekday=%d "
                       "raw_xattr=%s", path, current_hour, current_minute,
                       iso_weekday, data->raw);

    /* 문맥은 노드당 한 번만 뜬다. readdir 은 eval_context 로 항목 전체에 재사용한다. */
    Context local_context_snapshot;
    const Context *context = NULL;

    if (eval_context != NULL) {
        context = policy_eval_context_snapshot(eval_context);
    } else if (shm_snapshot(&local_context_snapshot) == 0) {
        context = &local_context_snapshot;
    }

    if (context == NULL) {
        write_log("[POLICY_NODE] context snapshot failed path=%s", path);
    }

    int best_status = POLICY_ALLOW;
    int best_rank = 0;

    char best_action[64];
    memset(best_action, 0, sizeof(best_action));

    if (data->parsed) {
        for (size_t i = 0; i < data->rule_count; i++) {
            if (eval_context != NULL && eval_context->profile != NULL) {
                eval_context->profile->policy_lines++;
            }

            char local_action[64];
            memset(local_action, 0, sizeof(local_action));

            int status = policy_eval_parsed_line_at(
                &data->rules[i], current_hour, current_minute, iso_weekday,
                context, local_action, sizeof(local_action));

            /* 문맥 갱신시간 초과는 SHOW/HIDE 등의 일반 정책 우선순위보다 먼저 적용한다. */
            if (status == POLICY_DENY &&
                strcmp(local_action, POLICY_ACTION_CONTEXT_TIMEOUT) == 0) {
                snprintf(out_action, 64, "%s", local_action);
                write_log("[POLICY_NODE] context timeout path=%s", path);
                cached_policy_data_release(data);
                return POLICY_DENY;
            }
            int rank = policy_severity(status);

            if (status != POLICY_ALLOW &&
                rank > best_rank) {
                best_status = status;
                best_rank = rank;

                snprintf(best_action,
                         sizeof(best_action),
                         "%s",
                         local_action);
            }
        }
    } else {
        /* Oversized/many-rule xattrs are deliberately not parsed into the
         * bounded cache.  Preserve legacy semantics for this rare path. */
        char *policy_buf = strdup(data->raw);
        if (policy_buf == NULL) {
            cached_policy_data_release(data);
            return POLICY_DENY;
        }
        char *line_saveptr = NULL;
        for (char *line = strtok_r(policy_buf, "\n", &line_saveptr);
             line != NULL; line = strtok_r(NULL, "\n", &line_saveptr)) {
            line = trim_spaces(line);
            if (line[0] == '\0') {
                continue;
            }
            if (eval_context != NULL && eval_context->profile != NULL) {
                eval_context->profile->policy_lines++;
            }
            char local_action[64] = {0};
            int status = policy_eval_line_at(line, current_hour, current_minute,
                                             iso_weekday, context, local_action,
                                             sizeof(local_action));
            if (status == POLICY_DENY &&
                strcmp(local_action, POLICY_ACTION_CONTEXT_TIMEOUT) == 0) {
                snprintf(out_action, 64, "%s", local_action);
                write_log("[POLICY_NODE] context timeout path=%s", path);
                free(policy_buf);
                cached_policy_data_release(data);
                return POLICY_DENY;
            }
            int rank = policy_severity(status);
            if (status != POLICY_ALLOW && rank > best_rank) {
                best_status = status;
                best_rank = rank;
                snprintf(best_action, sizeof(best_action), "%s", local_action);
            }
        }
        free(policy_buf);
    }

    if (best_status != POLICY_ALLOW) {
        snprintf(out_action,
                 64,
                 "%s",
                 best_action);

        write_policy_trace("[POLICY_NODE_RESULT] path=%s status=%d action=%s",
                           path,
                           best_status,
                           best_action);
    }

    cached_policy_data_release(data);

    return best_status;
}

static int __attribute__((unused))
evaluate_policy_node(const char *path, char *out_action)
{
    bool force_uncached = false;
    for (;;) {
        bool use_cache = policy_cache_sync_external_generation();
        if (force_uncached) {
            use_cache = false;
        }
        unsigned long start_policy_generation =
            atomic_load_explicit(&policy_generation, memory_order_acquire);
        unsigned long start_context_generation =
            atomic_load_explicit(&ctx_generation, memory_order_acquire);
        struct policy_eval_context eval_context;
        policy_eval_context_reset(&eval_context, NULL);

        int status = evaluate_policy_node_cached(
            path, out_action, &eval_context, start_policy_generation, use_cache);

        bool end_cache_ready = policy_cache_sync_external_generation();
        if (use_cache && !end_cache_ready) {
            force_uncached = true;
            continue;
        }
        if (start_policy_generation ==
                atomic_load_explicit(&policy_generation, memory_order_acquire) &&
            start_context_generation ==
                atomic_load_explicit(&ctx_generation, memory_order_acquire)) {
            return status;
        }
    }
}

/*
 * 대상 경로부터 부모 경로, 루트 경로 순서로 정책을 탐색한다.
 * 가장 가까운 경로에서 발견된 유효 정책을 반환한다.
 */
static int resolve_policy_with_context(const char *path,
                                       char *out_action,
                                       bool *matched_at_self,
                                       struct policy_eval_context *eval_context,
                                       bool force_uncached)
{
    if (path == NULL || path[0] != '/') {
        return POLICY_ALLOW;
    }
    if (strlen(path) >= PATH_MAX) {
        snprintf(out_action, 64, "%s", "DENY_ACCESS");
        return POLICY_DENY;
    }

    if (matched_at_self != NULL) {
        *matched_at_self = false;
    }


    struct policy_eval_context local_eval_context;
    struct policy_eval_context *active_context = eval_context;
    if (active_context == NULL) {
        active_context = &local_eval_context;
    }

    for (;;) {
        bool use_cache = policy_cache_sync_external_generation();
        if (force_uncached) {
            use_cache = false;
        }
        unsigned long start_policy_generation =
            atomic_load_explicit(&policy_generation, memory_order_acquire);
        unsigned long start_context_generation =
            atomic_load_explicit(&ctx_generation, memory_order_acquire);

        if (eval_context == NULL) {
            policy_eval_context_reset(active_context, NULL);
        }

        struct policy_route_snapshot route;
        policy_route_acquire(path, start_policy_generation, use_cache,
                             active_context, &route);

        int final_status = POLICY_ALLOW;
        int final_depth = -1;
        char final_path[PATH_MAX] = {0};
        char final_action[64] = {0};
        char current_path[PATH_MAX];

        for (size_t i = 0; i < route.node_count; i++) {
            size_t path_length = route.path_lengths[i];
            memcpy(current_path, path, path_length);
            current_path[path_length] = '\0';

            char local_action[64] = {0};
            int status = evaluate_policy_node_cached(
                current_path, local_action, active_context,
                start_policy_generation, use_cache);
            if (status != POLICY_ALLOW) {
                final_status = status;
                final_depth = route.depths[i];
                snprintf(final_path, sizeof(final_path), "%s", current_path);
                snprintf(final_action, sizeof(final_action), "%s", local_action);
                break;
            }
        }

        if (final_status == POLICY_ALLOW && route.error) {
            size_t path_length = route.error_path_length;
            memcpy(final_path, path, path_length);
            final_path[path_length] = '\0';
            final_status = POLICY_DENY;
            final_depth = route.error_depth;
            snprintf(final_action, sizeof(final_action), "%s", "DENY_ACCESS");
        }

        /* Re-read the explicit token at the decision boundary.  A generation
         * change during traversal discards the mixed snapshot and retries. */
        bool end_cache_ready = policy_cache_sync_external_generation();
#ifdef CAAFS_TESTING
        if (resolve_after_traversal_hook != NULL) {
            resolve_after_traversal_hook();
            end_cache_ready = policy_cache_sync_external_generation();
        }
#endif
        if (use_cache && !end_cache_ready) {
            force_uncached = true;
            if (eval_context != NULL) {
                policy_eval_context_reset(active_context, active_context->profile);
            }
            continue;
        }
        if (start_policy_generation !=
                atomic_load_explicit(&policy_generation, memory_order_acquire) ||
            start_context_generation !=
                atomic_load_explicit(&ctx_generation, memory_order_acquire)) {
            if (eval_context != NULL) {
                policy_eval_context_reset(active_context, active_context->profile);
            }
            continue;
        }

        if (final_status != POLICY_ALLOW) {
            snprintf(out_action, 64, "%s", final_action);
            if (matched_at_self != NULL) {
                *matched_at_self = (final_depth == 0);
            }
            write_policy_trace("[POLICY_RESOLVE] target=%s matched=%s "
                               "depth=%d status=%d action=%s",
                               path, final_path, final_depth,
                               final_status, final_action);
            return final_status;
        }

        write_policy_trace("[POLICY_RESOLVE] target=%s matched=none status=0",
                           path);
        return POLICY_ALLOW;
    }
}

static int resolve_policy(const char *path,
                          char *out_action,
                          bool *matched_at_self)
{
    return resolve_policy_with_context(path, out_action, matched_at_self,
                                       NULL, false);
}

static int policy_blocks_modification(int status)
{
    return status == POLICY_DENY ||
           status == POLICY_DENY_HIDE ||
           status == POLICY_READ_ONLY;
}

static int check_modification_policy(const char *operation,
                                     const char *path)
{
    char action[64];
    memset(action, 0, sizeof(action));

    int status = resolve_policy(path,
                                action,
                                NULL);

    if (!policy_blocks_modification(status)) {
        return 0;
    }

    write_log("[BLOCK] op=%s path=%s status=%d action=%s",
              operation,
              path,
              status,
              action);

    if (status == POLICY_READ_ONLY) {
        notify_external("read_only_BLOCK", path);
    } else {
        /* 판정 액션을 그대로 보낸다 — 문맥 갱신시간 초과(CONTEXT_TIMEOUT)와
           정책 차단이 팝업에서 갈린다. */
        notify_external(action[0] != '\0' ? action : "DENY_ACCESS", path);
    }

    return -EACCES;
}


/*===========================================================================
 * 복사 시 정책 승계
 *
 *   cp 나 파일 관리자 붙여넣기는 데몬 눈에 "원본 열기 → 새 파일 만들기 → 쓰기" 로만
 *   보인다. 원본과 사본을 잇는 정보가 커널에서 내려오지 않기 때문에(copy_file_range
 *   로 내려올 때만 예외), 같은 프로세스가 연달아 한 일이라는 점으로 이어 붙인다.
 *
 *     caf_open   정책이 있는 파일을 읽기로 열면 → 그 정책을 pid 와 함께 적어 둔다
 *     caf_create 같은 pid 가 TTL 안에 만든 새 파일에 → 적어 둔 정책을 붙인다
 *===========================================================================*/

#define COPY_HINT_SLOTS   8       /* 동시에 기억할 프로세스 수 — pid 당 1칸 */
#define COPY_HINT_TTL_SEC 5       /* 이보다 오래된 기록은 남의 작업으로 본다 */
#define COPY_HINT_MAX     4096    /* 기억할 정책 원문의 최대 길이 */

struct copy_hint {
    pid_t  pid;                       /* 원본을 연 프로세스 */
    time_t ts;                        /* 연 시각 — TTL 판정에 쓴다 */
    size_t len;                       /* 정책 원문 길이 (문자열이 아닐 수 있다) */
    char   policy[COPY_HINT_MAX];     /* 원본의 user.cafs.policy 원문 */
};

static struct copy_hint copy_hints[COPY_HINT_SLOTS];

/* 이 호출을 한 프로세스의 pid. FUSE 요청 밖에서 부르면(단위 테스트) 0 을 준다. */
static pid_t copy_hint_caller_pid(void)
{
    struct fuse_context *ctx = fuse_get_context();

    return ctx ? ctx->pid : 0;                     /* 0 이면 이어붙일 근거가 없다는 뜻 */
}

/* 누가 열었는지 external_app 에 알린다 — deny 시 그 앱 창을 닫는 데 쓴다
   (plans/PLAN_deny닫기_pid추적_2026-11-01.md). 기존 팝업 소켓·구조체를 그대로 쓴다.
   pid 는 스레드 id 일 수 있다(2026-11-02 우분투 확인 — eog·evince 는 작업 스레드로 연다).
   프로세스 id 변환·중복 정리는 받는 쪽이 한다 — /proc 을 읽는 일을 open 마다 하지 않으려고. */
static void open_notify(const char *path)
{
    pid_t pid = copy_hint_caller_pid();            /* FUSE 요청 밖(단위 테스트)이면 0 */
    char opcode[20];                               /* DGRAM_External.ops 크기 */

    if (pid <= 0) {
        return;
    }
    snprintf(opcode, sizeof(opcode), "OPENED:%d", (int)pid);
    notify_external(opcode, path);                 /* 소켓이 O_NONBLOCK — open 을 막지 않는다 */
}
static pthread_mutex_t copy_hints_lock = PTHREAD_MUTEX_INITIALIZER;

/* 정책이 걸린 파일을 열었을 때 그 정책을 pid 와 함께 적어 둔다.
   fullpath: 백업 디렉터리 기준 실제 경로 */
static void copy_hint_remember(const char *fullpath)
{
    char buf[COPY_HINT_MAX];
    ssize_t len = lgetxattr(fullpath, POLICY_XATTR_NAME, buf, sizeof(buf));

    if (len <= 0) {
        return;                                    /* 정책이 없거나 너무 길다 — 기억할 것 없음 */
    }

    pid_t  pid = copy_hint_caller_pid();

    if (pid == 0) {
        return;                                    /* 호출자를 모르면 이어붙이지 않는다 */
    }

    time_t now = time(NULL);

    pthread_mutex_lock(&copy_hints_lock);

    int slot = 0;                                  /* 못 고르면 0번을 덮어쓴다 */
    time_t oldest = copy_hints[0].ts;

    for (int i = 0; i < COPY_HINT_SLOTS; i++) {
        if (copy_hints[i].pid == pid) {            /* ① 같은 pid 칸이 있으면 그 자리를 갱신 */
            slot = i;
            break;
        }

        if (copy_hints[i].pid == 0 ||
            now - copy_hints[i].ts > COPY_HINT_TTL_SEC) {
            slot = i;                              /* ② 빈 칸이나 만료된 칸 */
            break;
        }

        if (copy_hints[i].ts < oldest) {           /* ③ 다 찼으면 가장 오래된 칸 */
            oldest = copy_hints[i].ts;
            slot = i;
        }
    }

    copy_hints[slot].pid = pid;
    copy_hints[slot].ts  = now;
    copy_hints[slot].len = (size_t)len;
    memcpy(copy_hints[slot].policy, buf, (size_t)len);

    pthread_mutex_unlock(&copy_hints_lock);
}

/* 새로 만든 파일에 직전에 읽은 원본의 정책을 붙인다.
   path: 마운트 기준 경로(로그용) / fullpath: 백업 기준 실제 경로 */
static void copy_hint_apply(const char *path, const char *fullpath)
{
    char   policy[COPY_HINT_MAX] = {0};
    size_t len = 0;

    pid_t  pid = copy_hint_caller_pid();

    if (pid == 0) {
        return;                                    /* 호출자를 모르면 이어붙이지 않는다 */
    }

    time_t now = time(NULL);

    pthread_mutex_lock(&copy_hints_lock);

    for (int i = 0; i < COPY_HINT_SLOTS; i++) {
        if (copy_hints[i].pid != pid) {
            continue;
        }

        if (now - copy_hints[i].ts <= COPY_HINT_TTL_SEC) {
            len = copy_hints[i].len;
            memcpy(policy, copy_hints[i].policy, len);
        }

        copy_hints[i].pid = 0;                     /* 한 번 쓰면 비운다 — 다음 파일에 또 붙지 않게 */
        break;
    }

    pthread_mutex_unlock(&copy_hints_lock);

    if (len == 0) {
        return;                                    /* 이어붙일 원본이 없다 — 그냥 새 파일이다 */
    }

    if (lsetxattr(fullpath, POLICY_XATTR_NAME, policy, len, 0) == 0) {
        policy_cache_invalidate("copy_hint_policy");
        write_log("[POLICY_COPY] path=%s size=%zu", path, len);
    } else {
        write_log("[POLICY_COPY] failed path=%s errno=%d msg=%s",
                  path, errno, strerror(errno));
    }
}

/*===========================================================================
 * 저장 시 정책 보존
 *
 *   편집기(LibreOffice·gedit 등)는 원본을 직접 덮어쓰지 않고
 *
 *     ① 같은 폴더에 임시 파일 생성 (예: lu102081pfc9.tmp)
 *     ② 새 내용을 임시 파일에 기록
 *     ③ rename(임시 → 원본 이름)   ← 원본 inode 는 버려지고 임시 inode 가 이름을 차지
 *
 *   으로 저장한다(안전 저장). xattr 은 inode 에 붙어 있어서 ③ 뒤 원본 이름에는
 *   정책 없는 새 inode 가 남는다 — 저장 한 번에 deny 보호가 풀린다.
 *   copy_hint(TTL 5초)는 문서를 연 뒤 편집하는 동안 이미 만료돼 있어 못 막는다
 *   (2026-10-13 우분투 실측 — 열기 15:10:29, 임시 파일 생성 15:10:39).
 *   그래서 ③ 직전에 덮어쓰이는 파일의 정책을 들어오는 파일에 옮겨 붙인다.
 *
 *   의도된 부수 효과(2026-10-13 확정): 정책 없는 파일로 정책 있는 파일을
 *   mv 덮어쓰기해도 결과 파일은 덮어쓰인 파일의 정책을 물려받는다.
 *   데몬은 편집기 저장과 mv 를 구분할 수 없고, 보호가 늘어나는 방향이라 수용한다.
 *===========================================================================*/

/* rename 직전에 덮어쓰일 파일(to)의 정책을 들어올 파일(from)에 옮겨 붙인다.
   반환: 0 = 옮겼거나 옮길 필요 없음 / 음수 errno = 옮기기 실패 → 호출자는 rename 을 거부한다
   path_*: 마운트 기준 경로(로그용) / full_*: 백업 기준 실제 경로 */
static int rename_keep_policy(const char *path_from, const char *path_to,
                              const char *full_from, const char *full_to)
{
    struct stat st_from, st_to;

    /* 1) 대상 확인 — 일반 파일이 일반 파일을 덮어쓰는 경우만 다룬다.
          대상이 없으면 새 이름으로 옮기는 평범한 rename 이고,
          디렉터리는 편집기 저장과 무관하다. */
    if (lstat(full_to, &st_to) == -1 || !S_ISREG(st_to.st_mode)) {
        return 0;                                  /* 대상 없음(ENOENT 포함)·디렉터리 → 할 일 없음 */
    }
    if (lstat(full_from, &st_from) == -1 || !S_ISREG(st_from.st_mode)) {
        return 0;                                  /* 원본 확인 실패는 뒤의 rename() 이 errno 로 알린다 */
    }

    /* 2) 덮어쓰일 파일의 정책 크기를 본다. 정책이 없으면 평범한 rename 이다. */
    ssize_t to_size = lgetxattr(full_to, POLICY_XATTR_NAME, NULL, 0);
    if (to_size == -1) {
        if (errno == ENODATA || errno == ENOTSUP) {
            return 0;                              /* 정책 없음 / xattr 미지원 파일시스템 → 지킬 것 없음 */
        }
        write_log("[POLICY_KEEP] failed read to=%s errno=%d msg=%s",
                  path_to, errno, strerror(errno));
        return -EIO;                               /* 정책 유무를 모르면 덮어쓰지 않는다(fail-close) */
    }
    if (to_size == 0) {
        return 0;                                  /* 빈 정책 — 옮길 내용 없음 */
    }

    /* 3) 들어오는 파일에 이미 정책이 있으면 그 정책이 이긴다.
          예: mv 보호A 보호B → 결과는 보호A 의 정책. 옮겨 온 파일의 의도를 존중한다. */
    if (lgetxattr(full_from, POLICY_XATTR_NAME, NULL, 0) >= 0) {
        return 0;                                  /* from 자체 정책 유지 */
    }
    if (errno != ENODATA) {
        write_log("[POLICY_KEEP] failed read from=%s errno=%d msg=%s",
                  path_from, errno, strerror(errno));
        return -EIO;                               /* from 상태를 모르면 덮어쓰지 않는다(fail-close) */
    }

    /* 4) 덮어쓰일 파일의 정책 원문을 읽어 들어올 파일에 그대로 붙인다.
          정책 길이 상한이 없으므로(evaluate_policy_node 와 같음) 크기만큼 잡는다. */
    char *policy = malloc((size_t)to_size);
    if (policy == NULL) {
        return -ENOMEM;                            /* 메모리 부족 → 정책을 못 옮기니 rename 도 거부 */
    }

    ssize_t len = lgetxattr(full_to, POLICY_XATTR_NAME, policy, (size_t)to_size);
    if (len < 0 ||                                 /* 두 번 읽는 사이 정책이 커졌으면 ERANGE */
        lsetxattr(full_from, POLICY_XATTR_NAME, policy, (size_t)len, 0) == -1) {
        write_log("[POLICY_KEEP] failed copy from=%s to=%s errno=%d msg=%s",
                  path_from, path_to, errno, strerror(errno));
        free(policy);
        return -EIO;                               /* 보호를 잃느니 저장을 실패시킨다(fail-close) */
    }

    free(policy);

    /* 5) 정책 파싱 캐시를 버리고, copy_hint 의 [POLICY_COPY] 와 구분되는 로그를 남긴다. */
    policy_cache_invalidate("rename_keep_policy");
    write_log("[POLICY_KEEP] from=%s to=%s size=%zd", path_from, path_to, len);
    return 0;
}

/*===========================================================================
 * FUSE 콜백 함수
 *===========================================================================*/

static void *caf_init(struct fuse_conn_info *conn,
                      struct fuse_config *cfg)
{
    (void)conn;

    cfg->entry_timeout = 0;
    cfg->attr_timeout = 0;
    cfg->negative_timeout = 0;

    mkdir(rootdir, 0755);

    setlocale(LC_ALL, "");

    /* 외부 파이썬 팝업용 소켓 */
    external_fd = socket(AF_UNIX,
                         SOCK_DGRAM,
                         0);

    if (external_fd >= 0) {
        fcntl(external_fd,
              F_SETFL,
              O_NONBLOCK);

        memset(&external_dst_addr,
               0,
               sizeof(external_dst_addr));

        external_dst_addr.sun_family = AF_UNIX;

        strncpy(external_dst_addr.sun_path,
                EXT_SOCK_PATH,
                sizeof(external_dst_addr.sun_path) - 1);
    }

    /* 캐시 갱신용 소켓 */
    refresh_fd = socket(AF_UNIX,
                        SOCK_DGRAM,
                        0);

    if (refresh_fd >= 0) {
        memset(&refresh_addr,
               0,
               sizeof(refresh_addr));

        refresh_addr.sun_family = AF_UNIX;

        strncpy(refresh_addr.sun_path,
                "/tmp/caafs.sock",
                sizeof(refresh_addr.sun_path) - 1);
    }

    shm_attach();

    /* 방 조건은 3상태(직전 유지)가 필요해 상태를 가진 데몬의 판정 함수를 쓴다 */
    policy_set_room_judge(daemon_room_judge);

    if (tail_trace_attach_shared_reader() != 0 && tail_trace_enabled()) {
        write_log("[TRACE] trace shared memory attach failed; trace is incomplete");
    }

    int thread_result = pthread_create(&ctx_watch_tid,
                                       NULL,
                                       ctx_watch,
                                       NULL);

    if (thread_result == 0) {
        ctx_watch_started = 1;
    } else {
        write_log("[ERROR] pthread_create failed result=%d",
                  thread_result);
    }

    write_log("op=init path=/ result=0");

    return NULL;
}

static void caf_destroy(void *private_data)
{
    (void)private_data;

    if (ctx_watch_started) {
        pthread_cancel(ctx_watch_tid);
        pthread_join(ctx_watch_tid, NULL);
        ctx_watch_started = 0;
    }

    if (external_fd >= 0) {
        close(external_fd);
        external_fd = -1;
    }

    if (refresh_fd >= 0) {
        close(refresh_fd);
        refresh_fd = -1;
    }

    if (shm_context != NULL) {
        munmap(shm_context, sizeof(Context));
        shm_context = NULL;
    }

    if (shm_sema != NULL) {
        sem_close(shm_sema);
        shm_sema = NULL;
    }

    tail_trace_close();
    policy_cache_destroy();

    write_log("op=destroy path=/ result=0");
}

static int caf_getattr(const char *path,
                       struct stat *stbuf,
                       struct fuse_file_info *fi)
{
    (void)fi;

    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        return path_result;
    }

    int result = lstat(fullpath, stbuf);

    if (result == -1) {
        result = -errno;
        log_result("getattr", path, result);
        return result;
    }

    /* 숨김 대상이면 없는 파일로 답한다. 폴더 자신에게 걸린 정책은 그 폴더를
       숨기지 않고 내부 항목에만 상속한다(readdir 과 같은 규칙). */
    char action[64] = {0};
    bool matched_at_self = false;
    int status = resolve_policy(path, action, &matched_at_self);

    if ((status == POLICY_HIDE || status == POLICY_DENY_HIDE) &&
        !(S_ISDIR(stbuf->st_mode) && matched_at_self)) {
        write_log("[HIDE] op=getattr path=%s", path);
        return -ENOENT;
    }

    result = 0;

    log_op_result("getattr", path, result);    /* 성공 줄 — 기본 꺼짐 */

    return result;
}

static int caf_opendir(const char *path,
                       struct fuse_file_info *fi)
{
    (void)fi;

    /* 상속으로 숨겨진 폴더는 열 수 없다. 폴더 자신에게 걸린 정책은 예외. */
    char action[64] = {0};
    bool matched_at_self = false;
    int status = resolve_policy(path, action, &matched_at_self);

    if ((status == POLICY_HIDE || status == POLICY_DENY_HIDE) &&
        !matched_at_self) {
        write_log("[HIDE] op=opendir path=%s", path);
        return -ENOENT;
    }

    /* deny(숨김 아님) 폴더는 열 수 없다 — 열리면 안의 파일명·개수가 드러난다.
       자기 정책·상속 모두 해당. 팝업은 보내지 않는다: Nautilus 가 목록 보기에서
       하위 폴더 항목 수를 세려고 opendir 를 불러 팝업이 쏟아지기 때문이다. */
    if (status == POLICY_DENY) {
        write_log("[BLOCK] op=opendir path=%s status=%d action=%s",
                  path, status, action);
        return -EACCES;
    }

    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        return path_result;
    }

    DIR *directory = opendir(fullpath);

    if (directory == NULL) {
        int result = -errno;

        log_result("opendir", path, result);

        return result;
    }

    closedir(directory);

    log_op_result("opendir", path, 0);         /* 성공 줄 — 기본 꺼짐 */

    return 0;
}

static int caf_readdir(const char *path,
                       void *buf,
                       fuse_fill_dir_t filler,
                       off_t offset,
                       struct fuse_file_info *fi,
                       enum fuse_readdir_flags flags)
{
    (void)offset;
    (void)fi;
    (void)flags;

    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        return path_result;
    }

    DIR *directory = opendir(fullpath);

    if (directory == NULL) {
        return -errno;
    }

    struct dirent *entry;
    struct readdir_profile profile;
    struct readdir_profile *profile_ptr = NULL;

    if (readdir_profile_enabled) {
        memset(&profile, 0, sizeof(profile));
        profile_ptr = &profile;
    }

    /* 이 캐시는 FUSE readdir 호출을 벗어나지 않는다. 따라서 다음 호출은 파일 생성·삭제·
       rename·백업 경로 xattr 변경을 항상 다시 관측한다. */
    struct policy_eval_context eval_context;
    policy_eval_context_reset(&eval_context, profile_ptr);

    unsigned long cached_generation = ctx_generation;
    bool cached_policy_cache_ready = policy_cache_sync_external_generation();
    unsigned long cached_policy_generation =
        atomic_load_explicit(&policy_generation, memory_order_acquire);
    bool parent_policy_cached = false;
    int parent_status = POLICY_ALLOW;
    char parent_action[64] = {0};
    unsigned long cached_parent_xattr_size = 0;
    unsigned long cached_parent_xattr_read = 0;
    unsigned long cached_parent_policy_lines = 0;
    unsigned long cached_parent_resolve_nodes = 0;
#ifdef CAAFS_TESTING
    bool readdir_test_hook_pending = true;
#endif

    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            struct stat st;
            memset(&st, 0, sizeof(st));

            st.st_ino = entry->d_ino;
            st.st_mode = entry->d_type << 12;

            if (filler(buf,
                       entry->d_name,
                       &st,
                       0,
                       0)) {
                break;
            }

            continue;
        }

        if (profile_ptr != NULL) {
            profile_ptr->entries++;
        }

        char childpath[PATH_MAX];

        if (strcmp(path, "/") == 0) {
            snprintf(childpath,
                     sizeof(childpath),
                     "/%s",
                     entry->d_name);
        } else {
            snprintf(childpath,
                     sizeof(childpath),
                     "%s/%s",
                     path,
                     entry->d_name);
        }

        char action[64];
        bool matched_at_self = false;
        int status = POLICY_ALLOW;
        bool force_uncached = false;

        /* 문맥 감시 스레드가 세대를 올린 순간에는 부모 캐시·snapshot·시간을 함께
           버리고 현재 항목을 처음부터 다시 판단한다. */
        for (;;) {
            unsigned long observed_generation = ctx_generation;
            bool observed_policy_cache_ready =
                policy_cache_sync_external_generation();
            if (force_uncached) {
                observed_policy_cache_ready = false;
            }
            unsigned long observed_policy_generation =
                atomic_load_explicit(&policy_generation, memory_order_acquire);

            if (observed_generation != cached_generation ||
                observed_policy_generation != cached_policy_generation ||
                observed_policy_cache_ready != cached_policy_cache_ready) {
                cached_generation = observed_generation;
                cached_policy_generation = observed_policy_generation;
                cached_policy_cache_ready = observed_policy_cache_ready;
                parent_policy_cached = false;
                memset(parent_action, 0, sizeof(parent_action));
                policy_eval_context_reset(&eval_context, profile_ptr);

                if (profile_ptr != NULL) {
                    profile_ptr->context_refreshes++;
                }
            }

            /* 시간 조건도 부모 정책 결과에 영향을 준다. 이미 시간 의존 정책을 한 번
               평가했다면 시간 경계에서 부모 캐시만 즉시 다시 계산한다. */
            if (eval_context.time_attempted) {
                int observed_hour = 0;
                int observed_minute = 0;
                int observed_weekday = 1;

                if (get_current_time(&observed_hour,
                                     &observed_minute,
                                     &observed_weekday) == 0 &&
                    (observed_hour != eval_context.current_hour ||
                     observed_minute != eval_context.current_minute ||
                     observed_weekday != eval_context.iso_weekday)) {
                    eval_context.current_hour = observed_hour;
                    eval_context.current_minute = observed_minute;
                    eval_context.iso_weekday = observed_weekday;
                    parent_policy_cached = false;
                    memset(parent_action, 0, sizeof(parent_action));
                }
            }

            memset(action, 0, sizeof(action));
            matched_at_self = false;

            /* 자식 자신의 정책은 항상 먼저 평가한다. show·auto_run·hide·deny+hide
               우선순위와 "자식이 조상 탐색을 끊는다"는 기존 규칙을 그대로 보존한다. */
            struct readdir_profile before_child;
            if (profile_ptr != NULL) {
                before_child = *profile_ptr;
            }
            status = evaluate_policy_node_cached(
                childpath, action, &eval_context, cached_policy_generation,
                cached_policy_cache_ready);

            if (profile_ptr != NULL) {
                profile_ptr->legacy_xattr_size_lookups +=
                    profile_ptr->xattr_size_lookups - before_child.xattr_size_lookups;
                profile_ptr->legacy_xattr_value_reads +=
                    profile_ptr->xattr_value_reads - before_child.xattr_value_reads;
                profile_ptr->legacy_policy_lines +=
                    profile_ptr->policy_lines - before_child.policy_lines;
                /* 기존 경로는 정책 xattr 값을 읽은 노드마다 snapshot을 한 번 시도했다. */
                profile_ptr->legacy_snapshot_attempts +=
                    profile_ptr->xattr_value_reads - before_child.xattr_value_reads;
            }

            bool decision_cache_ready =
                policy_cache_sync_external_generation();
            if (cached_policy_cache_ready && !decision_cache_ready) {
                force_uncached = true;
                cached_policy_cache_ready = false;
                parent_policy_cached = false;
                continue;
            }
            if (ctx_generation != cached_generation ||
                atomic_load_explicit(&policy_generation, memory_order_acquire) !=
                    cached_policy_generation) {
                continue;
            }

            if (status != POLICY_ALLOW) {
                matched_at_self = true;
            } else {
                /* 자식에 맞는 정책이 없을 때만 디렉터리의 이미 해석된 상속 결과를 쓴다. */
                if (!parent_policy_cached) {
                    struct readdir_profile before_parent;
                    if (profile_ptr != NULL) {
                        before_parent = *profile_ptr;
                    }
                    parent_status = resolve_policy_with_context(path,
                                                                parent_action,
                                                                NULL,
                                                                &eval_context,
                                                                !cached_policy_cache_ready);
                    parent_policy_cached = true;

                    if (profile_ptr != NULL) {
                        cached_parent_xattr_size =
                            profile_ptr->xattr_size_lookups - before_parent.xattr_size_lookups;
                        cached_parent_xattr_read =
                            profile_ptr->xattr_value_reads - before_parent.xattr_value_reads;
                        cached_parent_policy_lines =
                            profile_ptr->policy_lines - before_parent.policy_lines;
                        cached_parent_resolve_nodes =
                            profile_ptr->resolve_nodes - before_parent.resolve_nodes;
                    }
                }

                if (profile_ptr != NULL) {
                    profile_ptr->legacy_xattr_size_lookups += cached_parent_xattr_size;
                    profile_ptr->legacy_xattr_value_reads += cached_parent_xattr_read;
                    profile_ptr->legacy_policy_lines += cached_parent_policy_lines;
                    profile_ptr->legacy_snapshot_attempts += cached_parent_xattr_read;
                    profile_ptr->legacy_parent_resolve_nodes += cached_parent_resolve_nodes;
                }

                decision_cache_ready = policy_cache_sync_external_generation();
                if (cached_policy_cache_ready && !decision_cache_ready) {
                    force_uncached = true;
                    cached_policy_cache_ready = false;
                    parent_policy_cached = false;
                    continue;
                }
                if (ctx_generation != cached_generation ||
                    atomic_load_explicit(&policy_generation, memory_order_acquire) !=
                        cached_policy_generation) {
                    parent_policy_cached = false;
                    continue;
                }

                status = parent_status;
                snprintf(action, sizeof(action), "%s", parent_action);
            }

            break;
        }

        bool is_directory = false;

        if (entry->d_type == DT_DIR) {
            is_directory = true;
        } else if (entry->d_type == DT_UNKNOWN) {
            char child_fullpath[PATH_MAX];
            struct stat child_stat;

            if (make_fullpath(child_fullpath, childpath) == 0) {
                if (lstat(child_fullpath, &child_stat) == 0) {
                    is_directory = S_ISDIR(child_stat.st_mode);
                }
            }
        }

        /*
         * 폴더 자신의 hide 또는 deny+hide 정책은
         * 폴더 자체를 숨기지 않고 내부 항목에 상속한다.
         */
        bool hide_from_listing =
            (status == POLICY_HIDE ||
             status == POLICY_DENY_HIDE) &&
            !(is_directory && matched_at_self);

        if (hide_from_listing) {
            if (profile_ptr != NULL) {
                profile_ptr->hidden++;
            }
            continue;
        }

        struct stat st;
        memset(&st, 0, sizeof(st));

        st.st_ino = entry->d_ino;
        st.st_mode = entry->d_type << 12;

        if (profile_ptr != NULL) {
            profile_ptr->emitted++;
        }

        int filler_result = filler(buf,
                                   entry->d_name,
                                   &st,
                                   0,
                                   0);

#ifdef CAAFS_TESTING
        if (readdir_test_hook_pending && readdir_after_first_entry_hook != NULL) {
            readdir_test_hook_pending = false;
            readdir_after_first_entry_hook();
        }
#endif

        if (filler_result) {
            break;
        }
    }

    closedir(directory);

    if (profile_ptr != NULL) {
        write_log("[READDIR_PROFILE] path=%s entries=%lu emitted=%lu hidden=%lu "
                  "node_evals=%lu resolve_nodes=%lu xattr_size=%lu xattr_read=%lu "
                  "policy_lines=%lu snapshots=%lu context_refreshes=%lu "
                  "legacy_xattr_size=%lu legacy_xattr_read=%lu legacy_policy_lines=%lu "
                  "legacy_snapshots=%lu legacy_parent_resolve_nodes=%lu",
                  path,
                  profile.entries,
                  profile.emitted,
                  profile.hidden,
                  profile.node_evaluations,
                  profile.resolve_nodes,
                  profile.xattr_size_lookups,
                  profile.xattr_value_reads,
                  profile.policy_lines,
                  profile.snapshot_attempts,
                  profile.context_refreshes,
                  profile.legacy_xattr_size_lookups,
                  profile.legacy_xattr_value_reads,
                  profile.legacy_policy_lines,
                  profile.legacy_snapshot_attempts,
                  profile.legacy_parent_resolve_nodes);
    }

    return 0;
}

static int caf_mkdir(const char *path,
                     mode_t mode)
{
    int policy_result =
        check_modification_policy("mkdir", path);

    if (policy_result < 0) {
        return policy_result;
    }

    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        return path_result;
    }

    int result = mkdir(fullpath, mode);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
        policy_cache_invalidate("mkdir");
    }

    write_log("op=mkdir path=%s mode=%o result=%d",
              path,
              mode,
              result);

    return result;
}

static int caf_rmdir(const char *path)
{
    int policy_result =
        check_modification_policy("rmdir", path);

    if (policy_result < 0) {
        return policy_result;
    }

    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        return path_result;
    }

    int result = rmdir(fullpath);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
        policy_cache_invalidate("rmdir");
    }

    log_result("rmdir", path, result);

    return result;
}

static int caf_create(const char *path,
                      mode_t mode,
                      struct fuse_file_info *fi)
{
    int policy_result =
        check_modification_policy("create", path);

    if (policy_result < 0) {
        return policy_result;
    }

    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        return path_result;
    }

    int fd = open(fullpath,
                  fi->flags,
                  mode);

    if (fd == -1) {
        int result = -errno;

        write_log("op=create path=%s flags=%d mode=%o "
                  "result=%d errno=%d msg=%s",
                  path,
                  fi->flags,
                  mode,
                  result,
                  -result,
                  strerror(-result));

        return result;
    }

    fi->fh = fd;

    policy_cache_invalidate("create");
    copy_hint_apply(path, fullpath);           /* 직전에 읽은 원본이 있으면 그 정책을 사본에 붙인다 */

    write_log("op=create path=%s flags=%d mode=%o result=0",
              path,
              fi->flags,
              mode);

    return 0;
}

static int caf_unlink(const char *path)
{
    int policy_result =
        check_modification_policy("unlink", path);

    if (policy_result < 0) {
        return policy_result;
    }

    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        return path_result;
    }

    int result = unlink(fullpath);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
        policy_cache_invalidate("unlink");
    }

    log_result("unlink", path, result);

    return result;
}

static int caf_rename(const char *from,
                      const char *to,
                      unsigned int flags)
{
    if (flags != 0) {
        int result = -EINVAL;

        write_log("op=rename from=%s to=%s flags=%u "
                  "result=%d errno=%d msg=%s",
                  from,
                  to,
                  flags,
                  result,
                  -result,
                  strerror(-result));

        return result;
    }

    int from_policy =
        check_modification_policy("rename_from", from);

    if (from_policy < 0) {
        return from_policy;
    }

    int to_policy =
        check_modification_policy("rename_to", to);

    if (to_policy < 0) {
        return to_policy;
    }

    char full_from[PATH_MAX];
    char full_to[PATH_MAX];

    int path_result = make_fullpath(full_from, from);
    if (path_result == 0) {
        path_result = make_fullpath(full_to, to);
    }
    if (path_result < 0) {
        return path_result;
    }

    /* 편집기 저장(임시 → 원본 rename)에서 정책이 사라지지 않게 rename 전에 옮겨 붙인다.
       옮긴 뒤 rename() 이 실패하면 임시 파일에 정책이 남는데, 보호가 더해지는 방향이고
       편집기가 임시 파일을 지우므로 되돌리지 않는다. */
    int keep_result = rename_keep_policy(from, to, full_from, full_to);
    if (keep_result < 0) {
        log_result("rename", to, keep_result);
        return keep_result;                        /* 정책을 못 옮겼다 → 저장 실패로 돌려 보호 유지 */
    }

    int result = rename(full_from, full_to);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
        policy_cache_invalidate("rename");
    }

    if (result < 0) {
        write_log("op=rename from=%s to=%s flags=%u "
                  "result=%d errno=%d msg=%s",
                  from,
                  to,
                  flags,
                  result,
                  -result,
                  strerror(-result));
    } else {
        write_log("op=rename from=%s to=%s flags=%u result=0",
                  from,
                  to,
                  flags);
    }

    return result;
}

static int caf_open(const char *path,
                    struct fuse_file_info *fi)
{
    char action[64];
    memset(action, 0, sizeof(action));

    tail_policy_trace_begin(path);

    int policy_status =
        resolve_policy(path,
                       action,
                       NULL);

    tail_policy_trace_finish(policy_status);

    if (policy_status == POLICY_DENY ||
        policy_status == POLICY_DENY_HIDE) {
        /* 로그 형식을 read·수정 계열과 맞춘다 — 사유를 한 번에 grep 할 수 있다. */
        write_log("[BLOCK] op=open path=%s status=%d action=%s",
                  path,
                  policy_status,
                  action);

        notify_external(action[0] != '\0' ? action : "DENY_ACCESS", path);

        tail_policy_trace_eacces(policy_status);

        return -EACCES;
    }

    if (policy_status == POLICY_READ_ONLY) {
        if ((fi->flags & O_ACCMODE) != O_RDONLY) {
            write_log("[BLOCK] Write open attempt to read-only file path=%s",
                      path);

            notify_external("read_only_BLOCK", path);

            tail_policy_trace_eacces(policy_status);

            return -EACCES;
        }
    }

    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        return path_result;
    }

    int fd = open(fullpath,
                  fi->flags);

    if (fd == -1) {
        int result = -errno;

        write_log("op=open path=%s flags=%d result=%d "
                  "errno=%d msg=%s",
                  path,
                  fi->flags,
                  result,
                  -result,
                  strerror(-result));

        return result;
    }

    fi->fh = fd;

    if ((fi->flags & O_ACCMODE) == O_RDONLY) {
        copy_hint_remember(fullpath);          /* 읽기로 연 것만 복사 원본이 될 수 있다 */
    }

    open_notify(path);                         /* 누가 열었는지 external_app 에 알린다(deny 시 창 닫기용) */

    write_success_log("op=open path=%s flags=%d result=0",   /* 기본 꺼짐 */
              path,
              fi->flags);

    policy_trace_scope.active = 0;

    return 0;
}

/* read 판정. 문맥이 안 바뀌어도 갱신시간이 만료될 수 있으므로 매번 재평가한다.
   스레드별 동적 판정 결과 캐시는 사용하지 않는다. 정적 정책 파싱 캐시는 유지한다.
   path: 마운트 기준 경로
   out_action: 판정 액션 문자열을 받을 버퍼(NULL 가능). 문맥 갱신시간 초과로 막힌 것과
               정책에 걸린 것을 로그·팝업에서 갈라 보이기 위해 같이 캐시한다.
   반환: PolicyStatus */
static int read_policy_status(const char *path,
                              char *out_action,
                              size_t out_action_size)
{
    bool use_cache = policy_cache_sync_external_generation();
    char action[64];
    memset(action, 0, sizeof(action));

    int status = use_cache
        ? resolve_policy(path, action, NULL)
        : resolve_policy_with_context(path, action, NULL, NULL, true);

    if (out_action != NULL && out_action_size > 0) {
        snprintf(out_action, out_action_size, "%s", action);
    }

    return status;
}

static int caf_read(const char *path,
                    char *buf,
                    size_t size,
                    off_t offset,
                    struct fuse_file_info *fi)
{
    /* 문맥이 바뀌면 이미 열어 둔 파일이라도 여기서 막힌다. */
    char policy_action[64];
    memset(policy_action, 0, sizeof(policy_action));

    int policy_status = read_policy_status(path,
                                           policy_action,
                                           sizeof(policy_action));

    if (policy_status == POLICY_DENY ||
        policy_status == POLICY_DENY_HIDE) {
        /* 액션을 같이 남긴다 — 상태 코드만으로는 정책 차단과
           문맥 갱신시간 초과(CONTEXT_TIMEOUT)가 구분되지 않는다. */
        write_log("[BLOCK] op=read path=%s status=%d action=%s",
                  path,
                  policy_status,
                  policy_action);
        notify_external(policy_action[0] != '\0' ? policy_action : "DENY_ACCESS",
                        path);
        return -EACCES;
    }

    int fd = (int)fi->fh;

    ssize_t result = pread(fd,
                           buf,
                           size,
                           offset);

    if (result == -1) {
        int error_result = -errno;

        write_log("op=read path=%s size=%zu offset=%ld "
                  "result=%d errno=%d msg=%s",
                  path,
                  size,
                  (long)offset,
                  error_result,
                  -error_result,
                  strerror(-error_result));

        return error_result;
    }

    write_success_log("op=read path=%s size=%zu offset=%ld result=%zd",   /* 기본 꺼짐 */
              path,
              size,
              (long)offset,
              result);

    return (int)result;
}

static int caf_write(const char *path,
                     const char *buf,
                     size_t size,
                     off_t offset,
                     struct fuse_file_info *fi)
{
    char action[64];
    memset(action, 0, sizeof(action));

    int policy_status =
        resolve_policy(path,
                       action,
                       NULL);

    if (policy_status == POLICY_DENY ||
        policy_status == POLICY_DENY_HIDE ||
        policy_status == POLICY_READ_ONLY) {
        write_log("[BLOCK] op=write path=%s status=%d action=%s",
                  path,
                  policy_status,
                  action);

        if (policy_status == POLICY_READ_ONLY) {
            notify_external("read_only_BLOCK", path);
        } else {
            notify_external("DENY_ACCESS", path);
        }

        return -EACCES;
    }

    ssize_t result = pwrite((int)fi->fh,
                            buf,
                            size,
                            offset);

    if (result == -1) {
        int error_result = -errno;

        write_log("op=write path=%s size=%zu offset=%ld "
                  "result=%d errno=%d msg=%s",
                  path,
                  size,
                  (long)offset,
                  error_result,
                  -error_result,
                  strerror(-error_result));

        return error_result;
    }

    write_success_log("op=write path=%s size=%zu offset=%ld result=%zd",   /* 기본 꺼짐 */
              path,
              size,
              (long)offset,
              result);

    return (int)result;
}

/*
 * 파일 크기 변경 핸들러.
 *
 * GUI 편집기는 파일 저장 시 기존 내용을 0바이트로 줄인 뒤
 * 새로운 내용을 쓰는 경우가 있으므로 truncate 구현이 필요하다.
 */
static int caf_truncate(const char *path,
                        off_t size,
                        struct fuse_file_info *fi)
{
    char action[64];
    memset(action, 0, sizeof(action));

    int policy_status =
        resolve_policy(path,
                       action,
                       NULL);

    /*
     * truncate는 파일 내용을 변경하는 작업이므로
     * deny, deny+hide, read-only 정책에서는 차단한다.
     */
    if (policy_status == POLICY_DENY ||
        policy_status == POLICY_DENY_HIDE ||
        policy_status == POLICY_READ_ONLY) {
        write_log("[BLOCK] op=truncate path=%s size=%ld "
                  "status=%d action=%s",
                  path,
                  (long)size,
                  policy_status,
                  action);

        if (policy_status == POLICY_READ_ONLY) {
            notify_external("read_only_BLOCK", path);
        } else {
            notify_external("DENY_ACCESS", path);
        }

        return -EACCES;
    }

    int result;

    /*
     * 열린 파일 정보가 전달되면 기존 파일 디스크립터를 사용한다.
     * 그렇지 않으면 실제 backing path에 truncate를 수행한다.
     */
    if (fi != NULL) {
        result = ftruncate((int)fi->fh,
                           size);
    } else {
        char fullpath[PATH_MAX];
        int path_result = make_fullpath(fullpath, path);
        if (path_result < 0) {
            return path_result;
        }

        result = truncate(fullpath,
                          size);
    }

    if (result == -1) {
        int error_result = -errno;

        write_log("op=truncate path=%s size=%ld "
                  "result=%d errno=%d msg=%s",
                  path,
                  (long)size,
                  error_result,
                  -error_result,
                  strerror(-error_result));

        return error_result;
    }

    write_log("op=truncate path=%s size=%ld result=0",
              path,
              (long)size);

    return 0;
}

static int caf_chmod(const char *path,
                     mode_t mode,
                     struct fuse_file_info *fi)
{
    (void)fi;

    int policy_result =
        check_modification_policy("chmod", path);

    if (policy_result < 0) {
        return policy_result;
    }

    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        return path_result;
    }

    int result = chmod(fullpath,
                       mode);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
    }

    if (result < 0) {
        write_log("op=chmod path=%s mode=%o result=%d "
                  "errno=%d msg=%s",
                  path,
                  mode,
                  result,
                  -result,
                  strerror(-result));
    } else {
        write_log("op=chmod path=%s mode=%o result=0",
                  path,
                  mode);
    }

    return result;
}

static int caf_release(const char *path,
                       struct fuse_file_info *fi)
{
    int result = close((int)fi->fh);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
    }

    log_op_result("release", path, result);    /* 실패만 항상, 성공은 기본 꺼짐 */

    return result;
}

static int caf_setxattr(const char *path,
                        const char *name,
                        const char *value,
                        size_t size,
                        int flags)
{
    /* 정책 자체는 마운트를 통해 바꿀 수 없다. api_server 는 백업 경로로 직접 쓴다. */
    if (strcmp(name, POLICY_XATTR_NAME) == 0) {
        write_log("[BLOCK] op=setxattr path=%s name=%s", path, name);
        return -EACCES;
    }

    int policy_result = check_modification_policy("setxattr", path);

    if (policy_result < 0) {
        return policy_result;
    }

    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        return path_result;
    }

    int result = lsetxattr(fullpath,
                           name,
                           value,
                           size,
                           flags);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
    }

    write_log("op=setxattr path=%s name=%s size=%zu result=%d",
              path,
              name,
              size,
              result);

    return result;
}

static int caf_getxattr(const char *path,
                        const char *name,
                        char *value,
                        size_t size)
{
    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        return path_result;
    }

    ssize_t result;

    /*
     * 정책 속성은 마운트에서 "없는 것" 으로 보인다(ext4 의 trusted.* 처럼 일반 사용자에게 숨김).
     * 정책 조건(BSSID·MAC·방 지문 등)은 "이 사람이 어디 있어야 열리나" 를 드러내는 위치 정보다.
     * 쓰기(setxattr/removexattr)는 전부터 막혀 있고, 이제 읽기도 막는다.
     * 데몬·api_server·external_app 은 백킹을 직접 읽으므로 영향이 없다.
     */
    if (strcmp(name, POLICY_XATTR_NAME) == 0) {
        result = -ENODATA;
    } else {
        result = lgetxattr(fullpath,
                           name,
                           value,
                           size);

        if (result == -1) {
            result = -errno;
        }
    }

    /* 성공과 -ENODATA(그 xattr 없음 — 정책 없는 파일에서 흔한 정상 응답)는 기본 꺼짐,
       그 밖의 실패만 항상 남긴다. */
    if (result >= 0 || result == -ENODATA) {
        write_success_log("op=getxattr path=%s name=%s size=%zu result=%zd",
                          path,
                          name,
                          size,
                          result);
    } else {
        write_log("op=getxattr path=%s name=%s size=%zu result=%zd",
                  path,
                  name,
                  size,
                  result);
    }

    return (int)result;
}

static int caf_listxattr(const char *path,
                         char *list,
                         size_t size)
{
    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        return path_result;
    }

    /*
     * 목록에서도 정책 속성 이름을 뺀다(caf_getxattr 과 같은 이유).
     * 걸러야 하므로 전체 목록을 먼저 받은 뒤 복사한다.
     * size == 0 (크기 조회)에도 "걸러낸 뒤의 길이" 를 돌려줘야 호출자가 맞는 버퍼를 잡는다.
     */
    ssize_t result;
    ssize_t full_len = llistxattr(fullpath, NULL, 0);

    if (full_len < 0) {
        result = -errno;
    } else if (full_len == 0) {
        result = 0;
    } else {
        char *names = malloc((size_t)full_len);
        if (names == NULL) {
            result = -ENOMEM;
        } else {
            full_len = llistxattr(fullpath, names, (size_t)full_len);
            if (full_len < 0) {
                result = -errno;   /* 그 사이 목록이 늘었으면 ERANGE — 호출자가 다시 묻는다 */
            } else {
                size_t out_len = 0;
                int too_small = 0;
                /* names 는 "이름\0이름\0..." 형태 */
                for (ssize_t offset = 0; offset < full_len; ) {
                    const char *name = names + offset;
                    size_t name_len = strnlen(name, (size_t)(full_len - offset)) + 1;
                    if (strcmp(name, POLICY_XATTR_NAME) != 0) {
                        if (size != 0) {
                            if (out_len + name_len > size) {
                                too_small = 1;
                                break;
                            }
                            memcpy(list + out_len, name, name_len);
                        }
                        out_len += name_len;
                    }
                    offset += (ssize_t)name_len;
                }
                result = too_small ? -ERANGE : (ssize_t)out_len;
            }
            free(names);
        }
    }

    if (result >= 0) {                          /* 성공 줄 — 기본 꺼짐 */
        write_success_log("op=listxattr path=%s size=%zu result=%zd",
                          path,
                          size,
                          result);
    } else {
        write_log("op=listxattr path=%s size=%zu result=%zd",
                  path,
                  size,
                  result);
    }

    return (int)result;
}

static int caf_removexattr(const char *path,
                           const char *name)
{
    /* 정책 자체는 마운트를 통해 지울 수 없다. */
    if (strcmp(name, POLICY_XATTR_NAME) == 0) {
        write_log("[BLOCK] op=removexattr path=%s name=%s", path, name);
        return -EACCES;
    }

    int policy_result = check_modification_policy("removexattr", path);

    if (policy_result < 0) {
        return policy_result;
    }

    char fullpath[PATH_MAX];
    int path_result = make_fullpath(fullpath, path);
    if (path_result < 0) {
        return path_result;
    }

    int result = lremovexattr(fullpath,
                              name);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
    }

    write_log("op=removexattr path=%s name=%s result=%d",
              path,
              name,
              result);

    return result;
}

/* 커널이 데이터를 왕복시키지 않고 서버 안에서 복사한다.
   이 핸들러가 없으면 커널이 read/write 로 폴백하므로 read 정책 검사를 우회하지 않는다.
   구현한 이상 여기서 양쪽 정책을 직접 판정해야 한다.

   path_in/fi_in/off_in : 원본 경로·핸들·오프셋
   path_out/fi_out/off_out : 사본 경로·핸들·오프셋
   len: 복사할 바이트 수, flags: 커널에 그대로 전달
   반환: 복사한 바이트 수, 음수면 -errno */
static ssize_t caf_copy_file_range(const char *path_in,
                                   struct fuse_file_info *fi_in,
                                   off_t off_in,
                                   const char *path_out,
                                   struct fuse_file_info *fi_out,
                                   off_t off_out,
                                   size_t len,
                                   int flags)
{
    char action[64];

    /* 원본 읽기 판정 */
    memset(action, 0, sizeof(action));
    int in_status = resolve_policy(path_in, action, NULL);

    if (in_status == POLICY_DENY || in_status == POLICY_DENY_HIDE) {
        write_log("[BLOCK] op=copy_file_range src=%s status=%d",
                  path_in, in_status);
        notify_external("DENY_ACCESS", path_in);
        return -EACCES;
    }

    /* 사본 쓰기 판정 */
    memset(action, 0, sizeof(action));
    int out_status = resolve_policy(path_out, action, NULL);

    if (out_status == POLICY_DENY ||
        out_status == POLICY_DENY_HIDE ||
        out_status == POLICY_READ_ONLY) {
        write_log("[BLOCK] op=copy_file_range dst=%s status=%d",
                  path_out, out_status);

        if (out_status == POLICY_READ_ONLY) {
            notify_external("read_only_BLOCK", path_out);
        } else {
            notify_external("DENY_ACCESS", path_out);
        }

        return -EACCES;
    }

    ssize_t result = copy_file_range((int)fi_in->fh,
                                     &off_in,
                                     (int)fi_out->fh,
                                     &off_out,
                                     len,
                                     (unsigned int)flags);

    if (result == -1) {
        result = -errno;

        write_log("op=copy_file_range src=%s dst=%s len=%zu "
                  "result=%zd errno=%d msg=%s",
                  path_in, path_out, len,
                  result, (int)-result, strerror((int)-result));

        return result;
    }

    /* 첫 조각을 복사할 때 원본 정책을 사본에 옮긴다.
       큰 파일은 이 핸들러가 여러 번 불리므로 한 번만 한다. */
    if (off_out == 0) {
        char src_full[PATH_MAX];
        char dst_full[PATH_MAX];

        int src_path_result = make_fullpath(src_full, path_in);
        int dst_path_result = make_fullpath(dst_full, path_out);

        ssize_t policy_size = -1;
        if (src_path_result == 0 && dst_path_result == 0) {
            policy_size = lgetxattr(src_full, POLICY_XATTR_NAME, NULL, 0);
        }

        if (policy_size > 0) {
            char *policy_buf = malloc((size_t)policy_size);

            if (policy_buf != NULL) {
                ssize_t read_size = lgetxattr(src_full,
                                              POLICY_XATTR_NAME,
                                              policy_buf,
                                              (size_t)policy_size);

                if (read_size > 0) {
                    if (lsetxattr(dst_full,
                                  POLICY_XATTR_NAME,
                                  policy_buf,
                                  (size_t)read_size,
                                  0) == 0) {
                        policy_cache_invalidate("copy_file_range_policy");
                        write_log("[POLICY_COPY] src=%s dst=%s size=%zd",
                                  path_in, path_out, read_size);
                    }
                }

                free(policy_buf);
            }
        }
    }

    write_log("op=copy_file_range src=%s dst=%s len=%zu result=%zd",
              path_in, path_out, len, result);

    return result;
}

/*=========================== FUSE 등록 =================================*/

static const struct fuse_operations caf_oper = {
    .init            = caf_init,
    .destroy         = caf_destroy,

    .getattr         = caf_getattr,
    .opendir         = caf_opendir,
    .readdir         = caf_readdir,

    .mkdir           = caf_mkdir,
    .rmdir           = caf_rmdir,

    .create          = caf_create,
    .unlink          = caf_unlink,
    .rename          = caf_rename,

    .open            = caf_open,
    .read            = caf_read,
    .write           = caf_write,
    .truncate        = caf_truncate,
    .release         = caf_release,

    .chmod           = caf_chmod,

    .setxattr        = caf_setxattr,
    .getxattr        = caf_getxattr,
    .listxattr       = caf_listxattr,
    .removexattr     = caf_removexattr,

    .copy_file_range = caf_copy_file_range
};

/* 마운트 전에 공유 메모리 크기가 이 데몬의 sizeof(Context) 와 같은지 확인한다.

   수집기는 자기 빌드의 sizeof(Context) 로 세그먼트 크기를 맞춘다(ftruncate).
   그래서 크기가 다르면 수집기와 데몬이 서로 다른 caafs_struct.h 로 빌드된 것이다
   — 루트 Makefile 에 헤더 의존성이 없어 한쪽만 재빌드되면 생긴다.
   그대로 읽으면
     - 세그먼트가 작을 때: 파일 끝을 넘는 부분을 읽는 순간 SIGBUS 로 데몬이 죽고 마운트가 끊긴다
     - 세그먼트가 클 때  : 죽지는 않지만 필드 위치가 어긋난 값으로 정책을 판정한다
   빌드 오류이고 저절로 낫지 않으므로, 반쯤 돌리지 않고 시작을 거부한다.

   세그먼트가 아예 없으면(수집기가 아직 안 뜸) 통과시킨다 — 기존 동작 그대로다.
   크기는 같고 필드 순서·타입만 다른 경우는 이 검사로 못 잡는다.
   다른 계정이 만들었거나(소유자 불일치) 열 수 없는(EACCES 등) 경우도 거부한다 — 이름 선점 방지.

   반환: 0 = 시작해도 됨, -1 = 시작 거부 */
static int shm_check_size_before_mount(void)
{
    int fd_shm = shm_open(SHM_NAME, O_RDONLY, 0600);

    if (fd_shm < 0) {
        /* 없는 것(수집기가 아직 안 뜸)만 통과시킨다.
           권한 없음(EACCES) 등은 다른 계정이 0600 으로 먼저 만든 경우라 원인을 알리고 거부한다. */
        if (errno == ENOENT) {
            return 0;
        }

        int open_errno = errno;

        fprintf(stderr,
                "[caafs_daemon] 공유 메모리 %s 를 열 수 없습니다: %s\n"
                "  다른 계정이 먼저 만들었을 수 있습니다. 확인: ls -l /dev/shm%s\n",
                SHM_NAME,
                strerror(open_errno),
                SHM_NAME);
        write_log("[ERROR] shm_open failed errno=%d msg=%s — refusing to start",
                  open_errno,
                  strerror(open_errno));
        return -1;
    }

    struct stat shm_stat;
    int result = 0;

    if (fstat(fd_shm, &shm_stat) == -1) {
        /* 크기를 확인할 수 없으면 안전하다고 볼 수 없다 */
        fprintf(stderr,
                "[caafs_daemon] 공유 메모리 %s 크기 확인 실패: %s\n",
                SHM_NAME,
                strerror(errno));
        write_log("[ERROR] shm fstat failed errno=%d msg=%s — refusing to start",
                  errno,
                  strerror(errno));
        result = -1;
    } else if (!shm_owner_ok(&shm_stat)) {
        fprintf(stderr,
                "[caafs_daemon] 공유 메모리 %s 의 소유자가 다릅니다: uid %u (데몬 uid %u)\n"
                "  다른 계정이 만든 문맥을 믿을 수 없어 시작하지 않습니다.\n"
                "  확인: ls -l /dev/shm%s\n",
                SHM_NAME,
                (unsigned)shm_stat.st_uid,
                (unsigned)getuid(),
                SHM_NAME);
        write_log("[ERROR] shm owner mismatch: uid %u != %u — refusing to start",
                  (unsigned)shm_stat.st_uid,
                  (unsigned)getuid());
        result = -1;
    } else if ((size_t)shm_stat.st_size != sizeof(Context)) {
        fprintf(stderr,
                "[caafs_daemon] 공유 메모리 크기 불일치: %lld != %zu (sizeof(Context))\n"
                "  수집기(context_aggregator)와 데몬이 서로 다른 caafs_struct.h 로 빌드됐습니다.\n"
                "  make clean && make 후 수집기부터 다시 띄우세요.\n"
                "  수집기가 떠 있지 않다면 남은 세그먼트를 지우세요: "
                "rm /dev/shm/caafs_context /dev/shm/sem.caafs_sema\n",
                (long long)shm_stat.st_size,
                sizeof(Context));
        write_log("[ERROR] shm size mismatch: %lld != %zu — refusing to start",
                  (long long)shm_stat.st_size,
                  sizeof(Context));
        result = -1;
    }

    close(fd_shm);
    return result;
}

int main(int argc, char *argv[])
{
    umask(0);

    /* fuse_main 안에서 chdir("/") 이 일어나기 전에 로그 경로를 굳힌다 */
    init_log_path();
    init_policy_runtime_options();
    tail_trace_init("fuse");

    /* 공유 메모리 크기가 어긋났으면 마운트하지 않고 끝낸다.
       fuse_main 이후(caf_init)에 끝내면 마운트가 반쯤 걸린 채 죽으므로 여기서 한다. */
    if (shm_check_size_before_mount() != 0) {
        return 1;
    }

    return fuse_main(argc,
                     argv,
                     &caf_oper,
                     NULL);
}
