#!/usr/bin/env bash
#
# QA-LEVEL: L2
# QA-WHAT:  문맥 전환으로 판정이 바뀌는가
# QA-NEEDS: 리눅스 + fuse3 (마운트). aggregator 는 꺼야 한다
# QA-RUN:   bash QA/e2e/06_context_switch.sh   (전체는 make qa-e2e)
# QA-COVERS: A1(구조체 미러) E1(노드 내 위험도) E4(조건부 정책) K1(문맥 전파)
#
# 06 — 문맥 전환으로 판정이 바뀌는가
#
# 검증 항목: A1(구조체 미러) E1(노드 내 위험도) E4(조건부 정책) K1(문맥 전파)
#            M4(process 조건) M5(network 조건)
#
# **이 시나리오가 CAAFS 의 핵심 주장을 검증한다** — "같은 파일이 상황에 따라 달라진다".
# 파일 하나에 서로 다른 조건의 정책 세 줄을 걸고, 문맥만 바꿔가며 결과를 본다.

source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../tools/qa_lib.sh"

qa_init "06_context_switch" "문맥 전환으로 판정이 바뀌는가" "$@"
qa_setup

TARGET_BSSID="AA:BB:CC:DD:EE:FF"
TARGET_PROCESS="/usr/bin/firefox"

# 파일 하나에 조건이 서로 다른 정책 세 줄을 건다.
# 조건 축이 각각 달라서 문맥을 바꾸면 발동하는 줄이 바뀐다 — 그게 이 시나리오의 요지다.
#
#   줄     조건 축            발동 조건                액션
#   ────   ────────           ────────────             ──────────────
#   r_w    wifi               그 BSSID 가 보이면       deny
#   r_p    process            그 프로세스가 돌면       read_only
#   r_v    network            VPN 이 켜져 있으면       deny + hide
#
# 세 줄 다 시간(start/end)은 X 라 항상 참이고, 나머지 축도 X 라 무제약이다.
# 즉 각 줄은 자기 축 하나만 본다.
qa_mkfile "switch.txt" "payload"
qa_set_policy "switch.txt" \
    "r_w|X|X|${TARGET_BSSID}|X|X|X|X|deny" \
    "r_p|X|X|X|X|${TARGET_PROCESS}|X|X|read_only" \
    "r_v|X|X|X|X|X|vpn:on|X|deny|true"

qa_info "r_w = wifi 조건 deny"
qa_info "r_p = process 조건 read_only"
qa_info "r_v = vpn:on 조건 deny+hide"

# ---------------------------------------------------------------------------
if qa_should_run 1; then
qa_case "1. 문맥 비어 있음 → 세 줄 모두 불일치 → 제한 없음"

    qa_context --clear

    qa_assert_visible  "switch.txt"
    qa_assert_readable "switch.txt" "payload"
    qa_assert_write_ok "switch.txt"
    qa_mkfile "switch.txt" "payload"     # 내용 되돌리기
fi

# ---------------------------------------------------------------------------
if qa_should_run 2; then
qa_case "2. WiFi 조건 일치 → r_w(deny) 발동. hide 는 아니므로 목록엔 보인다"

    qa_context --wifi "$TARGET_BSSID"

    qa_assert_visible "switch.txt"
    qa_assert_denied  "switch.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 3; then
qa_case "3. process 조건 일치 → r_p(read_only) 발동"

    qa_context --process "$TARGET_PROCESS"

    qa_assert_readable     "switch.txt" "payload"
    qa_assert_write_denied "switch.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 4; then
qa_case "4. VPN 켜짐 → r_v(deny+hide) 발동 → 목록에서 사라짐"

    qa_context --vpn on

    qa_assert_hidden "switch.txt"
    qa_assert_denied "switch.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 5; then
qa_case "5. WiFi + process 동시 일치 → 같은 노드 위험도 순으로 deny 승"

    # 이 케이스가 E1(노드 내 위험도)을 실제 마운트에서 검증하는 유일한 지점이다.
    # r_w(deny, 위험도 3) 과 r_p(read_only, 위험도 2) 가 동시에 매칭되면
    # evaluate_policy_node 가 deny 를 고른다.
    qa_context --wifi "$TARGET_BSSID" --process "$TARGET_PROCESS"

    qa_assert_denied "switch.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 6; then
qa_case "6. network 조건 — gw / subnet 도 매칭되는가"

    qa_mkfile "net.txt" "payload"
    qa_set_policy "net.txt" \
        "r_gw|X|X|X|X|X|gw:00:11:22:33:44:55|X|deny"

    qa_context --gw-mac "00:11:22:33:44:55"
    qa_assert_denied "net.txt"

    qa_context --gw-mac "99:99:99:99:99:99"
    qa_assert_readable "net.txt" "payload"
fi

# ---------------------------------------------------------------------------
if qa_should_run 7; then
qa_case "7. 문맥 비움 → 원상 복귀"

    # 이 케이스가 통과해야 '문맥 이탈' 처리가 정상이라는 뜻이다.
    qa_context --clear

    qa_assert_visible  "switch.txt"
    qa_assert_readable "switch.txt" "payload"
    qa_assert_write_ok "switch.txt"
fi

qa_report
