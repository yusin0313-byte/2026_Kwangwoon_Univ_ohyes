#!/usr/bin/env bash
# =============================================================================
# check_shm_size.sh — A-3 확인용 일회성 스크립트 (확인 후 삭제)
#
# 공유 메모리 세그먼트 크기가 sizeof(Context) 와 다르면 caafs_daemon 이
# **마운트하지 않고 종료 코드 1 로 끝나는지** 본다. 작은 경우(100B)와 큰 경우(1MB) 둘.
#   기대: 종료 코드 1 / 마운트 없음 / stderr 에 "크기 불일치" / fuse_log.txt 에 "shm size mismatch"
# 대조로 세그먼트가 없는 경우는 지금처럼 **정상 마운트**되는지 본다.
#
# 사용: make clean && make && bash check_shm_size.sh
# 전제: context_aggregator / fake_context.py 가 떠 있지 않을 것
#       (이 스크립트가 가짜 세그먼트를 만든다 — 살아 있는 것을 덮어쓰면 안 된다)
# =============================================================================

set -u

ROOT="$(cd "$(dirname "$0")" && pwd)"
DAEMON="$ROOT/caafs_daemon"
SHM_FILE="/dev/shm/caafs_context"               # SHM_NAME 의 실체
SEM_FILE="/dev/shm/sem.caafs_sema"              # SEM_NAME 의 실체(glibc)
LOG_KEY="shm size mismatch"                     # 고친 코드가 fuse_log.txt 에 남기는 문자열
ERR_KEY="크기 불일치"                            # 고친 코드가 stderr 에 내는 문자열

MOUNT=""
TMPDIR_CHK=""
DAEMON_PID=""
CREATED_SHM=0
PASS=0
FAIL=0

pass() { printf '  [PASS] %s\n' "$1"; PASS=$((PASS + 1)); }
fail() { printf '  [FAIL] %s\n' "$1"; FAIL=$((FAIL + 1)); }

# ---------------------------------------------------------------------------
# 한 케이스 뒷정리 — 언마운트, 데몬 종료, 가짜 세그먼트 삭제
# ---------------------------------------------------------------------------
stop_case() {
    if [ -n "$MOUNT" ]; then
        fusermount3 -u "$MOUNT" 2>/dev/null || fusermount3 -uz "$MOUNT" 2>/dev/null \
            || fusermount -uz "$MOUNT" 2>/dev/null
        rmdir "$MOUNT" 2>/dev/null
        MOUNT=""
    fi

    if [ -n "$DAEMON_PID" ] && kill -0 "$DAEMON_PID" 2>/dev/null; then
        kill -TERM "$DAEMON_PID" 2>/dev/null
        sleep 0.3
        kill -KILL "$DAEMON_PID" 2>/dev/null
    fi
    DAEMON_PID=""

    # 가짜 세그먼트·세마포어는 이 스크립트가 만든 경우에만 지운다
    if [ "$CREATED_SHM" = "1" ]; then
        rm -f "$SHM_FILE" "$SEM_FILE"
        CREATED_SHM=0
    fi
}

cleanup() {
    trap - EXIT INT TERM
    stop_case
    [ -n "$TMPDIR_CHK" ] && rm -rf "$TMPDIR_CHK"
}
trap cleanup EXIT INT TERM

# ---------------------------------------------------------------------------
# 데몬을 띄우고 "끝났는가 / 마운트됐는가" 가 정해질 때까지 기다린다
#   인자: 로그 파일, stderr 파일
#   결과: DAEMON_PID, MOUNT 설정. 반환 0 = 마운트됨, 1 = 마운트 전에 종료, 2 = 시간 초과
# ---------------------------------------------------------------------------
start_daemon() {
    local log="$1" errf="$2"

    MOUNT="$(mktemp -d /tmp/caafs_shmcheck_mnt_XXXXXX)"
    (
        cd "$TMPDIR_CHK" || exit 1
        exec env CAAFS_LOG_FILE="$log" "$DAEMON" "$MOUNT" -f -s
    ) >"$errf" 2>&1 &
    DAEMON_PID=$!

    local waited=0
    while [ "$waited" -lt 30 ]; do            # 약 9초
        if mountpoint -q "$MOUNT" 2>/dev/null; then
            return 0
        fi
        if ! kill -0 "$DAEMON_PID" 2>/dev/null; then
            return 1
        fi
        sleep 0.3
        waited=$((waited + 1))
    done
    return 2
}

# ---------------------------------------------------------------------------
# 가짜 세그먼트 + 세마포어(값 1) 만들기 — 인자: 크기(바이트)
# ---------------------------------------------------------------------------
make_fake_shm() {
    local size="$1"

    CREATED_SHM=1
    truncate -s "$size" "$SHM_FILE" || return 1
    chmod 600 "$SHM_FILE"

    python3 - <<'PY'
import ctypes, os, sys
libc = ctypes.CDLL(None, use_errno=True)
libc.sem_open.restype = ctypes.c_void_p
libc.sem_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_uint, ctypes.c_uint]
# 값 1 로 만든다 — 0 이면 데몬의 sem_wait 가 영원히 막힌다
p = libc.sem_open(b"/caafs_sema", os.O_CREAT | os.O_EXCL, 0o600, 1)
if not p:                                   # glibc 의 SEM_FAILED 는 NULL
    sys.exit("sem_open: " + os.strerror(ctypes.get_errno()))
