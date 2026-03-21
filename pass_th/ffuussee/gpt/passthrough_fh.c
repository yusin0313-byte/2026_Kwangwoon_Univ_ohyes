// passthrough_fh.c 기반
// 기록되는 로그 - open, read, write, rename, unlink, mkdir, getattr, readdir
// 수집되는 패턴 - open, write, readdir, unlink, rename
// 특정 파일 탐색기에서 숨김
// 더미 파일 생성 및 읽기 구현

#define FUSE_USE_VERSION 31

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#define _GNU_SOURCE

#include <fuse.h>

#ifdef HAVE_LIBULOCKMGR
#include <ulockmgr.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#include <sys/time.h>
#ifdef HAVE_SETXATTR
#include <sys/xattr.h>
#endif
#include <sys/file.h>
#include <limits.h>
#include <time.h>
#include <pthread.h>
#include <stdint.h>

typedef struct FileStatNode {
    char path[PATH_MAX];
    unsigned long open_count;
    unsigned long write_count;
    unsigned long readdir_count;
    unsigned long unlink_count;
    unsigned long rename_count;
    time_t last_access;
    struct FileStatNode *next;
} FileStatNode;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static FileStatNode *g_stats = NULL;
static const char *LOG_FILE = "/tmp/contextfs.log";
static const char *DUMMY_NAME = "dummy_notice.txt";
static const char *DUMMY_CONTENT =
    "This is a virtual dummy file shown by FUSE.\n";

static FileStatNode *find_or_create_stat(const char *path)
{
    FileStatNode *cur = g_stats;

    while (cur) {
        if (strcmp(cur->path, path) == 0)
            return cur;
        cur = cur->next;
    }

    cur = (FileStatNode *)calloc(1, sizeof(FileStatNode));
    if (!cur)
        return NULL;

    strncpy(cur->path, path, PATH_MAX - 1);
    cur->next = g_stats;
    g_stats = cur;

    return cur;
}

static void log_event(const char *op, const char *path, int result_code)
{
    FILE *fp;
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char timebuf[64] = {0};

    if (tm_info)
        strftime(timebuf, sizeof(timebuf), "%Y-%m-%d %H:%M:%S", tm_info);

    pthread_mutex_lock(&g_lock);

    fp = fopen(LOG_FILE, "a");
    if (fp) {
        fprintf(fp, "[%s] op=%s path=%s result=%d\n",
                timebuf, op, path, result_code);
        fclose(fp);
    }

    pthread_mutex_unlock(&g_lock);
}

static void collect_pattern(const char *op, const char *path)
{
    pthread_mutex_lock(&g_lock);

    FileStatNode *st = find_or_create_stat(path);
    if (st) {
        st->last_access = time(NULL);

        if (strcmp(op, "open") == 0)
            st->open_count++;
        else if (strcmp(op, "write") == 0)
            st->write_count++;
        else if (strcmp(op, "readdir") == 0)
            st->readdir_count++;
        else if (strcmp(op, "unlink") == 0)
            st->unlink_count++;
        else if (strcmp(op, "rename") == 0)
            st->rename_count++;
    }

    pthread_mutex_unlock(&g_lock);
}

static int should_hide_file(const char *name)
{
    if (strcmp(name, "secret.txt") == 0)
        return 1;
    return 0;
}

static int should_show_dummy_file(const char *dirpath)
{
    return strcmp(dirpath, "/") == 0;
}

static int is_dummy_path(const char *path)
{
    return strcmp(path, "/dummy_notice.txt") == 0;
}

static void *xmp_init(struct fuse_conn_info *conn,
                      struct fuse_config *cfg)
{
    (void) conn;
    cfg->use_ino = 1;
    cfg->nullpath_ok = 1;

    cfg->entry_timeout = 0;
    cfg->attr_timeout = 0;
    cfg->negative_timeout = 0;

    log_event("init", "/", 0);
    return NULL;
}

