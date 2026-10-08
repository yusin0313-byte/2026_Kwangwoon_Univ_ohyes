#!/usr/bin/env bash
#
# QA-LEVEL: L2
# QA-WHAT:  방 조건(room:) — WiFi 세기 지문으로 방 안/밖 판정, 사이 구간은 직전 상태 유지
# QA-NEEDS: 리눅스 + fuse3 (마운트). aggregator 는 꺼야 한다
# QA-RUN:   bash QA/e2e/10_room.sh   (전체는 make qa-e2e)
# QA-COVERS: D20(방 조건 판정) E32(정책 숨김)
#
# 10 — 방 조건
#
# 데몬은 최근 WiFi 스캔 3회의 AP 별 중앙값과 지문의 거리로 판정한다(보통: ≤10 안, ≥14 밖, 사이는 직전 유지).
# 값은 tests/c/test_fuse_integration.c 의 test_room_judge_keeps_state_in_between 과 같다.
#   방 안   -50/-60/-70  → 거리 0
#   사이    -68/-78/-70  → 거리 12
#   방 밖   -75/-80/-80  → 거리 18.3
#
# 데몬은 wifi_updated_at(초 단위)이 바뀔 때만 스캔을 하나 쌓는다 → 주입마다 1.2초 쉰다.

source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../tools/qa_lib.sh"

qa_init "10_room" "방 조건 room: 판정" "$@"

# 데몬은 시작할 때 한 번만 공유 메모리에 붙는다 — 객체가 없으면 끝까지 문맥 없음(N27).
# 단독 실행에서도 붙도록 데몬보다 먼저 만들어 둔다. aggregator 가 떠 있으면 qa_setup 이 막는다
python3 "$QA_LIB_DIR/fake_context.py" --clear >/dev/null 2>&1 || true

qa_setup

AP1="00:11:22:33:44:01"
AP2="00:11:22:33:44:02"
AP3="00:11:22:33:44:03"
SCAN_IN="${AP1}=-50,${AP2}=-60,${AP3}=-70"
SCAN_AMB="${AP1}=-68,${AP2}=-78,${AP3}=-70"
SCAN_OUT="${AP1}=-75,${AP2}=-80,${AP3}=-80"

ROOM_TOKEN="room:qa_room~보통~001122334401=-50;001122334402=-60;001122334403=-70"

# 같은 스캔을 n 번 주입한다(매번 새 스캔으로 쌓이게 1.2초 간격)
inject_scans() {
    local scan="$1" count="$2" i
    for ((i = 0; i < count; i++)); do
        qa_context --wifi "$scan"
        sleep 1.2
    done
}

qa_mkdir  "room"
qa_mkfile "room/desk.txt" "in-room"
qa_set_policy "room/desk.txt" "r_room|X|X|X|X|X|${ROOM_TOKEN}|X|deny|false"
qa_info "정책 r_room|X|X|X|X|X|room:qa_room~보통~(AP 3대)|X|deny  (방 안이면 차단)"

# ---------------------------------------------------------------------------
if qa_should_run 1; then
qa_case "1. 방 안 스캔 3회 → 안 → 차단"

    inject_scans "$SCAN_IN" 3

    qa_assert_denied "room/desk.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 2; then
qa_case "2. 사이 구간(거리 12) 3회 → 직전(안) 유지 → 계속 차단"

    inject_scans "$SCAN_AMB" 3

    qa_assert_denied "room/desk.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 3; then
qa_case "3. 방 밖 스캔 2회 → 중앙값이 밖 → 허용"

    inject_scans "$SCAN_OUT" 2

    qa_assert_readable "room/desk.txt" "in-room"
fi

# ---------------------------------------------------------------------------
if qa_should_run 4; then
qa_case "4. 사이 구간 3회 → 직전(밖) 유지 → 계속 허용"

    inject_scans "$SCAN_AMB" 3

    qa_assert_readable "room/desk.txt" "in-room"
fi

# ---------------------------------------------------------------------------
if qa_should_run 5; then
qa_case "5. 밖이어도 WiFi 문맥이 낡으면 → CONTEXT_TIMEOUT 차단"

    # 값은 밖 그대로, 갱신시각만 과거로 — 감지기를 죽여 판정을 굳히는 우회를 막는지
    qa_context --wifi "$SCAN_OUT" --stale wifi
    sleep 1.2

    qa_assert_denied "room/desk.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 6; then
qa_case "6. 마운트에서는 지문이 든 정책 속성이 안 보인다 (백킹에는 그대로)"

    # 지문 = 방 위치 정보. 마운트 사용자가 읽으면 유출이다
    qa_assert_policy_hidden_from_view "room/desk.txt"
    qa_assert_policy_present          "room/desk.txt"
fi

qa_report
