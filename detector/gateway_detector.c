#define _POSIX_C_SOURCE 199309L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/timerfd.h>
#include <unistd.h>
#include <dirent.h>

#include <ncurses.h>

#include "caafs_socket.h"
#include "caafs_struct.h"
#include "detector_utils.h"

static int aggregator_sock_fd = -1;
static struct sockaddr_un addr;
static int set_socket(void)
{
    fprintf(stdout, "Gateway detector's set_socket()\n");
    fprintf(stdout, "Gateway sock_path: %s\n", AGGREGATOR_SOCKET);

    aggregator_sock_fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (aggregator_sock_fd < 0) {
        fprintf(stderr, "socket failed: %s\n", strerror(errno));
        return -1;
    }

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", AGGREGATOR_SOCKET);
    return 0;
}

/*============================================================ Gateway ===================================================*/
/* ------------------------------------------------------------
 * run_line: 筌뤿굝議???쎈뻬 ???곗뮆??筌?餓κ쑴??out?????????? 筌뤿굝議??諭?野껉퀗?드첎? 1餓?筌??곗뮆???띻탢???곗뮆???띿쓺 ??쇱젟??紐??곴퐣.
 *   popen ??쎈뻬?誘れ뵭疫꿸껴???る┛?誘⑥뻣??깆젫椰??????⑤끃肉?筌뤴뫁??
 *
 *   ?紐꾩쁽(??낆젾):
 *     cmd ????쎈뻬????筌뤿굝議??얜챷???              [??낆젾]
 *     n   ??out 甕곌쑵????由? fgets揶쎛 筌ㅼ뮆? n-1?癒?춸
 *           ??κ퐣 甕곌쑵????살쒔???쨮 獄쎻뫗?              [??낆젾]
 *   ?紐꾩쁽(?곗뮆??:
 *     out ??筌뤿굝議??곗뮆??筌?餓κ쑴??獄쏆룇??甕곌쑵??         [?곗뮆??
 *
 *   獄쏆꼹?? ?源껊궗 0, ??쎈솭 -1.
 * ------------------------------------------------------------ */
static int run_line(const char *cmd, char *out, size_t n) {
    FILE *fp = popen(cmd, "r");
    if (!fp) return -1;
    int got = (fgets(out, n, fp) != NULL);   // 筌?餓κ쑬彛???뚯벉
    pclose(fp);                              // ?袁⑸땾: ????ъ몵筌??癒?뜚 ?袁⑸땾
    if (!got) return -1;                     // ?곗뮆????곸벉
    out[strcspn(out, "\n")] = '\0';          // 餓???揶쏆뮉六???볤탢 (????겹늺 ???뼓 繹먥뫁彛?
    return 0;
}

/* ------------------------------------------------------------
 * get_default_route: 疫꿸퀡????깆뒭?紐꾨퓠??野껊슣??紐꾩띃??IP + ?紐낃숲??륁뵠???곕뗄??
 *   "ip route show default" ?곗뮆????
 *     default via 192.168.0.1 dev wlx90de... proto dhcp metric 100
 *   ??由??IP(via ?? + iface(dev ??筌?筌믩쵐??
 *   ?紐낃숲??륁뵠??? ??덉읅??곗쨮 ??뚯몵沃샕嚥??醫롪퐨/?얜똻苑?VM筌뤴뫀諭??얜떯?.
 *
 *   ?紐꾩쁽(??낆젾):
 *     ipn   ??gw_ip 甕곌쑵????由?                  [??낆젾]
 *     ifn   ??iface 甕곌쑵????由?                  [??낆젾]
 *   ?紐꾩쁽(?곗뮆??:
 *     gw_ip ??野껊슣??紐꾩띃??IP ?얜챷???곸뱽 獄쏆룇??甕곌쑵??  [?곗뮆??
 *     iface ???紐낃숲??륁뵠????已??獄쏆룇??甕곌쑵??       [?곗뮆??
 *
 *   獄쏆꼹?? ?源껊궗 0, (?怨뚭퍙 ??곸벉/???뼓 ??쎈솭) -1.
 * ------------------------------------------------------------ */
