/*
 * QA-LEVEL: L0
 * QA-WHAT:  감지기의 순수 로직 (PID 필터·신호 정렬·MAC 변환·SSID 이스케이프 해제)
 * QA-NEEDS: 빌드만
 * QA-RUN:   make test-c
 * QA-COVERS: C3 C5 C7 C9 C11 C18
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

/* wpa_cli SSID 이스케이프 해제 — 한글 SSID 가 \xNN 으로 오는 것을 원래 바이트로 */
static void test_ssid_unescape(void)
{
    char ssid[33] = {0};   /* Wifi.ssid 와 같은 크기 */

    /* 한글: "연구실" = UTF-8 ec97b0 eab5ac ec8ba4 (9바이트) */
    assert(detector_unescape_ssid("\\xec\\x97\\xb0\\xea\\xb5\\xac\\xec\\x8b\\xa4",
                                  ssid, sizeof(ssid)) == 9);
    assert(strcmp(ssid, "\xec\x97\xb0\xea\xb5\xac\xec\x8b\xa4") == 0);   /* "연구실" */

    /* ASCII 는 그대로, 대문자 16진도 받는다 */
    assert(detector_unescape_ssid("Lab 5G", ssid, sizeof(ssid)) == 6);
    assert(strcmp(ssid, "Lab 5G") == 0);
    assert(detector_unescape_ssid("\\xEC\\x97\\xB0", ssid, sizeof(ssid)) == 3);
    assert(strcmp(ssid, "\xec\x97\xb0") == 0);

    /* printf_encode 의 나머지 이스케이프 */
    assert(detector_unescape_ssid("a\\\\b\\\"c\\td", ssid, sizeof(ssid)) == 7);
    assert(strcmp(ssid, "a\\b\"c\td") == 0);

    /* 틀린 이스케이프는 글자 그대로 */
    assert(detector_unescape_ssid("\\xZ1", ssid, sizeof(ssid)) == 4);
    assert(strcmp(ssid, "\\xZ1") == 0);
    assert(detector_unescape_ssid("end\\x4", ssid, sizeof(ssid)) == 6);
    assert(strcmp(ssid, "end\\x4") == 0);
    assert(detector_unescape_ssid("tail\\", ssid, sizeof(ssid)) == 5);
    assert(strcmp(ssid, "tail\\") == 0);
    assert(detector_unescape_ssid("\\q", ssid, sizeof(ssid)) == 2);
    assert(strcmp(ssid, "\\q") == 0);

    /* 32바이트 SSID 를 \xNN 128자로 받아도 ssid[33] 에 꼭 맞는다 */
    char escaped[129] = {0};
    for (int i = 0; i < 32; i++) memcpy(escaped + i * 4, "\\x41", 4);   /* 'A' × 32 */
    assert(detector_unescape_ssid(escaped, ssid, sizeof(ssid)) == 32);
    assert(strlen(ssid) == 32 && ssid[31] == 'A');

    /* 출력 버퍼가 작으면 넘치지 않고 멈춘다 */
    char small[4] = {0};
    assert(detector_unescape_ssid("abcdef", small, sizeof(small)) == 3);
    assert(strcmp(small, "abc") == 0);

    /* 인자 오류 */
    assert(detector_unescape_ssid(NULL, ssid, sizeof(ssid)) == -1);
    assert(detector_unescape_ssid("a", NULL, sizeof(ssid)) == -1);
    assert(detector_unescape_ssid("a", ssid, 0) == -1);
}

int main(void)
{
    test_process_id_filter();
    test_signal_sorting();
    test_bluez_mac_conversion();
    test_device_deduplication_rules();
    test_default_route_parser();
    test_ssid_unescape();
    puts("PASS: detector pure-logic tests");
    return 0;
}
