#!/usr/bin/env bash
#
# QA-LEVEL: L2
# QA-WHAT:  빌드 + 단위 테스트 + e2e 전 시나리오를 한 번에
# QA-NEEDS: 리눅스 + fuse3
# QA-RUN:   make qa
# QA-COVERS: -
#
# run_qa.sh — CAAFS QA 전체 실행기
#
#     bash QA/run_qa.sh            빌드 + 단위 테스트 + e2e
#     bash QA/run_qa.sh unit       단위 테스트만 (make test)
#     bash QA/run_qa.sh e2e        e2e 만
#     bash QA/run_qa.sh --list     테스트 대상 커버리지 요약
#
# 결과는 화면과 QA/.last_report.md 에 동시에 남는다.
# 실패가 있으면 재현 명령과 관련 소스 위치를 함께 적으므로,
# 리포트를 그대로 붙여넣어 원인 분석을 요청할 수 있다 (계획서 §5.3 Q3).

# 전체 흐름
#
#   사전 점검 ─→ [1] 빌드 ─→ [2] 단위 테스트 ─→ [3] e2e 7종 ─→ 리포트
#      │                          (make test)      (01~07)         │
#      │                                                           │
#      └ 필수 명령이 없거나                          화면 + .last_report.md
#        aggregator 가 떠 있으면 여기서 멈춘다              양쪽에 쓴다
#
# 왜 aggregator 를 막나
#   e2e 는 fake_context.py 로 가짜 문맥을 주입한다. aggregator 도 같은 공유
#   메모리에 쓰기 때문에 둘이 동시에 돌면 서로 덮어쓴다. 그러면 테스트 결과를
#   믿을 수 없으므로 아예 시작을 막는다.
#
# set -e 를 쓰지 않는 이유
#   e2e 하나가 실패해도 나머지를 다 돌려야 한 번에 전체 실패 목록을 볼 수 있다.

set -uo pipefail

QA_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$QA_DIR/.." && pwd)"
REPORT="$QA_DIR/.last_report.md"
ARTIFACTS="$QA_DIR/.artifacts"
MATRIX="$QA_DIR/테스트_매트릭스.md"

MODE="${1:-all}"

# 집계
BUILD_RESULT="건너뜀"
UNIT_RESULT="건너뜀"
UNIT_DETAIL=""
E2E_RESULT="건너뜀"
TOTAL_PASS=0
TOTAL_FAIL=0
TOTAL_KNOWN=0
TOTAL_FIXED=0
E2E_ROWS=()
FAILURE_BLOCKS=()

# 진행 상황은 화면에만, 최종 리포트는 파일에 따로 쓴다.
# (진행 로그까지 리포트에 넣으면 붙여넣기가 지저분해진다)
only_screen() { printf '%s\n' "$*"; }

# ===========================================================================
# --list — 커버리지 요약만 출력하고 끝
# ===========================================================================
if [ "$MODE" = "--list" ] || [ "$MODE" = "list" ]; then
    if [ ! -f "$MATRIX" ]; then
        printf '테스트 매트릭스를 찾을 수 없습니다: %s\n' "$MATRIX" >&2
        exit 1
    fi
    # 매트릭스의 "## 요약" 절만 뽑아 보여준다.
    # 숫자를 여기에 복제하지 않는다 — 매트릭스가 유일한 출처다.
    awk '/^## 요약/{flag=1} flag{print} /^---$/{if(flag) exit}' "$MATRIX"
    printf '\n전체 목록: %s\n' "${MATRIX#$REPO_ROOT/}"
    exit 0
fi

case "$MODE" in
    all|unit|e2e) ;;
    *)
        printf '사용법: bash QA/run_qa.sh [all|unit|e2e|--list]\n' >&2
        exit 1
        ;;
esac

# ===========================================================================
# 사전 점검
# ===========================================================================
preflight_failed=0

check_command() {
    if ! command -v "$1" >/dev/null 2>&1; then
        only_screen "  [없음] $1 — $2"
        preflight_failed=1
    fi
}

only_screen ""
only_screen "사전 점검"

check_command make    "빌드에 필요"
check_command python3 "테스트·문맥 주입에 필요"
if [ "$MODE" != "unit" ]; then
    check_command getfattr    "e2e 정책 확인에 필요 (apt install attr)"
    check_command setfattr    "e2e 정책 설정에 필요 (apt install attr)"
    check_command mountpoint  "e2e 마운트 확인에 필요"
