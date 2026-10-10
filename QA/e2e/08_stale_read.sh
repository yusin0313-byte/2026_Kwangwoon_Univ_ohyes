#!/usr/bin/env bash
#
# QA-LEVEL: L2
# QA-WHAT:  문맥이 낡거나 정책이 바뀌면 이미 열어 둔 파일도 막히는가 (read 판정 캐시)
# QA-NEEDS: 리눅스 + fuse3 (마운트). aggregator 는 꺼야 한다
# QA-RUN:   bash QA/e2e/08_stale_read.sh   (전체는 make qa-e2e)
# QA-COVERS: E26(read 캐시와 stale) D16(초과 시 차단) D17(무제약 축 제외) E28(정책 변경과 열린 fd)
#
# 08 — 문맥 갱신시간 초과와 read 판정 캐시
#
# 막으려는 것은 **정책을 건드리지 않고 감지기만 죽이는 우회**다.
# 판정 자체(D16)는 단위 테스트가 보고 있으므로, 여기서는 **이미 열어 둔 fd**가
# 막히는지를 본다 — 캐시가 살아 있으면 판정 함수가 아예 호출되지 않기 때문에
# 판정이 맞아도 뚫린다(그것이 E26 이었다).
#
# 정책은 wifi 조건 + deny 하나만 쓴다. 조건에 **맞지 않는** BSSID 를 주입해
# 통과 상태를 만들고, 값은 그대로 둔 채 갱신시각만 밀어 차단을 만든다.
# 그래야 "조건이 맞아서 막혔다" 와 "낡아서 막혔다" 가 구분된다.

source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../tools/qa_lib.sh"

qa_init "08_stale_read" "문맥 갱신시간 초과와 read 캐시" "$@"
qa_setup

TARGET_BSSID="AA:BB:CC:DD:EE:FF"
OTHER_BSSID="11:22:33:44:55:66"

qa_mkfile "stale_target.txt" "fresh-content"
qa_set_policy "stale_target.txt" \
    "r_stale|X|X|${TARGET_BSSID}|X|X|X|X|deny"
qa_info "정책 r_stale|X|X|${TARGET_BSSID}|X|X|X|X|deny  (wifi 축만 참조)"

# 정책 없는 파일. 낡음은 **정책이 참조하는 축**만 보므로 이쪽은 영향이 없어야 한다.
qa_mkfile "no_policy.txt" "always-readable"

# 케이스 6 용. 처음엔 정책이 없고, 열어 둔 뒤에 정책을 건다.
qa_mkfile "policy_change.txt" "before-policy"

# ---------------------------------------------------------------------------
# 열어 둔 fd 가 막히는지 본다.
#
# 커널 페이지 캐시를 매번 버려야 한다(posix_fadvise). 안 버리면 커널이 캐시된
# 페이지로 바로 답해 caf_read 가 **호출되지 않고**, 낡아도 계속 읽힌다.
# 그것은 이 시나리오의 실패가 아니라 별개 한계다 — 매트릭스 E27 / P0-38.
# ---------------------------------------------------------------------------
assert_open_fd_blocks_when_stale() {
    local view_path="$1" label="$2"
    local probe output status

    probe="$QA_LIB_DIR/stale_read_probe.py"
    output="$(python3 "$probe" "$view_path" "$QA_LIB_DIR/fake_context.py" "$OTHER_BSSID" 2>&1)"
    status=$?

    case "$status" in
        0) qa_pass "$label (${output})" ;;
        2) qa_fail "$label" \
                   "낡게 만들기 전에는 읽혀야 함" \
                   "$output" \
                   "QA/tools/fake_context.py — 조건 불일치 주입이 안 먹었다" ;;
        *) qa_fail "$label" \
                   "문맥이 낡으면 EACCES" \
                   "$output" \
                   "src/fuse_passthrough.c:340 ctx_watch / :1439 read_policy_status" ;;
    esac
}

# 열어 둔 fd 에 대해 **정책만** 바꿨을 때 막히는지 본다(E28).
# 정책은 백킹 파일에 직접 쓰고, 웹 UI 처럼 정책 세대 토큰도 올린다 — 데몬은 토큰이
# 바뀌어야 정책 파싱 캐시를 버린다. 대기 창을 2초로 좁혀 둔 이유는 probe 머리 주석.
assert_open_fd_blocks_when_policy_changes() {
    local relative_path="$1" policy="$2" label="$3"
    local probe output status

    probe="$QA_LIB_DIR/stale_read_probe.py"
    # 토큰 파일 위치를 데몬과 맞춘다(qa_lib.sh 가 데몬에 넘기는 값과 같은 파일)
    output="$(CAAFS_POLICY_GENERATION_FILE="$QA_POLICY_GENERATION_FILE" \
              python3 "$probe" --policy \
                  "$(qa_view_path "$relative_path")" \
                  "$QA_LIB_DIR/fake_context.py" "$OTHER_BSSID" \
                  "$(qa_backing_path "$relative_path")" "$policy" 2>&1)"
    status=$?

    case "$status" in
        0) qa_pass "$label (${output})" ;;
        2) qa_fail "$label" \
                   "정책을 걸기 전에는 읽혀야 함" \
                   "$output" \
                   "정책 없는 파일이 처음부터 막혔다 — 상위 폴더 정책이나 문맥 주입 확인" ;;
        *) qa_fail "$label" \
                   "정책을 걸면 2초 안에 EACCES" \
                   "$output" \
                   "src/fuse_passthrough.c policy_cache_sync_external_generation — 정책 세대 토큰" ;;
    esac
}
# ---------------------------------------------------------------------------
if qa_should_run 1; then
qa_case "1. 조건에 안 맞는 신선한 문맥 → 제한 없음"

    qa_context --wifi "$OTHER_BSSID"

    qa_assert_visible  "stale_target.txt"
    qa_assert_readable "stale_target.txt" "fresh-content"
fi

# ---------------------------------------------------------------------------
if qa_should_run 2; then
qa_case "2. 열어 둔 fd — 값은 그대로, 갱신시각만 밀면 막힌다 (E26)"

    qa_context --wifi "$OTHER_BSSID"

    assert_open_fd_blocks_when_stale \
        "$(qa_view_path "stale_target.txt")" \
        "열어 둔 fd 가 낡은 문맥에서 차단됨"
fi

# ---------------------------------------------------------------------------
if qa_should_run 3; then
qa_case "3. 낡은 동안에는 새로 여는 것도 막힌다"

    qa_context --wifi "$OTHER_BSSID" --stale wifi

    qa_assert_denied "stale_target.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 4; then
qa_case "4. 정책이 없는 파일은 낡아도 영향 없다 (D17)"

    qa_context --wifi "$OTHER_BSSID" --stale wifi

    qa_assert_readable "no_policy.txt" "always-readable"
fi

# ---------------------------------------------------------------------------
if qa_should_run 5; then
qa_case "5. 문맥이 다시 신선해지면 복귀한다"

    qa_context --wifi "$OTHER_BSSID"

    qa_assert_visible  "stale_target.txt"
    qa_assert_readable "stale_target.txt" "fresh-content"
fi

# ---------------------------------------------------------------------------
if qa_should_run 6; then
qa_case "6. 열어 둔 fd — 문맥은 그대로, 정책만 걸면 막힌다 (E28)"

    # 조건이 전부 X 인 deny — 신선도와 무관하게 "정책이 바뀌었다" 만 본다
    assert_open_fd_blocks_when_policy_changes \
        "policy_change.txt" \
        "r_change|X|X|X|X|X|X|X|deny" \
        "열어 둔 fd 가 새 정책에 차단됨"
fi

qa_report