static void xmp_destroy(void *private_data)
{
    (void)private_data;

    log_event("destroy", "/", 0);

    pthread_mutex_lock(&g_lock);

    FileStatNode *cur = g_stats;
    while (cur) {
        FileStatNode *next = cur->next;
        free(cur);
        cur = next;
    }
    g_stats = NULL;

    pthread_mutex_unlock(&g_lock);
    pthread_mutex_destroy(&g_lock);
}

static int xmp_getattr(const char *path, struct stat *stbuf,
                       struct fuse_file_info *fi)
{
    int res;

    memset(stbuf, 0, sizeof(struct stat));

    if (is_dummy_path(path)) {
        stbuf->st_mode = S_IFREG | 0444;
        stbuf->st_nlink = 1;
        stbuf->st_size = strlen(DUMMY_CONTENT);
        log_event("getattr", path, 0);
        return 0;
    }

    (void) path;

    if (fi)
        res = fstat(fi->fh, stbuf);
    else
        res = lstat(path, stbuf);

    if (res == -1) {
        log_event("getattr", path, -errno);
        return -errno;
    }

    log_event("getattr", path, 0);
    return 0;
}

static int xmp_access(const char *path, int mask)
{
    int res;

    if (is_dummy_path(path)) {
        if (mask & W_OK)
            return -EACCES;
        return 0;
    }

    res = access(path, mask);
    if (res == -1) {
        log_event("access", path, -errno);
        return -errno;
    }

    log_event("access", path, 0);
    return 0;
}

static int xmp_readlink(const char *path, char *buf, size_t size)
{
    int res;

    if (is_dummy_path(path))
        return -EINVAL;

    res = readlink(path, buf, size - 1);
    if (res == -1) {
        log_event("readlink", path, -errno);
        return -errno;
    }

    buf[res] = '\0';
    log_event("readlink", path, 0);
    return 0;
}

struct xmp_dirp {
    DIR *dp;
    struct dirent *entry;
    off_t offset;
};

static int xmp_opendir(const char *path, struct fuse_file_info *fi)
{
    int res;
    struct xmp_dirp *d = malloc(sizeof(struct xmp_dirp));
    if (d == NULL)
        return -ENOMEM;

    d->dp = opendir(path);
    if (d->dp == NULL) {
        res = -errno;
        free(d);
        log_event("opendir", path, res);
        return res;
    }

    d->offset = 0;
    d->entry = NULL;
    fi->fh = (unsigned long)d;

    log_event("opendir", path, 0);
    return 0;
}

static inline struct xmp_dirp *get_dirp(struct fuse_file_info *fi)
{
    return (struct xmp_dirp *)(uintptr_t)fi->fh;
}

static int xmp_readdir(const char *path, void *buf, fuse_fill_dir_t filler,
                       off_t offset, struct fuse_file_info *fi,
                       enum fuse_readdir_flags flags)
{
    struct xmp_dirp *d = get_dirp(fi);

    collect_pattern("readdir", path);
    log_event("readdir", path, 0);

    (void) path;
    if (offset != d->offset) {
#ifndef __FreeBSD__
        seekdir(d->dp, offset);
#else
        seekdir(d->dp, offset - 1);
#endif
        d->entry = NULL;
        d->offset = offset;
    }

    while (1) {
        struct stat st;
        off_t nextoff;
        enum fuse_fill_dir_flags fill_flags = 0;

        if (!d->entry) {
            d->entry = readdir(d->dp);
            if (!d->entry)
                break;
        }

#ifdef HAVE_FSTATAT
        if (flags & FUSE_READDIR_PLUS) {
            int res;
            res = fstatat(dirfd(d->dp), d->entry->d_name, &st,
                          AT_SYMLINK_NOFOLLOW);
            if (res != -1)
                fill_flags |= FUSE_FILL_DIR_PLUS;
        }
#endif

        if (!(fill_flags & FUSE_FILL_DIR_PLUS)) {
            memset(&st, 0, sizeof(st));
            st.st_ino = d->entry->d_ino;
            st.st_mode = d->entry->d_type << 12;
        }

        nextoff = telldir(d->dp);
#ifdef __FreeBSD__
        nextoff++;
#endif

        if (!should_hide_file(d->entry->d_name)) {
            if (filler(buf, d->entry->d_name, &st, nextoff, fill_flags))
                break;
        }

        d->entry = NULL;
        d->offset = nextoff;
    }

