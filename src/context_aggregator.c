#define _DEFAULT_SOURCE

#include "context_aggregator.h"
#include "shm_context.h"
#include "caafs_socket.h"
#include "caafs_struct.h"

#include <locale.h> /*print KR*/

/*=== 화면 줄 배치 (섹션별 시작줄) ===*/
#define LINE_TIME         0
#define LINE_GATEWAY      2
#define LINE_BT           4
#define LINE_WIFI         (LINE_BT + MAX_BT_SHOW + 2)
#define LINE_DEVICE       (LINE_WIFI + WIFI_CONTEXT_NEEDED + 2)
#define LINE_CONN_WIFI    (LINE_DEVICE + MAX_DEV_SHOW + 2)
#define LINE_CONN_BT      (LINE_CONN_WIFI + 2)
#define LINE_PROCESS      (LINE_CONN_BT + MAX_CONNECTED_BT + 2)
#define LINE_ERROR        (LINE_PROCESS + 12)

DIR *POLICY_DIR = NULL;

/*=========================== 기본 초기화 ===========================*/

int aggregator_init(void)
{
    return 0;
}

/*=========================== Socket DGRAM ===========================*/

static int aggregator_sock_fd = -1;
static struct sockaddr_un addr;

static int set_socket_env(void)
{
    unlink(AGGREGATOR_SOCKET);

    fprintf(stdout, "Aggregator's set_socket()\n");
    fprintf(stdout, "Aggregator sock_path: %s\n", AGGREGATOR_SOCKET);

    aggregator_sock_fd = socket(AF_UNIX, SOCK_DGRAM, 0);

    if (aggregator_sock_fd < 0) {
        fprintf(stderr,
                "[SOCKET] socket failed: %s\n",
                strerror(errno));
        return -1;
    }

    memset(&addr, 0, sizeof(addr));

    addr.sun_family = AF_UNIX;

    snprintf(addr.sun_path,
             sizeof(addr.sun_path),
             "%s",
             AGGREGATOR_SOCKET);

    if (bind(aggregator_sock_fd,
             (struct sockaddr *)&addr,
             sizeof(addr)) < 0) {
        fprintf(stderr,
                "[SOCKET] bind failed: %s\n",
                strerror(errno));

        close(aggregator_sock_fd);
        aggregator_sock_fd = -1;

        return -1;
    }

    return 0;
}

/*=========================== Shared Memory ===========================*/

static sem_t *shm_sema = NULL;
static Context *curr_context = NULL;

static int shm_init(void)
{
    fprintf(stdout, "shm settings.\n");

    int fd_shm =
        shm_open(SHM_NAME,
                 O_CREAT | O_RDWR,
                 0600);

    if (fd_shm < 0) {
        fprintf(stderr,
                "[SHM] shm_open failed: %s\n",
                strerror(errno));
        return -1;
    }

    size_t shm_size = sizeof(Context);

    if (ftruncate(fd_shm, (off_t)shm_size) < 0) {
        fprintf(stderr,
                "[SHM] ftruncate failed: %s\n",
                strerror(errno));

        close(fd_shm);
        return -1;
    }

    curr_context =
        mmap(NULL,
             shm_size,
             PROT_READ | PROT_WRITE,
             MAP_SHARED,
             fd_shm,
             0);

    if (curr_context == MAP_FAILED) {
        fprintf(stderr,
                "[SHM] mmap failed: %s\n",
                strerror(errno));

        curr_context = NULL;
        close(fd_shm);

        return -1;
    }

    memset(curr_context, 0, shm_size);

    shm_sema =
        sem_open(SEM_NAME,
                 O_CREAT,
                 0600,
                 1);

    if (shm_sema == SEM_FAILED) {
        fprintf(stderr,
                "[SHM] sem_open failed: %s\n",
                strerror(errno));

        shm_sema = NULL;

        munmap(curr_context, shm_size);
        curr_context = NULL;

        close(fd_shm);
        return -1;
    }

    close(fd_shm);

    fprintf(stdout, "shm settings ended.\n");

    return 0;
}

