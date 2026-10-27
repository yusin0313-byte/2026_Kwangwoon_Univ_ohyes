#!/usr/bin/env bash
#
# CAAFS 벤치마크 공통 함수 — 다른 스크립트가 source 해서 쓴다.
#
# QA-LEVEL: L2
# QA-WHAT:  벤치마크 실행 공통부(격리 점검·결과 폴더·환경 기록·FUSE 데몬 기동·
#           정책 설정·문맥 갱신기·정리)
# QA-NEEDS: Linux, fuse3, setfattr, python3(posix_ipc), 빌드된 caafs_daemon
# QA-RUN:   직접 실행하지 않는다. micro.sh / macro.sh / pipeline.sh 가 source 한다.
#
# 원본: QA/performance/run_performance_eval.sh 의 cleanup·데몬 기동·정책 세대 토큰
#       부분을 옮겨 와 함수로 나눴다(2026-10-19).
#
# 설계 메모
# - 데몬 옵션은 기본 "-f -s" 다. test.sh 는 "-f -s -d -o allow_other" 로 띄운다.
#   -d(디버그 출력)는 요청마다 stderr 에 쓰므로 비용이 다르다. --daemon-debug 로
#   배포와 같은 조건도 잴 수 있다.
# - 정책 줄이 참조하는 축의 갱신시각이 임계(WiFi 90초, 프로세스 5초 …)를 넘으면
#   데몬이 CONTEXT_TIMEOUT 으로 막는다. 측정이 길어지면 "통과 경로" 대신 "차단 경로" 를
#   재게 되므로, 측정 중에는 bench_context.py 가 2초마다 갱신시각을 새로 찍는다.

set -u

BENCH_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
REPO_ROOT="$(cd "$BENCH_DIR/../.." && pwd -P)"
BENCH_BIN="$BENCH_DIR/bin"
BACKING_ROOT="/tmp/fuse_root"

DAEMON_PID=""
CONTEXT_PID=""
MOUNT_DIR=""
BACKING_DIR=""
VIEW_DIR=""
OUT_DIR=""
RAW_DIR=""
IPC_CREATED=0
DAEMON_DEBUG=0
EXTRA_CLEANUP=""      # 스크립트별 추가 정리 함수 이름

bl_log() { printf '[%s] %s\n' "$(date '+%H:%M:%S')" "$*"; }

bl_need_cmd() {
    command -v "$1" >/dev/null 2>&1 || {
        printf '필수 명령이 없습니다: %s\n' "$1" >&2
        exit 3
    }
}

# 실제 스택·다른 측정과 겹치지 않는지 확인한다. 공유 메모리 writer 가 둘이면 값이 섞인다.
bl_preflight_isolated() {
    local cmd
    for cmd in python3 setfattr getfattr mountpoint mktemp tee; do
        bl_need_cmd "$cmd"
    done
    if ! command -v fusermount3 >/dev/null 2>&1 && ! command -v fusermount >/dev/null 2>&1; then
        printf 'fusermount3/fusermount 가 없습니다.\n' >&2
        exit 3
    fi
    if [ ! -x "$REPO_ROOT/caafs_daemon" ]; then
        printf 'caafs_daemon 이 없습니다. 저장소 루트에서 make clean && make 를 먼저 하세요.\n' >&2
        exit 3
    fi
    if pgrep -f '(^|/)context_aggregator([[:space:]]|$)' >/dev/null 2>&1; then
        printf 'context_aggregator 가 실행 중입니다. ./test.sh stop 후 다시 실행하세요.\n' >&2
        exit 3
    fi
    if pgrep -f '(^|/)caafs_daemon([[:space:]]|$)' >/dev/null 2>&1; then
        printf 'caafs_daemon 이 이미 실행 중입니다. 측정 잡음이 되므로 ./test.sh stop 후 다시 실행하세요.\n' >&2
        exit 3
    fi
    if [ -e /dev/shm/caafs_context ] || [ -e /dev/shm/sem.caafs_sema ]; then
        cat >&2 <<'EOF'
기존 CAAFS 공유 메모리 또는 세마포어가 남아 있습니다.
실제 스택 상태를 덮어쓰지 않도록 중단합니다. 스택을 내린 뒤 정리하세요:
  python3 QA/tools/fake_context.py --unlink
EOF
        exit 3
    fi
}

