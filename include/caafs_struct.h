#ifndef CAAFS_STRUCT
#define CAAFS_STRUCT


#include <time.h>
/*=============================== BT ===============================*/
/*블루투스 용 */
#include <glib.h> /*확장 버전 libc*/
#include <gio/gio.h> /*io 관련*/

/*블루투스 탐색 및 저장용*/
#define MAX_BT_DEVICE 20
#define EXPIRE_SEC 60
#define RSSI_THRESHOLD -80
/*=============================== WIFI ===============================*/

#include <sys/timerfd.h> // define _POSIX_C_SOURCE 199309L // POSIX.1b (타이머 관련 표준) 활성화 => CLOCK_MONOTONIC용
#include <time.h>
#include <unistd.h>
#include <stdint.h>


#define WIFI_SCAN_LINE_LEN 512
#define WIFI_SCAN_MAX 32 /*max scan wifi num*/
#define WIFI_CONTEXT_NEEDED 5 /*5개만 받기*/


/*=============================== BT ===============================*/

typedef struct
{
    gchar mac[18];
    gint16 rssi;
    time_t last_seen;

} BTDevice;


/*=============================== WIFI ===============================*/

typedef struct
{
    char bssid[18];
    int signal;
    char ssid[33];
} Wifi;

/*=============================== Gateway ===============================*/
typedef struct {
    char gw_mac[24];   // 게이트웨이 MAC "aa:bb:cc:dd:ee:ff"
    char subnet[64];   // IP/프리픽스 "192.168.0.130/24"
    int  tun0;         // VPN 인터페이스 존재 0/1
} Gateway;


/*=============================== 공통 : 소켓용 데이터 구조체 ===============================*/


typedef enum {BT, WIFI, GATEWAY} DetectorType;

/*send to aggregator*/
typedef struct
{
    DetectorType type;
    union
    {
        BTDevice bt[MAX_BT_DEVICE];
        Wifi Wifis[WIFI_SCAN_MAX];
        Gateway* GW;
    } data;
} DGRAM_Event;


/*for shared mem between aggregator<->FUSE*/
typedef struct
{
    BTDevice bt[MAX_BT_DEVICE];
    Wifi Wifis[WIFI_CONTEXT_NEEDED];
    Wifi connected_Wifi;
    Gateway* GW;


} Context;

/*for FUSE -> external helper*/
typedef struct
{
    char ops[20];
    char target_path[512];
    // char auth; /*권한?*/
}DGRAM_External;


#endif /*CAAFS_STRUCT*/
