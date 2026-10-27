#!/usr/bin/env bash
#
# QA-LEVEL: L2
# QA-WHAT:  deny 닫기의 탐침(probe_mount_access) 이 실제 데몬 판정을 맞게 읽는가
# QA-NEEDS: 리눅스 + fuse3 (마운트). aggregator 는 꺼야 한다. GUI 불필요
# QA-RUN:   bash QA/e2e/11_deny_close_probe.sh   (전체는 make qa-e2e)
# QA-COVERS: H24(deny 판정 부분) H25(deny 판정 부분)
#
# 11 — deny 시 열린 창 닫기: 탐침 판정
#
# external_app 은 정책을 직접 평가하지 않고 마운트 경로를 open() 해 데몬의 대답을 쓴다.
# 창을 닫는 부분은 X11·LibreOffice·gedit 가 필요해 손 확인(QA/수동_체크리스트.md)으로
# 두고, 여기서는 **"막혔다/아니다" 판정이 데몬과 같은가**만 본다 — 이것이 틀리면
# 허용된 문서를 닫거나 막힌 문서를 남긴다.

source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../tools/qa_lib.sh"

qa_init "11_deny_close_probe" "deny 닫기 탐침 판정" "$@"
qa_setup

TARGET_BSSID="AA:BB:CC:DD:EE:FF"
OTHER_BSSID="11:22:33:44:55:66"

qa_mkfile "plain.txt" "no-policy"

qa_mkfile "deny.txt" "secret"
qa_set_policy "deny.txt" "r_d|X|X|deny"                         # 조건 없음 → 항상 deny

qa_mkfile "hide.txt" "secret"
qa_set_policy "hide.txt" "r_h|X|X|X|X|X|X|X|deny|true"          # deny + hide

qa_mkfile "ro.txt" "read-only"
qa_set_policy "ro.txt" "r_r|X|X|X|X|X|X|X|read_only"

qa_mkfile "wifi.txt" "wifi-bound"
qa_set_policy "wifi.txt" "r_w|X|X|${TARGET_BSSID}|X|X|X|X|deny"  # 낡음(CONTEXT_TIMEOUT) 용

qa_mkdir  "locked"
qa_mkfile "locked/child.txt" "inherited"
qa_set_policy "locked" "r_f|X|X|deny"                           # 폴더 deny 상속

qa_mkfile "gone.txt" "will-be-removed"

# external_app.probe_mount_access 를 그대로 부른다(같은 코드를 시험해야 의미가 있다)
probe() {
    local relative_path="$1"
    CAAFS_MOUNT_DIR="$QA_MOUNT" CAAFS_DATA_ROOT="$QA_BACKING" \
        python3 - "$(qa_view_path "$relative_path")" "$(qa_backing_path "$relative_path")" <<EOF 2>&1
import sys
sys.path.insert(0, "$QA_ROOT/src")          # policy_generation 을 찾도록 import 전에 넣는다
import external_app
print(external_app.probe_mount_access(sys.argv[1], sys.argv[2]))
EOF
}

assert_probe() {
    local relative_path="$1" expected="$2" label="$3"
    local actual
    actual="$(probe "$relative_path" | tail -1)"
    if [ "$actual" = "$expected" ]; then
        qa_pass "$label: $relative_path → $actual"
    else
        qa_fail "$label: $relative_path" \
                "$expected" \
                "$actual" \
                "src/external_app.py probe_mount_access / src/fuse_passthrough.c caf_open"
    fi
}

# ---------------------------------------------------------------------------
if qa_should_run 1; then
qa_case "1. 정책 없음·read_only → allow (read_only 는 보는 것이 허용이라 닫지 않는다)"

    qa_context --clear

    assert_probe "plain.txt" "allow" "정책 없음"
    assert_probe "ro.txt"    "allow" "read_only"
fi

# ---------------------------------------------------------------------------
if qa_should_run 2; then
qa_case "2. deny·deny+hide·폴더 deny 상속 → deny"

    qa_context --clear

    assert_probe "deny.txt"         "deny" "deny (EACCES)"
    assert_probe "hide.txt"         "deny" "deny+hide (ENOENT + 백킹 있음)"
    assert_probe "locked/child.txt" "deny" "폴더 deny 상속"
fi

# ---------------------------------------------------------------------------
if qa_should_run 3; then
qa_case "3. 조건 불일치는 allow, WiFi 문맥이 낡으면 deny (CONTEXT_TIMEOUT)"

    qa_context --wifi "$OTHER_BSSID"
    assert_probe "wifi.txt" "allow" "조건 불일치"

    # 값은 그대로, 갱신시각만 과거로 — 감지기가 멎은 상태
    qa_context --wifi "$OTHER_BSSID" --stale wifi
    sleep 1.2
    assert_probe "wifi.txt" "deny" "문맥 낡음"
fi

# ---------------------------------------------------------------------------
if qa_should_run 4; then
qa_case "4. 파일이 실제로 지워짐 → gone (닫지 않는다)"

    qa_context --clear
    rm -f "$(qa_backing_path "gone.txt")"

    assert_probe "gone.txt" "gone" "삭제됨"
fi

qa_report
