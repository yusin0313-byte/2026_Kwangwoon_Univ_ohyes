#define _POSIX_C_SOURCE 199309L // POSIX.1b (타이머 관련 표준) 활성화

#include <stdio.h>
#include <stdlib.h>
#include <string.h> /*strrchr(자르기), snprintf(스트링 만들기)*/
#include <errno.h>
#include <ctype.h>  /* isalpha (ANSI제거용)*/
#include <time.h>   /* localtime, time */
#include <stdint.h> /* uint64_t */

#include "caafs_socket.h" /*socket headers and name*/
#include "caafs_struct.h" /*Wifi, Gateway*/
#include "tail_latency_trace.h"

#include <ncurses.h> /*모니터링용 출력*/

#include <net/if.h>      // if_nametoindex (VPN 체크)
#include <unistd.h>
#include <sys/un.h>      // 유닉스 도메인 소켓
#include <sys/timerfd.h>

#include <dirent.h>

/*============================ socket =============================*/
/* socket for sending data*/
int aggregator_sock_fd = -1;
struct sockaddr_un addr;

/* set_socket: Aggregator로 전송할 유닉스 DGRAM 소켓 생성.
 *   인자: 없음.
 *   반환: 성공 0, 실패 -1.
 */
int set_socket()
{
    fprintf(stdout,"Gateway detector's set_socket()\n");
    fprintf(stdout,"Gateway sock_path: %s\n",AGGREGATOR_SOCKET);

    /*소켓 만들기*/
    aggregator_sock_fd = socket(AF_UNIX,SOCK_DGRAM,0);
    if (aggregator_sock_fd < 0) return -1;   // 생성 실패

    /*목적지 설정*/
    addr.sun_family = AF_UNIX;               /*Unix domain socket임을 명시*/
    strcpy(addr.sun_path,AGGREGATOR_SOCKET); /*set socket path*/
    return 0;                                // 성공
}


/*============================================================ Gateway ===================================================*/
/* ------------------------------------------------------------
 * run_line: 명령 실행 후 출력 첫 줄을 out에 담는 헬퍼, 명령어들 결과가 1줄 만 출력되거나 출력하게 설정해두어서.
 *   popen 실행→읽기→닫기→개행제거 를 한 곳에 모음.
 *
 *   인자(입력):
 *     cmd — 실행할 셸 명령 문자열               [입력]
 *     n   — out 버퍼 크기. fgets가 최대 n-1자만
 *           써서 버퍼 오버플로 방지              [입력]
 *   인자(출력):
 *     out — 명령 출력 첫 줄을 받을 버퍼          [출력]
 *
 *   반환: 성공 0, 실패 -1.
 * ------------------------------------------------------------ */
static int run_line(const char *cmd, char *out, size_t n) {
    FILE *fp = popen(cmd, "r");
    if (!fp) return -1;
    int got = (fgets(out, n, fp) != NULL);   // 첫 줄만 읽음
    pclose(fp);                              // 필수: 안 닫으면 자원 누수
    if (!got) return -1;                     // 출력 없음
    out[strcspn(out, "\n")] = '\0';          // 줄 끝 개행 제거 (안 떼면 파싱 깨짐)
    return 0;
}

/* ------------------------------------------------------------
 * get_default_route: 기본 라우트에서 게이트웨이 IP + 인터페이스 추출.
 *   "ip route show default" 출력 예:
 *     default via 192.168.0.1 dev wlx90de... proto dhcp metric 100
 *   여기서 IP(via 뒤) + iface(dev 뒤)만 뽑음.
 *   인터페이스를 동적으로 읽으므로 유선/무선/VM모드 무관.
 *
 *   인자(입력):
 *     ipn   — gw_ip 버퍼 크기                   [입력]
 *     ifn   — iface 버퍼 크기                   [입력]
 *   인자(출력):
 *     gw_ip — 게이트웨이 IP 문자열을 받을 버퍼   [출력]
 *     iface — 인터페이스 이름을 받을 버퍼        [출력]
 *
 *   반환: 성공 0, (연결 없음/파싱 실패) -1.
 * ------------------------------------------------------------ */
