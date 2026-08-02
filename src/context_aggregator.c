#define _DEFAULT_SOURCE

#include "context_aggregator.h"
#include "shm_context.h"
#include "caafs_socket.h"
#include "caafs_struct.h"

#include <errno.h>

/*=========================== 화면 출력 위치 ===========================*/

/*=== 화면 줄 배치 (섹션별 시작줄) ===*/
#define LINE_TIME         0
#define LINE_GATEWAY      2
#define LINE_BT           4
#define LINE_WIFI         (LINE_BT + MAX_BT_SHOW + 2)
#define LINE_DEVICE       (LINE_WIFI + WIFI_CONTEXT_NEEDED + 2)
#define LINE_CONN_WIFI    (LINE_DEVICE + MAX_DEV_SHOW + 2)
#define LINE_CONN_BT      (LINE_CONN_WIFI + 2)
#define LINE_PROCESS      (LINE_CONN_BT + MAX_CONNECTED_BT + 2)

/*it might be reused when the policies are newly updated.*/
DIR* POLICY_DIR = NULL;

int aggregator_init()
{
    return 0;
}

/*=========================== socket dgram ===========================*/

int aggregator_sock_fd = -1;
struct sockaddr_un addr;

int set_socket_env()
{
    unlink(AGGREGATOR_SOCKET);

    fprintf(stdout, "Aggregator's set_socket()\n");
    fprintf(stdout, "Aggregator sock_path: %s\n", AGGREGATOR_SOCKET);

    aggregator_sock_fd = socket(AF_UNIX, SOCK_DGRAM, 0);

    if (aggregator_sock_fd == -1)
    {
        perror("socket failed");
        return -1;
    }

    memset(&addr, 0, sizeof(addr));

    addr.sun_family = AF_UNIX;

    strncpy(
        addr.sun_path,
        AGGREGATOR_SOCKET,
        sizeof(addr.sun_path) - 1
    );

    return 0;
}

/*=========================== shared memory ===========================*/

static sem_t* shm_sema;
static Context* curr_context;

void shm_init()
{
    fprintf(stdout, "shm settings.\n");

    int fd_shm = shm_open(
        SHM_NAME,
        O_CREAT | O_RDWR,
        0600
    );

    if (fd_shm == -1)
    {
        perror("shm_open failed");
        exit(EXIT_FAILURE);
    }

    size_t shm_size = sizeof(Context);

    if (ftruncate(fd_shm, shm_size) == -1)
    {
        perror("ftruncate failed");
        close(fd_shm);
        exit(EXIT_FAILURE);
    }

    curr_context = mmap(
        NULL,
        shm_size,
        PROT_READ | PROT_WRITE,
        MAP_SHARED,
        fd_shm,
        0
    );

    if (curr_context == MAP_FAILED)
    {
        perror("mmap failed");
        close(fd_shm);
        exit(EXIT_FAILURE);
    }

    memset(curr_context, 0, shm_size);

    shm_sema = sem_open(
        SEM_NAME,
        O_CREAT,
        0600,
        1
    );

    if (shm_sema == SEM_FAILED)
    {
        perror("sem_open failed");
        munmap(curr_context, shm_size);
        close(fd_shm);
        exit(EXIT_FAILURE);
    }

    close(fd_shm);

    fprintf(stdout, "shm settings ended.\n");
}

/*=========================== BT ===========================*/

void shm_update_bt(BTDevice* new_context_bt, time_t updated_at)
{
    sem_wait(shm_sema);

    memcpy(
        curr_context->bt,
        new_context_bt,
        sizeof(BTDevice) * MAX_BT_DEVICE
    );
    curr_context->bt_updated_at = updated_at;

    mvprintw(LINE_BT, 0, "--- Bluetooth ---");
    clrtoeol();

    int i;
    for (i = 0; i < MAX_BT_SHOW; i++)
    {
        if (new_context_bt[i].rssi == 0)
        {
            break;
        }

        mvprintw(
            LINE_BT + 1 + i,
            0,
            "MAC: %s, RSSI: %d, last seen: %lld",
            curr_context->bt[i].mac,
            curr_context->bt[i].rssi,
            (long long)curr_context->bt[i].last_seen
        );

        clrtoeol();
    }

    /* 이전엔 있었는데 지금은 사라진 나머지 줄 지우기 (기기 개수가 줄어든 경우) */
    for (; i < MAX_BT_SHOW; i++)
    {
        move(LINE_BT + 1 + i, 0);
        clrtoeol();
    }

    sem_post(shm_sema);
    refresh();
}


