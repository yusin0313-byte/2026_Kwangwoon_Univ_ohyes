#!/usr/bin/env bash
# ===========================================================================
# auto_close 실측기 — USB·WiFi 동글 없이 auto_run / auto_close 를 재현한다
# ===========================================================================
#
# 왜 필요한가
# -----------
# `external_app.py` 는 감지기를 전혀 모른다. 문맥을 Flask `/api/context` 로만
# 읽고, 그 API 는 공유 메모리 `/caafs_context` 를 읽는다. 따라서 공유 메모리에
# 가짜 장치를 써넣으면 **USB 를 꽂았다 뺀 것과 구별할 수 없다.**
#
#     USB 실물  ──X──┐
#                     ├─→ /caafs_context ─→ api_server ─→ external_app
#     fake_context ──┘
#
# 이 스크립트가 하는 일:
#   1. 사전 점검 (X11 · wmctrl · aggregator 충돌 · 의존성)
#   2. api_server + external_app.py 기동 (출력을 로그로 잡아둔다)
#   3. 백업 디렉터리에 시험용 파일 배치 + auto_run|true 정책 부여
#   4. 문맥 진입(장치 주입) → 대기 → 문맥 이탈(비움) → 대기
#   5. **창 목록을 매 단계 찍어 비교**하고 [auto_close] 로그 줄을 뽑아 리포트로 남긴다
#
# 사람이 판정할 것이 거의 없다. 창이 뭐가 생기고 뭐가 사라졌는지는 스크립트가 센다.
#
# 시나리오 두 가지를 연속으로 돌린다:
#   A_clean   — 아무것도 안 연 상태에서 진입/이탈  (평소 경로. 여태 PASS 였다)
#   B_preopen — 같은 파일을 **먼저 직접 열어둔 뒤** 진입/이탈
#               (2026-08-18 §7 에서 창 2개가 그대로 남던 그림)
#
# 주의
#   * context_aggregator 가 떠 있으면 실행을 거부한다 — 둘 다 공유 메모리
#     writer 라 서로 덮어쓴다.
#   * FUSE 데몬은 필요 없다. external_app 은 백업 디렉터리(/tmp/fuse_root)를
#     직접 스캔하고 xdg-open 도 백업 경로의 파일을 연다.
#   * Wayland 면 wmctrl 이 전부 실패한다. X11 세션이어야 한다.
#
# 사용 예
#   bash QA/tools/auto_close_probe.sh                     # .txt 하나로 빠르게
#   bash QA/tools/auto_close_probe.sh --pdf               # PDF 를 찾아서 같이
#   bash QA/tools/auto_close_probe.sh --file ~/보고서.odt  # LibreOffice 확인
#   bash QA/tools/auto_close_probe.sh --clean-only --keep
# ===========================================================================

set -uo pipefail

# ---------------------------------------------------------------------------
# 경로
# ---------------------------------------------------------------------------
TOOL_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$TOOL_DIR/../.." && pwd)"

BACKING="${CAAFS_DATA_ROOT:-/tmp/fuse_root}"     # external_app 이 스캔하는 곳

# 폴더 이름을 점으로 시작하면 안 된다.
#
#   # external_app.py:68  refresh_registry()
#   dirs[:] = [d for d in dirs if not d.startswith('.')]
#
# external_app 은 숨김 디렉터리를 스캔에서 통째로 제외한다. `qa_lib.sh` 는
# `.qa_$$` 를 쓰지만 그쪽은 FUSE 데몬이 대상이라 상관이 없다. 여기서 점을 붙이면
# 정책을 걸어도 auto_run 이 영원히 안 돌아, 결함이 아닌 것을 결함으로 보게 된다.
FIXTURE_NAME="autoclose_probe_$$"                # PID 로 구분 — 남아도 서로 안 겹침
FIXTURE="$BACKING/$FIXTURE_NAME"

OUT_DIR="$REPO_ROOT/QA/.autoclose_probe"         # 로그·창 스냅샷 보관
REPORT="$REPO_ROOT/QA/.last_auto_close_probe.md"

# 가짜 장치. 실제로 존재할 리 없는 값이라 진짜 USB 와 섞이지 않는다.
FAKE_DEV="block:QA_PROBE:SN_PROBE:sdz9"
DEV_COND="device:$FAKE_DEV"

# ---------------------------------------------------------------------------
# 옵션
# ---------------------------------------------------------------------------
API_PORT="${PORT:-5000}"
START_API=1
WAIT_SEC=15
KEEP=0
RUN_CLEAN=1
RUN_PREOPEN=1
WANT_PDF=0
EXTRA_FILES=()

