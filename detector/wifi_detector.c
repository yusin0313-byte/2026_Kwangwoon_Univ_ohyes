#define _POSIX_C_SOURCE 199309L /* POSIX.1b 타이머 관련 표준 활성화 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <time.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/timerfd.h>

#include <ncurses.h>

#include "caafs_socket.h"
#include "caafs_struct.h"
#include "tail_latency_trace.h"

/*
 * 화면 배치(행 번호). 주변 WiFi 목록이 2행부터 최대 WIFI_CONTEXT_NEEDED 줄을
 * 쓰고 바로 아래 구분선이 오므로, 그 뒤 행들은 목록 길이 기준으로 계산한다.
 *   0행            : 시각·동작 표시
 *   1 ~ N+2행      : [WIFI] 목록과 위아래 구분선
 *   N+4, N+5행     : 연결된 WiFi
 *   N+7행          : 스캔 실패 표시
 */
#define TUI_WIFI_LIST_ROW 2
#define TUI_CONNECTED_ROW (WIFI_CONTEXT_NEEDED + 4)
#define TUI_SCAN_FAIL_ROW (WIFI_CONTEXT_NEEDED + 7)

/* 스캔 주기(초). 30 → 15 — 방을 나간 뒤 판정이 바뀌기까지의 시간을 줄인다.
 * 스캔 한 번에 sleep(5) 가 들어가므로 여유가 있다. 신선도 임계(90초)와는 무관.
 * 스캔 중 몇 초는 연결된 WiFi 처리량이 잠깐 떨어질 수 있다 — 문제가 되면 30 으로 되돌린다 */
#define WIFI_SCAN_INTERVAL_SEC 15

/*============================ socket =============================*/

/* Aggregator에 데이터를 전송하기 위한 소켓 */
static int aggregator_sock_fd = -1;
static struct sockaddr_un addr;

static int set_socket(void)
{
    fprintf(stdout, "WIFI detector's set_socket()\n");
    fprintf(stdout, "WIFI sock_path: %s\n", AGGREGATOR_SOCKET);

    aggregator_sock_fd = socket(AF_UNIX, SOCK_DGRAM, 0);

    if (aggregator_sock_fd < 0) {
        fprintf(stderr, "socket failed: %s\n", strerror(errno));
        return -1;
    }

    memset(&addr, 0, sizeof(addr));

    addr.sun_family = AF_UNIX;

    snprintf(addr.sun_path,
             sizeof(addr.sun_path),
             "%s",
             AGGREGATOR_SOCKET);

    return 0;
}

/*============================ WIFI =============================*/

/*
 * 세기 내림차순으로 정렬된 목록에서 WIFI_SIGNAL_FLOOR 이상인 앞부분 개수.
 * 정렬돼 있으므로 "뒤를 자르는 것" 이고, 그래서 "빈 항목이 목록 끝" 계약이 유지된다.
 */
static int count_above_floor(const Wifi *wifis, int count)
{
    int n = 0;
    while (n < count && wifis[n].signal >= WIFI_SIGNAL_FLOOR) {
        n++;
    }
    return n;
}

/*
 * wpa_supplicant 가 사라진 AP 를 "스캔 1번 안 보이면" 바로 지우게 한다(기본 2번).
 * 기본값이면 방을 나간 뒤에도 옛 AP 가 스캔 두 번 동안 목록에 남는다.
 * 매 주기 다시 거는 이유 — wpa_supplicant 가 재시작되면 설정이 기본값으로 돌아간다.
 * 연결 중인 AP 는 wpa_supplicant 가 만료시키지 않으므로 연결은 끊기지 않는다.
 * 반환: 1 = OK, 0 = 실패(판정이 느려질 뿐 계속 돈다)
 */
static int set_bss_expiration(void)
{
    FILE *fp = popen("wpa_cli set bss_expiration_scan_count 1 2>/dev/null", "r");
    if (fp == NULL) {
        return 0;
    }

    char line[128] = {0};
    int ok = 0;
    /* 출력은 "Selected interface ..." 다음 줄에 OK/FAIL 이 온다 */
    while (fgets(line, sizeof(line), fp) != NULL) {
        if (strncmp(line, "OK", 2) == 0) {
            ok = 1;
        }
    }
    pclose(fp);
    return ok;
}

