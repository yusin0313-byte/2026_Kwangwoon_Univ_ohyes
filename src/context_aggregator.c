#define _DEFAULT_SOURCE

#include <stdarg.h>   /* tui_line() 의 가변 인자 */
#include <locale.h>   /* setlocale — 한글 BT 이름·SSID 를 TUI 에 그리기 위해 */

#include "context_aggregator.h"
#include "shm_context.h"
#include "caafs_socket.h"
#include "caafs_struct.h"
#include "tail_latency_trace.h"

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
    /* 지난 실행이 남긴 소켓 파일을 지운다.
       /tmp 는 sticky 라 다른 계정이 만들어 둔 파일은 못 지운다 — 그 경우 아래 bind 가
       "Address already in use" 로만 실패해 원인이 안 보이므로 여기서 먼저 알린다. */
    if (unlink(AGGREGATOR_SOCKET) == -1 && errno != ENOENT) {
        fprintf(stderr,
                "[SOCKET] cannot remove %s: %s\n"
                "         another account may have created it. check: ls -l %s\n",
                AGGREGATOR_SOCKET,
                strerror(errno),
                AGGREGATOR_SOCKET);
    }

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

    /* 소켓 파일 권한은 bind 시점의 umask 를 따른다(unix(7)).
       077 로 두면 srwx------ — 같은 계정과 root(sudo 로 뜨는 wifi_detector)만 보낼 수 있다.
       bind 뒤 chmod 하면 그 사이에 틈이 생기므로 umask 로 처음부터 좁혀 만든다. */
    mode_t old_umask = umask(077);
    int bind_result = bind(aggregator_sock_fd,
                           (struct sockaddr *)&addr,
                           sizeof(addr));
    umask(old_umask);

    if (bind_result < 0) {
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

/* event loop은 단일 thread라 수신 DGRAM 1건의 trace state를 다음 shm write까지 보관해도 안전하다. */
static TailTraceState pending_trace_state;
static uint64_t trace_generation = 0;
static int pending_trace_active = 0;

static void trace_event_received(const DGRAM_Event *event, uint64_t received_ns)
{
    if (!tail_trace_enabled() || event == NULL) {
        pending_trace_active = 0;
        return;
    }

    memset(&pending_trace_state, 0, sizeof(pending_trace_state));
    pending_trace_state.event_id = event->event_id != 0
        ? event->event_id : tail_trace_next_event_id();
    pending_trace_state.detector_event_monotonic_ns = event->detector_event_monotonic_ns;
    pending_trace_state.detector_dgram_monotonic_ns = event->detector_dgram_monotonic_ns;
    pending_trace_state.aggregator_receive_monotonic_ns = received_ns;
    pending_trace_state.detector_type = (uint32_t)event->type;
    pending_trace_active = 1;
    tail_trace_emit("aggregator_event_received", &pending_trace_state, NULL,
                    -1, "received", 0, "");
}

static void trace_shm_write_start(void)
{
    if (!pending_trace_active) {
        return;
    }

    pending_trace_state.generation = ++trace_generation;
    pending_trace_state.shm_write_start_monotonic_ns = tail_trace_monotonic_ns();
    tail_trace_emit("shared_memory_write_start", &pending_trace_state, NULL,
                    -1, "started", 0, "");
}

static void trace_shm_write_end(void)
{
    if (!pending_trace_active) {
        return;
    }

    pending_trace_state.shm_write_end_monotonic_ns = tail_trace_monotonic_ns();
    tail_trace_publish_shared(&pending_trace_state);
    tail_trace_emit("shared_memory_write_end", &pending_trace_state, NULL,
                    -1, "written", 0, "");
    pending_trace_active = 0;
}

static int shm_init(void)
{
    fprintf(stdout, "shm settings.\n");

    /* 이름이 이미 있으면 먼저 지운다. 누가 만들었든 그 객체를 이어 쓰지 않기 위해서다.
       /dev/shm 도 sticky 라 다른 계정이 만든 것은 못 지운다 — 그러면 시작하지 않는다. */
    if (shm_unlink(SHM_NAME) == -1 && errno != ENOENT) {
        fprintf(stderr,
                "[SHM] cannot remove %s: %s\n"
                "      another account may own it. check: ls -l /dev/shm%s\n",
                SHM_NAME,
                strerror(errno),
                SHM_NAME);
        return -1;
    }

    /* O_EXCL — 지운 직후 다른 프로세스가 같은 이름을 만들었으면 EEXIST 로 실패한다.
       O_EXCL 이 없으면 이미 있는 객체를 그대로 열고, 권한 인자 0600 은 무시된다. */
    int fd_shm =
        shm_open(SHM_NAME,
                 O_CREAT | O_EXCL | O_RDWR,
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

    /* 이전 실행이 세마포어를 쥔 채 죽었으면 값 0 인 채 남아 있다. 먼저 지워 항상 새로 만든다.
       다른 계정이 만든 것이라 못 지우면 시작하지 않는다 — 이어 쓰면 그 계정이 세마포어를 쥔다.
       이미 떠 있는 FUSE 데몬은 옛 세마포어·공유 메모리 객체를 계속 쥐므로 같이 다시 띄워야 한다. */
    if (sem_unlink(SEM_NAME) == -1 && errno != ENOENT) {
        fprintf(stderr,
                "[SHM] cannot remove semaphore %s: %s\n"
                "      another account may own it. check: ls -l /dev/shm/sem.%s\n",
                SEM_NAME,
                strerror(errno),
                SEM_NAME + 1);

        munmap(curr_context, shm_size);
        curr_context = NULL;

        close(fd_shm);
        return -1;
    }

    /* O_EXCL — glibc sem_open 은 O_EXCL 이 없으면 이미 있는 파일을 그대로 연다. */
    shm_sema =
        sem_open(SEM_NAME,
                 O_CREAT | O_EXCL,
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

/*=========================== TUI ===========================*/

/* 구역마다 행 번호를 상수로 박으면 목록 길이(BT 20·WiFi 16 등) 때문에 구역끼리
   같은 행을 덮는다. 그래서 갱신 때마다 erase 후 위에서부터 차례로 다시 그린다.
   erase 는 curses 버퍼만 비우고 refresh 가 바뀐 글자만 보내 깜박이지 않는다. */
static int tui_row = 0;      /* 다음에 그릴 행 */
static int tui_hidden = 0;   /* 높이가 모자라 못 그린 행 수 */

/* 한 줄 출력 — 폭을 넘으면 잘라 다음 행으로 넘치지 않게 하고,
   높이를 넘으면 그리지 않고 센다(맨 아래 줄은 잘림 안내용으로 비워 둔다) */
static void tui_line(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    if (tui_row >= LINES - 1) {
        tui_hidden++;
        tui_row++;
        return;
    }
    mvaddnstr(tui_row, 0, buf, COLS > 1 ? COLS - 1 : 1);
    tui_row++;
}

/* 공유 메모리 현재 값으로 화면 전체를 다시 그린다.
   수집기가 유일한 writer·단일 스레드라 자기 값을 읽는 데 세마포어가 필요 없다 */
static void draw_screen(void)
{
    if (curr_context == NULL) return;

    erase();
    tui_row = 0;
    tui_hidden = 0;

    time_t now = time(NULL);
    struct tm *lt = (now != (time_t)-1) ? localtime(&now) : NULL;
    if (lt != NULL)
        tui_line("%04d-%02d-%02d %02d:%02d:%02d", lt->tm_year + 1900, lt->tm_mon + 1,
                 lt->tm_mday, lt->tm_hour, lt->tm_min, lt->tm_sec);
    else
        tui_line("TIME ERROR");

    /* 목록형 필드는 "빈 항목이 목록 끝" 계약을 따른다 */
    int n = 0;
    while (n < MAX_BT_DEVICE && curr_context->bt[n].rssi != 0) n++;
    tui_line("=============== BT (%d) ===============", n);
    for (int i = 0; i < n; i++)
        /* 이름은 BlueZ Alias/Name 값. 광고에 이름이 없는 장치는 비어 있어 "-" 로 표시 */
        tui_line("MAC: %s, RSSI: %d, NAME: %s", curr_context->bt[i].mac, curr_context->bt[i].rssi,
                 curr_context->bt[i].name[0] ? curr_context->bt[i].name : "-");
    if (n == 0) tui_line("(none)");

    n = 0;
    while (n < MAX_CONNECTED_BT && curr_context->connected_bt[n].mac[0] != '\0') n++;
    tui_line("=============== CONNECTED BT (%d) ===============", n);
    for (int i = 0; i < n; i++)
        tui_line("MAC: %s, NAME: %s", curr_context->connected_bt[i].mac,
                 curr_context->connected_bt[i].name);
    if (n == 0) tui_line("(none)");

    n = 0;
    while (n < WIFI_CONTEXT_NEEDED && curr_context->Wifis[n].signal != 0) n++;
    tui_line("=============== WIFI (%d) ===============", n);
    for (int i = 0; i < n; i++)
        tui_line("MAC(BSSID): %s, Signal: %d, SSID: %s", curr_context->Wifis[i].bssid,
                 curr_context->Wifis[i].signal, curr_context->Wifis[i].ssid);
    if (n == 0) tui_line("(none)");

    tui_line("=============== CONNECTED WIFI ===============");
    if (curr_context->connected_Wifi.bssid[0] == '\0')
        tui_line("(not connected)");
    else
        tui_line("BSSID: %s, SSID: %s", curr_context->connected_Wifi.bssid,
                 curr_context->connected_Wifi.ssid);

    tui_line("=============== GATEWAY ===============");
    tui_line("Gateway MAC: %s, subnet: %s, vpn: %d", curr_context->GW.gw_mac,
             curr_context->GW.subnet, curr_context->GW.tun0);

    n = curr_context->Devices.count;
    if (n < 0) n = 0;
    if (n > MAX_DEV_SHOW) n = MAX_DEV_SHOW;
    tui_line("=============== DEVICE (%d) ===============", curr_context->Devices.count);
    for (int i = 0; i < n; i++)
        tui_line("[%s] %s | %s | %s", curr_context->Devices.list[i].subsystem,
                 curr_context->Devices.list[i].name, curr_context->Devices.list[i].model,
                 curr_context->Devices.list[i].serial);
    if (n == 0) tui_line("(none)");

    n = curr_context->process.count;
    tui_line("=============== PROCESS (%d) ===============", n);
    if (n > 10) n = 10;              /* 화면에는 앞 10개만 */
    for (int i = 0; i < n; i++)
        tui_line("PID: %d, NAME: %s", curr_context->process.list[i].pid,
                 curr_context->process.list[i].name);

    /* 잘린 게 있으면 맨 아래 줄에 알린다 */
    if (tui_hidden > 0 && LINES > 0)
        mvprintw(LINES - 1, 0, "... %d lines hidden (need %d rows, have %d)",
                 tui_hidden, tui_row, LINES);

    refresh();
}

/*=========================== BT ===========================*/

static void shm_update_bt(BTDevice *new_context_bt,
                          time_t updated_at)
{
    if (new_context_bt == NULL || curr_context == NULL || shm_sema == NULL) {return;}

    sem_wait(shm_sema);
    trace_shm_write_start();

    memcpy(curr_context->bt,
           new_context_bt,
           sizeof(BTDevice) * MAX_BT_DEVICE);

    curr_context->bt_updated_at = updated_at;

    trace_shm_write_end();
    sem_post(shm_sema);
    draw_screen();   /* 화면은 세마포어 밖에서 전체를 다시 그린다 */
}

static void shm_update_connected_bt(BTDevice *new_connected_bt,
                                    time_t updated_at)
{
    if (new_connected_bt == NULL || curr_context == NULL || shm_sema == NULL) {return;}

    sem_wait(shm_sema);
    trace_shm_write_start();

    memset(curr_context->connected_bt,
           0,
           sizeof(curr_context->connected_bt));

    memcpy(curr_context->connected_bt,
           new_connected_bt,
           sizeof(BTDevice) * MAX_CONNECTED_BT);

    curr_context->connected_bt_updated_at = updated_at;

    trace_shm_write_end();
    sem_post(shm_sema);
    draw_screen();
}

/*=========================== WIFI ===========================*/

static void shm_update_wifi(Wifi *new_context_wifi,
                            Wifi *connected_wifi,
                            time_t updated_at)
{
    if (new_context_wifi == NULL ||curr_context == NULL ||shm_sema == NULL) return;

    sem_wait(shm_sema);
    trace_shm_write_start();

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

    trace_shm_write_end();
    sem_post(shm_sema);
    draw_screen();
}

static void shm_update_connected_wifi(Wifi *connected_wifi,
                                      time_t updated_at)
{
    if (connected_wifi == NULL ||curr_context == NULL ||shm_sema == NULL)
        return;

    sem_wait(shm_sema);
    trace_shm_write_start();

    memset(&curr_context->connected_Wifi,
           0,
           sizeof(curr_context->connected_Wifi));

    memcpy(&curr_context->connected_Wifi,
           connected_wifi,
           sizeof(Wifi));

    curr_context->connected_wifi_updated_at = updated_at;

    trace_shm_write_end();
    sem_post(shm_sema);
    draw_screen();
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
    trace_shm_write_start();

    memcpy(&curr_context->GW,
           gateway,
           sizeof(Gateway));

    curr_context->gateway_updated_at = updated_at;

    trace_shm_write_end();
    sem_post(shm_sema);
    draw_screen();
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
    trace_shm_write_start();

    memcpy(&curr_context->Devices,
           devices,
           sizeof(DeviceTable));

    curr_context->device_updated_at = updated_at;

    trace_shm_write_end();
    sem_post(shm_sema);
    draw_screen();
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
    trace_shm_write_start();

    if (new_context_process->start_index == 0) {
        memset(&curr_context->process,
               0,
               sizeof(ProcessSharedContext));
    }

    int start = new_context_process->start_index;
    int count = new_context_process->count;

    if (start < 0 ||
        start >= MAX_PROCESS_CONTEXT) {
        trace_shm_write_end();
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

    trace_shm_write_end();
    sem_post(shm_sema);
    draw_screen();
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

    /* trace shm은 Context ABI와 독립적이며 aggregator가 만든 경우에만 정리한다. */
    tail_trace_unlink_shared();
    tail_trace_close();

    printf("[AGGREGATOR] Ended.\n");
}

/*=========================== 이벤트 처리 ===========================*/

static void handle_event(const DGRAM_Event *recv_data, uint64_t received_ns)
{
    if (recv_data == NULL) {
        return;
    }

    trace_event_received(recv_data, received_ns);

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
            fprintf(stderr,
                    "[EPOLL] unidentified data type: %d\n",
                    recv_data->type);
            break;
    }
}

/*=========================== main ===========================*/

int main(void)
{
    tail_trace_init("aggregator");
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

    if (tail_trace_open_shared_writer() != 0 && tail_trace_enabled()) {
        fprintf(stderr, "[TRACE] trace shared memory initialization failed; trace is incomplete.\n");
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

    setlocale(LC_ALL, "");   /* initscr 전에 — UTF-8 로케일이어야 ncursesw 가 한글을 그린다 */
    initscr();
    noecho();
    curs_set(0);
    draw_screen();   /* 시작하자마자 모든 구역 제목이 보이게 */

    int ticks = 0;

    while (1) {
        if (ticks % 5 == 0) {
            time_t now = time(NULL);
            struct tm *local_time = NULL;

            if (now != (time_t)-1) {
                local_time = localtime(&now);
            }

            if (local_time != NULL) {
                mvprintw(0,
                         0,
                         "%04d-%02d-%02d %02d:%02d:%02d",
                         local_time->tm_year + 1900,
                         local_time->tm_mon + 1,
                         local_time->tm_mday,
                         local_time->tm_hour,
                         local_time->tm_min,
                         local_time->tm_sec);
            } else {
                mvprintw(0,
                         0,
                         "TIME ERROR");
            }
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
                fprintf(stderr,
                        "[SOCKET] recvfrom failed: %s\n",
                        strerror(errno));
                continue;
            }

            if (received != (ssize_t)sizeof(DGRAM_Event)) 
            {
                fprintf(stderr,
                        "[SOCKET] invalid size: %zd, expected: %zu\n",
                        received,
                        sizeof(DGRAM_Event));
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

            handle_event(&recv_data, tail_trace_monotonic_ns());
        }
    }

    endwin();

    close(fd_epoll);

    aggregator_destroy();

    return 0;
}