usage() {
    cat <<'USAGE'
사용법: bash QA/tools/auto_close_probe.sh [옵션]

  --file <경로>    시험할 파일을 추가한다 (반복 가능). 확장자마다 다른 앱이 뜬다
  --pdf            /usr/share 에서 PDF 를 하나 찾아 자동으로 추가한다
  --clean-only     시나리오 A(평소 경로)만 돌린다
  --preopen-only   시나리오 B(미리 열어둔 상태)만 돌린다
  --api-port <N>   api_server 포트 (기본 5000)
  --no-api         api_server 를 이미 띄워 뒀다 — 새로 띄우지 않는다
  --wait <초>      진입/이탈 후 관찰 대기 (기본 15. external_app 은 10초 주기)
  --keep           끝나도 픽스처·정책·문맥을 지우지 않는다 (직접 더 만져볼 때)
  -h, --help       이 도움말

빈 파일을 .pdf 로 이름만 바꾸면 뷰어가 안 연다. 진짜 파일을 줘야 한다.
USAGE
}

while [ $# -gt 0 ]; do
    case "$1" in
        --file)         EXTRA_FILES+=("$2"); shift 2 ;;
        --pdf)          WANT_PDF=1; shift ;;
        --clean-only)   RUN_PREOPEN=0; shift ;;
        --preopen-only) RUN_CLEAN=0; shift ;;
        --api-port)     API_PORT="$2"; shift 2 ;;
        --no-api)       START_API=0; shift ;;
        --wait)         WAIT_SEC="$2"; shift 2 ;;
        --keep)         KEEP=1; shift ;;
        -h|--help)      usage; exit 0 ;;
        *) echo "모르는 옵션: $1"; usage; exit 2 ;;
    esac
done

# ---------------------------------------------------------------------------
# 출력 도우미
# ---------------------------------------------------------------------------
C_RESET=$'\033[0m'; C_BOLD=$'\033[1m'; C_DIM=$'\033[2m'
C_GREEN=$'\033[32m'; C_RED=$'\033[31m'; C_YELLOW=$'\033[33m'; C_CYAN=$'\033[36m'

hr()    { printf '%s\n' "------------------------------------------------------------"; }
say()   { printf '%s\n' "$*"; }
head1() { printf '\n%s%s%s\n' "$C_BOLD$C_CYAN" "$*" "$C_RESET"; hr; }
ok()    { printf '  %s[o]%s %s\n' "$C_GREEN" "$C_RESET" "$*"; }
bad()   { printf '  %s[x]%s %s\n' "$C_RED" "$C_RESET" "$*"; }
warn()  { printf '  %s[!]%s %s\n' "$C_YELLOW" "$C_RESET" "$*"; }
dim()   { printf '  %s%s%s\n' "$C_DIM" "$*" "$C_RESET"; }

die() { printf '\n%s중단: %s%s\n' "$C_RED" "$*" "$C_RESET" >&2; exit 1; }

# 리포트에 쌓을 줄들
REPORT_LINES=()
rep() { REPORT_LINES+=("$*"); }

TARGETS=()
SCENARIO_RESULTS=()   # "이름|열림|닫힘|남음|부수피해"

# ---------------------------------------------------------------------------
# 리포트 — 정상 종료와 Ctrl-C 양쪽에서 부른다
# ---------------------------------------------------------------------------
# manual_qa.sh 가 같은 실수를 했었다: 리포트 생성이 스크립트 맨 끝에만 있어서
# Ctrl-C 로 나가면 판정이 통째로 사라졌다. 그래서 함수로 빼고 trap 앞에 둔다.
REPORT_WRITTEN=0
write_report() {
    [ "$REPORT_WRITTEN" -eq 1 ] && return 0
    REPORT_WRITTEN=1
    {
        echo "# auto_close 실측 리포트"
        echo ""
        echo "- 일시: $(date '+%Y-%m-%d %H:%M:%S')"
        echo "- 실행: \`QA/tools/auto_close_probe.sh\` (하드웨어 없이 \`fake_context.py\` 로 문맥 주입)"
        echo "- 대상 파일: ${#TARGETS[@]} 개"
        for t in ${TARGETS[@]+"${TARGETS[@]}"}; do
            echo "  - \`$(basename "$t")\`"
        done
        echo "- 가짜 장치 조건: \`$DEV_COND\`"
        echo "- 대기: 진입/이탈 후 각 ${WAIT_SEC}초"
        echo ""
        echo "## 요약"
        echo ""
        echo "| 시나리오 | 열림 | 닫힘 | 남음 | 부수 피해 |"
        echo "|---|---|---|---|---|"
        for row in ${SCENARIO_RESULTS[@]+"${SCENARIO_RESULTS[@]}"}; do
            IFS='|' read -r s_name s_open s_closed s_left s_col <<< "$row"
            echo "| $s_name | $s_open | $s_closed | **$s_left** | $s_col |"
        done
        echo ""
        echo "> **남음이 0 이고 부수 피해가 0 이면 정상이다.**"
        echo "> 남음이 있으면 auto_close 가 자기 창을 못 닫은 것이고,"
        echo "> 부수 피해가 있으면 pkill 폴백이 남의 창까지 죽인 것이다 — 후자가 더 나쁘다."
        for line in ${REPORT_LINES[@]+"${REPORT_LINES[@]}"}; do
            echo "$line"
        done
        echo ""
        echo "## 원본"
        echo ""
        echo "- external_app 로그: \`QA/.autoclose_probe/external_app.log\`"
        echo "- 창 스냅샷: \`QA/.autoclose_probe/*_[0123]_*.txt\` (wmctrl -lpx 형식)"
    } > "$REPORT"
}

