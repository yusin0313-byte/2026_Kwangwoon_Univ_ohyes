#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <libudev.h>

#include "caafs_socket.h"
#include "caafs_struct.h"
#include "detector_utils.h"
#include "tail_latency_trace.h"

static int aggregator_sock_fd = -1;
static struct sockaddr_un addr;

typedef struct
{
    char syspath[256];
    DeviceInfo info;
} DevEntry;

static DevEntry dev_table[DEVICE_MAX];
static int dev_table_count = 0;

static int set_socket(void)
{
    fprintf(stdout, "Device detector's set_socket()\n");
    fprintf(stdout, "Device sock_path: %s\n", AGGREGATOR_SOCKET);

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

static void send_table(void)
{
    if (aggregator_sock_fd < 0) {
        return;
    }

    DGRAM_Event ev;
    memset(&ev, 0, sizeof(ev));

    ev.type = DEVICE;
    ev.timestamp = time(NULL);
    ev.data.Devices.count = dev_table_count;

    for (int i = 0; i < dev_table_count; i++) {
        ev.data.Devices.list[i] = dev_table[i].info;
    }

    tail_trace_prepare_dgram(&ev, tail_trace_monotonic_ns());

    if (sendto(aggregator_sock_fd,
               &ev,
               sizeof(ev),
               0,
               (struct sockaddr *)&addr,
               sizeof(addr)) < 0) {
        fprintf(stderr,
                "device sendto failed: %s\n",
                strerror(errno));
    }
}

static int find_dup(const char *sub, const char *model, const char *serial, const char *name)
{
    for (int i = 0; i < dev_table_count; i++) {
        if (detector_device_identity_matches(&dev_table[i].info, sub, model,
                                             serial, name)) {
            return i;
        }
    }

    return -1;
}

static void dev_table_add(const char *syspath, const char *sub, const char *model,
    const char *serial, const char *name)
{
    if (!syspath || !sub || !model || !serial || !name) {
        return;
    }

    if (find_dup(sub, model, serial, name) >= 0 || dev_table_count >= DEVICE_MAX) {
        return;
    }

    DevEntry *entry = &dev_table[dev_table_count++];
    snprintf(entry->syspath, sizeof(entry->syspath), "%s", syspath);
    snprintf(entry->info.subsystem, sizeof(entry->info.subsystem), "%s", sub);
    snprintf(entry->info.name, sizeof(entry->info.name), "%s", name);
    snprintf(entry->info.model, sizeof(entry->info.model), "%s", model);
    snprintf(entry->info.serial, sizeof(entry->info.serial), "%s", serial);
    entry->info.connected_at = time(NULL);
}

static void dev_table_remove(const char *syspath)
{
    for (int i = 0; i < dev_table_count; i++) {
        if (strcmp(dev_table[i].syspath, syspath) == 0) {
            dev_table[i] = dev_table[dev_table_count - 1];
            dev_table_count--;
            return;
        }
    }
}

static void dev_table_remove_by_role(const char *sub, const char *model, const char *name)
{
    for (int i = 0; i < dev_table_count; i++) {
        if (strcmp(dev_table[i].info.subsystem, sub) == 0 &&
            strcmp(dev_table[i].info.model, model) == 0 &&
            strcmp(dev_table[i].info.name, name) == 0) {
            dev_table[i] = dev_table[dev_table_count - 1];
            dev_table_count--;
            return;
        }
    }
}

static void extract_id(struct udev_device *device, char *model, char *serial, char *name)
{
    const char *sub = udev_device_get_subsystem(device);

    model[0] = '\0';
    serial[0] = '\0';
    name[0] = '\0';

    if (!sub) {
        snprintf(model, 64, "NULL");
        snprintf(serial, 64, "NULL");
        snprintf(name, 64, "NULL");
        return;
    }

    if (strcmp(sub, "usb") == 0) {
        const char *ven = udev_device_get_sysattr_value(device, "idVendor");
        const char *pro = udev_device_get_sysattr_value(device, "idProduct");
        const char *vname = udev_device_get_property_value(device, "ID_VENDOR");
        const char *mname = udev_device_get_property_value(device, "ID_MODEL");
        const char *ser = udev_device_get_property_value(device, "ID_SERIAL_SHORT");

        snprintf(model, 64, "%s:%s", ven ? ven : "NULL", pro ? pro : "NULL");
        snprintf(name, 64, "%s %s", vname ? vname : "NULL", mname ? mname : "NULL");
        snprintf(serial, 64, "%s", ser ? ser : "NULL");
        return;
    }

    if (strcmp(sub, "drm") == 0) {
        const char *status = udev_device_get_sysattr_value(device, "status");
        snprintf(model, 64, "NULL");
        snprintf(name, 64, "%s", udev_device_get_sysname(device));
        snprintf(serial, 64, "%s", status ? status : "NULL");
        return;
    }

    if (strcmp(sub, "input") == 0) {
        const char *is_mouse = udev_device_get_property_value(device, "ID_INPUT_MOUSE");
        const char *is_keyboard = udev_device_get_property_value(device, "ID_INPUT_KEYBOARD");
        const char *vname = udev_device_get_property_value(device, "ID_VENDOR");
        const char *mname = udev_device_get_property_value(device, "ID_MODEL");

        if (is_mouse) {
            snprintf(model, 64, "mouse");
        } else if (is_keyboard) {
            snprintf(model, 64, "keyboard");
        } else {
            snprintf(model, 64, "other");
        }

        snprintf(name, 64, "%s %s", vname ? vname : "NULL", mname ? mname : "NULL");
        snprintf(serial, 64, "NULL");
        return;
    }

    const char *vname = udev_device_get_property_value(device, "ID_VENDOR");
    const char *mname = udev_device_get_property_value(device, "ID_MODEL");
    const char *ser = udev_device_get_property_value(device, "ID_SERIAL_SHORT");

    snprintf(name, 64, "%s %s", vname ? vname : "NULL", mname ? mname : "NULL");
    snprintf(model, 64, "%s", mname ? mname : "NULL");
    snprintf(serial, 64, "%s", ser ? ser : "NULL");
}

static int keep_device(struct udev_device *device)
{
    const char *sub = udev_device_get_subsystem(device);
    if (!sub) {
        return 0;
    }

    if (strcmp(sub, "usb") == 0) {
        const char *devtype = udev_device_get_devtype(device);
        if (!devtype || strcmp(devtype, "usb_device") != 0) {
            return 0;
        }

        const char *vendor = udev_device_get_sysattr_value(device, "idVendor");
        if (vendor && strcmp(vendor, "1d6b") == 0) {
            return 0;
        }

        return 1;
    }

    if (strcmp(sub, "block") == 0) {
        const char *devtype = udev_device_get_devtype(device);
        if (!devtype || strcmp(devtype, "disk") != 0) {
            return 0;
        }

        const char *bus = udev_device_get_property_value(device, "ID_BUS");
        return bus && strcmp(bus, "usb") == 0;
    }

    if (strcmp(sub, "drm") == 0) {
        const char *status = udev_device_get_sysattr_value(device, "status");
        return status && strcmp(status, "connected") == 0;
    }

    if (strcmp(sub, "input") == 0) {
        return udev_device_get_property_value(device, "ID_INPUT_MOUSE") ||
            udev_device_get_property_value(device, "ID_INPUT_KEYBOARD");
    }

    return strcmp(sub, "sound") == 0;
}

/* 현재 장치를 udev 로 전부 훑어 표에 넣는다. 0 성공, -1 실패(열거 불가).
   verbose = 0 이면 [init] 줄을 안 찍는다 — 10초마다 다시 열거할 때 터미널 도배 방지 */
static int init_scanning(struct udev *udev, int verbose)
{
    struct udev_enumerate *enumerate = udev_enumerate_new(udev);
    if (!enumerate) {
        return -1;                                         /* 열거 객체 못 만듦 — 측정 불가 (N47) */
    }

    udev_enumerate_add_match_subsystem(enumerate, "usb");
    udev_enumerate_add_match_subsystem(enumerate, "block");
    udev_enumerate_add_match_subsystem(enumerate, "drm");
    udev_enumerate_add_match_subsystem(enumerate, "input");
    udev_enumerate_add_match_subsystem(enumerate, "sound");
    if (udev_enumerate_scan_devices(enumerate) < 0) {      /* 열거 실패 */
        udev_enumerate_unref(enumerate);                   /* 해제 */
        return -1;                                         /* 측정 불가 — 빈 표를 보내면 "장치 없음" 이 된다 */
    }

    struct udev_list_entry *list = udev_enumerate_get_list_entry(enumerate);
    struct udev_list_entry *entry;

    udev_list_entry_foreach(entry, list) {
        const char *path = udev_list_entry_get_name(entry);
        struct udev_device *device = udev_device_new_from_syspath(udev, path);

        if (!device) {
            continue;
        }

        if (!keep_device(device)) {
            udev_device_unref(device);
            continue;
        }

        const char *sub = udev_device_get_subsystem(device);
        char model[64];
        char serial[64];
        char name[64];

        extract_id(device, model, serial, name);
        dev_table_add(path, sub, model, serial, name);

        if (verbose) {                                     /* 시작할 때만 출력 */
            printf("[init] sub=\"%s\" name=\"%s\" model=\"%s\" serial=\"%s\" | count=%d\n",
                sub, name, model, serial, dev_table_count);
        }

        udev_device_unref(device);
    }

    udev_enumerate_unref(enumerate);
    return 0;                                              /* 성공 */
}

/*
 * N47 — 표를 비우고 다시 열거한다. 0 성공, -1 실패.
 * 이벤트(add/remove)만 믿으면 두 경우에 표가 굳는다:
 *   ① 모니터·프로젝터 — 커넥터에 add/remove 가 안 오고 그래픽카드의 change 만 온다
 *   ② 이벤트 유실 — netlink 버퍼가 넘치면 놓친 변화가 영영 반영 안 된다
 * 실패하면 옛 표를 되돌려 둔다(이벤트 경로는 계속 쓰게). 호출자는 실패면 보내지 않는다
 */
static int rescan_table(struct udev *udev)
{
    static DevEntry old[DEVICE_MAX];                       /* 옛 표 (스택 대신 static — 크다) */
    int old_count = dev_table_count;                       /* 옛 개수 */
    memcpy(old, dev_table, sizeof(DevEntry) * old_count);  /* 옛 표 보관 */

    dev_table_count = 0;                                   /* 표 비움 */
    if (init_scanning(udev, 0) < 0) {                      /* 조용히 다시 열거 */
        memcpy(dev_table, old, sizeof(DevEntry) * old_count);   /* 실패 — 옛 표 복원 */
        dev_table_count = old_count;                       /* 개수 복원 */
        return -1;                                         /* 실패 알림 */
    }

    /* 다시 열거하면 connected_at 이 지금 시각으로 찍힌다 — 같은 syspath 면 옛 값 유지 */
    for (int i = 0; i < dev_table_count; i++) {            /* 새 표 각 항목 */
        for (int j = 0; j < old_count; j++) {              /* 옛 표에서 찾기 */
            if (strcmp(dev_table[i].syspath, old[j].syspath) == 0) {   /* 같은 장치 */
                dev_table[i].info.connected_at = old[j].info.connected_at;   /* 처음 본 시각 유지 */
                break;                                     /* 다음 항목 */
            }
        }
    }
    return 0;                                              /* 성공 */
}

int main(void)
{
    tail_trace_init("detector_device");
    if (set_socket() == -1) {
        printf("[Device] socket setting failure.\n");
        return 1;
    }

    struct udev *udev = udev_new();
    if (!udev) {
        fprintf(stderr, "udev_new failed\n");
        close(aggregator_sock_fd);
        return 1;
    }

    struct udev_monitor *monitor = udev_monitor_new_from_netlink(udev, "udev");
    if (!monitor) {
        fprintf(stderr, "udev monitor creation failed\n");
        udev_unref(udev);
        close(aggregator_sock_fd);
        return 1;
    }

    udev_monitor_filter_add_match_subsystem_devtype(monitor, "usb", "usb_device");
    udev_monitor_filter_add_match_subsystem_devtype(monitor, "block", "disk");
    udev_monitor_filter_add_match_subsystem_devtype(monitor, "drm", NULL);
    udev_monitor_filter_add_match_subsystem_devtype(monitor, "input", NULL);
    udev_monitor_filter_add_match_subsystem_devtype(monitor, "sound", NULL);

    if (udev_monitor_enable_receiving(monitor) < 0) {
        fprintf(stderr, "udev monitor enable failed\n");
        udev_monitor_unref(monitor);
        udev_unref(udev);
        close(aggregator_sock_fd);
        return 1;
    }

    if (init_scanning(udev, 1) == 0) {                     /* 시작 열거 성공했을 때만 */
        send_table();                                      /* 전송 */
    } else {
        fprintf(stderr, "udev enumerate failed - retrying every 10 s\n");   /* 실패 — 주기 재열거가 재시도 */
    }

    time_t last_periodic_send = time(NULL);

    while (1) {
        /* 장치 변경 이벤트가 없어도 10초마다 현재 목록을 재전송한다.
           N47 — 보내기 전에 다시 열거해 놓친 변화(모니터·이벤트 유실)를 바로잡고,
           열거에 실패하면 보내지 않는다 → 30초 뒤 CONTEXT_TIMEOUT (빈 표로 "없음" 판정 방지) */
        time_t now = time(NULL);
        if (now != (time_t)-1 &&
            (last_periodic_send == (time_t)-1 ||
             now < last_periodic_send ||
             difftime(now, last_periodic_send) >= 10.0)) {
            if (rescan_table(udev) == 0) {                 /* 다시 열거 성공 */
                send_table();                              /* 전송 */
            }
            last_periodic_send = now;
        }

        struct udev_device *device = udev_monitor_receive_device(monitor);
        if (!device) {
            usleep(100000);
            continue;
        }

        const char *action = udev_device_get_action(device);
        const char *sub = udev_device_get_subsystem(device);

        /* N47 — 모니터 연결·해제는 그래픽카드(card0)의 change 로만 온다.
           card0 은 status 속성이 없어 keep_device() 에서 걸러지므로 그 전에 본다 → 즉시 재열거 */
        if (action && sub && strcmp(action, "change") == 0 && strcmp(sub, "drm") == 0) {
            if (rescan_table(udev) == 0) {                 /* 커넥터 status 다시 읽음 */
                send_table();                              /* 바로 반영 */
                printf("[change] drm rescan | count=%d\n", dev_table_count);   /* 한 줄 기록 */
            }
            udev_device_unref(device);                     /* 해제 */
            continue;                                      /* 다음 이벤트 */
        }

        if (!keep_device(device)) {
            udev_device_unref(device);
            continue;
        }

        if (!action || (strcmp(action, "add") != 0 && strcmp(action, "remove") != 0)) {
            udev_device_unref(device);
            continue;
        }

        const char *path = udev_device_get_syspath(device);
        char model[64];
        char serial[64];
        char name[64];

        extract_id(device, model, serial, name);

        if (strcmp(action, "add") == 0) {
            dev_table_add(path, sub, model, serial, name);
        } else if (strcmp(sub, "input") == 0) {
            dev_table_remove_by_role(sub, model, name);
        } else {
            dev_table_remove(path);
        }

        send_table();

        printf("[%s] sub=\"%s\" name=\"%s\" model=\"%s\" serial=\"%s\" | count=%d\n",
            action, sub, name, model, serial, dev_table_count);

        udev_device_unref(device);
    }

    udev_monitor_unref(monitor);
    udev_unref(udev);
    close(aggregator_sock_fd);
    return 0;
}