/* 신호 세기를 내림차순으로 정렬하기 위한 비교 함수 */
static int cmp(const void *a, const void *b)
{
    const Wifi *wifi_a = (const Wifi *)a;
    const Wifi *wifi_b = (const Wifi *)b;

    return wifi_b->signal - wifi_a->signal;
}

/*
 * 주변 Wi-Fi를 스캔한다.
 *
 * 반환값:
 *   0 이상: 감지된 Wi-Fi 개수
 *   -1    : 스캔 실패
 */
static int scan_wifi(Wifi *wifis)
{
    /*
     * 이전 스캔에서 남은 데이터를 제거한다.
     * 새 스캔 결과가 이전보다 적을 경우 잔여 데이터가 남는 것을 방지한다.
     */
    memset(wifis, 0, sizeof(Wifi) * WIFI_SCAN_MAX);

    int system_result =
        system("wpa_cli scan > /dev/null 2>&1");

    if (system_result == -1) {
        fprintf(stderr, "wpa_cli scan execution failed\n");
        return -1;
    }

    /* Wi-Fi 스캔 완료 대기 */
    sleep(5);

    /*
     * stderr 를 버리는 이유 — curses 로 화면을 그리는 중이기 때문이다.
     * popen 은 자식의 stdout 만 파이프로 가져오고 stderr 는 부모의 것을
     * 그대로 물려주므로, wpa_cli 의 오류 메시지("Failed to connect to
     * non-global ctrl_ifname" 등)가 파이프를 거치지 않고 터미널에 직접
     * 찍혀 화면을 덮는다. curses 는 그 글자를 자기 버퍼에 없는 것으로
     * 알아 지우지도 못한다.
     *
     * 판정에는 영향이 없다. 아래 fgets 는 stdout 만 읽으므로 결과가 같고,
     * 오류가 stderr 로만 나가면 stdout 이 0줄이 되어 첫 fgets 가 NULL —
     * 즉 -1(스캔 실패)로 이어진다. 그 경로가 실패 감지의 근거다.
     */
    FILE *fp = popen("wpa_cli scan_results 2>/dev/null", "r");

    if (fp == NULL) {
        fprintf(stderr, "popen failed: %s\n", strerror(errno));
        return -1;
    }

    char line[WIFI_SCAN_LINE_LEN] = {0};

    /* 첫 두 줄은 인터페이스 및 열 제목이므로 건너뛴다. */
    if (fgets(line, sizeof(line), fp) == NULL) {
        pclose(fp);
        return -1;
    }

    if (fgets(line, sizeof(line), fp) == NULL) {
        pclose(fp);
        return -1;
    }

    int count = 0;

    while (count < WIFI_SCAN_MAX &&
           fgets(line, sizeof(line), fp) != NULL) {
        Wifi ap;
        memset(&ap, 0, sizeof(ap));

        int frequency = 0;

        int parsed = sscanf(line,
                            "%17s %d %d %*s %32[^\n]",
                            ap.bssid,
                            &frequency,
                            &ap.signal,
                            ap.ssid);

        /*
         * BSSID, 주파수, 신호 세기까지 읽힌 경우 저장한다.
         * SSID가 없는 숨김 네트워크도 존재할 수 있다.
         */
        if (parsed >= 3) {
            wifis[count] = ap;
            count++;
        }
    }

    pclose(fp);

    qsort(wifis,
          count,
          sizeof(Wifi),
          cmp);

    /* 화면에는 공유 메모리로 보내는 것과 같은 목록(하한 이상, 최대 N개)을 그린다 */
    int print_count = count_above_floor(wifis, count);
    if (print_count > WIFI_CONTEXT_NEEDED) {
        print_count = WIFI_CONTEXT_NEEDED;
    }

    mvprintw(1,
             0,
             "============================== [WIFI] ==============================");

    /* 직전 스캔이 더 많았으면 그 줄과 구분선이 남으므로 목록 영역을 먼저 지운다 */
    for (int row = TUI_WIFI_LIST_ROW; row <= TUI_WIFI_LIST_ROW + WIFI_CONTEXT_NEEDED; row++) {
        move(row, 0);
        clrtoeol();
    }

    for (int i = 0; i < print_count; i++) {
        mvprintw(TUI_WIFI_LIST_ROW + i,
                 0,
                 "[WIFI] BSSID: %s, %d dBm, SSID: %s",
                 wifis[i].bssid,
                 wifis[i].signal,
                 wifis[i].ssid);
    }

    mvprintw(TUI_WIFI_LIST_ROW + print_count,
             0,
             "====================================================================");

    refresh();

    return count;
}