# ---------------------------------------------------------------------------
# 정리 — 어떤 경로로 끝나든 여기를 지난다
# ---------------------------------------------------------------------------
API_PID=""
EXT_PID=""
CLEANED=0

cleanup() {
    [ "$CLEANED" -eq 1 ] && return 0
    CLEANED=1

    head1 "정리"

    # 우리가 띄운 것만 내린다. 남의 프로세스는 건드리지 않는다.
    if [ -n "$EXT_PID" ] && kill -0 "$EXT_PID" 2>/dev/null; then
        kill "$EXT_PID" 2>/dev/null
        wait "$EXT_PID" 2>/dev/null
        ok "external_app.py 종료 (pid $EXT_PID)"
    fi
    if [ -n "$API_PID" ] && kill -0 "$API_PID" 2>/dev/null; then
        kill "$API_PID" 2>/dev/null
        wait "$API_PID" 2>/dev/null
        ok "api_server.py 종료 (pid $API_PID)"
    fi

    if [ "$KEEP" -eq 1 ]; then
        warn "--keep — 픽스처와 문맥을 남긴다"
        dim "픽스처: $FIXTURE"
        dim "직접 지우려면: rm -rf '$FIXTURE' && python3 QA/tools/fake_context.py --clear"
    else
        # 문맥을 비워 둔다. 다음 실행이 깨끗한 상태에서 시작하도록.
        if python3 "$TOOL_DIR/fake_context.py" --clear >/dev/null 2>&1; then
            ok "문맥 비움"
        else
            warn "문맥 비우기 실패 (공유 메모리가 이미 없을 수 있다)"
        fi
        if [ -d "$FIXTURE" ]; then
            rm -rf "$FIXTURE" && ok "픽스처 삭제: $FIXTURE"
        fi
    fi

    say ""
    say "로그·창 스냅샷: $OUT_DIR"
    say "리포트        : $REPORT"
}

on_interrupt() {
    echo
    warn "중단됨 — 여기까지의 결과를 리포트에 남긴다"
    write_report
    cleanup
    exit 130
}

trap cleanup EXIT
trap on_interrupt INT TERM

# ===========================================================================
# 1. 사전 점검
# ===========================================================================
head1 "1. 사전 점검"

need_cmd() {
    if command -v "$1" >/dev/null 2>&1; then
        ok "$1"
        return 0
    fi
    bad "$1 없음 — $2"
    return 1
}

MISSING=0
need_cmd python3  "python3 이 필요하다"                    || MISSING=1
need_cmd setfattr "sudo apt install attr"                  || MISSING=1
need_cmd wmctrl   "sudo apt install wmctrl — 창 추적 불가"  || MISSING=1
need_cmd xdg-open "xdg-utils 가 필요하다"                   || MISSING=1
[ "$MISSING" -eq 1 ] && die "위 명령을 먼저 설치해라"

# --- X11 인가 -------------------------------------------------------------
# Wayland 면 wmctrl 이 창을 아예 못 본다. 여기서 걸러야 헛수고를 막는다.
if [ -z "${DISPLAY:-}" ]; then
    die "DISPLAY 가 비어 있다. GUI 세션의 터미널에서 실행해라 (auto_close 는 창을 닫는 기능이다)"
fi
if [ "${XDG_SESSION_TYPE:-}" = "wayland" ]; then
    die "Wayland 세션이다. wmctrl 이 전부 실패하므로 X11 로 로그인해서 다시 해라"
