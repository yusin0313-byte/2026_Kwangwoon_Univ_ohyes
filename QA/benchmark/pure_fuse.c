/*
 * 순수 FUSE 기준선 데몬 — 정책·로그·문맥 없이 요청을 백킹 디렉터리로 그대로 넘긴다
 *
 * QA-LEVEL: L2
 * QA-WHAT:  CAAFS 데몬(src/fuse_passthrough.c)에서 정책 조회·로그(write_log)·공유 메모리·
 *           팝업 소켓·정책 승계(copy_hint)를 뺀 passthrough. purefuse.sh 가
 *           ext4 직접 / 이 데몬 / caafs_daemon(정책 없음) 을 같은 작업으로 비교해
 *           "순수 FUSE 몫" 과 "CAAFS 데몬 기본 몫" 을 나눈다.
 * QA-NEEDS: libfuse3
 * QA-RUN:   직접 부르지 않는다. purefuse.sh 가 띄운다.
 *           bin/pure_fuse <백킹 디렉터리> <마운트 지점> -f -s
 *
 * CAAFS 와 맞춘 것(다르면 차이에 FUSE 설정 차이가 섞인다)
 * - 콜백 집합이 같다. 커널은 콜백이 없으면 ENOSYS 를 받은 뒤 그 요청을 다시 안 보내므로,
 *   콜백 집합이 다르면 같은 작업에도 오가는 요청 수가 달라진다.
 *   CAAFS 에 없는 flush·fsync·statfs·utimens·releasedir 은 여기도 없다.
 * - init 에서 entry_timeout / attr_timeout / negative_timeout = 0 (fuse_passthrough.c caf_init 과 같음).
 *   keep_cache 를 켜지 않는다.
 * - 각 콜백의 시스템 콜 구조가 같다: 경로 기반, opendir 은 열어 보고 닫기만 하고 readdir 이
 *   다시 연다, open/create 의 fd 를 fi->fh 에 두고 read/write/release 가 그 fd 를 쓴다.
 * - copy_file_range 는 뺐다. Ubuntu 22.04 커널이 이 콜백을 부르지 않는다(CLAUDE.md, E24).
 */

#define FUSE_USE_VERSION 31
#define _GNU_SOURCE

#include <fuse.h>   /* pkg-config --cflags fuse3 가 -I/usr/include/fuse3 를 준다(루트 Makefile 과 같음) */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <unistd.h>

/* 백킹 디렉터리 절대 경로. main 에서 정한다(libfuse 가 chdir("/") 하므로 절대 경로여야 한다). */
static char backing_root[PATH_MAX];

/* 마운트 기준 경로 → 백킹 절대 경로. CAAFS make_fullpath() 와 같은 일(길이 초과 시 -ENAMETOOLONG). */
static int full(char *out, const char *path)
{
    int n = snprintf(out, PATH_MAX, "%s%s", backing_root, path);
    return (n < 0 || n >= PATH_MAX) ? -ENAMETOOLONG : 0;
}

/* 경로 하나로 시스템 콜 하나를 부르는 콜백을 줄이기 위한 도우미 */
#define FULL_OR_RETURN(var, path)            \
    char var[PATH_MAX];                      \
    do {                                     \
        int _r = full(var, path);            \
        if (_r < 0) return _r;               \
    } while (0)

static void *pf_init(struct fuse_conn_info *conn, struct fuse_config *cfg)
{
    (void)conn;
    /* CAAFS 와 같게 — 매 요청이 데몬까지 오도록 커널 캐시 시간을 0 으로 */
    cfg->entry_timeout = 0;
    cfg->attr_timeout = 0;
    cfg->negative_timeout = 0;
    return NULL;
}

static int pf_getattr(const char *path, struct stat *st, struct fuse_file_info *fi)
{
    (void)fi;
    FULL_OR_RETURN(p, path);
    return lstat(p, st) == -1 ? -errno : 0;
}

static int pf_opendir(const char *path, struct fuse_file_info *fi)
{
    (void)fi;
    FULL_OR_RETURN(p, path);
    /* CAAFS 처럼 열 수 있는지만 보고 닫는다 — 실제 목록은 readdir 이 다시 연다 */
    DIR *d = opendir(p);
    if (d == NULL) return -errno;
    closedir(d);
    return 0;
}

static int pf_readdir(const char *path, void *buf, fuse_fill_dir_t filler, off_t offset,
                      struct fuse_file_info *fi, enum fuse_readdir_flags flags)
{
    (void)offset; (void)fi; (void)flags;
    FULL_OR_RETURN(p, path);
    DIR *d = opendir(p);
    if (d == NULL) return -errno;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        /* 항목마다 inode·종류만 채운다(CAAFS 와 같음 — 속성은 커널이 getattr 로 따로 묻는다) */
        struct stat st;
        memset(&st, 0, sizeof(st));
        st.st_ino = e->d_ino;
        st.st_mode = e->d_type << 12;
        if (filler(buf, e->d_name, &st, 0, 0)) break;
    }
    closedir(d);
    return 0;
}

