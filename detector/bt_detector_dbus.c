#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <locale.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <time.h>

#include <glib.h>
#include <gio/gio.h>
#include <ncurses.h>

#include "caafs_socket.h"
#include "caafs_struct.h"
#include "tail_latency_trace.h"

#define MAX_DEVICE 256

static BTDevice table[MAX_DEVICE];
static int table_size = 0;

static BTDevice connected[MAX_CONNECTED_BT];
static int connected_size = 0;

static GDBusConnection *conn = NULL;
static int tick = 0;

/* N45 — 어댑터 상태를 매 주기 직접 확인하기 위한 전역 */
static gchar *adapter_path = NULL;                 /* 어댑터 D-Bus 경로 (hci0 → hci1 바뀌면 다시 찾음) */
static const char *adapter_status = "checking";    /* TUI 표시용 상태 (ncurses 와이드 미지원이라 영어) */
static char adapter_addr[18] = "?";                /* 어댑터(동글) 자체 MAC — 어느 동글인지 구분 */
static char adapter_modalias[64] = "";             /* USB 제조사·제품 번호 (usb:vXXXXpXXXX…) */
static int tui_started = 0;                        /* initscr() 뒤면 1 — stderr 출력이 화면을 깨므로 안 찍음 */
#define BT_DBUS_TIMEOUT_MS 2000                    /* 동기 호출 상한 2초 (기본 -1 은 25초라 타이머가 멈춤) */

/* N49 — BlueZ 는 Discovering=yes 인데 컨트롤러가 광고 보고를 멈추는 경우가 있다(2026-11-10 VM 실측).
   Discovering 만 보면 "주변에 아무도 없음" 을 계속 보내게 되므로, 실제 기기 이벤트가 끊긴 시간을 따로 잰다 */
#define BT_SILENCE_SEC 30                          /* 탐색 중인데 이 시간 동안 기기 이벤트 0 이면 정체 */
#define BT_POWER_CYCLE_MIN_SEC 300                 /* 전원 껐다 켜기 최소 간격 (연결 기기가 끊기므로) */
static time_t last_scan_event = 0;                 /* 마지막 Device1 측정 이벤트 시각 (0 = 기준 없음) */
static int silence_stage = 0;                      /* 0 정상, 1 이상 = 정체 복구 중 */
static time_t stage_at = 0;                        /* 마지막 복구 시도 시각 */
static time_t last_power_cycle = 0;                /* 마지막 전원 껐다 켠 시각 */

static int aggregator_sock_fd = -1;
static struct sockaddr_un addr;

static int scan_connected(void);                   /* 0 성공, -1 실패 */
static gchar *find_adapter_path(GDBusConnection *connection);           /* 어댑터 경로 찾기 */
static int query_adapter_state(gboolean *powered, gboolean *discovering); /* 0 성공, -1 실패 */
static int start_discovery(void);                  /* 0 성공, -1 실패 */
static void stop_discovery(void);                  /* N49 — 실패 무시 */
static int set_adapter_powered(gboolean on);       /* N49 — 0 성공, -1 실패 */

