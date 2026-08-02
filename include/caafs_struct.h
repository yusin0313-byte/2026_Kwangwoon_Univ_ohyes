#ifndef CAAFS_STRUCT
#define CAAFS_STRUCT

#include <time.h>
#include <glib.h>
#include <gio/gio.h>
#include <sys/timerfd.h>
#include <unistd.h>
#include <stdint.h>
#include <libudev.h>

/* 한글 출력 용*/
#include <locale.h>
/*=============================== BT ===============================*/

#define MAX_BT_DEVICE 20
#define BT_NAME_SIZE 248
#define EXPIRE_SEC 60
#define RSSI_THRESHOLD -80
#define MAX_BT_SHOW 10
#define MAX_CONNECTED_BT 8

typedef struct
{
    gchar mac[18];
    char name[BT_NAME_SIZE];
    gint16 rssi;
    time_t last_seen;
} BTDevice;

/*=============================== WIFI ===============================*/

#define WIFI_SCAN_LINE_LEN 512
#define WIFI_SCAN_MAX 32
#define WIFI_CONTEXT_NEEDED 5

typedef struct
{
    char bssid[18];
    int signal;
    char ssid[33];
} Wifi;

/*=============================== GATEWAY ===============================*/

typedef struct
{
    char gw_mac[24];
    char subnet[64];
    int tun0;
} Gateway;

typedef struct
{
    Wifi Wifis[WIFI_SCAN_MAX];
    Wifi connected_Wifi;
} WifiContext;

/*=============================== PROCESS ===============================*/

#define MAX_PROCESS_CONTEXT 256
#define PROCESS_BATCH_SIZE 32
#define PROCESS_NAME_SIZE 128
#define PROCESS_PATH_SIZE 256

typedef struct
{
    int pid;
    char name[PROCESS_NAME_SIZE];
    char path[PROCESS_PATH_SIZE];
} ProcessInfo;

typedef struct
{
    int count;
    int start_index;
    int total_count;
    int is_last;
    ProcessInfo list[PROCESS_BATCH_SIZE];
} ProcessContext;

typedef struct
{
    int count;
    ProcessInfo list[MAX_PROCESS_CONTEXT];
} ProcessSharedContext;

/*=============================== DEVICE ===============================*/

#define DEVICE_MAX 64
#define MAX_DEV_SHOW 12

typedef struct
{
    char subsystem[16];
    char name[64];
    char model[64];
    char serial[64];
    time_t connected_at;
} DeviceInfo;

typedef struct
{
    DeviceInfo list[DEVICE_MAX];
    int count;
} DeviceTable;

/*=============================== 공통 : 소켓용 데이터 구조체 ===============================*/

typedef enum
{
    BT,
    CONNECTED_BT,
    WIFI,
    CONNECTED_WIFI,
    PROCESS,
    GATEWAY,
    DEVICE
} DetectorType;

typedef struct
{
    DetectorType type;
    time_t timestamp; /*감지기가 이 값을 감지/전송한 시각 (time(NULL))*/

    union
    {
        BTDevice bt[MAX_BT_DEVICE];
        BTDevice connected_bt[MAX_CONNECTED_BT];
        Wifi Wifis[WIFI_SCAN_MAX];
        WifiContext wifi_context;
        Wifi connected_Wifi; //연결된 wifi,없을 시 '\0'
        ProcessContext process;

        Gateway GW;
        DeviceTable Devices;
    } data;

} DGRAM_Event;

/*=============================== 공유메모리 Context ===============================*/

typedef struct
{
    BTDevice bt[MAX_BT_DEVICE];
    BTDevice connected_bt[MAX_CONNECTED_BT];
    Wifi Wifis[WIFI_CONTEXT_NEEDED];
    ProcessSharedContext process;
    Wifi connected_Wifi; //연결된 wifi,없을 시 '\0'
    Gateway GW;
    DeviceTable Devices;

    /*감지기(섹션)별 마지막 갱신 시각. DetectorType 하나당 하나씩,
      문맥(Context) 전체가 아니라 갱신된 섹션의 값만 바뀜.*/
    time_t bt_updated_at;
    time_t connected_bt_updated_at;
    time_t wifi_updated_at;
    time_t connected_wifi_updated_at;
    time_t process_updated_at;
    time_t gateway_updated_at;
    time_t device_updated_at;

} Context;

/*=============================== FUSE -> external helper ===============================*/

typedef struct
{
    char ops[20];
    char target_path[512];
} DGRAM_External;

#endif /* CAAFS_STRUCT */
