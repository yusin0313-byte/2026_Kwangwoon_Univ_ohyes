#!/usr/bin/env bash
#
# QA-LEVEL: L2
# QA-WHAT:  폴더 정책 상속과 override
# QA-NEEDS: 리눅스 + fuse3 (마운트). aggregator 는 꺼야 한다
# QA-RUN:   bash QA/e2e/04_folder_inherit.sh   (전체는 make qa-e2e)
# QA-COVERS: E1(노드 내 위험도) E2(노드 간 거리) E5 E9(생성 차단)
#
# 04 — 폴더 정책 상속과 override
#
# 검증 항목: E1(노드 내 위험도) E2(노드 간 거리) E5 E9(생성 차단)
#
# 이 시나리오의 핵심은 **두 규칙이 다르다**는 것이다.
#   노드가 다르면 → 거리(구체성) 우선. 파일이 폴더를 이긴다
#   노드가 같으면 → 위험도 우선.       show(4) > deny(3) > read_only(2) > auto_run(1)
#
# 문맥 주입 없이(조건 전부 X) 순수 상속 규칙만 본다.

source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../tools/qa_lib.sh"

qa_init "04_folder_inherit" "폴더 정책 상속과 override" "$@"
qa_setup

qa_context --clear

# 전제 트리
qa_mkdir  "parent"
qa_mkfile "parent/plain.txt" "data"
qa_mkfile "parent/ro.txt"    "data"
qa_mkfile "parent/open.txt"  "data"
qa_mkfile "parent/both.txt"  "data"

# 여기는 4필드 축약형을 쓴다 — `id|start|end|action`.
# 조건이 하나도 없으니(항상 발동) 상속 규칙만 깨끗하게 볼 수 있다.
# 4필드는 policy_eval.c 가 지원하는 정식 축약형이다(5필드는 아니다 — qa_lib.sh 주석 참고).
#
# 배치
#     parent/            deny        ← 폴더 정책
#       ├ ro.txt         read_only   ← 자식이 더 약한 정책을 갖는 경우
#       ├ open.txt       show        ← 자식이 상속을 끊는 경우
#       └ both.txt       show + deny ← 한 노드에 두 줄 (위험도 비교용)
qa_set_policy "parent"          "r_p|X|X|deny"
qa_set_policy "parent/ro.txt"   "r_c|X|X|read_only"
qa_set_policy "parent/open.txt" "r_s|X|X|show"
qa_set_policy "parent/both.txt" "r_a|X|X|show" "r_b|X|X|deny"

qa_info "parent/ = deny   ro.txt = read_only   open.txt = show   both.txt = show + deny"

# ---------------------------------------------------------------------------
if qa_should_run 1; then
qa_case "1. 정책 없는 자식 → 부모 deny 를 상속받아 차단"

    qa_assert_denied "parent/plain.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 2; then
qa_case "2. 자식의 read_only 가 부모의 deny 를 이긴다 (거리 우선)"

    # 위험도로만 따지면 deny(3) > read_only(2) 라 부모가 이겨야 하지만,
    # 노드가 다르므로 가까운 쪽(파일)이 이긴다. resolve_policy 가 거기서 멈춘다.
    qa_assert_readable     "parent/ro.txt" "data"
    qa_assert_write_denied "parent/ro.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 3; then
qa_case "3. 자식의 show 가 부모의 deny 상속을 끊는다"

    qa_assert_readable "parent/open.txt" "data"
    qa_assert_write_ok "parent/open.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 4; then
qa_case "4. 같은 노드에 show 와 deny 가 함께 → 위험도 우선으로 show 승"

    # 케이스 2와 정반대다. 여기서는 같은 노드이므로 거리가 아니라 위험도로 고른다.
    qa_assert_readable "parent/both.txt" "data"
fi

# ---------------------------------------------------------------------------
if qa_should_run 5; then
qa_case "5. 부모 deny 는 생성·삭제도 막는다"

    qa_assert_mkdir_denied  "parent/newdir"
    qa_assert_unlink_denied "parent/plain.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 6; then
qa_case "6. 조건이 맞지 않는 자식 정책은 '없는 것'과 같다 → 부모가 적용된다"

    # 절대 매칭되지 않는 wifi 조건을 건다. 문맥이 비어 있으므로 불일치.
    qa_mkfile "parent/never.txt" "data"
    qa_set_policy "parent/never.txt" "r_never|X|X|FF:FF:FF:FF:FF:FF|X|X|X|X|show"
    qa_info "never.txt 에 show 를 걸었지만 wifi 조건이 안 맞는다"

    # policy_eval_line 이 POLICY_ALLOW(0) 을 돌려주고, resolve_policy 는
    # 그것을 '이 노드엔 정책 없음'으로 보고 부모로 올라간다 → 부모 deny 적용
    qa_assert_denied "parent/never.txt"
fi

qa_report
