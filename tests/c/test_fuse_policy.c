/*
 * QA-LEVEL: L0
 * QA-WHAT:  정책 문자열 파싱과 6축 문맥 판정 (policy_eval_line)
 * QA-NEEDS: 빌드만
 * QA-RUN:   make test-c
 * QA-COVERS: D1~D8·D16·D17
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "policy_eval.h"

/* policy_eval_line() 은 하루 기준 분(0~1439)을 받는다. 시:분을 그대로 적기 위한 것. */
#define HM(hour, minute) ((hour) * 60 + (minute))

/* 문맥의 감지기별 갱신시각을 지금으로 맞춘다.
   판정기는 조건을 보기 전에 신선도부터 보고, 갱신시각 0 은 "감지기가 한 번도 안 떴다" 로
   쳐서 차단한다. 조건 판정 자체를 검증하려는 테스트는 이걸 거친 문맥을 써야 한다. */
static void mark_context_fresh(Context *context)
{
    time_t now = time(NULL);
    context->bt_updated_at = now;
    context->connected_bt_updated_at = now;
    context->wifi_updated_at = now;
    context->connected_wifi_updated_at = now;
    context->process_updated_at = now;
    context->gateway_updated_at = now;
    context->device_updated_at = now;
}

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
    mark_context_fresh(&context);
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
    mark_context_fresh(&context);
    snprintf(context.connected_bt[0].mac, sizeof(context.connected_bt[0].mac),
             "AA:BB:CC:11:22:33");
    /* 연결된 기기는 rssi 가 0 으로 올라올 수 있다 — 그래도 잡혀야 한다 */

    /* network 의 connected_bt: 로는 잡힌다 */
    assert(policy_eval_line_at(
        "r|X|X|X|X|X|connected_bt:AA:BB:CC:11:22:33|X|deny",
        0, 0, 1, &context, NULL, 0) == POLICY_DENY);

    /* bt 필드(주변 스캔)로는 안 잡힌다 — 두 조건이 갈라져 있다는 뜻 */
    assert(policy_eval_line_at(
        "r|X|X|X|AA:BB:CC:11:22:33|X|X|X|deny",
        0, 0, 1, &context, NULL, 0) == POLICY_ALLOW);

    /* 연결이 끊기면(목록이 비면) 조건도 풀린다 */
    Context empty = {0};
    mark_context_fresh(&empty);   /* 비어 있는 것과 모르는 것은 다르다 — 신선해야 "끊겼다" 가 된다 */
    assert(policy_eval_line_at(
        "r|X|X|X|X|X|connected_bt:AA:BB:CC:11:22:33|X|deny",
        0, 0, 1, &empty, NULL, 0) == POLICY_ALLOW);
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
    assert(policy_eval_line("r|9:5|10:00|deny", HM(9, 30), NULL, NULL, 0) == POLICY_ALLOW);

    /* 1분 단위 경계 — 30분 슬롯이 아니어도 그 분부터·그 분까지다 */
    assert(policy_eval_line("r|09:15|09:45|deny", HM(9, 14), NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line("r|09:15|09:45|deny", HM(9, 15), NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|09:15|09:45|deny", HM(9, 45), NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line("r|09:15|09:45|deny", HM(9, 46), NULL, NULL, 0) == POLICY_ALLOW);
}

static void test_minute_accurate_and_weekday_schedules(void)
{
    const char *weekday_rule = "r|09:00|09:30|X|X|X|X|X|deny|1,3,5";
    assert(policy_eval_line_at(weekday_rule, 8, 59, 1, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(weekday_rule, 9, 0, 1, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(weekday_rule, 9, 30, 2, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(weekday_rule, 9, 30, 3, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(weekday_rule, 9, 31, 1, NULL, NULL, 0) == POLICY_ALLOW);

    const char *friday_night = "r|22:30|06:00|X|X|X|X|X|deny|false|5";
    assert(policy_eval_line_at(friday_night, 22, 29, 5, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(friday_night, 22, 30, 5, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(friday_night, 1, 0, 6, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(friday_night, 6, 0, 6, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at(friday_night, 6, 1, 6, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at(friday_night, 1, 0, 7, NULL, NULL, 0) == POLICY_ALLOW);

    assert(policy_eval_line_at("r|23:30|00:00|deny", 23, 30, 7, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at("r|23:30|00:00|deny", 0, 0, 1, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at("r|00:00|00:00|deny", 0, 0, 1, NULL, NULL, 0) == POLICY_DENY);
}

static void test_invalid_new_time_formats_never_activate(void)
{
    /* 분은 0~59 를 모두 받지만, 형식이 깨진 값은 조건으로 치지 않는다 */
    const char *invalid_times[] = {"09:60", "24:00", "9:5", "09:", "0915", "09:15:00"};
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
    assert(policy_eval_line_at(valid_rule, 10, 0, 1, NULL, NULL, 0) == POLICY_DENY);

    const char *invalid_weekdays[] = {
        "!1", "!1,2,3", "!X", "1,", ",1", "1,,2", "!1,", "!,1", "!1,,2", "1, ,2"
    };
    for (size_t i = 0; i < sizeof(invalid_weekdays) / sizeof(invalid_weekdays[0]); i++) {
        char policy[160];
        snprintf(policy, sizeof(policy), "r|09:00|18:00|X|X|X|X|X|deny|%s", invalid_weekdays[i]);
        assert(policy_eval_line_at(policy, 10, 0, 1, NULL, NULL, 0) == POLICY_ALLOW);
    }
}

static void test_legacy_hour_and_unrestricted_weekdays_remain_compatible(void)
{
    /* 분을 안 적은 옛 값은 00분이다 — 끝이 18 이면 18:00 까지다 */
    assert(policy_eval_line_at("r|9|18|deny", 18, 0, 2, NULL, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line_at("r|9|18|deny", 18, 1, 2, NULL, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line_at("r|09:00|10:00|X|X|X|X|X|deny", 9, 30, 7,
                               NULL, NULL, 0) == POLICY_DENY);
}

static void test_negated_context_conditions_never_activate(void)
{
    Context context = sample_context();
    assert(policy_eval_line("r|X|X|AA:BB:CC:DD:EE:FF|X|deny", 12, &context,
                            NULL, 0) == POLICY_DENY);
    const char *invalid_conditions[] = {"!office", "!office,guest", "!", "office, !guest", "!X"};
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
    /* 조건이 전부 X 인 줄은 신선도를 안 보므로 문맥이 NULL 이어도 된다 */
    assert(policy_eval_line("r|X|X|deny", 0, NULL, NULL, 0) == POLICY_DENY);

    Context context = sample_context();

    /* 6필드 legacy — "wifi"/"bt" 는 어느 BSSID·MAC 과도 안 맞으므로 ALLOW.
       여기서 보려는 것은 필드 수 분기(파싱)이므로 신선한 문맥을 준다.
       문맥을 NULL 로 넘기면 조건이 있는 줄은 신선도 관문에서 fail-close 로
       차단되어(policy_eval.c:419) 조건 비교에 도달하지 못한다. */
    assert(policy_eval_line("r|X|X|wifi|bt|deny", 0, &context, NULL, 0) == POLICY_ALLOW);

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

static void test_parse_once_evaluation_matches_compatibility_wrapper(void)
{
    Context context = sample_context();
    const char *line =
        "cached|9|18|AA:BB:CC:DD:EE:FF|11:22:33:44:55:66|/usr/bin/firefox|"
        "vpn:on|device:usb:disk:SN123:drive|deny|true";
    ParsedPolicyLine parsed;
    char parsed_action[64] = {0};
    char wrapper_action[64] = {0};

    assert(policy_parse_line(line, &parsed) == 0);
    int parsed_status = policy_eval_parsed_line(
        &parsed, HM(12, 0), &context, parsed_action, sizeof(parsed_action));
    int wrapper_status = policy_eval_line(
        line, HM(12, 0), &context, wrapper_action, sizeof(wrapper_action));

    assert(parsed_status == wrapper_status);
    assert(parsed_status == POLICY_DENY_HIDE);
    assert(strcmp(parsed_action, wrapper_action) == 0);
}

static void test_parse_once_preserves_weekday_and_mismatch_fields(void)
{
    Context context = sample_context();
    const char *line =
        "cached|09:00|18:00|AA:BB:CC:DD:EE:FF|X|X|vpn:on|X|deny|false|"
        "1,2,3,4,5|mode:mismatch";
    ParsedPolicyLine parsed;

    assert(policy_parse_line(line, &parsed) == 0);
    assert(parsed.part_count == 12);
    assert(policy_eval_parsed_line_at(&parsed, 10, 0, 1, &context, NULL, 0) ==
           POLICY_ALLOW);
    assert(policy_eval_parsed_line_at(&parsed, 10, 0, 6, &context, NULL, 0) ==
           POLICY_DENY);
    assert(policy_eval_line_at(line, 10, 0, 6, &context, NULL, 0) ==
           POLICY_DENY);
}

/* 신선도 관문을 검증한다. 정책이 쓰는 축의 문맥이 임계를 넘겨 낡으면 조건이 맞아도
   차단하고(fail-close), 정책이 안 쓰는 축이 낡은 것은 판정에 영향을 주지 않는다.
   앞은 감지기를 죽여 판정을 고정하는 우회를 막고, 뒤는 감지기 없이 도는 구성
   (./test.sh webui)이 통째로 잠기지 않게 한다. */
static void test_stale_context_denies_only_when_the_axis_is_used(void)
{
    const char *wifi_rule = "r|X|X|AA:BB:CC:DD:EE:FF|X|X|X|X|deny|false";
    char action[64] = {0};

    /* 쓰는 축(wifi)이 낡으면 조건이 맞아도 차단이고, 사유가 따로 붙는다 */
    Context stale = sample_context();
    stale.wifi_updated_at = time(NULL) - 600;          /* 임계 90초를 넘김 */
    assert(policy_eval_line(wifi_rule, HM(12, 0), &stale,
                            action, sizeof(action)) == POLICY_DENY);
    assert(strcmp(action, POLICY_ACTION_CONTEXT_TIMEOUT) == 0);

    /* 안 쓰는 축(device)이 낡은 것은 무관하다 — 평소대로 조건으로 판정된다 */
    Context other = sample_context();
    other.device_updated_at = time(NULL) - 600;
    memset(action, 0, sizeof(action));
    assert(policy_eval_line(wifi_rule, HM(12, 0), &other,
                            action, sizeof(action)) == POLICY_DENY);
    assert(strcmp(action, "DENY_ACCESS") == 0);        /* 낡아서가 아니라 맞아서 */

    /* 갱신시각 0(감지기가 한 번도 안 뜸)도 낡음이다 */
    Context never = sample_context();
    never.wifi_updated_at = 0;
    assert(policy_eval_line(wifi_rule, HM(12, 0), &never, NULL, 0) == POLICY_DENY);

    /* 조건이 없는 정책은 신선도를 보지 않는다 — 시간만 쓰는 정책이 잠기면 안 된다 */
    Context all_stale = {0};
    assert(policy_eval_line("r|9|18|deny", HM(12, 0), &all_stale, NULL, 0) == POLICY_DENY);

    /* 문맥 구조체 자체가 없는 경우(NULL)도 낡음으로 친다.
       데몬에서 이것은 shm_snapshot() 이 실패했다는 뜻이라, 문맥을 모르는 채
       통과시키면 fail-open 이 된다. 갱신시각을 읽을 대상이 없으니 "모르면 막는다".
       단 조건이 전부 X 인 줄은 애초에 신선도를 안 보므로 NULL 이어도 평소대로 판정된다. */
    memset(action, 0, sizeof(action));
    assert(policy_eval_line(wifi_rule, HM(12, 0), NULL,
                            action, sizeof(action)) == POLICY_DENY);
    assert(strcmp(action, POLICY_ACTION_CONTEXT_TIMEOUT) == 0);
    assert(policy_eval_line("r|9|18|deny", HM(12, 0), NULL, NULL, 0) == POLICY_DENY);
}

int main(void)
{
    test_latest_policy_matches_every_context_dimension();
    test_each_mismatched_dimension_allows_access();
    test_overnight_and_multiple_time_ranges();
    test_minute_level_time_ranges();
    test_minute_accurate_and_weekday_schedules();
    test_invalid_new_time_formats_never_activate();
    test_weekday_csv_validation_matches_other_policy_evaluators();
    test_legacy_hour_and_unrestricted_weekdays_remain_compatible();
    test_negated_context_conditions_never_activate();
    test_whole_policy_mismatch_mode();
    test_connected_bt_is_separate_from_scanned_bt();
    test_deny_hide_and_read_only_statuses();
    test_legacy_policy_formats_remain_supported();
    test_show_and_auto_run_are_explicit_allowing_overrides();
    test_parse_once_evaluation_matches_compatibility_wrapper();
    test_parse_once_preserves_weekday_and_mismatch_fields();
    test_stale_context_denies_only_when_the_axis_is_used();
    puts("PASS: FUSE policy evaluation tests");
    return 0;
}
