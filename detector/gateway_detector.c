#define _POSIX_C_SOURCE 199309L // POSIX.1b (?€?´ë¨¸ ê´€???œì?) ?œì„±??

#include <stdio.h>
#include <stdlib.h>
#include <string.h> /*strrchr(?ë¥´ê¸?, snprintf(?¤íŠ¸ë§?ë§Œë“¤ê¸?*/
#include <errno.h>
#include <ctype.h>  /* isalpha (ANSI?œê±°??*/
#include <time.h>   /* localtime, time */
#include <stdint.h> /* uint64_t */

#include "caafs_socket.h" /*socket headers and name*/
#include "caafs_struct.h" /*Wifi, Gateway*/

#include <ncurses.h> /*ëª¨ë‹ˆ?°ë§??ì¶œë ¥*/

#include <net/if.h>      // if_nametoindex (VPN ì²´í¬)
#include <unistd.h>
#include <sys/un.h>      // ? ë‹‰???„ë©”???Œì¼“
#include <sys/timerfd.h>

#include <dirent.h>

/*============================ socket =============================*/
/* socket for sending data*/
int aggregator_sock_fd = -1;
struct sockaddr_un addr;

/* set_socket: Aggregatorë¡??„ì†¡??? ë‹‰??DGRAM ?Œì¼“ ?ì„±.
 *   ?¸ì: ?†ìŒ.
 *   ë°˜í™˜: ?±ê³µ 0, ?¤íŒ¨ -1.
 */
int set_socket()
{
    fprintf(stdout,"Gateway detector's set_socket()\n");
    fprintf(stdout,"Gateway sock_path: %s\n",AGGREGATOR_SOCKET);

    /*?Œì¼“ ë§Œë“¤ê¸?/
    aggregator_sock_fd = socket(AF_UNIX,SOCK_DGRAM,0);
    if (aggregator_sock_fd < 0) return -1;   // ?ì„± ?¤íŒ¨

    /*ëª©ì ì§€ ?¤ì •*/
    addr.sun_family = AF_UNIX;               /*Unix domain socket?„ì„ ëª…ì‹œ*/
    strcpy(addr.sun_path,AGGREGATOR_SOCKET); /*set socket path*/
    return 0;                                // ?±ê³µ
}


/*============================================================ Gateway ===================================================*/
/* ------------------------------------------------------------
 * run_line: ëª…ë ¹ ?¤í–‰ ??ì¶œë ¥ ì²?ì¤„ì„ out???´ëŠ” ?¬í¼, ëª…ë ¹?´ë“¤ ê²°ê³¼ê°€ 1ì¤?ë§?ì¶œë ¥?˜ê±°??ì¶œë ¥?˜ê²Œ ?¤ì •?´ë‘?´ì„œ.
 *   popen ?¤í–‰?’ì½ê¸°â†’?«ê¸°?’ê°œ?‰ì œê±?ë¥???ê³³ì— ëª¨ìŒ.
 *
 *   ?¸ì(?…ë ¥):
 *     cmd ???¤í–‰????ëª…ë ¹ ë¬¸ì??              [?…ë ¥]
 *     n   ??out ë²„í¼ ?¬ê¸°. fgetsê°€ ìµœë? n-1?ë§Œ
 *           ?¨ì„œ ë²„í¼ ?¤ë²„?Œë¡œ ë°©ì?              [?…ë ¥]
 *   ?¸ì(ì¶œë ¥):
 *     out ??ëª…ë ¹ ì¶œë ¥ ì²?ì¤„ì„ ë°›ì„ ë²„í¼          [ì¶œë ¥]
 *
 *   ë°˜í™˜: ?±ê³µ 0, ?¤íŒ¨ -1.
 * ------------------------------------------------------------ */
static int run_line(const char *cmd, char *out, size_t n) {
    FILE *fp = popen(cmd, "r");
    if (!fp) return -1;
    int got = (fgets(out, n, fp) != NULL);   // ì²?ì¤„ë§Œ ?½ìŒ
    pclose(fp);                              // ?„ìˆ˜: ???«ìœ¼ë©??ì› ?„ìˆ˜
    if (!got) return -1;                     // ì¶œë ¥ ?†ìŒ
    out[strcspn(out, "\n")] = '\0';          // ì¤???ê°œí–‰ ?œê±° (???¼ë©´ ?Œì‹± ê¹¨ì§)
    return 0;
}

