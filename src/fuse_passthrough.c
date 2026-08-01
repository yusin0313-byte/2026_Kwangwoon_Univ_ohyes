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

// 사용자 정의 헤더 (실제 프로젝트 환경에 맞게 유지)
#include "shm_context.h"
#include "context_aggregator.h"
#include "caafs_socket.h"
#include "caafs_struct.h"

#include <signal.h>
#include <pthread.h>


/*=========================== 기타 함수 =================================*/
/*현재 문맥 출력*/
void print_context(Context* ctx) {
    printf("=== Context ===\n");
    for (int i = 0; i < MAX_BT_DEVICE; i++) {
        if (ctx->bt[i].rssi == 0) break;
        printf("[BT] MAC: %s, RSSI: %d\n", ctx->bt[i].mac, ctx->bt[i].rssi);
    }
    for (int i = 0; i < WIFI_CONTEXT_NEEDED; i++) {
        if (ctx->Wifis[i].signal == 0) break;
        printf("[WIFI] BSSID: %s, Signal: %d, SSID: %s\n",
               ctx->Wifis[i].bssid, ctx->Wifis[i].signal, ctx->Wifis[i].ssid);
    }
    if (ctx->connected_Wifi.bssid[0] != '\0') {
        printf("[CONN WIFI] BSSID: %s, SSID: %s\n",
               ctx->connected_Wifi.bssid, ctx->connected_Wifi.ssid);
    }
    for (int i = 0; i < MAX_CONNECTED_BT; i++) {
        if (ctx->connected_bt[i].mac[0] == '\0') break;
        printf("[CONN BT] %s [%s]\n",
               ctx->connected_bt[i].name, ctx->connected_bt[i].mac);
    }
}

/*=========================== LOGGING =================================*/

// 원본 디렉토리
// 지정할 수 있게 구현 후 추후 변수로 변경해야함

static const char *rootdir = "/tmp/fuse_root";

// ============================================================================
// 1. 유틸리티 및 로깅 시스템
// ============================================================================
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
int external_fd;
struct sockaddr_un external_dst_addr;
static pthread_t ctx_watch_tid;
static int refresh_fd;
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

static int network_matches_context(const char *network_list) {
    if (is_no_condition(network_list)) return 1;

    Context *ctx = shm_read();
    if (ctx == NULL) return 0;

    char value[256];

    if (ctx->GW.gw_mac[0] != '\0') {
        snprintf(value, sizeof(value), "gw:%s", ctx->GW.gw_mac);
        if (value_in_csv(network_list, value)) return 1;
    }

    if (ctx->GW.subnet[0] != '\0') {
        snprintf(value, sizeof(value), "subnet:%s", ctx->GW.subnet);
        if (value_in_csv(network_list, value)) return 1;
    }

    snprintf(value, sizeof(value), "vpn:%s", ctx->GW.tun0 ? "on" : "off");
    if (value_in_csv(network_list, value)) return 1;

    if (ctx->connected_Wifi.bssid[0] != '\0') {
        snprintf(value, sizeof(value), "connected_wifi:%s", ctx->connected_Wifi.bssid);
        if (value_in_csv(network_list, value)) return 1;
    }

    return 0;
}

static int device_matches_context(const char *device_list) {
    if (is_no_condition(device_list)) return 1;

    Context *ctx = shm_read();
    if (ctx == NULL) return 0;

    int count = ctx->Devices.count;
    if (count > DEVICE_MAX) count = DEVICE_MAX;

    for (int i = 0; i < count; i++) {
        DeviceInfo *device = &ctx->Devices.list[i];
        char value[512];
        snprintf(value, sizeof(value), "device:%s:%s:%s:%s",
                 device->subsystem,
                 device->model,
                 device->serial,
                 device->name);
        if (value_in_csv(device_list, value)) return 1;
    }

    return 0;
}

static int evaluate_policy_line(const char *policy_line, int current_hour, char *out_action) {
    char policy_buf[4096];
    snprintf(policy_buf, sizeof(policy_buf), "%s", policy_line);

    char *saveptr;
    char *parts[10] = {0};
    int part_count = 0;
    char *part = strtok_r(policy_buf, "|", &saveptr);
    while (part != NULL && part_count < 10) {
        parts[part_count++] = part;
        part = strtok_r(NULL, "|", &saveptr);
    }

    char *rule_id = part_count > 0 ? parts[0] : NULL;
    char *start_str = part_count > 1 ? parts[1] : NULL;
    char *end_str = part_count > 2 ? parts[2] : NULL;
    char *fourth_str = part_count > 3 ? parts[3] : NULL;
    char *fifth_str = part_count > 4 ? parts[4] : NULL;
    char *sixth_str = part_count > 5 ? parts[5] : NULL;
    char *seventh_str = part_count > 6 ? parts[6] : NULL;
    char *eighth_str = part_count > 7 ? parts[7] : NULL;
    char *wifi_str = "X";
    char *bt_str = "X";
    char *process_str = "X";
    char *network_str = "X";
    char *device_str = "X";
    char *action_str = NULL;
    char *option_str = NULL;

    if (part_count >= 9 && rule_id && start_str && end_str) {
        wifi_str = fourth_str;
        bt_str = fifth_str;
        process_str = sixth_str;
        network_str = seventh_str;
        device_str = eighth_str;
        action_str = parts[8];
        option_str = part_count >= 10 ? parts[9] : NULL;
    } else if (rule_id && start_str && end_str && fourth_str && fifth_str && sixth_str && seventh_str) {
        wifi_str = fourth_str;
        bt_str = fifth_str;
        if (eighth_str || (strcmp(seventh_str, "true") != 0 && strcmp(seventh_str, "false") != 0)) {
            process_str = sixth_str;
            action_str = seventh_str;
            option_str = eighth_str;
        } else {
            action_str = sixth_str;
            option_str = seventh_str;
        }
    } else if (rule_id && start_str && end_str && fourth_str && fifth_str && sixth_str) {
        wifi_str = fourth_str;
        bt_str = fifth_str;
        action_str = sixth_str;
    } else if (rule_id && start_str && end_str && fourth_str) {
        action_str = fourth_str;
    }

    if (!action_str) return 0;

    int condition_matched =
        hour_matches_ranges(start_str, end_str, current_hour) &&
        wifi_matches_context(wifi_str) &&
        bt_matches_context(bt_str) &&
        process_matches_context(process_str) &&
        network_matches_context(network_str) &&
        device_matches_context(device_str);

    if (!condition_matched) return 0;

    if (strstr(action_str, "hide")) {
        strcpy(out_action, "DENY_ACCESS_HIDE");
        return 4;
    } else if (strstr(action_str, "deny")) {
        int hide_enabled = option_str && strcmp(option_str, "true") == 0;
        strcpy(out_action, hide_enabled ? "DENY_ACCESS_HIDE" : "DENY_ACCESS");
        return hide_enabled ? 4 : 2;
    } else if (strstr(action_str, "read_only")) {
        strcpy(out_action, "READ_ONLY_MODE");
        return 3;
    }

    return 0;
}


