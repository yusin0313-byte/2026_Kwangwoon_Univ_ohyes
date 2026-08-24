#define _POSIX_C_SOURCE 199309L // POSIX.1b (?Ä?¥Î®∏ Í¥Ä???úÏ?) ?úÏÑ±??

#include <stdio.h>
#include <stdlib.h>
#include <string.h> /*strrchr(?êÎ•¥Í∏?, snprintf(?§Ìä∏Îß?ÎßåÎì§Í∏?*/
#include <errno.h>

#include <ctype.h> /* isalpha (ANSI?úÍ±∞??*/

#include "caafs_socket.h" /*socket headers and name*/

#include "caafs_struct.h" /*Wifi*/

#include <ncurses.h> /*Î™®Îãà?∞ÎßÅ??Ï∂úÎ†•*/

/*============================ socket =============================*/
/* socket for sending data*/
int aggregator_sock_fd = -1;
struct sockaddr_un addr;
int set_socket()
{
    fprintf(stdout,"WIFI detector's set_socket()\n");

    /* Í≤ΩÎ°ú ?ùÏÑ±*/
    fprintf(stdout,"WIFI sock_path: %s\n",AGGREGATOR_SOCKET);

    /*?åÏºì ÎßåÎì§Í∏?/
    /*sock_fd setting*/
    aggregator_sock_fd = socket(AF_UNIX,SOCK_DGRAM,0);

    /*Î™©Ï†ÅÏßÄ ?§Ï†ï*/
    addr.sun_family = AF_UNIX; /*Unix domain socket?ÑÏùÑ Î™ÖÏãú*/
    strcpy(addr.sun_path,AGGREGATOR_SOCKET); /*set socket path*/
    return 0;
}


/*============================================================ Wifi ===================================================*/
/*?†Ìò∏ ?∏Í∏∞ Í∏∞Ï? ÎπÑÍµê?¥Ï£º???®Ïàò*/
int cmp(const void *a, const void *b) {
    return ((Wifi*)b)->signal - ((Wifi*)a)->signal;
}

int scan_wifi(Wifi* Wifis)
{
    system("wpa_cli scan > /dev/null 2>&1");  // ?§Ï∫î ÏßÅÏ†ë ?∏Î¶¨Í±? Ï∂úÎ†• Í≤∞Í≥º???†Î¶¨Í∏?
    sleep(5);                // ?ÑÎ£å ?ÄÍ∏?

    FILE* fp = popen("wpa_cli scan_results","r");/* ?§Ï∫î Í≤∞Í≥º ?ªÍ∏∞*/
    if(!fp){printf("popen failure.\n"); return -1;}

    char line[ WIFI_SCAN_LINE_LEN ] = {0};

        /*Ï≤???Ï§?skip*/
    fgets(line, sizeof(line),fp);
    fgets(line, sizeof(line),fp);

    int n = 0;
    while (n < WIFI_SCAN_MAX && fgets(line, sizeof(line), fp)) {
        Wifi ap = {0};
        int freq;
        sscanf(line, "%17s %d %d %*s %32[^\n]", ap.bssid, &freq, &ap.signal, ap.ssid);
        Wifis[n] = ap;
        n++;
    }

    pclose(fp);
    qsort(Wifis,n,sizeof(Wifi),cmp);

    int printcounter = n >= 5 ? 5 : n;
    mvprintw(1,0,"============================== [WIFI] ==============================");
    for (size_t i = 0; i < printcounter; i++)
    {
        mvprintw(i+2,0,"[WIFI] BSSID: %s, %d dBm, SSID: %s\n", Wifis[i].bssid,Wifis[i].signal,Wifis[i].ssid);
    }
    mvprintw(printcounter+2,0,"====================================================================");

    refresh();

    return n; /* ?§Ï∫î ????ÎßåÌÅº Î¶¨ÌÑ¥*/
}

int get_connected_wifi(Wifi* out)
{
    FILE* fp = popen("wpa_cli status", "r");
    if(!fp) return -1;

    char line[256]; int connected = 0;
    Wifi w = {0}; w.signal = 0;

    while(fgets(line,sizeof(line),fp))
    {
        if(!strncmp(line,"bssid=",6)) //Î™ÖÎ†π??Ï∂úÎ†•Î¨?Ï§??ºÏπò?òÎäî Î∂ÄÎ∂?Ï∂îÏ∂ú
            sscanf(line+6,"%17s",w.bssid);
        else if(!strncmp(line,"ssid=",5))
            sscanf(line+5,"%32[^\n]",w.ssid);
        else if(!strncmp(line,"wpa_state=COMPLETED",19)) connected=1;
    }
    pclose(fp);

    if(!connected) return -1;
    *out = w;
    return 0;

}

