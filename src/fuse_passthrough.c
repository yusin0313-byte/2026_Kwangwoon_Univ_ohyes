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
#include <sys/types.h>
#include <sys/xattr.h>
#include <signal.h>
#include <pthread.h>
#include <sys/un.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <stdbool.h>

// 사용자 정의 헤더 (실제 프로젝트 환경에 맞게 유지)
#include "shm_context.h"
#include "context_aggregator.h"
#include "caafs_socket.h"
#include "caafs_struct.h"

/*=========================== 기타 함수 =================================*/
/*time_t 값을 "YYYY-MM-DD HH:MM:SS" 형태로 변환 (0이면 "없음")*/
static void format_epoch(time_t t, char *buf, size_t bufsize) {
    if (t == 0) {
        snprintf(buf, bufsize, "(없음)");
        return;
    }
    struct tm *tm_info = localtime(&t);
    if (!tm_info) {
        snprintf(buf, bufsize, "(알수없음)");
        return;
    }
    snprintf(buf, bufsize, "%04d-%02d-%02d %02d:%02d:%02d",
              tm_info->tm_year + 1900, tm_info->tm_mon + 1, tm_info->tm_mday,
              tm_info->tm_hour, tm_info->tm_min, tm_info->tm_sec);
}

/*현재 문맥 출력*/
void print_context(Context* ctx) {
    char ts_buf[32];

    printf("=== Context ===\n");
    for (int i = 0; i < MAX_BT_SHOW; i++) {
        if (ctx->bt[i].rssi == 0) break;
        printf("[BT] MAC: %s, RSSI: %d, name: %s\n",
               ctx->bt[i].mac, ctx->bt[i].rssi, ctx->bt[i].name);
    }
    format_epoch(ctx->bt_updated_at, ts_buf, sizeof(ts_buf));
    printf("[BT] updated_at: %s\n", ts_buf);

    for (int i = 0; i < WIFI_CONTEXT_NEEDED; i++) {
        if (ctx->Wifis[i].signal == 0) break;
        printf("[WIFI] BSSID: %s, Signal: %d, SSID: %s\n",
               ctx->Wifis[i].bssid, ctx->Wifis[i].signal, ctx->Wifis[i].ssid);
    }
    format_epoch(ctx->wifi_updated_at, ts_buf, sizeof(ts_buf));
    printf("[WIFI] updated_at: %s\n", ts_buf);

    /* 연결된 WiFi */
    if (ctx->connected_Wifi.bssid[0] == '\0')
        printf("[CONN WIFI] (not connected)\n");
    else
        printf("[CONN WIFI] BSSID: %s, SSID: %s\n",
               ctx->connected_Wifi.bssid, ctx->connected_Wifi.ssid);
    format_epoch(ctx->connected_wifi_updated_at, ts_buf, sizeof(ts_buf));
    printf("[CONN WIFI] updated_at: %s\n", ts_buf);

    /* 연결된 BT */
    for (int i = 0; i < MAX_CONNECTED_BT; i++) {
        if (ctx->connected_bt[i].mac[0] == '\0') break;
        printf("[CONN BT] %s [%s]\n",
               ctx->connected_bt[i].name, ctx->connected_bt[i].mac);
    }
    format_epoch(ctx->connected_bt_updated_at, ts_buf, sizeof(ts_buf));
    printf("[CONN BT] updated_at: %s\n", ts_buf);

    /* 프로세스 (최근 5개만) */
    int process_total = ctx->process.count;
    if (process_total < 0) process_total = 0;
    if (process_total > MAX_PROCESS_CONTEXT) process_total = MAX_PROCESS_CONTEXT;
    int process_show = process_total < 5 ? process_total : 5;
    int process_start = process_total - process_show;

    printf("[PROCESS] count: %d\n", process_total);
    for (int i = process_start; i < process_total; i++) {
        printf("  PID: %d, NAME: %s, PATH: %s\n",
            ctx->process.list[i].pid,
            ctx->process.list[i].name,
            ctx->process.list[i].path);
    }
    format_epoch(ctx->process_updated_at, ts_buf, sizeof(ts_buf));
    printf("[PROCESS] updated_at: %s\n", ts_buf);

    printf("[GATEWAY] MAC: %s, Subnet: %s, VPN: %d\n",
           ctx->GW.gw_mac, ctx->GW.subnet, ctx->GW.tun0);
    format_epoch(ctx->gateway_updated_at, ts_buf, sizeof(ts_buf));
    printf("[GATEWAY] updated_at: %s\n", ts_buf);

    /* 장치 목록 */
    printf("[DEVICE] count: %d\n", ctx->Devices.count);

    for (int i = 0; i < ctx->Devices.count; i++)
    {
        printf("  [%s] %s | %s | %s\n",
            ctx->Devices.list[i].subsystem,
            ctx->Devices.list[i].name,
            ctx->Devices.list[i].model,
            ctx->Devices.list[i].serial);
    }
    format_epoch(ctx->device_updated_at, ts_buf, sizeof(ts_buf));
    printf("[DEVICE] updated_at: %s\n", ts_buf);
}