static int get_default_route(char *gw_ip, size_t ipn, char *iface, size_t ifn) {
    char line[256];
    if (run_line("ip route show default 2>/dev/null", line, sizeof line) != 0)
        return -1;  // default route 자체가 없음 = 연결 안 됨

    char ip[64] = {0}, ifc[32] = {0};
    // %63s/%31s: 버퍼 크기-1로 폭 제한해 오버플로 차단
    if (sscanf(line, "default via %63s dev %31s", ip, ifc) != 2)
        return -1;  // 포맷 안 맞음

    snprintf(gw_ip, ipn, "%s", ip);
    snprintf(iface, ifn, "%s", ifc);
    return 0;
}

/* ------------------------------------------------------------
 * get_gw_mac: 게이트웨이 IP의 MAC을 ARP 캐시에서 조회.
 *
 *   [ARP 간단 설명]
 *   ARP = IP 주소 ↔ MAC 주소 대응표(캐시). 같은 망에서 통신하려면
 *   상대 IP의 MAC을 알아야 하고, 그 결과가 커널 ARP 캐시에 저장됨.
 *   따라서 게이트웨이와 최근 통신 기록이 있어야 MAC이 채워져 있음.
 *   부팅/연결 직후엔 비어 있을 수 있어, ping을 한 번 보내 캐시를
 *   채운 뒤(=priming) 다시 읽는다. 최대 2회 시도.
 *
 *   "ip neigh show <ip> dev <iface>" 출력 예:
 *     192.168.0.1 dev wlx... lladdr aa:bb:cc:dd:ee:ff REACHABLE
 *   여기서 lladdr 뒤 17자(MAC)를 뽑음.
 *
 *   인자(입력):
 *     iface  — 대상 인터페이스 이름             [입력]
 *     gw_ip  — 게이트웨이 IP                    [입력]
 *     macn   — mac 버퍼 크기                    [입력]
 *   인자(출력):
 *     mac    — MAC 문자열을 받을 버퍼           [출력]
 *
 *   반환: 성공 0, 실패 -1(이때 mac은 호출부 기본값 유지).
 * ------------------------------------------------------------ */
static int get_gw_mac(const char *iface, const char *gw_ip, char *mac, size_t macn) {
    char cmd[256], line[256], *p;
    
    (void)macn; // sscanf 폭 고정(%17s)이라 직접 미사용 — 인자 일관성 위해 유지
    
    for (int attempt = 0; attempt < 2; attempt++) 
    {
        snprintf(cmd, sizeof cmd, "ip neigh show %s dev %s 2>/dev/null", gw_ip, iface); //명령어로 쓸 문자열 만들기

        if (run_line(cmd, line, sizeof line) == 0 && (p = strstr(line, "lladdr")))  //실행
        {
            if (sscanf(p, "lladdr %17s", mac) == 1)  // MAC 17자
                return 0;
        }
        
        // priming: 게이트웨이를 한 번 찔러 ARP 캐시 채움 (-W1 = 1초 대기)
        snprintf(cmd, sizeof cmd, "ping -c1 -W1 %s >/dev/null 2>&1", gw_ip);
        if (system(cmd)) { /* ping 실패해도 다음 시도로 진행 */ }
    }
    return -1;  // 2회 시도에도 MAC 못 얻음
}

/* ------------------------------------------------------------
 * get_subnet: 인터페이스의 IPv4 주소/프리픽스(보조 신호).
 *   "ip -o -f inet addr show dev <iface>" → "inet 192.168.0.130/24 ..."
 *
 *   인자(입력):
 *     iface — 대상 인터페이스 이름              [입력]
 *     n     — cidr 버퍼 크기                    [입력]
 *   인자(출력):
 *     cidr  — "IP/프리픽스" 문자열 받을 버퍼     [출력]
 *
 *   반환: 성공 0, 실패 -1.
 * ------------------------------------------------------------ */