    if (should_show_dummy_file(path)) {
        struct stat dummy_st;
        memset(&dummy_st, 0, sizeof(dummy_st));
        dummy_st.st_mode = S_IFREG | 0444;
        dummy_st.st_nlink = 1;
        dummy_st.st_size = strlen(DUMMY_CONTENT);
        filler(buf, DUMMY_NAME, &dummy_st, 0, 0);
    }

    return 0;
}

static int xmp_releasedir(const char *path, struct fuse_file_info *fi)
{
    struct xmp_dirp *d = get_dirp(fi);
    (void) path;
    closedir(d->dp);
    free(d);
    log_event("releasedir", path, 0);
    return 0;
}

static int xmp_mknod(const char *path, mode_t mode, dev_t rdev)
{
    int res;

    if (is_dummy_path(path))
        return -EACCES;

    if (S_ISFIFO(mode))
        res = mkfifo(path, mode);
    else
        res = mknod(path, mode, rdev);

    if (res == -1) {
        log_event("mknod", path, -errno);
        return -errno;
    }

    log_event("mknod", path, 0);
    return 0;
}

static int xmp_mkdir(const char *path, mode_t mode)
{
    int res;

    if (is_dummy_path(path))
        return -EACCES;

    res = mkdir(path, mode);
    if (res == -1) {
        log_event("mkdir", path, -errno);
        return -errno;
    }

    log_event("mkdir", path, 0);
    return 0;
}

static int xmp_unlink(const char *path)
{
    int res;

    if (is_dummy_path(path))
        return -EACCES;

    res = unlink(path);
    if (res == -1) {
        log_event("unlink", path, -errno);
        return -errno;
    }

    log_event("unlink", path, 0);
    collect_pattern("unlink", path);
    return 0;
}

static int xmp_rmdir(const char *path)
{
    int res;

    res = rmdir(path);
    if (res == -1) {
        log_event("rmdir", path, -errno);
        return -errno;
    }

    log_event("rmdir", path, 0);
    return 0;
}

static int xmp_symlink(const char *from, const char *to)
{
    int res;

    if (is_dummy_path(to))
        return -EACCES;

    res = symlink(from, to);
    if (res == -1) {
        log_event("symlink", to, -errno);
        return -errno;
    }

    log_event("symlink", to, 0);
    return 0;
}

static int xmp_rename(const char *from, const char *to, unsigned int flags)
{
    int res;

    if (flags)
        return -EINVAL;

    if (is_dummy_path(from) || is_dummy_path(to))
        return -EACCES;

    res = rename(from, to);
    if (res == -1) {
        log_event("rename", from, -errno);
        return -errno;
    }

    log_event("rename", from, 0);
    collect_pattern("rename", from);
    return 0;
}

static int xmp_link(const char *from, const char *to)
{
    int res;

    if (is_dummy_path(from) || is_dummy_path(to))
        return -EACCES;

    res = link(from, to);
    if (res == -1) {
        log_event("link", to, -errno);
        return -errno;
    }

    log_event("link", to, 0);
    return 0;
}

static int xmp_chmod(const char *path, mode_t mode,
                     struct fuse_file_info *fi)
{
    int res;

    if (is_dummy_path(path))
        return -EACCES;

    if (fi)
        res = fchmod(fi->fh, mode);
    else
        res = chmod(path, mode);

    if (res == -1) {
        log_event("chmod", path, -errno);
        return -errno;
    }

    log_event("chmod", path, 0);
    return 0;
}