/*=========================== LOGGING =================================*/

static const char *rootdir = "/tmp/fuse_root";

static void make_fullpath(char fullpath[PATH_MAX], const char *path) {
    snprintf(fullpath, PATH_MAX, "%s%s", rootdir, path);
}

static void write_log(const char *fmt, ...) {
    FILE *fp = fopen("fuse_log.txt", "a");
    if (!fp) return;

    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    pid_t pid = getpid();

    if (tm_info) {
        fprintf(fp, "[%04d-%02d-%02d %02d:%02d:%02d] pid = %d ",
                tm_info->tm_year + 1900, tm_info->tm_mon + 1, tm_info->tm_mday,
                tm_info->tm_hour, tm_info->tm_min, tm_info->tm_sec, pid);
    }

    va_list ap;
    va_start(ap, fmt);
    vfprintf(fp, fmt, ap);
    va_end(ap);
    fprintf(fp, "\n");
    fclose(fp);
}

static void log_result(const char *op, const char *path, int result) {
    if (result < 0) write_log("op=%s path=%s result=%d errno=%d msg=%s", op, path, result, -result, strerror(-result));
    else write_log("op=%s path=%s result=%d", op, path, result);
}

// ============================================================================
// 2. 공유 메모리 (Context) 및 소켓 (IPC) 시스템 (방탄 패치 적용)
// ============================================================================
static Context* shm_context = NULL;
static sem_t* shm_sema = NULL;
int external_fd = -1;
struct sockaddr_un external_dst_addr;
static pthread_t ctx_watch_tid;
static int refresh_fd = -1;
struct sockaddr_un refresh_addr;

void shm_attach() {
    int fd_shm = shm_open(SHM_NAME, O_RDONLY, 0600);
    if (fd_shm < 0) {
        write_log("[ERROR] shm_open failed! Context Aggregator is NOT running.");
        shm_context = NULL;
        shm_sema = NULL;
        return; // 공유 메모리가 없으면 얌전히 돌아감 (Segfault 방지)
    }

    shm_context = mmap(NULL, sizeof(Context), PROT_READ, MAP_SHARED, fd_shm, 0);
    if (shm_context == MAP_FAILED) shm_context = NULL;

    shm_sema = sem_open(SEM_NAME, 0);
    if (shm_sema == SEM_FAILED) shm_sema = NULL;

    close(fd_shm);
}

Context* shm_read() {
    // 세마포어나 메모리가 맵핑되지 않았다면 안전하게 NULL 반환
    if (shm_context == NULL || shm_sema == NULL) return NULL;

    Context* temp_context;
    sem_wait(shm_sema);
    temp_context = shm_context;
    sem_post(shm_sema);
    return temp_context;
}

