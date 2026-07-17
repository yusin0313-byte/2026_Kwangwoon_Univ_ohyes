#ifndef CAAFS_STRUCT
#define CAAFS_STRUCT


#include <time.h>
/* 한글 출력 용*/
#include <locale.h>
/*=============================== BT ===============================*/
/*블루투스 용 */
#include <glib.h> /*확장 버전 libc*/
#include <gio/gio.h> /*io 관련*/

/*블루투스 탐색 및 저장용*/
#define MAX_BT_DEVICE 20
#define EXPIRE_SEC 60
#define RSSI_THRESHOLD -80
#define MAX_BT_SHOW 10

#define MAX_CONNECTED_BT 8


/*=============================== WIFI ===============================*/

#include <sys/timerfd.h> // define _POSIX_C_SOURCE 199309L // POSIX.1b (타이머 관련 표준) 활성화 => CLOCK_MONOTONIC용
#include <time.h>
#include <unistd.h>
#include <stdint.h>


#define WIFI_SCAN_LINE_LEN 512
#define WIFI_SCAN_MAX 32 /*max scan wifi num*/
#define WIFI_CONTEXT_NEEDED 5 /*5개만 받기*/

/*=============================== DEVICE ===============================*/

#include <libudev.h> //udev API

#define DEVICE_MAX 64 //최대 감지할 장치 개수
#define MAX_DEV_SHOW 12

/*=============================== BT ===============================*/

typedef struct
{
    gchar mac[18];
    gint16 rssi;
    time_t last_seen;
    char name[32];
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


/*=============================== DEVICE ===============================*/
typedef struct {
    char subsystem[16];   // "usb"/"block"/"drm"/"input"
    char name[64];        // for human to distinguish the device
    char model[64];       // usb:"ven:pro" block:모델명 input:"mouse"/"keyboard" drm:"NULL"
    char serial[64];      // usb/block:개체serial  input:"NULL"  drm:status("connected"등)
    time_t connected_at;  //  for human to distinguish the device
} DeviceInfo; /*장치 하나에 관한 정보들*/


typedef struct {
    DeviceInfo list[DEVICE_MAX];   // 고정 배열, 포인터 금지
    int count;
} DeviceTable; /*장치 들에 대한 정보를 가진 구조체*/

/*=============================== 공통 : 소켓용 데이터 구조체 ===============================*/


typedef enum {BT, CONNECTED_BT,WIFI, CONNECTED_WIFI, GATEWAY, DEVICE} DetectorType;

/*send to aggregator*/
typedef struct
{
    DetectorType type;
    union
    {
        BTDevice bt[MAX_BT_DEVICE];
        BTDevice connected_bt[MAX_CONNECTED_BT];
        Wifi Wifis[WIFI_SCAN_MAX];
        Wifi connected_Wifi; //연결된 wifi,없을 시 '\0'
        Gateway GW;
        DeviceTable Devices;
    } data;
} DGRAM_Event;


/*for shared mem between aggregator<->FUSE*/
typedef struct
{
    BTDevice bt[MAX_BT_DEVICE];
    BTDevice connected_bt[MAX_CONNECTED_BT];
    Wifi Wifis[WIFI_CONTEXT_NEEDED];
    Wifi connected_Wifi; //연결된 wifi,없을 시 '\0'
    Gateway GW;
    DeviceTable Devices;


} Context;

#endif /*CAAFS_STRUCT*/
