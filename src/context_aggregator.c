#define _DEFAULT_SOURCE
#include "context_aggregator.h"
#include "shm_context.h"
#include "caafs_socket.h"
#include "caafs_struct.h"

DIR* POLICY_DIR = NULL;

int aggregator_init()
{
    return 0;
}

/*=========================== socket dgram =================================*/

int aggregator_sock_fd = -1;
struct sockaddr_un addr;

int set_socket_env()
{
    unlink(AGGREGATOR_SOCKET);

    fprintf(stdout, "Aggregator's set_socket()\n");
    fprintf(stdout, "Aggregator sock_path: %s\n", AGGREGATOR_SOCKET);

    aggregator_sock_fd = socket(AF_UNIX, SOCK_DGRAM, 0);

    addr.sun_family = AF_UNIX;
    strcpy(addr.sun_path, AGGREGATOR_SOCKET);

    return 0;
}

/*=========================== shared mem =================================*/

static sem_t* shm_sema;
static Context* curr_context;

void shm_init()
{
    fprintf(stdout, "shm settings.\n");

    int fd_shm = shm_open(SHM_NAME, O_CREAT | O_RDWR, 0600);

    size_t shm_size = sizeof(Context);
    ftruncate(fd_shm, shm_size);

    curr_context = mmap(NULL, shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd_shm, 0);
    memset(curr_context, 0, shm_size);

    shm_sema = sem_open(SEM_NAME, O_CREAT, 0600, 1);

    close(fd_shm);

    fprintf(stdout, "shm settings ended.\n");
}

void shm_update_bt(BTDevice* new_context_bt, time_t updated_at)
{
    sem_wait(shm_sema);

    memcpy(curr_context->bt, new_context_bt, sizeof(BTDevice) * MAX_BT_DEVICE);
    curr_context->bt_updated_at = updated_at;

    mvprintw(1, 0, "~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~");

    for (size_t i = 0; i < MAX_BT_DEVICE; i++)
    {
        if (new_context_bt[i].rssi == 0) break;

        mvprintw(2 + i, 0,
            "MAC: %s, RSSI: %d",
            curr_context->bt[i].mac,
            curr_context->bt[i].rssi);
    }

    mvprintw(2 + MAX_BT_DEVICE, 0, "~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~");

    sem_post(shm_sema);
    refresh();
}

void shm_update_connected_bt(BTDevice* new_connected_bt, time_t updated_at)
{
    sem_wait(shm_sema);

    memset(curr_context->connected_bt, 0, sizeof(curr_context->connected_bt));
    memcpy(curr_context->connected_bt, new_connected_bt, sizeof(BTDevice) * MAX_CONNECTED_BT);
    curr_context->connected_bt_updated_at = updated_at;

    mvprintw(2 + MAX_BT_DEVICE, 0, "=============== CONNECTED BT ===============");
    for (int i = 0; i < MAX_CONNECTED_BT; i++)
    {
        if (curr_context->connected_bt[i].mac[0] == '\0') break;
        mvprintw(3 + MAX_BT_DEVICE + i, 0,
                 "MAC: %s, NAME: %s",
                 curr_context->connected_bt[i].mac,
                 curr_context->connected_bt[i].name);
    }

    sem_post(shm_sema);
    refresh();
}

void shm_update_wifi(Wifi* new_context_wifi, Wifi* connected_wifi, time_t updated_at)
{
    sem_wait(shm_sema);

    memset(curr_context->Wifis, 0, sizeof(curr_context->Wifis));
    memcpy(curr_context->Wifis, new_context_wifi, sizeof(Wifi) * WIFI_CONTEXT_NEEDED);
    curr_context->wifi_updated_at = updated_at;
    memset(&curr_context->connected_Wifi, 0, sizeof(curr_context->connected_Wifi));
    if (connected_wifi != NULL && connected_wifi->signal != 0)
    {
        memcpy(&curr_context->connected_Wifi, connected_wifi, sizeof(Wifi));
    }

    for (size_t i = 0; i < WIFI_CONTEXT_NEEDED; i++)
    {
        if (new_context_wifi[i].signal == 0) break;

        mvprintw(3 + MAX_BT_DEVICE + i, 0,
            "MAC(BSSID): %s, Signal: %d, SSID: %s",
            new_context_wifi[i].bssid,
            new_context_wifi[i].signal,
            new_context_wifi[i].ssid);
    }

    mvprintw(3 + MAX_BT_DEVICE * 2, 0, "~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~");

    sem_post(shm_sema);
    refresh();
}