int notify_external(const char* opcode, const char* path) {
    if(external_fd < 0) return -1;
    DGRAM_External msg;
    memset(&msg, 0, sizeof(msg));
    strncpy(msg.ops, opcode, sizeof(msg.ops)-1);
    strncpy(msg.target_path, path, sizeof(msg.target_path)-1);
    ssize_t r = sendto(external_fd, &msg, sizeof(DGRAM_External), 0,
                       (struct sockaddr*)&external_dst_addr, sizeof(external_dst_addr));
    return (r == sizeof(DGRAM_External)) ? 0 : -1;
}

static void *ctx_watch(void *arg) {
    Context prev = {0};
    while (1) {
        Context *cur = shm_read();
        // 공유 메모리가 정상적으로 읽혔을 때만 memcmp 실행 (NULL 포인터 참조 방지)
        if (cur != NULL) {
            if (memcmp(cur, &prev, sizeof(Context)) != 0) {
                prev = *cur;
                write_log("[FUSE] Context Changed. Sending refresh signal.");
                sendto(refresh_fd, "r", 1, 0, (struct sockaddr*)&refresh_addr, sizeof(refresh_addr));
            }
        }
        usleep(200000); // 0.2초 대기
    }
    return NULL;
}


static int get_current_hour() {
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    return tm_info->tm_hour;
}

static int is_no_condition(const char *value) {
    return value == NULL || value[0] == '\0' || strcmp(value, "X") == 0;
}

static char *trim_spaces(char *value) {
    while (*value == ' ' || *value == '\t' || *value == '\n' || *value == '\r') value++;

    char *end = value + strlen(value);
    while (end > value && (*(end - 1) == ' ' || *(end - 1) == '\t' || *(end - 1) == '\n' || *(end - 1) == '\r')) {
        end--;
    }
    *end = '\0';
    return value;
}

static int value_in_csv(const char *csv, const char *value) {
    if (is_no_condition(csv) || value == NULL || value[0] == '\0') return 0;

    char list_buf[4096];
    snprintf(list_buf, sizeof(list_buf), "%s", csv);

    char *saveptr = NULL;
    char *token = strtok_r(list_buf, ",", &saveptr);
    while (token != NULL) {
        token = trim_spaces(token);
        if (strcmp(token, value) == 0) return 1;
        token = strtok_r(NULL, ",", &saveptr);
    }
    return 0;
}

static int hour_matches_ranges(const char *start_list, const char *end_list, int current_hour) {
    if (is_no_condition(start_list)) return 1;
    if (is_no_condition(end_list)) return 0;

    char start_buf[1024];
    char end_buf[1024];
    snprintf(start_buf, sizeof(start_buf), "%s", start_list);
    snprintf(end_buf, sizeof(end_buf), "%s", end_list);

    char *start_saveptr = NULL;
    char *end_saveptr = NULL;
    char *start_token = strtok_r(start_buf, ",", &start_saveptr);
    char *end_token = strtok_r(end_buf, ",", &end_saveptr);

    while (start_token != NULL && end_token != NULL) {
        start_token = trim_spaces(start_token);
        end_token = trim_spaces(end_token);

        if (start_token[0] >= '0' && start_token[0] <= '9' &&
            end_token[0] >= '0' && end_token[0] <= '9') {
            int start = atoi(start_token);
            int end = atoi(end_token);

            if (start <= end) {
                if (current_hour >= start && current_hour <= end) return 1;
            } else {
                if (current_hour >= start || current_hour <= end) return 1;
            }
        }

        start_token = strtok_r(NULL, ",", &start_saveptr);
        end_token = strtok_r(NULL, ",", &end_saveptr);
    }
    return 0;
}

static int wifi_matches_context(const char *wifi_list) {
    if (is_no_condition(wifi_list)) return 1;

    Context *ctx = shm_read();
    if (ctx == NULL) return 0;

    for (int i = 0; i < WIFI_CONTEXT_NEEDED; i++) {
        if (ctx->Wifis[i].signal == 0) break;
        if (value_in_csv(wifi_list, ctx->Wifis[i].bssid)) return 1;
    }
    return 0;
}

