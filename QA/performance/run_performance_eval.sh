#!/usr/bin/env bash
#
# CAAFS 성능 평가 실행기
#
# QA-LEVEL: L2
# QA-WHAT:  일반 파일시스템 / FUSE 무정책 / FUSE 정책의 성능과
#           공유 메모리 문맥 전환 후 FUSE 차단 지연을 같은 형식으로 측정한다.
# QA-NEEDS: Linux, fuse3, caafs_daemon(사전 빌드), Python 의존성(posix_ipc),
#           setfattr. context_aggregator 는 반드시 꺼져 있어야 한다.
# QA-RUN:   bash QA/performance/run_performance_eval.sh
#
# 결과는 QA/.artifacts/performance/<실행ID>/ 에만 쓴다. 이 디렉터리는
# QA/.gitignore 에 의해 무시되므로, 결과 폴더만 열어도 README.md 와 report.md 로
# 측정 조건·수치·한계·원시 CSV 위치를 확인할 수 있다.
#
# 기본값은 각 지점 100회다. --quick 은 사전 점검용 10회이며 공식 수치로 쓰면 안 된다.

set -Eeuo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

RUNS=100
LARGE_MIB=64
OUTPUT_ROOT="$REPO_ROOT/QA/.artifacts/performance"
QUICK=0
TRACE_TAIL_LATENCY=0
WARMUP=0
POLICY_CACHE="on"
POLICY_CACHE_PROFILE=0
PROFILE_PTRACE_WRAPPER=""
ONLY_INHERITANCE_DEPTH=0

usage() {
    cat <<'EOF'
사용법:
  bash QA/performance/run_performance_eval.sh [옵션]

옵션:
  --runs N        각 측정 지점의 반복 횟수 (기본 100, 공식 평가는 100 이상)
  --large-mib N   순차 읽기/쓰기 파일 크기 MiB (기본 64)
  --output DIR    결과 최상위 폴더 (기본 QA/.artifacts/performance)
  --policy-cache on|off
                  daemon 정책 상속 캐시를 명시적으로 켜거나 끔 (기본 on)
  --warmup N      각 상속 깊이의 공식 측정 전 예열 횟수 (기본 0)
  --only-inheritance-depth
                  상속 깊이 1, 5, 10, 20만 측정
  --policy-cache-profile
                  별도 진단용 캐시 카운터 활성화(공식 시간 측정에는 사용 금지)
  --profile-ptrace-wrapper PATH
                  별도 진단 daemon wrapper를 사용하고 gdb로 실제 카운터를 읽음
  --quick         사전 점검용: 10회, 8 MiB. 결과 보고서에 비공식으로 표기됨
  --trace-tail-latency  꼬리 지연 원인 추적 CSV를 별도 생성(공식 수치 비교용 아님)
  -h, --help      이 도움말 표시

사전 조건:
  1. Linux에서 실행한다.
  2. 저장소 루트에서 caafs_daemon을 먼저 빌드한다.
  3. context_aggregator와 기존 성능 평가 실행을 종료한다.
  4. /dev/shm/caafs_context 와 /dev/shm/sem.caafs_sema 가 남아 있지 않아야 한다.
     이 스크립트는 측정을 위해 자체 공유 메모리를 만들고 종료 시 제거한다.

결과:
  QA/.artifacts/performance/<실행ID>/README.md 를 먼저 읽는다.
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --runs)
            RUNS="${2:-}"
            shift 2
            ;;
        --large-mib)
            LARGE_MIB="${2:-}"
            shift 2
            ;;
        --output)
            OUTPUT_ROOT="${2:-}"
            shift 2
            ;;
        --policy-cache)
            POLICY_CACHE="${2:-}"
            shift 2
            ;;
        --warmup)
            WARMUP="${2:-}"
            shift 2
            ;;
        --only-inheritance-depth)
            ONLY_INHERITANCE_DEPTH=1
            shift
            ;;
        --policy-cache-profile)
            POLICY_CACHE_PROFILE=1
            shift
            ;;
        --profile-ptrace-wrapper)
            POLICY_CACHE_PROFILE=1
            PROFILE_PTRACE_WRAPPER="${2:-}"
            shift 2
            ;;
        --quick)
            QUICK=1
            RUNS=10
            LARGE_MIB=8
            shift
            ;;
        --trace-tail-latency)
            TRACE_TAIL_LATENCY=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            printf '알 수 없는 옵션: %s\n\n' "$1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

case "$RUNS" in
    ''|*[!0-9]*) printf '%s\n' '--runs 는 1 이상의 정수여야 합니다.' >&2; exit 2 ;;
esac
case "$LARGE_MIB" in
    ''|*[!0-9]*) printf '%s\n' '--large-mib 는 1 이상의 정수여야 합니다.' >&2; exit 2 ;;
esac
case "$WARMUP" in
    ''|*[!0-9]*) printf '%s\n' '--warmup 은 0 이상의 정수여야 합니다.' >&2; exit 2 ;;
esac
case "$POLICY_CACHE" in
    on) POLICY_CACHE_VALUE=1 ;;
    off) POLICY_CACHE_VALUE=0 ;;
    *) printf '%s\n' '--policy-cache 는 on 또는 off여야 합니다.' >&2; exit 2 ;;
esac
[ "$RUNS" -ge 1 ] || { printf '%s\n' '--runs 는 1 이상이어야 합니다.' >&2; exit 2; }
[ "$LARGE_MIB" -ge 1 ] || { printf '%s\n' '--large-mib 는 1 이상이어야 합니다.' >&2; exit 2; }
if [ -n "$PROFILE_PTRACE_WRAPPER" ] && [ ! -x "$PROFILE_PTRACE_WRAPPER" ]; then
    printf '실행 가능한 profile ptrace wrapper가 아닙니다: %s\n' "$PROFILE_PTRACE_WRAPPER" >&2
    exit 2
fi

if [ "$(uname -s)" != "Linux" ]; then
    printf '이 스크립트는 FUSE3와 POSIX 공유 메모리를 사용하는 Linux에서만 실행할 수 있습니다.\n' >&2
    exit 3
fi

need_cmd() {
    command -v "$1" >/dev/null 2>&1 || {
        printf '필수 명령이 없습니다: %s\n' "$1" >&2
        exit 3
    }
}

for cmd in bash python3 setfattr find mountpoint mktemp tee; do
    need_cmd "$cmd"
done

if ! command -v fusermount3 >/dev/null 2>&1 && ! command -v fusermount >/dev/null 2>&1; then
    printf 'FUSE 언마운트 명령(fusermount3 또는 fusermount)이 없습니다.\n' >&2
    exit 3
fi

if [ ! -x "$REPO_ROOT/caafs_daemon" ]; then
    printf 'caafs_daemon 이 없습니다. 저장소 루트에서 먼저 make 를 실행하세요.\n' >&2
    exit 3
fi

if command -v pgrep >/dev/null 2>&1 \
    && pgrep -f '(^|/)context_aggregator([[:space:]]|$)' >/dev/null 2>&1; then
    printf 'context_aggregator 가 실행 중입니다. 공유 메모리 writer 충돌을 막기 위해 종료 후 다시 실행하세요.\n' >&2
    exit 3
fi

# 다른 실행 또는 사용자의 실제 스택 문맥을 절대 덮어쓰지 않는다.
if [ -e /dev/shm/caafs_context ] || [ -e /dev/shm/sem.caafs_sema ]; then
    cat >&2 <<'EOF'