libc.sem_close(ctypes.c_void_p(p))
PY
}

# ---------------------------------------------------------------------------
# 케이스 A — 크기 불일치: 시작을 거부해야 한다
# ---------------------------------------------------------------------------
run_mismatch_case() {
    local size="$1"
    local log="$TMPDIR_CHK/fuse_log_${size}.txt"
    local errf="$TMPDIR_CHK/stderr_${size}.txt"

    echo
    echo "== 케이스: 세그먼트 ${size}B (크기 불일치 → 시작 거부 기대)"

    make_fake_shm "$size" || { fail "가짜 세그먼트 생성 실패"; stop_case; return; }

    start_daemon "$log" "$errf"
    local started=$?

    # (1) 마운트되지 않고 끝났는가
    if [ "$started" -eq 1 ]; then
        wait "$DAEMON_PID" 2>/dev/null
        local code=$?
        DAEMON_PID=""
        if [ "$code" -eq 1 ]; then
            pass "마운트 없이 종료 (exit=1)"
        else
            # 135 = 128 + SIGBUS(7) — 옛 코드가 읽다가 죽은 것
            fail "마운트 없이 끝났지만 exit=$code$( [ "$code" = 135 ] && echo ' (SIGBUS — 옛 코드)')"
        fi
    elif [ "$started" -eq 0 ]; then
        fail "마운트됨 — 시작을 거부하지 않았다(옛 코드이거나 검사가 안 돈다)"
    else
        fail "시간 초과 — 마운트도 종료도 안 됨"
    fi

    # (2) 사람이 볼 에러 메시지
    if grep -q "$ERR_KEY" "$errf" 2>/dev/null; then
        pass "stderr: $(grep -m1 "$ERR_KEY" "$errf")"
    else
        fail "stderr 에 '$ERR_KEY' 없음"
    fi

    # (3) 로그
    if grep -q "$LOG_KEY" "$log" 2>/dev/null; then
        pass "로그: $(grep -m1 "$LOG_KEY" "$log" | sed 's/^[[:space:]]*//')"
    else
        fail "fuse_log.txt 에 '$LOG_KEY' 없음"
    fi

    stop_case
}

# ---------------------------------------------------------------------------
# 케이스 B — 세그먼트 없음: 지금처럼 정상 마운트돼야 한다(검사가 과하게 막지 않는지)
# ---------------------------------------------------------------------------
run_absent_case() {
    local log="$TMPDIR_CHK/fuse_log_absent.txt"
    local errf="$TMPDIR_CHK/stderr_absent.txt"

    echo
    echo "== 케이스: 세그먼트 없음 (수집기 미실행 → 기존대로 마운트 기대)"

    start_daemon "$log" "$errf"
    local started=$?

    if [ "$started" -eq 0 ]; then
        pass "정상 마운트"
    else
        fail "마운트 안 됨 (결과=$started)"
        sed 's/^/     /' "$errf" 2>/dev/null
    fi

    stop_case
}

# ---------------------------------------------------------------------------
# 사전 점검
# ---------------------------------------------------------------------------
echo "== 사전 점검"

if [ ! -x "$DAEMON" ]; then
    echo "[중단] caafs_daemon 이 없습니다. 먼저: make"; exit 2
fi

# 소스와 바이너리에 수정이 들어갔는지 문자열로 확인한다
# (옮긴 소스의 mtime 이 오래되면 make 가 재빌드를 건너뛴다)
if grep -q "shm_check_size_before_mount" "$ROOT/src/fuse_passthrough.c"; then
    echo "  소스: 수정 반영됨"
else
    echo "  소스: 수정 없음 — src/fuse_passthrough.c 가 옛 버전입니다"
fi
if grep -aq "refusing to start" "$DAEMON"; then
    echo "  바이너리: 수정 반영됨"
else
    echo "  바이너리: 수정 없음 — 'make clean && make' 를 하세요"
fi

if pgrep -x context_aggregator >/dev/null || pgrep -f fake_context.py >/dev/null; then
    echo "[중단] context_aggregator 또는 fake_context.py 가 떠 있습니다. 끄고 다시 실행하세요."
    exit 2
fi

if [ -e "$SHM_FILE" ] || [ -e "$SEM_FILE" ]; then
    echo "[중단] 기존 세그먼트/세마포어가 남아 있습니다. 아무것도 안 떠 있다면 지우고 다시 실행하세요:"
    echo "       rm -f $SHM_FILE $SEM_FILE"
    exit 2
fi

for cmd in fusermount3 python3 mountpoint truncate; do
    command -v "$cmd" >/dev/null || { echo "[중단] $cmd 이 없습니다."; exit 2; }
done

mkdir -p /tmp/fuse_root                         # 데몬에 하드코딩된 백업 루트
TMPDIR_CHK="$(mktemp -d /tmp/caafs_shmcheck_XXXXXX)"

# ---------------------------------------------------------------------------
# 실행
# ---------------------------------------------------------------------------
run_mismatch_case 100
run_mismatch_case 1048576
run_absent_case

echo
echo "PASS $PASS / FAIL $FAIL"
[ "$FAIL" -eq 0 ]
