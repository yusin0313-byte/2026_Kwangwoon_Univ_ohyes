#define FUSE_USE_VERSION 31

#include <fuse.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <time.h>

static const char *file_path = "/time.txt";
static const char *content = "You can read this only between 09:00 and 18:00\n";

int check_time()
{
    time_t now = time(NULL);
    struct tm *t = localtime(&now);

    int hour = t->tm_hour;

    if(hour >= 9 && hour < 18)
        return 1;
    else
        return 0;
}

static int fs_getattr(const char *path, struct stat *stbuf,
                      struct fuse_file_info *fi)
{
    (void) fi;
    memset(stbuf, 0, sizeof(struct stat));

    if(strcmp(path, "/") == 0)
    {
        stbuf->st_mode = S_IFDIR | 0755;
        stbuf->st_nlink = 2;
        return 0;
    }

    if(strcmp(path, file_path) == 0)
    {
        stbuf->st_mode = S_IFREG | 0444;
        stbuf->st_nlink = 1;
        stbuf->st_size = strlen(content);
        return 0;
    }

    return -ENOENT;
}

static int fs_readdir(const char *path, void *buf, fuse_fill_dir_t filler,
                      off_t offset, struct fuse_file_info *fi,
                      enum fuse_readdir_flags flags)
{
    (void) offset;
    (void) fi;
    (void) flags;

    if(strcmp(path, "/") != 0)
        return -ENOENT;

    filler(buf, ".", NULL, 0, 0);
    filler(buf, "..", NULL, 0, 0);
    filler(buf, "time.txt", NULL, 0, 0);

    return 0;
}

static int fs_open(const char *path, struct fuse_file_info *fi)
{
    if(strcmp(path, file_path) != 0)
        return -ENOENT;

    if(!check_time())
        return -EACCES;

    return 0;
}

static int fs_read(const char *path, char *buf, size_t size,
                   off_t offset, struct fuse_file_info *fi)
{
    (void) fi;

    if(strcmp(path, file_path) != 0)
        return -ENOENT;

    if(!check_time())
        return -EACCES;

    size_t len = strlen(content);

    if(offset < len)
    {
        if(offset + size > len)
            size = len - offset;

        memcpy(buf, content + offset, size);
    }
    else
        size = 0;

    return size;
}

static struct fuse_operations operations = {
    .getattr = fs_getattr,
    .readdir = fs_readdir,
    .open = fs_open,
    .read = fs_read,
};

int main(int argc, char *argv[])
{
    return fuse_main(argc, argv, &operations, NULL);
}
