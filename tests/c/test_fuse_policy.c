/*
 * QA-LEVEL: L0
 * QA-WHAT:  정책 문자열 파싱과 6축 문맥 판정 (policy_eval_line)
 * QA-NEEDS: 빌드만
 * QA-RUN:   make test-c
 * QA-COVERS: D1~D8
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "policy_eval.h"

/* policy_eval_line() 은 하루 기준 분(0~1439)을 받는다. 시:분을 그대로 적기 위한 것. */
#define HM(hour, minute) ((hour) * 60 + (minute))

static Context sample_context(void)
{
    Context context = {0};
    snprintf(context.Wifis[0].bssid, sizeof(context.Wifis[0].bssid), "AA:BB:CC:DD:EE:FF");
    context.Wifis[0].signal = -40;
    snprintf(context.bt[0].mac, sizeof(context.bt[0].mac), "11:22:33:44:55:66");
    context.bt[0].rssi = -35;
    context.process.count = 1;
    snprintf(context.process.list[0].path, sizeof(context.process.list[0].path),
             "/usr/bin/firefox");
    snprintf(context.GW.gw_mac, sizeof(context.GW.gw_mac), "00:11:22:33:44:55");
    snprintf(context.GW.subnet, sizeof(context.GW.subnet), "192.168.0.20/24");
    context.GW.tun0 = 1;
    context.Devices.count = 1;
    snprintf(context.Devices.list[0].subsystem,
             sizeof(context.Devices.list[0].subsystem), "usb");
    snprintf(context.Devices.list[0].model,
             sizeof(context.Devices.list[0].model), "disk");
    snprintf(context.Devices.list[0].serial,
             sizeof(context.Devices.list[0].serial), "SN123");
    snprintf(context.Devices.list[0].name,
             sizeof(context.Devices.list[0].name), "drive");
    return context;
}

static void test_latest_policy_matches_every_context_dimension(void)
{
    Context context = sample_context();
    char action[64] = {0};
    int status = policy_eval_line(
        "rule|9|18|AA:BB:CC:DD:EE:FF|11:22:33:44:55:66|/usr/bin/firefox|"
        "vpn:on|device:usb:disk:SN123:drive|deny|false",
        HM(12, 0), &context, action, sizeof(action));
    assert(status == POLICY_DENY);
    assert(strcmp(action, "DENY_ACCESS") == 0);
}