static int xmp_chown(const char *path, uid_t uid, gid_t gid,
                     struct fuse_file_info *fi)
{
    int res;

    if (is_dummy_path(path))
        return -EACCES;

    if (fi)
        res = fchown(fi->fh, uid, gid);
    else
        res = lchown(path, uid, gid);

    if (res == -1) {
        log_event("chown", path, -errno);
        return -errno;
    }

    log_event("chown", path, 0);
    return 0;
}

static int xmp_truncate(const char *path, off_t size,
                        struct fuse_file_info *fi)
{
    int res;

    if (is_dummy_path(path))
        return -EACCES;

    if (fi)
        res = ftruncate(fi->fh, size);
    else
        res = truncate(path, size);

    if (res == -1) {
        log_event("truncate", path, -errno);
        return -errno;
    }

    log_event("truncate", path, 0);
    return 0;
}

#ifdef HAVE_UTIMENSAT
static int xmp_utimens(const char *path, const struct timespec ts[2],
                       struct fuse_file_info *fi)
{
    int res;

    if (is_dummy_path(path))
        return -EACCES;

    if (fi)
        res = futimens(fi->fh, ts);
    else
        res = utimensat(0, path, ts, AT_SYMLINK_NOFOLLOW);

    if (res == -1) {
        log_event("utimens", path, -errno);
        return -errno;
    }

    log_event("utimens", path, 0);
    return 0;
}
#endif

static int xmp_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    int fd;

    if (is_dummy_path(path))
        return -EACCES;

    fd = open(path, fi->flags, mode);
    if (fd == -1) {
        log_event("create", path, -errno);
        return -errno;
    }

    fi->fh = fd;
    log_event("create", path, 0);
    return 0;
}

static int xmp_open(const char *path, struct fuse_file_info *fi)
{
    int fd;

    if (is_dummy_path(path)) {
        log_event("open", path, 0);
        collect_pattern("open", path);
        fi->fh = 0;
        return 0;
    }

    fd = open(path, fi->flags);
    if (fd == -1) {
        log_event("open", path, -errno);
        return -errno;
    }

    fi->fh = fd;
    log_event("open", path, 0);
    collect_pattern("open", path);
    return 0;
}

static int xmp_read(const char *path, char *buf, size_t size, off_t offset,
                    struct fuse_file_info *fi)
{
    int res;

    if (is_dummy_path(path)) {
        size_t len = strlen(DUMMY_CONTENT);
        if ((size_t)offset >= len)
            return 0;

        if (offset + size > len)
            size = len - offset;

        memcpy(buf, DUMMY_CONTENT + offset, size);
        log_event("read", path, (int)size);
        return (int)size;
    }

    (void) path;
    res = pread(fi->fh, buf, size, offset);
    if (res == -1) {
        log_event("read", path, -errno);
        return -errno;
    }

    log_event("read", path, res);
    return res;
}

static int xmp_read_buf(const char *path, struct fuse_bufvec **bufp,
                        size_t size, off_t offset, struct fuse_file_info *fi)
{
    struct fuse_bufvec *src;

    if (is_dummy_path(path))
        return -EOPNOTSUPP;

    (void) path;

    src = malloc(sizeof(struct fuse_bufvec));
    if (src == NULL)
        return -ENOMEM;

    *src = FUSE_BUFVEC_INIT(size);
    src->buf[0].flags = FUSE_BUF_IS_FD | FUSE_BUF_FD_SEEK;
    src->buf[0].fd = fi->fh;
    src->buf[0].pos = offset;

    *bufp = src;
    return 0;
}

static int xmp_write(const char *path, const char *buf, size_t size,
                     off_t offset, struct fuse_file_info *fi)
{
    int res;

    if (is_dummy_path(path))
        return -EACCES;

    (void) path;
    res = pwrite(fi->fh, buf, size, offset);
    if (res == -1) {
        log_event("write", path, -errno);
        return -errno;
    }

    log_event("write", path, res);
    collect_pattern("write", path);
    return res;
}