/* ------------------------------------------------------------
 * get_default_route: ê¸°ë³¸ ?¼ìš°?¸ì—??ê²Œì´?¸ì›¨??IP + ?¸í„°?˜ì´??ì¶”ì¶œ.
 *   "ip route show default" ì¶œë ¥ ??
 *     default via 192.168.0.1 dev wlx90de... proto dhcp metric 100
 *   ?¬ê¸°??IP(via ?? + iface(dev ??ë§?ë½‘ìŒ.
 *   ?¸í„°?˜ì´?¤ë? ?™ì ?¼ë¡œ ?½ìœ¼ë¯€ë¡?? ì„ /ë¬´ì„ /VMëª¨ë“œ ë¬´ê?.
 *
 *   ?¸ì(?…ë ¥):
 *     ipn   ??gw_ip ë²„í¼ ?¬ê¸°                   [?…ë ¥]
 *     ifn   ??iface ë²„í¼ ?¬ê¸°                   [?…ë ¥]
 *   ?¸ì(ì¶œë ¥):
 *     gw_ip ??ê²Œì´?¸ì›¨??IP ë¬¸ì?´ì„ ë°›ì„ ë²„í¼   [ì¶œë ¥]
 *     iface ???¸í„°?˜ì´???´ë¦„??ë°›ì„ ë²„í¼        [ì¶œë ¥]
 *
 *   ë°˜í™˜: ?±ê³µ 0, (?°ê²° ?†ìŒ/?Œì‹± ?¤íŒ¨) -1.
 * ------------------------------------------------------------ */
static int get_default_route(char *gw_ip, size_t ipn, char *iface, size_t ifn) {
    char line[256];
    if (run_line("ip route show default 2>/dev/null", line, sizeof line) != 0)
        return -1;  // default route ?ì²´ê°€ ?†ìŒ = ?°ê²° ????

    char ip[64] = {0}, ifc[32] = {0};
    // %63s/%31s: ë²„í¼ ?¬ê¸°-1ë¡????œí•œ???¤ë²„?Œë¡œ ì°¨ë‹¨
    if (sscanf(line, "default via %63s dev %31s", ip, ifc) != 2)
        return -1;  // ?¬ë§· ??ë§ìŒ

    snprintf(gw_ip, ipn, "%s", ip);
    snprintf(iface, ifn, "%s", ifc);
    return 0;
}

/* ------------------------------------------------------------
 * get_gw_mac: ê²Œì´?¸ì›¨??IP??MAC??ARP ìºì‹œ?ì„œ ì¡°íšŒ.
 *
 *   [ARP ê°„ë‹¨ ?¤ëª…]
 *   ARP = IP ì£¼ì†Œ ??MAC ì£¼ì†Œ ?€?‘í‘œ(ìºì‹œ). ê°™ì? ë§ì—???µì‹ ?˜ë ¤ë©?
 *   ?ë? IP??MAC???Œì•„???˜ê³ , ê·?ê²°ê³¼ê°€ ì»¤ë„ ARP ìºì‹œ???€?¥ë¨.
 *   ?°ë¼??ê²Œì´?¸ì›¨?´ì? ìµœê·¼ ?µì‹  ê¸°ë¡???ˆì–´??MAC??ì±„ì›Œ???ˆìŒ.
 *   ë¶€???°ê²° ì§í›„??ë¹„ì–´ ?ˆì„ ???ˆì–´, ping????ë²?ë³´ë‚´ ìºì‹œë¥?
 *   ì±„ìš´ ??=priming) ?¤ì‹œ ?½ëŠ”?? ìµœë? 2???œë„.
 *
 *   "ip neigh show <ip> dev <iface>" ì¶œë ¥ ??
 *     192.168.0.1 dev wlx... lladdr aa:bb:cc:dd:ee:ff REACHABLE
 *   ?¬ê¸°??lladdr ??17??MAC)ë¥?ë½‘ìŒ.
 *
 *   ?¸ì(?…ë ¥):
 *     iface  ???€???¸í„°?˜ì´???´ë¦„             [?…ë ¥]
 *     gw_ip  ??ê²Œì´?¸ì›¨??IP                    [?…ë ¥]
 *     macn   ??mac ë²„í¼ ?¬ê¸°                    [?…ë ¥]
 *   ?¸ì(ì¶œë ¥):
 *     mac    ??MAC ë¬¸ì?´ì„ ë°›ì„ ë²„í¼           [ì¶œë ¥]
 *
 *   ë°˜í™˜: ?±ê³µ 0, ?¤íŒ¨ -1(?´ë•Œ mac?€ ?¸ì¶œë¶€ ê¸°ë³¸ê°?? ì?).
 * ------------------------------------------------------------ */