fi

# aggregator 가 떠 있으면 fake_context 가 무력해져 e2e 결과를 믿을 수 없다.
if [ "$MODE" != "unit" ] \
   && command -v pgrep >/dev/null 2>&1 \
   && pgrep -x context_aggregator >/dev/null 2>&1; then
    only_screen "  [충돌] context_aggregator 가 실행 중입니다."
    only_screen "         둘 다 공유 메모리에 쓰기 때문에 문맥이 계속 덮어써집니다."
    only_screen "         먼저 종료하세요:  pkill context_aggregator"
    preflight_failed=1
fi


# 윈도우에서 복사해 오면 .sh 가 CRLF 가 된다. bash 가 \r 을 명령의 일부로 읽어
# 스크립트가 통째로 깨지는데, e2e 는 qa_lib.sh 를 source 하므로 한 파일만
# CRLF 여도 7개가 전부 죽는다(종료 코드 127). 증상이 원인을 안 가리키므로 여기서 잡는다.
if [ "$MODE" != "unit" ]; then
    crlf_files=$(grep -rlU $'\r' "$QA_DIR" --include='*.sh' 2>/dev/null)
    if [ -n "$crlf_files" ]; then
        only_screen "  [CRLF] 셸 스크립트에 윈도우 줄바꿈이 섞여 있습니다:"
        while IFS= read -r crlf_file; do
            only_screen "         ${crlf_file#$REPO_ROOT/}"
        done <<<"$crlf_files"
        only_screen "         고치기:  find . -name '*.sh' -exec sed -i 's/\r\$//' {} +"
        preflight_failed=1
    fi
fi
if [ "$preflight_failed" -ne 0 ]; then
    only_screen ""
    only_screen "사전 점검 실패. 위 항목을 해결한 뒤 다시 실행하세요."
    exit 3
fi
only_screen "  통과"

# ===========================================================================
# 리포트 시작
# ===========================================================================
mkdir -p "$ARTIFACTS"
: >"$REPORT"

STARTED_AT="$(date '+%Y-%m-%d %H:%M:%S')"

{
    printf '# CAAFS QA 결과\n\n'
    printf '| 항목 | 값 |\n|---|---|\n'
    printf '| 실행 시각 | %s |\n' "$STARTED_AT"
    printf '| 모드 | `%s` |\n' "$MODE"
    printf '| 호스트 | %s |\n' "$(uname -srm 2>/dev/null || echo unknown)"
    printf '\n'
} >>"$REPORT"