void shm_update_connected_bt(BTDevice* new_conn, time_t updated_at)
{
    sem_wait(shm_sema);
    memcpy(curr_context->connected_bt, new_conn, sizeof(BTDevice)*MAX_CONNECTED_BT);
    curr_context->connected_bt_updated_at = updated_at;

    /* 출력 */
    mvprintw(LINE_CONN_BT, 0, "--- Connected BT ---"); clrtoeol();

    int i;
    int r = 1; //출력 위치용 변수
    for(i=0;i<MAX_CONNECTED_BT;i++)
    {
        if(curr_context->connected_bt[i].mac[0]=='\0') break;

        mvprintw(LINE_CONN_BT+r, 0, "  %s [%s]",
            curr_context->connected_bt[i].name,
            curr_context->connected_bt[i].mac);

        clrtoeol(); r++;
    }

    /* 이전엔 있었는데 지금은 사라진 나머지 줄 지우기 (연결 해제된 경우) */
    for (; i < MAX_CONNECTED_BT; i++)
    {
        move(LINE_CONN_BT + r, 0);
        clrtoeol();
        r++;
    }

    sem_post(shm_sema);
    refresh();
}

/*=========================== WIFI ===========================*/

void shm_update_wifi(Wifi* new_context_wifi, Wifi* connected_wifi, time_t updated_at)
{
    sem_wait(shm_sema);

    memset(curr_context->Wifis, 0, sizeof(curr_context->Wifis));
    memcpy(
        curr_context->Wifis,
        new_context_wifi,
        sizeof(Wifi) * WIFI_CONTEXT_NEEDED
    );
    curr_context->wifi_updated_at = updated_at;

    memset(&curr_context->connected_Wifi, 0, sizeof(curr_context->connected_Wifi));

    if (connected_wifi != NULL && connected_wifi->signal != 0)
    {
        memcpy(
            &curr_context->connected_Wifi,
            connected_wifi,
            sizeof(Wifi)
        );
    }

    mvprintw(LINE_WIFI, 0, "--- WiFi ---");
    clrtoeol();

    int i;
    for (i = 0; i < WIFI_CONTEXT_NEEDED; i++)
    {
        if (new_context_wifi[i].signal == 0)
        {
            break;
        }

        mvprintw(
            LINE_WIFI + 1 + i,
            0,
            "MAC: %s, Signal: %d, SSID: %s",
            new_context_wifi[i].bssid,
            new_context_wifi[i].signal,
            new_context_wifi[i].ssid
        );

        clrtoeol();
    }

    /* 이전엔 있었는데 지금은 사라진 나머지 줄 지우기 (스캔 결과가 줄어든 경우) */
    for (; i < WIFI_CONTEXT_NEEDED; i++)
    {
        move(LINE_WIFI + 1 + i, 0);
        clrtoeol();
    }

    sem_post(shm_sema);
    refresh();
}

/*=========================== PROCESS ===========================*/

