#define FUSE_USE_VERSION 31

#include <fuse3/fuse.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/time.h>
#include <limits.h>
#include <time.h>
#include <pthread.h>

/*
 * Minimal context-aware passthrough FUSE filesystem
 *
 * Features
 * 1) Logging: open/read/write/readdir/unlink/rename etc. are appended to a TSV log file.
 * 2) Pattern collection: per-file access count / last access / last write are tracked in memory.
 * 3) Explorer-visible changes: two virtual directories are exposed at mount root:
 *      /__recent__   -> recently accessed files
 *      /__frequent__ -> frequently accessed files
 *
 * Example
 *   mkdir -p /tmp/backing /tmp/mnt
 *   gcc context_fuse_fs.c `pkg-config fuse3 --cflags --libs` -o contextfs -lpthread
 *   ./contextfs /tmp/mnt -o root=/tmp/backing
 *
 * Notes
 * - This is a best-effort demo implementation for a graduation project / prototype.
 * - Virtual directories are read-only views.
 * - They list files recorded in the runtime log/history.
 */

// 파일 사용 기록
typedef struct UsageStat {
    char relpath[PATH_MAX]; //
    unsigned long access_count; // 접근 횟수
    time_t last_access; // 마지막으로 읽거나 연 시간
    time_t last_write; // 마지막으로 수정한 시간
    struct UsageStat *next;
} UsageStat;

typedef struct {
    char root[PATH_MAX]; // 실제 디렉토리 경로
    char log_path[PATH_MAX]; // 로그 파일 경로
    pthread_mutex_t lock; // ??
    UsageStat *stats; // 파일 사용 통계 연결리스트 시작점 ??
} ContextFS;

static const char *VRECENT = "/__recent__"; // 최근한 접근 파일
static const char *VFREQ   = "/__frequent__"; // 자주 접근한 파일

static ContextFS g_ctx; // 전역 ?