기존 CAAFS 공유 메모리 또는 세마포어가 있습니다.
이 스크립트는 측정을 위해 문맥을 직접 기록하므로, 실제 실행 상태를 덮어쓰지 않도록 중단합니다.
실제 스택을 정상 종료한 뒤 남은 IPC인지 확인하고 정리한 후 다시 실행하세요.
EOF
    exit 3
fi

RUN_ID="perf_cache_${POLICY_CACHE}_$(date +%Y%m%d_%H%M%S)_$$"
OUT_DIR="$OUTPUT_ROOT/$RUN_ID"
RAW_DIR="$OUT_DIR/raw"
WARMUP_DIR="$OUT_DIR/warmup"
CHART_DIR="$OUT_DIR/charts"
mkdir -p "$RAW_DIR" "$WARMUP_DIR" "$CHART_DIR"
# FUSE daemon은 결과 폴더로 chdir하므로, 자식에게 전달할 trace 출력 경로는
# 반드시 절대 경로여야 한다. 상대 경로면 daemon이 다른 위치를 찾아 CSV를 못 연다.
OUT_DIR="$(cd "$OUT_DIR" && pwd -P)"
RAW_DIR="$OUT_DIR/raw"
WARMUP_DIR="$OUT_DIR/warmup"
CHART_DIR="$OUT_DIR/charts"
POLICY_GENERATION_FILE="$OUT_DIR/policy-generation"

EXEC_LOG="$OUT_DIR/execution.log"
exec > >(tee "$EXEC_LOG") 2>&1

BACKING_ROOT="/tmp/fuse_root"
WORK_NAME=".perf_${RUN_ID}"
BACKING_DIR="$BACKING_ROOT/$WORK_NAME"
MOUNT_DIR="$(mktemp -d /tmp/caafs_perf_mount_XXXXXX)"
VIEW_DIR="$MOUNT_DIR/$WORK_NAME"
DAEMON_PID=""
IPC_CREATED=0

FS_RAW="$RAW_DIR/filesystem_operations.csv"
TRANSITION_RAW="$RAW_DIR/context_to_block.csv"
SCALABILITY_RAW="$RAW_DIR/scalability.csv"
TRACE_MEASUREMENT_RAW="$RAW_DIR/tail_latency_trace.measurement.csv"
SCALABILITY_WARMUP_RAW="$WARMUP_DIR/inheritance_depth.csv"

cleanup() {
    local status=$?
    trap - EXIT INT TERM

    # foreground FUSE에 TERM을 보내 fuse_main의 정상 종료와 destroy hook을 먼저
    # 유도한다. profile 카운터는 destroy hook에서 기록된다.
    if [ -n "$DAEMON_PID" ] && kill -0 "$DAEMON_PID" 2>/dev/null; then
        kill -TERM "$DAEMON_PID" 2>/dev/null || true
        for _ in $(seq 1 100); do
            kill -0 "$DAEMON_PID" 2>/dev/null || break
            sleep 0.1
        done
    fi

    if mountpoint -q "$MOUNT_DIR" 2>/dev/null; then
        fusermount3 -u "$MOUNT_DIR" 2>/dev/null \
            || fusermount -u "$MOUNT_DIR" 2>/dev/null \
            || umount "$MOUNT_DIR" 2>/dev/null \
            || printf '[경고] FUSE 언마운트 실패: %s\n' "$MOUNT_DIR" >&2
    fi

    if [ -n "$DAEMON_PID" ] && kill -0 "$DAEMON_PID" 2>/dev/null; then
        kill -TERM "$DAEMON_PID" 2>/dev/null || true
        wait "$DAEMON_PID" 2>/dev/null || true
    fi

    # 삭제 대상은 이 실행이 만든 고정 접두사의 하위 디렉터리만 허용한다.
    if [ -d "$BACKING_DIR" ] && [[ "$BACKING_DIR" == "$BACKING_ROOT/.perf_"* ]]; then
        rm -rf -- "$BACKING_DIR"
    fi
    if [ -d "$MOUNT_DIR" ] && [[ "$MOUNT_DIR" == /tmp/caafs_perf_mount_* ]]; then
        rmdir -- "$MOUNT_DIR" 2>/dev/null || true
    fi
    if [ "$IPC_CREATED" -eq 1 ]; then
        python3 "$REPO_ROOT/QA/tools/fake_context.py" --unlink >>"$EXEC_LOG" 2>&1 || true
    fi
    if [ "$TRACE_TAIL_LATENCY" -eq 1 ]; then
        python3 - <<'PY' >>"$EXEC_LOG" 2>&1 || true
import posix_ipc
try:
    posix_ipc.unlink_shared_memory('/caafs_tail_latency_trace')
except posix_ipc.ExistentialError:
    pass
PY
    fi
    exit "$status"
}
trap cleanup EXIT INT TERM

write_environment() {
    {
        printf '# 실행 환경\n\n'
        printf '%-22s %s\n' '실행 ID' "$RUN_ID"
        printf '%-22s %s\n' '실행 시각' "$(date --iso-8601=seconds)"
        printf '%-22s %s\n' '반복 횟수' "$RUNS"
        printf '%-22s %s\n' '상속 깊이 예열' "$WARMUP"
        printf '%-22s %s\n' '정책 캐시' "$POLICY_CACHE (CAAFS_POLICY_CACHE=$POLICY_CACHE_VALUE)"
        printf '%-22s %s\n' '캐시 프로파일' "$POLICY_CACHE_PROFILE"
        printf '%-22s %s\n' 'profile ptrace wrapper' "${PROFILE_PTRACE_WRAPPER:-disabled}"
        printf '%-22s %s\n' '상속 깊이만 측정' "$ONLY_INHERITANCE_DEPTH"
        printf '%-22s %s MiB\n' '대용량 파일' "$LARGE_MIB"
        printf '%-22s %s\n' '공식 평가 가능' "$([ "$RUNS" -ge 100 ] && [ "$QUICK" -eq 0 ] && printf yes || printf no)"
        printf '%-22s %s\n' '꼬리 지연 trace' "$([ "$TRACE_TAIL_LATENCY" -eq 1 ] && printf enabled || printf disabled)"
        printf '\n## 시스템\n\n```text\n'
        uname -a
        printf '\n## CPU\n\n'
        lscpu 2>/dev/null || true
        printf '\n## 메모리\n\n'
        free -h 2>/dev/null || true
        printf '\n## 마운트\n\n'
        findmnt -T "$BACKING_ROOT" 2>/dev/null || true
        printf '\n## 도구 버전\n\n'
        python3 --version
        fusermount3 --version 2>/dev/null || fusermount --version 2>/dev/null || true
        printf 'FUSE daemon binary: '
        ls -l "$REPO_ROOT/caafs_daemon" 2>/dev/null || printf '(unavailable)\n'
        printf 'CPU governor: '
        cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor 2>/dev/null || printf '(unavailable)\n'
        printf 'Page cache 정책: cold/warm cache를 강제로 초기화하지 않음. 실제 사용 환경의 혼합 캐시 결과.\n'
        printf '주의: 실행 중인 백그라운드 작업, CPU governor, 디스크 상태는 결과에 영향을 줌.\n'
    } > "$OUT_DIR/environment.txt"
}