fi
ok "X11 세션 (DISPLAY=$DISPLAY)"

# --- aggregator 충돌 -------------------------------------------------------
# 둘 다 공유 메모리 writer 다. 같이 띄우면 서로 덮어써 문맥이 튄다.
if pgrep -x context_aggregator >/dev/null 2>&1; then
    die "context_aggregator 가 실행 중이다. 먼저 내려라:  ./test.sh stop"
fi
ok "context_aggregator 없음"

# --- external_app 중복 -----------------------------------------------------
# 두 개가 같은 정책을 집행하면 창이 두 번 열리고 판정이 무의미해진다.
if pgrep -f "external_app.py" >/dev/null 2>&1; then
    die "external_app.py 가 이미 실행 중이다. 그것부터 내려라 (이 스크립트가 직접 띄운다)"
fi
ok "external_app.py 중복 없음"

# --- 백업 디렉터리 ---------------------------------------------------------
mkdir -p "$BACKING" 2>/dev/null
[ -w "$BACKING" ] || die "백업 디렉터리에 쓸 수 없다: $BACKING"
ok "백업 디렉터리: $BACKING"

# --- xattr 이 되는 파일시스템인가 ------------------------------------------
XATTR_PROBE="$BACKING/.xattr_probe_$$"
: > "$XATTR_PROBE"
if setfattr -n user.cafs.probe -v 1 "$XATTR_PROBE" 2>/dev/null; then
    ok "user.* xattr 쓰기 가능"
    rm -f "$XATTR_PROBE"
else
    rm -f "$XATTR_PROBE"
    die "이 파일시스템은 user.* xattr 을 지원하지 않는다 (tmpfs 인지 확인)"
fi

mkdir -p "$OUT_DIR"

# ===========================================================================
# 2. 문맥 초기화 + 서비스 기동
# ===========================================================================
head1 "2. 서비스 기동"

# fake_context 가 공유 메모리를 만든다(create=True). api_server 보다 먼저 돌려야
# api_server 가 붙을 세그먼트가 존재한다.
if python3 "$TOOL_DIR/fake_context.py" --clear >"$OUT_DIR/fake_context.log" 2>&1; then
    ok "공유 메모리 준비 + 문맥 비움"
else
    cat "$OUT_DIR/fake_context.log"
    die "fake_context.py 실패 — posix_ipc 설치를 확인해라 (pip install -r requirements.txt)"
fi

API_URL="http://127.0.0.1:${API_PORT}/api/context"

api_alive() {
    python3 - "$API_URL" <<'PY' >/dev/null 2>&1
import sys, json
from urllib import request
try:
    with request.urlopen(sys.argv[1], timeout=2) as response:
        json.loads(response.read().decode())
except Exception:
    sys.exit(1)
PY
}

if [ "$START_API" -eq 1 ]; then
    if api_alive; then
        warn "포트 $API_PORT 에서 이미 응답한다 — 새로 띄우지 않는다"
    else
        PORT="$API_PORT" \
        CAAFS_FILE_ROOT="${CAAFS_MOUNT_DIR:-/tmp/fuse_mount}" \
        CAAFS_POLICY_BACKING_ROOT="$BACKING" \
            python3 -u "$REPO_ROOT/src/backend/api_server.py" \
            >"$OUT_DIR/api.log" 2>&1 &
        API_PID=$!
        # 뜰 때까지 기다린다. Flask 는 보통 1~2초.
        for _ in $(seq 1 20); do
            api_alive && break
            sleep 0.5
        done
        if api_alive; then
            ok "api_server 기동 (pid $API_PID, :$API_PORT)"
        else
            say ""
            tail -20 "$OUT_DIR/api.log"
            die "api_server 가 응답하지 않는다 — 위 로그를 봐라"
        fi
    fi
else
    api_alive || die "--no-api 인데 $API_URL 이 응답하지 않는다"
    ok "기존 api_server 사용 (:$API_PORT)"
fi

# ===========================================================================
# 3. 시험용 파일 + auto_run 정책
# ===========================================================================
head1 "3. 시험 파일 배치"

mkdir -p "$FIXTURE" || die "픽스처 폴더를 만들 수 없다: $FIXTURE"

