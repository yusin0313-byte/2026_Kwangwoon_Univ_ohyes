// 1차 추가
// init, getattr, opendir, readdir, mkdir, rmdir, create, unlink, rename, open, read, write, chmod

// 2차 추가
// destroy, release 추가 및 로깅 추가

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

#include "shm_context.h"
#include "context_aggregator.h"
#include "caafs_socket.h"
#include "caafs_struct.h"

#include <signal.h>
#include <pthread.h>

#define PATH_MAX 1024

/*=========================== 기타 함수 =================================*/
/*현재 문맥 출력*/
void print_context(Context* ctx) {
    printf("=== Context ===\n");
    for (int i = 0; i < MAX_BT_DEVICE; i++) {
        if (ctx->bt[i].rssi == 0) break;
        printf("[BT] MAC: %s, RSSI: %d\n", ctx->bt[i].mac, ctx->bt[i].rssi);
    }
    for (int i = 0; i < WIFI_SCAN_MAX; i++) {
        if (ctx->Wifis[i].signal == 0) break;
        printf("[WIFI] BSSID: %s, Signal: %d, SSID: %s\n",
               ctx->Wifis[i].bssid, ctx->Wifis[i].signal, ctx->Wifis[i].ssid);
    }
    printf("[GATEWAY] MAC: %s, Subnet: %s, VPN: %d\n", ctx->GW.gw_mac,ctx->GW.subnet,ctx->GW.tun0);
}
/*=========================== socket for externel connection =================================*/

int external_fd;
struct sockaddr_un external_dst_addr;

int notify_external(char* opcode, char* path)
{
    if(external_fd <0)
    {
        printf("[FUSE] external_fd ERR.\n");
        return -1;
    }

    fcntl(external_fd, F_SETFL, O_NONBLOCK); /*non blocking send*/
    DGRAM_External msg;
    memset(&msg, 0, sizeof(msg)); 
    strcpy(msg.ops,opcode);
    strcpy(msg.target_path,path);
    ssize_t r = sendto(external_fd, &msg, sizeof(DGRAM_External), 0,(struct sockaddr*)&external_dst_addr, sizeof(external_dst_addr));

    
    printf("[FUSE] send msg to external helper:\n%s:%s\nr value : %d\n",msg.ops,msg.target_path,r);
    return (r == sizeof(DGRAM_External)) ? 0 : -1;
}


/*=========================== shared mem =================================*/
/*공유 메모리용 전역 변수*/
static Context* shm_context;
static sem_t* shm_sema;

/*공유 메모리 연결*/
void shm_attach()
{
    int fd_shm = shm_open(SHM_NAME,O_RDONLY,0600);

    /*읽기 전용으로 매핑*/
    shm_context=mmap(NULL,sizeof(Context),PROT_READ,MAP_SHARED,fd_shm,0);

    /*이미 존재하는 세마포어 연결*/
    shm_sema = sem_open(SEM_NAME,0);

    close(fd_shm);

}

Context* shm_read()
{
    Context* temp_context;
    sem_wait(shm_sema);
    temp_context = shm_context;
    sem_post(shm_sema);
    return temp_context;

}

/*=========================== LOGGING =================================*/

// 원본 디렉토리
// 지정할 수 있게 구현 후 추후 변수로 변경해야함
static const char *rootdir = "/tmp/fuse_root";

// 가상 경로(마운트 지점)를 실제 경로로 바꾸는 함수
static void make_fullpath(char fullpath[PATH_MAX], const char *path)
{
    snprintf(fullpath, PATH_MAX, "%s%s", rootdir, path);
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
/* =========================== FUSE REFRESH TEST ==========================*/
static pthread_t ctx_watch_tid;
static struct fuse *g_fuse;
static int refresh_fd;
static struct sockaddr_un refresh_addr;
static void *ctx_watch(void *arg) {
    Context prev = {0};
    while (1) {
        Context *cur = shm_read();
        if (memcmp(cur, &prev, sizeof(Context)) != 0) {
            prev = *cur;
            printf("[FUSE] CONTEXT CHANGED\n");
            sendto(refresh_fd, "r", 1, 0,(struct sockaddr*)&refresh_addr, sizeof(refresh_addr));
        }

        usleep(200000);
    }

    return NULL;
}
/*=========================== FUSE =================================*/

static void *caf_init(struct fuse_conn_info *conn, struct fuse_config *cfg)
{
    (void) conn;
    (void) cfg;

    cfg->entry_timeout = 0;
    cfg->attr_timeout = 0;
    cfg->negative_timeout = 0;

    mkdir(rootdir,0666);

    /* setting sockets*/
    external_fd = socket(AF_UNIX,SOCK_DGRAM,0);
    if(external_fd <0) return NULL;

    external_dst_addr.sun_family = AF_UNIX;
    strcpy(external_dst_addr.sun_path,EXT_SOCK_PATH);
    /* end of setting sockets*/

    /* 새로고침용*/
    refresh_fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    refresh_addr.sun_family = AF_UNIX;
    strcpy(refresh_addr.sun_path, "/tmp/caafs.sock");

    shm_attach(); // 공유메모리 시작

    g_fuse = fuse_get_context()->fuse;
    pthread_create(&ctx_watch_tid, NULL, ctx_watch, NULL);

    write_log("op=init path=/ result=0"); // 로깅
    
    return NULL;
}

static void caf_destroy(void *private_data)
{
    (void)private_data;
    close(external_fd); /*close external socket*/
    write_log("op=destroy path=/ result=0");
    
    pthread_cancel(ctx_watch_tid);
    pthread_join(ctx_watch_tid, NULL);
}

static int caf_getattr(const char *path, struct stat *stbuf, struct fuse_file_info *fi)
{
    (void) fi;

    if(strcmp("/refresh_testA.txt", path) == 0 ||strcmp("/refresh_testB.txt", path) == 0)
    {
        memset(stbuf, 0, sizeof(struct stat));
        stbuf->st_mode = S_IFREG | 0444;
        stbuf->st_nlink = 1;
        stbuf->st_size = 0;
        return 0;
    }


    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int res = lstat(fullpath, stbuf);
    if (res == -1)
        res = -errno;
    else
        res = 0;

    log_result("getattr", path, res);
    
    /*소켓 테스트 */
    notify_external("our caf_getattr",fullpath);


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
    printf("READDIR CALLED\n");
    (void) offset;
    (void) fi;
    (void) flags;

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
        struct stat st;
        memset(&st, 0, sizeof(struct stat));
        st.st_ino = de->d_ino;
        st.st_mode = de->d_type << 12;

        if (filler(buf, de->d_name, &st, 0, 0))
            break;
    }

    closedir(dp);
    log_result("readdir", path, 0);

    /*공유메모리 테스트*/
    Context* curr_context;
    curr_context = shm_read();
    fprintf(stdout,"~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~\n");
    print_context(curr_context);
    fprintf(stdout,"~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~\n");

    /*testing refresh*/
    if(time(NULL) %3 == 0)
    {
        filler(buf,"refresh_testA.txt",NULL,0,0);
    }
    else
    {
        filler(buf,"refresh_testB.txt",NULL,0,0);
    }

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
    .release         = caf_release
};

int main(int argc, char *argv[])
{
    umask(0);
    return fuse_main(argc, argv, &caf_oper, NULL);
}
