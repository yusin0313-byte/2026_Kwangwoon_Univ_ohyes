/*
 * QA-LEVEL: L0
 * QA-WHAT:  감지기의 순수 로직 (PID 필터·신호 정렬·MAC 변환)
 * QA-NEEDS: 빌드만
 * QA-RUN:   make test-c
 * QA-COVERS: C3 C5 C7 C9 C11
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "detector_utils.h"

static void test_process_id_filter(void)
{
    assert(detector_is_number("123"));
    assert(detector_is_number("0"));
    assert(!detector_is_number(NULL));
    assert(!detector_is_number(""));
    assert(!detector_is_number("12a"));
    assert(!detector_is_number("-1"));
}

static void test_signal_sorting(void)
{
    BTDevice bt[] = {{.rssi = -80}, {.rssi = -30}, {.rssi = -55}};
    qsort(bt, 3, sizeof(bt[0]), detector_compare_bt_rssi);
    assert(bt[0].rssi == -30 && bt[1].rssi == -55 && bt[2].rssi == -80);

    Wifi wifi[] = {{.signal = -90}, {.signal = -45}, {.signal = -70}};
    qsort(wifi, 3, sizeof(wifi[0]), detector_compare_wifi_signal);
    assert(wifi[0].signal == -45 && wifi[1].signal == -70 && wifi[2].signal == -90);
}

static void test_bluez_mac_conversion(void)
{
    char mac[32] = {0};
    assert(detector_extract_bluez_mac(
        "/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF", mac, sizeof(mac)) == 0);
    assert(strcmp(mac, "AA:BB:CC:DD:EE:FF") == 0);

    assert(detector_extract_bluez_mac("/org/bluez/hci0", mac, sizeof(mac)) == -1);
    assert(strcmp(mac, "unknown") == 0);
    assert(detector_extract_bluez_mac(
        "/org/bluez/hci0/dev_AA_BB_SHORT", mac, sizeof(mac)) == -1);
}

static DeviceInfo device(const char *subsystem, const char *model,
                         const char *serial, const char *name)
{
    DeviceInfo value = {0};
    snprintf(value.subsystem, sizeof(value.subsystem), "%s", subsystem);
    snprintf(value.model, sizeof(value.model), "%s", model);
    snprintf(value.serial, sizeof(value.serial), "%s", serial);
    snprintf(value.name, sizeof(value.name), "%s", name);
    return value;
}

static void test_device_deduplication_rules(void)
{
    DeviceInfo usb = device("usb", "disk", "SN1", "drive");
    assert(detector_device_identity_matches(&usb, "usb", "disk", "SN1", "other"));
    assert(!detector_device_identity_matches(&usb, "usb", "disk", "SN2", "drive"));

    DeviceInfo input = device("input", "keyboard", "", "Keyboard");
    assert(detector_device_identity_matches(
        &input, "input", "keyboard", "unstable-serial", "Keyboard"));

    DeviceInfo drm = device("drm", "gpu", "SN1", "Display");
    assert(!detector_device_identity_matches(&drm, "drm", "gpu", "SN1", "Display"));
}

static void test_default_route_parser(void)
{
    char gateway[64] = {0};
    char interface[32] = {0};
    assert(detector_parse_default_route(
        "default via 192.168.0.1 dev wlan0 proto dhcp metric 100",
        gateway, sizeof(gateway), interface, sizeof(interface)) == 0);
    assert(strcmp(gateway, "192.168.0.1") == 0);
    assert(strcmp(interface, "wlan0") == 0);
    assert(detector_parse_default_route(
        "192.168.0.0/24 dev wlan0", gateway, sizeof(gateway),
        interface, sizeof(interface)) == -1);
}

int main(void)
{
    test_process_id_filter();
    test_signal_sorting();
    test_bluez_mac_conversion();
    test_device_deduplication_rules();
    test_default_route_parser();
    puts("PASS: detector pure-logic tests");
    return 0;
}
