// 1차 추가
// init, getattr, opendir, readdir, mkdir, rmdir, create, unlink, rename, open, read, write, chmod

// 2차 추가
// destroy, release 추가 및 로깅 추가


// 3차 추가
// xattr 추가

// 4차 추가
// setattr 역할의 공통 함수 추가 / setxattr 추가
// truncate, utimens, chown 추가

#define _GNU_SOURCE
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

#include <limits.h> // PATH_MAX
#include <stdarg.h>
#include <time.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <utime.h>

#include <sys/mman.h>
#include <sys/shm.h>

#include "../include/caafs_struct.h"
// 원본 디렉토리
// 지정할 수 있게 구현 후 추후 변수로 변경해야함
static const char *rootdir = "/tmp/fuse_root";

#define POLICY_XATTR "user.cafs.policy"
#define CAFS_SHM_NAME "/caafs_context"

typedef struct {
    char rootdir[PATH_MAX];
    int shm_fd;
    Context *ctx;
} cafs_state;

static void write_log(const char *fmt, ...);
static cafs_state *get_state(void);

//shared memory 읽기 확인용 함수로 각 연산에서 바로 쓰기 전에 이 함수로 체크해볼 것
static void log_context_snapshot(const char *op, const char *path)
{
    cafs_state *st = get_state();
    if (!st || !st->ctx) {
        write_log("op=%s path=%s ctx=unavailable", op, path);
        return;
    }

    const char *connected = st->ctx->connected_Wifi.ssid[0] ? st->ctx->connected_Wifi.ssid : "none";
    const char *top_wifi = st->ctx->Wifis[0].ssid[0] ? st->ctx->Wifis[0].ssid : "none";
    const char *top_bt = st->ctx->bt[0].mac[0] ? st->ctx->bt[0].mac : "none";

    write_log("op=%s path=%s connected_wifi=%s top_wifi=%s top_bt=%s",
              op, path, connected, top_wifi, top_bt);
}

static cafs_state *get_state(void)//매번 private_data를 캐스팅하지 않기 위해서
{
    struct fuse_context *ctx = fuse_get_context();
    if(!ctx) return NULL;
    return (cafs_state *)ctx->private_data;
}

// 가상 경로(마운트 지점)를 실제 경로로 바꾸는 함수
static void make_fullpath(char fullpath[PATH_MAX], const char *path)
{
    cafs_state *st = get_state();
    if (st){
        snprintf(fullpath, PATH_MAX, "%s%s", st->rootdir, path);
    }
    else{
        snprintf(fullpath, PATH_MAX, "%s%s", rootdir, path);
    }
}

// 현재 시간 함수
static int get_current_hour()
{
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    return tm_info->tm_hour;
}

// 정책(xattr) 읽기
static int get_policy(const char *path, char *buf, size_t size)
{
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = getxattr(fullpath, POLICY_XATTR, buf, size);
    if (res == -1)
        return -errno;

    buf[res] = '\0';
    return res;
}

// 정책 체크
static int check_context_policy(const char *path)
{
    cafs_state *st = get_state();
    if(!st || !st->ctx)
    {
        write_log("op=policy path=%s ctx=unavailable fallback=time_only", path);
    }
    char buf[256];

    int res = get_policy(path, buf, sizeof(buf)-1);
    if (res < 0)
        return 1; // 정책 없으면 허용

    int start, end;
    if (sscanf(buf, "time:%d-%d", &start, &end) != 2)
        return 1;

    int now = get_current_hour();

    if (now >= start && now < end)
        return 1; // allow
    else
        return 0; // deny
}