static void test_each_mismatched_dimension_allows_access(void)
{
    Context context = sample_context();
    assert(policy_eval_line(
        "rule|9|18|other-wifi|11:22:33:44:55:66|/usr/bin/firefox|"
        "vpn:on|device:usb:disk:SN123:drive|deny|false",
        HM(12, 0), &context, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line(
        "rule|9|18|AA:BB:CC:DD:EE:FF|other-bt|/usr/bin/firefox|"
        "vpn:on|device:usb:disk:SN123:drive|deny|false",
        HM(12, 0), &context, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line(
        "rule|9|18|AA:BB:CC:DD:EE:FF|11:22:33:44:55:66|/usr/bin/other|"
        "vpn:on|device:usb:disk:SN123:drive|deny|false",
        HM(12, 0), &context, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line(
        "rule|9|18|AA:BB:CC:DD:EE:FF|11:22:33:44:55:66|/usr/bin/firefox|"
        "vpn:off|device:usb:disk:SN123:drive|deny|false",
        HM(12, 0), &context, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line(
        "rule|9|18|AA:BB:CC:DD:EE:FF|11:22:33:44:55:66|/usr/bin/firefox|"
        "vpn:on|device:usb:disk:OTHER:drive|deny|false",
        HM(12, 0), &context, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line(
        "rule|9|18|AA:BB:CC:DD:EE:FF|11:22:33:44:55:66|/usr/bin/firefox|"
        "vpn:on|device:usb:disk:SN123:drive|deny|false",
        HM(20, 0), &context, NULL, 0) == POLICY_ALLOW);
}

static void test_overnight_and_multiple_time_ranges(void)
{
    assert(policy_eval_line("r|22,9|2,10|deny", HM(23, 0), NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|22,9|2,10|deny", HM(9, 0), NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|22,9|2,10|deny", HM(12, 0), NULL, NULL, 0) == POLICY_ALLOW);
}

static void test_connected_bt_is_separate_from_scanned_bt(void)
{
    /* 연결된 기기만 있고 주변 스캔은 비어 있는 상태 */
    Context context = {0};
    snprintf(context.connected_bt[0].mac, sizeof(context.connected_bt[0].mac),
             "AA:BB:CC:11:22:33");
    /* 연결된 기기는 rssi 가 0 으로 올라올 수 있다 — 그래도 잡혀야 한다 */

    /* network 의 connected_bt: 로는 잡힌다 */
    assert(policy_eval_line(
        "r|X|X|X|X|X|connected_bt:AA:BB:CC:11:22:33|X|deny",
        0, &context, NULL, 0) == POLICY_DENY);

    /* bt 필드(주변 스캔)로는 안 잡힌다 — 두 조건이 갈라져 있다는 뜻 */
    assert(policy_eval_line(
        "r|X|X|X|AA:BB:CC:11:22:33|X|X|X|deny",
        0, &context, NULL, 0) == POLICY_ALLOW);

    /* 연결이 끊기면(목록이 비면) 조건도 풀린다 */
    Context empty = {0};
    assert(policy_eval_line(
        "r|X|X|X|X|X|connected_bt:AA:BB:CC:11:22:33|X|deny",
        0, &empty, NULL, 0) == POLICY_ALLOW);
}

static void test_minute_level_time_ranges(void)
{
    /* 분을 적으면 그 분부터·그 분까지다 */
    assert(policy_eval_line("r|9:30|10:30|deny", HM(9, 29), NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line("r|9:30|10:30|deny", HM(9, 30), NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|9:30|10:30|deny", HM(10, 30), NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|9:30|10:30|deny", HM(10, 31), NULL, NULL, 0) == POLICY_ALLOW);

    /* 분을 안 적으면 00분이다 — 끝이 18 이면 18:00 까지다 */
    assert(policy_eval_line("r|9|18|deny", HM(18, 0), NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|9|18|deny", HM(18, 1), NULL, NULL, 0) == POLICY_ALLOW);

    /* 밤을 넘기는 구간도 분 단위로 판정된다 */
    assert(policy_eval_line("r|22:30|6:15|deny", HM(22, 29), NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line("r|22:30|6:15|deny", HM(23, 0), NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|22:30|6:15|deny", HM(6, 15), NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|22:30|6:15|deny", HM(6, 16), NULL, NULL, 0) == POLICY_ALLOW);

    /* 시·분 범위를 벗어난 값은 조건으로 치지 않는다 */
    assert(policy_eval_line("r|9:70|10:00|deny", HM(9, 30), NULL, NULL, 0) == POLICY_ALLOW);
}

static void test_deny_hide_and_read_only_statuses(void)
{
    char action[64] = {0};
    assert(policy_eval_line("r|X|X|X|X|X|X|X|deny|true", 0, NULL,
                            action, sizeof(action)) == POLICY_DENY_HIDE);
    assert(strcmp(action, "DENY_ACCESS_HIDE") == 0);

    memset(action, 0, sizeof(action));
    assert(policy_eval_line("r|X|X|read_only", 0, NULL,
                            action, sizeof(action)) == POLICY_READ_ONLY);
    assert(strcmp(action, "READ_ONLY_MODE") == 0);
}

static void test_legacy_policy_formats_remain_supported(void)
{
    assert(policy_eval_line("r|X|X|deny", 0, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|X|X|wifi|bt|deny", 0, NULL, NULL, 0) == POLICY_ALLOW);

    Context context = sample_context();
    assert(policy_eval_line(
        "r|X|X|AA:BB:CC:DD:EE:FF|11:22:33:44:55:66|deny",
        0, &context, NULL, 0) == POLICY_DENY);
}

static void test_show_and_auto_run_are_explicit_allowing_overrides(void)
{
    Context context = sample_context();
    char action[64] = {0};
    assert(policy_eval_line(
        "r|X|X|X|X|X|vpn:on|device:usb:disk:SN123:drive|show|false",
        0, &context,
                            action, sizeof(action)) == POLICY_SHOW);
    assert(strcmp(action, "SHOW_ALLOW") == 0);

    memset(action, 0, sizeof(action));
    assert(policy_eval_line("r|X|X|auto_run", 0, NULL,
                            action, sizeof(action)) == POLICY_AUTO_RUN);
    assert(strcmp(action, "AUTO_RUN_ALLOW") == 0);

    memset(action, 0, sizeof(action));
    assert(policy_eval_line("r|X|X|hide", 0, NULL,
                            action, sizeof(action)) == POLICY_HIDE);
    assert(strcmp(action, "HIDE") == 0);
}

int main(void)
{
    test_latest_policy_matches_every_context_dimension();
    test_each_mismatched_dimension_allows_access();
    test_overnight_and_multiple_time_ranges();
    test_minute_level_time_ranges();
    test_connected_bt_is_separate_from_scanned_bt();
    test_deny_hide_and_read_only_statuses();
    test_legacy_policy_formats_remain_supported();
    test_show_and_auto_run_are_explicit_allowing_overrides();
    puts("PASS: FUSE policy evaluation tests");
    return 0;
}