/* sudo ./wifi_detectorÎ°??§Ìñâ*/
int scan_connected_wifi(Wifi* connected_wifi, Wifi* scanned_wifis, int scanned_count)
{
    memset(connected_wifi, 0, sizeof(Wifi));

    FILE* fp = popen("wpa_cli status 2>/dev/null", "r");
    if (!fp) return -1;

    char line[WIFI_SCAN_LINE_LEN] = {0};
    char bssid[sizeof(connected_wifi->bssid)] = {0};
    char ssid[sizeof(connected_wifi->ssid)] = {0};

    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, "bssid=", 6) == 0) {
            sscanf(line + 6, "%17s", bssid);
        } else if (strncmp(line, "ssid=", 5) == 0) {
            sscanf(line + 5, "%32[^\n]", ssid);
        }
    }

    pclose(fp);

    if (bssid[0] == '\0') return 0;

    snprintf(connected_wifi->bssid, sizeof(connected_wifi->bssid), "%s", bssid);
    snprintf(connected_wifi->ssid, sizeof(connected_wifi->ssid), "%s", ssid);

    for (int i = 0; i < scanned_count; i++) {
        if (strcmp(scanned_wifis[i].bssid, bssid) == 0) {
            connected_wifi->signal = scanned_wifis[i].signal;
            if (connected_wifi->ssid[0] == '\0') {
                snprintf(connected_wifi->ssid, sizeof(connected_wifi->ssid), "%s", scanned_wifis[i].ssid);
            }
            return 1;
        }
    }

    connected_wifi->signal = 1;
    return 1;
}

int main ()
{
    int sock_create_ret = set_socket();
    if(sock_create_ret == -1) { printf("[WIFI] socket setting failure.\n"); return 1;}


    int tfd = timerfd_create(CLOCK_MONOTONIC,0);
    struct itimerspec ts = { .it_interval={30,0}, .it_value={30,0} };
    timerfd_settime(tfd, 0, &ts, NULL);


    Wifi Wifis[WIFI_SCAN_MAX] = {0};


    scan_wifi(Wifis);
    uint64_t exp;

    initscr(); /* ncurses(Î™®Îãà?∞ÎßÅ?îÎ©¥) ?úÏûë*/

    int ticks = 0;
    /* 30Ï¥?ÎßàÎã§ wifi ?§Ï∫î Í≤∞Í≥º ?ªÍ∏∞ ( wpa ?§Ï†ï?ºÎ°ú 30Ï¥?ÎßàÎã§ refresh ?òÍ≤å ?¨Ï†Ñ ?§Ï†ï ?ÑÏöî)*/
    while(1)
    {
        /* Î™®Îãà?∞ÎßÅ ??Ï∂úÎ†•, ?ëÎèô ?¨Î? ?ïÏù∏??/
        struct tm *t = localtime(&(time_t){time(NULL)});
        mvprintw(0, 0, "%02d-%02d %02d:%02d:%02d  WIFI event :%.*s", t->tm_mon+1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec, ticks%20, "||||||||||||");
        ticks++;
        if(ticks > 2000000000) ticks = 0;
        refresh();

        /*?ΩÏ? wifi ?òÎ? Î∞òÌôò*/
        int n = scan_wifi(Wifis);
        if( n == -1) /* wifi scan failed.*/
        {
            return 1;
        }

        /*?ÑÏÜ°*/
        DGRAM_Event sent_data = {0};
        sent_data.type = WIFI;
        sent_data.timestamp = time(NULL);
        int copy_count = n > WIFI_SCAN_MAX ? WIFI_SCAN_MAX : n;
        memcpy(sent_data.data.wifi_context.Wifis, Wifis, sizeof(Wifi) * copy_count);
        scan_connected_wifi(&sent_data.data.wifi_context.connected_Wifi, Wifis, copy_count);

        sendto(aggregator_sock_fd,&sent_data,sizeof(DGRAM_Event),0,(struct sockaddr*)&addr, sizeof(addr));

        /*?∞Í≤∞??wifi ?ÑÏÜ°*/
        DGRAM_Event connected_wifi = {0};
        connected_wifi.type = CONNECTED_WIFI;
        connected_wifi.timestamp = time(NULL);

        if(get_connected_wifi(&connected_wifi.data.connected_Wifi) !=0) //?∞Í≤∞??WIFI ?ªÍ∏∞
        {
            memset(&connected_wifi.data.connected_Wifi,0,sizeof(Wifi)); //?∞Í≤∞??AP?ÜÏùÑ ??0?ºÎ°ú set
        }

        /*Î™®Îãà?∞ÎßÅ ??Í∞?Ï∂úÎ†•*/
        /*?∞Í≤∞ AP ?îÎ©¥ Ï∂úÎ†•*/
        mvprintw(9,0,"===================== [CONNECTED WIFI] =====================");
        if(connected_wifi.data.connected_Wifi.bssid[0] == '\0')
            mvprintw(10,0,"(not connected)");
        else
            mvprintw(10,0,"  BSSID: %s, SSID: %s",
                connected_wifi.data.connected_Wifi.bssid,
                connected_wifi.data.connected_Wifi.ssid);
        refresh();

        sendto(aggregator_sock_fd,&connected_wifi,sizeof(DGRAM_Event),0,(struct sockaddr*) &addr, sizeof(addr));




        read(tfd,&exp,sizeof(exp)); /*30sec wait*/

    }
    endwin();
}