static int bt_matches_context(const char *bt_list) {
    if (is_no_condition(bt_list)) return 1;

    Context *ctx = shm_read();
    if (ctx == NULL) return 0;

    for (int i = 0; i < MAX_BT_DEVICE; i++) {
        if (ctx->bt[i].rssi == 0) break;
        if (value_in_csv(bt_list, ctx->bt[i].mac)) return 1;
    }
    return 0;
}

static int process_matches_context(const char *process_list) {
    if (is_no_condition(process_list)) return 1;

    Context *ctx = shm_read();
    if (ctx == NULL) return 0;

    int count = ctx->process.count;
    if (count > MAX_PROCESS_CONTEXT) count = MAX_PROCESS_CONTEXT;

    for (int i = 0; i < count; i++) {
        if (ctx->process.list[i].path[0] == '\0') continue;
        if (value_in_csv(process_list, ctx->process.list[i].path)) return 1;
    }
    return 0;
}

typedef enum {
    POLICY_NONE = 0,
    POLICY_HIDE = 1,
    POLICY_DENY = 2,
    POLICY_READ_ONLY = 3,
    POLICY_DENY_HIDE = 4,
    POLICY_SHOW = 5,
    POLICY_AUTO_RUN = 6
} PolicyStatus;

static int evaluate_policy_line(const char *policy_line, int current_hour, char *out_action) {
    char policy_buf[4096];
    snprintf(policy_buf, sizeof(policy_buf), "%s", policy_line);

    char *saveptr = NULL;
    char *rule_id = strtok_r(policy_buf, "|", &saveptr);
    char *start_str = strtok_r(NULL, "|", &saveptr);
    char *end_str = strtok_r(NULL, "|", &saveptr);
    char *fourth_str = strtok_r(NULL, "|", &saveptr);
    char *fifth_str = strtok_r(NULL, "|", &saveptr);
    char *sixth_str = strtok_r(NULL, "|", &saveptr);
    char *seventh_str = strtok_r(NULL, "|", &saveptr);
    char *eighth_str = strtok_r(NULL, "|", &saveptr);
    char *wifi_str = "X";
    char *bt_str = "X";
    char *process_str = "X";
    char *action_str = NULL;

    if (rule_id && start_str && end_str && fourth_str && fifth_str && sixth_str && seventh_str) {
        wifi_str = fourth_str;
        bt_str = fifth_str;
        if (eighth_str || (strcmp(seventh_str, "true") != 0 && strcmp(seventh_str, "false") != 0)) {
            process_str = sixth_str;
            action_str = seventh_str;
        } else {
            action_str = sixth_str;
        }
    } else if (rule_id && start_str && end_str && fourth_str && fifth_str && sixth_str) {
        wifi_str = fourth_str;
        bt_str = fifth_str;
        action_str = sixth_str;
    } else if (rule_id && start_str && end_str && fourth_str) {
        action_str = fourth_str;
    }

    if (!action_str) return POLICY_NONE;

    int condition_matched =
        hour_matches_ranges(start_str, end_str, current_hour) &&
        wifi_matches_context(wifi_str) &&
        bt_matches_context(bt_str) &&
        process_matches_context(process_str);

    if (!condition_matched) return POLICY_NONE;

    /* 복합 액션은 단일 액션보다 먼저 검사한다. */
    if (strstr(action_str, "deny") && strstr(action_str, "hide")) {
        strcpy(out_action, "DENY_ACCESS_HIDE");
        return POLICY_DENY_HIDE;
    }
    if (strstr(action_str, "deny")) {
        strcpy(out_action, "DENY_ACCESS");
        return POLICY_DENY;
    }
    if (strstr(action_str, "read_only")) {
        strcpy(out_action, "READ_ONLY_MODE");
        return POLICY_READ_ONLY;
    }
    if (strstr(action_str, "auto_run")) {
        strcpy(out_action, "AUTO_RUN_ALLOW");
        return POLICY_AUTO_RUN;
    }
    if (strstr(action_str, "show")) {
        strcpy(out_action, "SHOW_ALLOW");
        return POLICY_SHOW;
    }
    if (strstr(action_str, "hide")) {
        strcpy(out_action, "hide");
        return POLICY_HIDE;
    }

    return POLICY_NONE;
}

