#!/usr/bin/env bash
#
# QA-LEVEL: L2
# QA-WHAT:  폴더 hide 의 비대칭 규칙
# QA-NEEDS: 리눅스 + fuse3 (마운트). aggregator 는 꺼야 한다
# QA-RUN:   bash QA/e2e/05_folder_hide_rule.sh   (전체는 make qa-e2e)
# QA-COVERS: E3(matched_at_self) E11(readdir hide)
#
# 05 — 폴더 hide 의 비대칭 규칙
#
# 검증 항목: E3(matched_at_self) E11(readdir hide)
#
# 정책 한 줄에서 정반대 결과가 나온다.
#   폴더가 자기 자신에게 deny+hide  →  폴더 자신은 부모 목록에 그대로 보인다
#                                   →  대신 정책 없는 자식들이 사라진다
#
# 폴더 자체를 숨기려면 그 폴더의 '부모'에 hide 를 건다.

source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../tools/qa_lib.sh"

qa_init "05_folder_hide_rule" "폴더 hide 의 비대칭 규칙" "$@"
qa_setup

qa_context --clear

qa_mkdir  "top"
qa_mkdir  "top/box"
qa_mkfile "top/box/inside.txt" "data"
qa_mkfile "top/box/shown.txt"  "data"

# 정식 9/10필드 포맷을 쓴다.
#   policy_eval.c 는 4/6/7/8/9/10 필드만 파싱한다 — 5필드(`r_h|X|X|deny|true`)로 쓰면
#   4필드 분기로 떨어져 5번째 `true`(hide 옵션)가 통째로 버려지고 deny 만 남는다.
qa_set_policy "top/box"            "r_h|X|X|X|X|X|X|X|deny|true"
qa_set_policy "top/box/shown.txt"  "r_s|X|X|show"

qa_info "top/box/ = deny+hide (자기 자신)   shown.txt = show"

# ---------------------------------------------------------------------------
if qa_should_run 1; then
qa_case "1. 폴더 자신의 hide 는 자기를 숨기지 않는다"

    # matched_at_self == true 이므로 caf_readdir 의 예외에 걸려 목록에 남는다.
    qa_assert_visible "top/box"
fi

# ---------------------------------------------------------------------------
if qa_should_run 2; then
qa_case "2. 정책 없는 자식은 hide 를 상속받아 사라진다"

    qa_assert_hidden "top/box/inside.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 3; then
qa_case "3. 자기 show 가 있는 자식은 보인다"

    # show 는 애초에 hide 상태가 아니므로 목록에서 빠지지 않는다.
    qa_assert_visible  "top/box/shown.txt"
    qa_assert_readable "top/box/shown.txt" "data"
fi

# ---------------------------------------------------------------------------
if qa_should_run 4; then
qa_case "4. 숨겨진 것과 별개로 deny 도 상속된다"

    qa_assert_denied "top/box/inside.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 5; then
qa_case "5. 폴더를 숨기려면 그 폴더의 '부모'에 hide 를 건다"

    qa_mkdir  "outer"
    qa_mkdir  "outer/hidden_child"
    qa_mkfile "outer/hidden_child/x.txt" "data"
    qa_set_policy "outer" "r_o|X|X|X|X|X|X|X|deny|true"   # 위와 같은 이유로 10필드
    qa_info "outer/ 에 deny+hide → 정책 없는 자식 hidden_child/ 가 사라져야 한다"

    # outer 자신은 보이고 (케이스 1과 같은 이유)
    qa_assert_visible "outer"
    # 정책 없는 자식 폴더는 사라진다
    qa_assert_hidden  "outer/hidden_child"
fi

# ---------------------------------------------------------------------------
if qa_should_run 6; then
qa_case "6. 도달 가능성 — 중간 폴더가 숨으면 전체 경로를 알아도 못 연다"

    # docs/PolicyPriorityDesign.md "도달 가능성 주의사항" 을 고정한다.
    #   outer(deny+hide) ⊃ hidden_child(정책 없음 → 숨음) ⊃ deep.txt(show)
    qa_mkfile "outer/hidden_child/deep.txt" "data"
    qa_set_policy "outer/hidden_child/deep.txt" "r_d|X|X|show"

    # 중간 폴더가 목록에서 사라져 탐색으로는 도달할 수 없다
    qa_assert_hidden "outer/hidden_child"

    # 전체 경로를 직접 열어도 막힌다 — 숨은 중간 폴더의 getattr 이 -ENOENT 라
    # 커널 경로 해석이 거기서 끝나고 deep.txt 의 show 까지 가지 못한다.
    # (2026-08-26 확정. 그 전에는 "직접 열면 열린다" 로 기대하고 있었다)
    qa_assert_denied "outer/hidden_child/deep.txt"
fi

qa_report