/*=========================== BT ===========================*/

static void shm_update_bt(BTDevice *new_context_bt,
                          time_t updated_at)
{
    if (new_context_bt == NULL || curr_context == NULL || shm_sema == NULL) {return;}

    sem_wait(shm_sema);

    memcpy(curr_context->bt,
           new_context_bt,
           sizeof(BTDevice) * MAX_BT_DEVICE);

    curr_context->bt_updated_at = updated_at;

    mvprintw(LINE_BT, 0, "===== Bluetooth ====="); clrtoeol();

    int i;
    for (i = 0; i < MAX_BT_SHOW; i++) 
    {
        if (new_context_bt[i].rssi == 0) break;

         mvprintw(LINE_BT + 1 + i,                   
                 0,
                 "MAC: %s, RSSI: %d",
                 curr_context->bt[i].mac,
                 curr_context->bt[i].rssi);

        clrtoeol();                                 
    }

    sem_post(shm_sema);

    for (; i < MAX_BT_SHOW; i++) { move(LINE_BT + 1 + i, 0); clrtoeol(); } // 장치 수가 줄었을 때 이전 행이 화면에 남는 문제 제거


    refresh();
}

static void shm_update_connected_bt(BTDevice *new_connected_bt,
                                    time_t updated_at)
{
    if (new_connected_bt == NULL || curr_context == NULL || shm_sema == NULL) {return;}

    sem_wait(shm_sema);

    memset(curr_context->connected_bt,
           0,
           sizeof(curr_context->connected_bt));

    memcpy(curr_context->connected_bt,
           new_connected_bt,
           sizeof(BTDevice) * MAX_CONNECTED_BT);

    curr_context->connected_bt_updated_at = updated_at;

    mvprintw(LINE_CONN_BT,0,"===== CONNECTED BT =====");
    clrtoeol();

    int i;
    for (i = 0; i < MAX_CONNECTED_BT; i++) 
    {
        if (curr_context->connected_bt[i].mac[0] == '\0') break;
        

        mvprintw(LINE_CONN_BT + 1 + i,                   
                 0,
                 "  %s [%s]",
                 curr_context->connected_bt[i].name,
                 curr_context->connected_bt[i].mac);

        clrtoeol();                                     
    }
    sem_post(shm_sema);

    for (; i < MAX_CONNECTED_BT; i++) 
    {
        move(LINE_CONN_BT + 1 + i, 0);
        clrtoeol();
    }

    sem_post(shm_sema);


    refresh();
}

/*=========================== WIFI ===========================*/

static void shm_update_wifi(Wifi *new_context_wifi,
                            Wifi *connected_wifi,
                            time_t updated_at)
{
    if (new_context_wifi == NULL ||curr_context == NULL ||shm_sema == NULL) return;

    sem_wait(shm_sema);

    memset(curr_context->Wifis,
           0,
           sizeof(curr_context->Wifis));

    memcpy(curr_context->Wifis,
           new_context_wifi,
           sizeof(Wifi) * WIFI_CONTEXT_NEEDED);

    curr_context->wifi_updated_at = updated_at;

    memset(&curr_context->connected_Wifi,
           0,
           sizeof(curr_context->connected_Wifi));

    if (connected_wifi != NULL && connected_wifi->bssid[0] != '\0') 
    {
        memcpy(&curr_context->connected_Wifi,
               connected_wifi,
               sizeof(Wifi));

        /*
         * WIFI 이벤트 안에 포함된 연결 Wi-Fi도 갱신했으므로
         * 동일한 timestamp를 사용한다.
         */
        curr_context->connected_wifi_updated_at = updated_at;
    }

    mvprintw(LINE_WIFI, 0, "===== WiFi ====="); clrtoeol();

    int i;
    for (i = 0; i < WIFI_CONTEXT_NEEDED; i++) 
    {
        if (new_context_wifi[i].signal == 0) 
            break;

        mvprintw(LINE_WIFI+1+i,
                 0,
                 "MAC(BSSID): %s, Signal: %d, SSID: %s",
                 new_context_wifi[i].bssid,
                 new_context_wifi[i].signal,
                 new_context_wifi[i].ssid);
        clrtoeol();
    }

    sem_post(shm_sema);

    for (; i < WIFI_CONTEXT_NEEDED; i++) 
    {
        move(LINE_WIFI + 1 + i, 0);
        clrtoeol();
    }

    refresh();
}

