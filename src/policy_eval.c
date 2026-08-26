#define _POSIX_C_SOURCE 200809L

#include "policy_eval.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int is_no_condition(const char *value)
{
    return value == NULL || value[0] == '\0' || strcmp(value, "X") == 0;
}

static char *trim_spaces(char *value)
{
    while (*value == ' ' || *value == '\t' || *value == '\n' || *value == '\r') {
        value++;
    }

    char *end = value + strlen(value);
    while (end > value && (end[-1] == ' ' || end[-1] == '\t' ||
                           end[-1] == '\n' || end[-1] == '\r')) {
        end--;
    }
    *end = '\0';
    return value;
}

static int value_in_csv(const char *csv, const char *value)
{
    if (is_no_condition(csv) || value == NULL || value[0] == '\0') {
        return 0;
    }

    char list_buf[4096];
    snprintf(list_buf, sizeof(list_buf), "%s", csv);

    char *saveptr = NULL;
    for (char *token = strtok_r(list_buf, ",", &saveptr);
         token != NULL;
         token = strtok_r(NULL, ",", &saveptr)) {
        if (strcmp(trim_spaces(token), value) == 0) {
            return 1;
        }
    }
    return 0;
}
/* "H" 또는 "H:M" 을 하루 기준 분(0~1439)으로 바꾼다. 숫자가 아니면 -1.
   분을 안 적으면 00분이다 — "18" 은 18:00 이다. */
static int parse_time_token(const char *token)
{
    if (token[0] < '0' || token[0] > '9') {
        return -1;                                 /* 조건이 아닌 값(X 등)은 여기서 걸러진다 */
    }

    int hour = atoi(token);
    int minute = 0;
    const char *colon = strchr(token, ':');

    if (colon != NULL) {
        minute = atoi(colon + 1);                  /* 콜론 뒤가 비어 있으면 0 */
    }

    if (hour < 0 || hour > 23 || minute < 0 || minute > 59) {
        return -1;
    }

    return hour * 60 + minute;
}

static int time_matches_ranges(const char *start_list, const char *end_list,
                               int current_minute)
{
    if (is_no_condition(start_list)) {
        return 1;
    }
    if (is_no_condition(end_list)) {
        return 0;
    }

    char start_buf[1024];
    char end_buf[1024];
    snprintf(start_buf, sizeof(start_buf), "%s", start_list);
    snprintf(end_buf, sizeof(end_buf), "%s", end_list);

    char *start_saveptr = NULL;
    char *end_saveptr = NULL;
    char *start_token = strtok_r(start_buf, ",", &start_saveptr);
    char *end_token = strtok_r(end_buf, ",", &end_saveptr);

    while (start_token != NULL && end_token != NULL) {
        start_token = trim_spaces(start_token);
        end_token = trim_spaces(end_token);

        int start = parse_time_token(start_token);
        int end   = parse_time_token(end_token);

        if (start >= 0 && end >= 0) {
            if ((start <= end && current_minute >= start && current_minute <= end) ||
                (start > end && (current_minute >= start || current_minute <= end))) {
                return 1;                          /* start > end 는 밤을 넘기는 구간 */
            }
        }
        start_token = strtok_r(NULL, ",", &start_saveptr);
        end_token = strtok_r(NULL, ",", &end_saveptr);
    }
    return 0;
}

static int wifi_matches(const char *list, const Context *context)
{
    if (is_no_condition(list)) return 1;
    if (!context) return 0;
    for (int i = 0; i < WIFI_CONTEXT_NEEDED; i++) {
        if (context->Wifis[i].signal == 0) break;
        if (value_in_csv(list, context->Wifis[i].bssid)) return 1;
    }
    return 0;
}

static int bt_matches(const char *list, const Context *context)
{
    if (is_no_condition(list)) return 1;
    if (!context) return 0;
    for (int i = 0; i < MAX_BT_DEVICE; i++) {
        if (context->bt[i].rssi == 0) break;
        if (value_in_csv(list, context->bt[i].mac)) return 1;
    }
    return 0;
}

static int process_matches(const char *list, const Context *context)
{
    if (is_no_condition(list)) return 1;
    if (!context) return 0;
    int count = context->process.count;
    if (count > MAX_PROCESS_CONTEXT) count = MAX_PROCESS_CONTEXT;
    for (int i = 0; i < count; i++) {
        if (value_in_csv(list, context->process.list[i].path)) return 1;
    }
    return 0;
}