# 결과 폴더를 만들고 이후 출력을 실행 로그에 같이 남긴다.
#   $1 = 측정 종류(micro/macro/pipeline), $2 = 결과 최상위(없으면 기본값)
bl_init_run() {
    local kind="$1" root="${2:-$REPO_ROOT/QA/.artifacts/benchmark}"
    RUN_ID="${kind}_$(date +%Y%m%d_%H%M%S)_$$"
    OUT_DIR="$root/$RUN_ID"
    mkdir -p "$OUT_DIR/raw"
    OUT_DIR="$(cd "$OUT_DIR" && pwd -P)"   # 데몬이 chdir 하므로 절대 경로로 굳힌다
    RAW_DIR="$OUT_DIR/raw"
    POLICY_GENERATION_FILE="$OUT_DIR/policy-generation"
    printf 'COMMITTED:bench-%s\n' "$RUN_ID" >"$POLICY_GENERATION_FILE"
    # tee 는 Ctrl+C 를 무시해야 한다. 같이 죽으면 정리 함수가 출력하는 순간 SIGPIPE 로
    # 스크립트가 죽어 정리가 중간에 끊긴다. tee 는 스크립트가 끝나 입력이 닫히면 스스로 끝난다.
    exec > >(trap '' INT TERM; exec tee "$OUT_DIR/execution.log") 2>&1
    bl_log "결과 폴더: $OUT_DIR"
}

# 재현에 필요한 환경을 남긴다. 측정 전과 후에 한 번씩 부른다.
#   $1 = 파일 이름 접미사(before/after)
bl_collect_env() {
    local tag="$1" file="$OUT_DIR/environment-$1.txt"
    {
        echo "# 수집 시각: $(date -Is) ($tag)"
        echo "## 시스템";       uname -a
        [ -r /etc/os-release ] && grep -E '^(PRETTY_NAME|VERSION_ID)=' /etc/os-release
        echo "가상화: $(systemd-detect-virt 2>/dev/null || echo unknown)"
        echo "## CPU";          lscpu 2>/dev/null | grep -E '^(Model name|CPU\(s\)|Thread|MHz)' || nproc
        echo "governor: $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor 2>/dev/null || echo 확인불가)"
        echo "## 메모리";       free -m
        echo "## 백킹 파일시스템"; df -T "$BACKING_ROOT" 2>/dev/null; findmnt -T "$BACKING_ROOT" 2>/dev/null
        echo "## 버전"
        (fusermount3 --version 2>&1 || fusermount --version 2>&1) | head -1
        pkg-config --modversion fuse3 2>/dev/null | sed 's/^/libfuse3 /'
        gcc --version 2>/dev/null | head -1
        python3 --version 2>&1
        echo "## 데몬 옵션: $(bl_daemon_opts_text)"
        echo "## 부하";         uptime
        top -bn1 2>/dev/null | head -20
    } >"$file" 2>&1
}

bl_daemon_opts_text() {
    if [ "$DAEMON_DEBUG" -eq 1 ]; then echo "-f -s -d (test.sh 와 같음)"; else echo "-f -s"; fi
}

# 벤치마크용 공유 메모리를 만들고 현실적 문맥을 기록한 뒤, 백그라운드 갱신기를 띄운다.
bl_context_start() {
    python3 "$BENCH_DIR/bench_context.py" --once || { echo '문맥 기록 실패' >&2; exit 4; }
    IPC_CREATED=1
    python3 "$BENCH_DIR/bench_context.py" --loop 2 >>"$OUT_DIR/context_refresher.log" 2>&1 &
    CONTEXT_PID=$!
}

bl_context_stop() {
    if [ -n "$CONTEXT_PID" ] && kill -0 "$CONTEXT_PID" 2>/dev/null; then
        kill -TERM "$CONTEXT_PID" 2>/dev/null || true
        wait "$CONTEXT_PID" 2>/dev/null || true
    fi
    CONTEXT_PID=""
}