static int set_socket(void)
{
    fprintf(stdout, "BT detector's set_socket()\n");
    fprintf(stdout, "BT sock_path: %s\n", AGGREGATOR_SOCKET);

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

static int send_top20(void)
{
    if (aggregator_sock_fd == -1) {
        return -1;
    }

    DGRAM_Event dgram;
    memset(&dgram, 0, sizeof(dgram));
    dgram.type = BT;
    dgram.timestamp = time(NULL);
    /* 유효 개수만 복사한다. table 에서 장치를 뺄 때(중복 정리·EXPIRE_SEC 만료)
       마지막 원소를 끌어와 덮고 table_size 만 줄이므로, table[table_size] 이후
       슬롯에는 옛 데이터가 그대로 남는다. 그걸 같이 실어 보내면 소비자가
       유효한 장치로 읽는다 — 소비자는 모두 rssi == 0 을 "목록 끝" 으로 보기
       때문이다(policy_eval.c, api_server.py, context_aggregator.c).
       위에서 dgram 을 0 으로 초기화했으므로 valid 이후는 rssi == 0 이 되어
       소비자가 정확히 거기서 멈춘다.
       MAX_BT_DEVICE 로 한 번 더 자르는 이유: table 은 MAX_DEVICE(256) 칸인데
       전송 버퍼는 MAX_BT_DEVICE(20) 칸이다. */
    int valid = table_size < MAX_BT_DEVICE ? table_size : MAX_BT_DEVICE;
    memcpy(dgram.data.bt, table, sizeof(BTDevice) * valid);
    tail_trace_prepare_dgram(&dgram, tail_trace_monotonic_ns());

    int ret = sendto(aggregator_sock_fd, &dgram, sizeof(dgram), 0,
        (struct sockaddr *)&addr, sizeof(addr));

    if (ret < 0) {
        switch (errno) {
            case ENOENT:
                fprintf(stderr, "sendto: aggregator socket not found\n");
                break;
            case ECONNREFUSED:
                fprintf(stderr, "sendto: aggregator connection refused\n");
                break;
            case EMSGSIZE:
                fprintf(stderr, "sendto: message too large\n");
                break;
            default:
                fprintf(stderr, "sendto failed: %s\n", strerror(errno));
                break;
        }
        return -1;
    }

    return 0;
}

static int send_connected(void)
{
    if (aggregator_sock_fd == -1) {
        return -1;
    }

    for (int i = connected_size; i < MAX_CONNECTED_BT; i++) {
        connected[i].mac[0] = '\0';
    }

    DGRAM_Event dgram;
    memset(&dgram, 0, sizeof(dgram));
    dgram.type = CONNECTED_BT;
    dgram.timestamp = time(NULL);
    memcpy(dgram.data.connected_bt, connected, sizeof(BTDevice) * MAX_CONNECTED_BT);
    tail_trace_prepare_dgram(&dgram, tail_trace_monotonic_ns());

    int ret = sendto(aggregator_sock_fd, &dgram, sizeof(dgram), 0,
        (struct sockaddr *)&addr, sizeof(addr));

    if (ret < 0) {
        fprintf(stderr, "send_connected failed: %s\n", strerror(errno));
        return -1;
    }

    return 0;
}

/* 기기 이름(Alias)을 BlueZ 에 직접 묻는다.
   이미 BlueZ 가 아는 기기(페어링한 폰 등)는 InterfacesAdded 가 안 오고 RSSI 변화만 와서
   이름을 받을 기회가 없다 — 그래서 표에 이름이 비어 있으면 한 번 묻는다.
   Alias 는 이름 없는 기기도 "AA-BB-…" 꼴로 늘 있다. 실패하면 빈칸 그대로 */
static void fetch_device_alias(const gchar *mac, char *name, size_t name_size)
{
    gchar path[128];                                           /* 기기 객체 경로 */
    snprintf(path, sizeof(path), "%s/dev_%s", adapter_path, mac);   /* …/hci0/dev_AA:BB:… */
    for (gchar *p = strrchr(path, '/'); p && *p; p++) {        /* 마지막 조각만 */
        if (*p == ':') *p = '_';                               /* AA:BB → AA_BB (BlueZ 경로 형식) */
    }

    GError *err = NULL;                                        /* 호출 오류 */
    GVariant *reply = g_dbus_connection_call_sync(conn,
        "org.bluez", path,                                     /* 대상: 그 기기 */
        "org.freedesktop.DBus.Properties", "Get",              /* 속성 하나 조회 */
        g_variant_new("(ss)", "org.bluez.Device1", "Alias"),   /* 기기 인터페이스의 Alias */
        G_VARIANT_TYPE("(v)"),                                 /* 응답: variant 하나 */
        G_DBUS_CALL_FLAGS_NONE, BT_DBUS_TIMEOUT_MS, NULL, &err);   /* 2초 상한 */
    if (err) {                                                 /* 기기 객체 없음 등 */
        g_error_free(err);                                     /* 오류 해제 */
        return;                                                /* 빈칸 그대로 */
    }

    GVariant *value;                                           /* Alias 값 */
    g_variant_get(reply, "(v)", &value);                       /* 튜플에서 꺼냄 */
    if (g_variant_is_of_type(value, G_VARIANT_TYPE_STRING)) {  /* 문자열일 때만 */
        snprintf(name, name_size, "%s", g_variant_get_string(value, NULL));   /* 복사 */
    }
    g_variant_unref(value);                                    /* 해제 */
    g_variant_unref(reply);                                    /* 해제 */
}

static void update_device(const gchar *mac, gint16 rssi, const gchar *name)
{
    if (rssi == 0 || rssi == 127 || rssi < RSSI_THRESHOLD) {
        return;
    }

    for (int i = 0; i < table_size; i++) {
        if (strcmp(table[i].mac, mac) == 0) {
            table[i].rssi = rssi;
            table[i].last_seen = time(NULL);
            if (name && name[0] != '\0') {
                snprintf(table[i].name, sizeof(table[i].name), "%s", name);
            } else if (table[i].name[0] == '\0') {                 /* 아직 이름 없음 */
                fetch_device_alias(mac, table[i].name, sizeof(table[i].name));   /* BlueZ 에 물어 채움 */
            }
            return;
        }
    }

    if (table_size < MAX_DEVICE) {
        snprintf(table[table_size].mac, sizeof(table[table_size].mac), "%s", mac);
        table[table_size].rssi = rssi;
        table[table_size].last_seen = time(NULL);
        if (name && name[0] != '\0') {
            snprintf(table[table_size].name, sizeof(table[table_size].name), "%s", name);
        } else {
            table[table_size].name[0] = '\0';                      /* 일단 비우고 */
            fetch_device_alias(mac, table[table_size].name,
                sizeof(table[table_size].name));                   /* BlueZ 에 물어 채움 */
        }
        table_size++;
    }
}

static void remove_device(const gchar *mac)
{
    for (int i = 0; i < table_size; i++) {
        if (strcmp(table[i].mac, mac) == 0) {
            table[i] = table[table_size - 1];
            table_size--;
            return;
        }
    }
}

static int compare_rssi(const void *a, const void *b)
{
    const BTDevice *da = (const BTDevice *)a;
    const BTDevice *db = (const BTDevice *)b;
    return db->rssi - da->rssi;
}

static gboolean on_timer(gpointer user_data)
{
    (void)user_data;

    /* N45 — timestamp 는 "보낸 시각" 이라 BT 를 끈 채 빈 목록을 보내면
       "주변에 아무도 없음" 으로 판정된다. 탐색 중일 때만 보내고, 아니면
       안 보내 갱신 시각을 멈춘다 → 신선도 검사(30초)가 차단한다.
       측정 못 한 동안의 목록은 버린다 — 다시 켰을 때 끄기 전 기기가 "있음" 으로 나가지 않게 */
    gboolean powered = FALSE;                          /* 어댑터 전원 */
    gboolean discovering = FALSE;                      /* 어댑터 탐색 중 여부 */
    int send_bt = 0;                                   /* 이번 주기에 주변 목록을 보낼지 */

    if (query_adapter_state(&powered, &discovering) < 0) {   /* 조회 실패 = 어댑터 없음 */
        table_size = 0;                                /* 측정 불가 — 목록 버림 */
        last_scan_event = 0;                           /* N49 — 탐색 재개 때부터 다시 셈 */
        g_free(adapter_path);                          /* 옛 경로 해제 */
        adapter_path = find_adapter_path(conn);        /* 다시 꽂으면 hci1 일 수 있어 다시 찾음 */
        adapter_status = "NOT FOUND - not sending";    /* 화면 표시 */
    } else if (!powered) {                             /* 전원 꺼짐 (bluetoothctl power off·rfkill) */
        table_size = 0;                                /* 측정 불가 — 목록 버림 */
        last_scan_event = 0;                           /* N49 — 탐색 재개 때부터 다시 셈 */
        adapter_status = "POWERED OFF - not sending";  /* 화면 표시 */
    } else if (!discovering) {                         /* 켜졌는데 탐색 멈춤 (다시 켬·bluetoothd 재시작) */
        table_size = 0;                                /* 멈춰 있던 동안의 목록 버림 */
        last_scan_event = 0;                           /* N49 — 탐색 재개 때부터 다시 셈 */
        adapter_status = (start_discovery() == 0)      /* 탐색 재시작 시도 */
            ? "discovery restarted - sending from next tick"   /* 성공 — 다음 주기부터 전송 */
            : "discovery retry failed - not sending";          /* 실패 — 다음 주기에 또 시도 */
    } else {                                           /* 켜짐 + 탐색 중 */
        time_t t0 = time(NULL);                        /* 지금 */
        if (last_scan_event == 0) {                    /* 탐색 막 확인 — 여기서부터 셈 */
            last_scan_event = t0;
        }
        if (t0 - last_scan_event < BT_SILENCE_SEC) {   /* 기기 이벤트 들어오는 중 = 정상 */
            silence_stage = 0;                         /* 복구 단계 초기화 */
            adapter_status = "discovering";            /* 화면 표시 */
            send_bt = 1;                               /* 정상 — 전송 */
        } else {                                       /* N49 — Discovering 인데 보고 0 = 측정 불가 */
            table_size = 0;                            /* 목록 버림, 전송 안 함 → 30초 뒤 CONTEXT_TIMEOUT */
            if (silence_stage == 0) {                  /* 1차: 탐색 껐다 다시 걸기 */
                stop_discovery();                      /* 이미 탐색 중이면 Start 가 무시되므로 먼저 끔 */
                start_discovery();                     /* 다시 시작 */
                silence_stage = 1;
                stage_at = t0;
                adapter_status = "NO EVENTS 30s - scan restarted, not sending";
            } else if (t0 - stage_at >= BT_SILENCE_SEC /* 1차 뒤에도 30초 조용 */
                    && (last_power_cycle == 0
                        || t0 - last_power_cycle >= BT_POWER_CYCLE_MIN_SEC)) {   /* 5분 간격 제한 */
                set_adapter_powered(FALSE);            /* 2차: 전원 껐다 켜기 (실측 복구 방법) */
                set_adapter_powered(TRUE);             /* 다음 주기에 !discovering 분기가 탐색을 다시 건다 */
                last_power_cycle = t0;
                silence_stage = 2;
                stage_at = t0;
                adapter_status = "NO EVENTS - power cycled, not sending";
            } else {                                   /* 대기 중 (다음 복구까지) */
                adapter_status = "NO EVENTS - not sending";
            }
        }
    }

    time_t now = time(NULL);
    for (int i = 0; i < table_size; ) {
        if (now - table[i].last_seen > EXPIRE_SEC) {
            table[i] = table[table_size - 1];
            table_size--;
        } else {
            i++;
        }
    }

    qsort(table, table_size, sizeof(BTDevice), compare_rssi);

    erase();

    time_t current = time(NULL);
    struct tm *t = localtime(&current);
    if (t) {
        mvprintw(0, 0, "%02d-%02d %02d:%02d:%02d",
            t->tm_mon + 1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec);
    }

    mvprintw(1, 0, "adapter %s %s %s: %s",            /* N45 — 어댑터 상태 줄 (아래 행은 전부 +1) */
        adapter_path, adapter_addr, adapter_modalias, adapter_status);   /* 경로·동글 MAC·USB 번호·상태 */

    int top = table_size < MAX_BT_DEVICE ? table_size : MAX_BT_DEVICE;
    mvprintw(2, 0, "==================== top %d ====================", top);
    for (int i = 0; i < top; i++) {
        mvprintw(i + 3, 0, "%d. [%s] MAC: %s, RSSI: %d dBm, last seen: %lld",
            i + 1, table[i].name, table[i].mac, table[i].rssi,
            (long long)table[i].last_seen);
    }
    mvprintw(top + 3, 0, "================================================");

    int connected_ok = (scan_connected() == 0);       /* 연결 목록 조회 성공 여부 */

    mvprintw(top + 5, 0, "============ CONNECTED BT (%d) ============", connected_size);
    for (int i = 0; i < connected_size; i++) {
        mvprintw(top + 6 + i, 0, "CONN. [%s] MAC: %s, last seen: %lld",
            connected[i].name, connected[i].mac, (long long)connected[i].last_seen);
    }

    refresh();

    if (send_bt && send_top20() == -1) {               /* 탐색 중일 때만 전송 (N45) */
        endwin();
        fprintf(stderr, "[on_timer] send_top20 failed.\n");
        exit(1);
    }

    if (connected_ok) {                                /* 조회 실패면 옛 목록이라 안 보냄 */
        send_connected();                              /* 어댑터가 꺼져도 보냄 — 연결이 실제로 없으니 빈 목록이 사실 */
    }
    return G_SOURCE_CONTINUE;
}

static void extract_mac(const gchar *object_path, gchar *mac, gsize mac_size)
{
    const gchar *dev = strrchr(object_path, '/');
    if (!dev || strncmp(dev + 1, "dev_", 4) != 0) {
        snprintf(mac, mac_size, "unknown");
        return;
    }

    const gchar *p = dev + 5;
    snprintf(mac, mac_size,
        "%c%c:%c%c:%c%c:%c%c:%c%c:%c%c",
        p[0], p[1], p[3], p[4], p[6], p[7],
        p[9], p[10], p[12], p[13], p[15], p[16]);
}

static void copy_device_name(GVariant *device, char *name, size_t name_size)
{
    GVariant *value = g_variant_lookup_value(device, "Alias", NULL);
    if (!value) {
        value = g_variant_lookup_value(device, "Name", NULL);
    }

    if (value) {
        snprintf(name, name_size, "%s", g_variant_get_string(value, NULL));
        g_variant_unref(value);
    } else {
        name[0] = '\0';
    }
}

static int scan_connected(void)                    /* 0 성공, -1 실패 */
{
    GError *err = NULL;
    GVariant *reply = g_dbus_connection_call_sync(conn,
        "org.bluez", "/",
        "org.freedesktop.DBus.ObjectManager",
        "GetManagedObjects",
        NULL,
        G_VARIANT_TYPE("(a{oa{sa{sv}}})"),
        G_DBUS_CALL_FLAGS_NONE,
        BT_DBUS_TIMEOUT_MS,                        /* -1(25초) → 2초 */
        NULL,
        &err);

    if (err) {
        /* 실패하면 옛 connected 목록이 남는다 — 호출자가 전송을 건너뛴다 */
        g_error_free(err);                         /* 오류 해제 */
        return -1;                                 /* 실패 알림 */
    }

    connected_size = 0;

    GVariant *objs;
    g_variant_get(reply, "(@a{oa{sa{sv}}})", &objs);

    GVariantIter it;
    const gchar *path;
    GVariant *ifaces;
    g_variant_iter_init(&it, objs);

    while (g_variant_iter_next(&it, "{&o@a{sa{sv}}}", &path, &ifaces)) {
        GVariant *device = g_variant_lookup_value(ifaces, "org.bluez.Device1", NULL);
        if (device) {
            gboolean is_connected = FALSE;
            GVariant *connected_value = g_variant_lookup_value(device, "Connected", NULL);
            if (connected_value) {
                is_connected = g_variant_get_boolean(connected_value);
                g_variant_unref(connected_value);
            }

            if (is_connected && connected_size < MAX_CONNECTED_BT) {
                extract_mac(path, connected[connected_size].mac,
                    sizeof(connected[connected_size].mac));
                copy_device_name(device, connected[connected_size].name,
                    sizeof(connected[connected_size].name));
                connected[connected_size].last_seen = time(NULL);
                connected[connected_size].rssi = 0;
                connected_size++;
            }

            g_variant_unref(device);
        }
        g_variant_unref(ifaces);
    }

    g_variant_unref(objs);
    g_variant_unref(reply);
    return 0;                                      /* 성공 */
}

static void show_bt_event(void)
{
    time_t current = time(NULL);
    struct tm *t = localtime(&current);
    if (t) {
        mvprintw(0, 0, "%02d-%02d %02d:%02d:%02d",
            t->tm_mon + 1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec);
    }
    mvprintw(0, 30, "  BT event%.*s", tick % 20, "|||||||||||||||||||||||||||||||");
    tick++;
    refresh();
}

static void on_interfaces_added(GDBusConnection *connection, const gchar *sender,
    const gchar *object_path, const gchar *interface_name, const gchar *signal_name,
    GVariant *params, gpointer user_data)
{
    (void)connection;
    (void)sender;
    (void)object_path;
    (void)interface_name;
    (void)signal_name;
    (void)user_data;

    show_bt_event();

    const gchar *path;
    GVariant *iface_dict;
    /* "&o" 여야 한다. "o" 로 받으면 경로 문자열이 매번 새로 복사되고 g_free() 가 필요하다.
       InterfacesAdded 는 장치가 보일 때마다 오므로 6시간에 361 kB 가 샜다.
       경위는 트러블슈팅/2026-09-11_bt_detector_메모리누수.md */
    g_variant_get(params, "(&o@a{sa{sv}})", &path, &iface_dict);

    GVariant *device = g_variant_lookup_value(iface_dict, "org.bluez.Device1", NULL);
    if (!device) {
        g_variant_unref(iface_dict);
        return;
    }
    last_scan_event = time(NULL);                  /* N49 — 기기 발견 = 스캔 살아 있음 */

    gchar mac[18] = {0};
    extract_mac(path, mac, sizeof(mac));

    gint16 rssi = 0;
    GVariant *rssi_value = g_variant_lookup_value(device, "RSSI", NULL);
    if (rssi_value) {
        rssi = g_variant_get_int16(rssi_value);
    }

    char name[BT_NAME_SIZE] = {0};
    copy_device_name(device, name, sizeof(name));
    update_device(mac, rssi, name);

    if (rssi_value) {
        g_variant_unref(rssi_value);
    }
    g_variant_unref(device);
    g_variant_unref(iface_dict);
}

static void on_properties_changed(GDBusConnection *connection, const gchar *sender,
    const gchar *object_path, const gchar *interface_name, const gchar *signal_name,
    GVariant *params, gpointer user_data)
{
    (void)connection;
    (void)sender;
    (void)interface_name;
    (void)signal_name;
    (void)user_data;

    show_bt_event();

    const gchar *changed_iface;
    GVariant *changed;
    GVariant *invalidated;
    g_variant_get(params, "(&s@a{sv}@as)", &changed_iface, &changed, &invalidated);

    if (g_strcmp0(changed_iface, "org.bluez.Device1") != 0) {
        g_variant_unref(changed);
        g_variant_unref(invalidated);
        return;
    }

    GVariant *rssi_value = g_variant_lookup_value(changed, "RSSI", NULL);
    if (rssi_value) {
        last_scan_event = time(NULL);              /* N49 — RSSI 수신 = 스캔 살아 있음 (임계 필터 전) */
        gchar mac[18] = {0};
        char name[BT_NAME_SIZE] = {0};

        extract_mac(object_path, mac, sizeof(mac));
        copy_device_name(changed, name, sizeof(name));
        update_device(mac, g_variant_get_int16(rssi_value), name[0] ? name : NULL);

        g_variant_unref(rssi_value);
    }

    g_variant_unref(changed);
    g_variant_unref(invalidated);
}

static void on_interfaces_removed(GDBusConnection *connection, const gchar *sender,
    const gchar *object_path, const gchar *interface_name, const gchar *signal_name,
    GVariant *params, gpointer user_data)
{
    (void)connection;
    (void)sender;
    (void)object_path;
    (void)interface_name;
    (void)signal_name;
    (void)user_data;

    const gchar *path;
    GVariant *ifaces;
    g_variant_get(params, "(&o@as)", &path, &ifaces);

    gsize len = g_variant_n_children(ifaces);
    for (gsize i = 0; i < len; i++) {
        GVariant *item = g_variant_get_child_value(ifaces, i);
        const gchar *name = g_variant_get_string(item, NULL);

        if (g_strcmp0(name, "org.bluez.Device1") == 0) {
            gchar mac[18] = {0};
            extract_mac(path, mac, sizeof(mac));
            remove_device(mac);
            g_variant_unref(item);
            break;
        }
        g_variant_unref(item);
    }

    g_variant_unref(ifaces);
}

static gchar *find_adapter_path(GDBusConnection *connection)
{
    GError *err = NULL;
    GVariant *reply = g_dbus_connection_call_sync(connection,
        "org.bluez", "/",
        "org.freedesktop.DBus.ObjectManager",
        "GetManagedObjects",
        NULL,
        G_VARIANT_TYPE("(a{oa{sa{sv}}})"),
        G_DBUS_CALL_FLAGS_NONE,
        BT_DBUS_TIMEOUT_MS,                        /* -1(25초) → 2초 — 타이머에서도 부르므로 */
        NULL,
        &err);

    if (err) {
        if (!tui_started) {                        /* TUI 중이면 화면 깨지므로 생략 */
            fprintf(stderr, "GetManagedObjects failed: %s\n", err->message);
        }
        g_error_free(err);
        return g_strdup("/org/bluez/hci0");
    }

    GVariant *objs;
    g_variant_get(reply, "(@a{oa{sa{sv}}})", &objs);

    GVariantIter it;
    const gchar *path;
    GVariant *ifaces;
    gchar *adapter_path = NULL;
    g_variant_iter_init(&it, objs);

    while (g_variant_iter_next(&it, "{&o@a{sa{sv}}}", &path, &ifaces)) {
        GVariant *adapter = g_variant_lookup_value(ifaces, "org.bluez.Adapter1", NULL);
        if (adapter) {
            adapter_path = g_strdup(path);
            g_variant_unref(adapter);
            g_variant_unref(ifaces);
            break;
        }
        g_variant_unref(ifaces);
    }

    g_variant_unref(objs);
    g_variant_unref(reply);

    if (!adapter_path) {
        adapter_path = g_strdup("/org/bluez/hci0");
    }

    return adapter_path;
}

/* N45 — 어댑터 전원·탐색 상태를 묻는다. 0 성공, -1 실패(어댑터 객체 없음·bluetoothd 없음).
   시그널 대신 매 주기 직접 묻는다 — 시그널을 놓치거나 어댑터가 통째로 사라져도 "실패" 로 잡힌다 */
static int query_adapter_state(gboolean *powered, gboolean *discovering)
{
    GError *err = NULL;                                        /* 호출 오류 */
    GVariant *reply = g_dbus_connection_call_sync(conn,
        "org.bluez", adapter_path,                             /* 대상: 현재 어댑터 */
        "org.freedesktop.DBus.Properties", "GetAll",           /* 속성 전부 조회 */
        g_variant_new("(s)", "org.bluez.Adapter1"),            /* 어댑터 인터페이스 */
        G_VARIANT_TYPE("(a{sv})"),                             /* 응답: 속성 사전 */
        G_DBUS_CALL_FLAGS_NONE, BT_DBUS_TIMEOUT_MS, NULL, &err);   /* 2초 상한 */
    if (err) {                                                 /* 어댑터 없음 등 */
        g_error_free(err);                                     /* 오류 해제 */
        snprintf(adapter_addr, sizeof(adapter_addr), "?");     /* 화면: 동글 정보 모름 */
        adapter_modalias[0] = '\0';                            /* 화면: 비움 */
        return -1;                                             /* 실패 */
    }

    GVariant *props;                                           /* 속성 사전 */
    g_variant_get(reply, "(@a{sv})", &props);                  /* 튜플에서 꺼냄 */
    *powered = FALSE;                                          /* 없으면 꺼짐으로 */
    *discovering = FALSE;                                      /* 없으면 탐색 안 함으로 */
    g_variant_lookup(props, "Powered", "b", powered);          /* 전원 */
    g_variant_lookup(props, "Discovering", "b", discovering);  /* 탐색 중 */

    const gchar *s = NULL;                                     /* 문자열 속성 임시 (props 가 소유) */
    if (g_variant_lookup(props, "Address", "&s", &s)) {        /* 동글 MAC */
        snprintf(adapter_addr, sizeof(adapter_addr), "%s", s); /* unref 전에 복사 */
    }
    if (g_variant_lookup(props, "Modalias", "&s", &s)) {       /* USB 제조사·제품 번호 (없을 수 있음) */
        snprintf(adapter_modalias, sizeof(adapter_modalias), "%s", s);   /* 복사 */
    } else {
        adapter_modalias[0] = '\0';                            /* 없으면 비움 */
    }
    g_variant_unref(props);                                    /* 해제 */
    g_variant_unref(reply);                                    /* 해제 */
    return 0;                                                  /* 성공 */
}

/* N49 — 탐색 중지 (bluetoothctl scan off 와 같음). 정체 1차 복구에서 다시 걸기 전에 끈다.
   이미 멈춰 있으면 BlueZ 가 오류를 주지만 곧 다시 시작하므로 무시한다 */
static void stop_discovery(void)
{
    GError *err = NULL;                                        /* 호출 오류 */
    GVariant *ret = g_dbus_connection_call_sync(conn,
        "org.bluez", adapter_path, "org.bluez.Adapter1", "StopDiscovery",
        NULL, NULL,                                            /* 인자·응답 없음 */
        G_DBUS_CALL_FLAGS_NONE, BT_DBUS_TIMEOUT_MS, NULL, &err);   /* 2초 상한 */
    if (ret) g_variant_unref(ret);                             /* 빈 응답 해제 */
    if (err) g_error_free(err);                                /* 실패 무시 */
}

/* N49 — 어댑터 전원 설정 (bluetoothctl power off/on 과 같음). 정체 2차 복구용.
   연결된 BT 기기가 끊기므로 BT_POWER_CYCLE_MIN_SEC 간격으로만 부른다 */
static int set_adapter_powered(gboolean on)
{
    GError *err = NULL;                                        /* 호출 오류 */
    GVariant *ret = g_dbus_connection_call_sync(conn,
        "org.bluez", adapter_path,
        "org.freedesktop.DBus.Properties", "Set",              /* 속성 하나 설정 */
        g_variant_new("(ssv)", "org.bluez.Adapter1", "Powered",
            g_variant_new_boolean(on)),                        /* Powered = on */
        NULL, G_DBUS_CALL_FLAGS_NONE, BT_DBUS_TIMEOUT_MS, NULL, &err);   /* 2초 상한 */
    if (ret) g_variant_unref(ret);                             /* 빈 응답 해제 */
    if (err) {                                                 /* 권한 없음·어댑터 없음 등 */
        g_error_free(err);                                     /* 오류 해제 */
        return -1;                                             /* 실패 — 다음 5분 뒤 재시도 */
    }
    return 0;                                                  /* 성공 */
}

/* N45 — 탐색 필터 설정 + 탐색 시작. main() 에 있던 것을 옮겼다.
   시작할 때, 그리고 켜졌는데 탐색이 멈춰 있을 때 부른다. 실패해도 종료하지 않는다 */
static int start_discovery(void)
{
    GError *err = NULL;                                        /* 호출 오류 */
    GVariant *filter = g_variant_new_parsed(
        "{'Transport': <'auto'>, 'DuplicateData': <true>}");   /* BR/EDR+LE, RSSI 갱신 계속 받기 */
    GVariant *ret = g_dbus_connection_call_sync(conn,
        "org.bluez", adapter_path, "org.bluez.Adapter1", "SetDiscoveryFilter",
        g_variant_new_tuple(&filter, 1), NULL,                 /* 인자: 필터 사전 */
        G_DBUS_CALL_FLAGS_NONE, BT_DBUS_TIMEOUT_MS, NULL, &err);   /* 2초 상한 */
    if (ret) g_variant_unref(ret);                             /* 빈 응답도 해제 (예전엔 샜다) */
    if (err) {                                                 /* 필터 실패는 치명적 아님 */
        if (!tui_started) fprintf(stderr, "SetDiscoveryFilter failed: %s\n", err->message);
        g_clear_error(&err);                                   /* 오류 비우고 계속 */
    }

    ret = g_dbus_connection_call_sync(conn,
        "org.bluez", adapter_path, "org.bluez.Adapter1", "StartDiscovery",
        NULL, NULL,                                            /* 인자·응답 없음 */
        G_DBUS_CALL_FLAGS_NONE, BT_DBUS_TIMEOUT_MS, NULL, &err);   /* 2초 상한 */
    if (ret) g_variant_unref(ret);                             /* 빈 응답 해제 */
    if (err) {                                                 /* 전원 꺼짐·rfkill 등 */
        if (!tui_started) fprintf(stderr, "StartDiscovery failed: %s\n", err->message);
        g_error_free(err);                                     /* 오류 해제 */
        return -1;                                             /* 실패 — 다음 주기에 재시도 */
    }
    return 0;                                                  /* 성공 */
}

int main(void)
{
    tail_trace_init("detector_bt");
    setlocale(LC_ALL, "");

    if (set_socket() < 0) {
        return 1;
    }

    GError *err = NULL;
    conn = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &err);
    if (err) {
        fprintf(stderr, "system bus connection failed: %s\n", err->message);
        g_error_free(err);
        close(aggregator_sock_fd);
        return 1;
    }

    adapter_path = find_adapter_path(conn);            /* 전역에 저장 — 타이머가 씀 */
    fprintf(stdout, "BT adapter path: %s\n", adapter_path);

    g_dbus_connection_signal_subscribe(conn, "org.bluez",
        "org.freedesktop.DBus.ObjectManager",
        "InterfacesAdded",
        "/",
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_interfaces_added,
        NULL,
        NULL);

    g_dbus_connection_signal_subscribe(conn, "org.bluez",
        "org.freedesktop.DBus.Properties",
        "PropertiesChanged",
        NULL,
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_properties_changed,
        NULL,
        NULL);

    g_dbus_connection_signal_subscribe(conn, "org.bluez",
        "org.freedesktop.DBus.ObjectManager",
        "InterfacesRemoved",
        "/",
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_interfaces_removed,
        NULL,
        NULL);

    /* 예전에는 탐색 시작 실패면 종료해 BT 를 켜도 복구되지 않았다(N45).
       이제 계속 돌고 10초마다 재시도한다. 그동안 전송하지 않으므로 BT 정책은 차단된다 */
    if (start_discovery() < 0) {                       /* 탐색 시작 시도 */
        fprintf(stderr, "BT discovery not started - retrying every 10 s\n");   /* 종료 대신 경고 */
    }

    initscr();
    tui_started = 1;                                   /* 이후 stderr 출력 금지 */
    noecho();

    g_timeout_add_seconds(10, on_timer, NULL);
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    g_main_loop_run(loop);

    g_main_loop_unref(loop);
    endwin();
    g_free(adapter_path);
    g_object_unref(conn);
    close(aggregator_sock_fd);

    return 0;
}