void shm_update_process(ProcessContext* new_context_process, time_t updated_at)
{
    sem_wait(shm_sema);

    if (new_context_process->start_index == 0)
    {
        memset(
            &curr_context->process,
            0,
            sizeof(ProcessSharedContext)
        );
    }

    int start = new_context_process->start_index;
    int count = new_context_process->count;

    if (start < 0 || start >= MAX_PROCESS_CONTEXT)
    {
        sem_post(shm_sema);
        return;
    }

    curr_context->process_updated_at = updated_at;

    if (count < 0)
    {
        count = 0;
    }

    if (start + count > MAX_PROCESS_CONTEXT)
    {
        count = MAX_PROCESS_CONTEXT - start;
    }

    if (count > 0)
    {
        memcpy(
            &curr_context->process.list[start],
            new_context_process->list,
            sizeof(ProcessInfo) * count
        );
    }

    if (new_context_process->is_last)
    {
        int total = new_context_process->total_count;

        if (total < 0)
        {
            total = 0;
        }

        if (total > MAX_PROCESS_CONTEXT)
        {
            total = MAX_PROCESS_CONTEXT;
        }

        curr_context->process.count = total;
    }

    mvprintw(
        LINE_PROCESS,
        0,
        "--- Process (%d) ---",
        curr_context->process.count
    );

    clrtoeol();

    for (
        int i = 0;
        i < curr_context->process.count && i < 10;
        i++
    )
    {
        mvprintw(
            LINE_PROCESS + 1 + i,
            0,
            "PID: %d, NAME: %s",
            curr_context->process.list[i].pid,
            curr_context->process.list[i].name
        );

        clrtoeol();
    }

    /* 이전엔 있었는데 지금은 사라진 나머지 줄 지우기 (프로세스 개수가 줄어든 경우) */
    for (int i = curr_context->process.count; i < 10; i++)
    {
        move(LINE_PROCESS + 1 + i, 0);
        clrtoeol();
    }

    sem_post(shm_sema);
    refresh();
}
void shm_update_connected_wifi(Wifi new_context_wifi, time_t updated_at)
{
    /*lock SEMA*/
    sem_wait(shm_sema);
    memcpy(&(curr_context->connected_Wifi),&new_context_wifi,sizeof(Wifi));
    curr_context->connected_wifi_updated_at = updated_at;

    /*잘 옮겨졌나 출력 부분*/
    /*출력*/
    mvprintw(LINE_CONN_WIFI, 0, "--- Connected WiFi ---"); clrtoeol();
    if(curr_context->connected_Wifi.bssid[0] == '\0')
        mvprintw(LINE_CONN_WIFI+1, 0, "  (not connected)");
    else
        mvprintw(LINE_CONN_WIFI+1, 0, "  BSSID: %s, SSID: %s",
            curr_context->connected_Wifi.bssid,
            curr_context->connected_Wifi.ssid);
    clrtoeol();

    sem_post(shm_sema); /*unlock SEMA*/
    refresh();
}

/*=========================== GATEWAY ===========================*/

void shm_update_gateway(Gateway* new_gateway, time_t updated_at)
{
    sem_wait(shm_sema);

    memcpy(
        &curr_context->GW,
        new_gateway,
        sizeof(Gateway)
    );
    curr_context->gateway_updated_at = updated_at;

    mvprintw(
        LINE_GATEWAY,
        0,
        "Gateway MAC: %s, subnet: %s, VPN: %d",
        curr_context->GW.gw_mac,
        curr_context->GW.subnet,
        curr_context->GW.tun0
    );

    clrtoeol();

    sem_post(shm_sema);
    refresh();
}

/*=========================== DEVICE ===========================*/

void shm_update_device(DeviceTable* devices, time_t updated_at)
{
    sem_wait(shm_sema);

    memcpy(
        &curr_context->Devices,
        devices,
        sizeof(DeviceTable)
    );
    curr_context->device_updated_at = updated_at;

    int count = curr_context->Devices.count;

    if (count < 0)
    {
        count = 0;
    }

    if (count > DEVICE_MAX)
    {
        count = DEVICE_MAX;
    }

    mvprintw(
        LINE_DEVICE,
        0,
        "--- Devices (%d) ---",
        count
    );

    clrtoeol();

    for (int i = 0; i < count && i < MAX_DEV_SHOW; i++)
    {
        mvprintw(
            LINE_DEVICE + 1 + i,
            0,
            "[%s] %-30s %-12s %s",
            curr_context->Devices.list[i].subsystem,
            curr_context->Devices.list[i].name,
            curr_context->Devices.list[i].model,
            curr_context->Devices.list[i].serial
        );

        clrtoeol();
    }

    /* 이전엔 있었는데 지금은 사라진 나머지 줄 지우기 (장치가 제거된 경우) */
    for (int i = count; i < MAX_DEV_SHOW; i++)
    {
        move(LINE_DEVICE + 1 + i, 0);
        clrtoeol();
    }

    sem_post(shm_sema);
    refresh();
}

/*=========================== destroy ===========================*/

void aggregator_destroy()
{
    printf("[AGGREGATOR] Ended.\n");
}

/*=========================== main ===========================*/