# 백킹 작업 폴더와 임시 마운트 지점을 정하고 데몬을 띄운다.
bl_daemon_start() {
    BACKING_DIR="$BACKING_ROOT/.bench_$RUN_ID"
    mkdir -p "$BACKING_DIR"
    MOUNT_DIR="$(mktemp -d /tmp/caafs_bench_mount_XXXXXX)"
    VIEW_DIR="$MOUNT_DIR/.bench_$RUN_ID"

    local opts=(-f -s)
    [ "$DAEMON_DEBUG" -eq 1 ] && opts+=(-d)
    bl_log "FUSE 데몬 기동: $MOUNT_DIR (옵션: ${opts[*]})"
    (
        trap - INT TERM
        cd "$OUT_DIR"
        # 계측용 환경변수는 지우고(측정에 비용이 섞임) 정책 캐시는 기본값(켜짐)으로 둔다.
        exec env -u CAAFS_POLICY_TRACE -u CAAFS_READDIR_PROFILE \
            -u CAAFS_POLICY_CACHE_PROFILE -u CAAFS_POLICY_CACHE \
            -u CAAFS_TAIL_LATENCY_TRACE \
            CAAFS_POLICY_GENERATION_FILE="$POLICY_GENERATION_FILE" \
            CAAFS_LOG_FILE="$OUT_DIR/fuse_daemon.log" \
            "$REPO_ROOT/caafs_daemon" "$MOUNT_DIR" "${opts[@]}"
    ) >>"$OUT_DIR/daemon_stdout.log" 2>&1 &
    DAEMON_PID=$!

    local _
    for _ in $(seq 1 50); do
        mountpoint -q "$MOUNT_DIR" 2>/dev/null && break
        sleep 0.2
    done
    if ! mountpoint -q "$MOUNT_DIR" 2>/dev/null; then
        printf 'FUSE 마운트 실패. %s 를 보세요.\n' "$OUT_DIR/daemon_stdout.log" >&2
        exit 4
    fi
    [ -d "$VIEW_DIR" ] || { printf '마운트에 작업 폴더가 안 보입니다: %s\n' "$VIEW_DIR" >&2; exit 4; }
    echo "$DAEMON_PID" >"$OUT_DIR/daemon.pid"
}

# 정책 세대 토큰을 원자적으로 바꾼다(데몬 정책 캐시 무효화 계약 — src/policy_generation.py 와 같은 형식).
bl_publish_generation() {
    local state="$1" token="$2" tmp
    tmp="$(mktemp "${POLICY_GENERATION_FILE}.XXXXXX")"
    printf '%s:%s\n' "$state" "$token" >"$tmp"
    chmod 0644 "$tmp"
    mv -f "$tmp" "$POLICY_GENERATION_FILE"
}

# 백킹 경로에 정책을 쓴다. 마운트로는 정책 xattr 을 쓸 수 없다(설계상 -EACCES).
#   $1 = 백킹 경로, $2 = 정책 blob(줄바꿈으로 여러 줄)
bl_set_policy() {
    local path="$1" blob="$2" token status
    token="bench-$$-${RANDOM}-$(date +%s%N)"
    bl_publish_generation UPDATING "$token"
    if setfattr -n user.cafs.policy -v "$blob" "$path"; then
        bl_publish_generation COMMITTED "$token"
        return 0
    fi
    status=$?
    bl_publish_generation ABORTED "$token" || true
    return "$status"
}

bl_cleanup() {
    local status=$?
    trap - EXIT INT TERM
    [ -n "$EXTRA_CLEANUP" ] && "$EXTRA_CLEANUP" || true
    bl_context_stop

    if [ -n "$DAEMON_PID" ] && kill -0 "$DAEMON_PID" 2>/dev/null; then
        kill -TERM "$DAEMON_PID" 2>/dev/null || true
        local _
        for _ in $(seq 1 50); do
            kill -0 "$DAEMON_PID" 2>/dev/null || break
            sleep 0.1
        done
    fi
    if [ -n "$MOUNT_DIR" ] && mountpoint -q "$MOUNT_DIR" 2>/dev/null; then
        # 누가 아직 마운트 안을 쓰고 있으면(busy) 일반 언마운트가 실패한다 → 지연 언마운트(-z)
        fusermount3 -u "$MOUNT_DIR" 2>/dev/null || fusermount -u "$MOUNT_DIR" 2>/dev/null \
            || fusermount3 -uz "$MOUNT_DIR" 2>/dev/null || fusermount -uz "$MOUNT_DIR" 2>/dev/null \
            || printf '[경고] 언마운트 실패: %s\n' "$MOUNT_DIR" >&2
    fi
    if [ -n "$DAEMON_PID" ] && kill -0 "$DAEMON_PID" 2>/dev/null; then
        kill -KILL "$DAEMON_PID" 2>/dev/null || true
    fi
    [ -n "$OUT_DIR" ] && bl_compress_logs   # 데몬이 멈춘 뒤에 압축한다(쓰는 중이면 깨진다)
    # 이 실행이 만든 고정 접두사 폴더만 지운다.
    if [ -n "$BACKING_DIR" ] && [[ "$BACKING_DIR" == "$BACKING_ROOT/.bench_"* ]] && [ -d "$BACKING_DIR" ]; then
        rm -rf -- "$BACKING_DIR"
    fi
    if [ -n "$MOUNT_DIR" ] && [[ "$MOUNT_DIR" == /tmp/caafs_bench_mount_* ]] && [ -d "$MOUNT_DIR" ]; then
        rmdir -- "$MOUNT_DIR" 2>/dev/null || true
    fi
    if [ "$IPC_CREATED" -eq 1 ]; then
        python3 "$REPO_ROOT/QA/tools/fake_context.py" --unlink >/dev/null 2>&1 || true
    fi
    bl_leftover_report
    exit "$status"
}

