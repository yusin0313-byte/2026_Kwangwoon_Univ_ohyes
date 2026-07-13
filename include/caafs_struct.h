#ifndef CAAFS_STRUCT
#define CAAFS_STRUCT

#include <time.h>
#include <glib.h>
#include <gio/gio.h>
#include <sys/timerfd.h>
#include <unistd.h>
#include <stdint.h>

/*=============================== BT ===============================*/

#define MAX_BT_DEVICE 20
#define EXPIRE_SEC 60
#define RSSI_THRESHOLD -80

typedef struct
{
    gchar mac[18];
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

/*=============================== 공통 : 소켓용 데이터 구조체 ===============================*/

typedef enum { BT, WIFI, PROCESS, GATEWAY } DetectorType;

typedef struct
{
    DetectorType type;
    union
    {
        BTDevice bt[MAX_BT_DEVICE];
        Wifi Wifis[WIFI_SCAN_MAX];
        ProcessContext process;
        Gateway GW;
    } data;
} DGRAM_Event;

/*for shared mem between aggregator<->FUSE*/
typedef struct
{
    BTDevice bt[MAX_BT_DEVICE];
    Wifi Wifis[WIFI_CONTEXT_NEEDED];
    Wifi connected_Wifi;

    ProcessSharedContext process;
    Gateway GW;
} Context;

/*for FUSE -> external helper*/
typedef struct
{
    char ops[20];
    char target_path[512];
} DGRAM_External;

#endif /* CAAFS_STRUCT */