static void shm_update_connected_wifi(Wifi *connected_wifi,
                                      time_t updated_at)
{
    if (connected_wifi == NULL ||curr_context == NULL ||shm_sema == NULL)
        return;

    sem_wait(shm_sema);

    memset(&curr_context->connected_Wifi,
           0,
           sizeof(curr_context->connected_Wifi));

    memcpy(&curr_context->connected_Wifi,
           connected_wifi,
           sizeof(Wifi));

    curr_context->connected_wifi_updated_at = updated_at;

    mvprintw(LINE_CONN_WIFI,
             0,
             "=============== CONNECTED WIFI ===============");

    if (curr_context->connected_Wifi.bssid[0] == '\0') 
    {
        mvprintw(LINE_CONN_WIFI+1,
                 0,
                 "(not connected)");
    } 
    else 
    {
        mvprintw(LINE_CONN_WIFI+1,
                 0,
                 "BSSID: %s, SSID: %s",
                 curr_context->connected_Wifi.bssid,
                 curr_context->connected_Wifi.ssid);
    }

    sem_post(shm_sema);

    clrtoeol();

    refresh();
}

/*=========================== GATEWAY ===========================*/

static void shm_update_gateway(Gateway *gateway,
                               time_t updated_at)
{
    if (gateway == NULL ||
        curr_context == NULL ||
        shm_sema == NULL) {
        return;
    }

    sem_wait(shm_sema);

    memcpy(&curr_context->GW,
           gateway,
           sizeof(Gateway));

    curr_context->gateway_updated_at = updated_at;

    mvprintw(LINE_GATEWAY,
             0,
             "Gateway MAC: %s, subnet: %s, vpn: %d",
             curr_context->GW.gw_mac,
             curr_context->GW.subnet,
             curr_context->GW.tun0);

    sem_post(shm_sema);
    clrtoeol();

    refresh();
}

/*=========================== DEVICE ===========================*/

static void shm_update_device(DeviceTable *devices,
                              time_t updated_at)
{
    if (devices == NULL ||
        curr_context == NULL ||
        shm_sema == NULL) {
        return;
    }

    sem_wait(shm_sema);

    memcpy(&curr_context->Devices,
           devices,
           sizeof(DeviceTable));

    curr_context->device_updated_at = updated_at;

    int print_count = curr_context->Devices.count;

    if (print_count <0) print_count = 0;
    if (print_count > MAX_DEV_SHOW) print_count = MAX_DEV_SHOW;

    mvprintw(LINE_DEVICE,
             0,
             "=============== DEVICE (%d) ===============",
             curr_context->Devices.count);


    for (int i = 0; i < print_count; i++) 
    {
        mvprintw(LINE_DEVICE + 1 + i,               
                 0,
                 "[%s] %-30s %-12s %s",
                 curr_context->Devices.list[i].subsystem,
                 curr_context->Devices.list[i].name,
                 curr_context->Devices.list[i].model,
                 curr_context->Devices.list[i].serial);

        clrtoeol();
    }

    sem_post(shm_sema);

    for (int i = print_count; i < MAX_DEV_SHOW; i++) 
    {
        move(LINE_DEVICE + 1 + i, 0);
        clrtoeol();
    }

    refresh();
}

/*=========================== PROCESS ===========================*/