static int get_subnet(const char *iface, char *cidr, size_t n) {
    char cmd[128], line[256], *p;

    snprintf(cmd, sizeof cmd, "ip -o -f inet addr show dev %s 2>/dev/null", iface);

    if (run_line(cmd, line, sizeof line) == 0 && (p = strstr(line, "inet "))) 
    {
        char tmp[64];
        if (sscanf(p, "inet %63s", tmp) == 1) 
        {
            snprintf(cidr, n, "%s", tmp);
            return 0;
        }
    }
    return -1;
}

/*
 * check_vpn: VPN 인터페이스 존재 여부 감지.
 *
 * 원리: 리눅스 커널은 네트워크 인터페이스마다 /sys/class/net/<이름>/ 디렉토리를 만든다.
 *   그 안의 두 항목으로 VPN 판별:
 *   - type: 인터페이스 하드웨어 타입 번호. 65534(ARPHRD_NONE) = point-to-point 가상 터널.
 *           일반 이더넷/WiFi = 1, 루프백 = 772. VPN(OpenVPN/WireGuard/WARP 등)은 전부 65534.
 *   - device: 물리 장치 연결 정보. 실제 하드웨어(ens33, wlx...)는 이 디렉토리 있음.
 *            가상 인터페이스(VPN)는 물리 장치 없으니 이 디렉토리 없음.
 *
 * 판정: type=65534 AND device 없음 → VPN.
 *   이름(tun0, wg0, CloudflareWARP 등) 하드코딩 안 함 → 미래 VPN도 잡힘.
 *
 * 반환: VPN 있으면 1, 없으면 0.
 */
#include <dirent.h>
static int check_vpn() {
    DIR *d = opendir("/sys/class/net");      // 시스템 전체 네트워크 인터페이스 목록
    if (!d) return 0;

    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;   // ".", ".." 스킵

        char path[512];

        // ① type 읽기: /sys/class/net/<이름>/type
        snprintf(path, sizeof path, "/sys/class/net/%s/type", e->d_name);
        FILE *fp = fopen(path, "r");
        if (!fp) continue;                   // 읽기 실패 → 다음 인터페이스
        int type = 0;
        fscanf(fp, "%d", &type);
        fclose(fp);

        if (type != 65534) continue;         // 65534(ARPHRD_NONE) 아니면 VPN 아님 → 스킵

        // ② device 존재 확인: /sys/class/net/<이름>/device
        //    물리 장치면 이 디렉토리 있음 → VPN 아님
        //    가상(VPN)이면 없음 → VPN 확정
        snprintf(path, sizeof path, "/sys/class/net/%s/device", e->d_name);
        if (access(path, F_OK) != 0) {       // device 없음 = 가상 = VPN
            closedir(d);
            return 1;                         // VPN 발견
        }
    }

    closedir(d);
    return 0;                                 // 전부 순회했는데 VPN 없음
}


