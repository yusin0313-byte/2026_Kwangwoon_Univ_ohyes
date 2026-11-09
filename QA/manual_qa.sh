#!/usr/bin/env bash
#
# QA-LEVEL: L4
# QA-WHAT:  수동 체크리스트를 대화형으로 진행 (사람이 p/f/h/s 판정)
# QA-NEEDS: 하드웨어·GUI·사람
# QA-RUN:   make qa-manual
# QA-COVERS: -
#
# manual_qa.sh — 수동 QA 진행 도우미
#
# 하는 일
#   자동으로 할 수 있는 건 스크립트가 다 하고, 사람에게는 "이걸 보고 판정해라"만 묻는다.
#   판정은 키 하나 — p(통과) f(실패) h(보류) s(건너뜀).
#
# 쓰는 법
#   bash QA/manual_qa.sh              전체
#   bash QA/manual_qa.sh --from 5     §5 부터 (스택을 이미 띄워둔 경우)
#   bash QA/manual_qa.sh --no-stack   test.sh webui 를 건드리지 않음
#
# 도중에 그만둘 때
#   Ctrl-C 로 언제든 나가도 된다. 만든 파일을 지우고, 이 스크립트가 띄운 스택도
#   test.sh stop 으로 내린 뒤 종료한다. 사용자가 직접 띄운 스택(--no-stack, --from 5)은
#   건드리지 않는다.
#
# 정본은 QA/수동_체크리스트.md 다. 이 스크립트는 그 문서를 순서대로 진행시켜 줄 뿐이다.
#
# set -e 를 쓰지 않는 이유
#   중간 명령이 실패해도 나머지 절을 계속 진행해야 한 번에 전체 상태를 볼 수 있다.
#   e2e 쪽 qa_lib.sh 와 같은 방침이다.

set -uo pipefail

QA_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$QA_DIR/.." && pwd)"
REPORT="$QA_DIR/.last_manual_report.md"

# 소스에 하드코딩된 값과 같아야 한다 (fuse_passthrough.c 의 rootdir)
BACKING="${CAAFS_ROOT_DIR:-/tmp/fuse_root}"
MOUNT="${CAAFS_MOUNT_DIR:-/tmp/fuse_mount}"
API_PORT="${PORT:-5000}"
FRONTEND_PORT="${FRONTEND_PORT:-5173}"

# 이 실행이 만든 것만 지우려고 PID 로 이름을 구분한다.
#
# ⚠ 이름 앞에 점을 붙이면 안 된다.
#   api_server.py:350 의 파일 브라우저(GET /api/files)가
#   `if not entry_name.startswith(".")` 로 숨김 항목을 걸러낸다.
#   점을 붙이면 웹 UI 에서 대상 파일을 고를 수 없어 §3 을 할 수 없다.
#   (e2e 는 셸로만 접근하므로 qa_lib.sh 쪽은 `.qa_$$` 로 숨겨도 무방하다)
WORKNAME="QA_수동테스트_$$"
WORK_BACKING="$BACKING/$WORKNAME"     # 정책(xattr)은 백업 실경로에 건다
WORK_MOUNT="$MOUNT/$WORKNAME"         # 파일 생성/조회는 마운트를 통해 한다

FROM_SECTION=0        # --from N
USE_STACK=1           # --no-stack 이면 0
HAS_HARDWARE=-1       # 하드웨어 확인 응답 (-1 = 아직 안 물음)
IS_X11=0              # §0 에서 판정

# 결과 누적: "절|항목이름|결과" 한 줄씩
RESULTS=()
ABORTED=0

# ===========================================================================
# 출력 도우미
# ===========================================================================
C_RESET=$'\033[0m'; C_BOLD=$'\033[1m'; C_DIM=$'\033[2m'
C_GREEN=$'\033[32m'; C_RED=$'\033[31m'; C_YELLOW=$'\033[33m'; C_CYAN=$'\033[36m'

hr()  { printf '%s\n' "────────────────────────────────────────────────────────────"; }
say() { printf '%s\n' "$*"; }

# ---------------------------------------------------------------------------
# 터미널 상태 보호
# ---------------------------------------------------------------------------
# context_aggregator 는 ncurses 를 쓰고, test.sh webui 는 그걸 `script` 로 띄운다.
# 그 과정에서 **이 터미널의 설정이 망가진 채 복구되지 않는 일이 있다** —
# echo 가 꺼져 입력한 글자가 안 보이고, ONLCR 이 꺼져 출력이 계단처럼 밀리며,
# canonical 모드가 풀려 Enter 를 쳐도 read 가 안 받는다.
#
# 그래서 시작할 때 원래 설정을 저장해 두고, 사람에게 뭔가 물어보기 직전마다 되돌린다.
TTY_STATE=""
if [ -e /dev/tty ]; then
    TTY_STATE="$(stty -g </dev/tty 2>/dev/null)"
fi

restore_tty() {
    [ -e /dev/tty ] || return 0
    if [ -n "$TTY_STATE" ]; then
        stty "$TTY_STATE" </dev/tty 2>/dev/null
    else
        stty sane </dev/tty 2>/dev/null
    fi
}

# 절 제목. 무엇을/왜/시간을 같이 보여줘 "이걸 왜 하는지"를 잊지 않게 한다.
section() {
    local num="$1" title="$2" what="$3" why="$4" time="$5"
    printf '\n'
    printf '%s\n' "════════════════════════════════════════════════════════════"
    printf '%s§%s. %s%s   %s(%s)%s\n' "$C_BOLD" "$num" "$title" "$C_RESET" "$C_DIM" "$time" "$C_RESET"
    printf '%s\n' "════════════════════════════════════════════════════════════"
    printf '  무엇을 : %s\n' "$what"
    printf '  왜     : %s\n' "$why"
    printf '\n'
}

# 사람에게 보여주는 안내 배너 (판정을 묻지 않는다)
note() {
    printf '\n%s┌──────────────────────────────────────────────────────────┐%s\n' "$C_YELLOW" "$C_RESET"
    printf '%s│ %-56s │%s\n' "$C_YELLOW" "$1" "$C_RESET"
    printf '%s└──────────────────────────────────────────────────────────┘%s\n' "$C_YELLOW" "$C_RESET"
    shift
    for line in "$@"; do
        printf '  %s\n' "$line"
    done
    printf '\n'
}

# Enter 를 기다린다. 판정이 필요 없는 "확인만 하면 되는" 단계에 쓴다.
pause() {
    [ "$ABORTED" -eq 1 ] && return 0      # 중단했으면 붙잡지 않는다
    restore_tty                     # 남이 망가뜨린 터미널을 되돌린 뒤에 묻는다
    printf '%s  [Enter] 로 계속%s ' "$C_DIM" "$C_RESET"
    read -r _ </dev/tty
}

# 결과 기록 — 모든 판정은 반드시 이걸 거친다
record() {
    local section_id="$1" name="$2" verdict="$3"
    RESULTS+=("${section_id}|${name}|${verdict}")
}

# 실패했을 때 증거를 모은다.
#
# 예전에는 사람에게 "실패 사유를 한 줄로" 물었다. 그건 QA 하는 사람이 할 일이 아니다 —
# 원인을 알면 QA 를 돌릴 게 아니라 고치러 갔을 것이다. QA 는 증상을 모으는 일이다.
# 그래서 f 를 누르면 스크립트가 알아서 모은다. 사람은 키 하나만 누른다.
EVIDENCE_DIR="$QA_DIR/.last_manual_evidence"
EVIDENCE_N=0

# §7 에서 USB 뽑기 전후 창 목록을 담아 둔다. cleanup 이 지운다.
WINDOWS_BEFORE="$(mktemp -t caafs_qa_win_before.XXXXXX)"
WINDOWS_AFTER="$(mktemp -t caafs_qa_win_after.XXXXXX)"