// 로그 함수
// 출력 형태 : 시간, pid, 명령어, 경로, 결과값
static void write_log(const char *fmt, ...)
{
    FILE *fp = fopen("fuse_log.txt", "a");
    if (!fp) return;

    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    pid_t pid = getpid();

    if (tm_info)
    {
        fprintf(fp, "[%04d-%02d-%02d %02d:%02d:%02d] pid = %d ", tm_info->tm_year + 1900, tm_info->tm_mon + 1, tm_info->tm_mday, tm_info->tm_hour, tm_info->tm_min, tm_info->tm_sec, pid);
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

// 성공 or 실패 로그용 보조 함수
static void log_result(const char *op, const char *path, int result)
{
    if (result < 0)
    {
        write_log("op=%s path=%s result=%d errno=%d msg=%s", op, path, result, -result, strerror(-result));
    }
    else
    {
        write_log("op=%s path=%s result=%d", op, path, result);
    }
}

static int caf_setattr(const char *path, const char *attr_name)
{
    
    log_context_snapshot("setattr_ctx", path);

    write_log("op=setattr attr=%s path=%s", attr_name, path);

    if (!check_context_policy(path)) {
        write_log("op=setattr attr=%s path=%s DENIED(time)", attr_name, path);
        return -EACCES;
    }

    return 0;
}

static void *caf_init(struct fuse_conn_info *conn, struct fuse_config *cfg)
{
    (void) conn;
    (void) cfg;

    cafs_state *st = calloc(1, sizeof(cafs_state));
    if (!st)
    {
        write_log("op=init path=/ result=-ENOMEM");
        return NULL;
    }
    st->shm_fd = -1;
    snprintf(st->rootdir, PATH_MAX, "%s", rootdir);

    st->shm_fd = shm_open(CAFS_SHM_NAME, O_RDONLY, 0);
    if (st->shm_fd == -1)
    {
        int err = errno;
        write_log("op=init shm_open=%s result=%d errno=%d msg=%s",
                  CAFS_SHM_NAME, -err, err, strerror(err));
        free(st);
        return NULL;
    }

    st->ctx = mmap(NULL, sizeof(Context), PROT_READ, MAP_SHARED, st->shm_fd, 0);
    
    if (st->ctx == MAP_FAILED) {
        int err = errno;
        write_log("op=init mmap=%s result=%d errno=%d msg=%s",
                  CAFS_SHM_NAME, -err, err, strerror(err));
        close(st->shm_fd);
        free(st);
        return NULL;
    }

    write_log("op=init path=/ result=0 shm=%s", CAFS_SHM_NAME);
    return st;
}

static void caf_destroy(void *private_data)
{
    cafs_state *st = (cafs_state *)private_data;

    if (st) {
        if (st->ctx && st->ctx != MAP_FAILED) {
            munmap(st->ctx, sizeof(Context));
        }

        if (st->shm_fd >= 0) {
            close(st->shm_fd);
        }

        write_log("op=destroy path=/ result=0");
        free(st);
        return;
    }

    write_log("op=destroy path=/ result=0 no_private_data");

}

static int caf_getattr(const char *path, struct stat *stbuf, struct fuse_file_info *fi)
{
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

static int caf_readdir(const char *path, void *buf, fuse_fill_dir_t filler, off_t offset, struct fuse_file_info *fi, enum fuse_readdir_flags flags)
{
    (void) offset;
    (void) fi;
    (void) flags;

    log_context_snapshot("readdir_ctx", path);

    if (!check_context_policy(path)) {
        write_log("op=readdir path=%s DENIED(context)", path);
        return -EACCES;
    }


    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    DIR *dp = opendir(fullpath);
    if (!dp)
    {
        int res = -errno;
        log_result("readdir", path, res);
        return res;
    }

    struct dirent *de;
    while ((de = readdir(dp)) != NULL)
    {
        char childpath[PATH_MAX];
        snprintf(childpath, PATH_MAX, "%s/%s", path, de->d_name);

        // 정책 체크
        if (!check_context_policy(childpath))
            continue; // 숨김

        struct stat st;
        memset(&st, 0, sizeof(struct stat));
        st.st_ino = de->d_ino;
        st.st_mode = de->d_type << 12;

        if (filler(buf, de->d_name, &st, 0, 0))
            break;
    }

    closedir(dp);
    log_result("readdir", path, 0);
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

static int caf_open(const char *path, struct fuse_file_info *fi)
{
    log_context_snapshot("open_ctx", path);

    if (!check_context_policy(path))
    {
        write_log("op=open path=%s DENIED(time)", path);
        return -EACCES;
    }
    
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int fd = open(fullpath, fi->flags);
    if (fd == -1)
    {
        int res = -errno;
        write_log("op=open path=%s flags=%d result=%d errno=%d msg=%s", path, fi->flags, res, -res, strerror(-res));
        return res;
    }

    fi->fh = fd;
    write_log("op=open path=%s flags=%d result=0", path, fi->flags);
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

static int caf_write(const char *path, const char *buf, size_t size, off_t offset, struct fuse_file_info *fi)
{
    int fd = (int) fi->fh;
    ssize_t res = pwrite(fd, buf, size, offset);
    if (res == -1)
    {
        int err = -errno;
        write_log("op=write path=%s size=%zu offset=%ld result=%d errno=%d msg=%s", path, size, (long)offset, err, -err, strerror(-err));
        return err;
    }

    write_log("op=write path=%s size=%zu offset=%ld result=%zd", path, size, (long)offset, res);
    return (int)res;
}

static int caf_chmod(const char *path, mode_t mode, struct fuse_file_info *fi)
{

    (void)fi;
    
    int policy = caf_setattr(path, "chmod");
    if (policy < 0)
        return policy;
    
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

static int caf_chown(const char *path, uid_t uid, gid_t gid, struct fuse_file_info *fi)
{
    (void)fi;

    int policy = caf_setattr(path, "chown");
    if (policy < 0)
        return policy;

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = lchown(fullpath, uid, gid);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    write_log("op=chown path=%s uid=%d gid=%d result=%d",
              path, (int)uid, (int)gid, res);

    return res;
}

static int caf_truncate(const char *path, off_t size, struct fuse_file_info *fi)
{
    int policy = caf_setattr(path, "truncate");
    if (policy < 0)
        return policy;

    int res;

    if (fi != NULL) {
        res = ftruncate((int)fi->fh, size);
    } else {
        char fullpath[PATH_MAX];
        make_fullpath(fullpath, path);
        res = truncate(fullpath, size);
    }

    if (res == -1)
        res = -errno;
    else
        res = 0;

    write_log("op=truncate path=%s size=%ld result=%d",
              path, (long)size, res);

    return res;
}

static int caf_utimens(const char *path, const struct timespec tv[2], struct fuse_file_info *fi)
{
    (void)fi;

    int policy = caf_setattr(path, "utimens");
    if (policy < 0)
        return policy;

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = utimensat(AT_FDCWD, fullpath, tv, AT_SYMLINK_NOFOLLOW);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    write_log("op=utimens path=%s result=%d", path, res);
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

    write_log("op=setxattr path=%s name=%s result=%d",
              path, name, res);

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
    .chown           = caf_chown,
    .truncate        = caf_truncate,
    .utimens         = caf_utimens,
    .release         = caf_release,
    .setxattr        = caf_setxattr
};

int main(int argc, char *argv[])
{
    umask(0);
    return fuse_main(argc, argv, &caf_oper, NULL);
}