static int xmp_write_buf(const char *path, struct fuse_bufvec *buf,
                         off_t offset, struct fuse_file_info *fi)
{
    struct fuse_bufvec dst = FUSE_BUFVEC_INIT(fuse_buf_size(buf));

    if (is_dummy_path(path))
        return -EACCES;

    (void) path;

    dst.buf[0].flags = FUSE_BUF_IS_FD | FUSE_BUF_FD_SEEK;
    dst.buf[0].fd = fi->fh;
    dst.buf[0].pos = offset;

    return fuse_buf_copy(&dst, buf, FUSE_BUF_SPLICE_NONBLOCK);
}

static int xmp_statfs(const char *path, struct statvfs *stbuf)
{
    int res;

    res = statvfs(path, stbuf);
    if (res == -1) {
        log_event("statfs", path, -errno);
        return -errno;
    }

    log_event("statfs", path, 0);
    return 0;
}

static int xmp_flush(const char *path, struct fuse_file_info *fi)
{
    int res;

    if (is_dummy_path(path))
        return 0;

    (void) path;
    res = close(dup(fi->fh));
    if (res == -1) {
        log_event("flush", path, -errno);
        return -errno;
    }

    log_event("flush", path, 0);
    return 0;
}

static int xmp_release(const char *path, struct fuse_file_info *fi)
{
    if (is_dummy_path(path)) {
        log_event("release", path, 0);
        return 0;
    }

    (void) path;
    close(fi->fh);
    log_event("release", path, 0);
    return 0;
}

static int xmp_fsync(const char *path, int isdatasync,
                     struct fuse_file_info *fi)
{
    int res;
    (void) path;

    if (is_dummy_path(path))
        return 0;

#ifndef HAVE_FDATASYNC
    (void) isdatasync;
#else
    if (isdatasync)
        res = fdatasync(fi->fh);
    else
#endif
        res = fsync(fi->fh);

    if (res == -1) {
        log_event("fsync", path, -errno);
        return -errno;
    }

    log_event("fsync", path, 0);
    return 0;
}

#ifdef HAVE_POSIX_FALLOCATE
static int xmp_fallocate(const char *path, int mode,
                         off_t offset, off_t length,
                         struct fuse_file_info *fi)
{
    (void) path;

    if (is_dummy_path(path))
        return -EACCES;

    if (mode)
        return -EOPNOTSUPP;

    return -posix_fallocate(fi->fh, offset, length);
}
#endif

#ifdef HAVE_SETXATTR
static int xmp_setxattr(const char *path, const char *name, const char *value,
                        size_t size, int flags)
{
    int res;

    if (is_dummy_path(path))
        return -EACCES;

    res = lsetxattr(path, name, value, size, flags);
    if (res == -1) {
        log_event("setxattr", path, -errno);
        return -errno;
    }

    log_event("setxattr", path, 0);
    return 0;
}

static int xmp_getxattr(const char *path, const char *name, char *value,
                        size_t size)
{
    int res;

    if (is_dummy_path(path))
        return -EOPNOTSUPP;

    res = lgetxattr(path, name, value, size);
    if (res == -1) {
        log_event("getxattr", path, -errno);
        return -errno;
    }

    log_event("getxattr", path, res);
    return res;
}

static int xmp_listxattr(const char *path, char *list, size_t size)
{
    int res;

    if (is_dummy_path(path))
        return -EOPNOTSUPP;

    res = llistxattr(path, list, size);
    if (res == -1) {
        log_event("listxattr", path, -errno);
        return -errno;
    }

    log_event("listxattr", path, res);
    return res;
}

static int xmp_removexattr(const char *path, const char *name)
{
    int res;

    if (is_dummy_path(path))
        return -EACCES;

    res = lremovexattr(path, name);
    if (res == -1) {
        log_event("removexattr", path, -errno);
        return -errno;
    }

    log_event("removexattr", path, 0);
    return 0;
}
#endif