collect_evidence() {
    local section_id="$1" name="$2"

    # 이번 실행의 첫 실패면 지난 실행 산출물을 지운다.
    # 안 지우면 어느 실행의 증거인지 알 수 없다.
    [ "$EVIDENCE_N" -eq 0 ] && rm -rf "$EVIDENCE_DIR" 2>/dev/null

    EVIDENCE_N=$((EVIDENCE_N + 1))
    mkdir -p "$EVIDENCE_DIR" 2>/dev/null || return 0

    # 파일 이름에 항목 이름을 그대로 쓰면 공백·슬래시로 깨진다. 번호만 쓴다.
    local out
    out="$(printf '%s/%02d_§%s.txt' "$EVIDENCE_DIR" "$EVIDENCE_N" "$section_id")"

    {
        printf '항목   : §%s %s\n' "$section_id" "$name"
        printf '시각   : %s\n' "$(date '+%Y-%m-%d %H:%M:%S')"
        printf '작업폴더: %s\n' "$WORK_BACKING"

        printf '\n===== 정책(xattr) 현황 =====\n'
        getfattr -R -d -m user.cafs.policy "$WORK_BACKING" 2>&1 \
            || printf '(읽을 수 없음)\n'

        printf '\n===== API /api/policies =====\n'
        curl -sG --data-urlencode "path=$WORK_MOUNT" \
             "http://127.0.0.1:${API_PORT}/api/policies" 2>&1 \
            || printf '(API 응답 없음)\n'

        printf '\n===== 로그 (각 파일 마지막 50줄) =====\n'
        for log in "$REPO_ROOT"/.webui_test/logs/*.log; do
            [ -f "$log" ] || continue
            printf '\n--- %s ---\n' "$(basename "$log")"
            tail -n 50 "$log" 2>&1
        done
    } >"$out" 2>&1

    printf '    %s증거 저장: %s%s\n' "$C_DIM" "${out#$REPO_ROOT/}" "$C_RESET"
}

# 사람에게 판정을 묻는다.
#   ask <절> <항목이름> <할 것> <통과 조건> [실패시 안내]
ask() {
    local section_id="$1" name="$2" todo="$3" pass_cond="$4" on_fail="${5:-}"

    # 이미 중단(q)했으면 아무것도 묻지 않고 조용히 빠진다.
    #   호출부가 전부 `|| true` 로 감싸져 있어서 return 1 만으로는 중단이 전파되지 않는다.
    #   (그렇다고 `|| true` 를 떼면 f/h/s 판정에서 set -e 없이도 흐름이 꼬인다)
    #   그래서 "묻지 않는다"로 중단을 구현한다. 기록도 남기지 않는다 —
    #   사람이 판정하지 않은 항목을 리포트에 넣으면 거짓말이 된다.
    [ "$ABORTED" -eq 1 ] && return 0

    restore_tty                     # 입력이 안 보이거나 Enter 가 안 먹는 걸 막는다

    printf '\n%s□ %s%s\n' "$C_BOLD" "$name" "$C_RESET"
    [ -n "$todo" ]      && printf '    할 것 : %s\n' "$todo"
    [ -n "$pass_cond" ] && printf '    통과  : %s\n' "$pass_cond"
    [ -n "$on_fail" ]   && printf '    실패시: %s\n' "$on_fail"

    local answer=""
    while true; do
        printf '    %s[p]%s통과 %s[f]%s실패 %s[h]%s보류 %s[s]%s건너뜀 %s[q]%s중단 > ' \
            "$C_GREEN" "$C_RESET" "$C_RED" "$C_RESET" "$C_YELLOW" "$C_RESET" \
            "$C_DIM" "$C_RESET" "$C_DIM" "$C_RESET"
        read -r answer </dev/tty
        case "$answer" in
            p|P) record "$section_id" "$name" "PASS"; return 0 ;;
            f|F) record "$section_id" "$name" "FAIL"
                 collect_evidence "$section_id" "$name"
                 RESULTS+=("${section_id}|  └ 증거: .last_manual_evidence/$(printf '%02d' "$EVIDENCE_N")_§${section_id}.txt|NOTE")
                 return 0 ;;
            h|H) record "$section_id" "$name" "HOLD"; return 0 ;;
            s|S) record "$section_id" "$name" "SKIP"; return 0 ;;
            q|Q) ABORTED=1
                 printf '\n  %s중단한다. 여기까지의 결과로 리포트를 만든다.%s\n' \
                     "$C_YELLOW" "$C_RESET"
                 return 1 ;;
            *)   printf '    p / f / h / s / q 중 하나를 넣어라\n' ;;
        esac
    done
}

# 스크립트가 스스로 판정하는 항목 (사람에게 묻지 않는다)
auto_result() {
    local section_id="$1" name="$2" verdict="$3" detail="${4:-}"
    local color="$C_GREEN"
    [ "$verdict" = "FAIL" ] && color="$C_RED"
    [ "$verdict" = "SKIP" ] && color="$C_DIM"
    [ "$verdict" = "HOLD" ] && color="$C_YELLOW"
    printf '  %s[%s]%s %s' "$color" "$verdict" "$C_RESET" "$name"
    [ -n "$detail" ] && printf ' %s— %s%s' "$C_DIM" "$detail" "$C_RESET"
    printf '\n'
    record "$section_id" "$name" "$verdict"
}

# 이 절을 건너뛸지 판단 (--from N)
skip_section() {
    [ "$1" -lt "$FROM_SECTION" ]
}

# ===========================================================================
# 테스트 재료 준비
# ===========================================================================
# 사람이 웹 UI 에서 "정책만 걸면 되도록" 폴더·파일을 미리 만들어 둔다.
# 매번 손으로 파일을 만들다 보면 구조가 달라져 결과를 비교할 수 없다.
#
# 반드시 **마운트를 통해** 만든다. 그래야 FUSE 콜백(mkdir/create/write)이 실제로
# 타고, fuse_log.txt 에도 기록이 남는다. (백업 경로에 직접 만들면 그게 안 된다)
#
#   /tmp/fuse_mount/QA_수동테스트_<PID>/
#   ├── 01_기본/          deny_대상.txt        ← 파일 deny 걸어볼 것
#   │                     readonly_대상.txt    ← read_only 걸어볼 것
#   ├── 02_폴더상속/      ← 이 폴더에 deny 를 건다
#   │   ├── 안쪽_정책없음.txt   ← 상속돼서 막혀야 한다
#   │   └── 안쪽_show.txt       ← show 를 걸어 상속을 끊어본다
#   ├── 03_숨김/          ← 이 폴더에 deny+hide 를 건다
#   │   └── 숨겨질_파일.txt
#   ├── 04_한글이름/      한글파일.txt         ← 로그 인코딩 확인용
#   ├── 05_자동실행/      자동실행_대상.txt    ← §7 이 정책을 자동으로 건다
#   └── 06_USB차단/       usb_대상.txt         ← §6 이 정책을 자동으로 건다
FIXTURE_ROOT=""          # 마운트 기준 재료 루트
FIXTURES_READY=0

prepare_fixtures() {
    [ "$FIXTURES_READY" -eq 1 ] && return 0

    if ! mountpoint -q "$MOUNT" 2>/dev/null; then
        return 1
    fi

    # 작업 폴더 자체를 재료 루트로 쓴다. 한 단계 더 파면 웹 UI 에서
    # 클릭을 한 번 더 해야 해서 번거롭기만 하다.
    FIXTURE_ROOT="$WORK_MOUNT"

    mkdir -p "$FIXTURE_ROOT/01_기본"      2>/dev/null
    mkdir -p "$FIXTURE_ROOT/02_폴더상속"  2>/dev/null
    mkdir -p "$FIXTURE_ROOT/03_숨김"      2>/dev/null
    mkdir -p "$FIXTURE_ROOT/04_한글이름"  2>/dev/null
    mkdir -p "$FIXTURE_ROOT/05_자동실행"  2>/dev/null
    mkdir -p "$FIXTURE_ROOT/06_USB차단"   2>/dev/null

    printf '차단 대상 문서입니다.\n'        >"$FIXTURE_ROOT/01_기본/deny_대상.txt"        2>/dev/null
    printf '읽기 전용 대상 문서입니다.\n'   >"$FIXTURE_ROOT/01_기본/readonly_대상.txt"    2>/dev/null
    printf '정책이 없는 자식 파일입니다.\n' >"$FIXTURE_ROOT/02_폴더상속/안쪽_정책없음.txt" 2>/dev/null
    printf 'show 로 상속을 끊을 파일.\n'    >"$FIXTURE_ROOT/02_폴더상속/안쪽_show.txt"    2>/dev/null
    printf '숨겨질 파일입니다.\n'           >"$FIXTURE_ROOT/03_숨김/숨겨질_파일.txt"      2>/dev/null
    printf '한글 이름 확인용입니다.\n'      >"$FIXTURE_ROOT/04_한글이름/한글파일.txt"     2>/dev/null
    printf '문맥에 진입하면 자동으로 열릴 문서입니다.\n' \
                                            >"$FIXTURE_ROOT/05_자동실행/자동실행_대상.txt" 2>/dev/null
    printf 'USB 를 꽂으면 막힐 문서입니다.\n' >"$FIXTURE_ROOT/06_USB차단/usb_대상.txt"     2>/dev/null

    FIXTURES_READY=1
    return 0
}

# 만들어진 구조를 보여준다. tree 명령에 의존하지 않는다(없는 환경이 많다).
show_fixtures() {
    say ""
    say "  테스트용 폴더·파일을 만들어 뒀다. 정책만 걸면 된다."
    say ""
    printf '    %s%s%s\n' "$C_CYAN" "$FIXTURE_ROOT" "$C_RESET"
    ( cd "$FIXTURE_ROOT" 2>/dev/null && find . -mindepth 1 | sort | sed 's|^\./|      |' )
    say ""
    say "  웹 UI 의 파일 브라우저에서 위 경로를 찾아 들어가면 된다."
    say ""
}

# ===========================================================================
# 정리 — 정상 종료든 Ctrl-C 든 반드시 돈다
# ===========================================================================
CLEANED=0             # cleanup 은 한 번만 돈다
STACK_STARTED=0       # 이 스크립트가 test.sh webui 를 띄웠으면 1

cleanup() {
    [ "$CLEANED" -eq 1 ] && return 0
    CLEANED=1

    # Ctrl+C 로 빠져나가도 터미널은 멀쩡한 상태로 돌려준다.
    restore_tty

    # 만든 파일부터 지운다. 마운트가 살아 있을 때 해야 한다.
    # 마운트가 이미 내려갔으면 백업 경로에서 직접 지운다.
    if [ -d "$WORK_MOUNT" ]; then
        rm -rf "$WORK_MOUNT" 2>/dev/null
    fi
    if [ -d "$WORK_BACKING" ]; then
        rm -rf "$WORK_BACKING" 2>/dev/null
    fi

    rm -f "$WINDOWS_BEFORE" "$WINDOWS_AFTER" 2>/dev/null

    # 우리가 띄운 스택이면 우리가 내린다.
    # --no-stack 이나 --from 5 처럼 사용자가 직접 띄운 경우엔 건드리지 않는다.
    if [ "$STACK_STARTED" -eq 1 ]; then
        say "  스택을 내린다 (./test.sh stop)"
        bash "$REPO_ROOT/test.sh" stop >/dev/null 2>&1
    fi
}

# Ctrl-C / kill 로 중단해도 정리하고 나간다.
# INT 트랩은 핸들러가 끝나면 실행이 재개되므로 반드시 여기서 exit 해야 한다.
on_interrupt() {
    printf '\n'
    ABORTED=1
    say "  중단됨 — 여기까지의 판정을 리포트에 남기고 정리한다."
    write_report
    cleanup
    say "  리포트: $REPORT"
    exit 130
}

# 리포트를 파일로 쓴다. 정상 종료와 Ctrl-C 양쪽에서 부른다.
# 예전에는 이 코드가 스크립트 맨 끝에만 있어서 Ctrl-C 로 나가면
# 그때까지의 판정이 통째로 사라졌다.
REPORT_WRITTEN=0

write_report() {
    [ "$REPORT_WRITTEN" -eq 1 ] && return 0
    REPORT_WRITTEN=1

    pass_count=0; fail_count=0; hold_count=0; skip_count=0
    for row in "${RESULTS[@]:-}"; do
        [ -z "$row" ] && continue
        case "${row##*|}" in
            PASS) pass_count=$((pass_count + 1)) ;;
            FAIL) fail_count=$((fail_count + 1)) ;;
            HOLD) hold_count=$((hold_count + 1)) ;;
            SKIP) skip_count=$((skip_count + 1)) ;;
        esac
    done

    started_at="$(date '+%Y-%m-%d %H:%M:%S')"

    {
        printf '# CAAFS 수동 QA 결과\n\n'
        printf '| 항목 | 값 |\n|---|---|\n'
        printf '| 실행 시각 | %s |\n' "$started_at"
        printf '| 호스트 | %s |\n' "$(uname -srm 2>/dev/null || echo unknown)"
        printf '| 세션 | %s |\n' "${XDG_SESSION_TYPE:-unknown}"
        printf '| 하드웨어 | %s |\n' \
            "$([ "$HAS_HARDWARE" -eq 1 ] && echo '연결됨' || echo '없음 — §5~8 건너뜀')"
        [ "$ABORTED" -eq 1 ] && printf '| 비고 | **중간에 중단됨 — 여기까지만 기록됨** |\n'
        printf '\n## 요약\n\n'
        printf '| 통과 | 실패 | 보류 | 건너뜀 |\n|---|---|---|---|\n'
        printf '| %d | %d | %d | %d |\n\n' \
            "$pass_count" "$fail_count" "$hold_count" "$skip_count"

        printf '## 항목별\n\n'
        printf '| 절 | 항목 | 결과 |\n|---|---|---|\n'
        for row in "${RESULTS[@]:-}"; do
            [ -z "$row" ] && continue
            section_id="${row%%|*}"
            rest="${row#*|}"
            name="${rest%|*}"
            verdict="${rest##*|}"
            if [ "$verdict" = "NOTE" ]; then
                printf '| | %s | |\n' "$name"
            else
                printf '| §%s | %s | %s |\n' "$section_id" "$name" "$verdict"
            fi
        done

        printf '\n## 다음에 할 것\n\n'
        if [ "$fail_count" -gt 0 ]; then
            printf -- '- **실패 %d건**을 먼저 본다. 위 표에서 FAIL 행과 그 아래 사유 줄을 확인.\n' "$fail_count"
        else
            printf -- '- 실패 없음.\n'
        fi
        [ "$hold_count" -gt 0 ] && \
            printf -- '- 보류 %d건은 다음 리허설에서 다시 시도한다.\n' "$hold_count"
        printf -- '- 자동 검사 쪽 결과는 `QA/.last_report.md`.\n'
        printf -- '- 항목 설명 정본은 `QA/수동_체크리스트.md`.\n'
    } >"$REPORT"
}

trap cleanup EXIT
trap on_interrupt INT TERM

# ===========================================================================
# 인자 처리
# ===========================================================================
while [ $# -gt 0 ]; do
    case "$1" in
        --from)     FROM_SECTION="${2:-0}"; shift 2 ;;
        --no-stack) USE_STACK=0; shift ;;
        -h|--help)
            sed -n '2,20p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
            exit 0 ;;
        *)  printf '모르는 옵션: %s\n' "$1" >&2
            printf '사용법: bash QA/manual_qa.sh [--from N] [--no-stack]\n' >&2
            exit 2 ;;
    esac
done

printf '\n%s CAAFS 수동 QA %s\n' "$C_BOLD" "$C_RESET"
say "  정본 문서 : QA/수동_체크리스트.md"
say "  리포트    : $REPORT"
[ "$FROM_SECTION" -gt 0 ] && say "  §$FROM_SECTION 부터 시작한다"
[ "$USE_STACK" -eq 0 ]    && say "  스택은 건드리지 않는다 (--no-stack)"

# ===========================================================================
# §0. 환경 점검 — 전자동
# ===========================================================================
if ! skip_section 0; then
section 0 "새 환경 점검" \
    "이 PC 에서 CAAFS 가 돌 수 있는 상태인지" \
    "여기서 걸리면 아래 전부가 무의미하다" \
    "약 2분 · 전자동"

# --- CHECK.sh ---------------------------------------------------------------
# 프로젝트가 제공하는 환경 점검 스크립트를 그대로 부른다.
# 판정은 반드시 **종료 코드**로 한다 — CHECK.sh 는 마지막에 항상
# "PASS n / WARN n / FAIL n" 요약을 찍으므로 출력에서 'FAIL' 을 세면
# 전부 정상이어도 걸린다. (FAIL>0 이면 exit 1, WARN 만 있으면 exit 0)
#
# CHECK.sh 가 이미 봐 주는 것 — 여기서 중복해서 확인하지 않는다:
#   빌드 산출물 / 필수 명령 / pkg-config / user_allow_other / rfkill·NM 무선
#   WiFi 동글·유선 인터페이스 / 기본 경로 / 포트 / xattr 쓰기 / DISPLAY
if [ -f "$REPO_ROOT/CHECK.sh" ]; then
    say "  CHECK.sh 실행 중... (sudo 를 물을 수 있다)"
    check_out="$(bash "$REPO_ROOT/CHECK.sh" 2>&1)"
    check_status=$?
    check_summary="$(printf '%s' "$check_out" | grep -E '^ PASS [0-9]+' | tail -1 | sed 's/^ *//')"

    if [ "$check_status" -eq 0 ]; then
        auto_result 0 "CHECK.sh 통과" "PASS" "${check_summary:-FAIL 0}"
        # WARN 은 진행 가능이지만 눈으로는 봐 두는 게 좋다.
        warn_lines="$(printf '%s' "$check_out" | grep -F '[WARN]')"
        if [ -n "$warn_lines" ]; then
            say ""
            say "    WARN 항목 (진행은 가능):"
            printf '%s\n' "$warn_lines" | head -8 | sed 's/^/    /'
            say ""
        fi
    else
        auto_result 0 "CHECK.sh 통과" "FAIL" "${check_summary:-FAIL 있음}"
        say ""
        printf '%s\n' "$check_out" | grep -F '[FAIL]' | head -10 | sed 's/^/      /'
        say ""
    fi
else
    auto_result 0 "CHECK.sh 통과" "SKIP" "CHECK.sh 없음"
fi

# --- xattr 쓰기 시험 ---------------------------------------------------------
# CHECK.sh 도 xattr 을 보지만 마운트 쪽 경로를 본다. 여기서는 **정책이 실제로
# 저장되는 백업 디렉터리**($BACKING)를 직접 시험한다. 둘은 다른 파일시스템일 수 있다.
# 여기서 실패하면 정책 저장 자체가 통째로 안 된다.
#
# 단, 이건 "파일시스템이 xattr 을 지원하는가" 까지만 본다. 소유권 문제는 못 잡는다
# (여기서 만든 파일은 이 스크립트 소유라 항상 성공한다). 소유권은 §2 의
# "정책 쓰기 권한" 시험이 마운트를 통해 확인한다.
mkdir -p "$BACKING" 2>/dev/null
xattr_probe="$BACKING/.manual_qa_xattr_probe_$$"
if : >"$xattr_probe" 2>/dev/null \
   && setfattr -n user.cafs.probe -v ok "$xattr_probe" 2>/dev/null \
   && [ "$(getfattr -n user.cafs.probe --only-values "$xattr_probe" 2>/dev/null)" = "ok" ]; then
    auto_result 0 "xattr 쓰기 가능" "PASS" "$BACKING"
else
    auto_result 0 "xattr 쓰기 가능" "FAIL" "정책 저장이 불가능한 파일시스템이다"
fi
rm -f "$xattr_probe" 2>/dev/null

# --- 세션 종류 --------------------------------------------------------------
# Wayland 면 §7 의 창 조작(wmctrl)이 전부 실패한다. 미리 알아야 헛수고를 막는다.
session_type="${XDG_SESSION_TYPE:-unknown}"
if [ "$session_type" = "x11" ]; then
    IS_X11=1
    auto_result 0 "X11 세션" "PASS" "$session_type"
else
    auto_result 0 "X11 세션" "FAIL" "$session_type — §6·§7 의 창 항목이 전부 실패한다"
fi

# --- wmctrl -----------------------------------------------------------------
if command -v wmctrl >/dev/null 2>&1; then
    auto_result 0 "wmctrl 설치됨" "PASS"
else
    auto_result 0 "wmctrl 설치됨" "FAIL" "auto_close 가 창을 못 닫는다"
fi
fi

# ===========================================================================
# §1. 자동 검사 — 전자동
# ===========================================================================
if ! skip_section 1; then
section 1 "자동 검사 먼저" \
    "자동으로 잡히는 것부터 통과시킨다" \
    "여기서 실패하면 수동 확인은 의미가 없다" \
    "약 3분 · 전자동"

say "  make qa 실행 중... (수 분 걸린다)"
qa_log="$(mktemp)"
if make -C "$REPO_ROOT" qa >"$qa_log" 2>&1; then
    # run_qa.sh 요약줄에서 수치를 뽑아 상세로 붙인다.
    summary="$(grep -E 'E2E 시나리오' "$qa_log" | tail -1 | sed 's/^ *//')"
    auto_result 1 "make qa 통과" "PASS" "${summary:-FAIL 0}"
else
    auto_result 1 "make qa 통과" "FAIL" "QA/.last_report.md 를 볼 것"
    say ""
    tail -20 "$qa_log" | sed 's/^/      /'
    say ""
    note "자동 검사가 실패했다" \
         "수동 확인을 계속해도 결과를 믿기 어렵다." \
         "QA/.last_report.md 를 먼저 해결하는 편이 낫다."
    restore_tty
    printf '  그래도 계속하겠나? [y/N] '
    read -r go </dev/tty
    case "$go" in
        y|Y) : ;;
        *)   ABORTED=1 ;;
    esac