static int get_gw_mac(const char *iface, const char *gw_ip, char *mac, size_t macn) {
    char cmd[256], line[256], *p;

    (void)macn; // sscanf ??ê³ ì •(%17s)?´ë¼ ì§ì ‘ ë¯¸ì‚¬?????¸ì ?¼ê????„í•´ ? ì?

    for (int attempt = 0; attempt < 2; attempt++)
    {
        snprintf(cmd, sizeof cmd, "ip neigh show %s dev %s 2>/dev/null", gw_ip, iface); //ëª…ë ¹?´ë¡œ ??ë¬¸ì??ë§Œë“¤ê¸?

        if (run_line(cmd, line, sizeof line) == 0 && (p = strstr(line, "lladdr")))  //?¤í–‰
        {
            if (sscanf(p, "lladdr %17s", mac) == 1)  // MAC 17??
                return 0;
        }

        // priming: ê²Œì´?¸ì›¨?´ë? ??ë²?ì°”ëŸ¬ ARP ìºì‹œ ì±„ì? (-W1 = 1ì´??€ê¸?
        snprintf(cmd, sizeof cmd, "ping -c1 -W1 %s >/dev/null 2>&1", gw_ip);
        if (system(cmd)) { /* ping ?¤íŒ¨?´ë„ ?¤ìŒ ?œë„ë¡?ì§„í–‰ */ }
    }
    return -1;  // 2???œë„?ë„ MAC ëª??»ìŒ
}

/* ------------------------------------------------------------
 * get_subnet: ?¸í„°?˜ì´?¤ì˜ IPv4 ì£¼ì†Œ/?„ë¦¬?½ìŠ¤(ë³´ì¡° ? í˜¸).
 *   "ip -o -f inet addr show dev <iface>" ??"inet 192.168.0.130/24 ..."
 *
 *   ?¸ì(?…ë ¥):
 *     iface ???€???¸í„°?˜ì´???´ë¦„              [?…ë ¥]
 *     n     ??cidr ë²„í¼ ?¬ê¸°                    [?…ë ¥]
 *   ?¸ì(ì¶œë ¥):
 *     cidr  ??"IP/?„ë¦¬?½ìŠ¤" ë¬¸ì??ë°›ì„ ë²„í¼     [ì¶œë ¥]
 *
 *   ë°˜í™˜: ?±ê³µ 0, ?¤íŒ¨ -1.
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
 * check_vpn: VPN ?¸í„°?˜ì´??ì¡´ì¬ ?¬ë? ê°ì?.
 *
 * ?ë¦¬: ë¦¬ëˆ…??ì»¤ë„?€ ?¤íŠ¸?Œí¬ ?¸í„°?˜ì´?¤ë§ˆ??/sys/class/net/<?´ë¦„>/ ?”ë ‰? ë¦¬ë¥?ë§Œë“ ??
 *   ê·??ˆì˜ ????ª©?¼ë¡œ VPN ?ë³„:
 *   - type: ?¸í„°?˜ì´???˜ë“œ?¨ì–´ ?€??ë²ˆí˜¸. 65534(ARPHRD_NONE) = point-to-point ê°€???°ë„.
 *           ?¼ë°˜ ?´ë”??WiFi = 1, ë£¨í”„ë°?= 772. VPN(OpenVPN/WireGuard/WARP ???€ ?„ë? 65534.
 *   - device: ë¬¼ë¦¬ ?¥ì¹˜ ?°ê²° ?•ë³´. ?¤ì œ ?˜ë“œ?¨ì–´(ens33, wlx...)?????”ë ‰? ë¦¬ ?ˆìŒ.
 *            ê°€???¸í„°?˜ì´??VPN)??ë¬¼ë¦¬ ?¥ì¹˜ ?†ìœ¼?????”ë ‰? ë¦¬ ?†ìŒ.
 *
 * ?ì •: type=65534 AND device ?†ìŒ ??VPN.
 *   ?´ë¦„(tun0, wg0, CloudflareWARP ?? ?˜ë“œì½”ë”© ??????ë¯¸ë˜ VPN???¡í˜.
 *
 * ë°˜í™˜: VPN ?ˆìœ¼ë©?1, ?†ìœ¼ë©?0.
 */
