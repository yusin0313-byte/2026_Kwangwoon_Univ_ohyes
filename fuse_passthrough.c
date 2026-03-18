// 1차 추가
// init, getattr, opendir, readdir, mkdir, rmdir, create, unlink, rename, open, read, write, chmod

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

static void *caf_init(struct fuse_conn_info *conn, struct fuse_config *cfg)
{
    (void) conn;
    (void) cfg;
    return NULL;
}

static int caf_getattr(const char *path, struct stat *stbuf, struct fuse_file_info *fi)
{
    (void) path;
    (void) fi;
    
    memset(stbuf, 0, sizeof(struct stat));
    return 0;
}

static int caf_opendir(const char *path, struct fuse_file_info *fi)
{
    (void) path;
    (void) fi;
    return 0;
}

static int caf_readdir(const char *path, void *buf, fuse_fill_dir_t filler, off_t offset, struct fuse_file_info *fi, enum fuse_readdir_flags flags)
{
    (void) path;
    (void) buf;
    (void) filler;
    (void) offset;
    (void) fi;
    (void) flags;
    return 0;
}

static int caf_mkdir(const char *path, mode_t mode)
{
    (void) path;
    (void) mode;
    return 0;
}

static int caf_rmdir(const char *path)
{
    (void) path;
    return 0;
}

static int caf_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    (void) path;
    (void) mode;
    (void) fi;
    return 0;
}

static int caf_unlink(const char *path)
{
    (void) path;
    return 0;
}

static int caf_rename(const char *from, const char *to, unsigned int flags)
{
    (void) from;
    (void) to;
    (void) flags;
    return 0;
}

static int caf_open(const char *path, struct fuse_file_info *fi)
{
    (void) path;
    (void) fi;
    return 0;
}

static int caf_read(const char *path, char *buf, size_t size, off_t offset, struct fuse_file_info *fi)
{
    (void) path;
    (void) buf;
    (void) size;
    (void) offset;
    (void) fi;
    return 0;
}

static int caf_write(const char *path, const char *buf, size_t size, off_t offset, struct fuse_file_info *fi)
{
    (void) path;
    (void) buf;
    (void) size;
    (void) offset;
    (void) fi;
    return 0;
}

static int caf_chmod(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    (void) path;
    (void) mode;
    (void) fi;
    return 0;
}

static const struct fuse_operations ops = {
    .init            = caf_init,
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
    .chmod           = caf_chmod
};

int main(int argc, char *argv[])
{
  return fuse_main(argc, argv, &ops, NULL);
}