# 정리가 끝났는지 눈으로 확인할 수 있게 남은 것을 출력한다. 정상이면 한 줄.
bl_leftover_report() {
    local left=()
    [ -n "$MOUNT_DIR" ] && mountpoint -q "$MOUNT_DIR" 2>/dev/null && left+=("마운트 $MOUNT_DIR")
    [ -n "$MOUNT_DIR" ] && [ -d "$MOUNT_DIR" ] && left+=("마운트 폴더 $MOUNT_DIR")
    [ -n "$BACKING_DIR" ] && [ -d "$BACKING_DIR" ] && left+=("백킹 작업 폴더 $BACKING_DIR")
    [ -n "$DAEMON_PID" ] && kill -0 "$DAEMON_PID" 2>/dev/null && left+=("데몬 PID $DAEMON_PID")
    [ -n "$CONTEXT_PID" ] && kill -0 "$CONTEXT_PID" 2>/dev/null && left+=("문맥 갱신기 PID $CONTEXT_PID")
    if [ "$IPC_CREATED" -eq 1 ]; then
        [ -e /dev/shm/caafs_context ] && left+=("/dev/shm/caafs_context")
        [ -e /dev/shm/sem.caafs_sema ] && left+=("/dev/shm/sem.caafs_sema")
    fi
    if [ ${#left[@]} -eq 0 ]; then
        bl_log "정리 확인: 남은 것 없음 (결과 폴더만 남김: ${OUT_DIR:-없음})"
    else
        bl_log "[경고] 정리 후 남은 것: ${left[*]}"
        bl_log "        bash QA/benchmark/cleanup_leftovers.sh --fix 로 지울 수 있다"
    fi
}

# 데몬 로그는 호출마다 한 줄이라 정식 측정이면 수십 MB 가 된다. 점검을 마친 뒤 압축한다.
bl_compress_logs() {
    local f
    for f in "$OUT_DIR/fuse_daemon.log" "$OUT_DIR/fuse_daemon.log.1"; do
        [ -f "$f" ] && [ "$(stat -c %s "$f")" -gt 5000000 ] && gzip -f "$f"
    done
    return 0
}

# 측정이 끝난 뒤 데몬 로그에서 "측정이 오염되지 않았는지" 를 센다.
#   CONTEXT_TIMEOUT: 문맥 갱신이 끊겨 통과 대신 차단을 잰 경우(0 이어야 함)
#   POLICY_COPY    : copy_hint 가 새 파일에 정책을 붙인 경우(0 이어야 함)
bl_sanity_counts() {
    local log="$OUT_DIR/fuse_daemon.log" timeout copy
    timeout=$(grep -c 'CONTEXT_TIMEOUT\|context timeout' "$log" 2>/dev/null || true)
    copy=$(grep -c '\[POLICY_COPY\]' "$log" 2>/dev/null || true)
    {
        echo "context_timeout_lines=${timeout:-0}"
        echo "policy_copy_lines=${copy:-0}"
    } >"$OUT_DIR/sanity.txt"
    bl_log "점검: CONTEXT_TIMEOUT ${timeout:-0}줄, POLICY_COPY ${copy:-0}줄 (둘 다 0 이어야 정상)"
}

# 라운드마다 순서를 돌린다: rotate 1 a b c → b c a
bl_rotate() {
    local shift_by="$1"; shift
    local items=("$@") n=$# i
    for ((i = 0; i < n; i++)); do
        printf '%s ' "${items[$(((i + shift_by) % n))]}"
    done
}