static int get_default_route(char *gw_ip, size_t ipn, char *iface, size_t ifn) {
    char line[256];
    if (run_line("ip route show default 2>/dev/null", line, sizeof line) != 0)
        return -1;  // default route ?癒?퍥揶쎛 ??곸벉 = ?怨뚭퍙 ????

    char ip[64] = {0}, ifc[32] = {0};
    // %63s/%31s: 甕곌쑵????由?1嚥?????쀫립????살쒔???쨮 筌△뫀??
    if (detector_parse_default_route(line, ip, sizeof(ip), ifc, sizeof(ifc)) != 0)
        return -1;  // ??????筌띿쉸??

    snprintf(gw_ip, ipn, "%s", ip);
    snprintf(iface, ifn, "%s", ifc);
    return 0;
}

/* ------------------------------------------------------------
 * get_gw_mac: 野껊슣??紐꾩띃??IP??MAC??ARP 筌?Ŋ??癒?퐣 鈺곌퀬??
 *
 *   [ARP 揶쏄쑬????살구]
 *   ARP = IP 雅뚯눘????MAC 雅뚯눘?????臾볥ご(筌?Ŋ??. 揶쏆늿? 筌띿빘肉?????뻿??롮젻筌?
 *   ?怨? IP??MAC?????툡????랁? 域?野껉퀗?드첎? ?뚣끇瑗?ARP 筌?Ŋ??????貫留?
 *   ?怨뺤뵬??野껊슣??紐꾩띃??? 筌ㅼ뮄?????뻿 疫꿸퀡以????됰선??MAC??筌?쑴?????됱벉.
 *   ?봔???怨뚭퍙 筌욊낱?????쑴堉???됱뱽 ????됰선, ping????甕?癰귣?沅?筌?Ŋ?녺몴?
 *   筌?쑴????=priming) ??쇰뻻 ??덈뮉?? 筌ㅼ뮆? 2????뺣즲.
 *
 *   "ip neigh show <ip> dev <iface>" ?곗뮆????
 *     192.168.0.1 dev wlx... lladdr aa:bb:cc:dd:ee:ff REACHABLE
 *   ??由??lladdr ??17??MAC)??筌믩쵐??
 *
 *   ?紐꾩쁽(??낆젾):
 *     iface  ???????紐낃숲??륁뵠????已?            [??낆젾]
 *     gw_ip  ??野껊슣??紐꾩띃??IP                    [??낆젾]
 *     macn   ??mac 甕곌쑵????由?                   [??낆젾]
 *   ?紐꾩쁽(?곗뮆??:
 *     mac    ??MAC ?얜챷???곸뱽 獄쏆룇??甕곌쑵??          [?곗뮆??
 *
 *   獄쏆꼹?? ?源껊궗 0, ??쎈솭 -1(??釉?mac?? ?紐꾪뀱?봔 疫꿸퀡??첎??醫?).
 * ------------------------------------------------------------ */
static int get_gw_mac(const char *iface, const char *gw_ip, char *mac, size_t macn) {
    char cmd[256], line[256], *p;

    (void)macn; // sscanf ???⑥쥙??%17s)????筌욊낯??沃섎챷沅?????紐꾩쁽 ??????袁る퉸 ?醫?

    for (int attempt = 0; attempt < 2; attempt++)
    {
        snprintf(cmd, sizeof cmd, "ip neigh show %s dev %s 2>/dev/null", gw_ip, iface); //筌뤿굝議??以????얜챷???筌띾슢諭얏묾?

        if (run_line(cmd, line, sizeof line) == 0 && (p = strstr(line, "lladdr")))  //??쎈뻬
        {
            if (sscanf(p, "lladdr %17s", mac) == 1)  // MAC 17??
                return 0;
        }

        // priming: 野껊슣??紐꾩띃??? ??甕?筌〓뗀??ARP 筌?Ŋ??筌?쑴? (-W1 = 1????疫?
        snprintf(cmd, sizeof cmd, "ping -c1 -W1 %s >/dev/null 2>&1", gw_ip);
        if (system(cmd)) { /* ping ??쎈솭??猷???쇱벉 ??뺣즲嚥?筌욊쑵六?*/ }
    }
    return -1;  // 2????뺣즲?癒?즲 MAC 筌???댁벉
}