static int pf_mkdir(const char *path, mode_t mode)
{
    FULL_OR_RETURN(p, path);
    return mkdir(p, mode) == -1 ? -errno : 0;
}

static int pf_rmdir(const char *path)
{
    FULL_OR_RETURN(p, path);
    return rmdir(p) == -1 ? -errno : 0;
}

static int pf_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    FULL_OR_RETURN(p, path);
    int fd = open(p, fi->flags, mode);
    if (fd == -1) return -errno;
    fi->fh = fd;
    return 0;
}

static int pf_unlink(const char *path)
{
    FULL_OR_RETURN(p, path);
    return unlink(p) == -1 ? -errno : 0;
}

static int pf_rename(const char *from, const char *to, unsigned int flags)
{
    /* CAAFS 도 RENAME_NOREPLACE 등 플래그를 받지 않는다 — 같은 조건으로 둔다 */
    if (flags) return -EINVAL;
    FULL_OR_RETURN(a, from);
    FULL_OR_RETURN(b, to);
    return rename(a, b) == -1 ? -errno : 0;
}

static int pf_open(const char *path, struct fuse_file_info *fi)
{
    FULL_OR_RETURN(p, path);
    int fd = open(p, fi->flags);
    if (fd == -1) return -errno;
    fi->fh = fd;
    return 0;
}

static int pf_read(const char *path, char *buf, size_t size, off_t off, struct fuse_file_info *fi)
{
    (void)path;
    ssize_t r = pread((int)fi->fh, buf, size, off);
    return r == -1 ? -errno : (int)r;
}

static int pf_write(const char *path, const char *buf, size_t size, off_t off,
                    struct fuse_file_info *fi)
{
    (void)path;
    ssize_t r = pwrite((int)fi->fh, buf, size, off);
    return r == -1 ? -errno : (int)r;
}

static int pf_truncate(const char *path, off_t size, struct fuse_file_info *fi)
{
    if (fi != NULL) return ftruncate((int)fi->fh, size) == -1 ? -errno : 0;
    FULL_OR_RETURN(p, path);
    return truncate(p, size) == -1 ? -errno : 0;
}

static int pf_release(const char *path, struct fuse_file_info *fi)
{
    (void)path;
    return close((int)fi->fh) == -1 ? -errno : 0;
}

static int pf_chmod(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    (void)fi;
    FULL_OR_RETURN(p, path);
    return chmod(p, mode) == -1 ? -errno : 0;
}

/* xattr 4종 — CAAFS 에 있으므로 같이 둔다(ls -l 등이 getxattr/listxattr 을 부른다) */
static int pf_setxattr(const char *path, const char *name, const char *value, size_t size, int flags)
{
    FULL_OR_RETURN(p, path);
    return lsetxattr(p, name, value, size, flags) == -1 ? -errno : 0;
}

static int pf_getxattr(const char *path, const char *name, char *value, size_t size)
{
    FULL_OR_RETURN(p, path);
    ssize_t r = lgetxattr(p, name, value, size);
    return r == -1 ? -errno : (int)r;
}

static int pf_listxattr(const char *path, char *list, size_t size)
{
    FULL_OR_RETURN(p, path);
    ssize_t r = llistxattr(p, list, size);
    return r == -1 ? -errno : (int)r;
}

static int pf_removexattr(const char *path, const char *name)
{
    FULL_OR_RETURN(p, path);
    return lremovexattr(p, name) == -1 ? -errno : 0;
}

static const struct fuse_operations pf_oper = {
    .init        = pf_init,
    .getattr     = pf_getattr,
    .opendir     = pf_opendir,
    .readdir     = pf_readdir,
    .mkdir       = pf_mkdir,
    .rmdir       = pf_rmdir,
    .create      = pf_create,
    .unlink      = pf_unlink,
    .rename      = pf_rename,
    .open        = pf_open,
    .read        = pf_read,
    .write       = pf_write,
    .truncate    = pf_truncate,
    .release     = pf_release,
    .chmod       = pf_chmod,
    .setxattr    = pf_setxattr,
    .getxattr    = pf_getxattr,
    .listxattr   = pf_listxattr,
    .removexattr = pf_removexattr,
};

int main(int argc, char *argv[])
{
    if (argc < 3) {
        fprintf(stderr, "사용: %s <백킹 디렉터리> <마운트 지점> [FUSE 옵션 …]\n", argv[0]);
        return 2;
    }
    if (realpath(argv[1], backing_root) == NULL) {
        perror("백킹 디렉터리");
        return 2;
    }
    /* 첫 인자(백킹 디렉터리)를 빼고 나머지를 libfuse 에 넘긴다 */
    argv[1] = argv[0];
    return fuse_main(argc - 1, argv + 1, &pf_oper, NULL);
}
