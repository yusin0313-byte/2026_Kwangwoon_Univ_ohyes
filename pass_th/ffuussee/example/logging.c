#include <stdio.h>
#include <time.h>
#include <unistd.h>

static void log_event(const char *action, const char *path)
{
    FILE *fp = fopen("fuse_log.txt", "a");
    if (!fp) return;

    time_t now = time(NULL);
    fprintf(fp, "[%ld] pid=%d action=%s path=%s\n",
            now, getpid(), action, path);

    fclose(fp);
}

// 현재 시간, PID, 행동 종류, 파일 경로 fuse_log.txt에 추가