# ===========================================================================
# 1. 빌드
# ===========================================================================
if [ "$MODE" = "all" ]; then
    only_screen ""
    only_screen "[1/3] 빌드"
    if make -C "$REPO_ROOT" all >"$ARTIFACTS/build.log" 2>&1 \
       && make -C "$REPO_ROOT/detector" >>"$ARTIFACTS/build.log" 2>&1; then
        BUILD_RESULT="PASS"
        only_screen "  PASS"
    else
        BUILD_RESULT="FAIL"
        only_screen "  FAIL — 로그: QA/.artifacts/build.log"
        tail -20 "$ARTIFACTS/build.log"
        FAILURE_BLOCKS+=(
"### 빌드 실패

\`\`\`
$(tail -30 "$ARTIFACTS/build.log")
\`\`\`

재현: \`make all && make -C detector\`"
        )
    fi
fi

# ===========================================================================
# 2. 단위 테스트 (tests/ — 기존 자산을 그대로 호출한다)
# ===========================================================================
if [ "$MODE" = "all" ] || [ "$MODE" = "unit" ]; then
    only_screen ""
    only_screen "[2/3] 단위 테스트 (make test)"
    if make -C "$REPO_ROOT" test >"$ARTIFACTS/unit.log" 2>&1; then
        UNIT_RESULT="PASS"
        # "Ran N tests" 에서 개수를 뽑는다.
        python_count="$(grep -oE 'Ran [0-9]+ test' "$ARTIFACTS/unit.log" | grep -oE '[0-9]+' | head -1)"
        c_count="$(grep -c '^PASS: ' "$ARTIFACTS/unit.log")"
        UNIT_DETAIL="C ${c_count}개 파일 통과, Python ${python_count:-?}개 테스트 통과"
        only_screen "  PASS — $UNIT_DETAIL"
    else
        UNIT_RESULT="FAIL"
        only_screen "  FAIL — 로그: QA/.artifacts/unit.log"
        tail -30 "$ARTIFACTS/unit.log"
        FAILURE_BLOCKS+=(
"### 단위 테스트 실패

\`\`\`
$(grep -E 'Assertion|FAIL|Error|error:' "$ARTIFACTS/unit.log" | head -20)
\`\`\`

재현: \`make test\`
전체 로그: \`QA/.artifacts/unit.log\`"
        )
    fi
fi

# ===========================================================================
# 3. E2E 시나리오
# ===========================================================================
if [ "$MODE" = "all" ] || [ "$MODE" = "e2e" ]; then
    only_screen ""
    only_screen "[3/3] E2E 시나리오"

    shopt -s nullglob
    scripts=("$QA_DIR"/e2e/[0-9]*.sh)
    shopt -u nullglob

    if [ "${#scripts[@]}" -eq 0 ]; then
        E2E_RESULT="없음"
        only_screen "  실행할 시나리오가 없습니다."
    else
        E2E_RESULT="PASS"
        for script in "${scripts[@]}"; do
            name="$(basename "$script" .sh)"
            printf '  - %-26s ' "$name"

            # 시나리오는 각자 독립 프로세스로 돈다. 화면 출력은 통째로 파일에
            # 담아두고(실패했을 때만 꺼내 쓴다), 여기서는 숫자만 받아 집계한다.
            bash "$script" >"$ARTIFACTS/${name}.out" 2>&1
            script_status=$?

            # 숫자는 표준출력을 파싱하지 않고 result.txt 로 주고받는다.
            # 출력 형식이 바뀌어도 집계가 깨지지 않게 하려는 것이다.
            #   PASS=11 / FAIL=0 / KNOWN=0 / FIXED=0  형태로 qa_report 가 쓴다.
            result_file="$ARTIFACTS/$name/result.txt"
            if [ -f "$result_file" ]; then
                # shellcheck disable=SC1090
                pass=0 fail=0 known=0 fixed=0
                while IFS='=' read -r key value; do
                    case "$key" in
                        PASS)  pass="$value" ;;
                        FAIL)  fail="$value" ;;
                        KNOWN) known="$value" ;;
                        FIXED) fixed="$value" ;;
                    esac
                done <"$result_file"
            else
                # result.txt 가 없으면 스크립트가 중간에 죽은 것이다.
                pass=0; fail=1; known=0; fixed=0
                FAILURE_BLOCKS+=(
"### $name — 스크립트가 비정상 종료

종료 코드 $script_status. 결과 파일이 생성되지 않았습니다.

\`\`\`
$(tail -20 "$ARTIFACTS/${name}.out")
\`\`\`

재현: \`bash QA/e2e/${name}.sh\`"
                )
            fi

            TOTAL_PASS=$((TOTAL_PASS + pass))
            TOTAL_FAIL=$((TOTAL_FAIL + fail))
            TOTAL_KNOWN=$((TOTAL_KNOWN + known))
            TOTAL_FIXED=$((TOTAL_FIXED + fixed))

            if [ "$fail" -eq 0 ]; then
                printf 'PASS %-3s' "$pass"
            else
                printf 'FAIL %-3s' "$fail"
                E2E_RESULT="FAIL"
            fi
            [ "$known" -gt 0 ] && printf '  KNOWN-FAIL %s' "$known"
            [ "$fixed" -gt 0 ] && printf '  ★FIXED %s' "$fixed"
            printf '\n'

            E2E_ROWS+=("| \`$name\` | $pass | $fail | $known | $fixed |")

            # 실패 상세는 각 스크립트가 남긴 failures.txt 를 그대로 가져온다.
            if [ -s "$ARTIFACTS/$name/failures.txt" ]; then
                FAILURE_BLOCKS+=(
"### $name

\`\`\`
$(cat "$ARTIFACTS/$name/failures.txt")
\`\`\`"
                )
            fi
        done
    fi
fi

# ===========================================================================
# 요약
# ===========================================================================
{
    printf '## 요약\n\n'
    printf '| 단계 | 결과 |\n|---|---|\n'
    printf '| 빌드 | %s |\n' "$BUILD_RESULT"
    printf '| 단위 테스트 | %s%s |\n' "$UNIT_RESULT" "${UNIT_DETAIL:+ — $UNIT_DETAIL}"
    printf '| E2E 시나리오 | %s |\n' "$E2E_RESULT"
    printf '\n'

    if [ "${#E2E_ROWS[@]}" -gt 0 ]; then
        printf '### E2E 시나리오별\n\n'
        printf '| 시나리오 | PASS | FAIL | KNOWN-FAIL | FIXED |\n'
        printf '|---|---|---|---|---|\n'
        printf '%s\n' "${E2E_ROWS[@]}"
        printf '| **합계** | **%d** | **%d** | **%d** | **%d** |\n' \
            "$TOTAL_PASS" "$TOTAL_FAIL" "$TOTAL_KNOWN" "$TOTAL_FIXED"
        printf '\n'
    fi
} >>"$REPORT"

only_screen ""
only_screen "════════════════════════════════════════════════════════════"
only_screen " CAAFS QA 결과   $STARTED_AT"
only_screen "════════════════════════════════════════════════════════════"
only_screen " 빌드            $BUILD_RESULT"
only_screen " 단위 테스트     $UNIT_RESULT${UNIT_DETAIL:+  ($UNIT_DETAIL)}"
only_screen " E2E 시나리오    $E2E_RESULT  (PASS $TOTAL_PASS / FAIL $TOTAL_FAIL / KNOWN-FAIL $TOTAL_KNOWN)"
only_screen "────────────────────────────────────────────────────────────"

# ===========================================================================
# 실패 상세
# ===========================================================================
if [ "${#FAILURE_BLOCKS[@]}" -gt 0 ]; then
    {
        printf '## 실패 상세\n\n'
        printf '%s\n\n' "${FAILURE_BLOCKS[@]}"
    } >>"$REPORT"

    only_screen " 실패 ${#FAILURE_BLOCKS[@]}건 — 상세는 QA/.last_report.md"
fi

# ===========================================================================
# FIXED — 알려진 결함이 고쳐졌다
# ===========================================================================
if [ "$TOTAL_FIXED" -gt 0 ]; then
    {
        printf '## ★ FIXED %d건 — 알려진 결함이 고쳐졌습니다\n\n' "$TOTAL_FIXED"
        printf '해당 e2e 스크립트에서 `qa_known_fail` 래퍼를 벗기고,\n'
        printf '`QA/테스트_매트릭스.md` 와 `Doc/claude/FUSE_정책_로직_검증.md` 의 항목을 갱신하세요.\n\n'
        printf '```\n'
        # 각 시나리오 출력에서 FIXED 줄과 그 위치를 뽑는다.
        grep -h '★ FIXED' "$ARTIFACTS"/*.out 2>/dev/null | head -10
        printf '```\n\n'
    } >>"$REPORT"

    only_screen " ★ FIXED $TOTAL_FIXED건 — KNOWN-FAIL 표시를 지울 것"
fi

# ===========================================================================
# 커버리지 안내
# ===========================================================================
{
    printf '## 다음에 할 것\n\n'
    if [ "$TOTAL_FAIL" -gt 0 ] || [ "$BUILD_RESULT" = "FAIL" ] || [ "$UNIT_RESULT" = "FAIL" ]; then
        printf -- '- 위 "실패 상세"의 재현 명령으로 확인하고 고칩니다.\n'
        printf -- '- 이 리포트를 그대로 붙여넣어 원인 분석을 요청할 수 있습니다.\n'
    else
        printf -- '- 자동 검사는 전부 통과했습니다.\n'
        printf -- '- 하드웨어·GUI 항목은 `QA/수동_체크리스트.md` 를 따라 사람이 확인해야 합니다.\n'
    fi
    printf -- '- 테스트 대상 전체 목록: `QA/테스트_매트릭스.md`\n'
} >>"$REPORT"

only_screen "════════════════════════════════════════════════════════════"
only_screen " 리포트: QA/.last_report.md"
only_screen " 수동 확인 필요 항목: QA/수동_체크리스트.md"
only_screen "════════════════════════════════════════════════════════════"

# ===========================================================================
# 종료 코드 — KNOWN-FAIL 은 영향을 주지 않는다 (계획서 §5.3 Q2)
# ===========================================================================
if [ "$BUILD_RESULT" = "FAIL" ] || [ "$UNIT_RESULT" = "FAIL" ] || [ "$TOTAL_FAIL" -gt 0 ]; then
    exit 1
fi
exit 0
