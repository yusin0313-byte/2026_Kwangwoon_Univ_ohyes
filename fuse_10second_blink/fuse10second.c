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
#include <stdint.h>

// 원본 디렉토리 2개
static const char *rootdir_a = "/tmp/fuse_root_a";
static const char *rootdir_b = "/tmp/fuse_root_b";

// 마운트 시작 시각
static time_t mount_start_time;

// 현재 10초 슬롯 기준으로 활성 원본 디렉토리 선택
static const char *get_active_rootdir(void)
{
    time_t now = time(NULL);
    time_t elapsed = now - mount_start_time;
    long slot = elapsed / 2;

    if (slot % 2 == 0)
        return rootdir_a;
    else
        return rootdir_b;
}

// 특정 root 기준으로 실제 경로 생성
static void make_fullpath_with_root(char fullpath[PATH_MAX], const char *root, const char *path)
{
    snprintf(fullpath, PATH_MAX, "%s%s", root, path);
}

// 로그 함수
static void write_log(const char *fmt, ...)
{
    FILE *fp = fopen("/tmp/fuse_log.txt", "a");
    if (!fp) return;

    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    pid_t pid = getpid();

    if (tm_info)
    {
        fprintf(fp,
                "[%04d-%02d-%02d %02d:%02d:%02d] pid=%d ",
                tm_info->tm_year + 1900,
                tm_info->tm_mon + 1,
                tm_info->tm_mday,
                tm_info->tm_hour,
                tm_info->tm_min,
                tm_info->tm_sec,
                pid);
    }
    else
    {
        fprintf(fp, "[time_error] pid=%d ", pid);
    }

    va_list ap;
    va_start(ap, fmt);
    vfprintf(fp, fmt, ap);
    va_end(ap);

    fprintf(fp, "\n");
    fclose(fp);
}

// 성공/실패 로그 보조 함수
static void log_result(const char *root, const char *op, const char *path, int result)
{
    if (result < 0)
    {
        write_log("root=%s op=%s path=%s result=%d errno=%d msg=%s",
                  root, op, path, result, -result, strerror(-result));
    }
    else
    {
        write_log("root=%s op=%s path=%s result=%d",
                  root, op, path, result);
    }
}

static void *caf_init(struct fuse_conn_info *conn, struct fuse_config *cfg)
{
    (void)conn;
    (void)cfg;

    mount_start_time = time(NULL);
    write_log("root=%s op=init path=/ result=0", get_active_rootdir());
    return NULL;
}

static void caf_destroy(void *private_data)
{
    (void)private_data;
    write_log("root=%s op=destroy path=/ result=0", get_active_rootdir());
}

static int caf_getattr(const char *path, struct stat *stbuf, struct fuse_file_info *fi)
{
    (void)fi;

    const char *active_root = get_active_rootdir();
    char fullpath[PATH_MAX];
    make_fullpath_with_root(fullpath, active_root, path);

    int res = lstat(fullpath, stbuf);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    log_result(active_root, "getattr", path, res);
    return res;
}

static int caf_opendir(const char *path, struct fuse_file_info *fi)
{
    (void)fi;

    const char *active_root = get_active_rootdir();
    char fullpath[PATH_MAX];
    make_fullpath_with_root(fullpath, active_root, path);

    DIR *dp = opendir(fullpath);
    if (!dp)
    {
        int res = -errno;
        log_result(active_root, "opendir", path, res);
        return res;
    }

    closedir(dp);
    log_result(active_root, "opendir", path, 0);
    return 0;
}

static int caf_readdir(const char *path, void *buf, fuse_fill_dir_t filler,
                       off_t offset, struct fuse_file_info *fi,
                       enum fuse_readdir_flags flags)
{
    (void)offset;
    (void)fi;
    (void)flags;

    const char *active_root = get_active_rootdir();
    char fullpath[PATH_MAX];
    make_fullpath_with_root(fullpath, active_root, path);

    DIR *dp = opendir(fullpath);
    if (!dp)
    {
        int res = -errno;
        log_result(active_root, "readdir", path, res);
        return res;
    }

    struct dirent *de;
    while ((de = readdir(dp)) != NULL)
    {
        struct stat st;
        memset(&st, 0, sizeof(struct stat));
        st.st_ino = de->d_ino;
        st.st_mode = de->d_type << 12;

        if (filler(buf, de->d_name, &st, 0, 0))
            break;
    }

    closedir(dp);
    log_result(active_root, "readdir", path, 0);
    return 0;
}

static int caf_mkdir(const char *path, mode_t mode)
{
    const char *active_root = get_active_rootdir();
    char fullpath[PATH_MAX];
    make_fullpath_with_root(fullpath, active_root, path);

    int res = mkdir(fullpath, mode);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    if (res < 0)
    {
        write_log("root=%s op=mkdir path=%s mode=%o result=%d errno=%d msg=%s",
                  active_root, path, mode, res, -res, strerror(-res));
    }
    else
    {
        write_log("root=%s op=mkdir path=%s mode=%o result=0",
                  active_root, path, mode);
    }

    return res;
}