void shm_update_connected_wifi(Wifi* connected_wifi, time_t updated_at)
{
    sem_wait(shm_sema);

    memset(&curr_context->connected_Wifi, 0, sizeof(curr_context->connected_Wifi));
    if (connected_wifi != NULL)
    {
        memcpy(&curr_context->connected_Wifi, connected_wifi, sizeof(Wifi));
    }
    curr_context->connected_wifi_updated_at = updated_at;

    mvprintw(3 + MAX_BT_DEVICE * 2 + 1, 0, "=============== CONNECTED WIFI ===============");
    if (curr_context->connected_Wifi.bssid[0] == '\0')
    {
        mvprintw(3 + MAX_BT_DEVICE * 2 + 2, 0, "(not connected)");
    }
    else
    {
        mvprintw(3 + MAX_BT_DEVICE * 2 + 2, 0,
                 "BSSID: %s, SSID: %s",
                 curr_context->connected_Wifi.bssid,
                 curr_context->connected_Wifi.ssid);
    }

    sem_post(shm_sema);
    refresh();
}

void shm_update_gateway(Gateway* gateway, time_t updated_at)
{
    sem_wait(shm_sema);

    memcpy(&curr_context->GW, gateway, sizeof(Gateway));
    curr_context->gateway_updated_at = updated_at;
    mvprintw(3 + MAX_BT_DEVICE * 2 + 4, 0,
             "Gateway MAC: %s, subnet: %s, vpn: %d",
             curr_context->GW.gw_mac,
             curr_context->GW.subnet,
             curr_context->GW.tun0);

    sem_post(shm_sema);
    refresh();
}

void shm_update_device(DeviceTable* devices, time_t updated_at)
{
    sem_wait(shm_sema);

    memcpy(&curr_context->Devices, devices, sizeof(DeviceTable));
    curr_context->device_updated_at = updated_at;
    mvprintw(3 + MAX_BT_DEVICE * 2 + 6, 0,
             "=============== DEVICE (%d) ===============",
             curr_context->Devices.count);

    for (int i = 0; i < curr_context->Devices.count && i < MAX_DEV_SHOW; i++)
    {
        mvprintw(3 + MAX_BT_DEVICE * 2 + 7 + i, 0,
                 "[%s] %s | %s | %s",
                 curr_context->Devices.list[i].subsystem,
                 curr_context->Devices.list[i].name,
                 curr_context->Devices.list[i].model,
                 curr_context->Devices.list[i].serial);
    }

    sem_post(shm_sema);
    refresh();
}

void shm_update_process(ProcessContext* new_context_process, time_t updated_at)
{
    sem_wait(shm_sema);

    if (new_context_process->start_index == 0)
    {
        memset(&curr_context->process,
               0,
               sizeof(ProcessSharedContext));
    }

    int start = new_context_process->start_index;
    int count = new_context_process->count;

    if (start < 0 || start >= MAX_PROCESS_CONTEXT)
    {
        sem_post(shm_sema);
        return;
    }

    curr_context->process_updated_at = updated_at;

    if (start + count > MAX_PROCESS_CONTEXT)
    {
        count = MAX_PROCESS_CONTEXT - start;
    }

    if (count > 0)
    {
        memcpy(&curr_context->process.list[start],
               new_context_process->list,
               sizeof(ProcessInfo) * count);
    }

    if (new_context_process->is_last)
    {
        int total = new_context_process->total_count;

        if (total > MAX_PROCESS_CONTEXT)
        {
            total = MAX_PROCESS_CONTEXT;
        }

        curr_context->process.count = total;
    }

    mvprintw(3 + MAX_BT_DEVICE * 2 + 1, 0,
             "=============== PROCESS ===============");

    mvprintw(3 + MAX_BT_DEVICE * 2 + 2, 0,
             "Total Process: %d",
             curr_context->process.count);

    for (int i = 0; i < curr_context->process.count && i < 10; i++)
    {
        mvprintw(3 + MAX_BT_DEVICE * 2 + 3 + i, 0,
                 "PID: %d, NAME: %s",
                 curr_context->process.list[i].pid,
                 curr_context->process.list[i].name);
    }

    mvprintw(3 + MAX_BT_DEVICE * 2 + 14, 0,
             "~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~");

    sem_post(shm_sema);
    refresh();
}

