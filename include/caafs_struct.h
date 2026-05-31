#ifndef CAAFS_STRUCT
#define CAAFS_STRUCT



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


/*=============================== External socket ===============================*/

#define EXT_SOCK_PATH "/tmp/caafs_ext_sock"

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

/*=============================== 공통 : 소켓용 데이터 구조체 ===============================*/


typedef enum {BT, WIFI} DetectorType;

/*send to aggregator*/
typedef struct
{
    DetectorType type;
    union
    {
        BTDevice bt[MAX_BT_DEVICE];
        Wifi Wifis[WIFI_SCAN_MAX];
    } data;
} DGRAM_Event;


/*for shared mem between aggregator<->FUSE*/
typedef struct
{
    BTDevice bt[MAX_BT_DEVICE];
    Wifi Wifis[WIFI_CONTEXT_NEEDED];
    Wifi connected_Wifi;


} Context;

/*for FUSE -> external helper*/
typedef struct
{
    char ops[10];
    char target_path[512];
    // char auth; /*권한?*/
}DGRAM_External;


#endif /*CAAFS_STRUCT*/