add_target() {
    local src="$1"
    local dst="$FIXTURE/$(basename "$src")"

    if ! cp "$src" "$dst" 2>/dev/null; then
        warn "복사 실패, 건너뜀: $src"
        return
    fi

    # auto_run + auto_close=true. 조건은 가짜 장치 하나뿐이다.
    #   rule_id|start|end|wifi|bt|process|network|device|action|option
    local rule="r_probe$(( ${#TARGETS[@]} + 1 ))"
    if setfattr -n user.cafs.policy \
            -v "${rule}|X|X|X|X|X|X|${DEV_COND}|auto_run|true" "$dst" 2>/dev/null; then
        TARGETS+=("$dst")
        ok "$(basename "$dst")  <- $rule (auto_close=true)"
    else
        warn "정책 부여 실패, 건너뜀: $dst"
        rm -f "$dst"
    fi
}

# 기본 .txt — 어느 환경에나 있고 앱이 가벼워 기준선 역할을 한다.
BASE_TXT="$OUT_DIR/자동실행_대상.txt"
{
    echo "CAAFS auto_close 실측용 파일"
    echo "생성: $(date '+%Y-%m-%d %H:%M:%S')"
    echo "이 창이 문맥 이탈 시 저절로 닫혀야 한다."
} > "$BASE_TXT"
add_target "$BASE_TXT"

# --pdf : 진짜 PDF 를 찾아온다. 빈 파일을 .pdf 로 바꾸면 뷰어가 안 연다.
if [ "$WANT_PDF" -eq 1 ]; then
    FOUND_PDF="$(find /usr/share -name '*.pdf' -size +1k 2>/dev/null | head -1)"
    if [ -n "$FOUND_PDF" ]; then
        add_target "$FOUND_PDF"
    else
        warn "/usr/share 에서 PDF 를 못 찾았다 — --file 로 직접 지정해라"
    fi
fi

for extra in ${EXTRA_FILES[@]+"${EXTRA_FILES[@]}"}; do
    if [ -f "$extra" ]; then
        add_target "$extra"
    else
        warn "그런 파일이 없다: $extra"
    fi
done

[ "${#TARGETS[@]}" -eq 0 ] && die "시험할 파일이 하나도 없다"
dim "픽스처: $FIXTURE"

# ===========================================================================
# 4. external_app.py 기동
# ===========================================================================
head1 "4. external_app.py 기동"

# 반드시 src/ 안에서 실행한다 — 내부에서 "../include/caafs_socket.h" 를
# 상대경로로 읽기 때문에 저장소 루트에서 띄우면 헤더를 못 찾고 죽는다.
#
# -u (unbuffered) 가 핵심이다. 버퍼링되면 [auto_close] 줄이 늦게 나와
# 시나리오가 끝난 뒤에야 로그에 찍힌다.
EXT_LOG="$OUT_DIR/external_app.log"
: > "$EXT_LOG"

(
    cd "$REPO_ROOT/src" || exit 1
    CAAFS_DATA_ROOT="$BACKING" \
    CAAFS_CONTEXT_API="$API_URL" \
        exec python3 -u external_app.py
) >>"$EXT_LOG" 2>&1 &
EXT_PID=$!

sleep 3
if ! kill -0 "$EXT_PID" 2>/dev/null; then
    say ""
    tail -20 "$EXT_LOG"
    die "external_app.py 가 곧바로 죽었다 — 위 로그를 봐라 (tkinter 없으면: sudo apt install python3-tk)"
fi
ok "external_app.py 기동 (pid $EXT_PID)"
dim "로그: $EXT_LOG"

# --- 정책이 레지스트리에 잡혔는지 확인 -------------------------------------
# external_app 은 시작할 때 한 줄 찍는다:
#   [*] 초기화 완료: 총 N개의 자동 실행(auto_run) 대기 중
# 여기가 0 이면 뒤의 시나리오는 전부 무의미하다 — 정책을 못 읽은 것이므로
# "창이 안 닫힌다"가 아니라 "애초에 안 열린다"를 보게 된다.
REG_LINE="$(grep -m1 '초기화 완료' "$EXT_LOG" 2>/dev/null || true)"
if [ -n "$REG_LINE" ]; then
    REG_N="$(printf '%s' "$REG_LINE" | sed -n 's/.*총 \([0-9][0-9]*\)개.*/\1/p')"
    REG_N="${REG_N:-0}"
    if [ "$REG_N" -ge "${#TARGETS[@]}" ]; then
        ok "auto_run 레지스트리: ${REG_N}개 등록 (시험 파일 ${#TARGETS[@]}개)"
    elif [ "$REG_N" -gt 0 ]; then
        warn "레지스트리 ${REG_N}개 < 시험 파일 ${#TARGETS[@]}개 — 일부 정책을 못 읽었다"
    else
        bad "$REG_LINE"
        die "레지스트리가 비어 있다. 픽스처 경로($FIXTURE)를 external_app 이 스캔하지 못했다는 뜻이다 — 폴더명이 점으로 시작하지 않는지, CAAFS_DATA_ROOT 가 맞는지 확인해라"
    fi