fi
rm -f "$qa_log"
fi

# ===========================================================================
# §2. 기동 — 스크립트가 띄우고 사람이 확인
# ===========================================================================
if [ "$ABORTED" -eq 0 ] && ! skip_section 2; then
section 2 "기동" \
    "전체 스택 4개가 같이 뜨는지" \
    "자동 QA 는 데몬 하나만 띄운다. 4개가 같이 뜨는 건 아무도 안 본다" \
    "약 5분"

if [ "$USE_STACK" -eq 1 ]; then
    say "  ./test.sh webui 실행 중..."
    # 성공이든 실패든 뭔가는 떴을 수 있으니, 시도한 시점부터 우리가 책임진다.
    # 이제부터 Ctrl-C 로 나가도 cleanup 이 test.sh stop 까지 해준다.
    STACK_STARTED=1
    if bash "$REPO_ROOT/test.sh" webui; then
        auto_result 2 "스택 기동" "PASS"
    else
        auto_result 2 "스택 기동" "FAIL" "test.sh webui 가 실패했다"
    fi
    # webui 는 aggregator 를 script(의사 터미널)로 띄운다. 그 여파로 이 터미널이
    # raw 모드로 남는 일이 있어 바로 되돌린다.
    restore_tty
else
    auto_result 2 "스택 기동" "SKIP" "--no-stack"