/* ------------------------------------------------------------
 * get_subnet: ?紐낃숲??륁뵠??쇱벥 IPv4 雅뚯눘???袁ⓥ봺??뚮뮞(癰귣똻???醫륁깈).
 *   "ip -o -f inet addr show dev <iface>" ??"inet 192.168.0.130/24 ..."
 *
 *   ?紐꾩쁽(??낆젾):
 *     iface ???????紐낃숲??륁뵠????已?             [??낆젾]
 *     n     ??cidr 甕곌쑵????由?                   [??낆젾]
 *   ?紐꾩쁽(?곗뮆??:
 *     cidr  ??"IP/?袁ⓥ봺??뚮뮞" ?얜챷???獄쏆룇??甕곌쑵??    [?곗뮆??
 *
 *   獄쏆꼹?? ?源껊궗 0, ??쎈솭 -1.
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
 * check_vpn: VPN ?紐낃숲??륁뵠??鈺곕똻????? 揶쏅Ŋ?.
 *
 * ?癒?봺: ?귐됰듉???뚣끇瑗?? ??쎈뱜??곌쾿 ?紐낃숲??륁뵠??살춳??/sys/class/net/<??已?/ ?遺얠젂?醫듼봺??筌띾슢諭??
 *   域???됱벥 ???????곗쨮 VPN ?癒??
 *   - type: ?紐낃숲??륁뵠????롫굡??λ선 ????甕곕뜇?? 65534(ARPHRD_NONE) = point-to-point 揶쎛???怨뺢섯.
 *           ??곗뺘 ?????WiFi = 1, ?룐뫂遊썼쳸?= 772. VPN(OpenVPN/WireGuard/WARP ???? ?袁? 65534.
 *   - device: ?얠눖???關???怨뚭퍙 ?類ｋ궖. ??쇱젫 ??롫굡??λ선(ens33, wlx...)?????遺얠젂?醫듼봺 ??됱벉.
 *            揶쎛???紐낃숲??륁뵠??VPN)???얠눖???關????곸몵?????遺얠젂?醫듼봺 ??곸벉.
 *
 * ?癒?젟: type=65534 AND device ??곸벉 ??VPN.
 *   ??已?tun0, wg0, CloudflareWARP ?? ??롫굡?꾨뗀逾???????沃섎챶??VPN????レ삋.
 *
 * 獄쏆꼹?? VPN ??됱몵筌?1, ??곸몵筌?0.
 */
#include <dirent.h>
static int check_vpn() {
    DIR *d = opendir("/sys/class/net");      // ??뽯뮞???袁⑷퍥 ??쎈뱜??곌쾿 ?紐낃숲??륁뵠??筌뤴뫖以?
    if (!d) return 0;

    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;   // ".", ".." ??쎄땁

        char path[512];

        // ??type ??꾨┛: /sys/class/net/<??已?/type
        snprintf(path, sizeof path, "/sys/class/net/%s/type", e->d_name);
        FILE *fp = fopen(path, "r");
        if (!fp) continue;                   // ??꾨┛ ??쎈솭 ????쇱벉 ?紐낃숲??륁뵠??
        int type = 0;
        fscanf(fp, "%d", &type);
        fclose(fp);

        if (type != 65534) continue;         // 65534(ARPHRD_NONE) ?袁⑤빍筌?VPN ?袁⑤뻷 ????쎄땁

        // ??device 鈺곕똻???類ㅼ뵥: /sys/class/net/<??已?/device
        //    ?얠눖???關?귨쭖????遺얠젂?醫듼봺 ??됱벉 ??VPN ?袁⑤뻷
        //    揶쎛??VPN)??????곸벉 ??VPN ?類ㅼ젟
        snprintf(path, sizeof path, "/sys/class/net/%s/device", e->d_name);
        if (access(path, F_OK) != 0) {       // device ??곸벉 = 揶쎛??= VPN
            closedir(d);
            return 1;                         // VPN 獄쏆뮄猿?
        }
    }

    closedir(d);
    return 0;                                 // ?袁? ??쀬돳??덈뮉??VPN ??곸벉
}


