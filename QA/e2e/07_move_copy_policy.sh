#!/usr/bin/env bash
#
# QA-LEVEL: L2
# QA-WHAT:  이동·복사 시 정책 거동  (Doc/claude/Questions.md 6번)
# QA-NEEDS: 리눅스 + fuse3 (마운트). aggregator 는 꺼야 한다
# QA-RUN:   bash QA/e2e/07_move_copy_policy.sh   (전체는 make qa-e2e)
# QA-COVERS: E10(rename) E14(setxattr, 결함 F-1) E16(chown/utimens 미구현) E33(저장 시 정책 보존) M6
#
# 07 — 이동·복사 시 정책 거동  (Doc/claude/Questions.md 6번)
#
# 검증 항목: E10(rename) E14(setxattr, 결함 F-1) E16(chown/utimens 미구현) E33(저장 시 정책 보존) M6
#
# 요약
#   mv (마운트 내부)          정책이 따라간다   rename(2) 은 inode 를 유지
#   cp (옵션 없음)            정책이 따라간다   데몬이 pid 로 원본을 이어 붙인다(승계)
#   cp --preserve=xattr       정책이 따라간다   승계로 붙는다. --preserve 의 setxattr 자체는 막힌다
#   cp -a                     실패하거나 경고   .chown/.utimens 미구현
#   임시 → mv 덮어쓰기        정책이 남는다     caf_rename 이 덮어쓰일 파일 정책을 옮긴다(편집기 저장)

source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../tools/qa_lib.sh"

# ⚠ 이 시나리오만 케이스가 앞뒤로 이어진다
#   케이스 2가 만든 dst/keep.txt 를 3·4·5가 이어서 쓴다. 그래서 `--only 3` 처럼
#   중간 하나만 돌리면 파일이 없어 실패한다. 재현할 때는 전체를 돌려야 한다.
#   (다른 시나리오는 케이스가 독립이라 --only 를 자유롭게 쓸 수 있다)

qa_init "07_move_copy_policy" "이동·복사 시 정책 거동" "$@"
qa_setup

qa_context --clear

qa_mkdir  "src"
qa_mkdir  "dst"
qa_mkfile "src/keep.txt" "payload"

# ---------------------------------------------------------------------------
if qa_should_run 1; then
qa_case "1. read_only 가 걸린 파일은 이동이 막힌다"

    qa_set_policy "src/keep.txt" "r_k|X|X|read_only"

    # caf_rename 이 from 쪽에 check_modification_policy 를 태운다.
    qa_assert_rename_denied "src/keep.txt" "dst/keep.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 2; then
qa_case "2. show 로 바꾸면 이동 성공 + 정책이 따라간다"

    qa_set_policy "src/keep.txt" "r_k|X|X|show"

    qa_assert_rename_ok      "src/keep.txt" "dst/keep.txt"
    qa_assert_policy_present "dst/keep.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 3; then
qa_case "3. 그냥 cp 해도 정책이 따라간다 (복사 승계)"

    cp "$(qa_view_path dst/keep.txt)" "$(qa_view_path dst/copy_plain.txt)" 2>/dev/null

    if [ -e "$(qa_backing_path dst/copy_plain.txt)" ]; then
        # caf_open 이 원본 정책을 pid 와 함께 기억해 두고, 곧이어 온 caf_create 에서 붙인다.
        # (fuse_passthrough.c copy_hint_remember/copy_hint_apply, 2026-08-26 추가)
        qa_assert_policy_present "dst/copy_plain.txt"
    else
        qa_fail "cp 자체가 실패했다" "복사본 생성" "파일 없음" \
                "src/fuse_passthrough.c:927  caf_create"
    fi
fi

# ---------------------------------------------------------------------------
if qa_should_run 4; then
qa_case "4. cp --preserve=xattr 도 정책이 따라간다 (경로는 승계다)"

    cp --preserve=xattr \
        "$(qa_view_path dst/keep.txt)" \
        "$(qa_view_path dst/copy_xattr.txt)" 2>/dev/null

    if [ -e "$(qa_backing_path dst/copy_xattr.txt)" ]; then
        # --preserve=xattr 이 시도하는 setxattr 은 여전히 막힌다(E14/F-1).
        # 그런데 create 시점 승계로 이미 붙어 있어 결과는 케이스 3 과 같다.
        qa_assert_policy_present "dst/copy_xattr.txt"
    else
        qa_fail "cp --preserve=xattr 이 실패했다" "복사본 생성" "파일 없음" \
                "src/fuse_passthrough.c:1351  caf_setxattr"
    fi
fi

