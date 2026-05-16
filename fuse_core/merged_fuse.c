#define FUSE_USE_VERSION 31
#define _GNU_SOURCE

#include <fuse.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#include <sys/time.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <time.h>
#include <sys/types.h>
#include <cjson/cJSON.h>

// --- 전역 변수 및 설정 ---
static char g_source_dir[PATH_MAX] = {0};
static char g_policy_path[PATH_MAX] = {0};
static time_t g_last_policy_mtime = 0;
static pthread_mutex_t g_policy_lock = PTHREAD_MUTEX_INITIALIZER;

// 로그 파일 경로
#define LOG_FILE "/tmp/fuse_log.txt"
// 컨텍스트 정보 경로
#define CONTEXT_JSON "/dev/shm/caafs_context.json"

// --- 정책 구조체 ---
typedef struct {
    char target_path[256];
    char extension_in[256];
    char keyword_in[256];
} TargetFilters;

typedef struct {
    char key[32];
    char value[256];
} ContextCondition;

typedef struct {
    char rule_id[64];
    int priority;
    TargetFilters target;
    ContextCondition context_conditions[10];
    int condition_count;
    char action[32];
} Policy;

static Policy global_policies[50];
static int global_policy_count = 0;

// --- 유틸리티 함수 (delete_time.c 기반 로깅) ---

static void make_fullpath(char fullpath[PATH_MAX], const char *path) {
    if (strcmp(path, "/") == 0) strcpy(fullpath, g_source_dir);
    else snprintf(fullpath, PATH_MAX, "%s%s", g_source_dir, path);
}

static void write_log(const char *fmt, ...) {
    FILE *fp = fopen(LOG_FILE, "a");
    if (!fp) return;

    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    pid_t pid = getpid();

    if (tm_info) {
        fprintf(fp, "[%04d-%02d-%02d %02d:%02d:%02d] pid=%d ",
                tm_info->tm_year + 1900, tm_info->tm_mon + 1, tm_info->tm_mday,
                tm_info->tm_hour, tm_info->tm_min, tm_info->tm_sec, pid);
    } else {
        fprintf(fp, "[time_error] pid=%d ", pid);
    }

    va_list ap;
    va_start(ap, fmt);
    vfprintf(fp, fmt, ap);
    va_end(ap);

    fprintf(fp, "\n");
    fclose(fp);
}

static void log_result(const char *op, const char *path, int result) {
    if (result < 0) {
        write_log("root=%s op=%s path=%s result=%d errno=%d msg=%s",
                  g_source_dir, op, path, result, -result, strerror(-result));
    } else {
        write_log("root=%s op=%s path=%s result=%d",
                  g_source_dir, op, path, result);
    }
}

// --- 정책 관리 함수 (passthrough_fh.c 기반) ---