static int policy_severity(int status) {
    switch (status) {
        case POLICY_DENY:
        case POLICY_DENY_HIDE:
        case POLICY_HIDE:
            return 3;
        case POLICY_READ_ONLY:
            return 2;
        case POLICY_SHOW:
        case POLICY_AUTO_RUN:
            return 1;
        default:
            return 0;
    }
}

// ============================================================================
// 3. CAAFS 핵심 정책 평가 엔진 (xattr 파싱 + 폴더 상속)
// ============================================================================
// 한 노드의 정책만 평가한다. 같은 노드에서는 위험도가 높은 정책을 선택한다.
static int evaluate_policy_node(const char *path, char *out_action) {
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    char policy_buf[4096];
    ssize_t res = lgetxattr(fullpath, "user.cafs.policy", policy_buf, sizeof(policy_buf) - 1);
    if (res <= 0) return POLICY_NONE;

    policy_buf[res] = '\0';
    char raw_policy[4096];
    snprintf(raw_policy, sizeof(raw_policy), "%s", policy_buf);
    int current_hour = get_current_hour();

    write_log("[POLICY_NODE] path=%s hour=%d raw_xattr=%s", path, current_hour, raw_policy);

    int best_status = POLICY_NONE;
    int best_rank = 0;
    char best_action[64] = {0};

    char *line_saveptr = NULL;
    char *line = strtok_r(policy_buf, "\n", &line_saveptr);
    while (line != NULL) {
        line = trim_spaces(line);
        if (line[0] != '\0') {
            char local_action[64] = {0};
            int status = evaluate_policy_line(line, current_hour, local_action);
            int rank = policy_severity(status);

            if (status != POLICY_NONE && rank > best_rank) {
                best_status = status;
                best_rank = rank;
                snprintf(best_action, sizeof(best_action), "%s", local_action);
            }
        }
        line = strtok_r(NULL, "\n", &line_saveptr);
    }

    if (best_status != POLICY_NONE) {
        snprintf(out_action, 64, "%s", best_action);
        write_log("[POLICY_NODE_RESULT] path=%s status=%d action=%s", path, best_status, best_action);
    }

    return best_status;
}

// 대상 자신 -> 부모 -> 루트 순서로 가장 가까운 정책을 찾는다.
static int resolve_policy(const char *path, char *out_action, bool *matched_at_self) {
    if (path == NULL || path[0] != '/') return POLICY_NONE;

    char current_path[PATH_MAX];
    snprintf(current_path, sizeof(current_path), "%s", path);

    if (matched_at_self != NULL) *matched_at_self = false;

    for (int depth = 0; depth < 1024; depth++) {
        char local_action[64] = {0};
        int status = evaluate_policy_node(current_path, local_action);

        if (status != POLICY_NONE) {
            snprintf(out_action, 64, "%s", local_action);
            if (matched_at_self != NULL) *matched_at_self = (depth == 0);

            write_log("[POLICY_RESOLVE] target=%s matched=%s depth=%d status=%d action=%s",
                      path, current_path, depth, status, local_action);
            return status;
        }

        if (strcmp(current_path, "/") == 0) break;

        char *last_slash = strrchr(current_path, '/');
        if (last_slash == NULL) break;

        if (last_slash == current_path)
            current_path[1] = '\0';
        else
            *last_slash = '\0';
    }

    write_log("[POLICY_RESOLVE] target=%s matched=none status=0", path);
    return POLICY_NONE;
}