/*
 * 현재 연결된 Wi-Fi 정보를 구한다.
 *
 * 반환값:
 *   0  : 연결된 Wi-Fi 정보 확인 성공
 *   -1 : Wi-Fi 미연결 또는 조회 실패
 */
static int get_connected_wifi(Wifi *out)
{
    if (out == NULL) {
        return -1;
    }

    memset(out, 0, sizeof(Wifi));

    FILE *fp = popen("wpa_cli status 2>/dev/null", "r");

    if (fp == NULL) {
        return -1;
    }

    char line[256] = {0};
    int connected = 0;

    while (fgets(line, sizeof(line), fp) != NULL) {
        if (strncmp(line, "bssid=", 6) == 0) {
            sscanf(line + 6,
                   "%17s",
                   out->bssid);
        } else if (strncmp(line, "ssid=", 5) == 0) {
            sscanf(line + 5,
                   "%32[^\n]",
                   out->ssid);
        } else if (strncmp(line,
                           "wpa_state=COMPLETED",
                           19) == 0) {
            connected = 1;
        }
    }

    pclose(fp);

    if (!connected || out->bssid[0] == '\0') {
        memset(out, 0, sizeof(Wifi));
        return -1;
    }

    return 0;
}

/*
 * 현재 연결된 Wi-Fi 정보를 얻은 뒤,
 * 주변 스캔 목록에서 동일한 BSSID를 찾아 신호 세기도 채운다.
 *
 * 반환값:
 *   1  : 연결된 Wi-Fi 존재
 *   0  : 연결된 Wi-Fi 없음
 *   -1 : 조회 실패
 */
static int scan_connected_wifi(Wifi *connected_wifi,
                               const Wifi *scanned_wifis,
                               int scanned_count)
{
    if (connected_wifi == NULL) {
        return -1;
    }

    memset(connected_wifi, 0, sizeof(Wifi));

    if (get_connected_wifi(connected_wifi) != 0) {
        return 0;
    }

    if (scanned_wifis == NULL || scanned_count <= 0) {
        /*
         * 연결 정보는 있지만 스캔 결과에서 신호 세기를 찾지 못한 경우다.
         * signal=1로 설정하여 비어 있는 구조체와 구분한다.
         */
        connected_wifi->signal = 1;
        return 1;
    }

    if (scanned_count > WIFI_SCAN_MAX) {
        scanned_count = WIFI_SCAN_MAX;
    }

    for (int i = 0; i < scanned_count; i++) {
        if (strcmp(scanned_wifis[i].bssid,
                   connected_wifi->bssid) == 0) {
            connected_wifi->signal =
                scanned_wifis[i].signal;

            if (connected_wifi->ssid[0] == '\0') {
                snprintf(connected_wifi->ssid,
                         sizeof(connected_wifi->ssid),
                         "%s",
                         scanned_wifis[i].ssid);
            }

            return 1;
        }
    }

    /*
     * 연결된 Wi-Fi는 확인했지만 현재 스캔 목록에는 없는 경우다.
     * 0은 미연결 판단에 사용될 수 있으므로 1로 설정한다.
     */
    connected_wifi->signal = 1;

    return 1;
}

/*============================ EVENT 전송 =============================*/

/*
 * 주변 Wi-Fi 목록과 현재 연결된 Wi-Fi를 하나의 WIFI 이벤트로 전송한다.
 */