#ifdef HAVE_LIBULOCKMGR
static int xmp_lock(const char *path, struct fuse_file_info *fi, int cmd,
                    struct flock *lock)
{
    (void) path;

    if (is_dummy_path(path))
        return -EOPNOTSUPP;

    return ulockmgr_op(fi->fh, cmd, lock, &fi->lock_owner,
                       sizeof(fi->lock_owner));
}
#endif

static int xmp_flock(const char *path, struct fuse_file_info *fi, int op)
{
    int res;
    (void) path;

    if (is_dummy_path(path))
        return -EOPNOTSUPP;

    res = flock(fi->fh, op);
    if (res == -1) {
        log_event("flock", path, -errno);
        return -errno;
    }

    log_event("flock", path, 0);
    return 0;
}

#ifdef HAVE_COPY_FILE_RANGE
static ssize_t xmp_copy_file_range(const char *path_in,
                                   struct fuse_file_info *fi_in,
                                   off_t off_in,
                                   const char *path_out,
                                   struct fuse_file_info *fi_out,
                                   off_t off_out,
                                   size_t len, int flags)
{
    ssize_t res;

    if (is_dummy_path(path_in) || is_dummy_path(path_out))
        return -EACCES;

    res = copy_file_range(fi_in->fh, &off_in, fi_out->fh, &off_out, len,
                          flags);
    if (res == -1) {
        log_event("copy_file_range", path_in, -errno);
        return -errno;
    }

    log_event("copy_file_range", path_in, (int)res);
    return res;
}
#endif

static off_t xmp_lseek(const char *path, off_t off, int whence,
                       struct fuse_file_info *fi)
{
    off_t res;
    (void) path;

    if (is_dummy_path(path))
        return -EOPNOTSUPP;

    res = lseek(fi->fh, off, whence);
    if (res == -1) {
        log_event("lseek", path, -errno);
        return -errno;
    }

    log_event("lseek", path, 0);
    return res;
}

static const struct fuse_operations xmp_oper = {
    .init           = xmp_init,
    .destroy        = xmp_destroy,
    .getattr        = xmp_getattr,
    .access         = xmp_access,
    .readlink       = xmp_readlink,
    .opendir        = xmp_opendir,
    .readdir        = xmp_readdir,
    .releasedir     = xmp_releasedir,
    .mknod          = xmp_mknod,
    .mkdir          = xmp_mkdir,
    .symlink        = xmp_symlink,
    .unlink         = xmp_unlink,
    .rmdir          = xmp_rmdir,
    .rename         = xmp_rename,
    .link           = xmp_link,
    .chmod          = xmp_chmod,
    .chown          = xmp_chown,
    .truncate       = xmp_truncate,
#ifdef HAVE_UTIMENSAT
    .utimens        = xmp_utimens,
#endif
    .create         = xmp_create,
    .open           = xmp_open,
    .read           = xmp_read,
    .read_buf       = xmp_read_buf,
    .write          = xmp_write,
    .write_buf      = xmp_write_buf,
    .statfs         = xmp_statfs,
    .flush          = xmp_flush,
    .release        = xmp_release,
    .fsync          = xmp_fsync,
#ifdef HAVE_POSIX_FALLOCATE
    .fallocate      = xmp_fallocate,
#endif
#ifdef HAVE_SETXATTR
    .setxattr       = xmp_setxattr,
    .getxattr       = xmp_getxattr,
    .listxattr      = xmp_listxattr,
    .removexattr    = xmp_removexattr,
#endif
#ifdef HAVE_LIBULOCKMGR
    .lock           = xmp_lock,
#endif
    .flock          = xmp_flock,
#ifdef HAVE_COPY_FILE_RANGE
    .copy_file_range = xmp_copy_file_range,
#endif
    .lseek          = xmp_lseek,
};

int main(int argc, char *argv[])
{
    umask(0);
    return fuse_main(argc, argv, &xmp_oper, NULL);
}
