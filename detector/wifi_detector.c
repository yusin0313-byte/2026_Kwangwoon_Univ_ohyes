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
#include <locale.h>     /* setlocale — 한글 SSID 를 TUI 에 그리기 위해 */

#include "caafs_socket.h"
#include "caafs_struct.h"
#include "tail_latency_trace.h"
#include "detector_utils.h"   /* detector_unescape_ssid() */

/* wpa_cli 가 이스케이프한 SSID 를 받을 임시 버퍼 — 32바이트가 전부 \xNN 이면 128자 */
#define WIFI_SSID_ESCAPED_LEN 128

/*
 * 화면 배치(행 번호). 주변 WiFi 목록이 2행부터 최대 WIFI_CONTEXT_NEEDED 줄을
 * 쓰고 바로 아래 구분선이 오므로, 그 뒤 행들은 목록 길이 기준으로 계산한다.
 *   0행            : 시각·동작 표시
 *   1행            : 인터페이스·무선 상태 (N46)
 *   2행            : NetworkManager·링크 상태 (표시만, 판정에 안 씀)
 *   3 ~ N+4행      : [WIFI] 목록과 위아래 구분선
 *   N+6, N+7행     : 연결된 WiFi
 *   N+9행          : 스캔 실패 표시
 */
#define TUI_STATUS_ROW 1                                   /* 상태 줄 (N46) */
#define TUI_NM_ROW 2                                       /* NM·링크 상태 줄 */
#define TUI_WIFI_HEADER_ROW 3                              /* [WIFI] 구분선 (1 → 3) */
#define TUI_WIFI_LIST_ROW 4                                /* 목록 시작 (2 → 4) */
#define TUI_CONNECTED_ROW (WIFI_CONTEXT_NEEDED + 6)        /* +4 → +6 */
#define TUI_SCAN_FAIL_ROW (WIFI_CONTEXT_NEEDED + 9)        /* +7 → +9 */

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

/* N46 — 무선 상태 (TUI 상태 줄용) */
static char wifi_iface[32] = "?";                      /* wpa_cli 가 고른 인터페이스 이름 */
static char wifi_state[32] = "?";                      /* wpa_state 값 (COMPLETED·SCANNING…) */

/*
 * N46 — 무선을 측정할 수 있는 상태인지 wpa_cli status 로 확인한다.
 * 무선을 끄면(비행기 모드·rfkill) 스캔 결과가 머리줄만 나와 "AP 0개" 로 보내질 수 있다.
 * timestamp 는 "보낸 시각" 이라 그러면 "주변에 아무 AP 도 없음" 으로 판정된다.
 * 반환: 0 = 측정 가능, -1 = wpa_supplicant 응답 없음(동글 뽑힘 등), -2 = 무선 꺼짐
 * DISCONNECTED·SCANNING·INACTIVE 는 무선이 켜져 있고 연결만 안 된 것이라 측정 가능이다
 */
static int query_wpa_state(void)
{
    snprintf(wifi_state, sizeof(wifi_state), "?");     /* 이번 조회 전 초기화 */
    snprintf(wifi_iface, sizeof(wifi_iface), "?");     /* 응답 없으면 "?" 로 보이게 */

    FILE *fp = popen("wpa_cli status 2>/dev/null", "r");   /* stderr 는 화면 깨므로 버림 */
    if (fp == NULL) {                                  /* 실행 실패 */
        return -1;                                     /* 측정 불가 */
    }

    char line[256] = {0};                              /* 한 줄 */
    int found = 0;                                     /* wpa_state 줄을 봤는지 */
    while (fgets(line, sizeof(line), fp) != NULL) {
        if (sscanf(line, "Selected interface '%31[^']'", wifi_iface) == 1) {   /* 인터페이스 이름 */
            continue;                                  /* 다음 줄 */
        }
        if (strncmp(line, "wpa_state=", 10) == 0) {    /* 상태 줄 */
            sscanf(line + 10, "%31s", wifi_state);     /* 값만 */
            found = 1;                                 /* 봤음 */
        }
    }
    pclose(fp);                                        /* 닫기 */

    if (!found) {                                      /* 응답 없음 */
        return -1;                                     /* wpa_supplicant 없음·인터페이스 없음 */
    }
    if (strcmp(wifi_state, "INTERFACE_DISABLED") == 0) {   /* 무선 꺼짐 */
        return -2;                                     /* 측정 불가 */
    }
    return 0;                                          /* 측정 가능 */
}