static int policy_blocks_modification(int status) {
    return status == POLICY_DENY ||
           status == POLICY_DENY_HIDE ||
           status == POLICY_READ_ONLY;
}

static int check_modification_policy(const char *operation, const char *path) {
    char action[64] = {0};
    int status = resolve_policy(path, action, NULL);

    if (!policy_blocks_modification(status)) return 0;

    write_log("[BLOCK] op=%s path=%s status=%d action=%s", operation, path, status, action);

    if (status == POLICY_READ_ONLY)
        notify_external("read_only_BLOCK", path);
    else
        notify_external("DENY_ACCESS", path);

    return -EACCES;
}

// ============================================================================
// 4. FUSE 시스템 콜백
// ============================================================================
static void *caf_init(struct fuse_conn_info *conn, struct fuse_config *cfg) {
    (void) conn;
    cfg->entry_timeout = 0;
    cfg->attr_timeout = 0;
    cfg->negative_timeout = 0;

    mkdir(rootdir, 0755);

    setlocale(LC_ALL,""); //한글 출력 용

    // 외부 파이썬 팝업용 소켓 셋업 (논블로킹)
    external_fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (external_fd >= 0) {
        fcntl(external_fd, F_SETFL, O_NONBLOCK);
        external_dst_addr.sun_family = AF_UNIX;
        strcpy(external_dst_addr.sun_path, EXT_SOCK_PATH); // caafs_socket.h 참조
    }

    // 캐시 리프레시용 소켓 셋업
    refresh_fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    refresh_addr.sun_family = AF_UNIX;
    strcpy(refresh_addr.sun_path, "/tmp/caafs.sock");

    shm_attach();
    pthread_create(&ctx_watch_tid, NULL, ctx_watch, NULL);

    write_log("op=init path=/ result=0");
    return NULL;
}

static void caf_destroy(void *private_data) {
    (void)private_data;
    if (external_fd >= 0) close(external_fd);
    if (refresh_fd >= 0) close(refresh_fd);
    pthread_cancel(ctx_watch_tid);
    pthread_join(ctx_watch_tid, NULL);
    write_log("op=destroy path=/ result=0");
}

static int caf_getattr(const char *path, struct stat *stbuf, struct fuse_file_info *fi) {
    (void) fi;
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = lstat(fullpath, stbuf);

    if (res == -1)
        res = -errno;
    else
        res = 0;

    log_result("getattr", path, res);

    return res;
}

static int caf_opendir(const char *path, struct fuse_file_info *fi)
{
    (void) fi;

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    DIR *dp = opendir(fullpath);
    if (!dp)
    {
        int res = -errno;
        log_result("opendir", path, res);
        return res;
    }

    closedir(dp);
    log_result("opendir", path, 0);
    return 0;
}

static int caf_readdir(const char *path, void *buf, fuse_fill_dir_t filler, off_t offset, struct fuse_file_info *fi, enum fuse_readdir_flags flags) {
    (void) offset; (void) fi; (void) flags;
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    DIR *dp = opendir(fullpath);
    if (!dp) return -errno;

    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
            struct stat st;
            memset(&st, 0, sizeof(struct stat));
            st.st_ino = de->d_ino;
            st.st_mode = de->d_type << 12;
            if (filler(buf, de->d_name, &st, 0, 0)) break;
            continue;
        }

        char childpath[PATH_MAX];
        if (strcmp(path, "/") == 0)
            snprintf(childpath, sizeof(childpath), "/%s", de->d_name);
        else
            snprintf(childpath, sizeof(childpath), "%s/%s", path, de->d_name);

        char action[64] = {0};
        bool matched_at_self = false;
        int status = resolve_policy(childpath, action, &matched_at_self);

        bool is_directory = false;
        if (de->d_type == DT_DIR) {
            is_directory = true;
        } else if (de->d_type == DT_UNKNOWN) {
            char child_fullpath[PATH_MAX];
            struct stat child_stat;
            make_fullpath(child_fullpath, childpath);
            if (lstat(child_fullpath, &child_stat) == 0)
                is_directory = S_ISDIR(child_stat.st_mode);
        }

        /*
         * 폴더 자신의 hide/deny+hide는 폴더 자체를 숨기지 않는다.
         * 부모로부터 상속받은 hide/deny+hide 또는 파일 자체의 hide는 목록에서 제외한다.
         */
        bool hide_from_listing =
            (status == POLICY_HIDE || status == POLICY_DENY_HIDE) &&
            !(is_directory && matched_at_self);

        if (hide_from_listing) continue;

        struct stat st;
        memset(&st, 0, sizeof(struct stat));
        st.st_ino = de->d_ino;
        st.st_mode = de->d_type << 12;

        if (filler(buf, de->d_name, &st, 0, 0)) break;
    }
    closedir(dp);

    /*공유메모리 테스트*/
    Context* curr_context;
    curr_context = shm_read();
    fprintf(stdout,"~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~\n");
    if (curr_context != NULL) print_context(curr_context);
    fprintf(stdout,"~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~\n");

    return 0;
}

