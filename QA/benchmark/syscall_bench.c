/*
 * syscall_bench.c — 시스템 콜 지연 C 교차 측정기
 *
 * QA-LEVEL: L2
 * QA-WHAT:  open+close / stat / create+unlink / readdir(100항목) 의 호출당 지연(ns)
 * QA-NEEDS: Linux, gcc. 빌드는 make -C QA/benchmark
 * QA-RUN:   micro.sh 가 부른다
 *
 * 왜 C 로 따로 재나:
 *   파이썬은 호출마다 인터프리터 비용(대략 1µs 안팎)을 얹는다. 세 모드에 똑같이 붙으니
 *   "차이(µs)" 는 맞지만, 원래 빠른 ext4 쪽이 부풀려져 "비율(%)" 은 작게 나온다.
 *   비율은 이 측정기 값으로 보고한다.
 *
 * copy_hint 주의: 정책 파일을 읽기로 연 pid 가 5초 안에 만든 새 파일에는 데몬이 정책을
 *   붙인다. 그래서 create_unlink 는 읽기 작업과 같은 프로세스에서 돌리지 않는다(micro.sh 가 나눠 부름).
 *
 * 사용: syscall_bench --csv F --mode M --round R --runs N --warmup W --op OP --path P
 *   OP = open_close | stat | create_unlink | readdir
 *   P  = 파일(open_close/stat) 또는 폴더(create_unlink/readdir)
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);   /* 파이썬 time.monotonic_ns() 와 같은 시계 */
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* 작업 하나 — 0 이면 성공, 아니면 errno */
static int do_op(const char *op, const char *path, long i)
{
    if (strcmp(op, "open_close") == 0) {
        int fd = open(path, O_RDONLY);
        if (fd < 0) return errno;
        close(fd);
        return 0;
    }
    if (strcmp(op, "stat") == 0) {
        struct stat st;
        return stat(path, &st) == 0 ? 0 : errno;
    }
    if (strcmp(op, "create_unlink") == 0) {
        char file[4096];
        snprintf(file, sizeof(file), "%s/c_%d_%ld", path, (int)getpid(), i);
        int fd = open(file, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (fd < 0) return errno;
        close(fd);
        return unlink(file) == 0 ? 0 : errno;
    }
    if (strcmp(op, "readdir") == 0) {
        DIR *dir = opendir(path);   /* glibc 가 getdents64 로 읽는다 */
        if (dir == NULL) return errno;
        errno = 0;
        while (readdir(dir) != NULL) {
        }
        int err = errno;
        closedir(dir);
        return err;
    }
    return EINVAL;
}

int main(int argc, char **argv)
{
    const char *csv = NULL, *mode = NULL, *op = NULL, *path = NULL;
    long rnd = 0, runs = 100, warmup = 10;

    for (int i = 1; i + 1 < argc; i += 2) {
        if (strcmp(argv[i], "--csv") == 0) csv = argv[i + 1];
        else if (strcmp(argv[i], "--mode") == 0) mode = argv[i + 1];
        else if (strcmp(argv[i], "--round") == 0) rnd = atol(argv[i + 1]);
        else if (strcmp(argv[i], "--runs") == 0) runs = atol(argv[i + 1]);
        else if (strcmp(argv[i], "--warmup") == 0) warmup = atol(argv[i + 1]);
        else if (strcmp(argv[i], "--op") == 0) op = argv[i + 1];
        else if (strcmp(argv[i], "--path") == 0) path = argv[i + 1];
    }
    if (!csv || !mode || !op || !path || runs <= 0 || warmup < 0) {
        fprintf(stderr, "사용: %s --csv F --mode M --round R --runs N --warmup W --op OP --path P\n", argv[0]);
        return 2;
    }

    long total = runs + warmup;
    uint64_t *start = calloc((size_t)total, sizeof(uint64_t));
    uint64_t *end = calloc((size_t)total, sizeof(uint64_t));
    int *err = calloc((size_t)total, sizeof(int));
    if (!start || !end || !err) return 3;

    /* 측정 중에는 파일에 쓰지 않는다 — 결과는 메모리에 모았다가 끝에 한 번에 쓴다. */
    for (long k = 0; k < total; k++) {
        start[k] = now_ns();
        err[k] = do_op(op, path, k);
        end[k] = now_ns();
    }

    FILE *fp = fopen(csv, "a");
    if (fp == NULL) { perror(csv); return 3; }
    fseek(fp, 0, SEEK_END);
    if (ftell(fp) == 0)
        fprintf(fp, "kind,mode,metric,level,round,iteration,start_ns,end_ns,duration_ns,status,detail\n");
    for (long k = 0; k < total; k++) {
        long iteration = k - warmup + 1;          /* 예열은 0 이하 */
        const char *status = err[k] ? "error" : (iteration <= 0 ? "warmup" : "ok");
        fprintf(fp, "c,%s,%s,,%ld,%ld,%llu,%llu,%llu,%s,%s\n",
                mode, op, rnd, iteration,
                (unsigned long long)start[k], (unsigned long long)end[k],
                (unsigned long long)(end[k] - start[k]), status,
                err[k] ? strerror(err[k]) : "");
    }
    fclose(fp);
    free(start); free(end); free(err);
    return 0;
}