static void shm_update_process(ProcessContext *new_context_process,
                               time_t updated_at)
{
    if (new_context_process == NULL ||
        curr_context == NULL ||
        shm_sema == NULL) {
        return;
    }

    sem_wait(shm_sema);

    if (new_context_process->start_index == 0) {
        memset(&curr_context->process,
               0,
               sizeof(ProcessSharedContext));
    }

    int start = new_context_process->start_index;
    int count = new_context_process->count;

    if (start < 0 ||
        start >= MAX_PROCESS_CONTEXT) {
        sem_post(shm_sema);
        return;
    }

    if (count < 0) {
        count = 0;
    }

    if (count > PROCESS_BATCH_SIZE) {
        count = PROCESS_BATCH_SIZE;
    }

    if (start + count > MAX_PROCESS_CONTEXT) {
        count = MAX_PROCESS_CONTEXT - start;
    }

    if (count > 0) {
        memcpy(&curr_context->process.list[start],
               new_context_process->list,
               sizeof(ProcessInfo) * count);
    }

    if (new_context_process->is_last) {
        int total = new_context_process->total_count;

        if (total < 0) {
            total = 0;
        }

        if (total > MAX_PROCESS_CONTEXT) {
            total = MAX_PROCESS_CONTEXT;
        }

        curr_context->process.count = total;

        /*
         * 전체 배치 수신이 완료된 시점을
         * 프로세스 문맥의 최종 갱신 시각으로 저장한다.
         */
        curr_context->process_updated_at = updated_at;
    }

    mvprintw(LINE_PROCESS,
             0,
             "===== Process (%d) =====",
             curr_context->process.count);

    clrtoeol();

    int print_count = curr_context->process.count;

    if (print_count > 10) 
    {
        print_count = 10;
    }

    for (int i = 0; i < print_count; i++) 
    {
        mvprintw(LINE_PROCESS + 1 + i,              
                 0,
                 "PID: %d, NAME: %s",
                 curr_context->process.list[i].pid,
                 curr_context->process.list[i].name);

        clrtoeol();                                 
    }

    for (int i = print_count; i < 10; i++) 
    {
        move(LINE_PROCESS + 1 + i, 0);
        clrtoeol();
    }

    sem_post(shm_sema);

    refresh();
}

/*=========================== 종료 처리 ===========================*/

static void aggregator_destroy(void)
{
    if (curr_context != NULL) {
        munmap(curr_context, sizeof(Context));
        curr_context = NULL;
    }

    if (shm_sema != NULL) {
        sem_close(shm_sema);
        shm_sema = NULL;
    }

    if (aggregator_sock_fd >= 0) {
        close(aggregator_sock_fd);
        aggregator_sock_fd = -1;
    }

    unlink(AGGREGATOR_SOCKET);

    printf("[AGGREGATOR] Ended.\n");
}

/*=========================== 이벤트 처리 ===========================*/

static void handle_event(const DGRAM_Event *recv_data)
{
    if (recv_data == NULL) {
        return;
    }

    switch (recv_data->type) {
        case BT:
            shm_update_bt(
                (BTDevice *)recv_data->data.bt,
                recv_data->timestamp
            );
            break;

        case CONNECTED_BT:
            shm_update_connected_bt(
                (BTDevice *)recv_data->data.connected_bt,
                recv_data->timestamp
            );
            break;

        case WIFI:
            shm_update_wifi(
                (Wifi *)recv_data->data.wifi_context.Wifis,
                (Wifi *)&recv_data->data.wifi_context.connected_Wifi,
                recv_data->timestamp
            );
            break;

        case CONNECTED_WIFI:
            shm_update_connected_wifi(
                (Wifi *)&recv_data->data.connected_Wifi,
                recv_data->timestamp
            );
            break;

        case GATEWAY:
            shm_update_gateway(
                (Gateway *)&recv_data->data.GW,
                recv_data->timestamp
            );
            break;

        case DEVICE:
            shm_update_device(
                (DeviceTable *)&recv_data->data.Devices,
                recv_data->timestamp
            );
            break;

        case PROCESS:
            shm_update_process(
                (ProcessContext *)&recv_data->data.process,
                recv_data->timestamp
            );
            break;

        default:
            mvprintw(LINE_ERROR,
                     0,
                     "[EPOLL] unidentified data type: %d",
                     recv_data->type);
            clrtoeol();
            refresh();
            break;
    }
}

/*=========================== main ===========================*/