static int caf_mkdir(const char *path, mode_t mode)
{
    int policy_result = check_modification_policy("mkdir", path);
    if (policy_result < 0) return policy_result;

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = mkdir(fullpath, mode);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    write_log("op=mkdir path=%s mode=%o result=%d", path, mode, res);
    return res;
}

static int caf_rmdir(const char *path)
{
    int policy_result = check_modification_policy("rmdir", path);
    if (policy_result < 0) return policy_result;

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = rmdir(fullpath);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    log_result("rmdir", path, res);
    return res;
}

static int caf_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    int policy_result = check_modification_policy("create", path);
    if (policy_result < 0) return policy_result;

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int fd = open(fullpath, fi->flags, mode);
    if (fd == -1)
    {
        int res = -errno;
        write_log("op=create path=%s flags=%d mode=%o result=%d errno=%d msg=%s", path, fi->flags, mode, res, -res, strerror(-res));
        return res;
    }

    fi->fh = fd;
    write_log("op=create path=%s flags=%d mode=%o result=0", path, fi->flags, mode);
    return 0;
}

static int caf_unlink(const char *path)
{
    int policy_result = check_modification_policy("unlink", path);
    if (policy_result < 0) return policy_result;

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = unlink(fullpath);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    log_result("unlink", path, res);
    return res;
}

static int caf_rename(const char *from, const char *to, unsigned int flags)
{
    if (flags != 0)
    {
        int res = -EINVAL;
        write_log("op=rename from=%s to=%s flags=%u result=%d errno=%d msg=%s", from, to, flags, res, -res, strerror(-res));
        return res;
    }

    int from_policy = check_modification_policy("rename_from", from);
    if (from_policy < 0) return from_policy;

    int to_policy = check_modification_policy("rename_to", to);
    if (to_policy < 0) return to_policy;

    char full_from[PATH_MAX];
    char full_to[PATH_MAX];
    make_fullpath(full_from, from);
    make_fullpath(full_to, to);

    int res = rename(full_from, full_to);
    if (res == -1)
        res = -errno;
    else
        res = 0;
    if (res < 0)
    {
        write_log("op=rename from=%s to=%s flags=%u result=%d errno=%d msg=%s", from, to, flags, res, -res, strerror(-res));
    }
    else
    {
        write_log("op=rename from=%s to=%s flags=%u result=0", from, to, flags);
    }

    return res;
}