/*============================================================ MAIN ======================================================*/
int main ()
{
    tail_trace_init("detector_gateway");
    if (set_socket() == -1) { printf("[Gateway] socket setting failure.\n"); return 1; }

    //타이머 세팅
    int tfd = timerfd_create(CLOCK_MONOTONIC,0);
    struct itimerspec ts = { .it_interval={30,0}, .it_value={1,0} }; //주기, 최초 시작 초 (초단위, 나노초 단위)
    timerfd_settime(tfd, 0, &ts, NULL); //타이머에 설정 적용 및 시작

    uint64_t exp; //timerfd read 에 사용, 타이머 만료 횟수 카운터, 울렸는데 못받았을 경우 증가 상태로 유지

    initscr();
    curs_set(0);   // 커서 숨김 (모니터링 화면 깔끔하게)

    int ticks = 0;

    Gateway prev; memset(&prev, 0, sizeof prev);  // 직전 전송값
    char last_sent_time[16] = "--:--:--";         // 마지막 전송 시각
    long send_count = 0;                           // 전송 누적 횟수
    const char *status = "INIT";                   // 이번 주기 상태

    while(1)
    {
        time_t now = time(NULL);
        struct tm *t = localtime(&now);

        /*===== 게이트웨이 수집 =====*/
        Gateway gw;
        memset(&gw, 0, sizeof gw); //초기화
        strcpy(gw.gw_mac, "none");
        strcpy(gw.subnet, "none");
        //vpn 관련 네트워크 인터페이스 존재 여부 확인
        gw.tun0 = check_vpn();

        char gw_ip[64] = "none", iface[32] = "none"; //ens33, wlx...,

        int connected = (get_default_route(gw_ip, sizeof gw_ip, iface, sizeof iface) == 0);
        if (connected) 
        {
            get_gw_mac(iface, gw_ip, gw.gw_mac, sizeof gw.gw_mac);
            get_subnet(iface, gw.subnet, sizeof gw.subnet);
        }

        /*===== 변화 여부와 관계없이 매 수집 주기마다 전송 =====*/
        int changed = (memcmp(&gw, &prev, sizeof gw) != 0);
        {
            DGRAM_Event sent_data;
            memset(&sent_data, 0, sizeof sent_data);
            sent_data.type = GATEWAY;          // ← caafs_struct.h 확인 필요
            sent_data.timestamp = time(NULL);  // 이 게이트웨이 값을 보내는 시각
            sent_data.data.GW = gw;       // ← caafs_struct.h 확인 필요
            tail_trace_prepare_dgram(&sent_data, tail_trace_monotonic_ns());

            ssize_t sent = sendto(aggregator_sock_fd, &sent_data, sizeof(DGRAM_Event), 0,
                                  (struct sockaddr*)&addr, sizeof(addr));

            if (sent == (ssize_t)sizeof(DGRAM_Event)) {
                prev = gw;
                send_count++;
                snprintf(last_sent_time, sizeof last_sent_time, "%02d:%02d:%02d",t->tm_hour, t->tm_min, t->tm_sec);
                status = changed ? "SENT (changed)" : "SENT (periodic)";
            } else {
                status = "SEND FAILED";
            }
        }

        /*========================= 모니터링 출력 =========================*/
        clear();
        mvprintw(0, 0, "==================== Gateway Detector ====================");

        //감지기 살아있음 확인용
        mvprintw(1, 0, "%02d-%02d %02d:%02d:%02d  alive :%.*s",
                 t->tm_mon+1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec,
                 ticks%12, "||||||||||||");

        // --- 이번 주기에 감지한 값 ---
        mvprintw(3, 0, "[ DETECTED (this cycle) ]");
        mvprintw(4, 2, "link    : %s", connected ? "connected" : "DISCONNECTED");
        mvprintw(5, 2, "iface   : %s", iface);
        mvprintw(6, 2, "gw_ip   : %s", gw_ip);
        mvprintw(7, 2, "gw_mac  : %s", gw.gw_mac);
        mvprintw(8, 2, "subnet  : %s", gw.subnet);
        mvprintw(9, 2, "tun0    : %d (%s)", gw.tun0, gw.tun0 ? "VPN up" : "none");

        // --- 마지막으로 실제 전송한 값 ---
        mvprintw(11, 0, "[ LAST SENT (to aggregator) ]");
        mvprintw(12, 2, "gw_mac  : %s", prev.gw_mac);
        mvprintw(13, 2, "subnet  : %s", prev.subnet);
        mvprintw(14, 2, "tun0    : %d", prev.tun0);
        mvprintw(15, 2, "at      : %s   (total sent: %ld)", last_sent_time, send_count);

        // --- 이번 주기 동작 상태 ---
        mvprintw(17, 0, "[ STATUS ] %s", status);
        mvprintw(18, 0, "==========================================================");

        refresh();

        ticks++;
        if(ticks > 2000000000) ticks = 0;

        read(tfd,&exp,sizeof(exp)); /* 30sec wait */
    }
    endwin();
}
