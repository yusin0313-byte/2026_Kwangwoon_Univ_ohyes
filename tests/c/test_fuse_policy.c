#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "policy_eval.h"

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
        12, &context, action, sizeof(action));
    assert(status == POLICY_DENY);
    assert(strcmp(action, "DENY_ACCESS") == 0);
}

static void test_each_mismatched_dimension_allows_access(void)
{
    Context context = sample_context();
    assert(policy_eval_line(
        "rule|9|18|other-wifi|11:22:33:44:55:66|/usr/bin/firefox|"
        "vpn:on|device:usb:disk:SN123:drive|deny|false",
        12, &context, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line(
        "rule|9|18|AA:BB:CC:DD:EE:FF|other-bt|/usr/bin/firefox|"
        "vpn:on|device:usb:disk:SN123:drive|deny|false",
        12, &context, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line(
        "rule|9|18|AA:BB:CC:DD:EE:FF|11:22:33:44:55:66|/usr/bin/other|"
        "vpn:on|device:usb:disk:SN123:drive|deny|false",
        12, &context, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line(
        "rule|9|18|AA:BB:CC:DD:EE:FF|11:22:33:44:55:66|/usr/bin/firefox|"
        "vpn:off|device:usb:disk:SN123:drive|deny|false",
        12, &context, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line(
        "rule|9|18|AA:BB:CC:DD:EE:FF|11:22:33:44:55:66|/usr/bin/firefox|"
        "vpn:on|device:usb:disk:OTHER:drive|deny|false",
        12, &context, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line(
        "rule|9|18|AA:BB:CC:DD:EE:FF|11:22:33:44:55:66|/usr/bin/firefox|"
        "vpn:on|device:usb:disk:SN123:drive|deny|false",
        20, &context, NULL, 0) == POLICY_ALLOW);
}

static void test_overnight_and_multiple_time_ranges(void)
{
    assert(policy_eval_line("r|22,9|2,10|deny", 23, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|22,9|2,10|deny", 9, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|22,9|2,10|deny", 12, NULL, NULL, 0) == POLICY_ALLOW);
}

static void test_minute_accurate_and_weekday_schedules(void)
{
    const char *weekday_rule = "r|09:00|09:30|X|X|X|X|X|deny|1,3,5";
    assert(policy_eval_line_at(weekday_rule, 8, 59, 1, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(weekday_rule, 9, 0, 1, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(weekday_rule, 9, 30, 2, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(weekday_rule, 9, 30, 3, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(weekday_rule, 9, 31, 1, NULL, NULL, 0) == POLICY_ALLOW);

    const char *weekday_rule_outside = "r|09:00|18:00|X|X|X|X|X|deny|!1,2,3,4,5";
    assert(policy_eval_line_at(weekday_rule_outside, 10, 0, 1, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(weekday_rule_outside, 19, 0, 1, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(weekday_rule_outside, 10, 0, 6, NULL, NULL, 0) == POLICY_DENY);

    const char *multi_range_outside = "r|09:00,13:00|10:00,14:00|X|X|X|X|X|deny|!1,2,3,4,5";
    assert(policy_eval_line_at(multi_range_outside, 9, 30, 1, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(multi_range_outside, 11, 0, 1, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(multi_range_outside, 13, 30, 1, NULL, NULL, 0) == POLICY_ALLOW);

    const char *friday_night = "r|22:30|06:00|X|X|X|X|X|deny|false|5";
    assert(policy_eval_line_at(friday_night, 22, 29, 5, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(friday_night, 22, 30, 5, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(friday_night, 1, 0, 6, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(friday_night, 6, 0, 6, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(friday_night, 6, 1, 6, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(friday_night, 1, 0, 7, NULL, NULL, 0) == POLICY_ALLOW);

    const char *friday_night_outside = "r|22:30|06:00|X|X|X|X|X|deny|false|!5";
    assert(policy_eval_line_at(friday_night_outside, 22, 30, 5, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(friday_night_outside, 1, 0, 6, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(friday_night_outside, 12, 0, 6, NULL, NULL, 0) == POLICY_DENY);

    assert(policy_eval_line_at("r|23:30|00:00|deny", 23, 30, 7, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at("r|23:30|00:00|deny", 0, 0, 1, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at("r|00:00|00:00|deny", 0, 0, 1, NULL, NULL, 0) == POLICY_DENY);
}

static void test_invalid_new_time_formats_never_activate(void)
{
    const char *invalid_times[] = {"09:15", "09:45", "9:00", "18:59"};
    for (size_t index = 0; index < sizeof(invalid_times) / sizeof(invalid_times[0]); index++) {
        char policy[128];
        snprintf(policy, sizeof(policy), "r|%s|10:00|deny", invalid_times[index]);
        assert(policy_eval_line_at(policy, 9, 30, 1, NULL, NULL, 0) == POLICY_ALLOW);
    }
    assert(policy_eval_line_at("r|X|09:15|deny", 9, 30, 1, NULL, NULL, 0) == POLICY_ALLOW);
}

static void test_weekday_csv_validation_matches_other_policy_evaluators(void)
{
    const char *valid_rule = "r|09:00|18:00|X|X|X|X|X|deny|1,2,3";
    const char *negated_rule = "r|09:00|18:00|X|X|X|X|X|deny|!1,2,3";
    const char *time_only_negated = "r|09:00|18:00|X|X|X|X|X|deny|!X";
    assert(policy_eval_line_at(valid_rule, 10, 0, 1, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(negated_rule, 10, 0, 1, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(time_only_negated, 10, 0, 1, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(time_only_negated, 19, 0, 1, NULL, NULL, 0) == POLICY_DENY);

    const char *invalid_weekdays[] = {
        "1,", ",1", "1,,2", "!1,", "!,1", "!1,,2", "1, ,2"
    };
    for (size_t i = 0; i < sizeof(invalid_weekdays) / sizeof(invalid_weekdays[0]); i++) {
        char policy[160];
        snprintf(policy, sizeof(policy), "r|09:00|18:00|X|X|X|X|X|deny|%s", invalid_weekdays[i]);
        assert(policy_eval_line_at(policy, 10, 0, 1, NULL, NULL, 0) == POLICY_ALLOW);
    }
}

static void test_legacy_hour_and_unrestricted_weekdays_remain_compatible(void)
{
    assert(policy_eval_line_at("r|9|18|deny", 18, 59, 2, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at("r|9|18|deny", 19, 0, 2, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at("r|09:00|10:00|X|X|X|X|X|deny", 9, 30, 7,
                               NULL, NULL, 0) == POLICY_DENY);
}

static void test_negative_context_conditions(void)
{
    Context context = sample_context();
    /* Existing positive matching remains unchanged. */
    assert(policy_eval_line("r|X|X|AA:BB:CC:DD:EE:FF|X|deny", 12, &context,
                            NULL, 0) == POLICY_DENY);

    /* A negative list matches only when every listed value is absent. */
    assert(policy_eval_line("r|X|X|!other-wifi,another-wifi|X|deny", 12, &context,
                            NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|X|X|!AA:BB:CC:DD:EE:FF,other-wifi|X|deny", 12, &context,
                            NULL, 0) == POLICY_ALLOW);
    context.Wifis[0].signal = 0;
    assert(policy_eval_line("r|X|X|!AA:BB:CC:DD:EE:FF|X|deny", 12, &context,
                            NULL, 0) == POLICY_DENY);

    context = sample_context();
    assert(policy_eval_line("r|X|X|!office,guest|X|deny", 12, &context,
                            NULL, 0) == POLICY_DENY);
    snprintf(context.Wifis[0].bssid, sizeof(context.Wifis[0].bssid), "guest");
    assert(policy_eval_line("r|X|X|!office,guest|X|deny", 12, &context,
                            NULL, 0) == POLICY_ALLOW);
    context = sample_context();
    assert(policy_eval_line("r|X|X|X|!11:22:33:44:55:66|deny", 12, &context,
                            NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line("r|X|X|X|!other-bt|deny", 12, &context,
                            NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|X|X|X|X|!/usr/bin/firefox|deny", 12, &context,
                            NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line("r|X|X|X|X|!/usr/bin/other|deny", 12, &context,
                            NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|X|X|X|X|X|!vpn:on|X|deny", 12, &context,
                            NULL, 0) == POLICY_ALLOW);
    context.GW.tun0 = 0;
    assert(policy_eval_line("r|X|X|X|X|X|!vpn:on|X|deny", 12, &context,
                            NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|X|X|X|X|X|X|!device:usb:disk:SN123:drive|deny", 12,
                            &context, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line("r|X|X|X|X|X|X|!device:usb:disk:other:drive|deny", 12,
                            &context, NULL, 0) == POLICY_DENY);

    /* Every field still participates in the existing AND relationship. */
    assert(policy_eval_line("r|X|X|!office-wifi|X|!/usr/bin/firefox|!vpn:on|X|deny", 12,
                            &context, NULL, 0) == POLICY_ALLOW);
    context.process.count = 0;
    assert(policy_eval_line("r|X|X|!office-wifi|X|!/usr/bin/firefox|!vpn:on|!device:usb:disk:other:drive|deny", 12,
                            &context, NULL, 0) == POLICY_DENY);

    /* A malformed xattr condition never becomes an active policy. */
    const char *invalid_conditions[] = {
        "!", ",", ",,", "office,", ",office", "office,,guest",
        "office, !guest", "!office,!guest", "!X", "office, ,guest"
    };
    for (size_t i = 0; i < sizeof(invalid_conditions) / sizeof(invalid_conditions[0]); i++) {
        char policy[256];
        snprintf(policy, sizeof(policy), "r|X|X|%s|X|deny", invalid_conditions[i]);
        assert(policy_eval_line(policy, 12, &context, NULL, 0) == POLICY_ALLOW);
    }
}

static void test_whole_policy_mismatch_mode(void)
{
    Context context = sample_context();
    const char *rule =
        "outside|09:00|18:00|AA:BB:CC:DD:EE:FF|X|X|vpn:on|X|deny|false|1,2,3,4,5|mode:mismatch";

    /* The base AND matches during office hours on the office network. */
    assert(policy_eval_line_at(rule, 10, 0, 1, &context, NULL, 0) == POLICY_ALLOW);
    /* Any configured predicate failing activates the policy. */
    assert(policy_eval_line_at(rule, 19, 0, 1, &context, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(rule, 10, 0, 6, &context, NULL, 0) == POLICY_DENY);
    snprintf(context.Wifis[0].bssid, sizeof(context.Wifis[0].bssid), "outside-wifi");
    assert(policy_eval_line_at(rule, 10, 0, 1, &context, NULL, 0) == POLICY_DENY);
    context = sample_context();
    context.GW.tun0 = 0;
    assert(policy_eval_line_at(rule, 10, 0, 1, &context, NULL, 0) == POLICY_DENY);

    /* A global mismatch without an actual condition is never active. */
    assert(policy_eval_line_at("empty|X|X|X|X|X|X|X|deny|false|mode:mismatch",
                               10, 0, 1, &context, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at("bad|X|X|office,|X|X|X|X|deny|false|mode:mismatch",
                               10, 0, 1, &context, NULL, 0) == POLICY_ALLOW);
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
    test_minute_accurate_and_weekday_schedules();
    test_invalid_new_time_formats_never_activate();
    test_weekday_csv_validation_matches_other_policy_evaluators();
    test_legacy_hour_and_unrestricted_weekdays_remain_compatible();
    test_negative_context_conditions();
    test_whole_policy_mismatch_mode();
    test_deny_hide_and_read_only_statuses();
    test_legacy_policy_formats_remain_supported();
    test_show_and_auto_run_are_explicit_allowing_overrides();
    puts("PASS: FUSE policy evaluation tests");
    return 0;
}