static int caf_open(const char *path, struct fuse_file_info *fi) {
    char action[64] = {0};
    int policy_status = resolve_policy(path, action, NULL);

    // 1. 완벽한 차단 (deny)
    if (policy_status == POLICY_DENY || policy_status == POLICY_DENY_HIDE) {
        write_log("[BLOCK] Access Denied to %s. Triggering popup.", path);
        notify_external("DENY_ACCESS", path);
        return -EACCES;
    }

    // 2. 읽기 전용 (read_only) 처리 추가
    if (policy_status == POLICY_READ_ONLY) {
        // 파일을 열려는 목적(flags)이 '오직 읽기(O_RDONLY)'가 아니라면 차단!
        if ((fi->flags & O_ACCMODE) != O_RDONLY) {
            write_log("[BLOCK] Write attempt to Read-Only file: %s", path);
            // 파이썬 UI가 인식할 수 있도록 "read_only" 키워드를 포함하여 신호 전송
            notify_external("read_only_BLOCK", path);
            return -EACCES; // Permission denied 반환
        }
    }

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = open(fullpath, fi->flags);
    if (res == -1) return -errno;

    fi->fh = res;
    return 0;
}

static int caf_read(const char *path, char *buf, size_t size, off_t offset, struct fuse_file_info *fi)
{
    int fd = (int) fi->fh;
    ssize_t res = pread(fd, buf, size, offset);
    if (res == -1)
    {
        int err = -errno;
        write_log("op=read path=%s size=%zu offset=%ld result=%d errno=%d msg=%s", path, size, (long)offset, err, -err, strerror(-err));
        return err;
    }
    write_log("op=read path=%s size=%zu offset=%ld result=%zd", path, size, (long)offset, res);
    return (int)res;
}

static int caf_write(const char *path, const char *buf, size_t size, off_t offset, struct fuse_file_info *fi) {
    // ====================================================================
    // 🛡️ [보안 패치] deny 및 read_only 상태일 때 물리적 쓰기 원천 차단
    // ====================================================================
    char action[64] = {0};
    int policy_status = resolve_policy(path, action, NULL);
    if (policy_status == POLICY_DENY || policy_status == POLICY_DENY_HIDE || policy_status == POLICY_READ_ONLY) {
        return -EACCES; // 쓰기 금지
    }
    // ====================================================================

    int res = pwrite(fi->fh, buf, size, offset);
    if (res == -1) res = -errno;
    return res;
}

static int caf_chmod(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    int policy_result = check_modification_policy("chmod", path);
    if (policy_result < 0) return policy_result;

    (void)fi;
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = chmod(fullpath, mode);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    if (res < 0)
    {
        write_log("op=chmod path=%s mode=%o result=%d errno=%d msg=%s", path, mode, res, -res, strerror(-res));
    }
    else
    {
        write_log("op=chmod path=%s mode=%o result=0", path, mode);
    }

    return res;
}

static int caf_release(const char *path, struct fuse_file_info *fi)
{
    int res = close((int) fi->fh);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    log_result("release", path, res);
    return res;
}

static int caf_setxattr(const char *path, const char *name, const char *value, size_t size, int flags)
{
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = lsetxattr(fullpath, name, value, size, flags);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    write_log("op=setxattr path=%s name=%s size=%zu result=%d", path, name, size, res);
    return res;
}

static int caf_getxattr(const char *path, const char *name, char *value, size_t size)
{
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = lgetxattr(fullpath, name, value, size);
    if (res == -1)
        res = -errno;

    write_log("op=getxattr path=%s name=%s size=%zu result=%d", path, name, size, res);
    return res;
}

static int caf_listxattr(const char *path, char *list, size_t size)
{
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = llistxattr(fullpath, list, size);
    if (res == -1)
        res = -errno;

    write_log("op=listxattr path=%s size=%zu result=%d", path, size, res);
    return res;
}

static int caf_removexattr(const char *path, const char *name)
{
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = lremovexattr(fullpath, name);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    write_log("op=removexattr path=%s name=%s result=%d", path, name, res);
    return res;
}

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
    .chmod           = caf_chmod,
    .release         = caf_release,
    .setxattr        = caf_setxattr,
    .getxattr        = caf_getxattr,
    .listxattr       = caf_listxattr,
    .removexattr     = caf_removexattr
};

int main(int argc, char *argv[])
{
    umask(0);
    return fuse_main(argc, argv, &caf_oper, NULL);
}