else
    warn "'초기화 완료' 줄을 못 찾았다 — external_app 출력 형식이 바뀌었을 수 있다"
fi

# ===========================================================================
# 창 목록 도우미
# ===========================================================================
# wmctrl -lpx 한 줄:  0x03600007  0  12345  gedit.Gedit  호스트  제목
snap_windows() { wmctrl -lpx 2>/dev/null | sort; }

# 창 ID 하나를 사람이 읽을 수 있게 (클래스 + 제목)
describe_window() {
    local want="$1" file="$2"
    awk -v want="$want" '$1 == want {
        cls = $4
        $1 = $2 = $3 = $4 = $5 = ""
        sub(/^ +/, "")
        printf "%s  [%s]  %s\n", want, cls, $0
    }' "$file"
}

# A 에는 있고 B 에는 없는 창 ID
ids_only_in() {
    comm -23 <(awk '{print $1}' "$1" | sort) <(awk '{print $1}' "$2" | sort)
}

# 창 제목만 뽑는다
window_title() {
    local want="$1" file="$2"
    awk -v want="$want" '$1 == want {
        $1 = $2 = $3 = $4 = $5 = ""
        sub(/^ +/, "")
        print
    }' "$file"
}

# 이 창이 우리 시험 파일 때문에 뜬 것인가 — 제목에 파일명이나 확장자 뗀 이름이 있는가.
#
# 대기하는 15초 동안 사용자 환경에서 무관한 창(파일 관리자·알림 등)이 뜰 수 있다.
# "새로 생긴 창 = auto_run 이 연 창"으로 세면 그런 것까지 결함으로 잡힌다.
# 실제로 2026-08-20 첫 실행에서 Nautilus 창이 auto_run 창으로 오탐됐다.
is_target_window() {
    local title_lc="${1,,}"
    local target base stem
    for target in "${TARGETS[@]}"; do
        base="$(basename "$target")"
        stem="${base%.*}"
        [[ "$title_lc" == *"${base,,}"* ]] && return 0
        [ -n "$stem" ] && [[ "$title_lc" == *"${stem,,}"* ]] && return 0
    done
    return 1
}

# 진행 대기 — 점을 찍어 멈춘 게 아님을 알린다
countdown() {
    local n="$1" msg="$2"
    printf '  %s%s' "$C_DIM" "$msg"
    while [ "$n" -gt 0 ]; do
        printf '.'
        sleep 1
        n=$((n - 1))
    done
    printf '%s\n' "$C_RESET"
}