/*
Î™ÖÎ†π?¥Î°ú ?§Ï∫î??Í≤∞Í≥º ?àÏãú

user@user-virtual-machine:~/CAAFS$ sudo wpa_cli scan_results
Selected interface 'wlxfc23cdf565fc'
bssid / frequency / signal level / flags / ssid
0c:96:cd:bc:60:e2       5240    -56     [WPA-PSK-CCMP][WPA2-PSK-CCMP][WPS][ESS][FILS]   KT_GiGA_5G_60DF
12:96:cd:bc:60:e2       5240    -56     [WPA2-PSK-CCMP][ESS][FILS]      KT_GiGA_Mesh_60DF
1e:96:cd:bc:60:e2       5240    -56     [WPA-PSK-CCMP+TKIP][WPA2-PSK-CCMP+TKIP][WPS][ESS][FILS]
38:f4:5e:1d:67:20       5765    -61     [WPA-PSK-CCMP][WPA2-PSK-CCMP][WPS][ESS] KT_GiGA_5G_671C
3a:f4:5e:4d:67:1f       5765    -61     [WPA-PSK-CCMP][WPA2-PSK-CCMP][WPS][ESS]
1c:ec:72:24:60:d0       5240    -70     [WPA2-PSK-CCMP][WPS][ESS]       KT_GiGA_Mesh_60DF
50:46:ae:c1:64:69       2432    -48     [WPA-PSK-CCMP][WPA2-PSK-CCMP][WPS][ESS] KT_GiGA_6465
12:96:cd:bc:60:e3       2432    -60     [WPA2-PSK-CCMP][ESS][FILS]      KT_GiGA_Mesh_60DF
0c:96:cd:bc:60:e3       2432    -60     [WPA-PSK-CCMP][WPA2-PSK-CCMP][WPS][ESS][FILS]   KT_GiGA_60DF
1c:ec:72:04:33:9f       2432    -62     [WPA-PSK-CCMP][WPA2-PSK-CCMP][WPS][ESS] KT_GiGA_339C
12:09:a5:40:38:cf       2457    -68     [WPA2-PSK-CCMP][ESS]
50:46:ae:c1:64:68       5240    -80     [WPA-PSK-CCMP][WPA2-PSK-CCMP][WPS][ESS] KT_GiGA_5G_6465
38:f4:5e:1d:67:1f       2452    -78     [WPA-PSK-CCMP][WPA2-PSK-CCMP][WPS][ESS] KT_GiGA_671C
04:09:a5:40:38:ce       5745    -79     [WPA2-PSK-CCMP][WPS][ESS]       SK_WiFiGIGA38CC_5G
da:e3:5e:e8:cc:f4       2462    -74     [WPA2-PSK-CCMP][ESS]    [LG_CookTop]ccf4
1c:ec:72:04:33:a0       5805    -84     [WPA-PSK-CCMP][WPA2-PSK-CCMP][WPS][ESS] KT_GiGA_5G_339C
22:ec:72:04:33:a0       5805    -85     [WPA-PSK-CCMP][WPA2-PSK-CCMP][ESS]
22:09:a5:40:38:ce       5745    -79     [WPA2-PSK-CCMP][ESS]
04:09:a5:40:38:cf       2457    -72     [WPA2-PSK-CCMP][WPS][ESS]       SK_WiFiGIGA38CC_2.4G
1c:39:29:0e:9f:d8       2462    -76     [WPA2-PSK-CCMP][WPS][ESS]       AT_401_RAC_056905_WW_9fd8
0c:96:cd:03:38:65       2452    -84     [WPA2-PSK-CCMP][WPS][ESS]       SK_WiFiGIGA3862_2.4G
62:46:ae:c1:64:68       5240    -80     [WPA-PSK-CCMP+TKIP][WPA2-PSK-CCMP+TKIP][WPS][ESS]
b4:a9:4f:5c:4b:26       2447    -78     [WPA-PSK-CCMP+TKIP][WPA2-PSK-CCMP+TKIP][WPS][ESS]       KT_GiGA_2G_Wave2_4B22
1c:39:29:16:1b:1b       2462    -82     [WPA2-PSK-CCMP][WPS][ESS]       AT_401_PAC_910604_WW_1b1b

*/








