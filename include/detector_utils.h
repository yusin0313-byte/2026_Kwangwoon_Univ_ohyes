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

#endif