int main()
{
    /*===================================== init aggregator ======================================*/
    setlocale(LC_ALL,""); //한글 출력 용도

    if (aggregator_init() == 1)
    {
        return 1;
    }

    char* cwd = getcwd(NULL, 0);

    if (cwd == NULL)
    {
        fprintf(stderr, "[MAIN] getcwd failed.\n");
        return 1;
    }

    fprintf(stdout, "CWD: %s\n", cwd);

    free(cwd);

    if (set_socket_env() != 0)
    {
        fprintf(stderr, "[MAIN] set_socket_env failed.\n");
        return 1;
    }

    if (
        bind(
            aggregator_sock_fd,
            (struct sockaddr*)&addr,
            sizeof(addr)
        ) == -1
    )
    {
        perror("bind failed");
        close(aggregator_sock_fd);
        return 1;
    }

    shm_init();

    int fd_epoll = epoll_create1(0);

    if (fd_epoll == -1)
    {
        perror("epoll creation failed");
        return 1;
    }

    struct epoll_event register_event;

    memset(
        &register_event,
        0,
        sizeof(register_event)
    );

    register_event.events = EPOLLIN;
    register_event.data.fd = aggregator_sock_fd;

    if (
        epoll_ctl(
            fd_epoll,
            EPOLL_CTL_ADD,
            aggregator_sock_fd,
            &register_event
        ) == -1
    )
    {
        perror("epoll_ctl failed");
        close(fd_epoll);
        close(aggregator_sock_fd);
        return 1;
    }

    struct epoll_event events[10];

    initscr();
    curs_set(0);

    while (1)
    {
        time_t now = time(NULL);
        struct tm* t = localtime(&now);

        if (t != NULL)
        {
            mvprintw(
                LINE_TIME,
                0,
                "%04d-%02d-%02d %02d:%02d:%02d",
                t->tm_year + 1900,
                t->tm_mon + 1,
                t->tm_mday,
                t->tm_hour,
                t->tm_min,
                t->tm_sec
            );

            clrtoeol();
            refresh();
        }

        int event_count = epoll_wait(
            fd_epoll,
            events,
            10,
            -1
        );

        if (event_count == -1)
        {
            if (errno == EINTR)
            {
                continue;
            }

            endwin();

            fprintf(
                stderr,
                "[EPOLL] epoll_wait failed: %s\n",
                strerror(errno)
            );

            close(fd_epoll);
            close(aggregator_sock_fd);

            return 1;
        }

        for (int i = 0; i < event_count; i++)
        {
            if (events[i].data.fd != aggregator_sock_fd)
            {
                fprintf(
                    stderr,
                    "[EPOLL] unidentified data.\n"
                );

                continue;
            }

            DGRAM_Event recv_data;

            memset(
                &recv_data,
                0,
                sizeof(recv_data)
            );

            ssize_t received = recvfrom(
                aggregator_sock_fd,
                &recv_data,
                sizeof(recv_data),
                0,
                NULL,
                NULL
            );

            if (received == -1)
            {
                continue;
            }

            if (recv_data.type == BT)
            {
                shm_update_bt(recv_data.data.bt, recv_data.timestamp);
            }
            else if (recv_data.type == CONNECTED_BT)
            {
                shm_update_connected_bt(
                    recv_data.data.connected_bt,
                    recv_data.timestamp
                );
            }
            else if (recv_data.type == WIFI)
            {
                shm_update_wifi(
                    recv_data.data.wifi_context.Wifis,
                    &recv_data.data.wifi_context.connected_Wifi,
                    recv_data.timestamp
                );
            }
            else if (recv_data.type == CONNECTED_WIFI)
            {
                shm_update_connected_wifi(
                    recv_data.data.connected_Wifi,
                    recv_data.timestamp
                );
            }
            else if (recv_data.type == PROCESS)
            {
                shm_update_process(
                    &recv_data.data.process,
                    recv_data.timestamp
                );
            }
            else if (recv_data.type == GATEWAY)
            {
                shm_update_gateway(
                    &recv_data.data.GW,
                    recv_data.timestamp
                );
            }
            else if (recv_data.type == DEVICE)
            {
                shm_update_device(
                    &recv_data.data.Devices,
                    recv_data.timestamp
                );
            }
            else
            {
                mvprintw(
                    LINE_PROCESS + 12,
                    0,
                    "[EPOLL] unidentified context type: %d",
                    recv_data.type
                );

                clrtoeol();
                refresh();
            }
        }
    }

    endwin();

    close(fd_epoll);
    close(aggregator_sock_fd);

    aggregator_destroy();

    return 0;
}
