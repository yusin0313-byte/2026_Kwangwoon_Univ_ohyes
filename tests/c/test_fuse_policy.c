/*
 * QA-LEVEL: L0
 * QA-WHAT:  정책 문자열 파싱과 6축 문맥 판정 (policy_eval_line)
 * QA-NEEDS: 빌드만
 * QA-RUN:   make test-c
 * QA-COVERS: D1~D8·D16·D17·D18·D19·D20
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

/* K-of-N 용 스캔 목록. 로컬 관리 비트(첫 바이트 & 0x02)가 꺼진 값과 켜진 값을 섞는다.
   (위 sample_context 의 AA:BB:.. 는 0xAA 라 로컬 관리 비트가 켜져 있어 여기 쓰지 않는다) */
static Context wifi_k_context(void)
{
    Context context = {0};
    const char *bssids[] = {
        "1e:39:29:21:55:d3",   /* 로컬 관리 MAC — 이동형 기기. K 에서 빠진다 */
        "58:86:94:00:00:a1",   /* 기기 A 의 BSSID 1 */
        "58:86:94:00:00:a2",   /* 기기 A 의 BSSID 2 (앞 5바이트 같음 → 한 대) */
        "64:e5:99:30:77:fa",   /* 기기 B */
        "88:36:6c:45:d3:d8",   /* 기기 C */
        "00:08:9f:19:be:60",   /* 기기 D */
    };
    const int signals[] = { -45, -50, -52, -55, -60, -70 };
    for (int i = 0; i < 6; i++) {
        snprintf(context.Wifis[i].bssid, sizeof(context.Wifis[i].bssid), "%s", bssids[i]);
        context.Wifis[i].signal = signals[i];
    }
    mark_context_fresh(&context);
    return context;
}

/* wifi 필드 하나만 걸린 deny 정책을 판정한다 — 맞으면 DENY, 안 맞으면 ALLOW */
static int eval_wifi(const char *wifi_field, const char *mode, const Context *context)
{
    char rule[512];
    snprintf(rule, sizeof(rule), "r|X|X|%s|X|X|X|X|deny%s", wifi_field, mode);
    return policy_eval_line(rule, HM(12, 0), context, NULL, 0);
}

static void test_wifi_k_of_n(void)
{
    Context context = wifi_k_context();

    /* 기기 A·B·C 가 보인다 → 3대 */
    assert(eval_wifi("min3,58:86:94:00:00:a1,64:e5:99:30:77:fa,88:36:6c:45:d3:d8", "",
                     &context) == POLICY_DENY);
    /* 같은 기기 A 의 BSSID 둘은 한 대 → A·B 2대. K=3 미달, K=2 충족 */
    assert(eval_wifi("min3,58:86:94:00:00:a1,58:86:94:00:00:a2,64:e5:99:30:77:fa", "",
                     &context) == POLICY_ALLOW);
    assert(eval_wifi("min2,58:86:94:00:00:a1,58:86:94:00:00:a2,64:e5:99:30:77:fa", "",
                     &context) == POLICY_DENY);
    /* 등록했지만 지금 스캔에 없는 AP 는 세지 않는다 */
    assert(eval_wifi("min2,64:e5:99:30:77:fa,00:00:00:00:00:01", "",
                     &context) == POLICY_ALLOW);
    /* 대소문자를 무시한다 (K-of-N 경로) */
    assert(eval_wifi("min1,64:E5:99:30:77:FA", "", &context) == POLICY_DENY);
}

static void test_wifi_k_of_n_ignores_locally_administered(void)
{
    Context context = wifi_k_context();

    /* 로컬 관리 MAC(이동형 기기)은 보여도 K 에 안 들어간다 → B 한 대뿐 */
    assert(eval_wifi("min2,1e:39:29:21:55:d3,64:e5:99:30:77:fa", "", &context) == POLICY_ALLOW);
    assert(eval_wifi("min1,1e:39:29:21:55:d3", "", &context) == POLICY_ALLOW);
    /* 토큰이 없는 옛 OR 경로는 지금처럼 로컬 관리 MAC 도 센다 (동작 유지) */
    assert(eval_wifi("1e:39:29:21:55:d3", "", &context) == POLICY_DENY);
}