fi

# --- 정책 쓰기 권한 시험 ------------------------------------------------------
# §0 의 xattr 시험으로는 못 잡는 것이 있다.
#
# §0 은 백업 디렉터리에 파일을 **직접** 만들어 시험한다. 그 파일은 이 스크립트
# 소유라 언제나 성공한다. 그런데 정작 정책이 걸릴 파일은 **마운트를 통해**
# 만들어지고, 그건 데몬을 실행한 사용자 소유가 된다. 데몬을 sudo 로 띄우면
# root 소유가 되어 일반 사용자로 도는 api_server 가 xattr 을 못 쓴다
# (POST /api/policy 가 전부 500). 2026-08-16 에 §3 에서 이걸로 막혔다.
#
# 그래서 여기서는 실제와 같은 순서로 시험한다 — 마운트로 만들고, 백업 경로에 건다.
#
# 시험용 파일은 작업 폴더($WORK_MOUNT) 안에 만든다. 마운트 최상위에 만들면
# 중간에 죽었을 때 cleanup 이 못 지워서 찌꺼기가 남는다.
if mountpoint -q "$MOUNT" 2>/dev/null; then
    mkdir -p "$WORK_MOUNT" 2>/dev/null
    own_probe="$WORK_MOUNT/정책쓰기시험"
    own_probe_backing="$WORK_BACKING/정책쓰기시험"
    if : >"$own_probe" 2>/dev/null; then
        if setfattr -n user.cafs.policy -v "probe|X|X|X|X|X|X|X|deny" \
                "$own_probe_backing" 2>/dev/null; then
            auto_result 2 "정책 쓰기 권한" "PASS" "마운트로 만든 파일에 정책을 걸 수 있다"
        else
            own_owner="$(stat -c '%U:%G' "$own_probe_backing" 2>/dev/null)"
            auto_result 2 "정책 쓰기 권한" "FAIL" \
                "백업 파일 소유자가 ${own_owner:-확인불가} 다 — 데몬이 sudo 로 떴는지 확인. 트러블슈팅/2026-08-16_웹UI_정책저장_500.md"
        fi
        rm -f "$own_probe" 2>/dev/null
    else
        auto_result 2 "정책 쓰기 권한" "SKIP" "마운트에 파일을 만들 수 없다"
    fi
else
    auto_result 2 "정책 쓰기 권한" "SKIP" "$MOUNT 가 마운트돼 있지 않다"
fi

WEBUI_LOGS="$REPO_ROOT/.webui_test/logs"

say ""
say "  Web UI : http://127.0.0.1:${FRONTEND_PORT}"
say "  API    : http://127.0.0.1:${API_PORT}/api/context"
say "  마운트 : $MOUNT"
say "  로그   : $WEBUI_LOGS/"
say ""
say "  로그는 저장소 안의 숨김 폴더다(앞에 점). 직접 보려면:"
say "      tail -n +1 $WEBUI_LOGS/*.log     ← 4개 한꺼번에"

# --- 4개 서비스 기동 확인 (전부 자동) -----------------------------------------
# 예전에는 사람더러 로그 4개를 눈으로 보라고 했다. 볼 이유가 없다 —
# 프로세스가 살아 있는지, 포트가 열렸는지, 로그에 에러가 있는지는 전부 기계가 본다.
# 사람은 FAIL 이 났을 때만 그 로그를 보면 된다.

