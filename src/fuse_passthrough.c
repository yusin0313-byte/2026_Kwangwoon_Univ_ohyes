#define FUSE_USE_VERSION 31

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
#define POLICY_XATTR_NAME "user.cafs.policy"

static void make_fullpath(char fullpath[PATH_MAX], const char *path)
{
    snprintf(fullpath, PATH_MAX, "%s%s", rootdir, path);
}

static void write_log(const char *fmt, ...)
{
    FILE *fp = fopen("fuse_log.txt", "a");

    if (fp == NULL) {
        return;
    }

    time_t now = time(NULL);
    struct tm *tm_info = NULL;

    if (now != (time_t)-1) {
        tm_info = localtime(&now);
    }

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

static int shm_snapshot(Context *out_context)
{
    if (out_context == NULL || shm_context == NULL || shm_sema == NULL) {
        return -1;
    }
    if (sem_wait(shm_sema) == -1) return -1;
    memcpy(out_context, shm_context, sizeof(Context));
    if (sem_post(shm_sema) == -1) return -1;
    return 0;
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

static void *ctx_watch(void *arg)
{
    (void)arg;

    Context prev;
    memset(&prev, 0, sizeof(prev));

    while (1) {
        Context current;

        if (shm_snapshot(&current) == 0) {
            if (memcmp(&current, &prev, sizeof(Context)) != 0) {
                prev = current;

                write_log("[FUSE] Context changed. Sending refresh signal.");

                if (refresh_fd >= 0) {
                    sendto(refresh_fd,
                           "r",
                           1,
                           0,
                           (struct sockaddr *)&refresh_addr,
                           sizeof(refresh_addr));
                }
            }
        }

        usleep(200000);
    }

    return NULL;
}

/*=========================== 시간 처리 =================================*/

static int get_current_hour(void)
{
    time_t now = time(NULL);

    if (now == (time_t)-1) {
        write_log("[ERROR] time() failed");
        return -1;
    }

    struct tm *tm_info = localtime(&now);

    if (tm_info == NULL) {
        write_log("[ERROR] localtime() failed");
        return -1;
    }

    return tm_info->tm_hour;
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

        case POLICY_DENY_HIDE:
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

/*
 * 하나의 파일 또는 폴더 노드에 직접 등록된 정책만 평가한다.
 * 같은 노드에 여러 정책이 존재하면 우선순위가 높은 정책을 반환한다.
 */
static int evaluate_policy_node(const char *path, char *out_action)
{
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    errno = 0;
    ssize_t policy_size = lgetxattr(fullpath, POLICY_XATTR_NAME, NULL, 0);
    if (policy_size < 0) {
        if (errno == ENODATA || errno == ENOTSUP) return POLICY_ALLOW;
        write_log("[POLICY_NODE] xattr size lookup failed path=%s errno=%d msg=%s",
                  path, errno, strerror(errno));
        return POLICY_DENY;
    }
    if (policy_size == 0) return POLICY_ALLOW;

    char *policy_buf = malloc((size_t)policy_size + 1);
    if (policy_buf == NULL) {
        write_log("[POLICY_NODE] allocation failed path=%s", path);
        return POLICY_DENY;
    }

    ssize_t result = lgetxattr(fullpath, POLICY_XATTR_NAME,
                               policy_buf, (size_t)policy_size);
    if (result < 0) {
        write_log("[POLICY_NODE] xattr read failed path=%s errno=%d msg=%s",
                  path, errno, strerror(errno));
        free(policy_buf);
        return POLICY_DENY;
    }
    policy_buf[result] = '\0';

    int current_hour = get_current_hour();

    if (current_hour < 0) {
        write_log("[POLICY_NODE] time lookup failed path=%s",
                  path);

        /* 시간 조건이 없는 규칙은 계속 평가한다. */
    }

    write_log("[POLICY_NODE] path=%s hour=%d raw_xattr=%s",
              path,
              current_hour,
              policy_buf);

    int best_status = POLICY_ALLOW;
    int best_rank = 0;

    char best_action[64];
    memset(best_action, 0, sizeof(best_action));

    Context context_snapshot;
    const Context *context = NULL;
    if (shm_snapshot(&context_snapshot) == 0) {
        context = &context_snapshot;
    } else {
        write_log("[POLICY_NODE] context snapshot failed path=%s", path);
    }

    char *line_saveptr = NULL;
    char *line = strtok_r(policy_buf,
                          "\n",
                          &line_saveptr);

    while (line != NULL) {
        line = trim_spaces(line);

        if (line[0] != '\0') {
            char local_action[64];
            memset(local_action, 0, sizeof(local_action));

            int status = policy_eval_line(line,
                                          current_hour,
                                          context,
                                          local_action,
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

        write_log("[POLICY_NODE_RESULT] path=%s status=%d action=%s",
                  path,
                  best_status,
                  best_action);
    }

    free(policy_buf);
    return best_status;
}

/*
 * 대상 경로부터 부모 경로, 루트 경로 순서로 정책을 탐색한다.
 * 가장 가까운 경로에서 발견된 유효 정책을 반환한다.
 */
static int resolve_policy(const char *path,
                          char *out_action,
                          bool *matched_at_self)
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

    int fallback_status = POLICY_ALLOW;
    char fallback_action[64] = {0};
    bool fallback_at_self = false;

    for (int depth = 0; depth < 1024; depth++) {
        char local_action[64];
        memset(local_action, 0, sizeof(local_action));

        int status = evaluate_policy_node(current_path,
                                          local_action);

        if (status == POLICY_SHOW ||
            status == POLICY_DENY ||
            status == POLICY_DENY_HIDE ||
            status == POLICY_HIDE) ||
            status == POLICY_AUTO_RUN) {
            snprintf(out_action,
                     64,
                     "%s",
                     local_action);

            if (matched_at_self != NULL) {
                *matched_at_self = (depth == 0);
            }

            write_log("[POLICY_RESOLVE] target=%s matched=%s "
                      "depth=%d status=%d action=%s",
                      path,
                      current_path,
                      depth,
                      status,
                      local_action);

            return status;
        }

        /* READ_ONLY는 부모의 접근 차단 여부를 계속 확인한다. */
        if (status == POLICY_READ_ONLY &&
            fallback_status == POLICY_ALLOW) {
            fallback_status = status;
            fallback_at_self = (depth == 0);
            snprintf(fallback_action, sizeof(fallback_action), "%s", local_action);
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

    if (fallback_status != POLICY_ALLOW) {
        snprintf(out_action, 64, "%s", fallback_action);
        if (matched_at_self != NULL) *matched_at_self = fallback_at_self;
        write_log("[POLICY_RESOLVE] target=%s matched=fallback status=%d action=%s",
                  path, fallback_status, fallback_action);
        return fallback_status;
    }

    write_log("[POLICY_RESOLVE] target=%s matched=none status=0", path);

    return POLICY_ALLOW;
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
        notify_external("DENY_ACCESS", path);
    }

    return -EACCES;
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

    char action[64] = {0};
    bool matched_at_self = false;
    int status = resolve_policy(path, action, &matched_at_self);
    bool hidden = (status == POLICY_HIDE || status == POLICY_DENY_HIDE) &&
                  !(S_ISDIR(stbuf->st_mode) && matched_at_self);
    if (hidden) {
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
        memset(action, 0, sizeof(action));

        bool matched_at_self = false;

        int status = resolve_policy(childpath,
                                    action,
                                    &matched_at_self);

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
            continue;
        }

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
    }

    closedir(directory);

    Context current_context;

    fprintf(stdout, "~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~\n");

    if (shm_snapshot(&current_context) == 0) {
        print_context(&current_context);
    }

    fprintf(stdout, "~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~\n");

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
        write_log("[BLOCK] Access denied path=%s",
                  path);

        notify_external("DENY_ACCESS", path);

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

    write_log("op=open path=%s flags=%d result=0",
              path,
              fi->flags);

    return 0;
}

static int caf_read(const char *path,
                    char *buf,
                    size_t size,
                    off_t offset,
                    struct fuse_file_info *fi)
{
    char action[64] = {0};
    int policy_status = resolve_policy(path, action, NULL);
    if (policy_status == POLICY_DENY ||
        policy_status == POLICY_DENY_HIDE) {
        write_log("[BLOCK] op=read path=%s status=%d action=%s",
                  path, policy_status, action);
        notify_external("DENY_ACCESS", path);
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
    if (strcmp(name, POLICY_XATTR_NAME) == 0) {
        write_log("[BLOCK] Policy xattr modification through mount path=%s", path);
        return -EACCES;
    }

    int block_result = check_modification_policy("setxattr", path);
    if (block_result != 0) return block_result;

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
    if (strcmp(name, POLICY_XATTR_NAME) == 0) {
        write_log("[BLOCK] Policy xattr removal through mount path=%s", path);
        return -EACCES;
    }

    int block_result = check_modification_policy("removexattr", path);
    if (block_result != 0) return block_result;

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
    .removexattr     = caf_removexattr
};

int main(int argc, char *argv[])
{
    umask(0);

    return fuse_main(argc,
                     argv,
                     &caf_oper,
                     NULL);
}