// 문자열이 특정 접두사로 시작하는지 검사
static int starts_with(const char *s, const char *prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

// 경로 검사?
static int is_virtual_root(const char *path) {
    return strcmp(path, VRECENT) == 0 || strcmp(path, VFREQ) == 0;
}

// 가상 디렉토리 내부 파일인지 검사
static int is_under_virtual(const char *path) {
    return starts_with(path, "/__recent__/") || starts_with(path, "/__frequent__/");
}

// 보이는 경로를 실제 backing 디렉토리 경로로 변경
static const char *virtual_child_to_rel(const char *path) {
    if (starts_with(path, "/__recent__/")) return path + strlen("/__recent__/");
    if (starts_with(path, "/__frequent__/")) return path + strlen("/__frequent__/");
    return NULL;
}

static void make_real_path(char out[PATH_MAX], const char *path) {
    if (strcmp(path, "/") == 0) {
        snprintf(out, PATH_MAX, "%s", g_ctx.root);
        return;
    }

    if (is_under_virtual(path)) {
        const char *rel = virtual_child_to_rel(path);
        snprintf(out, PATH_MAX, "%s/%s", g_ctx.root, rel);
        return;
    }

    snprintf(out, PATH_MAX, "%s%s", g_ctx.root, path);
}

static const char *op_to_str(int write_mode) {
    return write_mode ? "write" : "read";
}

static UsageStat *find_stat_locked(const char *relpath) {
    UsageStat *cur = g_ctx.stats;
    while (cur) {
        if (strcmp(cur->relpath, relpath) == 0) return cur;
        cur = cur->next;
    }
    return NULL;
}

static UsageStat *ensure_stat_locked(const char *relpath) {
    UsageStat *node = find_stat_locked(relpath);
    if (node) return node;

    node = (UsageStat *)calloc(1, sizeof(UsageStat));
    if (!node) return NULL;
    strncpy(node->relpath, relpath, PATH_MAX - 1);
    node->next = g_ctx.stats;
    g_ctx.stats = node;
    return node;
}

static void append_log_line(const char *op, const char *path, int result_code, size_t size_hint) {
    FILE *fp;
    time_t now = time(NULL);
    struct fuse_context *fc = fuse_get_context();
    pid_t pid = fc ? fc->pid : -1;

    pthread_mutex_lock(&g_ctx.lock);
    fp = fopen(g_ctx.log_path, "a");
    if (fp) {
        fprintf(fp, "%ld\t%d\t%s\t%s\t%d\t%zu\n",
                (long)now, (int)pid, op, path, result_code, size_hint);
        fclose(fp);
    }
    pthread_mutex_unlock(&g_ctx.lock);
}

static void update_usage(const char *user_path, int is_write) {
    if (strcmp(user_path, "/") == 0 || is_virtual_root(user_path) || is_under_virtual(user_path)) return;

    const char *rel = user_path[0] == '/' ? user_path + 1 : user_path;
    time_t now = time(NULL);

    pthread_mutex_lock(&g_ctx.lock);
    UsageStat *st = ensure_stat_locked(rel);
    if (st) {
        st->access_count++;
        st->last_access = now;
        if (is_write) st->last_write = now;
    }
    pthread_mutex_unlock(&g_ctx.lock);
}

static void replay_log_for_patterns(void) {
    FILE *fp = fopen(g_ctx.log_path, "r");
    if (!fp) return;

    char line[4096];
    while (fgets(line, sizeof(line), fp)) {
        long ts = 0;
        int pid = 0;
        char op[64] = {0};
        char path[PATH_MAX] = {0};
        int rc = 0;
        size_t size_hint = 0;

        int n = sscanf(line, "%ld\t%d\t%63[^\t]\t%4095[^\t]\t%d\t%zu",
                       &ts, &pid, op, path, &rc, &size_hint);
        (void)pid;
        (void)size_hint;
        if (n < 5 || rc < 0) continue;
        if (strcmp(path, "/") == 0 || is_virtual_root(path) || is_under_virtual(path)) continue;
        if (strcmp(op, "open") && strcmp(op, "read") && strcmp(op, "write") && strcmp(op, "create")) continue;

        const char *rel = path[0] == '/' ? path + 1 : path;
        pthread_mutex_lock(&g_ctx.lock);
        UsageStat *st = ensure_stat_locked(rel);
        if (st) {
            st->access_count++;
            st->last_access = (time_t)ts;
            if (!strcmp(op, "write") || !strcmp(op, "create")) st->last_write = (time_t)ts;
        }
        pthread_mutex_unlock(&g_ctx.lock);
    }
    fclose(fp);
}

static int stat_exists_in_backing(const char *relpath, struct stat *st) {
    char real[PATH_MAX];
    snprintf(real, PATH_MAX, "%s/%s", g_ctx.root, relpath);
    return lstat(real, st) == 0;
}

static int usage_to_array(UsageStat ***out_arr) {
    int count = 0;
    UsageStat *cur;

    pthread_mutex_lock(&g_ctx.lock);
    for (cur = g_ctx.stats; cur; cur = cur->next) count++;
    UsageStat **arr = NULL;
    if (count > 0) {
        arr = (UsageStat **)calloc(count, sizeof(UsageStat *));
        if (!arr) {
            pthread_mutex_unlock(&g_ctx.lock);
            return -ENOMEM;
        }
        int i = 0;
        for (cur = g_ctx.stats; cur; cur = cur->next) arr[i++] = cur;
    }
    pthread_mutex_unlock(&g_ctx.lock);

    *out_arr = arr;
    return count;
}

static int cmp_recent(const void *a, const void *b) {
    const UsageStat *x = *(const UsageStat **)a;
    const UsageStat *y = *(const UsageStat **)b;
    if (x->last_access < y->last_access) return 1;
    if (x->last_access > y->last_access) return -1;
    return strcmp(x->relpath, y->relpath);
}

static int cmp_frequent(const void *a, const void *b) {
    const UsageStat *x = *(const UsageStat **)a;
    const UsageStat *y = *(const UsageStat **)b;
    if (x->access_count < y->access_count) return 1;
    if (x->access_count > y->access_count) return -1;
    if (x->last_access < y->last_access) return 1;
    if (x->last_access > y->last_access) return -1;
    return strcmp(x->relpath, y->relpath);
}

static int fill_virtual_dir(void *buf, fuse_fill_dir_t filler, int mode_recent) {
    UsageStat **arr = NULL;
    int count = usage_to_array(&arr);
    if (count < 0) return count;
    if (count == 0) {
        free(arr);
        return 0;
    }

    qsort(arr, count, sizeof(UsageStat *), mode_recent ? cmp_recent : cmp_frequent);

    for (int i = 0; i < count; i++) {
        struct stat st;
        memset(&st, 0, sizeof(st));
        if (!stat_exists_in_backing(arr[i]->relpath, &st)) continue;
        if (!S_ISREG(st.st_mode)) continue;
        filler(buf, arr[i]->relpath, &st, 0, 0);
    }

    free(arr);
    return 0;
}

static void *ctxfs_init(struct fuse_conn_info *conn, struct fuse_config *cfg) {
    (void)conn;
    cfg->use_ino = 1;
    cfg->nullpath_ok = 0;
    cfg->kernel_cache = 0;
    replay_log_for_patterns();
    append_log_line("init", "/", 0, 0);
    return NULL;
}

static void ctxfs_destroy(void *private_data) {
    (void)private_data;
    append_log_line("destroy", "/", 0, 0);

    pthread_mutex_lock(&g_ctx.lock);
    UsageStat *cur = g_ctx.stats;
    while (cur) {
        UsageStat *next = cur->next;
        free(cur);
        cur = next;
    }
    g_ctx.stats = NULL;
    pthread_mutex_unlock(&g_ctx.lock);
    pthread_mutex_destroy(&g_ctx.lock);
}

static int ctxfs_getattr(const char *path, struct stat *stbuf, struct fuse_file_info *fi) {
    (void)fi;
    memset(stbuf, 0, sizeof(struct stat));

    if (strcmp(path, "/") == 0) {
        char real[PATH_MAX];
        make_real_path(real, "/");
        int res = lstat(real, stbuf);
        append_log_line("getattr", path, res == -1 ? -errno : 0, 0);
        return res == -1 ? -errno : 0;
    }

    if (is_virtual_root(path)) {
        stbuf->st_mode = S_IFDIR | 0555;
        stbuf->st_nlink = 2;
        append_log_line("getattr", path, 0, 0);
        return 0;
    }

    char real[PATH_MAX];
    make_real_path(real, path);
    int res = lstat(real, stbuf);
    append_log_line("getattr", path, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static int ctxfs_access(const char *path, int mask) {
    if (is_virtual_root(path)) return (mask & W_OK) ? -EROFS : 0;
    if (is_under_virtual(path) && (mask & W_OK)) return -EROFS;

    char real[PATH_MAX];
    make_real_path(real, path);
    int res = access(real, mask);
    append_log_line("access", path, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static int ctxfs_readlink(const char *path, char *buf, size_t size) {
    if (is_virtual_root(path) || is_under_virtual(path)) return -EINVAL;
    char real[PATH_MAX];
    make_real_path(real, path);
    int res = readlink(real, buf, size - 1);
    if (res == -1) {
        append_log_line("readlink", path, -errno, 0);
        return -errno;
    }
    buf[res] = '\0';
    append_log_line("readlink", path, 0, (size_t)res);
    return 0;
}

static int ctxfs_readdir(const char *path, void *buf, fuse_fill_dir_t filler,
                         off_t offset, struct fuse_file_info *fi,
                         enum fuse_readdir_flags flags) {
    (void)offset;
    (void)fi;
    (void)flags;

    filler(buf, ".", NULL, 0, 0);
    filler(buf, "..", NULL, 0, 0);

    if (strcmp(path, "/") == 0) {
        DIR *dp;
        struct dirent *de;
        char real[PATH_MAX];
        make_real_path(real, "/");

        dp = opendir(real);
        if (dp == NULL) {
            append_log_line("readdir", path, -errno, 0);
            return -errno;
        }

        filler(buf, "__recent__", NULL, 0, 0);
        filler(buf, "__frequent__", NULL, 0, 0);

        while ((de = readdir(dp)) != NULL) {
            struct stat st;
            memset(&st, 0, sizeof(st));
            st.st_ino = de->d_ino;
            st.st_mode = de->d_type << 12;
            filler(buf, de->d_name, &st, 0, 0);
        }
        closedir(dp);
        append_log_line("readdir", path, 0, 0);
        return 0;
    }

    if (strcmp(path, VRECENT) == 0) {
        int rc = fill_virtual_dir(buf, filler, 1);
        append_log_line("readdir", path, rc < 0 ? rc : 0, 0);
        return rc < 0 ? rc : 0;
    }

    if (strcmp(path, VFREQ) == 0) {
        int rc = fill_virtual_dir(buf, filler, 0);
        append_log_line("readdir", path, rc < 0 ? rc : 0, 0);
        return rc < 0 ? rc : 0;
    }

    if (is_under_virtual(path)) {
        append_log_line("readdir", path, -ENOTDIR, 0);
        return -ENOTDIR;
    }

    DIR *dp;
    struct dirent *de;
    char real[PATH_MAX];
    make_real_path(real, path);
    dp = opendir(real);
    if (dp == NULL) {
        append_log_line("readdir", path, -errno, 0);
        return -errno;
    }

    while ((de = readdir(dp)) != NULL) {
        struct stat st;
        memset(&st, 0, sizeof(st));
        st.st_ino = de->d_ino;
        st.st_mode = de->d_type << 12;
        filler(buf, de->d_name, &st, 0, 0);
    }
    closedir(dp);
    append_log_line("readdir", path, 0, 0);
    return 0;
}

static int ctxfs_mknod(const char *path, mode_t mode, dev_t rdev) {
    if (is_virtual_root(path) || is_under_virtual(path)) return -EROFS;
    char real[PATH_MAX];
    make_real_path(real, path);
    int res;

    if (S_ISREG(mode)) {
        res = open(real, O_CREAT | O_EXCL | O_WRONLY, mode);
        if (res >= 0) res = close(res);
    } else if (S_ISFIFO(mode)) {
        res = mkfifo(real, mode);
    } else {
        res = mknod(real, mode, rdev);
    }

    append_log_line("mknod", path, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static int ctxfs_mkdir(const char *path, mode_t mode) {
    if (is_virtual_root(path) || is_under_virtual(path)) return -EROFS;
    char real[PATH_MAX];
    make_real_path(real, path);
    int res = mkdir(real, mode);
    append_log_line("mkdir", path, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static int ctxfs_unlink(const char *path) {
    if (is_virtual_root(path) || is_under_virtual(path)) return -EROFS;
    char real[PATH_MAX];
    make_real_path(real, path);
    int res = unlink(real);
    append_log_line("unlink", path, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static int ctxfs_rmdir(const char *path) {
    if (is_virtual_root(path) || is_under_virtual(path)) return -EROFS;
    char real[PATH_MAX];
    make_real_path(real, path);
    int res = rmdir(real);
    append_log_line("rmdir", path, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static int ctxfs_symlink(const char *from, const char *to) {
    if (is_virtual_root(to) || is_under_virtual(to)) return -EROFS;
    char real_to[PATH_MAX];
    make_real_path(real_to, to);
    int res = symlink(from, real_to);
    append_log_line("symlink", to, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static int ctxfs_rename(const char *from, const char *to, unsigned int flags) {
    if (flags) return -EINVAL;
    if (is_virtual_root(from) || is_virtual_root(to) || is_under_virtual(from) || is_under_virtual(to)) return -EROFS;
    char real_from[PATH_MAX], real_to[PATH_MAX];
    make_real_path(real_from, from);
    make_real_path(real_to, to);
    int res = rename(real_from, real_to);
    append_log_line("rename", from, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static int ctxfs_link(const char *from, const char *to) {
    if (is_virtual_root(to) || is_under_virtual(to)) return -EROFS;
    if (is_virtual_root(from) || is_under_virtual(from)) return -EROFS;
    char real_from[PATH_MAX], real_to[PATH_MAX];
    make_real_path(real_from, from);
    make_real_path(real_to, to);
    int res = link(real_from, real_to);
    append_log_line("link", to, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static int ctxfs_chmod(const char *path, mode_t mode, struct fuse_file_info *fi) {
    (void)fi;
    if (is_virtual_root(path) || is_under_virtual(path)) return -EROFS;
    char real[PATH_MAX];
    make_real_path(real, path);
    int res = chmod(real, mode);
    append_log_line("chmod", path, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static int ctxfs_chown(const char *path, uid_t uid, gid_t gid, struct fuse_file_info *fi) {
    (void)fi;
    if (is_virtual_root(path) || is_under_virtual(path)) return -EROFS;
    char real[PATH_MAX];
    make_real_path(real, path);
    int res = lchown(real, uid, gid);
    append_log_line("chown", path, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static int ctxfs_truncate(const char *path, off_t size, struct fuse_file_info *fi) {
    (void)fi;
    if (is_virtual_root(path) || is_under_virtual(path)) return -EROFS;
    char real[PATH_MAX];
    make_real_path(real, path);
    int res = truncate(real, size);
    append_log_line("truncate", path, res == -1 ? -errno : 0, (size_t)size);
    if (res == 0) update_usage(path, 1);
    return res == -1 ? -errno : 0;
}

static int ctxfs_utimens(const char *path, const struct timespec ts[2], struct fuse_file_info *fi) {
    (void)fi;
    if (is_virtual_root(path) || is_under_virtual(path)) return -EROFS;
    char real[PATH_MAX];
    make_real_path(real, path);
    int res = utimensat(0, real, ts, AT_SYMLINK_NOFOLLOW);
    append_log_line("utimens", path, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static int ctxfs_open(const char *path, struct fuse_file_info *fi) {
    if (is_virtual_root(path)) return -EISDIR;
    if (is_under_virtual(path) && ((fi->flags & O_ACCMODE) != O_RDONLY)) return -EROFS;

    char real[PATH_MAX];
    make_real_path(real, path);
    int fd = open(real, fi->flags);
    if (fd == -1) {
        append_log_line("open", path, -errno, 0);
        return -errno;
    }

    fi->fh = (uint64_t)fd;
    append_log_line("open", path, 0, 0);
    update_usage(path, ((fi->flags & O_ACCMODE) != O_RDONLY));
    return 0;
}

static int ctxfs_create(const char *path, mode_t mode, struct fuse_file_info *fi) {
    if (is_virtual_root(path) || is_under_virtual(path)) return -EROFS;
    char real[PATH_MAX];
    make_real_path(real, path);
    int fd = open(real, fi->flags, mode);
    if (fd == -1) {
        append_log_line("create", path, -errno, 0);
        return -errno;
    }
    fi->fh = (uint64_t)fd;
    append_log_line("create", path, 0, 0);
    update_usage(path, 1);
    return 0;
}

static int ctxfs_read(const char *path, char *buf, size_t size, off_t offset,
                      struct fuse_file_info *fi) {
    int fd = (int)fi->fh;
    int res = pread(fd, buf, size, offset);
    if (res == -1) {
        append_log_line("read", path, -errno, size);
        return -errno;
    }
    append_log_line("read", path, res, size);
    update_usage(path, 0);
    return res;
}

static int ctxfs_write(const char *path, const char *buf, size_t size,
                       off_t offset, struct fuse_file_info *fi) {
    if (is_virtual_root(path) || is_under_virtual(path)) return -EROFS;
    int fd = (int)fi->fh;
    int res = pwrite(fd, buf, size, offset);
    if (res == -1) {
        append_log_line("write", path, -errno, size);
        return -errno;
    }
    append_log_line("write", path, res, size);
    update_usage(path, 1);
    return res;
}

static int ctxfs_statfs(const char *path, struct statvfs *stbuf) {
    char real[PATH_MAX];
    make_real_path(real, starts_with(path, "/__") ? "/" : path);
    int res = statvfs(real, stbuf);
    append_log_line("statfs", path, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static int ctxfs_release(const char *path, struct fuse_file_info *fi) {
    (void)path;
    close((int)fi->fh);
    append_log_line("release", path, 0, 0);
    return 0;
}

static int ctxfs_fsync(const char *path, int isdatasync, struct fuse_file_info *fi) {
    (void)path;
    int res;
#ifdef HAVE_FDATASYNC
    if (isdatasync)
        res = fdatasync((int)fi->fh);
    else
#endif
        res = fsync((int)fi->fh);
    append_log_line("fsync", path, res == -1 ? -errno : 0, 0);
    return res == -1 ? -errno : 0;
}

static const struct fuse_operations ctxfs_oper = {
    .init       = ctxfs_init,
    .destroy    = ctxfs_destroy,
    .getattr    = ctxfs_getattr,
    .access     = ctxfs_access,
    .readlink   = ctxfs_readlink,
    .readdir    = ctxfs_readdir,
    .mknod      = ctxfs_mknod,
    .mkdir      = ctxfs_mkdir,
    .symlink    = ctxfs_symlink,
    .unlink     = ctxfs_unlink,
    .rmdir      = ctxfs_rmdir,
    .rename     = ctxfs_rename,
    .link       = ctxfs_link,
    .chmod      = ctxfs_chmod,
    .chown      = ctxfs_chown,
    .truncate   = ctxfs_truncate,
    .utimens    = ctxfs_utimens,
    .open       = ctxfs_open,
    .create     = ctxfs_create,
    .read       = ctxfs_read,
    .write      = ctxfs_write,
    .statfs     = ctxfs_statfs,
    .release    = ctxfs_release,
    .fsync      = ctxfs_fsync,
};

static int parse_root_option(int *argc, char ***argv) {
    const char *prefix = "root=";
    size_t prefix_len = strlen(prefix);
    for (int i = 1; i < *argc; i++) {
        if (strncmp((*argv)[i], "-o", 2) == 0) {
            const char *opt = NULL;
            if (strlen((*argv)[i]) > 2) {
                opt = (*argv)[i] + 2;
            } else if (i + 1 < *argc) {
                opt = (*argv)[i + 1];
            }
            if (opt && strstr(opt, prefix)) {
                const char *pos = strstr(opt, prefix);
                pos += prefix_len;
                char tmp[PATH_MAX] = {0};
                int j = 0;
                while (*pos && *pos != ',' && j < PATH_MAX - 1) tmp[j++] = *pos++;
                if (!realpath(tmp, g_ctx.root)) {
                    perror("realpath(root)");
                    return -1;
                }
                return 0;
            }
        }
    }
    fprintf(stderr, "Usage: ./contextfs <mountpoint> -o root=/absolute/backing/path[,other fuse opts]\n");
    return -1;
}

int main(int argc, char *argv[]) {
    memset(&g_ctx, 0, sizeof(g_ctx));
    pthread_mutex_init(&g_ctx.lock, NULL);

    if (parse_root_option(&argc, &argv) != 0) {
        pthread_mutex_destroy(&g_ctx.lock);
        return 1;
    }

    snprintf(g_ctx.log_path, PATH_MAX, "%s/.contextfs_usage.tsv", g_ctx.root);

    struct stat st;
    if (lstat(g_ctx.root, &st) == -1 || !S_ISDIR(st.st_mode)) {
        fprintf(stderr, "Invalid root directory: %s\n", g_ctx.root);
        pthread_mutex_destroy(&g_ctx.lock);
        return 1;
    }

    FILE *fp = fopen(g_ctx.log_path, "a");
    if (fp) fclose(fp);

    return fuse_main(argc, argv, &ctxfs_oper, NULL);
}