static int send_wifi_context(const Wifi *wifis,
                             int wifi_count)
{
    if (aggregator_sock_fd < 0) {
        return -1;
    }

    if (wifi_count < 0) {
        return -1;
    }

    if (wifi_count > WIFI_SCAN_MAX) {
        wifi_count = WIFI_SCAN_MAX;
    }

    DGRAM_Event event;
    memset(&event, 0, sizeof(event));

    event.type = WIFI;
    event.timestamp = time(NULL);

    /* 공유 메모리로는 하한 이상만 보낸다. 나머지 칸은 memset 으로 0 → 목록 끝 */
    int send_count = count_above_floor(wifis, wifi_count);

    memcpy(event.data.wifi_context.Wifis,
           wifis,
           sizeof(Wifi) * send_count);

    scan_connected_wifi(
        &event.data.wifi_context.connected_Wifi,
        wifis,
        wifi_count          /* 연결 AP 세기는 하한과 무관하게 전체에서 찾는다 */
    );

    tail_trace_prepare_dgram(&event, tail_trace_monotonic_ns());

    ssize_t result =
        sendto(aggregator_sock_fd,
               &event,
               sizeof(event),
               0,
               (struct sockaddr *)&addr,
               sizeof(addr));

    if (result < 0) {
        fprintf(stderr,
                "WIFI sendto failed: %s\n",
                strerror(errno));

        return -1;
    }

    return 0;
}

/*
 * 현재 연결된 Wi-Fi를 별도의 CONNECTED_WIFI 이벤트로 전송한다.
 *
 * 기존 Context Aggregator가 CONNECTED_WIFI 이벤트를 별도로
 * 처리할 수 있으므로 병합 단계에서는 이 전송도 유지한다.
 */
static int send_connected_wifi_event(const Wifi *scanned_wifis,
                                     int scanned_count)
{
    if (aggregator_sock_fd < 0) {
        return -1;
    }

    DGRAM_Event event;
    memset(&event, 0, sizeof(event));

    event.type = CONNECTED_WIFI;
    event.timestamp = time(NULL);

    scan_connected_wifi(
        &event.data.connected_Wifi,
        scanned_wifis,
        scanned_count
    );

    tail_trace_prepare_dgram(&event, tail_trace_monotonic_ns());

    mvprintw(TUI_CONNECTED_ROW,
             0,
             "===================== [CONNECTED WIFI] =====================");

    if (event.data.connected_Wifi.bssid[0] == '\0') {
        mvprintw(TUI_CONNECTED_ROW + 1,
                 0,
                 "(not connected)                                      ");
    } else {
        mvprintw(TUI_CONNECTED_ROW + 1,
                 0,
                 "BSSID: %s, SSID: %s, Signal: %d dBm",
                 event.data.connected_Wifi.bssid,
                 event.data.connected_Wifi.ssid,
                 event.data.connected_Wifi.signal);
    }

    refresh();

    ssize_t result =
        sendto(aggregator_sock_fd,
               &event,
               sizeof(event),
               0,
               (struct sockaddr *)&addr,
               sizeof(addr));

    if (result < 0) {
        fprintf(stderr,
                "CONNECTED_WIFI sendto failed: %s\n",
                strerror(errno));

        return -1;
    }

    return 0;
}

/*============================ main =============================*/