# 프로세스
alive=0; dead=""
for pid_file in "$REPO_ROOT"/.webui_test/pids/*.pid; do
    [ -f "$pid_file" ] || continue
    svc="$(basename "$pid_file" .pid)"
    if kill -0 "$(cat "$pid_file" 2>/dev/null)" 2>/dev/null; then
        alive=$((alive + 1))
    else
        dead="$dead $svc"
    fi
done
if [ -n "$dead" ]; then
    auto_result 2 "서비스 프로세스 생존" "FAIL" "죽은 것:$dead"
elif [ "$alive" -eq 0 ]; then
    auto_result 2 "서비스 프로세스 생존" "SKIP" "pid 파일이 없다 (--no-stack?)"
else
    auto_result 2 "서비스 프로세스 생존" "PASS" "${alive}개 살아 있음"
fi

# 마운트
if mountpoint -q "$MOUNT" 2>/dev/null; then
    auto_result 2 "FUSE 마운트" "PASS" "$MOUNT"
else
    auto_result 2 "FUSE 마운트" "FAIL" "$MOUNT 가 마운트돼 있지 않다"
fi

# API
if curl -fsS "http://127.0.0.1:${API_PORT}/api/context" >/dev/null 2>&1; then
    auto_result 2 "API 응답" "PASS" "포트 $API_PORT"
else
    auto_result 2 "API 응답" "FAIL" "GET /api/context 실패 — api.log 확인"
fi

# 프론트엔드 포트
if curl -fsS -o /dev/null "http://127.0.0.1:${FRONTEND_PORT}/" 2>/dev/null; then
    auto_result 2 "프론트엔드 응답" "PASS" "포트 $FRONTEND_PORT"
else
    auto_result 2 "프론트엔드 응답" "FAIL" "포트 $FRONTEND_PORT 응답 없음 — frontend.log 확인"
fi

# 로그의 에러 줄. 있으면 그 줄만 보여준다.
#
# caafs_daemon 은 -d 로 떠서 처리한 요청을 전부 찍는다. 그중 실패 응답 줄이
#     unique: 46, error: -13 (Permission denied)
# 꼴이라 'error:' 에 걸린다. 이건 전부 정상이다:
#     -38 ENOSYS  구현 안 한 콜백 — FUSE 가 알아서 넘어간다
#     -2  ENOENT  없는 파일 조회
#     -13 EACCES  우리 deny 정책이 제대로 막은 것
# 그래서 'unique: N, error:' 꼴은 빼고 본다. 진짜 문제는 파이썬 예외나 기동 실패다.
log_errs="$(grep -inE 'traceback|^error|error:|exception|failed to' \
              "$WEBUI_LOGS"/*.log 2>/dev/null \
            | grep -vE 'unique: [0-9]+, error:' \
            | head -n 10 || true)"
if [ -n "$log_errs" ]; then
    auto_result 2 "로그에 에러 없음" "FAIL" "아래 줄 확인"
    printf '%s\n' "$log_errs" | sed 's|^|      |'
else
    auto_result 2 "로그에 에러 없음" "PASS"
fi
fi

# ===========================================================================
# §3. 웹 UI — 전부 사람
# ===========================================================================
if [ "$ABORTED" -eq 0 ] && ! skip_section 3; then
section 3 "웹 UI" \
    "화면에서 정책을 만들고 지우는 전 과정" \
    "프론트엔드 자동 테스트가 없다. 화면은 전부 사람이 봐야 한다" \
    "약 10분"

# 스택 기동은 §2 안에 있다. --from 3 이나 --no-stack 으로 들어오면 아무것도
# 안 떠 있는데, 예전에는 그 상태로 "대시보드가 로딩된다" 부터 13개를 물어봤다.
WEBUI_UP=1
if ! curl -fsS -o /dev/null "http://127.0.0.1:${API_PORT}/api/context" 2>/dev/null; then
    WEBUI_UP=0
elif ! curl -fsS -o /dev/null "http://127.0.0.1:${FRONTEND_PORT}/" 2>/dev/null; then
    WEBUI_UP=0
fi

if [ "$WEBUI_UP" -eq 0 ]; then
    auto_result 3 "웹 UI 가 떠 있다" "SKIP" "API 또는 프론트엔드가 응답하지 않는다"
    say ""
    say "  §3 을 건너뛴다 — 화면이 없으면 물어볼 게 없다."
    say "  먼저 스택을 띄우고 다시 들어온다:"
    say ""
    say "      ./test.sh webui"
    say "      bash QA/manual_qa.sh --from 3 --no-stack"
    say ""
    say "  (--no-stack 이면 끝나고 ./test.sh stop 도 직접 해야 한다)"
    say ""
fi

if [ "$WEBUI_UP" -eq 1 ]; then
if prepare_fixtures; then
    auto_result 3 "테스트용 폴더·파일 준비" "PASS" "$WORKNAME/ 아래 6개 폴더"
    show_fixtures
else
    auto_result 3 "테스트용 폴더·파일 준비" "SKIP" "$MOUNT 가 마운트돼 있지 않다"
fi

say "  브라우저에서 http://127.0.0.1:${FRONTEND_PORT} 를 연다."

ask 3 "대시보드가 로딩된다" \
    "위 주소 접속" "화면이 뜬다" || true

# '실시간 문맥 대시보드' 의 ContextList 는 5개다 (App.jsx:418~).
#   Wi-Fi / Bluetooth / Network / Devices / Processes
# 위쪽 요약 숫자 카드는 5장이지만 그중 Policies 는 문맥이 아니라 정책 개수다.
ask 3 "빈 문맥이 정상 표시된다" \
    "'실시간 문맥 대시보드' 의 카드 5개를 본다 — Wi-Fi / Bluetooth / Network / Devices / Processes" \
    "'감지된 ~가 없습니다' 안내 문구로 뜬다 (webui 모드는 감지기를 안 띄우므로 비어 있는 게 맞다)" \
    "카드가 아예 안 그려지거나 undefined/NaN/에러 화면이면 실패. Processes 는 안 비어 있어도 정상" || true

# 정책이 하나도 없는 폴더를 스캔한다. 바로 앞에서 fixture 를 만들었으므로
# 아무 폴더나 고르면 목록이 비지 않는다 — 02_폴더상속 은 아직 정책이 없다.
ask 3 "정책 없는 폴더를 스캔해도 에러가 없다" \
    "'정책 스캔 및 관리' 에서 스캔 폴더를 02_폴더상속 으로 하고 [스캔]" \
    "파일 2개가 '정책 없음' 으로 뜨고, 빨간 에러 토스트가 안 뜬다" || true

ask 3 "파일/폴더 토글이 동작한다" \
    "파일↔폴더 토글 전환" "브라우저가 각각 파일·폴더 선택 모드로 바뀐다" || true

# 통과 조건을 '저장 성공' 으로 두면 안 된다. 화면에 뜨는 토스트는
# '정책이 성공적으로 주입/수정되었습니다.' 이고 잠깐 뜨다 사라진다.
# 저장하면 목록이 저절로 대상 폴더로 옮겨가 다시 스캔된다(App.jsx:209, :218).
# 스캔 폴더를 미리 맞춰 둘 필요는 없다 — 2026-08-18 이전에는 필요했다.
ask 3 "파일에 deny 정책 저장" \
    "'정책 저장' 에서 대상을 01_기본/deny_대상.txt 로 고르고 action=deny → [정책 저장]" \
    "아래 목록에 deny_대상.txt 가 뜨고 action 이 deny 다" \
    "'정책 저장 실패: ...' 토스트가 뜨면 그 문구가 서버 에러다" || true

# 화면에는 'hide' 라는 말이 없다. deny 를 고르면 나타나는 체크박스 문구를 그대로 쓴다.
ask 3 "폴더에 deny + 숨김 정책 저장" \
    "파일/폴더 토글을 폴더로 두고 대상을 03_숨김 폴더로 고른다 → action=deny → 아래 나타나는 '접근 차단 시 파일 목록에서도 숨기기' 체크 → [정책 저장]" \
    "목록 맨 위에 '이 폴더 자체에 지금 적용 중인 정책입니다' 배너가 뜨고 action 이 deny + hide 다" || true

# 저장은 화면이 어느 폴더를 보고 있느냐와 무관해야 한다.
# 2026-08-18 이전에는 policy_root 를 스캔 폴더에서 뽑아서 400 으로 막혔다
# — 트러블슈팅/2026-08-18_웹UI_정책저장이_스캔폴더에_묶임.md
ask 3 "다른 폴더를 보는 중에도 저장된다" \
    "스캔 폴더를 02_폴더상속 으로 둔 채, 대상만 01_기본/readonly_대상.txt 로 골라 action=read_only 로 저장" \
    "아래 목록이 저절로 01_기본 으로 바뀌고 그 파일이 뜬다" \
    "'Target file must be inside policy_root.' 가 뜨면 App.jsx:200 이 되돌아간 것이다" || true

# 스캔은 한 단계만 본다(api_server.py:437). 폴더를 바꿔가며 봐야 한다.
ask 3 "파일·폴더 아이콘이 구분된다" \
    "스캔 폴더를 01_기본 → 03_숨김 순으로 바꿔가며 [스캔]" \
    "앞은 파일 아이콘, 뒤는 폴더 아이콘으로 다르게 나온다" || true

ask 3 "시간 범위 입력 (밤넘김·복수 구간)" \
    "01_기본/readonly_대상.txt 에 rule_id=t_night, 시작=22, 끝=6 으로 저장. 그다음 rule_id=t_multi, 시작=9,13 / 끝=12,18 로 저장" \
    "목록의 두 줄에 시간이 넣은 그대로 나온다 — 22~6 과 9,13~12,18" \
    "값이 잘리거나(9 만 남음) 순서가 바뀌면 실패" || true

# 중복 검사는 policy_root = 대상의 부모 폴더 아래에서만 돈다 — api_server.py:557, :940.
# 폴더가 다르면 같은 rule_id 를 써도 안 막는다. 그건 정상이다.
# (2026-08-18 이전에는 이 범위가 화면의 스캔 폴더였다.)
ask 3 "rule_id 중복이 409 로 거부된다" \
    "deny_대상.txt 에 쓴 rule_id 를 같은 폴더의 readonly_대상.txt 에 그대로 넣어 저장" \
    "409 에러 메시지가 화면에 뜬다" \
    "01_기본 과 03_숨김 처럼 폴더가 다르면 안 막는 게 정상이다. 같은 폴더에서도 그냥 저장되면 실패" || true

ask 3 "폴더 deny 를 자식 show 가 끊는다" \
    "02_폴더상속/ 에 deny, 그 안 안쪽_show.txt 에 show" \
    "안쪽_show.txt 에 '✅ 지금 적용 중', 상단에 폴더 정책 배너" || true

# 한 파일에 정책 '두 줄' 을 만드는 것이다. rule_id 가 같으면 덮어쓰기가 되어
# 한 줄만 남으므로 반드시 다르게 줘야 한다.
ask 3 "같은 파일에 두 줄이면 위험도 순으로 뽑힌다" \
    "01_기본/deny_대상.txt 에 정책을 두 개 만든다 — ① rule_id=t_deny, action=deny ② rule_id=t_show, action=show" \
    "목록에 두 줄이 다 뜨고, show 줄에만 '✅ 지금 적용 중', deny 줄에는 '⛔ 덮어써짐' 이 붙는다" \
    "한 줄만 남으면 rule_id 를 같게 준 것이다" || true

ask 3 "수정 폼에 기존 값이 채워진다" \
    "'수정' 클릭" "폼에 기존 값이 채워지고, 저장하면 반영된다" || true

ask 3 "삭제가 실제 xattr 까지 반영된다" \
    "'삭제' 후 서버에서 getfattr -n user.cafs.policy <백업파일>" \
    "해당 rule_id 줄만 빠져 있다" \
    "화면에서만 사라지고 xattr 에 남으면 정책이 계속 살아 있는 것 — 심각" || true
fi
fi

# ===========================================================================
# §4. FUSE 로그 — 스크립트가 재료를 만들고 사람이 로그를 본다
# ===========================================================================
if [ "$ABORTED" -eq 0 ] && ! skip_section 4; then
section 4 "FUSE 로그" \
    "로그가 사람이 읽을 수 있게 남는지" \
    "차단 동작 자체는 e2e 가 매번 본다. 로그 내용만 기계가 못 본다" \
    "약 2분"

if prepare_fixtures; then
    # §3 에서 이미 만들었으면 그대로 쓴다. --from 4 로 바로 들어온 경우엔 여기서 만든다.
    say "  재료: $FIXTURE_ROOT"

    # 로그에 [BLOCK] 줄이 남게 하려고 조건 없는 deny 를 하나 건다.
    # 정책은 백업 경로에 건다 — 마운트를 통해 걸면 F-1(setxattr 무검사) 경로를 타서
    # 지금 확인하려는 것과 무관한 변수가 끼어든다.
    setfattr -n user.cafs.policy -v "r_log|X|X|X|X|X|X|X|deny" \
        "$WORK_BACKING/01_기본/deny_대상.txt" 2>/dev/null

    say ""
    say "  로그를 만들려고 몇 가지 조작을 한다:"
    ls -A "$FIXTURE_ROOT/04_한글이름" >/dev/null 2>&1
    say "      · 한글 폴더 목록 조회      (op=readdir)"
    cat "$FIXTURE_ROOT/04_한글이름/한글파일.txt" >/dev/null 2>&1
    say "      · 한글 파일 읽기           (op=open)"
    cat "$FIXTURE_ROOT/01_기본/deny_대상.txt" >/dev/null 2>&1
    say "      · deny 파일 열기 시도      (op=open → [BLOCK], 여기서 막히는 게 정상)"
    say ""

    # 로그 위치. 데몬은 CAAFS_LOG_FILE 을 쓰고, 없으면 데몬을 띄운 디렉터리를 쓴다
    # (init_log_path(), fuse_passthrough.c). libfuse 가 chdir("/") 를 하므로
    # /proc/<pid>/cwd 는 항상 / 로 나온다 — 그걸 믿으면 안 된다.
    # test.sh 는 CAAFS_LOG_FILE 을 저장소 루트로 못 박아 둔다.
    FUSE_LOG="${CAAFS_LOG_FILE:-$REPO_ROOT/fuse_log.txt}"

    # '파일이 있냐' 로 보면 안 된다. 예전 실행이 남긴 파일이 조건을 통과해 버린다.
    # 데몬은 실행마다 로그를 새로 시작하므로(직전 것은 .1) 비어 있지 않으면
    # 이번 실행이 쓴 것이다. 경위는 트러블슈팅/2026-08-18_수동QA_로그항목_오판.md
    if [ -s "$FUSE_LOG" ]; then
        auto_result 4 "데몬이 로그를 쓰고 있다" "PASS" "$FUSE_LOG"
        note "이제 fuse_log.txt 를 볼 차례다" \
             "    tail -30 $FUSE_LOG"
    else
        auto_result 4 "데몬이 로그를 쓰고 있다" "FAIL" \
            "${FUSE_LOG} 가 없거나 비었다 — 데몬이 로그를 못 남기고 있다"
        note "로그를 못 남기고 있다" \
             "데몬이 로그 파일을 못 열면 stderr 에 한 줄 남긴다. 거기부터 본다:" \
             "    grep caafs $REPO_ROOT/.webui_test/logs/fuse.log" \
             "옛 잔존물이 남아 있을 수 있다 — 2026-08-18 이전에는 / 에 쌓였다:" \
             "    ls -l /fuse_log.txt"
    fi
    pause

    # 성공한 open·read 줄은 기본으로 안 남는다(CAAFS_LOG_SUCCESS=1 일 때만).
    # 그래서 항상 남는 [BLOCK] 줄로 기록·한글을 함께 확인한다.
    ask 4 "로그에 조작 기록이 남는다" \
        "위 명령으로 로그 끝부분을 본다" \
        "deny_대상.txt 의 [BLOCK] op=open 줄이 보인다" || true

    ask 4 "한글 파일명이 안 깨진다" \
        "같은 [BLOCK] 줄에서 'deny_대상.txt' 를 찾는다" \
        "이름이 그대로 읽힌다 (\\xEC\\x95\\x88 같은 게 아니라)" || true
else
    auto_result 4 "로그 확인" "SKIP" "$MOUNT 가 마운트돼 있지 않다"
fi
fi

# ===========================================================================
# 하드웨어 확인 — §5 부터는 실물 장치가 필요하다
# ===========================================================================
if [ "$ABORTED" -eq 0 ]; then
    printf '\n'
    hr
    printf '%s  여기까지가 하드웨어 없이 되는 범위다.%s\n' "$C_BOLD" "$C_RESET"
    hr
    say "  §5 부터는 실물이 필요하다 — WiFi 동글 / 블루투스 기기 / USB 메모리"
    say ""
    restore_tty
    printf '  하드웨어가 연결돼 있나?  %s[1]%s 예, 계속한다   %s[0]%s 아니오, 여기서 끝낸다 > ' \
        "$C_GREEN" "$C_RESET" "$C_DIM" "$C_RESET"
    read -r hw </dev/tty
    case "$hw" in
        1) HAS_HARDWARE=1 ;;
        *) HAS_HARDWARE=0
           say ""
           say "  하드웨어 항목을 건너뛰고 리포트를 낸다."
           ;;
    esac
fi

# ===========================================================================
# §5. 문맥 감지 (하드웨어)
# ===========================================================================
if [ "$ABORTED" -eq 0 ] && [ "$HAS_HARDWARE" -eq 1 ] && ! skip_section 5; then
section 5 "문맥 감지" \
    "감지기 5종이 진짜 하드웨어를 읽어내는지" \
    "자동 QA 는 가짜 문맥을 주입한다. 이 구간은 통째로 빠져 있다" \
    "약 15분 · WiFi 동글 + BT + USB"

# --- 감지기 사전 설정 -------------------------------------------------------
# 아래 항목들은 Detector_test.sh 가 실행 전에 해 주는 것들이다. test.sh run 은
# 하지 않으므로 여기서 상태만 확인하고 필요한 명령을 안내한다.
# (CHECK.sh 가 rfkill·동글·기본경로는 이미 봤다. 여기서는 그게 못 보는 것만 본다)

# USB 자동 절전. 켜져 있으면 BT 동글이 절전으로 들어가 스캔이 끊긴다.
# Detector_test.sh 가 bt_detector 를 띄우기 직전에 해제한다.
usb_power_file="/sys/bus/usb/devices/usb1/power/control"
if [ -r "$usb_power_file" ]; then
    usb_power="$(cat "$usb_power_file" 2>/dev/null)"
    if [ "$usb_power" = "on" ]; then
        auto_result 5 "USB 자동 절전 해제됨" "PASS" "usb1/power/control=on"
    else
        auto_result 5 "USB 자동 절전 해제됨" "FAIL" \
            "현재 '$usb_power' — BT 동글이 절전으로 끊길 수 있다"
        say "      해제: echo 'on' | sudo tee $usb_power_file"
    fi
else
    auto_result 5 "USB 자동 절전 해제됨" "SKIP" "$usb_power_file 없음"
fi

# 유선 인터페이스. Detector_test.sh 는 게이트웨이 데모를 위해 일부러 down 시키고
# cleanup 에서 되살린다. 이전 실행이 Ctrl+C 없이 죽었으면 down 인 채로 남는다.
wired_if="${CAAFS_WIRED_IF:-ens33}"
if ip link show "$wired_if" >/dev/null 2>&1; then
    wired_state="$(ip -br link show "$wired_if" 2>/dev/null | awk '{print $2}')"
    if [ "$wired_state" = "DOWN" ]; then
        auto_result 5 "유선 $wired_if 상태" "HOLD" \
            "DOWN — 게이트웨이 데모 중이면 정상, 아니면 이전 실행의 잔재다"
        say "      되살리기: sudo ip link set $wired_if up && sudo nmcli con up 'Wired connection 1'"
    else
        auto_result 5 "유선 $wired_if 상태" "PASS" "$wired_state"
    fi
else
    auto_result 5 "유선 $wired_if 상태" "SKIP" "인터페이스 없음 (CAAFS_WIRED_IF 로 지정 가능)"
fi

note "감지기까지 띄워야 한다" \
     "지금 webui 모드는 감지기를 안 띄운다. 둘 중 하나를 고른다:" \
     "" \
     "  ./test.sh stop && ./test.sh run     감지기 포함 전체 기동" \
     "  bash QA/tools/legacy/Detector_test.sh               데모용 (동글 핫스팟 + 유선 차단)" \
     "" \
     "QA/tools/legacy/Detector_test.sh 는 WiFi SSID·비밀번호를 직접 물어보고," \
     "동글 인터페이스명이 스크립트에 하드코딩돼 있다. 환경이 다르면" \
     "DONGLE 값을 먼저 고쳐야 한다. 끝낼 때는 Ctrl+C — 그래야 유선이 복구된다." \
     "" \
     "wifi_detector 는 sudo 로 떠야 한다(스캔 권한)."
pause

# 감지기가 안 떠 있으면 §5 는 물어볼 게 없다. webui 모드는 aggregator·FUSE·API·
# 프론트엔드만 띄운다 — 감지기는 없다. 그런데도 'aggregator TUI 를 본다' 를
# 물어보고 있었다. 없으면 묻지 말고 건너뛴다.
detector_count="$(pgrep -c -f 'detector/(wifi|bt|process|gateway|dev)_detector' 2>/dev/null || true)"
if [ "${detector_count:-0}" -gt 0 ]; then
    DETECTORS_UP=1
    auto_result 5 "감지기가 떠 있다" "PASS" "${detector_count}개"
else
    DETECTORS_UP=0
    auto_result 5 "감지기가 떠 있다" "SKIP" "감지기 프로세스가 없다"
    say ""
    say "  §5 나머지를 건너뛴다 — 물어봐야 답할 수 있는 게 없다."
    say "  위 명령으로 감지기를 띄운 뒤 이렇게 다시 들어온다:"
    say ""
    say "      bash QA/manual_qa.sh --from 5 --no-stack"
    say ""
fi


if [ "$DETECTORS_UP" -eq 1 ]; then
ask 5 "aggregator 5개 구역이 채워진다" \
    "aggregator TUI 를 본다" \
    "WiFi / BT / Gateway / Device / Process 에 값이 들어온다" || true

ask 5 "지운 행이 화면에 안 남는다" \
    "장치를 하나 뺀다" "목록이 줄면 이전 행이 화면에서 지워진다" \
    "유령 행이 남으면 D-5 회귀" || true

ask 5 "WiFi — 주변 AP 가 신호순 정렬" \
    "wifi_detector 출력을 본다" "AP 가 뜨고 신호 세기 순이다" || true

ask 5 "WiFi — 표시 개수 제한 확인" \
    "보이는 AP 개수를 세어본다" "몇 개에서 잘리는지 기록 (5개로 알려져 있다)" || true

ask 5 "BT — 기기를 켜면 MAC 이 뜬다" "" "MAC 이 목록에 나타난다" || true

ask 5 "Gateway — MAC 과 subnet 이 뜬다" "" "둘 다 값이 있다" || true

ask 5 "Gateway — VPN 을 켜면 tun0 이 바뀐다" \
    "VPN 연결" "tun0 상태가 바뀐다" || true

ask 5 "Device — USB 꽂고 빼기가 반영된다" \
    "USB 를 꽂았다 뺀다" "추가되고 사라진다" || true

ask 5 "Process — 실행 중 프로그램 경로가 뜬다" "" "경로가 목록에 나온다" || true

# --- 5-3. 이 절의 핵심 -------------------------------------------------------
note "여기부터가 §5 의 핵심이다" \
     "감지기 → aggregator 앞구간은 자동 QA 가 전혀 못 본다." \
     "아래 두 항목이 그 구간을 확인하는 유일한 지점이다."

ask 5 "WiFi 범위를 벗어나면 파일이 막힌다" \
    "WiFi 조건 정책을 걸고 해당 AP 범위를 벗어난다" \
    "파일이 실제로 막힌다" \
    "매번 하기 어려운 항목이다 — 못 했으면 f 가 아니라 h(보류)" || true

ask 5 "웹에서 만든 정책이 즉시 먹는다" \
    "웹 UI 에서 정책을 만들고 바로 마운트에서 그 파일을 연다" \
    "즉시 막힌다" \
    "발표에서 보여줄 바로 그 장면이고 자동 검증이 없다(K4). 반드시 확인할 것" || true
fi
fi

# ===========================================================================
# §6. USB 문맥 → 정책 도달 — 스크립트가 정책을 자동으로 만든다
# ===========================================================================
#
# 이 절의 목적은 하나다: **실물 USB 에서 온 device 문맥이 정책 판정까지 닿는가.**
# 매트릭스 K1 의 device 축이고, §5-3(WiFi 축)의 형제 항목이다.
#
#     udev → dev_detector → aggregator → shm → daemon 의 device_matches()
#           └──── 여기만 실물로 확인 가능 ────┘   └─ e2e 03 이 이미 본다 ─┘
#
# action 조합(deny/read_only/hide/show)은 e2e 03 이 가짜 문맥으로 전수 검증하므로
# 여기서 반복하지 않는다. deny 는 판정이 도달했음을 보이는 수단일 뿐이다.
# 차단 시 뜨는 팝업은 USB 와 무관한 별개 계층이라 §7-4 로 옮겼다.
if [ "$ABORTED" -eq 0 ] && [ "$HAS_HARDWARE" -eq 1 ] && ! skip_section 6; then
section 6 "USB 문맥 → 정책 도달" \
    "실물 USB 에서 온 device 문맥이 정책 판정까지 닿는지 (K1 의 device 축)" \
    "자동 QA 는 가짜 device 값을 주입한다. udev → detector → aggregator 앞구간이 빠져 있다" \
    "약 5분 · USB 필요"

say "  USB 를 꽂아라. 꽂았으면 Enter."
pause

# 정책의 device 필드는 와일드카드를 지원하지 않는다.
#   policy_eval.c 의 device_matches() 가 "device:<sub>:<model>:<serial>:<name>"
#   전체 문자열을 정확히 비교한다. 그래서 꽂힌 USB 의 실제 값을 알아내야 한다.
#   → API 에서 현재 문맥을 읽어 첫 장치로 정책 문자열을 조립한다.
device_cond=""
if command -v python3 >/dev/null 2>&1; then
    device_cond="$(python3 - "$API_PORT" <<'PY' 2>/dev/null
import json, sys, urllib.request

port = sys.argv[1]
try:
    with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/context", timeout=3) as response:
        context = json.load(response)
except Exception:
    sys.exit(1)

# 응답 구조가 버전마다 조금씩 다를 수 있어 넉넉하게 찾는다.
devices = context.get("devices") or context.get("Devices") or []
if isinstance(devices, dict):
    devices = devices.get("list") or []

for device in devices:
    if not isinstance(device, dict):
        continue
    subsystem = device.get("subsystem") or ""
    model     = device.get("model") or ""
    serial    = device.get("serial") or ""
    name      = device.get("name") or ""
    if subsystem or name:
        print(f"device:{subsystem}:{model}:{serial}:{name}")
        break
PY
)"
fi

if [ -n "$device_cond" ]; then
    say "  감지된 장치로 정책을 만든다:"
    say "      $device_cond"

    prepare_fixtures
    usb_target="06_USB차단/usb_대상.txt"

    # 9필드 정식 포맷. device 필드에만 조건을 넣고 나머지는 X(무제약).
    if setfattr -n user.cafs.policy \
            -v "r_usb|X|X|X|X|X|X|${device_cond}|deny" \
            "$WORK_BACKING/$usb_target" 2>/dev/null; then
        auto_result 6 "device 조건 정책 자동 생성" "PASS" "$usb_target"
        say ""
        say "  대상 파일: $FIXTURE_ROOT/$usb_target"
        say ""

        ask 6 "USB 를 꽂으면 device 조건 정책이 발동한다" \
            "USB 를 꽂은 채 위 파일을 cat 한다" \
            "Permission denied" \
            "가짜 문맥에서는 되는데 실물에서만 안 되면 앞구간(dev_detector/aggregator) 문제다" || true

        ask 6 "USB 를 빼면 다시 열린다" \
            "USB 를 뽑고 같은 파일을 cat" "정상적으로 읽힌다" \
            "장치 제거 이벤트가 문맥에 반영되지 않는 것 (C10)" || true

        ask 6 "USB 로 나간 파일에는 정책이 없다" \
            "위 파일을 USB 로 복사한 뒤 USB 쪽에서 getfattr -n user.cafs.policy" \
            "정책이 없다" \
            "FAT32 면 당연하다(xattr 미지원) — 결함이 아니라 매체 한계. 파일시스템을 같이 적어라" || true
    else
        auto_result 6 "device 조건 정책 자동 생성" "FAIL" "setfattr 실패"
    fi
else
    auto_result 6 "device 조건 정책 자동 생성" "SKIP" \
        "API 에서 장치를 못 읽었다 (API 미기동 또는 USB 미인식)"
    note "장치 정보를 못 읽었다" \
         "test.sh run 으로 dev_detector 까지 떠 있어야 하고," \
         "USB 가 실제로 인식돼야 한다. 확인 후 --from 6 으로 다시 돌려라."
fi
fi

# ===========================================================================
# §7. auto_run / auto_close — 정책은 스크립트가, 판정은 사람이
# ===========================================================================
if [ "$ABORTED" -eq 0 ] && [ "$HAS_HARDWARE" -eq 1 ] && ! skip_section 7; then
section 7 "auto_run / auto_close" \
    "USB 를 꽂으면 파일이 저절로 열리고, 빼면 닫히는지" \
    "실제 GUI 앱과 창이 필요하다. 자동화 불가" \
    "약 15분 · USB + X11"

# ⚠ external_app.py 는 반드시 src/ 안에서 실행해야 한다.
#   내부에서 "../include/caafs_socket.h" 를 상대경로로 읽기 때문에
#   저장소 루트에서 `python3 src/external_app.py` 로 띄우면 헤더를 못 찾는다.
#   (Run_All.sh 도 `cd src && python3 external_app.py` 로 띄운다)
#
#   auto_run 집행과 차단 팝업(§7-4) 둘 다 이 프로세스가 한다.
if [ "$IS_X11" -eq 1 ]; then
    note "auto_run 과 팝업을 둘 다 external_app.py 가 한다" \
         "DISPLAY 가 있는 다른 터미널에서 아래를 통째로 붙여넣어라:" \
         "" \
         "  cd $REPO_ROOT/src && \\" \
         "  CAAFS_DATA_ROOT=$BACKING \\" \
         "  CAAFS_CONTEXT_API=http://127.0.0.1:${API_PORT}/api/context \\" \
         "  python3 external_app.py" \
         "" \
         "cd src 를 빼먹으면 caafs_socket.h 를 못 찾고 죽는다."
    pause
fi

if [ "$IS_X11" -eq 0 ]; then
    auto_result 7 "auto_run / auto_close" "SKIP" "X11 세션이 아니다"
elif [ -z "${device_cond:-}" ]; then
    auto_result 7 "auto_run / auto_close" "SKIP" "§6 에서 장치 정보를 못 읽었다"
else
    prepare_fixtures
    auto_target="05_자동실행/자동실행_대상.txt"

    # auto_run + auto_close=true. 집행은 FUSE 데몬이 아니라 external_app.py 가 한다.
    if setfattr -n user.cafs.policy \
            -v "r_auto|X|X|X|X|X|X|${device_cond}|auto_run|true" \
            "$WORK_BACKING/$auto_target" 2>/dev/null; then
        auto_result 7 "auto_run 정책 자동 생성" "PASS" "$auto_target (auto_close=true)"
    else
        auto_result 7 "auto_run 정책 자동 생성" "FAIL" "setfattr 실패"
    fi

    say ""
    say "  대상 파일: $FIXTURE_ROOT/$auto_target"
    say "  이제 USB 를 뺐다 꽂았다 하면서 관찰하면 된다."
    say ""
    say "  주의: external_app.py 는 마운트를 주기적으로 재스캔한다."
    say "        정책을 방금 걸었으니 첫 반응까지 10초 정도 걸릴 수 있다."
    say ""

    ask 7 "USB 를 꽂으면 열린다" \
        "USB 를 꽂는다" "10초 이내에 대상 파일이 저절로 열린다" || true

    ask 7 "중복 실행되지 않는다" \
        "꽂은 채로 기다린다" "창이 계속 늘어나지 않는다" || true

    ask 7 "USB 를 빼면 그 창만 닫힌다" \
        "USB 를 뽑는다" "10초 이내에 그 창만 닫힌다" || true

    # 사람이 창 목록을 외울 수 없다. 뽑기 전후로 wmctrl -l 을 찍어 비교해 준다.
    # auto_close 가 자기 창만 닫았는지, pkill 폴백으로 남의 창까지 죽였는지
    # 이 목록 차이로 바로 보인다 (external_app.py:271 의 pkill -f <경로>).
    if command -v wmctrl >/dev/null 2>&1; then
        say ""
        say "  USB 를 꽂아 대상 파일이 열린 상태로 만든 뒤 Enter 를 눌러라."
        say "  (터미널·브라우저 같은 무관한 창도 몇 개 띄워 둔다)"
        pause
        wmctrl -l > "$WINDOWS_BEFORE" 2>/dev/null || true
        say "  창 $(wc -l < "$WINDOWS_BEFORE")개를 기록했다."
        say ""
        say "  이제 USB 를 뽑아라. 10초쯤 기다린 뒤 Enter."
        pause
        wmctrl -l > "$WINDOWS_AFTER" 2>/dev/null || true

        closed_windows="$(comm -23 \
            <(sort "$WINDOWS_BEFORE") <(sort "$WINDOWS_AFTER") 2>/dev/null || true)"
        if [ -z "$closed_windows" ]; then
            say "  닫힌 창이 없다."
        else
            say "  닫힌 창:"
            printf '%s
' "$closed_windows" | sed 's|^|      |'
        fi
        say ""
    fi

    ask 7 "무관한 창이 같이 죽지 않는다  ⚠ 가장 중요" \
        "위에 뜬 '닫힌 창' 목록을 본다" \
        "대상 파일을 연 창 하나만 있다 (없어도 통과 — 폴백 없이 넘어간 것)" \
        "터미널·브라우저 같은 무관한 창이 목록에 있으면 실패. pkill 폴백까지 내려간 것이다" || true

    # external_app.py 가 닫을 때마다 무엇으로 닫았는지 한 줄 찍는다(:275).
    #   closed via window 0x..   → 자기가 연 창을 정확히 지목해 닫았다 (정상)
    #   closed via process fallback → 창 추적 실패. pkill -f <파일경로> 로 내려갔다(:272)
    # 아래 두 항목은 그 줄을 같이 보고 판정해야 원인을 안다.
    note "external_app.py 터미널을 같이 봐라" \
         "USB 를 뺄 때 이런 줄이 나온다:" \
         "" \
         "    [auto_close] closed via window 0x02: /tmp/fuse_mount/.../자동실행_대상.txt" \
         "    [auto_close] closed via process fallback: ..." \
         "" \
         "process fallback 이면 창을 못 찾아 pkill 로 내려간 것이다."
    pause

    ask 7 "내가 먼저 연 창은 안 죽는다" \
        "같은 파일을 직접 먼저 열어둔 뒤 USB 를 꽂았다 뺀다" \
        "내가 연 창은 살아 있고, auto_run 이 연 창은 닫힌다" \
        "둘 다 남으면 실패 — auto_close 가 자기 창도 못 닫은 것이다. 위 [auto_close] 줄을 적어라" || true

    # 고친 gedit 문서 — D-Bus 로 저장한 뒤 그 탭만 닫는다 (매트릭스 H13, close_gedit_tab()).
    # 대상이 .txt 라 기본 앱이 gedit 다. 다른 파일(b)을 먼저 열어 두면 대상이 같은 창의
    # 탭으로 열리므로, "그 탭만 닫고 b 는 남기는지" 까지 한 번에 본다.
    say ""
    say "  다음 항목용 — 다른 텍스트 파일 하나를 gedit 로 먼저 열어 둔다 (정책 없는 파일):"
    say "      printf 'bbb\\n' > /tmp/caafs_qa_b.txt && gedit /tmp/caafs_qa_b.txt &"
    say ""

    ask 7 "고친 gedit 문서는 저장된 뒤 그 탭만 닫힌다" \
        "b 를 연 채 USB 를 꽂아 대상 파일이 같은 창의 탭으로 열리면 글자를 넣는다(저장 안 함) → 터미널을 클릭해 두고 USB 를 뽑는다" \
        "대상 탭만 저장·닫히고 b 는 남는다. 포커스가 터미널로 돌아온다. external_app 에 'gedit 저장됨' / 'gedit 탭 닫음'" \
        "대화상자 + 'gedit 저장 확인 안 됨' 이면 이탈 순간 쓰기 차단(알려진 한계). 그 줄도 없으면 xprop·gdbus·xdg-mime 설치와 .txt 기본 앱이 gedit 인지 확인 (H13)" || true

    ask 7 "뺐다 다시 꽂으면 또 열린다" \
        "USB 를 뽑았다가 다시 꽂는다" \
        "다시 열린다" \
        "창이 2개가 되는지 포커스만 가는지 같이 적어라" || true

    # xdg-open 은 확장자(MIME)로 앱을 고른다. 종류를 바꾸면 다른 앱이 뜬다.
    # LibreOffice 는 창 제목이 파일명과 달라 wmctrl 매칭이 자주 실패한다 —
    # 이 항목이 노리는 지점이 거기다.
    #
    # 파일은 사람이 갖다 놓고(빈 파일을 .pdf 로 만들면 Evince 가 안 연다),
    # 정책은 스크립트가 건다. 사람이 setfattr 을 칠 일은 없다.
    say ""
    say "  다른 확장자 파일을 이 폴더에 복사해라:"
    say ""
    say "      cp <아무 PDF>  $FIXTURE_ROOT/05_자동실행/"
    say "      cp <아무 ODT>  $FIXTURE_ROOT/05_자동실행/"
    say ""
    say "  찾기 귀찮으면 이런 게 시스템에 있다:"
    say "      find /usr/share -name '*.pdf' 2>/dev/null | head -3"
    say ""
    say "  복사했으면 Enter. 정책은 스크립트가 알아서 건다."
    pause

    ext_n=0
    ext_list=""
    for extra in "$WORK_BACKING/05_자동실행/"*; do
        [ -f "$extra" ] || continue
        case "$extra" in *자동실행_대상.txt) continue ;; esac
        getfattr -n user.cafs.policy "$extra" >/dev/null 2>&1 && continue
        ext_n=$((ext_n + 1))
        if setfattr -n user.cafs.policy \
                -v "r_auto_ext${ext_n}|X|X|X|X|X|X|${device_cond}|auto_run|true" \
                "$extra" 2>/dev/null; then
            ext_list="${ext_list}${ext_list:+, }$(basename "$extra")"
        fi
    done

    if [ "$ext_n" -eq 0 ]; then
        auto_result 7 "다른 확장자 파일에 정책 생성" "SKIP" "05_자동실행/ 에 추가된 파일이 없다"
    else
        auto_result 7 "다른 확장자 파일에 정책 생성" "PASS" "$ext_list"
        say ""
        say "  이제 USB 를 꽂았다 뺐다 하면서 세 파일이 다 열리고 닫히는지 본다."
        say ""
    fi

    ask 7 "확장자를 바꿔도 열리고 닫힌다" \
        "USB 를 꽂아 전부 열리는지 보고, 뺐을 때 전부 닫히는지 본다" \
        "정책을 건 파일이 전부 열리고, 전부 닫힌다" \
        "파일을 안 갖다 놨으면 h(보류). 특정 앱만 안 닫히면 그 앱 이름을 적어라 — wmctrl 창 매칭 실패다" || true
fi

# --- 7-4. 팝업 --------------------------------------------------------------
# auto_run 과는 별개 계층이다. 팝업은 external_app.py:454 show_popup() 이
# DENY/hide/read_only opcode 를 받아 띄우는 "ACCESS DENIED" 창이고, 그 opcode 는
# FUSE 데몬이 차단하는 순간 notify_external() 로 보낸다 (fuse_passthrough.c:579).
# 차단 사유가 시간이든 WiFi 든 USB 든 똑같이 뜬다 — 그래서 device_cond 에 의존하지 않는다.
if [ "$IS_X11" -eq 1 ]; then
    prepare_fixtures
    popup_target="01_기본/deny_대상.txt"

    # §4 에서 이미 걸었을 수 있지만 --from 7 로 바로 들어온 경우를 위해 다시 건다.
    if setfattr -n user.cafs.policy -v "r_popup|X|X|X|X|X|X|X|deny" \
            "$WORK_BACKING/$popup_target" 2>/dev/null; then
        auto_result 7 "팝업 확인용 deny 정책 자동 생성" "PASS" "$popup_target"
    else
        auto_result 7 "팝업 확인용 deny 정책 자동 생성" "FAIL" "setfattr 실패"
    fi

    say ""
    say "  대상 파일: $FIXTURE_ROOT/$popup_target"
    say ""

    ask 7 "deny 접근 시 팝업이 뜬다" \
        "위 파일을 파일 관리자나 앱으로 열어본다" \
        "'ACCESS DENIED' 창이 뜬다" \
        "안 뜨면 external_app.py 가 떠 있는지 확인 (H8 / E17 / K2)" || true

    ask 7 "read_only 쓰기 시에도 팝업이 뜬다" \
        "read_only 로 막힌 파일에 쓰기를 시도한다" \
        "같은 창이 뜨고 opcode 가 read_only_BLOCK 이다" || true

    ask 7 "팝업 문구에 정책명·경로가 한글 안 깨지고 나온다" \
        "위 창의 두 줄을 읽는다" \
        "[발동된 정책] 과 [타겟 경로] 가 그대로 읽힌다" || true
fi
fi

# ===========================================================================
# §8. Nautilus 연동
# ===========================================================================
if [ "$ABORTED" -eq 0 ] && [ "$HAS_HARDWARE" -eq 1 ] && ! skip_section 8; then
section 8 "Nautilus 연동" \
    "문맥이 바뀔 때 파일 관리자가 알아서 새로고침되는지" \
    "GNOME 파일 관리자 창을 사람이 봐야 한다" \
    "약 5분 · GNOME 필요"

ask 8 "자동 새로고침된다" \
    "파일 관리자로 $MOUNT 를 열어둔 채 문맥을 바꾼다" \
    "창이 저절로 갱신된다" || true

# 2026-08-18: 새로고침 신호를 최소 3초 간격으로 바꿨다
# (fuse_passthrough.c 의 REFRESH_MIN_INTERVAL_SEC). 그 전에는 0.2초마다 보냈다.
ask 8 "새로고침이 너무 잦지 않다" \
    "그 창에서 파일을 더블클릭해본다 (감지기가 떠 있어야 의미가 있다)" \
    "더블클릭이 씹히지 않는다" \
    "아직 씹히면 REFRESH_MIN_INTERVAL_SEC 을 더 늘리거나 받는 쪽에서도 막아야 한다" || true
fi

# ===========================================================================
# 정리 — 스택을 내리고 뒷정리가 됐는지 자동 확인
# ===========================================================================
if [ "$STACK_STARTED" -eq 1 ]; then
    printf '\n'
    hr
    say "  정리"
    hr

    # 파일 삭제 + test.sh stop 을 한 번에 한다.
    # 중단(Ctrl-C)했을 때 도는 것과 똑같은 함수다 — 정리 경로는 하나만 둔다.
    cleanup

    # 이 두 항목은 스택을 내린 뒤에만 확인할 수 있어 맨 마지막으로 옮겼다.
    if mount | grep -q "$MOUNT"; then
        auto_result "2-정리" "끄면 마운트가 사라진다" "FAIL" \
            "fusermount3 -u $MOUNT 로 수동 해제 필요"
    else
        auto_result "2-정리" "끄면 마운트가 사라진다" "PASS"
    fi

    # 5종 전부 본다. 예전에는 caafs_daemon 과 context_aggregator 만 세서
    # api_server / 프론트엔드 / external_app 이 남아 있어도 숫자에 안 잡혔다.
    leftover_names=""
    leftover_total=0
    for entry in \
        "caafs_daemon:caafs_daemon" \
        "context_aggregator:context_aggregator" \
        "api_server:src/backend/api_server.py" \
        "external_app:src/external_app.py" \
        "frontend:vite|npm run dev" \
        "detectors:detector/(wifi|bt|process|gateway|dev)_detector"
    do
        entry_name="${entry%%:*}"
        entry_pattern="${entry#*:}"
        entry_count="$(pgrep -c -f "$entry_pattern" 2>/dev/null || true)"
        if [ "${entry_count:-0}" -gt 0 ]; then
            leftover_total=$((leftover_total + entry_count))
            leftover_names="${leftover_names}${leftover_names:+, }${entry_name}(${entry_count})"
        fi
    done

    if [ "$leftover_total" -gt 0 ]; then
        auto_result "2-정리" "잔존 프로세스가 없다" "FAIL" \
            "${leftover_total}개 남음 — ${leftover_names} · ./test.sh stop 을 다시 돌린다"
    else
        auto_result "2-정리" "잔존 프로세스가 없다" "PASS"
    fi
fi

# ===========================================================================
# 리포트
# ===========================================================================
write_report

printf '\n'
printf '%s\n' "════════════════════════════════════════════════════════════"
printf ' %sCAAFS 수동 QA 결과%s   %s\n' "$C_BOLD" "$C_RESET" "$started_at"
printf '%s\n' "════════════════════════════════════════════════════════════"
printf ' 통과 %s%d%s / 실패 %s%d%s / 보류 %s%d%s / 건너뜀 %s%d%s\n' \
    "$C_GREEN" "$pass_count" "$C_RESET" \
    "$C_RED" "$fail_count" "$C_RESET" \
    "$C_YELLOW" "$hold_count" "$C_RESET" \
    "$C_DIM" "$skip_count" "$C_RESET"
[ "$ABORTED" -eq 1 ] && printf ' %s중간에 중단됨 — 여기까지만 기록됐다%s\n' "$C_YELLOW" "$C_RESET"
printf '%s\n' "────────────────────────────────────────────────────────────"
printf ' 리포트: %s\n' "$REPORT"
printf '%s\n' "════════════════════════════════════════════════════════════"

# 실패가 있으면 0이 아닌 종료 코드 — 보류는 영향을 주지 않는다(자동 QA 의 KNOWN-FAIL 과 같은 취급)
[ "$fail_count" -gt 0 ] && exit 1
exit 0
