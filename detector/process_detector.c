// detector/process_detector.c

#define _DEFAULT_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <ctype.h>
#include <unistd.h>
#include <libgen.h>
#include <errno.h>

#include <sys/socket.h>
#include <sys/un.h>

#include "caafs_socket.h"
#include "caafs_struct.h"
#include "detector_utils.h"
#include "tail_latency_trace.h"

int aggregator_sock_fd = -1;
struct sockaddr_un addr;

/* ============================ socket ============================ */

int set_socket()
{
    fprintf(stdout, "Process detector's set_socket()\n");
    fprintf(stdout, "Aggregator sock_path: %s\n", AGGREGATOR_SOCKET);

    aggregator_sock_fd = socket(AF_UNIX, SOCK_DGRAM, 0);

    if (aggregator_sock_fd == -1)
    {
        perror("socket failed");
        return -1;
    }

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strcpy(addr.sun_path, AGGREGATOR_SOCKET);

    return 0;
}

/* ============================ process scan ============================ */

int is_number(const char* str)
{
    return detector_is_number(str);
}

int read_exe_path(int pid, char* out_path, size_t out_size)
{
    char proc_exe[PROCESS_PATH_SIZE];

    snprintf(proc_exe, sizeof(proc_exe), "/proc/%d/exe", pid);

    ssize_t len = readlink(proc_exe, out_path, out_size - 1);

    if (len == -1)
    {
        return 0;
    }

    out_path[len] = '\0';
    return 1;
}

/*
 * 읽을 수 있는 프로세스를 실행 경로 기준으로 모은다.
 * 반환: 0 이상 = 담은 개수, -1 = /proc 열기 실패, -2 = 서로 다른 경로가 max_count 초과 (N48)
 *
 * N48 — 예전에는 같은 실행 파일도 프로세스마다 따로 담고 max_count 에서 끊어,
 * 크롬 탭·Electron·bash 처럼 프로세스가 많은 프로그램이 칸을 채우면 뒤에 띄운
 * 프로그램(PID 가 큰 것)이 잘린 채 "없음" 으로 보내졌다.
 * 정책은 경로만 보므로 같은 경로는 한 번만 담는다(PID 가 가장 작은 것). 그래도 넘치면
 * 잘린 목록을 보내지 않도록 -2 를 돌려준다 → 호출자가 전송 생략 → 5초 뒤 CONTEXT_TIMEOUT
 */
int collect_all_processes(ProcessInfo list[], int max_count)
{
    DIR* dir = opendir("/proc");
    struct dirent* entry;
    int count = 0;

    if (dir == NULL)
    {
        perror("opendir /proc failed");
        return -1;
    }

    memset(list, 0, sizeof(ProcessInfo) * max_count);

    while ((entry = readdir(dir)) != NULL)
    {
        if (!is_number(entry->d_name))
        {
            continue;
        }

        int pid = atoi(entry->d_name);

        char exe_path[PROCESS_PATH_SIZE];

        if (!read_exe_path(pid, exe_path, sizeof(exe_path)))
        {
            continue;
        }

        int dup = 0;                                        /* 이미 담은 경로인지 */
        for (int i = 0; i < count; i++)                     /* 담은 것과 비교 */
        {
            if (strcmp(list[i].path, exe_path) == 0)        /* 같은 실행 파일 */
            {
                dup = 1;                                    /* 중복 */
                break;                                      /* 더 볼 필요 없음 */
            }
        }
        if (dup)                                            /* 크롬 탭·bash 창 등 */
        {
            continue;                                       /* 한 칸만 쓴다 */
        }

        if (count >= max_count)                             /* 새 경로인데 칸이 없음 */
        {
            closedir(dir);                                  /* 닫고 */
            return -2;                                      /* 넘침 — 잘린 목록은 안 보낸다 */
        }

        char temp_path[PROCESS_PATH_SIZE];
        strncpy(temp_path, exe_path, sizeof(temp_path));
        temp_path[sizeof(temp_path) - 1] = '\0';

        char* program_name = basename(temp_path);

        list[count].pid = pid;

        strncpy(list[count].name, program_name, PROCESS_NAME_SIZE);
        list[count].name[PROCESS_NAME_SIZE - 1] = '\0';

        strncpy(list[count].path, exe_path, PROCESS_PATH_SIZE);
        list[count].path[PROCESS_PATH_SIZE - 1] = '\0';

        count++;
    }

    closedir(dir);
    return count;
}

/* ============================ send batch ============================ */

int send_process_batch(ProcessInfo all_processes[], int total_count, int start_index)
{
    if (aggregator_sock_fd == -1)
    {
        fprintf(stderr, "socket not initialized\n");
        return -1;
    }

    DGRAM_Event dgram;
    memset(&dgram, 0, sizeof(DGRAM_Event));

    dgram.type = PROCESS;
    dgram.timestamp = time(NULL); /*이 배치를 보내는 시각*/

    int remain = total_count - start_index;
    int batch_count = remain > PROCESS_BATCH_SIZE ? PROCESS_BATCH_SIZE : remain;

    dgram.data.process.count = batch_count;
    dgram.data.process.start_index = start_index;
    dgram.data.process.total_count = total_count;
    dgram.data.process.is_last = (start_index + batch_count >= total_count);

    memcpy(dgram.data.process.list,
           &all_processes[start_index],
           sizeof(ProcessInfo) * batch_count);

    tail_trace_prepare_dgram(&dgram, tail_trace_monotonic_ns());

    int ret = sendto(aggregator_sock_fd,
                     &dgram,
                     sizeof(DGRAM_Event),
                     0,
                     (struct sockaddr*)&addr,
                     sizeof(addr));

    if (ret < 0)
    {
        switch (errno)
        {
            case ENOENT:
                fprintf(stderr, "sendto: aggregator socket not found\n");
                break;

            case ECONNREFUSED:
                fprintf(stderr, "sendto: aggregator connection refused\n");
                break;

            case EMSGSIZE:
                fprintf(stderr, "sendto: message too large\n");
                break;

            default:
                fprintf(stderr, "sendto failed: %s\n", strerror(errno));
                break;
        }

        return -1;
    }

    return 0;
}

int send_all_processes(ProcessInfo all_processes[], int total_count)
{
    for (int start = 0; start < total_count; start += PROCESS_BATCH_SIZE)
    {
        if (send_process_batch(all_processes, total_count, start) == -1)
        {
            return -1;
        }
    }

    return 0;
}

/* ============================ main ============================ */

int main()
{
    tail_trace_init("detector_process");
    if (set_socket() == -1)
    {
        return 1;
    }

    while (1)
    {
        ProcessInfo all_processes[MAX_PROCESS_CONTEXT];

        int total_count = collect_all_processes(all_processes, MAX_PROCESS_CONTEXT);

        if (total_count >= 0)
        {
            printf("[PROCESS] detected process count: %d\n", total_count);

            if (send_all_processes(all_processes, total_count) == -1)
            {
                fprintf(stderr, "[PROCESS] send failed\n");
            }
        }
        else if (total_count == -2)                         /* N48 — 서로 다른 경로가 256 초과 */
        {
            fprintf(stderr, "[PROCESS] more than %d distinct programs - not sending\n",
                    MAX_PROCESS_CONTEXT);                   /* 경고만, 전송 생략 → 5초 뒤 차단 */
        }

        sleep(1);
    }

    close(aggregator_sock_fd);
    return 0;
}