/*============================================================ MAIN ======================================================*/
int main ()
{
    if (set_socket() == -1) { printf("[Gateway] socket setting failure.\n"); return 1; }

    //???????紐낅샒
    int tfd = timerfd_create(CLOCK_MONOTONIC,0);
    struct itimerspec ts = { .it_interval={30,0}, .it_value={1,0} }; //雅뚯눊由? 筌ㅼ뮇????뽰삂 ??(?λ뜄??? ??롫걗????μ맄)
    timerfd_settime(tfd, 0, &ts, NULL); //?????????쇱젟 ?怨몄뒠 獄???뽰삂

    uint64_t exp; //timerfd read ?????? ??????筌띾슢利???쏅땾 燁삳똻??? ?紐껋죬?遺얜쑓 筌륁궠而??륁뱽 野껋럩??筌앹빓? ?怨밴묶嚥??醫?

    initscr();
    curs_set(0);   // ?뚣끉苑???? (筌뤴뫀??怨뺤춦 ?遺얇늺 繹먮뗀嫄??띿쓺)

    int ticks = 0;

    Gateway prev; memset(&prev, 0, sizeof prev);  // 筌욊낯???袁⑸꽊揶?
    char last_sent_time[16] = "--:--:--";         // 筌띾뜆?筌??袁⑸꽊 ??볦퍟
    long send_count = 0;                           // ?袁⑸꽊 ?袁⑹읅 ??쏅땾
    const char *status = "INIT";                   // ??苡?雅뚯눊由??怨밴묶

    while(1)
    {
        time_t now = time(NULL);
        struct tm *t = localtime(&now);

        /*===== 野껊슣??紐꾩띃????륁춿 =====*/
        Gateway gw;
        memset(&gw, 0, sizeof gw); //?λ뜃由??
        strcpy(gw.gw_mac, "none");
        strcpy(gw.subnet, "none");
        //vpn ?온????쎈뱜??곌쾿 ?紐낃숲??륁뵠??鈺곕똻????? ?類ㅼ뵥
        gw.tun0 = check_vpn();

        char gw_ip[64] = "none", iface[32] = "none"; //ens33, wlx...,

        int connected = (get_default_route(gw_ip, sizeof gw_ip, iface, sizeof iface) == 0);
        if (connected)
        {
            get_gw_mac(iface, gw_ip, gw.gw_mac, sizeof gw.gw_mac);
            get_subnet(iface, gw.subnet, sizeof gw.subnet);
        }

        /*===== 癰궰????뽯퓠筌??袁⑸꽊 =====*/
        int changed = (memcmp(&gw, &prev, sizeof gw) != 0);
        if (changed) {
            DGRAM_Event sent_data;
            memset(&sent_data, 0, sizeof sent_data);
            sent_data.type = GATEWAY;          // ??caafs_struct.h ?類ㅼ뵥 ?袁⑹뒄
            sent_data.data.GW = gw;       // ??caafs_struct.h ?類ㅼ뵥 ?袁⑹뒄

            sendto(aggregator_sock_fd, &sent_data, sizeof(DGRAM_Event), 0,
                   (struct sockaddr*)&addr, sizeof(addr));

            prev = gw;
            send_count++;
            snprintf(last_sent_time, sizeof last_sent_time, "%02d:%02d:%02d",t->tm_hour, t->tm_min, t->tm_sec);
            status = "SENT (changed)";
        } else {
            status = "skipped (no change)";
        }

        /*========================= 筌뤴뫀??怨뺤춦 ?곗뮆??=========================*/
        clear();
        mvprintw(0, 0, "==================== Gateway Detector ====================");

        //揶쏅Ŋ?疫???곷툡??됱벉 ?類ㅼ뵥??
        mvprintw(1, 0, "%02d-%02d %02d:%02d:%02d  alive :%.*s",
                 t->tm_mon+1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec,
                 ticks%12, "||||||||||||");

        // --- ??苡?雅뚯눊由??揶쏅Ŋ???揶?---
        mvprintw(3, 0, "[ DETECTED (this cycle) ]");
        mvprintw(4, 2, "link    : %s", connected ? "connected" : "DISCONNECTED");
        mvprintw(5, 2, "iface   : %s", iface);
        mvprintw(6, 2, "gw_ip   : %s", gw_ip);
        mvprintw(7, 2, "gw_mac  : %s", gw.gw_mac);
        mvprintw(8, 2, "subnet  : %s", gw.subnet);
        mvprintw(9, 2, "tun0    : %d (%s)", gw.tun0, gw.tun0 ? "VPN up" : "none");

        // --- 筌띾뜆?筌띾맩?앮에???쇱젫 ?袁⑸꽊??揶?---
        mvprintw(11, 0, "[ LAST SENT (to aggregator) ]");
        mvprintw(12, 2, "gw_mac  : %s", prev.gw_mac);
        mvprintw(13, 2, "subnet  : %s", prev.subnet);
        mvprintw(14, 2, "tun0    : %d", prev.tun0);
        mvprintw(15, 2, "at      : %s   (total sent: %ld)", last_sent_time, send_count);

        // --- ??苡?雅뚯눊由???덉삂 ?怨밴묶 ---
        mvprintw(17, 0, "[ STATUS ] %s", status);
        mvprintw(18, 0, "==========================================================");

        refresh();

        ticks++;
        if(ticks > 2000000000) ticks = 0;

        read(tfd,&exp,sizeof(exp)); /* 30sec wait */
    }
    endwin();
}
