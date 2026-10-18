#!/usr/bin/env bash
#
# qa_lib.sh — e2e 시나리오 공통 함수
#
# 각 e2e 스크립트 맨 위에서 source 해서 쓴다.
#
#     source "$(dirname "${BASH_SOURCE[0]}")/../tools/qa_lib.sh"
#     qa_init "02_wifi_deny_hide" "WiFi 조건 deny + hide"
#     qa_setup
#     ...
#     qa_report
#
# 격리 방식 (계획서 §5.3 Q1)
#     마운트 지점   mktemp -d              매 실행 새로 생성, 끝나면 제거
#     백업 경로     /tmp/fuse_root         고정 (소스 수정 안 함)
#     작업 범위     /tmp/fuse_root/.qa_$$/ ← 이 하위에서만 만들고 지운다
#
# set -e 는 쓰지 않는다 — assert 가 실패해도 나머지 케이스를 계속 돌려야
# 한 번 실행으로 실패 목록 전체를 볼 수 있다.

set -uo pipefail

# ===========================================================================
# 경로와 전역 상태
# ===========================================================================
QA_LIB_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
QA_ROOT="$(cd "$QA_LIB_DIR/../.." && pwd)"

QA_BACKING="${CAAFS_ROOT_DIR:-/tmp/fuse_root}"   # 소스에 하드코딩된 값과 같아야 한다
QA_MOUNT=""                                       # qa_setup 에서 mktemp -d
QA_WORKNAME=".qa_$$"                              # PID 로 구분 — 동시 실행해도 안 겹침
QA_WORK=""                                        # 백업 쪽 작업 디렉터리
QA_VIEW=""                                        # 마운트 쪽 작업 디렉터리
QA_ARTIFACTS=""
QA_DAEMON_PID=""
QA_POLICY_GENERATION_FILE=""

QA_NAME=""
QA_TITLE=""
QA_CASE=""
QA_CASE_NUM=""

QA_PASS=0
QA_FAIL=0
QA_KNOWN=0
QA_FIXED=0
QA_EXPECT_FAIL=""
QA_FAIL_DETAIL=()
QA_FIXED_LIST=()

QA_ONLY=""        # --only N 으로 특정 케이스만 실행

# ===========================================================================
# 출력
# ===========================================================================
qa_hr()    { printf '%s\n' "------------------------------------------------------------"; }
qa_title() { printf '\n== %s — %s\n' "$QA_NAME" "$QA_TITLE"; }
qa_info()  { printf '   %s\n' "$*"; }

qa_case() {
    QA_CASE="$*"
    # "2. 설명" 형태에서 앞의 번호를 뽑아 둔다 (실패 시 재현 명령에 쓴다).
    QA_CASE_NUM="${QA_CASE%%.*}"
    printf '\n [케이스] %s\n' "$QA_CASE"
}

# 특정 케이스만 돌릴지 판단한다. e2e 스크립트에서 이렇게 쓴다.
#     if qa_should_run 2; then
#         qa_case "2. ..."
#         ...
#     fi
qa_should_run() {
    [ -z "$QA_ONLY" ] && return 0
    [ "$QA_ONLY" = "$1" ] && return 0
    return 1
}