static void load_policies_from_json(const char* filepath) {
    FILE* fp = fopen(filepath, "r");
    if (!fp) return;
    
    fseek(fp, 0, SEEK_END); long size = ftell(fp); rewind(fp);
    char* buffer = malloc(size + 1);
    if (!buffer) { fclose(fp); return; }
    if (fread(buffer, 1, size, fp) != (size_t)size) { free(buffer); fclose(fp); return; }
    buffer[size] = '\0'; fclose(fp);
    
    cJSON* root = cJSON_Parse(buffer); free(buffer);
    if (!root) return;
    cJSON* policies_array = cJSON_GetObjectItemCaseSensitive(root, "policies");
    if (!cJSON_IsArray(policies_array)) { cJSON_Delete(root); return; }
    
    pthread_mutex_lock(&g_policy_lock);
    global_policy_count = 0;
    cJSON* item;
    cJSON_ArrayForEach(item, policies_array) {
        if (global_policy_count >= 50) break;
        Policy* p = &global_policies[global_policy_count];
        memset(p, 0, sizeof(Policy));
        
        cJSON *rid = cJSON_GetObjectItemCaseSensitive(item, "rule_id");
        if (cJSON_IsString(rid)) strncpy(p->rule_id, rid->valuestring, 63);
        
        cJSON *act = cJSON_GetObjectItemCaseSensitive(item, "action");
        if (cJSON_IsString(act)) strncpy(p->action, act->valuestring, 31);
        
        cJSON *targets = cJSON_GetObjectItemCaseSensitive(item, "target_filters");
        if (targets) {
            cJSON *tp = cJSON_GetObjectItemCaseSensitive(targets, "target_path");
            if (cJSON_IsString(tp)) strncpy(p->target.target_path, tp->valuestring, 255);
            
            cJSON *exts = cJSON_GetObjectItemCaseSensitive(targets, "extension_in");
            if (cJSON_IsArray(exts)) {
                cJSON *e; cJSON_ArrayForEach(e, exts) {
                    if(cJSON_IsString(e)) {
                        strncat(p->target.extension_in, e->valuestring, 255 - strlen(p->target.extension_in) - 1);
                        strncat(p->target.extension_in, ",", 1);
                    }
                }
            }
            
            cJSON *kws = cJSON_GetObjectItemCaseSensitive(item, "keyword_in");
            if (cJSON_IsArray(kws)) {
                cJSON *k; cJSON_ArrayForEach(k, kws) {
                    if(cJSON_IsString(k)) {
                        strncat(p->target.keyword_in, k->valuestring, 255 - strlen(p->target.keyword_in) - 1);
                        strncat(p->target.keyword_in, ",", 1);
                    }
                }
            }
        }
        
        cJSON *conds = cJSON_GetObjectItemCaseSensitive(item, "context_conditions");
        if (conds) {
            cJSON *c = conds->child;
            while (c && p->condition_count < 10) {
                strncpy(p->context_conditions[p->condition_count].key, c->string, 31);
                if (cJSON_IsNumber(c)) snprintf(p->context_conditions[p->condition_count].value, 255, "%d", c->valueint);
                else if (cJSON_IsArray(c)) {
                    cJSON *ai; cJSON_ArrayForEach(ai, c) {
                        if(cJSON_IsString(ai)) {
                            strncat(p->context_conditions[p->condition_count].value, ai->valuestring, 255 - strlen(p->context_conditions[p->condition_count].value) - 1);
                            strncat(p->context_conditions[p->condition_count].value, ",", 1);
                        }
                    }
                }
                p->condition_count++; c = c->next;
            }
        }
        global_policy_count++;
    }
    pthread_mutex_unlock(&g_policy_lock);
    cJSON_Delete(root);
    write_log("op=policy_load count=%d path=%s", global_policy_count, filepath);
}

static void reload_policy_if_changed() {
    struct stat st;
    if (stat(g_policy_path, &st) == 0) {
        if (st.st_mtime > g_last_policy_mtime) {
            load_policies_from_json(g_policy_path);
            g_last_policy_mtime = st.st_mtime;
        }
    }
}

static bool evaluate_context(Policy p, cJSON* current_state_json) {
    if (p.condition_count == 0) return true;
    for (int i = 0; i < p.condition_count; i++) {
        char* rule_key = p.context_conditions[i].key;
        char* rule_val = p.context_conditions[i].value;
        if (!rule_key || !rule_val || strlen(rule_key) == 0) continue;
        
        char target_ctx_key[32] = {0};
        if (strstr(rule_key, "time")) strcpy(target_ctx_key, "time");
        else if (strstr(rule_key, "battery")) strcpy(target_ctx_key, "battery");
        else if (strstr(rule_key, "wifi")) strcpy(target_ctx_key, "wifi");
        else strcpy(target_ctx_key, rule_key);
        
        cJSON* current_item = cJSON_GetObjectItemCaseSensitive(current_state_json, target_ctx_key);
        if (!current_item) return false;
        
        char current_val[256] = {0};
        if (cJSON_IsNumber(current_item)) snprintf(current_val, 256, "%d", current_item->valueint);
        else if (cJSON_IsString(current_item)) strncpy(current_val, current_item->valuestring, 255);
        
        if (strcmp(rule_key, "time_after") == 0) { if (atoi(current_val) < atoi(rule_val)) return false; }
        else if (strcmp(rule_key, "time_before") == 0) { if (atoi(current_val) >= atoi(rule_val)) return false; }
        else if (strcmp(rule_key, "battery_below") == 0) { if (atoi(current_val) > atoi(rule_val)) return false; }
        else if (strstr(rule_key, "_in")) { if (!strstr(rule_val, current_val)) return false; }
        else { if (strcmp(rule_val, current_val) != 0) return false; }
    }
    return true;
}

