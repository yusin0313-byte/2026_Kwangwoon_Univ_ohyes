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

static int aggregator_sock_fd = -1;
static struct sockaddr_un addr;

static void scan_connected(void);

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
            table[table_size].name[0] = '\0';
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

    int top = table_size < MAX_BT_DEVICE ? table_size : MAX_BT_DEVICE;
    mvprintw(1, 0, "==================== top %d ====================", top);
    for (int i = 0; i < top; i++) {
        mvprintw(i + 2, 0, "%d. [%s] MAC: %s, RSSI: %d dBm, last seen: %lld",
            i + 1, table[i].name, table[i].mac, table[i].rssi,
            (long long)table[i].last_seen);
    }
    mvprintw(top + 2, 0, "================================================");

    scan_connected();

    mvprintw(top + 4, 0, "============ CONNECTED BT (%d) ============", connected_size);
    for (int i = 0; i < connected_size; i++) {
        mvprintw(top + 5 + i, 0, "CONN. [%s] MAC: %s, last seen: %lld",
            connected[i].name, connected[i].mac, (long long)connected[i].last_seen);
    }

    refresh();

    if (send_top20() == -1) {
        endwin();
        fprintf(stderr, "[on_timer] send_top20 failed.\n");
        exit(1);
    }

    send_connected();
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

static void scan_connected(void)
{
    GError *err = NULL;
    GVariant *reply = g_dbus_connection_call_sync(conn,
        "org.bluez", "/",
        "org.freedesktop.DBus.ObjectManager",
        "GetManagedObjects",
        NULL,
        G_VARIANT_TYPE("(a{oa{sa{sv}}})"),
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        &err);

    if (err) {
        g_error_free(err);
        return;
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
        -1,
        NULL,
        &err);

    if (err) {
        fprintf(stderr, "GetManagedObjects failed: %s\n", err->message);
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

    gchar *adapter_path = find_adapter_path(conn);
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

    GVariant *filter = g_variant_new_parsed(
        "{'Transport': <'auto'>, 'DuplicateData': <true>}");
    g_dbus_connection_call_sync(conn,
        "org.bluez",
        adapter_path,
        "org.bluez.Adapter1",
        "SetDiscoveryFilter",
        g_variant_new_tuple(&filter, 1),
        NULL,
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        &err);

    if (err) {
        fprintf(stderr, "SetDiscoveryFilter failed: %s\n", err->message);
        g_clear_error(&err);
    }

    g_dbus_connection_call_sync(conn,
        "org.bluez",
        adapter_path,
        "org.bluez.Adapter1",
        "StartDiscovery",
        NULL,
        NULL,
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        &err);

    if (err) {
        fprintf(stderr, "StartDiscovery failed: %s\n", err->message);
        g_error_free(err);
        g_free(adapter_path);
        close(aggregator_sock_fd);
        return 1;
    }

    initscr();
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