int main(void)
{
    tail_trace_init("detector_wifi");
    if (set_socket() < 0) {
        fprintf(stderr,
                "[WIFI] socket setting failure\n");

        return 1;
    }

    int timer_fd =
        timerfd_create(CLOCK_MONOTONIC, 0);

    if (timer_fd < 0) {
        fprintf(stderr,
                "timerfd_create failed: %s\n",
                strerror(errno));

        close(aggregator_sock_fd);
        return 1;
    }

    struct itimerspec timer_spec = {
        .it_interval = {WIFI_SCAN_INTERVAL_SEC, 0},
        .it_value = {1, 0}
    };

    if (timerfd_settime(timer_fd,
                        0,
                        &timer_spec,
                        NULL) < 0) {
        fprintf(stderr,
                "timerfd_settime failed: %s\n",
                strerror(errno));

        close(timer_fd);
        close(aggregator_sock_fd);
        return 1;
    }

    Wifi wifis[WIFI_SCAN_MAX];
    memset(wifis, 0, sizeof(wifis));

    uint64_t expiration_count = 0;

    initscr();
    noecho();

    int ticks = 0;

    /* 연속으로 스캔에 실패한 횟수. 성공하면 0으로 되돌린다. */
    int consecutive_scan_failures = 0;

    while (1) {
        time_t current_time = time(NULL);
        struct tm *local_time = NULL;

        if (current_time != (time_t)-1) {
            local_time = localtime(&current_time);
        }

        if (local_time != NULL) {
            mvprintw(0,
                     0,
                     "%02d-%02d %02d:%02d:%02d  WIFI event: %.*s",
                     local_time->tm_mon + 1,
                     local_time->tm_mday,
                     local_time->tm_hour,
                     local_time->tm_min,
                     local_time->tm_sec,
                     ticks % 20,
                     "||||||||||||||||||||");
        } else {
            mvprintw(0,
                     0,
                     "TIME ERROR  WIFI event: %.*s",
                     ticks % 20,
                     "||||||||||||||||||||");
        }

        ticks++;

        if (ticks > 2000000000) {
            ticks = 0;
        }

        refresh();

        /* 스캔 전에 만료 설정을 다시 건다. 결과는 0행 오른쪽에 표시 */
        mvprintw(0, 50, "bss_exp=1 %s", set_bss_expiration() ? "OK  " : "FAIL");

        int wifi_count =
            scan_wifi(wifis);

        if (wifi_count < 0) {
            /*
             * 스캔 실패는 대개 일시적이다(동글 재연결, wpa_supplicant 재시작 등).
             * 여기서 프로세스를 끝내 버리면 공유 메모리의 WiFi 문맥이 마지막
             * 값에 굳은 채 "유효한 현재 문맥"으로 남아, 장소를 옮겨도 정책이
             * 그대로 통과한다. 그래서 종료하지 않고 다음 주기에 다시 시도한다.
             *
             * 실패하는 동안에는 이벤트를 보내지 않으므로 aggregator 의
             * wifi_updated_at 이 멈춘다. 문맥 신선도 판정이 들어오면
             * 그쪽에서 "낡은 문맥"으로 걸러 준다.
             */
            consecutive_scan_failures++;

            /*
             * TUI_SCAN_FAIL_ROW 에 찍는 이유 — 위쪽은 AP 목록·구분선과
             * 연결 WiFi 표시가 쓴다(파일 머리 화면 배치 참고). 겹치면 복구
             * 직후 한 주기 동안 구분선이 지워진 채 남는다.
             */
            mvprintw(TUI_SCAN_FAIL_ROW,
                     0,
                     "[WIFI] scan failed (%d) - retry next cycle",
                     consecutive_scan_failures);

            clrtoeol();
            refresh();
        } else {
            /* 복구되었으면 실패 표시를 지운다. */
            if (consecutive_scan_failures > 0) {
                consecutive_scan_failures = 0;

                move(TUI_SCAN_FAIL_ROW, 0);
                clrtoeol();
                refresh();
            }

            /*
             * 주변 Wi-Fi 목록과 연결 Wi-Fi를 함께 담은 WIFI 이벤트 전송
             */
            if (send_wifi_context(wifis,
                                  wifi_count) < 0) {
                endwin();

                close(timer_fd);
                close(aggregator_sock_fd);

                return 1;
            }

            /*
             * 기존 Aggregator 호환을 위한 CONNECTED_WIFI 이벤트 전송
             */
            if (send_connected_wifi_event(wifis,
                                          wifi_count) < 0) {
                endwin();

                close(timer_fd);
                close(aggregator_sock_fd);

                return 1;
            }
        }

        /*
         * timerfd에서 다음 주기까지 대기한다.
         * EINTR 발생 시 다시 read한다.
         */
        ssize_t read_result;

        do {
            read_result =
                read(timer_fd,
                     &expiration_count,
                     sizeof(expiration_count));
        } while (read_result < 0 &&
                 errno == EINTR);

        if (read_result != (ssize_t)sizeof(expiration_count)) {
            endwin();

            fprintf(stderr,
                    "timerfd read failed: %s\n",
                    strerror(errno));

            close(timer_fd);
            close(aggregator_sock_fd);

            return 1;
        }
    }

    /* while(1)이므로 일반적으로 도달하지 않는다. */
    endwin();

    close(timer_fd);
    close(aggregator_sock_fd);

    return 0;
}
