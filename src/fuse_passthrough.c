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

/* 사용자 정의 헤더 */
#include "shm_context.h"
#include "context_aggregator.h"
#include "caafs_socket.h"
#include "caafs_struct.h"
#include "policy_eval.h"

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

static void make_fullpath(char fullpath[PATH_MAX], const char *path)
{
    snprintf(fullpath, PATH_MAX, "%s%s", rootdir, path);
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
static int readdir_profile_enabled = 0;

/* L1 통합 테스트에서만 첫 실제 항목 처리 직후 문맥 세대를 바꾼다. 운영 바이너리에는
   포함되지 않아 readdir의 일반 경로와 정책 의미에 영향을 주지 않는다. */
#ifdef CAAFS_TESTING
static void (*readdir_after_first_entry_hook)(void);
#endif

static void init_policy_runtime_options(void)
{
    const char *trace = getenv("CAAFS_POLICY_TRACE");
    const char *profile = getenv("CAAFS_READDIR_PROFILE");

    policy_trace_enabled = trace != NULL && strcmp(trace, "1") == 0;
    readdir_profile_enabled = profile != NULL && strcmp(profile, "1") == 0;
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

static void write_log(const char *fmt, ...)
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

    va_list ap;
    va_start(ap, fmt);
    vfprintf(fp, fmt, ap);
    va_end(ap);

    fprintf(fp, "\n");
    fclose(fp);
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

static int external_fd = -1;
static struct sockaddr_un external_dst_addr;

static pthread_t ctx_watch_tid;
static int ctx_watch_started = 0;

static int refresh_fd = -1;
static struct sockaddr_un refresh_addr;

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

/* 공유 메모리의 문맥을 세마포어 안에서 복사한다.
   out_context: 복사받을 버퍼
   반환: 0 성공, -1 실패(미연결·세마포어 오류) */
static int shm_snapshot(Context *out_context)
{
    if (out_context == NULL || shm_context == NULL || shm_sema == NULL) {
        return -1;
    }

    if (sem_wait(shm_sema) == -1) {
        return -1;
    }

    memcpy(out_context, shm_context, sizeof(Context));

    if (sem_post(shm_sema) == -1) {
        return -1;
    }

    return 0;
}

/* 문맥이 바뀔 때마다 ctx_watch() 가 1 올린다. read 판정 캐시의 유효성 판단용. */
static volatile unsigned long ctx_generation = 0;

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
    eval_context->iso_weekday = 1;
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
    return 0;
}

/*
 * 하나의 파일 또는 폴더 노드에 직접 등록된 정책만 평가한다.
 * 같은 노드에 여러 정책이 존재하면 우선순위가 높은 정책을 반환한다.
 * eval_context 가 있으면 같은 readdir 의 snapshot·시간·계측기를 공유한다.
 */
static int evaluate_policy_node_with_context(
    const char *path, char *out_action, struct policy_eval_context *eval_context)
{
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    if (eval_context != NULL && eval_context->profile != NULL) {
        eval_context->profile->node_evaluations++;
        eval_context->profile->xattr_size_lookups++;
    }

    /* 크기를 먼저 물어보고 그만큼만 잡는다. 정책 길이에 상한이 없다. */
    errno = 0;
    ssize_t policy_size = lgetxattr(fullpath, POLICY_XATTR_NAME, NULL, 0);

    if (policy_size < 0) {
        /* 정책이 없거나 xattr 미지원 파일시스템이면 통과.
           ENOENT 도 여기다 — create / rename_to 는 "아직 없는 경로"를 판정하므로
           없는 것이 정상이다. 이 노드만 통과시키는 것이라 resolve_policy 는 그대로
           부모로 올라가고, deny 폴더 안에 새 파일을 만드는 것은 여전히 막힌다. */
        if (errno == ENODATA || errno == ENOTSUP || errno == ENOENT) {
            return POLICY_ALLOW;
        }

        /* 그 밖의 실패는 판정 불가 — 통과시키지 않는다 */
        write_log("[POLICY_NODE] xattr size lookup failed path=%s errno=%d msg=%s",
                  path, errno, strerror(errno));
        return POLICY_DENY;
    }

    if (policy_size == 0) {
        return POLICY_ALLOW;
    }

    char *policy_buf = malloc((size_t)policy_size + 1);

    if (policy_buf == NULL) {
        write_log("[POLICY_NODE] allocation failed path=%s", path);
        return POLICY_DENY;
    }

    if (eval_context != NULL && eval_context->profile != NULL) {
        eval_context->profile->xattr_value_reads++;
    }

    ssize_t result = lgetxattr(fullpath,
                               POLICY_XATTR_NAME,
                               policy_buf,
                               (size_t)policy_size);

    if (result < 0) {
        write_log("[POLICY_NODE] xattr read failed path=%s errno=%d msg=%s",
                  path, errno, strerror(errno));
        free(policy_buf);
        return POLICY_DENY;
    }

    policy_buf[result] = '\0';

    /* 시간을 못 읽어도 계속 간다. 시간 조건이 없는 줄은 그대로 평가된다. */
    int current_hour = 0;
    int current_minute = 0;
    int iso_weekday = 1;

    if (policy_eval_context_time(eval_context,
                                 &current_hour,
                                 &current_minute,
                                 &iso_weekday) != 0) {
        write_log("[POLICY_NODE] time lookup failed path=%s", path);
    }

    write_policy_trace("[POLICY_NODE] path=%s time=%02d:%02d weekday=%d raw_xattr=%s",
                       path,
                       current_hour,
                       current_minute,
                       iso_weekday,
                       policy_buf);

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

    char *line_saveptr = NULL;
    char *line = strtok_r(policy_buf,
                          "\n",
                          &line_saveptr);

    while (line != NULL) {
        line = trim_spaces(line);

        if (line[0] != '\0') {
            if (eval_context != NULL && eval_context->profile != NULL) {
                eval_context->profile->policy_lines++;
            }

            char local_action[64] = {0};
            int status = policy_eval_line_at(line, current_hour, current_minute,
                                             iso_weekday, context, local_action,
                                             sizeof(local_action));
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

        line = strtok_r(NULL,
                         "\n",
                         &line_saveptr);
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

    free(policy_buf);

    return best_status;
}

static int evaluate_policy_node(const char *path, char *out_action)
{
    return evaluate_policy_node_with_context(path, out_action, NULL);
}

/*
 * 대상 경로부터 부모 경로, 루트 경로 순서로 정책을 탐색한다.
 * 가장 가까운 경로에서 발견된 유효 정책을 반환한다.
 */
static int resolve_policy_with_context(const char *path,
                                       char *out_action,
                                       bool *matched_at_self,
                                       struct policy_eval_context *eval_context)
{
    if (path == NULL || path[0] != '/') {
        return POLICY_ALLOW;
    }

    char current_path[PATH_MAX];

    snprintf(current_path,
             sizeof(current_path),
             "%s",
             path);

    if (matched_at_self != NULL) {
        *matched_at_self = false;
    }

    for (int depth = 0; depth < 1024; depth++) {
        char local_action[64];
        memset(local_action, 0, sizeof(local_action));

        if (eval_context != NULL && eval_context->profile != NULL) {
            eval_context->profile->resolve_nodes++;
        }

        int status = eval_context != NULL
            ? evaluate_policy_node_with_context(current_path,
                                                local_action,
                                                eval_context)
            : evaluate_policy_node(current_path, local_action);

        if (status != POLICY_ALLOW) {
            snprintf(out_action,
                     64,
                     "%s",
                     local_action);

            if (matched_at_self != NULL) {
                *matched_at_self = (depth == 0);
            }

            write_policy_trace("[POLICY_RESOLVE] target=%s matched=%s "
                               "depth=%d status=%d action=%s",
                               path,
                               current_path,
                               depth,
                               status,
                               local_action);

            return status;
        }

        if (strcmp(current_path, "/") == 0) {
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

    write_policy_trace("[POLICY_RESOLVE] target=%s matched=none status=0",
                       path);

    return POLICY_ALLOW;
}

static int resolve_policy(const char *path,
                          char *out_action,
                          bool *matched_at_self)
{
    return resolve_policy_with_context(path, out_action, matched_at_self, NULL);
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
        write_log("[POLICY_COPY] path=%s size=%zu", path, len);
    } else {
        write_log("[POLICY_COPY] failed path=%s errno=%d msg=%s",
                  path, errno, strerror(errno));
    }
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

    write_log("op=destroy path=/ result=0");
}

static int caf_getattr(const char *path,
                       struct stat *stbuf,
                       struct fuse_file_info *fi)
{
    (void)fi;

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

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

    log_result("getattr", path, result);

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

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    DIR *directory = opendir(fullpath);

    if (directory == NULL) {
        int result = -errno;

        log_result("opendir", path, result);

        return result;
    }

    closedir(directory);

    log_result("opendir", path, 0);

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
    make_fullpath(fullpath, path);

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

        /* 문맥 감시 스레드가 세대를 올린 순간에는 부모 캐시·snapshot·시간을 함께
           버리고 현재 항목을 처음부터 다시 판단한다. */
        for (;;) {
            unsigned long observed_generation = ctx_generation;

            if (observed_generation != cached_generation) {
                cached_generation = observed_generation;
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
            status = evaluate_policy_node_with_context(childpath,
                                                       action,
                                                       &eval_context);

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

            if (ctx_generation != cached_generation) {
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
                                                                &eval_context);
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

                if (ctx_generation != cached_generation) {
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

            make_fullpath(child_fullpath,
                          childpath);

            if (lstat(child_fullpath,
                      &child_stat) == 0) {
                is_directory = S_ISDIR(child_stat.st_mode);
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
    make_fullpath(fullpath, path);

    int result = mkdir(fullpath, mode);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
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
    make_fullpath(fullpath, path);

    int result = rmdir(fullpath);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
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
    make_fullpath(fullpath, path);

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
    make_fullpath(fullpath, path);

    int result = unlink(fullpath);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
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

    make_fullpath(full_from, from);
    make_fullpath(full_to, to);

    int result = rename(full_from, full_to);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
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

    int policy_status =
        resolve_policy(path,
                       action,
                       NULL);

    if (policy_status == POLICY_DENY ||
        policy_status == POLICY_DENY_HIDE) {
        /* 로그 형식을 read·수정 계열과 맞춘다 — 사유를 한 번에 grep 할 수 있다. */
        write_log("[BLOCK] op=open path=%s status=%d action=%s",
                  path,
                  policy_status,
                  action);

        notify_external(action[0] != '\0' ? action : "DENY_ACCESS", path);

        return -EACCES;
    }

    if (policy_status == POLICY_READ_ONLY) {
        if ((fi->flags & O_ACCMODE) != O_RDONLY) {
            write_log("[BLOCK] Write open attempt to read-only file path=%s",
                      path);

            notify_external("read_only_BLOCK", path);

            return -EACCES;
        }
    }

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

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

    write_log("op=open path=%s flags=%d result=0",
              path,
              fi->flags);

    return 0;
}

/* read 판정 캐시. 같은 경로를 문맥이 안 바뀐 동안 다시 읽을 때 재평가를 건너뛴다.
   스레드마다 한 칸씩 둔다. FUSE 는 멀티스레드로 콜백을 부른다.
   캐시는 같은 초 안에서만 쓴다(TTL 1초). 세대만으로는 부족한 경우가 둘 있다 —
   정책은 api_server.py 가 백킹 파일에 직접 써서 데몬이 바뀐 줄 모르고,
   ctx_watch 가 멈추면 세대가 영영 안 올라 첫 판정이 굳는다(fail-open).
   path: 마운트 기준 경로
   out_action: 판정 액션 문자열을 받을 버퍼(NULL 가능). 문맥 갱신시간 초과로 막힌 것과
               정책에 걸린 것을 로그·팝업에서 갈라 보이기 위해 같이 캐시한다.
   반환: PolicyStatus */
static int read_policy_status(const char *path,
                              char *out_action,
                              size_t out_action_size)
{
    static __thread unsigned long cached_generation = 0;
    static __thread time_t cached_at = 0;          /* 캐시한 시각(초) */
    static __thread char cached_path[PATH_MAX] = {0};
    static __thread int cached_status = POLICY_ALLOW;
    static __thread char cached_action[64] = {0};

    unsigned long now_generation = ctx_generation;
    time_t now = time(NULL);

    /* 시각을 못 읽으면(-1) 캐시를 안 쓰고 다시 판정한다 */
    if (now != (time_t)-1 &&
        now == cached_at &&
        cached_generation == now_generation &&
        cached_path[0] != '\0' &&
        strcmp(cached_path, path) == 0) {
        if (out_action != NULL && out_action_size > 0) {
            snprintf(out_action, out_action_size, "%s", cached_action);
        }

        return cached_status;
    }

    char action[64];
    memset(action, 0, sizeof(action));

    int status = resolve_policy(path, action, NULL);

    cached_generation = now_generation;
    cached_at = now;
    snprintf(cached_path, sizeof(cached_path), "%s", path);
    cached_status = status;
    snprintf(cached_action, sizeof(cached_action), "%s", action);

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

    write_log("op=read path=%s size=%zu offset=%ld result=%zd",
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

    write_log("op=write path=%s size=%zu offset=%ld result=%zd",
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
        make_fullpath(fullpath, path);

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
    make_fullpath(fullpath, path);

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

    log_result("release", path, result);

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
    make_fullpath(fullpath, path);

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
    make_fullpath(fullpath, path);

    ssize_t result = lgetxattr(fullpath,
                               name,
                               value,
                               size);

    if (result == -1) {
        result = -errno;
    }

    write_log("op=getxattr path=%s name=%s size=%zu result=%zd",
              path,
              name,
              size,
              result);

    return (int)result;
}

static int caf_listxattr(const char *path,
                         char *list,
                         size_t size)
{
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    ssize_t result = llistxattr(fullpath,
                                list,
                                size);

    if (result == -1) {
        result = -errno;
    }

    write_log("op=listxattr path=%s size=%zu result=%zd",
              path,
              size,
              result);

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
    make_fullpath(fullpath, path);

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

        make_fullpath(src_full, path_in);
        make_fullpath(dst_full, path_out);

        ssize_t policy_size = lgetxattr(src_full, POLICY_XATTR_NAME, NULL, 0);

        if (policy_size > 0) {
            char *policy_buf = malloc((size_t)policy_size);

            if (policy_buf != NULL) {
                ssize_t read_size = lgetxattr(src_full,
                                              POLICY_XATTR_NAME,
                                              policy_buf,
                                              (size_t)policy_size);

                if (read_size > 0) {
                    lsetxattr(dst_full,
                              POLICY_XATTR_NAME,
                              policy_buf,
                              (size_t)read_size,
                              0);

                    write_log("[POLICY_COPY] src=%s dst=%s size=%zd",
                              path_in, path_out, read_size);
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

   반환: 0 = 시작해도 됨, -1 = 시작 거부 */
static int shm_check_size_before_mount(void)
{
    int fd_shm = shm_open(SHM_NAME, O_RDONLY, 0600);

    if (fd_shm < 0) {
        return 0;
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