static void test_wifi_without_token_keeps_legacy_or(void)
{
    Context context = wifi_k_context();

    /* 하나만 보여도 참 */
    assert(eval_wifi("00:00:00:00:00:01,64:e5:99:30:77:fa", "", &context) == POLICY_DENY);
    /* 옛 경로는 완전 일치(대소문자 구분) 그대로 */
    assert(eval_wifi("64:E5:99:30:77:FA", "", &context) == POLICY_ALLOW);
}

static void test_wifi_malformed_min_token_never_matches(void)
{
    Context context = wifi_k_context();

    assert(eval_wifi("min0,64:e5:99:30:77:fa", "", &context) == POLICY_ALLOW);
    assert(eval_wifi("min17,64:e5:99:30:77:fa", "", &context) == POLICY_ALLOW);
    assert(eval_wifi("minX,64:e5:99:30:77:fa", "", &context) == POLICY_ALLOW);
    assert(eval_wifi("min,64:e5:99:30:77:fa", "", &context) == POLICY_ALLOW);
    /* min 토큰은 첫 항목에만 — 뒤에 있으면 잘못된 조건 */
    assert(eval_wifi("64:e5:99:30:77:fa,min1", "", &context) == POLICY_ALLOW);
    /* 토큰만 있고 BSSID 가 없다 */
    assert(eval_wifi("min1", "", &context) == POLICY_ALLOW);
    /* 잘못된 조건은 mismatch 모드에서도 발동하지 않는다(다른 잘못된 조건과 같은 규칙) */
    assert(eval_wifi("min0,64:e5:99:30:77:fa", "|mode:mismatch", &context) == POLICY_ALLOW);
    assert(eval_wifi("min1", "|mode:mismatch", &context) == POLICY_ALLOW);
}

static void test_wifi_k_of_n_with_mismatch_mode(void)
{
    Context context = wifi_k_context();
    const char *field = "min3,58:86:94:00:00:a1,64:e5:99:30:77:fa,88:36:6c:45:d3:d8";

    /* 3대가 다 보이면 "벗어나지 않음" → 적용 안 됨 */
    assert(eval_wifi(field, "|mode:mismatch", &context) == POLICY_ALLOW);
    /* 기기 C 가 사라지면 2대 → 벗어남 → 차단 */
    context.Wifis[4] = context.Wifis[5];
    memset(&context.Wifis[5], 0, sizeof(context.Wifis[5]));
    assert(eval_wifi(field, "|mode:mismatch", &context) == POLICY_DENY);
}

/* network 필드: 종류가 다르면 AND, 같으면 OR (2026-09-30 변경) */
static void test_network_kinds_are_anded(void)
{
    Context context = sample_context();   /* gw 00:11:22:33:44:55, subnet 192.168.0.20/24, vpn on */
    char rule[256];
#define EVAL_NET(net) (snprintf(rule, sizeof(rule), "r|X|X|X|X|X|%s|X|deny", (net)), \
                       policy_eval_line(rule, HM(12, 0), &context, NULL, 0))

    /* 다른 종류 — 둘 다 맞아야 참 */
    assert(EVAL_NET("gw:00:11:22:33:44:55,vpn:on") == POLICY_DENY);
    assert(EVAL_NET("gw:00:11:22:33:44:55,vpn:off") == POLICY_ALLOW);
    assert(EVAL_NET("gw:ff:ff:ff:ff:ff:ff,vpn:on") == POLICY_ALLOW);   /* 예전 OR 에서는 DENY 였다 */
    assert(EVAL_NET("gw:00:11:22:33:44:55,subnet:192.168.0.20/24,vpn:on") == POLICY_DENY);

    /* 같은 종류 — 하나만 맞아도 참 */
    assert(EVAL_NET("gw:ff:ff:ff:ff:ff:ff,gw:00:11:22:33:44:55") == POLICY_DENY);
    assert(EVAL_NET("gw:ff:ff:ff:ff:ff:ff,gw:00:11:22:33:44:55,vpn:on") == POLICY_DENY);
    assert(EVAL_NET("gw:ff:ff:ff:ff:ff:ff,gw:ee:ee:ee:ee:ee:ee") == POLICY_ALLOW);

    /* 접두어 없는 값은 그 자체가 한 종류 — 문맥에 없으니 불일치 */
    assert(EVAL_NET("office") == POLICY_ALLOW);
    assert(EVAL_NET("office,vpn:on") == POLICY_ALLOW);
#undef EVAL_NET
}

