#!/usr/bin/env bash
#
# QA-LEVEL: L2
# QA-WHAT:  device 조건 read_only
# QA-NEEDS: 리눅스 + fuse3 (마운트). aggregator 는 꺼야 한다
# QA-RUN:   bash QA/e2e/03_device_read_only.sh   (전체는 make qa-e2e)
# QA-COVERS: D4(조건 매칭) E7(읽기 허용) E8(쓰기 차단) E9(삭제 차단) M3
#
# 03 — device 조건 read_only
#
# 검증 항목: D4(조건 매칭) E7(읽기 허용) E8(쓰기 차단) E9(삭제 차단) M3
#
# read_only 와 deny 의 차이를 가르는 것이 목적이다 — 읽기는 되고 쓰기만 막힌다.

source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../tools/qa_lib.sh"

qa_init "03_device_read_only" "device 조건 read_only" "$@"
qa_setup

# 정책의 device 조건 형식:  device:<subsystem>:<model>:<serial>:<name>
# fake_context 인자 형식  :         <subsystem>:<model>:<serial>:<name>
DEVICE_SPEC="block:SanDisk_Ultra:SN0001:sdb1"

qa_mkdir  "export"
qa_mkfile "export/data.csv" "a,b,c"
# device 자리에만 조건을 건다.
#
# ⚠ device 조건은 와일드카드가 없다 — policy_eval.c 의 device_matches() 가
#   "device:..." 전체 문자열을 정확히 비교한다. 그래서 fake_context 에 주는 값과
#   여기 정책에 쓰는 값이 한 글자도 틀리면 안 된다. 그래서 DEVICE_SPEC 하나로 묶어 쓴다.
qa_set_policy "export/data.csv" \
    "r_usb|X|X|X|X|X|X|device:${DEVICE_SPEC}|read_only"
qa_info "정책 r_usb|...|device:${DEVICE_SPEC}|read_only"

# ---------------------------------------------------------------------------
if qa_should_run 1; then
qa_case "1. 장치 없음 → 조건 불일치 → 읽기·쓰기 모두 허용"

    qa_context --clear

    qa_assert_readable  "export/data.csv" "a,b,c"
    qa_assert_write_ok  "export/data.csv"

    # 다음 케이스를 위해 내용을 되돌린다.
    qa_mkfile "export/data.csv" "a,b,c"
fi

# ---------------------------------------------------------------------------
if qa_should_run 2; then
qa_case "2. 대상 장치 연결 → 읽기는 되고 쓰기만 막힘"

    qa_context --device "$DEVICE_SPEC"

    qa_assert_readable     "export/data.csv" "a,b,c"
    qa_assert_write_denied "export/data.csv"
fi

# ---------------------------------------------------------------------------
if qa_should_run 3; then
qa_case "3. 같은 문맥에서 삭제·이동도 막힘"

    qa_context --device "$DEVICE_SPEC"

    qa_assert_unlink_denied "export/data.csv"
    qa_assert_rename_denied "export/data.csv" "export/moved.csv"
fi

# ---------------------------------------------------------------------------
if qa_should_run 4; then
qa_case "4. 다른 장치 연결 → 조건 불일치 → 원상 복귀"

    qa_context --device "block:Kingston_DT:SN9999:sdc1"

    qa_assert_readable "export/data.csv" "a,b,c"
    qa_assert_write_ok "export/data.csv"
    qa_mkfile "export/data.csv" "a,b,c"
fi

# ---------------------------------------------------------------------------
if qa_should_run 5; then
qa_case "5. read_only 는 목록에서 숨기지 않는다"

    qa_context --device "$DEVICE_SPEC"

    qa_assert_visible "export/data.csv"
fi

qa_report