/*end of the context_aggregator*/
void aggregator_destroy()
{
    printf("[AGGREGATOR] Ended.\n");
    return;
}

/*=========================================== main =================================================*/

int main()
{
    if (aggregator_init() == 1) return 1;

    char* cwd = getcwd(NULL, 0);
    fprintf(stdout, "CWD: %s\n", cwd);

    if (cwd == NULL)
    {
        fprintf(stderr, "[MAIN] getcwd failed.\n");
        return 1;
    }

    free(cwd);

    if (set_socket_env() != 0)
    {
        fprintf(stderr, "[MAIN] set_socket_env failed.\n");
        return 1;
    }

    bind(aggregator_sock_fd, (struct sockaddr*)&addr, sizeof(addr));

    shm_init();

    int fd_epoll = epoll_create(1024);

    if (fd_epoll == -1)
    {
        printf("[MAIN] epoll creation Failed.\n");
        return 1;
    }

    struct epoll_event register_events[10];
    register_events[0].events = EPOLLIN;
    register_events[0].data.fd = aggregator_sock_fd;

    epoll_ctl(fd_epoll, EPOLL_CTL_ADD, aggregator_sock_fd, &register_events[0]);

    struct epoll_event events[10];

    initscr();

    int ticks = 0;

    while (1)
    {
        int event_cnt = 0;

        if (ticks % 5 == 0)
        {
            time_t now = time(NULL);
            struct tm* t = localtime(&now);

            mvprintw(0, 0,
                "%04d-%02d-%02d %02d:%02d:%02d",
                t->tm_year + 1900,
                t->tm_mon + 1,
                t->tm_mday,
                t->tm_hour,
                t->tm_min,
                t->tm_sec);

            if (ticks > 2000000000) ticks = 0;
        }

        ticks++;
        refresh();

        event_cnt = epoll_wait(fd_epoll, events, 10, -1);

        if (event_cnt == -1)
        {
            fprintf(stderr, "[EPOLL] epoll_wait failed.\n");
            return 1;
        }

        for (size_t i = 0; i < event_cnt; i++)
        {
            if (events[i].data.fd == aggregator_sock_fd)
            {
                DGRAM_Event recv_data;

                recvfrom(aggregator_sock_fd,
                    &recv_data,
                    sizeof(DGRAM_Event),
                    0,
                    NULL,
                    NULL);

                if (recv_data.type == BT)
                {
                    shm_update_bt(recv_data.data.bt, recv_data.timestamp);
                }
                else if (recv_data.type == CONNECTED_BT)
                {
                    shm_update_connected_bt(recv_data.data.connected_bt, recv_data.timestamp);
                }
                else if (recv_data.type == WIFI)
                {
                    shm_update_wifi(recv_data.data.wifi_context.Wifis,
                                    &recv_data.data.wifi_context.connected_Wifi,
                                    recv_data.timestamp);
                }
                else if (recv_data.type == CONNECTED_WIFI)
                {
                    shm_update_connected_wifi(&recv_data.data.connected_Wifi, recv_data.timestamp);
                }
                else if (recv_data.type == GATEWAY)
                {
                    shm_update_gateway(&recv_data.data.GW, recv_data.timestamp);
                }
                else if (recv_data.type == DEVICE)
                {
                    shm_update_device(&recv_data.data.Devices, recv_data.timestamp);
                }
                else if (recv_data.type == PROCESS)
                {
                    shm_update_process(&recv_data.data.process, recv_data.timestamp);
                }
            }
            else
            {
                fprintf(stderr, "[EPOLL] unidentified data.\n");
            }
        }
    }

    endwin();
    close(aggregator_sock_fd);
    aggregator_destroy();

    return 0;
}