/* 방 조건(network 칸 room:) — 데몬 판정 함수가 등록되지 않은 상태라 상태 없는 기본 판정(거리 ≤ T_in)을 쓴다.
   3상태(직전 유지)는 test_fuse_integration.c 의 test_room_judge_keeps_state_in_between 이 본다 */
#define RM_AP1 "001122334401"
#define RM_AP2 "001122334402"
#define RM_AP3 "001122334403"
#define RM_TOKEN "room:연구실~보통~" RM_AP1 "=-50;" RM_AP2 "=-60;" RM_AP3 "=-70"

static Context room_context(int s1, int s2, int s3)
{
    Context context = sample_context();          /* gw·vpn 등은 sample 그대로 */
    memset(context.Wifis, 0, sizeof(context.Wifis));
    const char *bssids[] = { "00:11:22:33:44:01", "00:11:22:33:44:02", "00:11:22:33:44:03" };
    const int signals[] = { s1, s2, s3 };
    for (int i = 0; i < 3; i++) {
        snprintf(context.Wifis[i].bssid, sizeof(context.Wifis[i].bssid), "%s", bssids[i]);
        context.Wifis[i].signal = signals[i];
    }
    return context;
}

static void test_room_condition(void)
{
    Context inside = room_context(-50, -60, -70);    /* 거리 0 */
    Context outside = room_context(-75, -80, -80);   /* 거리 (25+20+10)/3 ≈ 18.3 */
    char rule[512];
    char action[64];

    /* 방 안이면 차단, 밖이면 통과 */
    snprintf(rule, sizeof(rule), "r|X|X|X|X|X|%s|X|deny", RM_TOKEN);
    assert(policy_eval_line(rule, HM(12, 0), &inside, NULL, 0) == POLICY_DENY);
    assert(policy_eval_line(rule, HM(12, 0), &outside, NULL, 0) == POLICY_ALLOW);

    /* "방 밖이면 차단" = mismatch */
    snprintf(rule, sizeof(rule), "r|X|X|X|X|X|%s|X|deny|mode:mismatch", RM_TOKEN);
    assert(policy_eval_line(rule, HM(12, 0), &inside, NULL, 0) == POLICY_ALLOW);
    assert(policy_eval_line(rule, HM(12, 0), &outside, NULL, 0) == POLICY_DENY);

    /* 다른 종류(gw)와는 AND */
    snprintf(rule, sizeof(rule), "r|X|X|X|X|X|%s,gw:00:11:22:33:44:55|X|deny", RM_TOKEN);
    assert(policy_eval_line(rule, HM(12, 0), &inside, NULL, 0) == POLICY_DENY);
    snprintf(rule, sizeof(rule), "r|X|X|X|X|X|%s,gw:ff:ff:ff:ff:ff:ff|X|deny", RM_TOKEN);
    assert(policy_eval_line(rule, HM(12, 0), &inside, NULL, 0) == POLICY_ALLOW);

    /* 잘못된 room 토큰은 줄 전체 무시 — mismatch 여도 발동 안 함 */
    assert(policy_eval_line("r|X|X|X|X|X|room:a~크게~" RM_AP1 "=-50|X|deny|mode:mismatch",
                            HM(12, 0), &outside, NULL, 0) == POLICY_ALLOW);

    /* 신선도 — 방 판정은 WiFi 스캔을 쓰므로 wifi 감지기가 멎으면(91초) 조건과 무관하게 차단 */
    Context stale = inside;
    stale.wifi_updated_at = time(NULL) - 91;
    memset(action, 0, sizeof(action));
    /* show(허용)이어도 낡으면 차단이다 — 판정보다 신선도 검사가 먼저 */
    snprintf(rule, sizeof(rule), "r|X|X|X|X|X|%s|X|show", RM_TOKEN);
    assert(policy_eval_line(rule, HM(12, 0), &stale, action, sizeof(action)) == POLICY_DENY);
    assert(strcmp(action, POLICY_ACTION_CONTEXT_TIMEOUT) == 0);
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
    test_wifi_k_of_n();
    test_wifi_k_of_n_ignores_locally_administered();
    test_wifi_without_token_keeps_legacy_or();
    test_wifi_malformed_min_token_never_matches();
    test_wifi_k_of_n_with_mismatch_mode();
    test_network_kinds_are_anded();
    test_room_condition();
    puts("PASS: FUSE policy evaluation tests");
    return 0;
}