#include <dirent.h>
static int check_vpn() {
    DIR *d = opendir("/sys/class/net");      // ?œìŠ¤???„ì²´ ?¤íŠ¸?Œí¬ ?¸í„°?˜ì´??ëª©ë¡
    if (!d) return 0;

    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;   // ".", ".." ?¤í‚µ

        char path[512];

        // ??type ?½ê¸°: /sys/class/net/<?´ë¦„>/type
        snprintf(path, sizeof path, "/sys/class/net/%s/type", e->d_name);
        FILE *fp = fopen(path, "r");
        if (!fp) continue;                   // ?½ê¸° ?¤íŒ¨ ???¤ìŒ ?¸í„°?˜ì´??
        int type = 0;
        fscanf(fp, "%d", &type);
        fclose(fp);

        if (type != 65534) continue;         // 65534(ARPHRD_NONE) ?„ë‹ˆë©?VPN ?„ë‹˜ ???¤í‚µ

        // ??device ì¡´ì¬ ?•ì¸: /sys/class/net/<?´ë¦„>/device
        //    ë¬¼ë¦¬ ?¥ì¹˜ë©????”ë ‰? ë¦¬ ?ˆìŒ ??VPN ?„ë‹˜
        //    ê°€??VPN)?´ë©´ ?†ìŒ ??VPN ?•ì •
        snprintf(path, sizeof path, "/sys/class/net/%s/device", e->d_name);
        if (access(path, F_OK) != 0) {       // device ?†ìŒ = ê°€??= VPN
            closedir(d);
            return 1;                         // VPN ë°œê²¬
        }
    }

    closedir(d);
    return 0;                                 // ?„ë? ?œíšŒ?ˆëŠ”??VPN ?†ìŒ
}