// ============================================================================
// 3. CAAFS 핵심 정책 평가 엔진 (xattr 파싱)
// ============================================================================
// 반환값: 0 (허용), 1 (legacy hide), 2 (deny), 3 (read_only), 4 (deny + hide)
static int evaluate_policy(const char *path, char *out_action) {
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    char policy_buf[4096];
    ssize_t res = lgetxattr(fullpath, "user.cafs.policy", policy_buf, sizeof(policy_buf) - 1);
    if (res <= 0) return 0; // 정책이 없으면 통과

    policy_buf[res] = '\0';
    char raw_policy[4096];
    snprintf(raw_policy, sizeof(raw_policy), "%s", policy_buf);
    int current_hour = get_current_hour();

    // [엑스레이 디버그] 파이썬이 쓴 raw 문자열 확인
    write_log("[POLICY] path: %s | hour: %d | raw_xattr: %s", path, current_hour, raw_policy);

    // ====================================================================
    // 🛡️ [파이썬 포맷 파싱]
    // 최신: rule_id | start_t[,start_t...] | end_t[,end_t...] | wifi[,wifi...] | bt[,bt...] | process[,process...] | network[,network...] | device[,device...] | action | option
    // 구버전: rule_id | start_t | end_t | action
    // ====================================================================
    char policies_buf[4096];
    snprintf(policies_buf, sizeof(policies_buf), "%s", raw_policy);

    char *line_saveptr;
    char *line = strtok_r(policies_buf, "\n", &line_saveptr);
    while (line != NULL) {
        line = trim_spaces(line);
        if (line[0] != '\0') {
            int policy_status = evaluate_policy_line(line, current_hour, out_action);
            if (policy_status != 0) {
                return policy_status;
            }
        }
        line = strtok_r(NULL, "\n", &line_saveptr);
    }

    return 0; // 걸리지 않으면 무사 통과
}

// ============================================================================
// 4. FUSE 시스템 콜백
// ============================================================================
static void *caf_init(struct fuse_conn_info *conn, struct fuse_config *cfg) {
    (void) conn;
    cfg->entry_timeout = 0;
    cfg->attr_timeout = 0;
    cfg->negative_timeout = 0;

    if (mkdir(rootdir, 0755) == -1 && errno != EEXIST) {
        fprintf(stderr, "Failed to create FUSE data directory %s: %s\n",
                rootdir, strerror(errno));
        write_log("op=init path=%s result=-1 error=%s", rootdir, strerror(errno));
        return NULL;
    }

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
    if (res == -1) res = -errno;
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
        char childpath[PATH_MAX];
        snprintf(childpath, PATH_MAX, "%s/%s", path, de->d_name);

        // [파이프라인 변조] 평가 결과가 '1 (hide)'이면 filler를 호출하지 않고 건너뜀 (목록에서 증발)
        char action[64] = {0};
        int policy_status = evaluate_policy(childpath, action);
        if (policy_status == 1 || policy_status == 4) {
            continue; 
        }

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
    print_context(curr_context);
    fprintf(stdout,"~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~\n");

    return 0;
}


static int caf_mkdir(const char *path, mode_t mode)
{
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
    int policy_status = evaluate_policy(path, action);
    
    // 1. 완벽한 차단 (deny)
    if (policy_status == 2 || policy_status == 4) {
        write_log("[BLOCK] Access Denied to %s. Triggering popup.", path);
        notify_external("DENY_ACCESS", path); 
        return -EACCES; 
    }
    
    // 2. 읽기 전용 (read_only) 처리 추가
    if (policy_status == 3) {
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
    int policy_status = evaluate_policy(path, action);
    if (policy_status == 2 || policy_status == 3 || policy_status == 4) {
        return -EACCES; // 쓰기 금지
    }
    // ====================================================================

    int res = pwrite(fi->fh, buf, size, offset);
    if (res == -1) res = -errno;
    return res;
}

static int caf_chmod(const char *path, mode_t mode, struct fuse_file_info *fi)
{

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