/* 명령 출력 첫 줄을 읽어 줄바꿈을 뗀다. 실패하면 "?" */
static void read_first_line(const char *cmd, char *out, size_t out_size)
{
    snprintf(out, out_size, "?");                      /* 기본값 */
    FILE *fp = popen(cmd, "r");                        /* 실행 */
    if (fp == NULL) {                                  /* 실행 실패 */
        return;                                        /* "?" 그대로 */
    }
    char line[64] = {0};                               /* 한 줄 */
    if (fgets(line, sizeof(line), fp) != NULL) {       /* 첫 줄 */
        line[strcspn(line, "\n")] = '\0';              /* 줄바꿈 제거 */
        if (line[0] != '\0') {                         /* 비어 있지 않으면 */
            snprintf(out, out_size, "%s", line);       /* 복사 */
        }
    }
    pclose(fp);                                        /* 닫기 */
}

/*
 * NetworkManager·링크 상태를 화면 2행에 그린다. **표시만 하고 판정에는 쓰지 않는다** —
 * 감지기는 wpa_supplicant 에 직접 묻고, NM 이 없는 PC 도 있기 때문이다.
 * "왜 안 보내는지" 를 화면에서 바로 가르려는 용도다 (networking off·unmanaged·link down 등)
 * 예: nm net:enabled radio:enabled | wlx90de803214ba=disconnected if=up carrier=no
 */