int main(void)
{
    setlocale(LC_ALL,"");

    if (aggregator_init() != 0) {
        return 1;
    }

    char *cwd = getcwd(NULL, 0);

    if (cwd == NULL) {
        fprintf(stderr,
                "[MAIN] getcwd failed: %s\n",
                strerror(errno));
        return 1;
    }

    fprintf(stdout,
            "CWD: %s\n",
            cwd);

    free(cwd);

    if (set_socket_env() != 0) {
        fprintf(stderr,
                "[MAIN] set_socket_env failed.\n");
        return 1;
    }

    if (shm_init() != 0) {
        fprintf(stderr,
                "[MAIN] shm_init failed.\n");

        aggregator_destroy();
        return 1;
    }

    int fd_epoll = epoll_create1(0);

    if (fd_epoll < 0) {
        fprintf(stderr,
                "[MAIN] epoll creation failed: %s\n",
                strerror(errno));

        aggregator_destroy();
        return 1;
    }

    struct epoll_event register_event;
    memset(&register_event, 0, sizeof(register_event));

    register_event.events = EPOLLIN;
    register_event.data.fd = aggregator_sock_fd;

    if (epoll_ctl(fd_epoll,
                  EPOLL_CTL_ADD,
                  aggregator_sock_fd,
                  &register_event) < 0) {
        fprintf(stderr,
                "[MAIN] epoll_ctl failed: %s\n",
                strerror(errno));

        close(fd_epoll);
        aggregator_destroy();
        return 1;
    }

    struct epoll_event events[10];

    initscr();
    noecho();
    curs_set(0);

    int ticks = 0;

    while (1) {
        if (ticks % 5 == 0) {
            time_t now = time(NULL);
            struct tm *local_time = NULL;

            if (now != (time_t)-1) {
                local_time = localtime(&now);
            }

            if (local_time != NULL) {
                mvprintw(LINE_TIME,
                         0,
                         "%04d-%02d-%02d %02d:%02d:%02d",
                         local_time->tm_year + 1900,
                         local_time->tm_mon + 1,
                         local_time->tm_mday,
                         local_time->tm_hour,
                         local_time->tm_min,
                         local_time->tm_sec);
            } else {
                mvprintw(LINE_TIME,
                         0,
                         "TIME ERROR");
            }
            clrtoeol();
        }

        ticks++;

        if (ticks > 2000000000) {
            ticks = 0;
        }

        refresh();

        int event_count =
            epoll_wait(fd_epoll,
                       events,
                       10,
                       -1);

        if (event_count < 0) {
            if (errno == EINTR) {
                continue;
            }

            endwin();

            fprintf(stderr,
                    "[EPOLL] epoll_wait failed: %s\n",
                    strerror(errno));

            close(fd_epoll);
            aggregator_destroy();

            return 1;
        }

        for (int i = 0; i < event_count; i++) {
            if (events[i].data.fd != aggregator_sock_fd) {
                continue;
            }

            DGRAM_Event recv_data;
            memset(&recv_data, 0, sizeof(recv_data));

            ssize_t received =
                recvfrom(aggregator_sock_fd,
                         &recv_data,
                         sizeof(recv_data),
                         0,
                         NULL,
                         NULL);

            if (received < 0) 
            {
                mvprintw(LINE_ERROR, 0,
                         "[SOCKET] recvfrom failed: %s", strerror(errno));
                clrtoeol();
                refresh();
                continue;
            }

            if (received != (ssize_t)sizeof(DGRAM_Event)) 
            {
                mvprintw(LINE_ERROR, 0,
                         "[SOCKET] invalid size: %zd, expected: %zu",
                         received, sizeof(DGRAM_Event));
                clrtoeol();
                refresh();
                continue;
            }

            /*
             * 이전 감지기와 호환할 필요가 있다면 timestamp가 0일 수 있다.
             * 이 경우 Aggregator 수신 시각으로 대체한다.
             */
            if (recv_data.timestamp == 0) 
            {
                recv_data.timestamp = time(NULL);
            }

            handle_event(&recv_data);
        }
    }

    endwin();

    close(fd_epoll);

    aggregator_destroy();

    return 0;
}