# ===========================================================================
# 시나리오
# ===========================================================================
run_scenario() {
    local tag="$1" preopen="$2"
    local f_pre="$OUT_DIR/${tag}_0_pre.txt"
    local f_base="$OUT_DIR/${tag}_1_base.txt"
    local f_open="$OUT_DIR/${tag}_2_open.txt"
    local f_close="$OUT_DIR/${tag}_3_close.txt"

    head1 "시나리오 $tag"

    # external_app 로그에서 이 시나리오 구간만 뽑기 위한 시작점
    local log_start
    log_start=$(( $(wc -l < "$EXT_LOG") + 1 ))

    local preopened_ids=""
    if [ "$preopen" -eq 1 ]; then
        say "  대상 파일을 먼저 직접 연다 (사용자가 미리 열어둔 상황 재현)"
        snap_windows > "$f_pre"
        local target
        for target in "${TARGETS[@]}"; do
            xdg-open "$target" >/dev/null 2>&1 &
        done
        countdown 10 "앱이 뜨기를 기다린다"
        snap_windows > "$f_base"
        # 내가 연 창만 남긴다. 그 사이 뜬 무관한 창을 여기 넣으면
        # 나중에 "내가 먼저 연 창이 죽었다"로 오탐된다.
        local pre_all="" wid_pre
        pre_all="$(ids_only_in "$f_base" "$f_pre")"
        while read -r wid_pre; do
            [ -z "$wid_pre" ] && continue
            if is_target_window "$(window_title "$wid_pre" "$f_base")"; then
                preopened_ids="$preopened_ids$wid_pre"$'\n'
            fi
        done <<< "$pre_all"
        preopened_ids="$(printf '%s' "$preopened_ids" | sed '/^$/d')"
        if [ -n "$preopened_ids" ]; then
            say "  내가 먼저 연 창:"
            while read -r wid; do
                [ -z "$wid" ] && continue
                dim "$(describe_window "$wid" "$f_base")"
            done <<< "$preopened_ids"
        else
            warn "먼저 연 창을 못 찾았다 — 앱이 느리거나 창을 재사용했다"
        fi
    else
        snap_windows > "$f_base"
    fi

    # --- 문맥 진입 --------------------------------------------------------
    say ""
    say "  ${C_BOLD}문맥 진입${C_RESET} — 가짜 USB 를 꽂는다 ($FAKE_DEV)"
    python3 "$TOOL_DIR/fake_context.py" --device "$FAKE_DEV" \
        >>"$OUT_DIR/fake_context.log" 2>&1 || warn "문맥 주입 실패"
    countdown "$WAIT_SEC" "external_app 이 반응하기를 기다린다 (재스캔 주기 10초)"

    snap_windows > "$f_open"

    # 새로 생긴 창을 둘로 나눈다.
    #   opened_ids — 제목이 시험 파일과 맞는 창 = auto_run 이 연 것 (판정 대상)
    #   noise_ids  — 그 외 새 창. 대기하는 동안 우연히 뜬 남의 창일 수 있다
    local new_ids opened_ids="" noise_ids=""
    new_ids="$(ids_only_in "$f_open" "$f_base")"
    while read -r wid; do
        [ -z "$wid" ] && continue
        if is_target_window "$(window_title "$wid" "$f_open")"; then
            opened_ids="$opened_ids$wid"$'\n'
        else
            noise_ids="$noise_ids$wid"$'\n'
        fi
    done <<< "$new_ids"
    opened_ids="$(printf '%s' "$opened_ids" | sed '/^$/d')"
    noise_ids="$(printf '%s' "$noise_ids" | sed '/^$/d')"

    local n_opened=0
    if [ -n "$opened_ids" ]; then
        say "  auto_run 이 연 창:"
        while read -r wid; do
            [ -z "$wid" ] && continue
            n_opened=$((n_opened + 1))
            ok "$(describe_window "$wid" "$f_open")"
        done <<< "$opened_ids"
    else
        bad "새로 열린 창이 없다 — auto_run 이 안 돌았거나 앱이 기존 창을 재사용했다"
    fi

    if [ -n "$noise_ids" ]; then
        say "  ${C_DIM}그 사이 뜬 무관한 창 (판정에서 제외):${C_RESET}"
        while read -r wid; do
            [ -z "$wid" ] && continue
            dim "$(describe_window "$wid" "$f_open")"
        done <<< "$noise_ids"
        # LibreOffice 처럼 제목이 파일명과 다른 앱이면 여기에 섞여 들어온다.
        [ -z "$opened_ids" ] && warn "이 중에 대상 앱이 있을 수 있다 — 제목이 파일명과 다른 앱인지 확인해라"
    fi

    # --- 문맥 이탈 --------------------------------------------------------
    say ""
    say "  ${C_BOLD}문맥 이탈${C_RESET} — USB 를 뺀다 (문맥 비움)"
    python3 "$TOOL_DIR/fake_context.py" --clear \
        >>"$OUT_DIR/fake_context.log" 2>&1 || warn "문맥 비우기 실패"
    countdown "$WAIT_SEC" "auto_close 를 기다린다"

    snap_windows > "$f_close"

    # --- 판정 1: auto_run 이 연 창이 닫혔는가 -----------------------------
    local n_closed=0 n_left=0
    if [ -n "$opened_ids" ]; then
        while read -r wid; do
            [ -z "$wid" ] && continue
            if grep -q "^$wid " "$f_close"; then
                n_left=$((n_left + 1))
                bad "안 닫힘: $(describe_window "$wid" "$f_close")"
            else
                n_closed=$((n_closed + 1))
                ok "닫힘  : $(describe_window "$wid" "$f_open")"
            fi
        done <<< "$opened_ids"
    fi

    # --- 판정 2: 무관한 창이 같이 죽지 않았는가 ---------------------------
    # 진입 전부터 있던 창 중 사라진 것. 내가 preopen 한 창은 따로 표시한다.
    local n_collateral=0
    while read -r wid; do
        [ -z "$wid" ] && continue
        grep -q "^$wid " "$f_close" && continue
        n_collateral=$((n_collateral + 1))
        if [ -n "$preopened_ids" ] && grep -qx -- "$wid" <<< "$preopened_ids"; then
            bad "내가 먼저 연 창이 죽었다: $(describe_window "$wid" "$f_base")"
        else
            bad "무관한 창이 죽었다: $(describe_window "$wid" "$f_base")"
        fi
    done < <(awk '{print $1}' "$f_base")

    [ "$n_collateral" -eq 0 ] && ok "부수 피해 없음 — 진입 전 창은 전부 살아 있다"

    # --- external_app 이 남긴 근거 ----------------------------------------
    say ""
    say "  ${C_BOLD}external_app.py 로그${C_RESET} (이 시나리오 구간)"
    local logs
    logs="$(tail -n "+$log_start" "$EXT_LOG" | grep -E '\[auto_run|\[auto_close' || true)"
    if [ -n "$logs" ]; then
        while IFS= read -r line; do
            dim "$line"
        done <<< "$logs"
        if grep -q 'process fallback' <<< "$logs"; then
            warn "process fallback 으로 내려갔다 — 창 추적에 실패했다는 뜻이다"
        fi
    else
        warn "[auto_run]/[auto_close] 줄이 없다 — 정책을 못 읽었거나 문맥이 안 맞았다"
    fi

    SCENARIO_RESULTS+=("$tag|$n_opened|$n_closed|$n_left|$n_collateral")

    # --- 리포트용 ---------------------------------------------------------
    rep ""
    rep "## 시나리오 \`$tag\`"
    rep ""
    rep "| 항목 | 값 |"
    rep "|---|---|"
    rep "| auto_run 이 연 창 | $n_opened 개 |"
    rep "| 그 중 닫힌 창 | $n_closed 개 |"
    rep "| **남은 창** | **$n_left 개** |"
    rep "| 부수 피해(진입 전 창이 사라짐) | $n_collateral 개 |"
    rep "| 그 사이 뜬 무관한 창(판정 제외) | $(printf '%s' "$noise_ids" | grep -c . || true) 개 |"
    rep ""
    if [ -n "$logs" ]; then
        rep '```'
        while IFS= read -r line; do
            rep "$line"
        done <<< "$logs"
        rep '```'
    else
        rep "> \`[auto_run]\`/\`[auto_close]\` 로그 줄 없음"
    fi

    # --- 시나리오 뒷정리 --------------------------------------------------
    # 이 시나리오가 남긴 창을 여기서 치운다. 안 치우면 다음 시나리오의
    # "진입 전 창 목록"에 섞여 들어가, 다음 판정에서 부수 피해로 오탐된다.
    # 전부 우리가 연 창이므로 닫아도 안전하다.
    if [ "$KEEP" -eq 0 ]; then
        local leftovers=""

        # auto_close 가 못 닫고 남긴 창
        if [ -n "$opened_ids" ]; then
            while read -r wid; do
                [ -z "$wid" ] && continue
                grep -q "^$wid " "$f_close" && leftovers="$leftovers$wid"$'\n'
            done <<< "$opened_ids"
        fi
        # preopen 으로 내가 먼저 연 창
        if [ -n "$preopened_ids" ]; then
            while read -r wid; do
                [ -z "$wid" ] && continue
                grep -q "^$wid " "$f_close" && leftovers="$leftovers$wid"$'\n'
            done <<< "$preopened_ids"
        fi

        if [ -n "${leftovers//[$'\n'[:space:]]/}" ]; then
            say ""
            dim "  이 시나리오가 남긴 창을 정리한다"
            while read -r wid; do
                [ -z "$wid" ] && continue
                wmctrl -ic "$wid" 2>/dev/null
            done <<< "$leftovers"
            sleep 2
        fi
    fi
}

# ===========================================================================
# 실행
# ===========================================================================
[ "$RUN_CLEAN" -eq 1 ]   && run_scenario "A_clean"   0
[ "$RUN_PREOPEN" -eq 1 ] && run_scenario "B_preopen" 1

head1 "결과"
printf '  %-12s %6s %6s %8s %10s\n' "시나리오" "열림" "닫힘" "남음" "부수피해"
FAILED=0
for row in ${SCENARIO_RESULTS[@]+"${SCENARIO_RESULTS[@]}"}; do
    IFS='|' read -r s_name s_open s_closed s_left s_col <<< "$row"
    printf '  %-12s %6s %6s %8s %10s\n' "$s_name" "$s_open" "$s_closed" "$s_left" "$s_col"
    if [ "$s_left" -gt 0 ] || [ "$s_col" -gt 0 ]; then
        FAILED=1
    fi
done

say ""
if [ "$FAILED" -eq 0 ]; then
    ok "남은 창도, 부수 피해도 없다"
else
    bad "결함 재현됨 — 리포트의 [auto_close] 줄을 근거로 쓴다"
fi

write_report
