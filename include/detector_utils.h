#ifndef CAAFS_DETECTOR_UTILS_H
#define CAAFS_DETECTOR_UTILS_H

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "caafs_struct.h"

static inline int detector_is_number(const char *value)
{
    if (!value || value[0] == '\0') return 0;
    for (size_t i = 0; value[i] != '\0'; i++) {
        if (!isdigit((unsigned char)value[i])) return 0;
    }
    return 1;
}

static inline int detector_compare_bt_rssi(const void *a, const void *b)
{
    const BTDevice *left = (const BTDevice *)a;
    const BTDevice *right = (const BTDevice *)b;
    return (right->rssi > left->rssi) - (right->rssi < left->rssi);
}

static inline int detector_compare_wifi_signal(const void *a, const void *b)
{
    const Wifi *left = (const Wifi *)a;
    const Wifi *right = (const Wifi *)b;
    return (right->signal > left->signal) - (right->signal < left->signal);
}

static inline int detector_extract_bluez_mac(const char *object_path,
                                              char *mac, size_t mac_size)
{
    if (!mac || mac_size == 0) return -1;
    const char *dev = object_path ? strrchr(object_path, '/') : NULL;
    const char *encoded = dev ? dev + 1 : NULL;
    if (!encoded || strncmp(encoded, "dev_", 4) != 0 || strlen(encoded + 4) != 17) {
        snprintf(mac, mac_size, "unknown");
        return -1;
    }

    encoded += 4;
    for (int i = 2; i < 17; i += 3) {
        if (encoded[i] != '_') {
            snprintf(mac, mac_size, "unknown");
            return -1;
        }
    }
    snprintf(mac, mac_size, "%c%c:%c%c:%c%c:%c%c:%c%c:%c%c",
             encoded[0], encoded[1], encoded[3], encoded[4], encoded[6], encoded[7],
             encoded[9], encoded[10], encoded[12], encoded[13], encoded[15], encoded[16]);
    return 0;
}

static inline int detector_device_identity_matches(const DeviceInfo *existing,
                                                    const char *subsystem,
                                                    const char *model,
                                                    const char *serial,
                                                    const char *name)
{
    if (!existing || !subsystem || !model || !serial || !name ||
        strcmp(existing->subsystem, subsystem) != 0) return 0;
    if (strcmp(subsystem, "drm") == 0) return 0;
    if (strcmp(subsystem, "input") == 0) {
        return strcmp(existing->model, model) == 0 && strcmp(existing->name, name) == 0;
    }
    return strcmp(existing->model, model) == 0 && strcmp(existing->serial, serial) == 0;
}

static inline int detector_parse_default_route(const char *line,
                                                char *gateway, size_t gateway_size,
                                                char *interface, size_t interface_size)
{
    char parsed_gateway[64] = {0};
    char parsed_interface[32] = {0};
    if (!line || !gateway || gateway_size == 0 || !interface || interface_size == 0 ||
        sscanf(line, "default via %63s dev %31s", parsed_gateway, parsed_interface) != 2) {
        return -1;
    }
    snprintf(gateway, gateway_size, "%s", parsed_gateway);
    snprintf(interface, interface_size, "%s", parsed_interface);
    return 0;
}

/* 16진 숫자 한 글자 → 값, 아니면 -1 */
static inline int detector_hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/*
 * wpa_cli 가 내보낸 SSID 이스케이프를 원래 바이트로 되돌린다.
 * wpa_supplicant printf_encode() 의 역 — ASCII 밖 바이트는 \xNN,
 * 그 밖에 \\ \" \e \n \r \t 를 쓴다. 한글 SSID 는 전부 \xNN 으로 온다.
 *
 *   "\xec\x98\x81 Lab"  →  "영 Lab" (UTF-8 바이트 그대로)
 *
 * - 형식이 틀린 이스케이프(\x 뒤 16진 2자리 아님, 모르는 글자)는 그대로 복사한다
 * - out 에는 최대 out_size-1 바이트 + NUL. 넘치면 거기서 멈춘다
 * 반환: out 에 쓴 바이트 수(NUL 제외), 인자 오류면 -1
 */
static inline int detector_unescape_ssid(const char *in, char *out, size_t out_size)
{
    if (!in || !out || out_size == 0) return -1;

    size_t o = 0;
    for (size_t i = 0; in[i] != '\0' && o + 1 < out_size; ) {
        if (in[i] != '\\' || in[i + 1] == '\0') {   /* 일반 글자, 또는 끝의 역슬래시 하나 */
            out[o++] = in[i++];
            continue;
        }

        char next = in[i + 1];
        int hi, lo;
        switch (next) {
        case '\\': out[o++] = '\\';   i += 2; break;
        case '"':  out[o++] = '"';    i += 2; break;
        case 'e':  out[o++] = '\033'; i += 2; break;
        case 'n':  out[o++] = '\n';   i += 2; break;
        case 'r':  out[o++] = '\r';   i += 2; break;
        case 't':  out[o++] = '\t';   i += 2; break;
        case 'x':
            hi = detector_hex_value(in[i + 2]);
            lo = (hi >= 0) ? detector_hex_value(in[i + 3]) : -1;   /* hi 가 NUL 이면 더 읽지 않음 */
            if (hi >= 0 && lo >= 0) {
                out[o++] = (char)((hi << 4) | lo);
                i += 4;
            } else {
                out[o++] = in[i++];                 /* 틀린 \x — 역슬래시부터 그대로 */
            }
            break;
        default:
            out[o++] = in[i++];                     /* 모르는 이스케이프 — 그대로 */
            break;
        }
    }
    out[o] = '\0';
    return (int)o;
}

#endif