static bool is_target_file(Policy p, const char* filepath) {
    if (strncmp(filepath, p.target.target_path, strlen(p.target.target_path)) != 0) return false;
    if (strlen(p.target.extension_in) > 0) {
        const char* ext = strrchr(filepath, '.');
        if (!ext || !strstr(p.target.extension_in, ext)) return false;
    }
    if (strlen(p.target.keyword_in) > 0) {
        char temp_keywords[256]; strncpy(temp_keywords, p.target.keyword_in, 255);
        char *saveptr, *token = strtok_r(temp_keywords, ",", &saveptr);
        bool matched = false;
        while (token) { if (strstr(filepath, token)) { matched = true; break; } token = strtok_r(NULL, ",", &saveptr); }
        if (!matched) return false;
    }
    return true;
}

static const char* get_policy_action(const char* filepath) {
    reload_policy_if_changed();

    FILE* fp = fopen(CONTEXT_JSON, "r");
    if (!fp) return "allow";
    
    fseek(fp, 0, SEEK_END); long size = ftell(fp); rewind(fp);
    char* buffer = malloc(size + 1);
    if (!buffer) { fclose(fp); return "allow"; }
    if (fread(buffer, 1, size, fp) != (size_t)size) { free(buffer); fclose(fp); return "allow"; }
    buffer[size] = '\0'; fclose(fp);
    
    cJSON* ctx = cJSON_Parse(buffer); free(buffer);
    if (!ctx) return "allow";
    
    const char* action = "allow";
    pthread_mutex_lock(&g_policy_lock);
    for (int i = 0; i < global_policy_count; i++) {
        if (is_target_file(global_policies[i], filepath) && evaluate_context(global_policies[i], ctx)) {
            // Note: In real scenarios, might need to copy action string before unlocking
            // but here we use static string literals from Policy structure which is protected by lock during modification
            if (strcmp(global_policies[i].action, "hide") == 0) action = "hide";
            else if (strcmp(global_policies[i].action, "deny") == 0) action = "deny";
            else if (strcmp(global_policies[i].action, "read_only") == 0) action = "read_only";
            break;
        }
    }
    pthread_mutex_unlock(&g_policy_lock);
    
    cJSON_Delete(ctx);
    return action;
}

// --- FUSE 핸들러 구현 ---

static void *caf_init(struct fuse_conn_info *conn, struct fuse_config *cfg) {
    (void)conn; (void)cfg;
    write_log("op=init path=/ result=0 root=%s", g_source_dir);
    return NULL;
}

static void caf_destroy(void *private_data) {
    (void)private_data;
    write_log("op=destroy path=/ result=0");
}

static int caf_getattr(const char *path, struct stat *stbuf, struct fuse_file_info *fi) {
    (void)fi;
    const char* action = get_policy_action(path);
    if (strcmp(action, "hide") == 0) {
        log_result("getattr[HIDDEN]", path, -ENOENT);
        return -ENOENT;
    }

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = lstat(fullpath, stbuf);
    if (res == -1) res = -errno;
    else res = 0;

    log_result("getattr", path, res);
    return res;
}

static int caf_opendir(const char *path, struct fuse_file_info *fi) {
    (void)fi;
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    DIR *dp = opendir(fullpath);
    if (!dp) {
        int res = -errno;
        log_result("opendir", path, res);
        return res;
    }

    closedir(dp);
    log_result("opendir", path, 0);
    return 0;
}

