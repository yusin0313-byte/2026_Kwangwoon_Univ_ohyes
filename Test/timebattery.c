#define FUSE_USE_VERSION 31

#include <fuse3/fuse.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>

/* 루트 디렉토리 */
static const char *rootdir = "/tmp/real";

/* 경로 변환 */
static void make_fullpath(char fullpath[512], const char *path)
{
    snprintf(fullpath, 512, "%s%s", rootdir, path);
}

int check_time()
{
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    return (t->tm_sec % 2 == 0);
}

int check_battery()
{
    FILE *fp = fopen("/tmp/context/battery_state.txt", "r");
    if (fp == NULL) {
        perror("[BATTERY] fopen");
        return 0;
    }

    int battery = -1;
    if (fscanf(fp, "%d", &battery) != 1) {
        fclose(fp);
        fprintf(stderr, "[BATTERY] parse failed\n");
        return 0;
    }

    fclose(fp);

    printf("[BATTERY] %d%%\n", battery);

    return (battery >= 50);
}

int evaluate_policy(const char *policy)
{
    int time_ok = check_time();
    int battery_ok = check_battery();

    if (strcmp(policy, "time_or_battery") == 0) {
        return (time_ok || battery_ok);
    }

    if (strcmp(policy, "time_and_battery") == 0) {
        return (time_ok && battery_ok);
    }

    return 0;
}

/* getattr */
static int my_getattr(const char *path, struct stat *stbuf,
                      struct fuse_file_info *fi)
{
    (void)fi;
    char fullpath[512];

    make_fullpath(fullpath, path);

    if (lstat(fullpath, stbuf) == -1)
        return -errno;

    return 0;
}

/* readdir */
static int my_readdir(const char *path, void *buf, fuse_fill_dir_t filler,
                      off_t offset, struct fuse_file_info *fi,
                      enum fuse_readdir_flags flags)
{
    (void)offset;
    (void)fi;
    (void)flags;

    DIR *dp;
    struct dirent *de;
    char fullpath[512];

    make_fullpath(fullpath, path);

    dp = opendir(fullpath);
    if (dp == NULL)
        return -errno;

    while ((de = readdir(dp)) != NULL) {
        filler(buf, de->d_name, NULL, 0, 0);
    }

    closedir(dp);
    return 0;
}

/* open에서 정책 판단 */
static int my_open(const char *path, struct fuse_file_info *fi)
{
    (void)fi;

    char fullpath[512];
    char policy[100];

    make_fullpath(fullpath, path);

    int ret = getxattr(fullpath, "user.policy", policy, sizeof(policy) - 1);

    if (ret == -1) {
        printf("[POLICY] 없음 → deny\n");
        return -EACCES;
    }

    policy[ret] = '\0';

    printf("[POLICY] %s = %s\n", path, policy);

    if (evaluate_policy(policy)) {
        printf("[RESULT] allow\n");
        return 0;
    }

    printf("[RESULT] deny\n");
    return -EACCES;
}

/* read */
static int my_read(const char *path, char *buf, size_t size, off_t offset,
                   struct fuse_file_info *fi)
{
    (void)fi;

    char fullpath[512];
    int fd;
    int res;

    make_fullpath(fullpath, path);

    fd = open(fullpath, O_RDONLY);
    if (fd == -1)
        return -errno;

    res = pread(fd, buf, size, offset);
    if (res == -1)
        res = -errno;

    close(fd);
    return res;
}

static struct fuse_operations my_oper = {
    .getattr = my_getattr,
    .readdir = my_readdir,
    .open    = my_open,
    .read    = my_read,
};

int main(int argc, char *argv[])
{
    return fuse_main(argc, argv, &my_oper, NULL);
}