static int caf_rmdir(const char *path)
{
    const char *active_root = get_active_rootdir();
    char fullpath[PATH_MAX];
    make_fullpath_with_root(fullpath, active_root, path);

    int res = rmdir(fullpath);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    log_result(active_root, "rmdir", path, res);
    return res;
}

static int caf_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    const char *active_root = get_active_rootdir();
    char fullpath[PATH_MAX];
    make_fullpath_with_root(fullpath, active_root, path);

    int fd = open(fullpath, fi->flags | O_CREAT, mode);
    if (fd == -1)
    {
        int res = -errno;
        write_log("root=%s op=create path=%s flags=%d mode=%o result=%d errno=%d msg=%s",
                  active_root, path, fi->flags, mode, res, -res, strerror(-res));
        return res;
    }

    fi->fh = (uint64_t)fd;
    write_log("root=%s op=create path=%s flags=%d mode=%o result=0",
              active_root, path, fi->flags, mode);
    return 0;
}

static int caf_unlink(const char *path)
{
    const char *active_root = get_active_rootdir();
    char fullpath[PATH_MAX];
    make_fullpath_with_root(fullpath, active_root, path);

    int res = unlink(fullpath);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    log_result(active_root, "unlink", path, res);
    return res;
}

static int caf_rename(const char *from, const char *to, unsigned int flags)
{
    const char *active_root = get_active_rootdir();

    if (flags != 0)
    {
        int res = -EINVAL;
        write_log("root=%s op=rename from=%s to=%s flags=%u result=%d errno=%d msg=%s",
                  active_root, from, to, flags, res, -res, strerror(-res));
        return res;
    }

    char full_from[PATH_MAX];
    char full_to[PATH_MAX];
    make_fullpath_with_root(full_from, active_root, from);
    make_fullpath_with_root(full_to, active_root, to);

    int res = rename(full_from, full_to);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    if (res < 0)
    {
        write_log("root=%s op=rename from=%s to=%s flags=%u result=%d errno=%d msg=%s",
                  active_root, from, to, flags, res, -res, strerror(-res));
    }
    else
    {
        write_log("root=%s op=rename from=%s to=%s flags=%u result=0",
                  active_root, from, to, flags);
    }

    return res;
}

static int caf_open(const char *path, struct fuse_file_info *fi)
{
    const char *active_root = get_active_rootdir();
    char fullpath[PATH_MAX];
    make_fullpath_with_root(fullpath, active_root, path);

    int fd = open(fullpath, fi->flags);
    if (fd == -1)
    {
        int res = -errno;
        write_log("root=%s op=open path=%s flags=%d result=%d errno=%d msg=%s",
                  active_root, path, fi->flags, res, -res, strerror(-res));
        return res;
    }

    fi->fh = (uint64_t)fd;
    write_log("root=%s op=open path=%s flags=%d result=0",
              active_root, path, fi->flags);
    return 0;
}

static int caf_read(const char *path, char *buf, size_t size, off_t offset, struct fuse_file_info *fi)
{
    int fd = (int)(uintptr_t)fi->fh;
    ssize_t res = pread(fd, buf, size, offset);

    if (res == -1)
    {
        int err = -errno;
        write_log("root=%s op=read path=%s size=%zu offset=%ld result=%d errno=%d msg=%s",
                  get_active_rootdir(), path, size, (long)offset, err, -err, strerror(-err));
        return err;
    }

    write_log("root=%s op=read path=%s size=%zu offset=%ld result=%zd",
              get_active_rootdir(), path, size, (long)offset, res);
    return (int)res;
}

static int caf_write(const char *path, const char *buf, size_t size, off_t offset, struct fuse_file_info *fi)
{
    int fd = (int)(uintptr_t)fi->fh;
    ssize_t res = pwrite(fd, buf, size, offset);

    if (res == -1)
    {
        int err = -errno;
        write_log("root=%s op=write path=%s size=%zu offset=%ld result=%d errno=%d msg=%s",
                  get_active_rootdir(), path, size, (long)offset, err, -err, strerror(-err));
        return err;
    }

    write_log("root=%s op=write path=%s size=%zu offset=%ld result=%zd",
              get_active_rootdir(), path, size, (long)offset, res);
    return (int)res;
}

static int caf_chmod(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    (void)fi;

    const char *active_root = get_active_rootdir();
    char fullpath[PATH_MAX];
    make_fullpath_with_root(fullpath, active_root, path);

    int res = chmod(fullpath, mode);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    if (res < 0)
    {
        write_log("root=%s op=chmod path=%s mode=%o result=%d errno=%d msg=%s",
                  active_root, path, mode, res, -res, strerror(-res));
    }
    else
    {
        write_log("root=%s op=chmod path=%s mode=%o result=0",
                  active_root, path, mode);
    }

    return res;
}

static int caf_release(const char *path, struct fuse_file_info *fi)
{
    int fd = (int)(uintptr_t)fi->fh;
    int res = close(fd);

    if (res == -1)
        res = -errno;
    else
        res = 0;

    log_result(get_active_rootdir(), "release", path, res);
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

int main(int argc, char *argv[])
{
    umask(0);
    return fuse_main(argc, argv, &caf_oper, NULL);
}