static int caf_readdir(const char *path, void *buf, fuse_fill_dir_t filler,
                       off_t offset, struct fuse_file_info *fi,
                       enum fuse_readdir_flags flags) {
    (void)offset; (void)fi; (void)flags;
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    DIR *dp = opendir(fullpath);
    if (!dp) {
        int res = -errno;
        log_result("readdir", path, res);
        return res;
    }

    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
        struct stat st;
        memset(&st, 0, sizeof(struct stat));
        st.st_ino = de->d_ino;
        st.st_mode = de->d_type << 12;

        // Note: Individual file hiding in readdir could be added here for completeness
        if (filler(buf, de->d_name, &st, 0, 0)) break;
    }

    closedir(dp);
    log_result("readdir", path, 0);
    return 0;
}

static int caf_mkdir(const char *path, mode_t mode) {
    const char* action = get_policy_action(path);
    if (strcmp(action, "read_only") == 0 || strcmp(action, "deny") == 0) {
        log_result("mkdir[DENIED]", path, -EACCES);
        return -EACCES;
    }

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = mkdir(fullpath, mode);
    if (res == -1) res = -errno;
    else res = 0;

    log_result("mkdir", path, res);
    return res;
}

static int caf_rmdir(const char *path) {
    const char* action = get_policy_action(path);
    if (strcmp(action, "read_only") == 0 || strcmp(action, "deny") == 0) {
        log_result("rmdir[DENIED]", path, -EACCES);
        return -EACCES;
    }

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = rmdir(fullpath);
    if (res == -1) res = -errno;
    else res = 0;

    log_result("rmdir", path, res);
    return res;
}

static int caf_create(const char *path, mode_t mode, struct fuse_file_info *fi) {
    const char* action = get_policy_action(path);
    if (strcmp(action, "read_only") == 0 || strcmp(action, "deny") == 0) {
        log_result("create[DENIED]", path, -EACCES);
        return -EACCES;
    }

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int fd = open(fullpath, fi->flags, mode);
    if (fd == -1) {
        int res = -errno;
        log_result("create", path, res);
        return res;
    }

    fi->fh = fd;
    log_result("create", path, 0);
    return 0;
}

static int caf_unlink(const char *path) {
    const char* action = get_policy_action(path);
    if (strcmp(action, "read_only") == 0 || strcmp(action, "deny") == 0) {
        log_result("unlink[DENIED]", path, -EACCES);
        return -EACCES;
    }

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = unlink(fullpath);
    if (res == -1) res = -errno;
    else res = 0;

    log_result("unlink", path, res);
    return res;
}

static int caf_rename(const char *from, const char *to, unsigned int flags) {
    const char* action_from = get_policy_action(from);
    const char* action_to = get_policy_action(to);
    
    if (strcmp(action_from, "read_only") == 0 || strcmp(action_from, "deny") == 0 ||
        strcmp(action_to, "read_only") == 0 || strcmp(action_to, "deny") == 0) {
        log_result("rename[DENIED]", from, -EACCES);
        return -EACCES;
    }

    if (flags != 0) return -EINVAL;

    char full_from[PATH_MAX];
    char full_to[PATH_MAX];
    make_fullpath(full_from, from);
    make_fullpath(full_to, to);

    int res = rename(full_from, full_to);
    if (res == -1) res = -errno;
    else res = 0;

    log_result("rename", from, res);
    return res;
}

static int caf_open(const char *path, struct fuse_file_info *fi) {
    const char* action = get_policy_action(path);
    if (strcmp(action, "deny") == 0 || strcmp(action, "hide") == 0) {
        log_result("open[DENIED]", path, -EACCES);
        return -EACCES;
    }
    if (strcmp(action, "read_only") == 0 && (fi->flags & (O_WRONLY | O_RDWR))) {
        log_result("open[READ_ONLY_DENIED]", path, -EACCES);
        return -EACCES;
    }

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int fd = open(fullpath, fi->flags);
    if (fd == -1) {
        int res = -errno;
        log_result("open", path, res);
        return res;
    }

    fi->fh = fd;
    log_result("open", path, 0);
    return 0;
}

