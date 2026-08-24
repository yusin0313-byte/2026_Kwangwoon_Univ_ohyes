#!/usr/bin/env bash
#
# QA-LEVEL: L2
# QA-WHAT:  WiFi 조건 deny + hide
# QA-NEEDS: 리눅스 + fuse3 (마운트). aggregator 는 꺼야 한다
# QA-RUN:   bash QA/e2e/02_wifi_deny_hide.sh   (전체는 make qa-e2e)
# QA-COVERS: D4(조건 5축 매칭) D7(액션+option) E7(open 차단) E11(readdir hide) M2
#
# 02 — WiFi 조건 deny + hide
#
# 검증 항목: D4(조건 5축 매칭) D7(액션+option) E7(open 차단) E11(readdir hide) M2
#
# 조건 불일치 → 일치 → 다른 값 → 다시 비움 순으로 돌려 **원상 복귀까지** 확인한다.

source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../tools/qa_lib.sh"

qa_init "02_wifi_deny_hide" "WiFi 조건 deny + hide" "$@"
qa_setup

TARGET_BSSID="AA:BB:CC:DD:EE:FF"
OTHER_BSSID="11:22:33:44:55:66"

# 전제 —  secret/ 은 정책 없음, 그 안의 파일에만 정책을 건다
qa_mkdir  "secret"
qa_mkfile "secret/report.pdf" "confidential"
# wifi 자리에만 조건을 걸고 나머지는 X(무제약). 끝의 true 는 hide 옵션이다.
qa_set_policy "secret/report.pdf" \
    "r_wifi|X|X|${TARGET_BSSID}|X|X|X|X|deny|true"
qa_info "정책 r_wifi|X|X|${TARGET_BSSID}|X|X|X|X|deny|true  (wifi 조건 + hide 옵션)"

# ---------------------------------------------------------------------------
if qa_should_run 1; then
qa_case "1. 문맥 비어 있음 → 조건 불일치 → 제한 없음"

    qa_context --clear

    qa_assert_visible  "secret/report.pdf"
    qa_assert_readable "secret/report.pdf" "confidential"
fi

# ---------------------------------------------------------------------------
if qa_should_run 2; then
qa_case "2. 대상 BSSID 감지 → 조건 일치 → 숨김 + 차단"

    qa_context --wifi "$TARGET_BSSID"

    qa_assert_hidden "secret/report.pdf"
    qa_assert_denied "secret/report.pdf"

    # 숨겨진 것이지 지워진 것이 아님을 확인한다.
    # 이 검사가 없으면 hide 와 삭제를 구분할 수 없다.
    qa_assert_policy_present "secret/report.pdf"
fi

# ---------------------------------------------------------------------------
if qa_should_run 3; then
qa_case "3. 다른 BSSID 감지 → 조건 불일치 → 원상 복귀"

    qa_context --wifi "$OTHER_BSSID"

    qa_assert_visible  "secret/report.pdf"
    qa_assert_readable "secret/report.pdf" "confidential"
fi

# ---------------------------------------------------------------------------
if qa_should_run 4; then
qa_case "4. 대상 BSSID 가 여러 AP 중 하나로 섞여 있어도 일치"

    qa_context --wifi "${OTHER_BSSID},${TARGET_BSSID}"

    qa_assert_hidden "secret/report.pdf"
    qa_assert_denied "secret/report.pdf"
fi

# ---------------------------------------------------------------------------
if qa_should_run 5; then
qa_case "5. 문맥 비움 → 다시 원상 복귀"

    qa_context --clear

    qa_assert_visible  "secret/report.pdf"
    qa_assert_readable "secret/report.pdf" "confidential"
fi

qa_report