/*============================================================ MAIN ======================================================*/
int main ()
{
    if (set_socket() == -1) { printf("[Gateway] socket setting failure.\n"); return 1; }

    //?€?´ë¨¸ ?¸íŒ…
    int tfd = timerfd_create(CLOCK_MONOTONIC,0);
    struct itimerspec ts = { .it_interval={30,0}, .it_value={1,0} }; //ì£¼ê¸°, ìµœì´ˆ ?œì‘ ì´?(ì´ˆë‹¨?? ?˜ë…¸ì´??¨ìœ„)
    timerfd_settime(tfd, 0, &ts, NULL); //?€?´ë¨¸???¤ì • ?ìš© ë°??œì‘

    uint64_t exp; //timerfd read ???¬ìš©, ?€?´ë¨¸ ë§Œë£Œ ?Ÿìˆ˜ ì¹´ìš´?? ?¸ë ¸?”ë° ëª»ë°›?˜ì„ ê²½ìš° ì¦ê? ?íƒœë¡?? ì?

    initscr();
    curs_set(0);   // ì»¤ì„œ ?¨ê? (ëª¨ë‹ˆ?°ë§ ?”ë©´ ê¹”ë”?˜ê²Œ)

    int ticks = 0;

    Gateway prev; memset(&prev, 0, sizeof prev);  // ì§ì „ ?„ì†¡ê°?
    char last_sent_time[16] = "--:--:--";         // ë§ˆì?ë§??„ì†¡ ?œê°
    long send_count = 0;                           // ?„ì†¡ ?„ì  ?Ÿìˆ˜
    const char *status = "INIT";                   // ?´ë²ˆ ì£¼ê¸° ?íƒœ

    while(1)
    {
        time_t now = time(NULL);
        struct tm *t = localtime(&now);

        /*===== ê²Œì´?¸ì›¨???˜ì§‘ =====*/
        Gateway gw;
        memset(&gw, 0, sizeof gw); //ì´ˆê¸°??
        strcpy(gw.gw_mac, "none");
        strcpy(gw.subnet, "none");
        //vpn ê´€???¤íŠ¸?Œí¬ ?¸í„°?˜ì´??ì¡´ì¬ ?¬ë? ?•ì¸
        gw.tun0 = check_vpn();

        char gw_ip[64] = "none", iface[32] = "none"; //ens33, wlx...,

        int connected = (get_default_route(gw_ip, sizeof gw_ip, iface, sizeof iface) == 0);
        if (connected)
        {
            get_gw_mac(iface, gw_ip, gw.gw_mac, sizeof gw.gw_mac);
            get_subnet(iface, gw.subnet, sizeof gw.subnet);
        }

        /*===== ë³€???œì—ë§??„ì†¡ =====*/
        int changed = (memcmp(&gw, &prev, sizeof gw) != 0);
        if (changed) {
            DGRAM_Event sent_data;
            memset(&sent_data, 0, sizeof sent_data);
            sent_data.type = GATEWAY;          // ??caafs_struct.h ?•ì¸ ?„ìš”
            sent_data.data.GW = gw;       // ??caafs_struct.h ?•ì¸ ?„ìš”

            sendto(aggregator_sock_fd, &sent_data, sizeof(DGRAM_Event), 0,
                   (struct sockaddr*)&addr, sizeof(addr));

            prev = gw;
            send_count++;
            snprintf(last_sent_time, sizeof last_sent_time, "%02d:%02d:%02d",t->tm_hour, t->tm_min, t->tm_sec);
            status = "SENT (changed)";
        } else {
            status = "skipped (no change)";
        }

        /*========================= ëª¨ë‹ˆ?°ë§ ì¶œë ¥ =========================*/
        clear();
        mvprintw(0, 0, "==================== Gateway Detector ====================");

        //ê°ì?ê¸??´ì•„?ˆìŒ ?•ì¸??
        mvprintw(1, 0, "%02d-%02d %02d:%02d:%02d  alive :%.*s",
                 t->tm_mon+1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec,
                 ticks%12, "||||||||||||");

        // --- ?´ë²ˆ ì£¼ê¸°??ê°ì???ê°?---
        mvprintw(3, 0, "[ DETECTED (this cycle) ]");
        mvprintw(4, 2, "link    : %s", connected ? "connected" : "DISCONNECTED");
        mvprintw(5, 2, "iface   : %s", iface);
        mvprintw(6, 2, "gw_ip   : %s", gw_ip);
        mvprintw(7, 2, "gw_mac  : %s", gw.gw_mac);
        mvprintw(8, 2, "subnet  : %s", gw.subnet);
        mvprintw(9, 2, "tun0    : %d (%s)", gw.tun0, gw.tun0 ? "VPN up" : "none");

        // --- ë§ˆì?ë§‰ìœ¼ë¡??¤ì œ ?„ì†¡??ê°?---
        mvprintw(11, 0, "[ LAST SENT (to aggregator) ]");
        mvprintw(12, 2, "gw_mac  : %s", prev.gw_mac);
        mvprintw(13, 2, "subnet  : %s", prev.subnet);
        mvprintw(14, 2, "tun0    : %d", prev.tun0);
        mvprintw(15, 2, "at      : %s   (total sent: %ld)", last_sent_time, send_count);

        // --- ?´ë²ˆ ì£¼ê¸° ?™ì‘ ?íƒœ ---
        mvprintw(17, 0, "[ STATUS ] %s", status);
        mvprintw(18, 0, "==========================================================");

        refresh();

        ticks++;
        if(ticks > 2000000000) ticks = 0;

        read(tfd,&exp,sizeof(exp)); /* 30sec wait */
    }
    endwin();
}
