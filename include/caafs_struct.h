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
#define MAX_CONNECTED_BT 8
#define MAX_BT_SHOW 10
#define BT_NAME_SIZE 248
/* BT 기기를 이 시간(초) 동안 못 보면 표에서 뺀다.
   전송 타이머 10초보다 길어야 한 주기 누락으로 안 빠진다.
   사라짐 반영 = EXPIRE_SEC + 0~10초 */
#define EXPIRE_SEC 20
#define RSSI_THRESHOLD -80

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
/*
 * 공유 메모리에 넣는 주변 WiFi 개수(세기 상위 N개).
 * 값을 바꾸면 api_server.py 의 같은 상수도 바꾸고 make clean 해야 한다.
 */
#define WIFI_CONTEXT_NEEDED 16

/*
 * 이보다 약한 AP 는 공유 메모리로 보내지 않는다(dBm).
 * -80 아래는 스캔마다 잡혔다 안 잡혔다 해서 판정·등록 후보를 흔든다.
 * 감지기 내부 스캔 목록에는 그대로 남는다 — 연결 AP 세기 조회 등은 전체를 본다.
 */
#define WIFI_SIGNAL_FLOOR -80

typedef struct
{
    char bssid[18];
    int signal;
    char ssid[33];
} Wifi;

typedef struct
{
    Wifi Wifis[WIFI_SCAN_MAX];
    Wifi connected_Wifi;
} WifiContext;

/*=============================== GATEWAY ===============================*/

typedef struct
{
    char gw_mac[24];
    char subnet[64];
    int tun0;
} Gateway;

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

/*=============================== SOCKET CONTEXT ===============================*/

typedef enum
{
    BT,
    CONNECTED_BT,
    WIFI,
    CONNECTED_WIFI,
    GATEWAY,
    DEVICE,
    PROCESS
} DetectorType;

typedef struct
{
    DetectorType type;

    time_t timestamp; /*감지기가 이 값을 감지/전송한 시각 (time(NULL))*/

    /*
     * 선택적 꼬리 지연 추적용 상관 정보. 기본 실행에서는 모두 0이며 정책
     * Context 공유 메모리 ABI와는 독립적이다. trace를 켠 뒤에는 detector가
     * event_id와 두 monotonic timestamp를 채우고 aggregator가 그대로 쓴다.
     */
    uint64_t event_id;
    uint64_t detector_event_monotonic_ns;
    uint64_t detector_dgram_monotonic_ns;

    union
    {
        BTDevice bt[MAX_BT_DEVICE];
        BTDevice connected_bt[MAX_CONNECTED_BT];
        Wifi Wifis[WIFI_SCAN_MAX];
        WifiContext wifi_context;
        Wifi connected_Wifi;
        Gateway GW;
        DeviceTable Devices;
        ProcessContext process;
    } data;
} DGRAM_Event;

/*for shared mem between aggregator<->FUSE*/
typedef struct
{
    BTDevice bt[MAX_BT_DEVICE];
    BTDevice connected_bt[MAX_CONNECTED_BT];

    Wifi Wifis[WIFI_CONTEXT_NEEDED];
    Wifi connected_Wifi;

    Gateway GW;
    DeviceTable Devices;
    ProcessSharedContext process;

    /*
     * 감지기별 마지막 문맥 갱신 시각.
     * 해당 문맥 섹션이 갱신될 때만 대응하는 값이 변경된다.
     */
    time_t bt_updated_at;
    time_t connected_bt_updated_at;
    time_t wifi_updated_at;
    time_t connected_wifi_updated_at;
    time_t process_updated_at;
    time_t gateway_updated_at;
    time_t device_updated_at;
} Context;

/*for FUSE -> external helper*/
typedef struct
{
    char ops[20];
    char target_path[512];
} DGRAM_External;

#endif /* CAAFS_STRUCT */