write_intro_files() {
    # Markdown 안의 `...` 표기를 셸 명령 치환으로 해석하지 않도록 heredoc을 인용한다.
    cat > "$OUT_DIR/README.md" <<'EOF'
# CAAFS 성능 평가 결과

이 폴더 하나가 실행 결과의 완결된 묶음입니다. 먼저 **report.md**를 읽으세요.

| 파일 | 내용 |
| --- | --- |
| report.md | 결과 요약, 지표 정의, 미측정 항목과 해석 주의사항 |
| summary.md | 평균·중앙값·최소·최대·p95·p99와 FUSE 오버헤드 표 |
| summary.csv | summary.md와 같은 수치의 기계 판독용 CSV |
| environment.txt | 하드웨어·커널·마운트·실행 옵션 |
| raw/filesystem_operations.csv | 파일시스템 작업별 원시 monotonic timestamp |
| raw/context_to_block.csv | 공유 메모리 갱신→FUSE EACCES 원시 monotonic timestamp |
| raw/scalability.csv | 정책 수·상속 깊이·파일 수 확장성 원시값 |
| charts/*.svg | 확장성 그래프(SVG) |
| execution.log | 실행 중 진단 로그와 FUSE daemon 로그 |

## 측정 단위와 기준

- 시간 원본은 Python `time.monotonic_ns()`이며 단위는 ns이다.
- 보고서의 지연시간 단위는 ms, 정책 판정처럼 짧은 항목은 µs도 병기한다.
- 기본 실행은 모든 지점 **100회**다. `--quick` 결과는 사전 점검용이며 공식 성능 수치로 사용하면 안 된다.
- 일반 파일시스템은 FUSE backing directory를 직접 접근한다. FUSE 두 모드는 같은 파일과 같은 마운트를 사용한다.
- `FUSE 정책` 모드는 현재 문맥에 **일치하지 않는 정책**을 붙인다. 따라서 접근은 허용되지만 정책 xattr 파싱·판정·부모 탐색 비용은 포함한다.

## 해석에서 반드시 구분할 것

`공유 메모리 갱신 → FUSE EACCES`는 보안 집행 지연이다. Nautilus 목록 변화는 포함하지 않는다.
UI 새로고침은 별도 측정 대상이며, 현재 저장소에는 화면 변화의 monotonic timestamp를 찍는 자동 probe가 없으므로 이 실행에서는 의도적으로 `미측정`으로 기록된다.
EOF
}

log() { printf '[%s] %s\n' "$(date '+%H:%M:%S')" "$*"; }

prepare_fixture() {
    log '성능용 파일·디렉터리 fixture를 생성합니다.'
    if [ "$ONLY_INHERITANCE_DEPTH" -eq 1 ]; then
        mkdir -p "$BACKING_DIR/data/scale"
        return
    fi
    python3 - "$BACKING_DIR" "$LARGE_MIB" <<'PY'
import os
import sys

root = sys.argv[1]
large_mib = int(sys.argv[2])
data = os.path.join(root, "data")
os.makedirs(data, exist_ok=True)

def make_file(path, size):
    block = b"CAAFS-PERF\n" * (1024 * 64 // 11)
    with open(path, "wb") as fp:
        remain = size
        while remain:
            chunk = block[:min(remain, len(block))]
            fp.write(chunk)
            remain -= len(chunk)

make_file(os.path.join(data, "read_1B.bin"), 1)
make_file(os.path.join(data, "read_4KiB.bin"), 4 * 1024)
make_file(os.path.join(data, "read_1MiB.bin"), 1024 * 1024)
make_file(os.path.join(data, "copy_source_1MiB.bin"), 1024 * 1024)
make_file(os.path.join(data, "sequential.bin"), large_mib * 1024 * 1024)

for count in (100, 1000, 10000):
    listing = os.path.join(data, "scale", f"listing_{count}")
    os.makedirs(listing, exist_ok=True)
    for index in range(count):
        with open(os.path.join(listing, f"entry_{index:05d}.txt"), "wb") as fp:
            fp.write(b"x")

os.makedirs(os.path.join(data, "scratch"), exist_ok=True)
os.makedirs(os.path.join(data, "scale", "policy_count"), exist_ok=True)
os.makedirs(os.path.join(data, "scale", "depth"), exist_ok=True)
PY
}

publish_policy_generation() {
    local state="$1" token="$2" temporary_path
    temporary_path="$(mktemp "${POLICY_GENERATION_FILE}.XXXXXX")"
    printf '%s:%s\n' "$state" "$token" >"$temporary_path"
    chmod 0644 "$temporary_path"
    mv -f "$temporary_path" "$POLICY_GENERATION_FILE"
}

set_policy_blob() {
    local path="$1" blob="$2"
    local token="performance-$$-${RANDOM}-$(date +%s%N)"
    publish_policy_generation UPDATING "$token"
    if setfattr -n user.cafs.policy -v "$blob" "$path"; then
        publish_policy_generation COMMITTED "$token"
        return 0
    else
        local status=$?
    fi
    publish_policy_generation ABORTED "$token" || true
    return "$status"
}

set_nonmatching_policy() {
    local path="$1" line_count="$2" blob="" i
    for ((i = 1; i <= line_count; i++)); do
        # 현재 문맥에는 존재하지 않는 WiFi 값이므로 접근은 허용하되, 정책 판정 비용은 발생한다.
        # 짧은 값으로 유지해 100줄도 일반 파일시스템의 xattr 크기 제한 안에 들어가게 한다.
        blob+="r${i}|X|X|z|X|X|X|X|deny"
        [ "$i" -lt "$line_count" ] && blob+=$'\n'
    done
    set_policy_blob "$path" "$blob"
}

apply_workload_policy() {
    # 10,000개 확장성 fixture 전체에 xattr을 붙일 필요는 없다. 그렇게 하면
    # 정책 없는 FUSE 측정 뒤에 수 분 동안 무출력 준비 작업만 하게 된다.
    # 아래 항목은 FUSE 성능 비교에서 실제 접근하는 파일·디렉터리 전부다.
    local items=(
        "$BACKING_DIR/data/read_1B.bin"
        "$BACKING_DIR/data/read_4KiB.bin"
        "$BACKING_DIR/data/read_1MiB.bin"
        "$BACKING_DIR/data/copy_source_1MiB.bin"
        "$BACKING_DIR/data/sequential.bin"
        "$BACKING_DIR/data/scratch"
        "$BACKING_DIR/data/scale/listing_100"
    )
    local item
    for item in "${items[@]}"; do
        set_nonmatching_policy "$item" 1
    done
}

measure_filesystem() {
    local mode="$1" root="$2"
    log "파일시스템 작업 측정: $mode"
    python3 - "$FS_RAW" "$mode" "$root" "$RUNS" "$LARGE_MIB" <<'PY'
import csv
import os
import shutil
import sys
import time

output, mode, root, runs, large_mib = sys.argv[1:]
runs = int(runs)
large_bytes = int(large_mib) * 1024 * 1024
data = os.path.join(root, "data")
scratch = os.path.join(data, "scratch")
os.makedirs(scratch, exist_ok=True)

header = ["category", "mode", "metric", "iteration", "start_monotonic_ns", "end_monotonic_ns", "duration_ns", "status", "detail"]
new_file = not os.path.exists(output) or os.path.getsize(output) == 0

def emit(metric, iteration, start, end, status="ok", detail=""):
    writer.writerow(["fuse_overhead", mode, metric, iteration, start, end, end - start, status, detail])

def timed(metric, action):
    for iteration in range(1, runs + 1):
        start = time.monotonic_ns()
        status, detail = "ok", ""
        try:
            action(iteration)
        except Exception as exc:  # 결과 CSV에 실패를 남기고 다음 반복을 계속한다.
            status, detail = "error", f"{type(exc).__name__}: {exc}"
        end = time.monotonic_ns()
        emit(metric, iteration, start, end, status, detail)

with open(output, "a", newline="", encoding="utf-8") as fp:
    writer = csv.writer(fp, lineterminator="\n")
    if new_file:
        writer.writerow(header)

    def read_all(name):
        path = os.path.join(data, name)
        def action(_):
            fd = os.open(path, os.O_RDONLY)
            try:
                while os.read(fd, 1024 * 1024):
                    pass
            finally:
                os.close(fd)
        return action

    def read_once(name, length):
        path = os.path.join(data, name)
        def action(_):
            fd = os.open(path, os.O_RDONLY)
            try:
                os.read(fd, length)
            finally:
                os.close(fd)
        return action

    timed("read_1B", read_once("read_1B.bin", 1))
    timed("read_4KiB", read_once("read_4KiB.bin", 4 * 1024))
    timed("read_1MiB", read_once("read_1MiB.bin", 1024 * 1024))
    timed(f"sequential_read_{large_mib}MiB", read_all("sequential.bin"))

    block = b"W" * (1024 * 1024)
    def sequential_write(iteration):
        path = os.path.join(scratch, f"write_{mode}_{iteration}.bin")
        try:
            with open(path, "wb", buffering=0) as out:
                for _ in range(large_mib):
                    out.write(block)
                out.flush()
                os.fsync(out.fileno())
        finally:
            if os.path.exists(path):
                os.unlink(path)
    timed(f"sequential_write_{large_mib}MiB_fsync", sequential_write)

    stat_path = os.path.join(data, "read_4KiB.bin")
    timed("stat", lambda _: os.stat(stat_path))

    list_path = os.path.join(data, "scale", "listing_100")
    timed("readdir_100_entries", lambda _: os.listdir(list_path))

    def create_delete(iteration):
        path = os.path.join(scratch, f"create_delete_{mode}_{iteration}.txt")
        fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        os.close(fd)
        os.unlink(path)
    timed("create_and_delete", create_delete)

    def rename(iteration):
        source = os.path.join(scratch, f"rename_source_{mode}_{iteration}.txt")
        target = os.path.join(scratch, f"rename_target_{mode}_{iteration}.txt")
        with open(source, "wb") as out:
            out.write(b"rename")
        try:
            os.rename(source, target)
        finally:
            for path in (source, target):
                if os.path.exists(path):
                    os.unlink(path)
    timed("rename", rename)

    source = os.path.join(data, "copy_source_1MiB.bin")
    def copy_file(iteration):
        target = os.path.join(scratch, f"copy_{mode}_{iteration}.bin")
        try:
            shutil.copyfile(source, target)
        finally:
            if os.path.exists(target):
                os.unlink(target)
    timed("copy_1MiB", copy_file)
PY
}

measure_context_to_block() {
    log '공유 메모리 갱신 → FUSE EACCES 지연을 측정합니다.'
    local target_backing="$BACKING_DIR/data/context_transition_target.txt"
    printf 'restricted' > "$target_backing"
    set_policy_blob "$target_backing" \
        'transition|X|X|AA:BB:CC:DD:EE:FF|X|X|X|X|deny'

    python3 - "$REPO_ROOT" "$VIEW_DIR/data/context_transition_target.txt" "$TRANSITION_RAW" "$RUNS" "$TRACE_TAIL_LATENCY" "$TRACE_MEASUREMENT_RAW" "$RUN_ID" <<'PY'
import argparse
import csv
import ctypes
import mmap
import os
import sys
import time

repo, target, output, runs, trace_enabled, trace_output, run_id = sys.argv[1:]
runs = int(runs)
trace_enabled = trace_enabled == "1"
sys.path.insert(0, os.path.join(repo, "QA", "tools"))
import fake_context as fc

TRACE_MAGIC = 0x4341414653545243
TRACE_SHM_NAME = "/caafs_tail_latency_trace"

class TailTraceState(ctypes.Structure):
    _fields_ = [
        ("magic", ctypes.c_uint64), ("version", ctypes.c_uint32),
        ("size", ctypes.c_uint32), ("generation", ctypes.c_uint64),
        ("event_id", ctypes.c_uint64),
        ("iteration", ctypes.c_uint64),
        ("detector_event_monotonic_ns", ctypes.c_uint64),
        ("detector_dgram_monotonic_ns", ctypes.c_uint64),
        ("aggregator_receive_monotonic_ns", ctypes.c_uint64),
        ("shm_write_start_monotonic_ns", ctypes.c_uint64),
        ("shm_write_end_monotonic_ns", ctypes.c_uint64),
        ("detector_type", ctypes.c_uint32), ("reserved", ctypes.c_uint32),
    ]

trace_fp = None
trace_writer = None
trace_generation = 0
trace_sequence = 0

def trace_emit(event_type, event_id, generation, iteration, timestamp, result, detail=""):
    if trace_writer is not None:
        trace_writer.writerow([event_type, event_id, run_id, iteration, timestamp,
                               os.getpid(), 0, "", generation, -1,
                               result, 0, detail])

if trace_enabled:
    trace_fp = open(trace_output, "w", newline="", encoding="utf-8")
    trace_writer = csv.writer(trace_fp)
    trace_writer.writerow(["event_type", "event_id", "run_id", "iteration", "monotonic_ns",
                           "process_id", "thread_id", "path_id", "context_generation",
                           "policy_status", "result", "errno", "detail"])

def context_args(wifi):
    return argparse.Namespace(
        wifi=wifi, wifi_signal=fc.DEFAULT_WIFI_SIGNAL,
        connected_wifi="", bt="", bt_rssi=fc.DEFAULT_BT_RSSI,
        connected_bt="", gw_mac="", subnet="", vpn="off",
        device="", process="",
        # fake_context.build_context() 가 2026-09-20 부터 읽는 신선도 인자.
        # None 이면 모든 축의 갱신시각을 지금으로 찍는다(낡은 축 없음).
        stale=None,
    )

def write_context(wifi, iteration):
    global trace_generation, trace_sequence
    context = fc.build_context(context_args(wifi))
    shm, sem = fc.open_shared_memory(create=True)
    mapped = mmap.mmap(shm.fd, shm.size)
    shm.close_fd()
    acquired = False
    try:
        sem.acquire(timeout=5)
        acquired = True
        # 이 시점이 '공유 메모리 갱신'의 시작 timestamp다.
        start = time.monotonic_ns()
        mapped[:ctypes.sizeof(fc.Context)] = bytes(context)
        end = time.monotonic_ns()
        event_id, generation = 0, 0
        if trace_enabled:
            trace_sequence += 1
            trace_generation += 1
            event_id = (os.getpid() << 32) | trace_sequence
            generation = trace_generation
            trace_shm = fc.posix_ipc.SharedMemory(TRACE_SHM_NAME)
            trace_mapped = mmap.mmap(trace_shm.fd, trace_shm.size)
            trace_shm.close_fd()
            try:
                state = TailTraceState()
                state.magic = TRACE_MAGIC
                state.version = 1
                state.size = ctypes.sizeof(TailTraceState)
                state.generation = generation
                state.event_id = event_id
                state.iteration = iteration
                state.shm_write_start_monotonic_ns = start
                state.shm_write_end_monotonic_ns = end
                trace_mapped[:ctypes.sizeof(TailTraceState)] = bytes(state)
            finally:
                trace_mapped.close()
            trace_emit("shared_memory_write_start", event_id, generation, iteration, start, "started")
            trace_emit("shared_memory_write_end", event_id, generation, iteration, end, "written")
        return start, end, event_id, generation
    finally:
        if acquired:
            sem.release()
        mapped.close()
        sem.close()

new_file = not os.path.exists(output) or os.path.getsize(output) == 0
with open(output, "a", newline="", encoding="utf-8") as fp:
    writer = csv.writer(fp, lineterminator="\n")
    if new_file:
        writer.writerow([
            "category", "iteration", "shm_write_start_monotonic_ns",
            "shm_write_end_monotonic_ns", "access_denied_monotonic_ns",
            "delay_ns", "attempts", "status", "detail"
        ])

    for iteration in range(1, runs + 1):
        # 이전 반복의 deny 문맥을 비운 뒤 watcher가 허용 상태를 볼 시간을 준다.
        write_context("", iteration)
        time.sleep(0.30)

        start, write_end, event_id, generation = write_context("AA:BB:CC:DD:EE:FF", iteration)
        deadline = start + 5_000_000_000
        attempts = 0
        status, detail, denied_at = "timeout", "5초 안에 EACCES를 관측하지 못함", 0
        while time.monotonic_ns() < deadline:
            attempts += 1
            try:
                fd = os.open(target, os.O_RDONLY)
                os.close(fd)
            except PermissionError:
                denied_at = time.monotonic_ns()
                status, detail = "ok", "EACCES observed"
                trace_emit("measurement_open_observed", event_id, generation, iteration,
                           denied_at, "EACCES")
                break
            except OSError as exc:
                detail = f"unexpected OSError: {exc}"
                status = "error"
                break
            time.sleep(0.001)
        delay = denied_at - write_end if denied_at else 0
        writer.writerow(["shared_memory_to_access_denied", iteration, start, write_end,
                         denied_at, delay, attempts, status, detail])
if trace_fp is not None:
    trace_fp.close()
PY
}

prepare_scalability_fixtures() {
    log '정책 확장성 fixture를 준비합니다.'
    local base="$BACKING_DIR/data/scale"
    local count depth path i

    if [ "$ONLY_INHERITANCE_DEPTH" -eq 0 ]; then
        for count in 1 10 50 100; do
            path="$base/policy_count/$count/target.txt"
            mkdir -p "$(dirname "$path")"
            printf 'policy-count-%s' "$count" > "$path"
            set_nonmatching_policy "$path" "$count"
        done
    fi

    for depth in 1 5 10 20; do
        path="$base/depth/$depth"
        mkdir -p "$path"
        for ((i = 1; i <= depth; i++)); do
            path="$path/d$i"
            mkdir -p "$path"
            set_nonmatching_policy "$path" 1
        done
        printf 'depth-%s' "$depth" > "$path/target.txt"
    done

    if [ "$ONLY_INHERITANCE_DEPTH" -eq 0 ]; then
        for count in 100 1000 10000; do
            set_nonmatching_policy "$base/listing_$count" 1
        done
    fi
}

measure_scalability() {
    log '정책 수·상속 깊이·파일 수 확장성을 측정합니다.'
    python3 - "$SCALABILITY_RAW" "$SCALABILITY_WARMUP_RAW" "$VIEW_DIR/data/scale" "$RUNS" "$WARMUP" "$ONLY_INHERITANCE_DEPTH" <<'PY'
import csv
import os
import sys
import time

output, warmup_output, base, runs, warmup, only_inheritance = sys.argv[1:]
runs = int(runs)
warmup = int(warmup)
only_inheritance = int(only_inheritance)
new_file = not os.path.exists(output) or os.path.getsize(output) == 0

header = ["category", "level", "iteration", "start_monotonic_ns", "end_monotonic_ns", "duration_ns", "status", "detail"]

def open_read(path):
    fd = os.open(path, os.O_RDONLY)
    try:
        os.read(fd, 1)
    finally:
        os.close(fd)

def measure(writer, category, level, iterations, action):
    for iteration in range(1, iterations + 1):
        start = time.monotonic_ns()
        status, detail = "ok", ""
        try:
            action()
        except Exception as exc:
            status, detail = "error", f"{type(exc).__name__}: {exc}"
        end = time.monotonic_ns()
        writer.writerow([category, level, iteration, start, end, end - start, status, detail])

if warmup:
    with open(warmup_output, "w", newline="", encoding="utf-8") as fp:
        writer = csv.writer(fp, lineterminator="\n")
        writer.writerow(header)
        for depth in (1, 5, 10, 20):
            target = os.path.join(base, "depth", str(depth), *[f"d{i}" for i in range(1, depth + 1)], "target.txt")
            measure(writer, "inheritance_depth_access", depth, warmup,
                    lambda path=target: open_read(path))

with open(output, "a", newline="", encoding="utf-8") as fp:
    writer = csv.writer(fp, lineterminator="\n")
    if new_file:
        writer.writerow(header)

    if not only_inheritance:
        for count in (1, 10, 50, 100):
            target = os.path.join(base, "policy_count", str(count), "target.txt")
            measure(writer, "policy_count_access", count, runs,
                    lambda path=target: open_read(path))

    for depth in (1, 5, 10, 20):
        target = os.path.join(base, "depth", str(depth), *[f"d{i}" for i in range(1, depth + 1)], "target.txt")
        measure(writer, "inheritance_depth_access", depth, runs,
                lambda path=target: open_read(path))

    if not only_inheritance:
        for count in (100, 1000, 10000):
            listing = os.path.join(base, f"listing_{count}")
            measure(writer, "directory_listing", count, runs,
                    lambda path=listing: os.listdir(path))
PY
}

write_inheritance_report() {
    log '상속 깊이 원시 CSV에서 단일 실행 통계를 생성합니다.'
    python3 - "$OUT_DIR" "$POLICY_CACHE" "$RUNS" "$WARMUP" <<'PY'
import csv
import math
import os
import statistics
import sys
from collections import defaultdict

out_dir, mode, expected_runs, warmup = sys.argv[1:]
expected_runs, warmup = int(expected_runs), int(warmup)
raw_path = os.path.join(out_dir, "raw", "scalability.csv")
groups, failures = defaultdict(list), defaultdict(int)
with open(raw_path, newline="", encoding="utf-8") as fp:
    for row in csv.DictReader(fp):
        if row["category"] != "inheritance_depth_access":
            continue
        depth = int(row["level"])
        if row["status"] == "ok" and int(row["duration_ns"]) > 0:
            groups[depth].append(int(row["duration_ns"]) / 1_000_000)
        else:
            failures[depth] += 1

def percentile(values, fraction):
    ordered = sorted(values)
    index = (len(ordered) - 1) * fraction
    low, high = math.floor(index), math.ceil(index)
    return ordered[low] + (ordered[high] - ordered[low]) * (index - low)

fields = ["depth", "mode", "n", "failures", "median_ms", "p95_ms", "p99_ms", "mean_ms", "min_ms", "max_ms", "stdev_ms"]
rows = []
for depth in (1, 5, 10, 20):
    values = groups[depth]
    rows.append({
        "depth": depth, "mode": f"cache-{mode}", "n": len(values),
        "failures": failures[depth], "median_ms": statistics.median(values),
        "p95_ms": percentile(values, .95), "p99_ms": percentile(values, .99),
        "mean_ms": statistics.fmean(values), "min_ms": min(values),
        "max_ms": max(values), "stdev_ms": statistics.pstdev(values),
    })
with open(os.path.join(out_dir, "summary.csv"), "w", newline="", encoding="utf-8") as fp:
    writer = csv.DictWriter(fp, fieldnames=fields, lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)
with open(os.path.join(out_dir, "summary.md"), "w", encoding="utf-8") as fp:
    fp.write("# Inheritance depth cache benchmark\n\n")
    fp.write(f"Mode: cache-{mode}; official repetitions per depth: {expected_runs}; excluded warmups per depth: {warmup}.\n\n")
    fp.write("Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is population standard deviation.\n\n")
    fp.write("| depth | mode | n | failures | median ms | p95 ms | p99 ms | mean ms | min ms | max ms | stdev ms |\n")
    fp.write("| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n")
    for row in rows:
        fp.write(f"| {row['depth']} | {row['mode']} | {row['n']} | {row['failures']} | {row['median_ms']:.3f} | {row['p95_ms']:.3f} | {row['p99_ms']:.3f} | {row['mean_ms']:.3f} | {row['min_ms']:.3f} | {row['max_ms']:.3f} | {row['stdev_ms']:.3f} |\n")
summary_path = os.path.join(out_dir, "summary.md")
with open(summary_path, encoding="utf-8") as source:
    summary = source.read()
with open(os.path.join(out_dir, "report.md"), "w", encoding="utf-8") as fp:
    fp.write(summary)
with open(os.path.join(out_dir, "README.md"), "w", encoding="utf-8") as fp:
    fp.write("# CAAFS inherited-policy cache benchmark run\n\n")
    fp.write(f"Mode: cache-{mode}; official repetitions per depth: {expected_runs}; excluded warmups per depth: {warmup}.\n\n")
    fp.write("- `report.md` / `summary.md`: statistics for this run\n")
    fp.write("- `summary.csv`: machine-readable statistics\n")
    fp.write("- `raw/scalability.csv`: official raw samples\n")
    fp.write("- `raw/warmup_scalability.csv`: excluded warm-up samples\n")
    fp.write("- `environment.txt`: execution environment and options\n")
    fp.write("- `execution.log` / `fuse_daemon.log`: diagnostics when present\n")
PY
}

write_reports() {
    log '원시 CSV에서 통계·오버헤드 표·SVG 그래프를 생성합니다.'
    python3 - "$OUT_DIR" "$RUNS" "$QUICK" <<'PY'
import csv
import math
import os
import statistics
import sys
from collections import defaultdict

out_dir, expected_runs, quick = sys.argv[1:]
expected_runs = int(expected_runs)
quick = int(quick)
raw_dir = os.path.join(out_dir, "raw")
chart_dir = os.path.join(out_dir, "charts")

def percentile(values, fraction):
    values = sorted(values)
    if not values:
        return float("nan")
    if len(values) == 1:
        return values[0]
    index = (len(values) - 1) * fraction
    low, high = math.floor(index), math.ceil(index)
    return values[low] + (values[high] - values[low]) * (index - low)

def stats(values):
    return {
        "n": len(values), "mean": statistics.fmean(values), "median": statistics.median(values),
        "min": min(values), "max": max(values), "p95": percentile(values, .95), "p99": percentile(values, .99),
    }

def fmt_ms(ns):
    return f"{ns / 1_000_000:.3f} ms"

def fmt_us(ns):
    return f"{ns / 1_000:.1f} µs"

def read_ok_rows(path):
    with open(path, newline="", encoding="utf-8") as fp:
        return [row for row in csv.DictReader(fp) if row.get("status") == "ok"]

fs_rows = read_ok_rows(os.path.join(raw_dir, "filesystem_operations.csv"))
transition_rows = read_ok_rows(os.path.join(raw_dir, "context_to_block.csv"))
scale_rows = read_ok_rows(os.path.join(raw_dir, "scalability.csv"))

summary_rows = []
fs_groups = defaultdict(list)
for row in fs_rows:
    fs_groups[(row["mode"], row["metric"])].append(int(row["duration_ns"]))

plain_medians = {}
for (mode, metric), values in fs_groups.items():
    if mode == "plain":
        plain_medians[metric] = stats(values)["median"]

for (mode, metric), values in sorted(fs_groups.items()):
    result = stats(values)
    overhead = ""
    if mode != "plain" and metric in plain_medians and plain_medians[metric] > 0:
        overhead = (result["median"] - plain_medians[metric]) / plain_medians[metric] * 100
    summary_rows.append({"section": "FUSE 성능", "series": mode, "metric": metric, "level": "",
                         "unit": "ns", "overhead_pct_median": overhead, **result})

if transition_rows:
    values = [int(row["delay_ns"]) for row in transition_rows]
    result = stats(values)
    summary_rows.append({"section": "정책 집행 지연", "series": "shared_memory_to_access_denied",
                         "metric": "shared_memory_update_to_EACCES", "level": "", "unit": "ns",
                         "overhead_pct_median": "", **result})

scale_groups = defaultdict(list)
for row in scale_rows:
    scale_groups[(row["category"], int(row["level"]))].append(int(row["duration_ns"]))
for (category, level), values in sorted(scale_groups.items()):
    result = stats(values)
    summary_rows.append({"section": "정책 확장성", "series": "fuse_policy", "metric": category,
                         "level": level, "unit": "ns", "overhead_pct_median": "", **result})

summary_csv = os.path.join(out_dir, "summary.csv")
fields = ["section", "series", "metric", "level", "unit", "n", "mean", "median", "min", "max", "p95", "p99", "overhead_pct_median"]
with open(summary_csv, "w", newline="", encoding="utf-8") as fp:
    writer = csv.DictWriter(fp, fieldnames=fields, lineterminator="\n")
    writer.writeheader()
    writer.writerows(summary_rows)

def markdown_table(rows, include_overhead=False):
    output = ["| 환경 | 작업 | N | 평균 | 중앙값 | 최소 | p95 | p99 | 최대" + (" | 중앙값 기준 오버헤드" if include_overhead else "") + " |",
              "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---:" + (" | ---:" if include_overhead else "") + " |"]
    for row in rows:
        overhead = row["overhead_pct_median"]
        extra = f" | {overhead:+.2f}%" if isinstance(overhead, float) else (" | —" if include_overhead else "")
        output.append(
            f"| {row['series']} | {row['metric']} | {row['n']} | {fmt_ms(row['mean'])} | {fmt_ms(row['median'])} | {fmt_ms(row['min'])} | {fmt_ms(row['p95'])} | {fmt_ms(row['p99'])} | {fmt_ms(row['max'])}{extra} |"
        )
    return "\n".join(output)

fuse_summary = [row for row in summary_rows if row["section"] == "FUSE 성능"]
transition_summary = [row for row in summary_rows if row["section"] == "정책 집행 지연"]
scale_summary = [row for row in summary_rows if row["section"] == "정책 확장성"]

with open(os.path.join(out_dir, "summary.md"), "w", encoding="utf-8") as fp:
    fp.write("# 통계 요약\n\n")
    fp.write("모든 시간은 raw CSV의 `time.monotonic_ns()` 차이로 계산했습니다. 평균만 보지 말고 p95/p99를 함께 해석하세요.\n\n")
    fp.write("## FUSE 성능 비교\n\n")
    fp.write(markdown_table(fuse_summary, include_overhead=True) + "\n\n")
    if transition_summary:
        row = transition_summary[0]
        fp.write("## 정책 집행 지연\n\n")
        fp.write("| 구간 | N | 평균 | 중앙값 | 최소 | p95 | p99 | 최대 |\n| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n")
        fp.write(f"| 공유 메모리 갱신 완료 → FUSE EACCES | {row['n']} | {fmt_ms(row['mean'])} | {fmt_ms(row['median'])} | {fmt_ms(row['min'])} | {fmt_ms(row['p95'])} | {fmt_ms(row['p99'])} | {fmt_ms(row['max'])} |\n\n")
    fp.write("## 정책 확장성\n\n")
    fp.write("| 축 | 수준 | N | 평균 | 중앙값 | p95 | p99 | 최대 |\n| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n")
    for row in scale_summary:
        fp.write(f"| {row['metric']} | {row['level']} | {row['n']} | {fmt_us(row['mean'])} | {fmt_us(row['median'])} | {fmt_us(row['p95'])} | {fmt_us(row['p99'])} | {fmt_us(row['max'])} |\n")

def svg_chart(filename, title, rows, x_label, y_label):
    width, height, left, right, top, bottom = 760, 430, 80, 30, 50, 70
    values = [row["p95"] / 1_000_000 for row in rows]
    xs = [float(row["level"]) for row in rows]
    max_y = max(values) if values else 1
    max_y = max_y * 1.15 if max_y else 1
    plot_w = width - left - right
    plot_h = height - top - bottom
    min_x, max_x = min(xs), max(xs)
    def px(x):
        return left + plot_w / 2 if max_x == min_x else left + (x - min_x) / (max_x - min_x) * plot_w
    def py(y):
        return top + plot_h - y / max_y * plot_h
    points = " ".join(f"{px(x):.1f},{py(y):.1f}" for x, y in zip(xs, values))
    parts = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
             '<style>text{font-family:sans-serif;fill:#172033}.axis{stroke:#64748b}.grid{stroke:#dbe4ee}.line{fill:none;stroke:#2563eb;stroke-width:3}.dot{fill:#2563eb}</style>',
             f'<text x="{width/2}" y="26" text-anchor="middle" font-size="18" font-weight="700">{title}</text>']
    for step in range(6):
        y = max_y * step / 5
        yy = py(y)
        parts.append(f'<line class="grid" x1="{left}" y1="{yy:.1f}" x2="{width-right}" y2="{yy:.1f}"/>')
        parts.append(f'<text x="{left-10}" y="{yy+4:.1f}" text-anchor="end" font-size="12">{y:.3f}</text>')
    parts.append(f'<line class="axis" x1="{left}" y1="{top}" x2="{left}" y2="{height-bottom}"/>')
    parts.append(f'<line class="axis" x1="{left}" y1="{height-bottom}" x2="{width-right}" y2="{height-bottom}"/>')
    for x in xs:
        parts.append(f'<text x="{px(x):.1f}" y="{height-bottom+22}" text-anchor="middle" font-size="12">{int(x)}</text>')
    parts.append(f'<polyline class="line" points="{points}"/>')
    for x, y in zip(xs, values):
        parts.append(f'<circle class="dot" cx="{px(x):.1f}" cy="{py(y):.1f}" r="4"/>')
    parts += [f'<text x="{width/2}" y="{height-18}" text-anchor="middle" font-size="13">{x_label}</text>',
              f'<text transform="translate(18 {height/2}) rotate(-90)" text-anchor="middle" font-size="13">{y_label}</text>', '</svg>']
    with open(os.path.join(chart_dir, filename), "w", encoding="utf-8") as fp:
        fp.write("\n".join(parts))

chart_specs = [
    ("policy_count_p95.svg", "정책 개수별 파일 접근 지연 p95", "policy_count_access", "정책 줄 수", "파일 접근 지연 p95 (ms)"),
    ("inheritance_depth_p95.svg", "상속 깊이별 정책 판정 지연 p95", "inheritance_depth_access", "부모 정책 깊이", "파일 접근 지연 p95 (ms)"),
    ("directory_listing_p95.svg", "파일 개수별 디렉터리 목록 지연 p95", "directory_listing", "디렉터리 파일 수", "readdir 지연 p95 (ms)"),
]
for filename, title, metric, xlabel, ylabel in chart_specs:
    svg_chart(filename, title, [r for r in scale_summary if r["metric"] == metric], xlabel, ylabel)

official = expected_runs >= 100 and not quick
with open(os.path.join(out_dir, "report.md"), "w", encoding="utf-8") as fp:
    fp.write("# CAAFS 속도 평가 보고서\n\n")
    fp.write(f"**판정:** {'공식 반복 횟수 충족(각 지점 100회 이상)' if official else '사전 점검 결과 — 공식 결과로 사용 불가(100회 미만 또는 --quick)'}\n\n")
    fp.write("## 먼저 읽을 결론\n\n")
    if transition_summary:
        row = transition_summary[0]
        fp.write("- **공유 메모리 갱신 → 접근 차단(EACCES)**: "
                 f"평균 {fmt_ms(row['mean'])}, 중앙값 {fmt_ms(row['median'])}, p95 {fmt_ms(row['p95'])}, p99 {fmt_ms(row['p99'])}, 최대 {fmt_ms(row['max'])}.\n")
    fp.write("- FUSE 성능 비교와 중앙값 기준 오버헤드는 `summary.md`의 **FUSE 성능 비교** 표를 보세요.\n")
    fp.write("- 확장성 그래프는 `charts/`에 있습니다. 선형 증가 여부는 p95 선의 기울기로 판단하세요.\n\n")
    fp.write("## 실제로 측정한 구간\n\n")
    fp.write("| 지표 | 시작 | 종료 | 상태 |\n| --- | --- | --- | --- |\n")
    fp.write("| 정책 집행 지연 | 성능 스크립트가 공유 메모리에 문맥을 기록 완료 | FUSE `open()`이 최초 `EACCES` 반환 | 측정됨 |\n")
    fp.write("| FUSE 오버헤드 | 각 파일시스템 호출 직전 | 호출 완료 | 측정됨 |\n")
    fp.write("| 정책 확장성 | 각 `open/read` 또는 `readdir` 직전 | 호출 완료 | 측정됨 |\n\n")
    fp.write("## 이번 실행에서 의도적으로 측정하지 않은 구간\n\n")
    fp.write("| 지표 | 미측정 이유 | 필요한 추가 계측 |\n| --- | --- | --- |\n")
    fp.write("| 감지 지연(USB/프로세스 → detector 이벤트) | 실제 detector의 이벤트 생성 시점 monotonic 로그가 없음 | detector에서 환경 이벤트 수신·DGRAM 생성 시각을 구조화 CSV로 기록 |\n")
    fp.write("| 문맥 반영 지연(detector 이벤트 → 공유 메모리) | aggregator가 입력 DGRAM과 공유 메모리 쓰기 시각을 함께 기록하지 않음 | aggregator에 event_id와 두 monotonic timestamp 기록 |\n")
    fp.write("| UI 반영 지연(문맥 → Nautilus 목록) | Nautilus 화면 행 변화 probe가 없음 | AT-SPI 또는 Nautilus 확장에 화면 변화 timestamp 추가 |\n")
    fp.write("| Auto-run / Auto-close | external_app의 조건 일치와 실제 창 표시·종료 timestamp가 없음 | external_app·AT-SPI/wmctrl probe에 event_id별 monotonic 로그 추가 |\n\n")
    fp.write("따라서 이 파일의 **정책 집행 지연**을 UI 반영 지연과 합산하면 안 됩니다. 보안 차단은 먼저 완료될 수 있고 Nautilus 갱신은 refresh rate·캐시 때문에 더 늦을 수 있습니다.\n\n")
    fp.write("## FUSE 비교 조건\n\n")
    fp.write("1. `plain`: FUSE backing directory 직접 접근\n2. `fuse_no_policy`: 같은 파일을 FUSE mount에서 접근, `user.cafs.policy` 없음\n3. `fuse_policy`: 같은 파일을 FUSE mount에서 접근, 현재 문맥에 일치하지 않는 정책 존재\n\n")
    fp.write("오버헤드(%) = `(CAAFS 중앙값 - 일반 파일시스템 중앙값) / 일반 파일시스템 중앙값 × 100` 입니다. 평균보다 꼬리 지연이 중요하면 p95/p99 열도 같이 비교하세요.\n\n")
    fp.write("## 파일별 역할\n\n")
    fp.write("- `environment.txt`: 수치 재현에 필요한 실행 환경\n- `summary.md`, `summary.csv`: 통계 요약\n- `raw/*.csv`: 검증·재분석 가능한 원본 monotonic timestamp\n- `charts/*.svg`: 확장성 p95 그래프\n- `execution.log`: daemon 기동·마운트·오류 진단 로그\n")
PY
}

write_intro_files
write_environment

log "결과 폴더: $OUT_DIR"
if [ "$TRACE_TAIL_LATENCY" -eq 1 ]; then
    export CAAFS_TAIL_LATENCY_TRACE=1
    export CAAFS_TAIL_LATENCY_TRACE_DIR="$RAW_DIR"
    export CAAFS_TAIL_LATENCY_RUN_ID="$RUN_ID"
    # FUSE가 attach하기 전에 trace metadata shm을 만든다. Context ABI는 건드리지 않는다.
    python3 - <<'PY'
import mmap
import posix_ipc
import struct

name = '/caafs_tail_latency_trace'
# TailTraceState와 같은 native ABI: Q, I, I, Q x 8, I, I = 88 bytes.
# 이 별도 trace metadata shm은 Context ABI와 독립적이다.
size = struct.calcsize('=QIIQQQQQQQQII')
shm = posix_ipc.SharedMemory(name, flags=posix_ipc.O_CREAT, mode=0o600, size=size)
mapped = mmap.mmap(shm.fd, shm.size)
shm.close_fd()
mapped[:] = b'\0' * size
mapped[:16] = struct.pack('=QII', 0x4341414653545243, 1, size)
mapped.close()
PY
fi
log '공유 메모리 초기화'
python3 "$REPO_ROOT/QA/tools/fake_context.py" --clear >/dev/null
IPC_CREATED=1

mkdir -p "$BACKING_ROOT" "$BACKING_DIR"
prepare_fixture
printf 'COMMITTED:performance-%s\n' "$RUN_ID" >"$POLICY_GENERATION_FILE"

log "FUSE daemon 기동: $MOUNT_DIR"
(
    # 비대화형 background job의 signal disposition을 기본값으로 복원한다.
    # 그래야 cleanup의 SIGTERM이 fuse_main 정상 종료와 destroy hook을 실행한다.
    trap - INT TERM
    cd "$OUT_DIR"
    if [ "$POLICY_CACHE_PROFILE" -eq 1 ]; then
        if [ -n "$PROFILE_PTRACE_WRAPPER" ]; then
            exec env -u CAAFS_POLICY_TRACE -u CAAFS_READDIR_PROFILE \
                -u CAAFS_POLICY_CACHE_PROFILE -u CAAFS_POLICY_CACHE \
                CAAFS_POLICY_CACHE="$POLICY_CACHE_VALUE" \
                CAAFS_POLICY_CACHE_PROFILE=1 \
                CAAFS_POLICY_GENERATION_FILE="$POLICY_GENERATION_FILE" \
                CAAFS_LOG_FILE="$OUT_DIR/fuse_daemon.log" \
                "$PROFILE_PTRACE_WRAPPER" "$REPO_ROOT/caafs_daemon" "$MOUNT_DIR" -f -s
        else
            exec env -u CAAFS_POLICY_TRACE -u CAAFS_READDIR_PROFILE \
                -u CAAFS_POLICY_CACHE_PROFILE -u CAAFS_POLICY_CACHE \
                CAAFS_POLICY_CACHE="$POLICY_CACHE_VALUE" \
                CAAFS_POLICY_CACHE_PROFILE=1 \
                CAAFS_POLICY_GENERATION_FILE="$POLICY_GENERATION_FILE" \
                CAAFS_LOG_FILE="$OUT_DIR/fuse_daemon.log" \
                "$REPO_ROOT/caafs_daemon" "$MOUNT_DIR" -f -s
        fi
    else
        # 공식 시간 결과에는 상세 정책/캐시 계측 비용을 섞지 않는다.
        exec env -u CAAFS_POLICY_TRACE -u CAAFS_READDIR_PROFILE \
            -u CAAFS_POLICY_CACHE_PROFILE -u CAAFS_POLICY_CACHE \
            CAAFS_POLICY_CACHE="$POLICY_CACHE_VALUE" \
            CAAFS_POLICY_GENERATION_FILE="$POLICY_GENERATION_FILE" \
            CAAFS_LOG_FILE="$OUT_DIR/fuse_daemon.log" \
            "$REPO_ROOT/caafs_daemon" "$MOUNT_DIR" -f -s
    fi
) >>"$EXEC_LOG" 2>&1 &
DAEMON_PID=$!

for _ in $(seq 1 40); do
    mountpoint -q "$MOUNT_DIR" 2>/dev/null && break
    sleep 0.3
done
if ! mountpoint -q "$MOUNT_DIR" 2>/dev/null; then
    printf 'FUSE 마운트에 실패했습니다. %s 를 확인하세요.\n' "$EXEC_LOG" >&2
    exit 4
fi

[ -d "$VIEW_DIR" ] || { printf 'FUSE view에 작업 디렉터리가 보이지 않습니다: %s\n' "$VIEW_DIR" >&2; exit 4; }

log "daemon 환경 확인 (PID=$DAEMON_PID)"
tr '\0' '\n' < "/proc/$DAEMON_PID/environ" \
    | grep -E '^CAAFS_(POLICY_CACHE|POLICY_CACHE_PROFILE|POLICY_TRACE|READDIR_PROFILE)=' \
    | sort || true

if [ "$ONLY_INHERITANCE_DEPTH" -eq 1 ]; then
    prepare_scalability_fixtures
    measure_scalability
    write_inheritance_report
    if [ -n "$PROFILE_PTRACE_WRAPPER" ]; then
        need_cmd gdb
        gdb --batch --quiet \
            -ex "attach $DAEMON_PID" \
            -ex 'printf "[POLICY_CACHE_PROFILE_ATTACH] node_hits=%lu node_misses=%lu route_hits=%lu route_misses=%lu invalidations=%lu evictions=%lu xattr_size=%lu xattr_read=%lu parsed_lines=%lu memory_limit=4194304 node_limit=512 route_limit=256\\n", (unsigned long)policy_cache_counters.node_hits, (unsigned long)policy_cache_counters.node_misses, (unsigned long)policy_cache_counters.route_hits, (unsigned long)policy_cache_counters.route_misses, (unsigned long)policy_cache_counters.invalidations, (unsigned long)policy_cache_counters.evictions, (unsigned long)policy_cache_counters.xattr_size_lookups, (unsigned long)policy_cache_counters.xattr_value_reads, (unsigned long)policy_cache_counters.parsed_lines' \
            -ex detach \
            -ex quit \
            "$REPO_ROOT/caafs_daemon" > "$OUT_DIR/profile-counters.log" 2>&1
    fi
else
    # 새 실행의 fixture에는 정책이 없으므로 별도의 전체 xattr 제거가 필요 없다.
    # 1) 일반 파일시스템, 2) FUSE 정책 없음, 3) FUSE 정책 있음
    measure_filesystem plain "$BACKING_DIR"
    measure_filesystem fuse_no_policy "$VIEW_DIR"
    log '정책 모드 대상에 불일치 정책을 적용합니다.'
    apply_workload_policy
    measure_filesystem fuse_policy "$VIEW_DIR"
    measure_context_to_block
    prepare_scalability_fixtures
    measure_scalability
    write_reports
fi

log '측정 완료'
printf '\n결과를 확인하세요:\n  %s\n  %s\n' "$OUT_DIR/README.md" "$OUT_DIR/report.md"