static int network_matches(const char *list, const Context *context)
{
    if (is_no_condition(list)) return 1;
    if (!context) return 0;

    char value[256];
    if (context->GW.gw_mac[0] != '\0') {
        snprintf(value, sizeof(value), "gw:%s", context->GW.gw_mac);
        if (value_in_csv(list, value)) return 1;
    }
    if (context->GW.subnet[0] != '\0') {
        snprintf(value, sizeof(value), "subnet:%s", context->GW.subnet);
        if (value_in_csv(list, value)) return 1;
    }
    snprintf(value, sizeof(value), "vpn:%s", context->GW.tun0 ? "on" : "off");
    if (value_in_csv(list, value)) return 1;
    if (context->connected_Wifi.bssid[0] != '\0') {
        snprintf(value, sizeof(value), "connected_wifi:%s",
                 context->connected_Wifi.bssid);
        if (value_in_csv(list, value)) return 1;
    }
    /* 연결된 BT 는 주변 스캔(bt 필드)과 따로 본다. rssi 가 아니라 MAC 이 비었는지로
       목록의 끝을 판단한다 — 연결된 기기는 rssi 가 0 으로 올라올 수 있다. */
    for (int i = 0; i < MAX_CONNECTED_BT; i++) {
        if (context->connected_bt[i].mac[0] == '\0') break;
        snprintf(value, sizeof(value), "connected_bt:%s",
                 context->connected_bt[i].mac);
        if (value_in_csv(list, value)) return 1;
    }
    return 0;
}

static int device_matches(const char *list, const Context *context)
{
    if (is_no_condition(list)) return 1;
    if (!context) return 0;
    int count = context->Devices.count;
    if (count > DEVICE_MAX) count = DEVICE_MAX;
    for (int i = 0; i < count; i++) {
        const DeviceInfo *device = &context->Devices.list[i];
        char value[512];
        snprintf(value, sizeof(value), "device:%s:%s:%s:%s",
                 device->subsystem, device->model, device->serial, device->name);
        if (value_in_csv(list, value)) return 1;
    }
    return 0;
}

static void set_action(char *out_action, size_t size, const char *value)
{
    if (out_action && size > 0) {
        snprintf(out_action, size, "%s", value);
    }
}

int policy_eval_line(const char *policy_line, int current_minute,
                     const Context *context, char *out_action,
                     size_t out_action_size)
{
    if (!policy_line) return POLICY_ALLOW;

    char policy_buf[4096];
    snprintf(policy_buf, sizeof(policy_buf), "%s", policy_line);
    char *normalized_policy = trim_spaces(policy_buf);

    char *parts[10] = {0};
    int part_count = 0;
    char *saveptr = NULL;
    for (char *part = strtok_r(normalized_policy, "|", &saveptr);
         part != NULL && part_count < 10;
         part = strtok_r(NULL, "|", &saveptr)) {
        parts[part_count++] = part;
    }

    char *rule_id = part_count > 0 ? parts[0] : NULL;
    char *start = part_count > 1 ? parts[1] : NULL;
    char *end = part_count > 2 ? parts[2] : NULL;
    char *fourth = part_count > 3 ? parts[3] : NULL;
    char *fifth = part_count > 4 ? parts[4] : NULL;
    char *sixth = part_count > 5 ? parts[5] : NULL;
    char *seventh = part_count > 6 ? parts[6] : NULL;
    char *eighth = part_count > 7 ? parts[7] : NULL;
    char *wifi = "X", *bt = "X", *process = "X", *network = "X", *device = "X";
    char *action = NULL, *option = NULL;

    if (part_count >= 9 && rule_id && start && end) {
        wifi = fourth; bt = fifth; process = sixth; network = seventh; device = eighth;
        action = parts[8];
        option = part_count >= 10 ? parts[9] : NULL;
    } else if (rule_id && start && end && fourth && fifth && sixth && seventh) {
        wifi = fourth; bt = fifth;
        if (eighth || (strcmp(seventh, "true") != 0 && strcmp(seventh, "false") != 0)) {
            process = sixth; action = seventh; option = eighth;
        } else {
            action = sixth; option = seventh;
        }
    } else if (rule_id && start && end && fourth && fifth && sixth) {
        wifi = fourth; bt = fifth; action = sixth;
    } else if (rule_id && start && end && fourth) {
        action = fourth;
    }

    if (!action ||
        !time_matches_ranges(start, end, current_minute) ||
        !wifi_matches(wifi, context) || !bt_matches(bt, context) ||
        !process_matches(process, context) || !network_matches(network, context) ||
        !device_matches(device, context)) {
        return POLICY_ALLOW;
    }

    if (strstr(action, "deny") && strstr(action, "hide")) {
        set_action(out_action, out_action_size, "DENY_ACCESS_HIDE");
        return POLICY_DENY_HIDE;
    }
    if (strstr(action, "deny")) {
        int hide = option && strcmp(option, "true") == 0;
        set_action(out_action, out_action_size,
                   hide ? "DENY_ACCESS_HIDE" : "DENY_ACCESS");
        return hide ? POLICY_DENY_HIDE : POLICY_DENY;
    }
    if (strstr(action, "read_only")) {
        set_action(out_action, out_action_size, "READ_ONLY_MODE");
        return POLICY_READ_ONLY;
    }
    if (strstr(action, "auto_run")) {
        set_action(out_action, out_action_size, "AUTO_RUN_ALLOW");
        return POLICY_AUTO_RUN;
    }
    if (strstr(action, "show")) {
        set_action(out_action, out_action_size, "SHOW_ALLOW");
        return POLICY_SHOW;
    }
    if (strstr(action, "hide")) {
        set_action(out_action, out_action_size, "HIDE");
        return POLICY_HIDE;
    }
    return POLICY_ALLOW;
}