# ===========================================================================
# 초기화 · 정리
# ===========================================================================
# qa_init <스크립트 이름> <설명> ["$@"]
qa_init() {
    QA_NAME="$1"
    shift
    QA_TITLE="${1:-}"
    [ $# -gt 0 ] && shift

    # 남은 것은 스크립트가 그대로 넘긴 명령행 인자다.
    while [ $# -gt 0 ]; do
        case "$1" in
            --only)
                shift
                QA_ONLY="${1:-}"
                ;;
            *)
                printf '[경고] 알 수 없는 인자: %s\n' "$1" >&2
                ;;
        esac
        [ $# -gt 0 ] && shift
    done

    QA_ARTIFACTS="$QA_ROOT/QA/.artifacts/$QA_NAME"
    QA_POLICY_GENERATION_FILE="$QA_ARTIFACTS/policy-generation"
    rm -rf "$QA_ARTIFACTS"
    mkdir -p "$QA_ARTIFACTS"
    qa_title
    [ -n "$QA_ONLY" ] && qa_info "케이스 $QA_ONLY 만 실행한다"
    return 0
}

qa_require() {
    local missing=0
    for cmd in "$@"; do
        if ! command -v "$cmd" >/dev/null 2>&1; then
            printf '[중단] 필요한 명령이 없습니다: %s\n' "$cmd" >&2
            missing=1
        fi
    done
    [ "$missing" -eq 0 ] || exit 3
}

qa_setup() {
    qa_require mktemp getfattr setfattr python3

    if [ ! -x "$QA_ROOT/caafs_daemon" ]; then
        printf '[중단] caafs_daemon 이 없습니다. 먼저 빌드하세요: make\n' >&2
        exit 3
    fi

    # aggregator 가 떠 있으면 fake_context 가 무력해진다 (둘 다 공유 메모리 writer).
    if command -v pgrep >/dev/null 2>&1 && pgrep -x context_aggregator >/dev/null 2>&1; then
        printf '[중단] context_aggregator 가 실행 중입니다. 먼저 종료하세요.\n' >&2
        exit 3
    fi

    # 데몬은 시작할 때(caf_init) 한 번만 공유 메모리에 붙는다 — 그때 객체가 없으면
    # 끝까지 문맥 없음이라 문맥 조건 줄이 전부 CONTEXT_TIMEOUT 으로 막힌다(N27).
    # 단독 실행에서도 붙도록 데몬보다 먼저 빈 문맥을 만들어 둔다.
    # 실패를 넘기면 위 증상이 원인 모르게 재현되므로 여기서 중단한다.
    if ! python3 "$QA_LIB_DIR/fake_context.py" --clear >/dev/null 2>&1; then
        printf '[중단] 공유 메모리를 만들 수 없습니다 (fake_context.py --clear 실패).\n' >&2
        printf '       확인: python3 %s/fake_context.py --clear\n' "$QA_LIB_DIR" >&2
        exit 3
    fi

    # 백업 디렉터리는 소스에 고정돼 있으므로 그 하위에만 우리 폴더를 만든다.
    if ! mkdir -p "$QA_BACKING" 2>/dev/null; then
        printf '[중단] %s 를 만들 수 없습니다.\n' "$QA_BACKING" >&2
        exit 3
    fi
    if [ ! -w "$QA_BACKING" ]; then
        printf '[중단] %s 에 쓸 수 없습니다 (다른 사용자 소유일 수 있음).\n' "$QA_BACKING" >&2
        printf '       확인: ls -ld %s\n' "$QA_BACKING" >&2
        exit 3
    fi

    QA_WORK="$QA_BACKING/$QA_WORKNAME"
    rm -rf "$QA_WORK"
    mkdir -p "$QA_WORK"

    QA_MOUNT="$(mktemp -d /tmp/caafs_qa_mount_XXXXXX)"
    QA_VIEW="$QA_MOUNT/$QA_WORKNAME"

    # 무슨 일이 있어도 언마운트한다.
    trap qa_teardown EXIT INT TERM

    # sudo 없이 띄운다 — 데몬이 우리 권한으로 돌면 allow_other 가 필요 없고
    # 백업 파일 소유자도 우리가 된다. QA_USE_SUDO=1 로 강제할 수 있다.
    local launcher=()
    [ "${QA_USE_SUDO:-0}" = "1" ] && launcher=(sudo)

    # fuse_log.txt 위치를 CAAFS_LOG_FILE 로 못 박는다.
    # 데몬은 시작 시점의 디렉터리를 기본값으로 쓰는데(init_log_path()),
    # 예전에는 libfuse 의 chdir("/") 때문에 cd 를 걸어도 / 로 새 나갔다
    # — 트러블슈팅/2026-08-18_fuse_log가_루트에_쌓인다.md
    (
        cd "$QA_ARTIFACTS" || exit 1
        # env 로 넘긴다 — sudo 는 기본적으로 환경변수를 지운다
        exec "${launcher[@]}" env CAAFS_LOG_FILE="$QA_ARTIFACTS/fuse_log.txt" \
            CAAFS_POLICY_GENERATION_FILE="$QA_POLICY_GENERATION_FILE" \
            "$QA_ROOT/caafs_daemon" "$QA_MOUNT" -f -s
    ) >"$QA_ARTIFACTS/daemon.log" 2>&1 &
    QA_DAEMON_PID=$!

    local waited=0
    while ! mountpoint -q "$QA_MOUNT" 2>/dev/null; do
        sleep 0.3
        waited=$((waited + 1))
        if [ "$waited" -ge 40 ]; then     # 약 12초
            printf '[중단] FUSE 마운트 실패. 로그: %s/daemon.log\n' "$QA_ARTIFACTS" >&2
            exit 3
        fi
    done

    mkdir -p "$QA_WORK"                    # 마운트 후에도 백업 쪽 폴더가 있어야 한다
    qa_info "마운트 $QA_MOUNT  →  백업 $QA_WORK"
}

qa_teardown() {
    trap - EXIT INT TERM

    if [ -n "$QA_MOUNT" ] && mountpoint -q "$QA_MOUNT" 2>/dev/null; then
        fusermount3 -u "$QA_MOUNT" 2>/dev/null \
            || fusermount -u "$QA_MOUNT" 2>/dev/null \
            || umount "$QA_MOUNT" 2>/dev/null \
            || printf '[경고] 언마운트 실패: %s\n' "$QA_MOUNT" >&2
    fi

    if [ -n "$QA_DAEMON_PID" ] && kill -0 "$QA_DAEMON_PID" 2>/dev/null; then
        kill -TERM "$QA_DAEMON_PID" 2>/dev/null
        sleep 0.3
        kill -KILL "$QA_DAEMON_PID" 2>/dev/null
    fi

    # 우리가 만든 것만 지운다. $QA_BACKING 전체는 절대 건드리지 않는다.
    [ -n "$QA_WORK" ] && [ -d "$QA_WORK" ] && rm -rf "$QA_WORK"
    [ -n "$QA_MOUNT" ] && [ -d "$QA_MOUNT" ] && rmdir "$QA_MOUNT" 2>/dev/null
}

# ===========================================================================
# 문맥 조작
# ===========================================================================
# 예) qa_context --wifi AA:BB:CC:DD:EE:FF
#     qa_context --clear
qa_context() {
    printf '\n$ fake_context.py %s\n' "$*" >>"$QA_ARTIFACTS/context.log"
    python3 "$QA_LIB_DIR/fake_context.py" "$@" >>"$QA_ARTIFACTS/context.log" 2>&1
    local status=$?
    if [ "$status" -ne 0 ]; then
        printf '[중단] 문맥 주입 실패 (%s). 로그: %s/context.log\n' "$*" "$QA_ARTIFACTS" >&2
        tail -20 "$QA_ARTIFACTS/context.log" >&2
        exit 3
    fi
}

# ===========================================================================
# 파일 · 정책 준비 (전부 백업 쪽에 직접 만든다 — 마운트를 거치지 않는다)
# ===========================================================================
#
# 왜 마운트를 안 거치나
#   마운트를 통해 만들면 FUSE 데몬이 정책을 평가한다. 그런데 지금 하려는 건
#   "테스트 재료를 준비하는 것"이지 "정책을 시험하는 것"이 아니다.
#   deny 폴더 안에 파일을 만들려다 준비 단계에서 막히면 곤란하다.
#
#   준비는 뒷문(백업 경로)으로, 검증은 앞문(마운트)으로 — 이게 기본 구도다.
#
#       qa_mkfile / qa_set_policy   →  $QA_WORK  (백업, 뒷문)
#       qa_assert_*                 →  $QA_VIEW  (마운트, 앞문)

qa_mkdir() { mkdir -p "$QA_WORK/$1"; }

qa_mkfile() {
    local relative_path="$1"
    local content="${2:-data}"
    mkdir -p "$(dirname "$QA_WORK/$relative_path")"
    printf '%s' "$content" >"$QA_WORK/$relative_path"
}

# 정책 여러 줄은 개행으로 이어 붙인다.
#   qa_set_policy secret/report.pdf 'r1|X|X|X|X|X|X|X|deny'
#   qa_set_policy both.txt 'r1|X|X|show' 'r2|X|X|deny'
#
# 정책 문자열 필드 (정식 9필드, option 까지 쓰면 10필드)
#
#     1 rule_id    2 start    3 end       4 wifi     5 bt
#     6 process    7 network  8 device    9 action   10 option
#
#   X 또는 빈 값 = "제약 없음". 조건들은 전부 AND 로 묶인다.
#   option 은 deny 면 hide, auto_run 이면 auto_close 를 뜻한다.
#
#   예) r1|X|X|AA:BB:CC:DD:EE:FF|X|X|X|X|deny|true
#         → wifi 조건만 걸고 나머지는 무제약, deny + hide
#
# ⚠ 필드 수를 아무렇게나 줄이면 안 된다
#   policy_eval.c 는 4 / 6 / 7 / 8 / 9 / 10 필드만 파싱한다. **5필드는 없다.**
#   5필드를 주면 에러가 아니라 4필드 분기로 조용히 떨어져 뒤쪽이 통째로 버려진다.
#
#       r1|X|X|deny|true   →  action="deny", option=버려짐  →  hide 가 사라진다
#
#   2026-08-14 에 05_folder_hide_rule.sh 가 이걸로 3건 실패했다.
#   조건을 안 쓸 거면 4필드(`r1|X|X|deny`)로 줄이거나, 옵션이 필요하면
#   9/10필드를 다 쓴다. 애매하면 10필드로 쓰는 게 항상 안전하다.
qa_publish_policy_generation() {
    local state="$1" token="$2" temporary_path
    temporary_path="$(mktemp "${QA_POLICY_GENERATION_FILE}.XXXXXX")" || return 1
    if ! printf '%s:%s\n' "$state" "$token" >"$temporary_path" ||
            ! chmod 0644 "$temporary_path" ||
            ! mv -f "$temporary_path" "$QA_POLICY_GENERATION_FILE"; then
        rm -f "$temporary_path"
        return 1
    fi
}

qa_set_policy() {
    local relative_path="$1"; shift
    local blob="" token status
    for line in "$@"; do
        blob="${blob}${line}"$'\n'
    done
    blob="${blob%$'\n'}"
    token="qa-$$-${RANDOM}-$(date +%s%N)"
    qa_publish_policy_generation UPDATING "$token" || return 1
    if setfattr -n user.cafs.policy -v "$blob" "$QA_WORK/$relative_path"; then
        qa_publish_policy_generation COMMITTED "$token"
        return $?
    else
        status=$?
    fi
    qa_publish_policy_generation ABORTED "$token" || true
    return "$status"
}

qa_backing_path() { printf '%s/%s' "$QA_WORK" "$1"; }
qa_view_path()    { printf '%s/%s' "$QA_VIEW" "$1"; }

# ===========================================================================
# 판정 집계
# ===========================================================================
#
# 판정은 네 가지다. qa_known_fail 로 감쌌는지 여부에 따라 뜻이 뒤집힌다.
#
#                      그냥 호출           qa_known_fail 로 감쌈
#     qa_pass   →      ✓ PASS              ★ FIXED   ("결함이 고쳐졌다!")
#     qa_fail   →      ✗ FAIL              ~ KNOWN-FAIL ("예상된 실패")
#
# 종료 코드에 영향을 주는 건 ✗ FAIL 하나뿐이다.
# 그래서 "FAIL 0 이면 통과"이고, KNOWN-FAIL 이 몇 개든 초록불이다.

qa_pass() {
    if [ -n "$QA_EXPECT_FAIL" ]; then
        QA_FIXED=$((QA_FIXED + 1))
        QA_FIXED_LIST+=("$QA_EXPECT_FAIL  ($QA_NAME / $QA_CASE)")
        printf '  ★ FIXED %s — %s\n' "$QA_EXPECT_FAIL" "$1"
        printf '    이 결함은 고쳐졌습니다. qa_known_fail 래퍼를 벗기세요.\n'
    else
        QA_PASS=$((QA_PASS + 1))
        printf '  ✓ %s\n' "$1"
    fi
}

# qa_fail <한 줄 요약> <기대> <실제> <관련 소스>
qa_fail() {
    local summary="$1" expected="$2" actual="$3" source_hint="${4:-}"

    if [ -n "$QA_EXPECT_FAIL" ]; then
        QA_KNOWN=$((QA_KNOWN + 1))
        printf '  ~ KNOWN-FAIL %s — %s (예상된 실패)\n' "$QA_EXPECT_FAIL" "$summary"
        return
    fi

    QA_FAIL=$((QA_FAIL + 1))
    printf '  ✗ %s\n' "$summary"
    printf '      기대: %s\n' "$expected"
    printf '      실제: %s\n' "$actual"

    QA_FAIL_DETAIL+=(
"[FAIL] $QA_NAME  케이스: $QA_CASE
   검증      : $summary
   기대      : $expected
   실제      : $actual
   재현      : bash QA/e2e/${QA_NAME}.sh${QA_CASE_NUM:+ --only $QA_CASE_NUM}
   관련 소스 : ${source_hint:-(미지정)}
   fuse 로그 : QA/.artifacts/$QA_NAME/fuse_log.txt"
    )
}

# 알려진 결함을 감싼다. 실패해도 FAIL 로 세지 않고, 통과하면 FIXED 로 알린다.
#   qa_known_fail "F-1" qa_assert_setxattr_denied keep.txt
#
# 왜 이런 게 필요한가
#   "지금은 고장났다"는 사실 자체를 테스트로 박아두기 위해서다.
#   그냥 지우면 아무도 안 보게 되고, 그냥 FAIL 로 두면 매번 빨간불이라
#   사람이 무시하기 시작한다. 둘 다 나쁘다.
#
#   감싸두면 누군가 결함을 고치는 순간 ★ FIXED 로 알려준다.
#   그때 이 래퍼를 벗기고 매트릭스 상태를 갱신하면 된다.
qa_known_fail() {
    local defect_id="$1"; shift
    QA_EXPECT_FAIL="$defect_id"
    "$@"
    QA_EXPECT_FAIL=""
}

# ===========================================================================
# 단언 (assert) — 인자는 전부 작업 디렉터리 기준 상대 경로
# ===========================================================================

# "목록에 있다" = ls -A <부모> 출력의 각 행에 이름이 나타난다
qa_assert_visible() {
    local relative_path="$1"
    local parent_view base listing
    parent_view="$(dirname "$(qa_view_path "$relative_path")")"
    base="$(basename "$relative_path")"
    listing="$(ls -A "$parent_view" 2>/dev/null)"

    if printf '%s\n' "$listing" | grep -Fxq -- "$base"; then
        qa_pass "목록에 보임: $relative_path"
    else
        qa_fail "목록에 보여야 함: $relative_path" \
                "ls -A 출력에 '$base' 가 있어야 한다" \
                "없음 (출력: $(printf '%s' "$listing" | tr '\n' ' '))" \
                "src/fuse_passthrough.c:829  caf_readdir hide 판정"
    fi
}

qa_assert_hidden() {
    local relative_path="$1"
    local parent_view base listing
    parent_view="$(dirname "$(qa_view_path "$relative_path")")"
    base="$(basename "$relative_path")"
    listing="$(ls -A "$parent_view" 2>/dev/null)"

    if printf '%s\n' "$listing" | grep -Fxq -- "$base"; then
        qa_fail "목록에서 숨겨져야 함: $relative_path" \
                "ls -A 출력에 '$base' 가 없어야 한다" \
                "보임 (출력: $(printf '%s' "$listing" | tr '\n' ' '))" \
                "src/fuse_passthrough.c:829  caf_readdir hide 판정"
    else
        qa_pass "목록에서 숨겨짐: $relative_path"
    fi
}

# "열린다" = cat 종료 코드 0. 기대 내용을 주면 내용까지 비교한다.
qa_assert_readable() {
    local relative_path="$1" expected_content="${2:-}"
    local output status
    output="$(cat "$(qa_view_path "$relative_path")" 2>&1)"
    status=$?

    if [ "$status" -ne 0 ]; then
        qa_fail "읽을 수 있어야 함: $relative_path" \
                "cat 종료 코드 0" \
                "종료 코드 $status / $output" \
                "src/fuse_passthrough.c:1063  caf_open 정책 검사"
        return
    fi

    if [ -n "$expected_content" ] && [ "$output" != "$expected_content" ]; then
        qa_fail "읽은 내용이 다름: $relative_path" \
                "'$expected_content'" \
                "'$output'" \
                "src/fuse_passthrough.c  caf_read"
        return
    fi

    qa_pass "읽기 성공: $relative_path"
}

# "열리지 않는다" = cat 종료 코드 0 이 아니고 표준에러에 Permission denied
qa_assert_denied() {
    local relative_path="$1"
    local output status
    output="$(cat "$(qa_view_path "$relative_path")" 2>&1)"
    status=$?

    if [ "$status" -eq 0 ]; then
        qa_fail "차단되어야 함: $relative_path" \
                "cat 종료 코드 1 + Permission denied" \
                "종료 코드 0 (열렸다)" \
                "src/fuse_passthrough.c:1063  caf_open / :482 resolve_policy"
    elif printf '%s' "$output" | grep -qi 'permission denied'; then
        qa_pass "차단됨: $relative_path"
    elif printf '%s' "$output" | grep -qi 'no such file' \
         && [ -e "$(qa_backing_path "$relative_path")" ]; then
        # hide 계열(deny+hide) 은 caf_getattr 이 -ENOENT 로 답한다(E15).
        # 백업에는 파일이 실제로 있으므로, 마운트 쪽 ENOENT 는 "없어서" 가 아니라
        # "숨겨서 막았다" 는 뜻이다. EACCES 만 통과로 세면 이걸 회귀로 오인한다.
        qa_pass "차단됨(hide → ENOENT): $relative_path"
    else
        qa_fail "차단 사유가 다름: $relative_path" \
                "Permission denied(EACCES) 또는 hide 로 인한 ENOENT" \
                "$output" \
                "src/fuse_passthrough.c:1063  caf_open"
    fi
}

qa_assert_write_ok() {
    local relative_path="$1"
    local output status
    output="$(printf 'x' >>"$(qa_view_path "$relative_path")" 2>&1)"
    status=$?

    if [ "$status" -eq 0 ]; then
        qa_pass "쓰기 성공: $relative_path"
    else
        qa_fail "쓸 수 있어야 함: $relative_path" \
                "종료 코드 0" \
                "종료 코드 $status / $output" \
                "src/fuse_passthrough.c:1164  caf_write"
    fi
}

qa_assert_write_denied() {
    local relative_path="$1"
    local size_before size_after output status
    size_before="$(stat -c %s "$(qa_backing_path "$relative_path")" 2>/dev/null || echo -1)"
    output="$(printf 'x' >>"$(qa_view_path "$relative_path")" 2>&1)"
    status=$?
    size_after="$(stat -c %s "$(qa_backing_path "$relative_path")" 2>/dev/null || echo -1)"

    if [ "$status" -eq 0 ]; then
        qa_fail "쓰기가 차단되어야 함: $relative_path" \
                "종료 코드 1 + Permission denied" \
                "종료 코드 0 (써졌다)" \
                "src/fuse_passthrough.c:1164  caf_write"
    elif [ "$size_before" != "$size_after" ]; then
        qa_fail "차단됐는데 파일이 변함: $relative_path" \
                "크기 $size_before 유지" \
                "크기 $size_after" \
                "src/fuse_passthrough.c:1164  caf_write"
    else
        qa_pass "쓰기 차단됨: $relative_path"
    fi
}

# 생성 · 삭제 계열
qa_assert_mkdir_denied() {
    local relative_path="$1" output status
    output="$(mkdir "$(qa_view_path "$relative_path")" 2>&1)"
    status=$?
    if [ "$status" -eq 0 ]; then
        qa_fail "mkdir 이 차단되어야 함: $relative_path" \
                "종료 코드 1" "종료 코드 0 (만들어졌다)" \
                "src/fuse_passthrough.c:868  caf_mkdir"
    else
        qa_pass "mkdir 차단됨: $relative_path"
    fi
}

qa_assert_unlink_denied() {
    local relative_path="$1" output status
    output="$(rm -f "$(qa_view_path "$relative_path")" 2>&1)"
    status=$?
    if [ "$status" -eq 0 ] && [ ! -e "$(qa_backing_path "$relative_path")" ]; then
        qa_fail "삭제가 차단되어야 함: $relative_path" \
                "종료 코드 1 + 파일 유지" "삭제됨" \
                "src/fuse_passthrough.c:968  caf_unlink"
    else
        qa_pass "삭제 차단됨: $relative_path"
    fi
}

qa_assert_rename_denied() {
    local from_path="$1" to_path="$2" output status
    output="$(mv "$(qa_view_path "$from_path")" "$(qa_view_path "$to_path")" 2>&1)"
    status=$?
    if [ "$status" -eq 0 ]; then
        qa_fail "이동이 차단되어야 함: $from_path" \
                "종료 코드 1" "종료 코드 0 (이동됐다)" \
                "src/fuse_passthrough.c:990  caf_rename"
    else
        qa_pass "이동 차단됨: $from_path"
    fi
}

qa_assert_rename_ok() {
    local from_path="$1" to_path="$2" output status
    output="$(mv "$(qa_view_path "$from_path")" "$(qa_view_path "$to_path")" 2>&1)"
    status=$?
    if [ "$status" -eq 0 ]; then
        qa_pass "이동 성공: $from_path → $to_path"
    else
        qa_fail "이동할 수 있어야 함: $from_path" \
                "종료 코드 0" "종료 코드 $status / $output" \
                "src/fuse_passthrough.c:990  caf_rename"
    fi
}

# 정책 xattr 존재 여부 — 백업 쪽에서 확인한다
qa_assert_policy_present() {
    local relative_path="$1"
    if getfattr -n user.cafs.policy "$(qa_backing_path "$relative_path")" >/dev/null 2>&1; then
        qa_pass "정책이 남아 있음: $relative_path"
    else
        qa_fail "정책이 남아 있어야 함: $relative_path" \
                "getfattr 성공" "속성 없음" \
                "정책은 파일 자신의 xattr 에 저장된다"
    fi
}

qa_assert_policy_absent() {
    local relative_path="$1"
    if getfattr -n user.cafs.policy "$(qa_backing_path "$relative_path")" >/dev/null 2>&1; then
        qa_fail "정책이 없어야 함: $relative_path" \
                "속성 없음" "정책이 있음" \
                "cp 는 기본적으로 xattr 을 복사하지 않는다"
    else
        qa_pass "정책 없음: $relative_path"
    fi
}

# 마운트를 통해 정책 xattr 을 지울 수 있는지 — 결함 F-1 확인용
qa_assert_setxattr_denied() {
    local relative_path="$1" output status
    output="$(setfattr -x user.cafs.policy "$(qa_view_path "$relative_path")" 2>&1)"
    status=$?
    if [ "$status" -eq 0 ]; then
        qa_fail "마운트를 통한 정책 삭제가 차단되어야 함: $relative_path" \
                "종료 코드 1 + Permission denied" \
                "종료 코드 0 (정책이 지워졌다)" \
                "src/fuse_passthrough.c:1430  caf_removexattr (정책 검사 없음)"
    else
        qa_pass "정책 삭제 차단됨: $relative_path"
    fi
}

# 마운트에서 정책 xattr 이 안 보이는지 — 읽기(-n)와 목록(-d) 둘 다 (2026-09-30 추가, 매트릭스 E32)
# 정책 조건(BSSID·MAC·방 지문)은 위치 정보라 마운트 사용자에게 숨긴다
qa_assert_policy_hidden_from_view() {
    local relative_path="$1" view read_status listing
    view="$(qa_view_path "$relative_path")"
    getfattr -n user.cafs.policy "$view" >/dev/null 2>&1
    read_status=$?
    listing="$(getfattr -d -m - "$view" 2>/dev/null)"
    if [ "$read_status" -eq 0 ]; then
        qa_fail "마운트에서 정책을 읽을 수 없어야 함: $relative_path" \
                "getfattr 실패(속성 없음)" "읽힘" \
                "src/fuse_passthrough.c  caf_getxattr (정책 이름이면 -ENODATA)"
    elif printf '%s' "$listing" | grep -q 'user\.cafs\.policy'; then
        qa_fail "마운트의 속성 목록에 정책이 없어야 함: $relative_path" \
                "목록에 없음" "목록에 있음" \
                "src/fuse_passthrough.c  caf_listxattr (정책 이름을 거른다)"
    else
        qa_pass "마운트에서 정책이 안 보임: $relative_path"
    fi
}

# ===========================================================================
# 결과 보고
# ===========================================================================
qa_report() {
    printf '\n'
    qa_hr
    printf ' %s  PASS %d / FAIL %d / KNOWN-FAIL %d / FIXED %d\n' \
        "$QA_NAME" "$QA_PASS" "$QA_FAIL" "$QA_KNOWN" "$QA_FIXED"
    qa_hr

    if [ "${#QA_FAIL_DETAIL[@]}" -gt 0 ]; then
        printf '\n'
        for detail in "${QA_FAIL_DETAIL[@]}"; do
            printf '%s\n\n' "$detail"
        done
    fi

    if [ "${#QA_FIXED_LIST[@]}" -gt 0 ]; then
        printf '\n ★ FIXED %d건 — KNOWN-FAIL 표시를 지울 것\n' "$QA_FIXED"
        for item in "${QA_FIXED_LIST[@]}"; do
            printf '   %s\n' "$item"
        done
        printf '\n'
    fi

    # run_qa.sh 가 모아 읽을 집계 파일
    {
        printf 'NAME=%s\n' "$QA_NAME"
        printf 'PASS=%d\n'  "$QA_PASS"
        printf 'FAIL=%d\n'  "$QA_FAIL"
        printf 'KNOWN=%d\n' "$QA_KNOWN"
        printf 'FIXED=%d\n' "$QA_FIXED"
    } >"$QA_ARTIFACTS/result.txt"

    if [ "${#QA_FAIL_DETAIL[@]}" -gt 0 ]; then
        printf '%s\n\n' "${QA_FAIL_DETAIL[@]}" >"$QA_ARTIFACTS/failures.txt"
    fi

    # KNOWN-FAIL 은 종료 코드에 영향을 주지 않는다 (계획서 §5.3 Q2)
    [ "$QA_FAIL" -eq 0 ]
}