static void draw_nm_info(void)
{
    char net[32];                                      /* NM 전체 (enabled/disabled) */
    char radio[32];                                    /* WiFi 라디오 (enabled/disabled) */
    read_first_line("nmcli networking 2>/dev/null", net, sizeof(net));     /* NM 없으면 "?" */
    read_first_line("nmcli radio wifi 2>/dev/null", radio, sizeof(radio)); /* NM 없으면 "?" */

    char info[256];                                    /* 화면에 찍을 한 줄 */
    int len = snprintf(info, sizeof(info), "nm net:%s radio:%s |", net, radio);   /* 앞부분 */

    /* 장치별 상태: -t 는 "장치:종류:상태" 한 줄씩 (상태에 공백 있을 수 있음 — connected (externally)) */
    FILE *fp = popen("nmcli -t -f DEVICE,TYPE,STATE device 2>/dev/null", "r");
    int wifi_devs = 0;                                 /* 찾은 WiFi 장치 수 */
    if (fp != NULL) {
        char line[128] = {0};                          /* 한 줄 */
        while (fgets(line, sizeof(line), fp) != NULL) {
            char dev[32] = {0}, type[16] = {0}, state[48] = {0};   /* 칸별 */
            if (sscanf(line, "%31[^:]:%15[^:]:%47[^\n]", dev, type, state) != 3) {   /* 형식 다르면 */
                continue;                              /* 건너뜀 */
            }
            if (strcmp(type, "wifi") != 0) {           /* WiFi 장치만 (p2p·이더넷 제외) */
                continue;                              /* 건너뜀 */
            }

            /* operstate 는 AP 미접속이면 인터페이스가 켜져 있어도 "down" 이라 헷갈린다.
               그래서 "켜져 있나(if)" 와 "AP 에 붙었나(carrier)" 를 나눠 보인다 (NM 과 무관한 커널 값) */
            char cmd[96];                              /* 읽을 명령 */
            char flags[16];                            /* 인터페이스 플래그 (예: 0x1003) */
            char carrier[8];                           /* 1 = AP 접속, 0 = 미접속 */
            snprintf(cmd, sizeof(cmd), "cat /sys/class/net/%s/flags 2>/dev/null", dev);     /* 플래그 파일 */
            read_first_line(cmd, flags, sizeof(flags));                                     /* 없으면 "?" */
            snprintf(cmd, sizeof(cmd), "cat /sys/class/net/%s/carrier 2>/dev/null", dev);   /* 꺼져 있으면 읽기 실패 */
            read_first_line(cmd, carrier, sizeof(carrier));                                 /* 없으면 "?" */

            const char *if_up = "?";                   /* 인터페이스 켜짐 여부 */
            if (flags[0] != '?') {                     /* 읽었으면 */
                if_up = (strtoul(flags, NULL, 16) & 0x1) ? "up" : "down";   /* IFF_UP 비트 */
            }
            const char *car = (carrier[0] == '1') ? "yes"   /* AP 에 붙음 */
                            : (carrier[0] == '0') ? "no"    /* 켜져 있지만 미접속 */
                            : "-";                          /* 인터페이스 꺼짐 — 값 없음 */

            if (len < (int)sizeof(info)) {             /* 넘치지 않을 때만 덧붙임 */
                len += snprintf(info + len, sizeof(info) - len, " %s=%s if=%s carrier=%s",
                                dev, state, if_up, car);
            }
            wifi_devs++;                               /* 셈 */
        }
        pclose(fp);                                    /* 닫기 */
    }
    if (wifi_devs == 0 && len < (int)sizeof(info)) {   /* NM 이 없거나 WiFi 장치를 모름 */
        snprintf(info + len, sizeof(info) - len, " (no wifi device in nmcli)");
    }

    mvprintw(TUI_NM_ROW, 0, "%s", info);               /* 2행에 출력 */
    clrtoeol();                                        /* 이전 긴 문구 잔상 제거 */
}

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

    /*
     * N46 — 예전에는 system() 의 실행 실패(-1)만 봐서 스캔이 거부돼도(FAIL)
     * 이전 결과를 새 결과처럼 읽었다. 이제 응답을 읽어 OK 일 때만 진행한다.
     * FAIL-BUSY 는 다른 스캔(NetworkManager 등)이 이미 도는 중이라 결과가 곧 갱신되므로 허용한다
     */
    FILE *scan_fp = popen("wpa_cli scan 2>/dev/null", "r");   /* 스캔 요청 */
    if (scan_fp == NULL) {                                    /* 실행 실패 */
        return -1;                                            /* 스캔 실패 */
    }

    char reply[64] = {0};                                     /* 응답 한 줄 */
    int scan_ok = 0;                                          /* OK 를 받았는지 */
    while (fgets(reply, sizeof(reply), scan_fp) != NULL) {
        if (strncmp(reply, "Selected interface", 18) == 0) {  /* -i 없이 부르면 붙는 머리줄 */
            continue;                                         /* 건너뜀 */
        }
        if (strncmp(reply, "OK", 2) == 0 ||                   /* 스캔 시작됨 */
            strncmp(reply, "FAIL-BUSY", 9) == 0) {            /* 이미 스캔 중 */
            scan_ok = 1;                                      /* 진행 */
        }
        break;                                                /* 응답은 한 줄 */
    }
    pclose(scan_fp);                                          /* 닫기 */

    if (!scan_ok) {                                           /* FAIL·무응답 */
        return -1;                                            /* 스캔 실패 — 전송 안 함 */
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
        char ssid_escaped[WIFI_SSID_ESCAPED_LEN + 1] = {0};   /* \xNN 형태 그대로 */

        int parsed = sscanf(line,
                            "%17s %d %d %*s %128[^\n]",
                            ap.bssid,
                            &frequency,
                            &ap.signal,
                            ssid_escaped);

        /* \xec\x98\x81 → 원래 UTF-8 바이트(한글). ssid[33] 에 최대 32바이트 */
        detector_unescape_ssid(ssid_escaped, ap.ssid, sizeof(ap.ssid));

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

    mvprintw(TUI_WIFI_HEADER_ROW,                      /* 1 → 2 (상태 줄 자리 비움) */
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
            /* 스캔 목록과 같이 이스케이프된 채로 받아 원래 바이트로 푼다 */
            char ssid_escaped[WIFI_SSID_ESCAPED_LEN + 1] = {0};
            if (sscanf(line + 5, "%128[^\n]", ssid_escaped) == 1) {
                detector_unescape_ssid(ssid_escaped, out->ssid, sizeof(out->ssid));
            }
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

    setlocale(LC_ALL, "");   /* initscr 전에 — UTF-8 로케일이어야 ncursesw 가 한글을 그린다 */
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

        /* N46 — 무선을 측정할 수 있을 때만 스캔·전송한다. 아니면 안 보내 90초 뒤 CONTEXT_TIMEOUT */
        int state = query_wpa_state();                 /* 0 가능 / -1 응답 없음 / -2 꺼짐 */
        const char *status;                            /* 상태 줄 문구 (ncurses 와이드 미지원이라 영어) */
        int wifi_count;                                /* 스캔 결과 개수, 실패면 -1 */

        if (state == -2) {                             /* 무선 꺼짐 */
            status = "RADIO OFF - not sending";        /* 표시 */
            wifi_count = -1;                           /* 실패 경로로 */
        } else if (state == -1) {                      /* wpa_supplicant 응답 없음 */
            status = "wpa: no interface - not sending";   /* NM 이 인터페이스를 빼거나 wpa_supplicant 가 없음 */
            wifi_count = -1;                           /* 실패 경로로 */
        } else {
            wifi_count = scan_wifi(wifis);             /* 스캔 */
            status = (wifi_count < 0)
                ? "scan failed - not sending"          /* 스캔 거부·결과 없음 */
                : "scanning";                          /* 정상 */
        }

        mvprintw(TUI_STATUS_ROW, 0, "iface %s  wpa_state=%s: %s",   /* 상태 줄 */
                 wifi_iface, wifi_state, status);
        clrtoeol();                                    /* 이전 긴 문구 잔상 제거 */
        draw_nm_info();                                /* NM·링크 상태 줄 (표시만) */
        refresh();                                     /* 반영 */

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

            /* N46 — 보내지 않는 목록이 화면에 남아 정상처럼 보이지 않게 목록 영역을 지운다 */
            for (int row = TUI_WIFI_LIST_ROW; row <= TUI_WIFI_LIST_ROW + WIFI_CONTEXT_NEEDED; row++) {
                move(row, 0);                          /* 줄 처음 */
                clrtoeol();                            /* 지움 */
            }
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
