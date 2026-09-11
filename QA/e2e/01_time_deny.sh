#!/usr/bin/env bash
#
# QA-LEVEL: L2
# QA-WHAT:  시간 조건 deny
# QA-NEEDS: 리눅스 + fuse3 (마운트). aggregator 는 꺼야 한다
# QA-RUN:   bash QA/e2e/01_time_deny.sh   (전체는 make qa-e2e)
# QA-COVERS: D3(시간 범위 파싱·분 단위) E2(조상 탐색) E7(open 차단) M1(시간 시나리오)
#
# 01 — 시간 조건 deny
#
# 검증 항목: D3(시간 범위 파싱) E2(조상 탐색) E7(open 차단) M1(시간 시나리오)
#
# 시간은 문맥 주입기로 바꿀 수 없다. get_current_minute() 가 시스템 시각을 읽기 때문이다.
# 그래서 반대로 **현재 시각을 읽어 그에 맞는 정책을 만들어** 검사한다.

source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../tools/qa_lib.sh"

qa_init "01_time_deny" "시간 조건 deny" "$@"
qa_setup

# 시간 조건만 보도록 나머지 축은 전부 비운다.
qa_context --clear

CURRENT_HOUR="$(date +%-H)"

# 시(hour)를 0~23 범위로 감싼다.
wrap_hour() { printf '%d' "$(( ( $1 % 24 + 24 ) % 24 ))"; }

INSIDE_START="$(wrap_hour $((CURRENT_HOUR - 1)))"
INSIDE_END="$(wrap_hour $((CURRENT_HOUR + 1)))"
OUTSIDE_START="$(wrap_hour $((CURRENT_HOUR + 2)))"
OUTSIDE_END="$(wrap_hour $((CURRENT_HOUR + 3)))"

qa_info "현재 시각 ${CURRENT_HOUR}시 기준으로 정책을 생성한다"

# 왜 시각을 읽어와서 정책을 만드나
#   다른 축(wifi/bt/device...)은 fake_context.py 로 원하는 값을 주입할 수 있지만
#   **시간만은 주입할 수 없다.** policy_eval.c 가 시스템 시각을 직접 읽기 때문이다.
#
#   그래서 반대로 간다 — 지금 몇 시인지 먼저 읽고, 그 시각이 "범위 안"이 되는 정책과
#   "범위 밖"이 되는 정책을 그때그때 만들어 낸다. 언제 돌려도 결과가 같아진다.
#
#   부작용: 0시 정각 근처에서는 밤넘김 케이스(3번)가 건너뛰어질 수 있다.

# ---------------------------------------------------------------------------
if qa_should_run 1; then
qa_case "1. 현재 시각이 정책 범위 '안' → 차단"

    qa_mkfile "report.txt" "hello"
    qa_set_policy "report.txt" "r_in|${INSIDE_START}|${INSIDE_END}|X|X|X|X|X|deny|false"
    qa_info "정책 r_in|${INSIDE_START}|${INSIDE_END}|...|deny"

    qa_assert_denied "report.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 2; then
qa_case "2. 현재 시각이 정책 범위 '밖' → 허용"

    qa_mkfile "report2.txt" "hello"
    qa_set_policy "report2.txt" "r_out|${OUTSIDE_START}|${OUTSIDE_END}|X|X|X|X|X|deny|false"
    qa_info "정책 r_out|${OUTSIDE_START}|${OUTSIDE_END}|...|deny"

    qa_assert_readable "report2.txt" "hello"
    qa_assert_write_ok "report2.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 3; then
qa_case "3. 밤을 넘기는 범위(start > end)가 현재를 포함 → 차단"

    # start > end 가 되도록 만든다. 현재 시각이 그 안에 들어가야 한다.
    #   범위 = [현재시-1 .. 현재시+1] 을 감싼 형태
    # 현재가 0시나 23시 근처가 아니면 인위적으로 뒤집어야 하므로,
    # start = 현재시, end = 현재시-1 로 두면 사실상 23시간 범위가 되어
    # 언제나 start > end 이고 현재 시각을 포함한다.
    OVERNIGHT_START="$CURRENT_HOUR"
    OVERNIGHT_END="$(wrap_hour $((CURRENT_HOUR - 1)))"

    if [ "$OVERNIGHT_START" -gt "$OVERNIGHT_END" ]; then
        qa_mkfile "night.txt" "hello"
        qa_set_policy "night.txt" \
            "r_night|${OVERNIGHT_START}|${OVERNIGHT_END}|X|X|X|X|X|deny|false"
        qa_info "정책 r_night|${OVERNIGHT_START}|${OVERNIGHT_END}|...|deny (start > end)"

        qa_assert_denied "night.txt"
    else
        # 현재가 0시인 경우 start(0) > end(23) 이 성립하지 않는다. 그때는 건너뛴다.
        qa_info "현재 ${CURRENT_HOUR}시에는 start > end 를 만들 수 없어 건너뜀"
    fi
fi

# ---------------------------------------------------------------------------
if qa_should_run 4; then
qa_case "4. 복수 시간 구간 — 두 구간 중 하나가 현재를 포함 → 차단"

    qa_mkfile "multi.txt" "hello"
    # 첫 구간은 현재를 안 포함, 둘째 구간이 현재를 포함
    qa_set_policy "multi.txt" \
        "r_multi|${OUTSIDE_START},${INSIDE_START}|${OUTSIDE_END},${INSIDE_END}|X|X|X|X|X|deny|false"
    qa_info "정책 시작 '${OUTSIDE_START},${INSIDE_START}' 끝 '${OUTSIDE_END},${INSIDE_END}'"

    qa_assert_denied "multi.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 5; then
qa_case "5. 분 단위 — 같은 시(hour) 안이어도 분이 다르면 안 걸린다"

    # 시 단위 판정이었다면 'H:00|H:00' 은 그냥 'H|H' 로 읽혀 지금도 걸렸을 것이다.
    # 분까지 보기 때문에 0분이 아닌 지금은 통과해야 한다.
    CURRENT_MIN="$(date +%-M)"

    if [ "$CURRENT_MIN" -eq 0 ]; then
        qa_info "지금이 정각(0분)이라 '분이 달라서 안 걸린다'를 만들 수 없어 건너뜀"
    else
        qa_mkfile "minute_out.txt" "hello"
        qa_set_policy "minute_out.txt" \
            "r_min_out|${CURRENT_HOUR}:00|${CURRENT_HOUR}:00|X|X|X|X|X|deny|false"
        qa_info "정책 r_min_out|${CURRENT_HOUR}:00|${CURRENT_HOUR}:00|...|deny (지금은 ${CURRENT_MIN}분)"

        qa_assert_readable "minute_out.txt" "hello"
    fi

    # 지금 분부터 그 시각 끝까지 → 차단. 59분에는 시가 넘어갈 수 있어 건너뛴다.
    if [ "$CURRENT_MIN" -ge 58 ]; then
        qa_info "지금이 ${CURRENT_MIN}분이라 시가 넘어갈 수 있어 '범위 안' 검사를 건너뜀"
    else
        qa_mkfile "minute_in.txt" "hello"
        qa_set_policy "minute_in.txt" \
            "r_min_in|${CURRENT_HOUR}:${CURRENT_MIN}|${CURRENT_HOUR}:59|X|X|X|X|X|deny|false"
        qa_info "정책 r_min_in|${CURRENT_HOUR}:${CURRENT_MIN}|${CURRENT_HOUR}:59|...|deny"

        qa_assert_denied "minute_in.txt"
    fi
fi

qa_report