# ---------------------------------------------------------------------------
if qa_should_run 5; then
qa_case "5. cp -a 는 .chown/.utimens 미구현 때문에 경고 또는 실패 (Questions 9번)"

    cp_output="$(cp -a \
        "$(qa_view_path dst/keep.txt)" \
        "$(qa_view_path dst/copy_all.txt)" 2>&1)"
    cp_status=$?

    if [ "$cp_status" -ne 0 ] || printf '%s' "$cp_output" | grep -qiE 'not implemented|not permitted'; then
        qa_pass "cp -a 가 예상대로 경고/실패했다 (.chown/.utimens 미구현)"
    else
        # 콜백이 구현되면 여기로 온다 — 그것도 알려줄 가치가 있다.
        qa_pass "cp -a 가 조용히 성공했다 — .chown/.utimens 가 구현된 것으로 보인다"
        qa_info "구현됐다면 QA/테스트_매트릭스.md 의 E16 상태를 갱신하세요"
    fi
fi

# ---------------------------------------------------------------------------
if qa_should_run 6; then
qa_case "6. 마운트를 통해 정책 자체를 지울 수 있는가 (F-1 — 막혀야 한다)"

    # F-1 은 2026-08-26 실측으로 ★FIXED 확인 — 래퍼를 벗겼다.
    #   caf_setxattr/caf_removexattr 이 user.cafs.policy 를 이름만 보고 EACCES 로 막는다.
    #   (fuse_passthrough.c:1549, :1637)
    #   되돌아가면 여기서 바로 FAIL 로 잡힌다.
    qa_mkfile "dst/victim.txt" "payload"
    qa_set_policy "dst/victim.txt" "r_v|X|X|deny"

    qa_assert_setxattr_denied "dst/victim.txt"
fi

# ---------------------------------------------------------------------------
if qa_should_run 7; then
qa_case "7. 상속으로만 막힌 파일은 조건이 안 맞을 때 밖으로 나갈 수 있다"

    # 이동해 버리면 부모가 달라져 상속이 영구히 끊긴다.
    # 정책이 파일 자신이 아니라 '경로'에 의존하기 때문이다.
    qa_mkdir  "guarded"
    qa_mkfile "guarded/loose.txt" "payload"
    # 절대 매칭되지 않는 wifi 조건 → 지금은 발동하지 않는다
    qa_set_policy "guarded" "r_g|X|X|FF:FF:FF:FF:FF:FF|X|X|X|X|deny"

    qa_context --clear
    qa_assert_rename_ok "guarded/loose.txt" "dst/escaped.txt"

    # 이제 조건이 맞아도 guarded/ 아래가 아니므로 보호받지 못한다
    qa_context --wifi "FF:FF:FF:FF:FF:FF"
    qa_assert_readable "dst/escaped.txt" "payload"
    qa_info "상속 기반 보호는 '조건이 맞지 않는 순간'의 이동 한 번으로 영구히 풀린다"
fi

# ---------------------------------------------------------------------------
if qa_should_run 8; then
qa_case "8. 편집기식 저장(임시 파일 → mv 덮어쓰기)에도 정책이 남는다 (N41)"

    # LibreOffice 는 lu*.tmp 를 만들어 새 내용을 쓴 뒤 rename 으로 원본을 덮는다.
    # 새 inode 라 xattr 이 없으므로, caf_rename 이 덮어쓰일 파일의 정책을 옮겨 붙여야 한다
    # (rename_keep_policy). 케이스 2~5 와 무관한 파일을 써서 --only 8 로 돌릴 수 있다.
    qa_mkfile "dst/save_doc.txt" "before"
    # show — deny/read_only 면 rename_to 검사에서 먼저 막혀 이 경로까지 오지 않는다
    qa_set_policy "dst/save_doc.txt" "r_s|X|X|show"
    inode_before="$(stat -c '%i' "$(qa_backing_path dst/save_doc.txt)")"

    # copy_hint(5초)가 대신 붙여 주는 것을 배제하려고 원본을 읽지 않고 임시 파일을 만든다
    printf 'after' > "$(qa_view_path dst/lu_save.tmp)"
    qa_assert_rename_ok "dst/lu_save.tmp" "dst/save_doc.txt"

    inode_after="$(stat -c '%i' "$(qa_backing_path dst/save_doc.txt)")"
    if [ "$inode_before" != "$inode_after" ]; then
        qa_pass "원본이 새 inode 로 교체됐다 ($inode_before → $inode_after)"
    else
        qa_fail "rename 덮어쓰기인데 inode 가 그대로다" \
                "inode 변경" "$inode_before 그대로" \
                "이 케이스의 전제가 깨졌다 — 재현 방식을 확인할 것"
    fi
    qa_assert_policy_present "dst/save_doc.txt"
    qa_assert_readable "dst/save_doc.txt" "after"
fi

qa_report