static int caf_read(const char *path, char *buf, size_t size, off_t offset,
                    struct fuse_file_info *fi) {
    ssize_t res = pread((int)fi->fh, buf, size, offset);
    if (res == -1) {
        int err = -errno;
        write_log("op=read path=%s size=%zu offset=%ld result=%d errno=%d",
                  path, size, (long)offset, err, -err);
        return err;
    }

    write_log("op=read path=%s size=%zu offset=%ld result=%zd",
              path, size, (long)offset, res);
    return (int)res;
}

static int caf_write(const char *path, const char *buf, size_t size, off_t offset,
                     struct fuse_file_info *fi) {
    // Note: Writing is already filtered in open/create via read_only check
    ssize_t res = pwrite((int)fi->fh, buf, size, offset);
    if (res == -1) {
        int err = -errno;
        write_log("op=write path=%s size=%zu offset=%ld result=%d errno=%d",
                  path, size, (long)offset, err, -err);
        return err;
    }

    write_log("op=write path=%s size=%zu offset=%ld result=%zd",
              path, size, (long)offset, res);
    return (int)res;
}

static int caf_chmod(const char *path, mode_t mode, struct fuse_file_info *fi) {
    (void)fi;
    const char* action = get_policy_action(path);
    if (strcmp(action, "read_only") == 0 || strcmp(action, "deny") == 0) {
        log_result("chmod[DENIED]", path, -EACCES);
        return -EACCES;
    }

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = chmod(fullpath, mode);
    if (res == -1) res = -errno;
    else res = 0;

    log_result("chmod", path, res);
    return res;
}

static int caf_release(const char *path, struct fuse_file_info *fi) {
    int res = close((int)fi->fh);
    if (res == -1) res = -errno;
    else res = 0;

    log_result("release", path, res);
    return res;
}

static const struct fuse_operations caf_oper = {
    .init       = caf_init,
    .destroy    = caf_destroy,
    .getattr    = caf_getattr,
    .opendir    = caf_opendir,
    .readdir    = caf_readdir,
    .mkdir      = caf_mkdir,
    .rmdir      = caf_rmdir,
    .create     = caf_create,
    .unlink     = caf_unlink,
    .rename     = caf_rename,
    .open       = caf_open,
    .read       = caf_read,
    .write      = caf_write,
    .chmod      = caf_chmod,
    .release    = caf_release
};

int main(int argc, char *argv[]) {
    umask(0);
    if (argc < 3 || argv[argc-1][0] == '-') {
        fprintf(stderr, "Usage: %s [FUSE options] <mountpoint> <source_dir>\n", argv[0]);
        return 1;
    }
    
    // 마지막 인자를 원본 디렉토리로 사용
    if (!realpath(argv[argc-1], g_source_dir)) {
        perror("realpath source_dir");
        return 1;
    }
    argc--;

    // 정책 파일 경로 설정 (상대 경로 고려)
    // 실제 환경에 맞게 조정 필요. 여기서는 Policy_CLI 디렉토리 아래를 기본으로 가정.
    snprintf(g_policy_path, PATH_MAX, "%s/../Policy_CLI/policy.json", g_source_dir);
    
    // 초기 정책 로드
    struct stat st;
    if (stat(g_policy_path, &st) == 0) {
        load_policies_from_json(g_policy_path);
        g_last_policy_mtime = st.st_mtime;
    } else {
        // 절대 경로 시도 (예시)
        strcpy(g_policy_path, "C:/Users/leeso/source/2026_Kwangwoon_Univ_ohyes/Policy_CLI/policy.json");
        if (stat(g_policy_path, &st) == 0) {
            load_policies_from_json(g_policy_path);
            g_last_policy_mtime = st.st_mtime;
        }
    }

    write_log("--- FUSE Started ---");
    write_log("source_dir=%s", g_source_dir);
    write_log("policy_path=%s", g_policy_path);

    return fuse_main(argc, argv, &caf_oper, NULL);
}
