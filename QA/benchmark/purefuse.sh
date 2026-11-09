#!/usr/bin/env bash
#
# 순수 FUSE 기준선 벤치마크 — ext4 직접 / 순수 FUSE(passthrough) / CAAFS 정책 없음 / CAAFS 정책 있음 비교
#
# QA-LEVEL: L2
# QA-WHAT:  ext4 → 순수 FUSE → CAAFS 데몬 기본 처리 → 정책 판정을 한 실행에서 층별로 나눈다.
#             pure  − plain = 순수 FUSE 몫(커널 왕복 + 같은 시스템 콜)
#             nopol − pure  = CAAFS 데몬 기본 몫(정책이 없어도 하는 조상 xattr 조회·로그·문맥 처리)
#             pol   − nopol = 정책 판정 몫(micro.sh 의 pol 과 같은 불일치 deny 정책 — 판정은 하되 통과)
#           같은 백킹 폴더를 두 데몬이 각각 마운트하고, 같은 측정기로 라운드 교차 측정한다.
#           네 조건을 같은 실행에서 재는 이유: 같은 nopol 이 날마다 2배까지 달라(10-19 3.83ms / 10-27 1.82ms)
#           다른 실행의 값끼리 빼면 그 차이가 몫으로 잡힌다.
# QA-NEEDS: Linux, fuse3, python3(posix_ipc), gcc, 빌드된 caafs_daemon. 스택이 떠 있으면 안 된다.
# QA-RUN:   bash QA/benchmark/purefuse.sh            (정식, 약 10분 — 3조건일 때 6분)
#           bash QA/benchmark/purefuse.sh --quick    (점검용, 약 1~2분 — 수치 인용 금지)
#           bash QA/benchmark/purefuse.sh --heavy    (64MB 순차 읽기·쓰기도 잰다, +수 분)
#
# 설계 메모
# - run_all.sh 에 넣지 않는다(따로 돌린다).
# - 조건 4개라 라운드도 4의 배수다(순서 회전이 고르게 돈다). 조건당 총 반복 수는 라운드 수와 무관하다.
# - 픽스처는 둘이다: fx(정책 없음 — plain·pure·nopol 공용), fx_pol(전부에 불일치 정책 — pol 전용).
#   pol 은 WiFi 조건 줄이라 문맥이 낡으면 CONTEXT_TIMEOUT 차단을 재게 된다 → 문맥 갱신기가 2초마다 다시 찍는다.
# - 순수 FUSE 데몬(bin/pure_fuse)은 CAAFS 와 같은 콜백 집합·타임아웃 0·단일 스레드다.
#   맞춘 항목은 pure_fuse.c 머리 주석.

source "$(dirname "${BASH_SOURCE[0]}")/bench_lib.sh"

ROUNDS=4
RUNS=1000
WARMUP=20
SMALL=2000
SCALE_RUNS=1000
HEAVY_RUNS=20     # --heavy 일 때만. 라운드 4 × 5
LARGE_MIB=64
DO_HEAVY=0
OUTPUT_ROOT=""
QUICK=0
while [ $# -gt 0 ]; do
    case "$1" in
        --rounds) ROUNDS="$2"; shift 2 ;;
        --runs) RUNS="$2"; shift 2 ;;
        --small) SMALL="$2"; shift 2 ;;
        --scale-runs) SCALE_RUNS="$2"; shift 2 ;;
        --heavy) DO_HEAVY=1; shift ;;
        --daemon-debug) DAEMON_DEBUG=1; shift ;;
        --output) OUTPUT_ROOT="$2"; shift 2 ;;
        --quick) QUICK=1; shift ;;
        -h|--help) sed -n '2,25p' "$0"; exit 0 ;;
        *) printf '알 수 없는 옵션: %s\n' "$1" >&2; exit 2 ;;
    esac
done
if [ "$QUICK" -eq 1 ]; then
    ROUNDS=4; RUNS=60; WARMUP=5; SMALL=100; SCALE_RUNS=60; HEAVY_RUNS=3; LARGE_MIB=8
fi
per_round() { echo $(( ($1 + ROUNDS - 1) / ROUNDS )); }
R_RUNS=$(per_round "$RUNS")
R_SCALE=$(per_round "$SCALE_RUNS")
R_HEAVY=$(per_round "$HEAVY_RUNS")

bl_preflight_isolated
if pgrep -f 'benchmark/bin/pure_fuse ' >/dev/null 2>&1; then
    echo '이전 pure_fuse 가 남아 있습니다. bash QA/benchmark/cleanup_leftovers.sh --fix 후 다시 실행하세요.' >&2
    exit 3
fi
make -s -C "$BENCH_DIR" >/dev/null || { echo 'C 측정기 빌드 실패: make -C QA/benchmark' >&2; exit 3; }

# ---------------------------------------------------------------- 순수 FUSE 데몬 기동·정리
PURE_PID=""
PURE_MOUNT=""
stop_pure() {
    if [ -n "$PURE_PID" ] && kill -0 "$PURE_PID" 2>/dev/null; then
        kill -TERM "$PURE_PID" 2>/dev/null || true
        local _
        for _ in $(seq 1 50); do
            kill -0 "$PURE_PID" 2>/dev/null || break
            sleep 0.1
        done
    fi
    if [ -n "$PURE_MOUNT" ] && mountpoint -q "$PURE_MOUNT" 2>/dev/null; then
        fusermount3 -u "$PURE_MOUNT" 2>/dev/null || fusermount -u "$PURE_MOUNT" 2>/dev/null \
            || fusermount3 -uz "$PURE_MOUNT" 2>/dev/null || fusermount -uz "$PURE_MOUNT" 2>/dev/null \
            || printf '[경고] 순수 FUSE 언마운트 실패: %s\n' "$PURE_MOUNT" >&2
    fi
    [ -n "$PURE_PID" ] && kill -0 "$PURE_PID" 2>/dev/null && kill -KILL "$PURE_PID" 2>/dev/null
    # mktemp 로 만든 이 실행의 마운트 폴더만 지운다(접두사 확인)
    if [ -n "$PURE_MOUNT" ] && [[ "$PURE_MOUNT" == /tmp/caafs_bench_mount_pure_* ]] && [ -d "$PURE_MOUNT" ]; then
        rmdir -- "$PURE_MOUNT" 2>/dev/null || printf '[경고] 순수 FUSE 마운트 폴더 남음: %s\n' "$PURE_MOUNT" >&2
    fi
    if [ -n "$PURE_PID" ] && kill -0 "$PURE_PID" 2>/dev/null; then
        printf '[경고] 순수 FUSE 데몬이 남았습니다: PID %s\n' "$PURE_PID" >&2
    fi
    PURE_PID=""
    return 0
}
# bl_cleanup 이 백킹 폴더를 지우기 전에 부른다(EXTRA_CLEANUP 이 맨 먼저 돈다)
EXTRA_CLEANUP=stop_pure
trap bl_cleanup EXIT INT TERM

bl_init_run purefuse "$OUTPUT_ROOT"
{
    echo "rounds=$ROUNDS runs=$RUNS(라운드당 $R_RUNS) warmup=$WARMUP/라운드"
    echo "small=$SMALL/라운드 scale_runs=$SCALE_RUNS(라운드당 $R_SCALE) heavy=$DO_HEAVY quick=$QUICK daemon_debug=$DAEMON_DEBUG"
    echo "조건: plain=ext4 직접, pure=bin/pure_fuse(passthrough), nopol=caafs_daemon(정책 파일 없음), pol=caafs_daemon(불일치 정책)"
} | tee "$OUT_DIR/parameters.txt"
bl_collect_env before

# 정책 줄 — micro.sh 의 NONMATCH 와 같다. 문맥(bench_context.py)에 없는 BSSID 라 불일치(통과).
NONMATCH='bm|X|X|de:ad:be:ef:00:01|X|X|X|X|deny|false|mode:match'

bl_log '문맥 기록 + 갱신기 시작(nopol·pol 조건을 micro.sh 와 같게)'
bl_context_start
bl_daemon_start            # caafs_daemon → $MOUNT_DIR (BACKING_DIR·VIEW_DIR 도 여기서 정해진다)

PURE_MOUNT="$(mktemp -d /tmp/caafs_bench_mount_pure_XXXXXX)"
pure_opts=(-f -s)
[ "$DAEMON_DEBUG" -eq 1 ] && pure_opts+=(-d)
bl_log "순수 FUSE 데몬 기동: $PURE_MOUNT (백킹 $BACKING_ROOT, 옵션: ${pure_opts[*]})"
(
    trap - INT TERM
    # CAAFS 와 같은 백킹 루트에 마운트해 경로 깊이를 맞춘다(2026-11-09 — 전에는 $BACKING_DIR 에 붙여 CAAFS 쪽이 .bench_<RUN_ID> 한 단 깊었다)
    exec "$BENCH_BIN/pure_fuse" "$BACKING_ROOT" "$PURE_MOUNT" "${pure_opts[@]}"
) >>"$OUT_DIR/pure_fuse_stdout.log" 2>&1 &
PURE_PID=$!
for _ in $(seq 1 50); do
    mountpoint -q "$PURE_MOUNT" 2>/dev/null && break
    sleep 0.2
done
mountpoint -q "$PURE_MOUNT" 2>/dev/null || { echo "순수 FUSE 마운트 실패: $OUT_DIR/pure_fuse_stdout.log" >&2; exit 4; }
echo "$PURE_PID" >"$OUT_DIR/pure_fuse.pid"

# ---------------------------------------------------------------- 픽스처
# fx = 정책 없음(plain·pure·nopol 공용), fx_pol = 같은 구조에 불일치 정책(pol 전용)
make_fixture() {  # $1=루트 $2=정책 줄(빈 값이면 정책 없음)
    local root="$1" line="$2" d i p
    mkdir -p "$root/data/dir_100" "$root/scratch" "$root/small"
    head -c 4096 /dev/urandom >"$root/data/f_4k.bin"
    head -c 1048576 /dev/urandom >"$root/data/f_1m.bin"
    [ "$DO_HEAVY" -eq 1 ] && head -c $((LARGE_MIB * 1048576)) /dev/urandom >"$root/data/f_big.bin"
    for i in $(seq -w 1 100); do printf 'e%s' "$i" >"$root/data/dir_100/e$i"; done
    # 깊이 1·5·10·20 경로 — 깊이마다 FUSE LOOKUP·부모 정책 탐색이 느는 정도를 조건별로 본다
    for d in 1 5 10 20; do
        p="$root/depth/$d"
        for ((i = 1; i <= d; i++)); do
            p="$p/d$i"
            mkdir -p "$p"
            # micro.sh depth_pol 과 같이 경로의 폴더마다 정책을 붙인다(대상 파일은 상속으로 판정)
            [ -n "$line" ] && bl_set_policy "$p" "$line"
        done
        printf 'depth%s' "$d" >"$p/target"
    done
    [ -n "$line" ] || return 0
    # micro.sh apply_policy_tree 와 같은 곳에 붙인다(dir_100 항목·small 안 파일은 부모 상속으로 판정)
    for p in "$root" "$root/data" "$root/data/dir_100" "$root/scratch" "$root/small"              "$root/data/f_4k.bin" "$root/data/f_1m.bin" "$root/data/f_big.bin"; do
        [ -e "$p" ] && bl_set_policy "$p" "$line"
    done
    return 0
}
bl_log '픽스처 생성'
FX="$BACKING_DIR/fx"
FX_POL="$BACKING_DIR/fx_pol"
make_fixture "$FX" ""
make_fixture "$FX_POL" "$NONMATCH"

root_of() {
    case "$1" in
        plain) echo "$FX" ;;
        pure)  echo "$PURE_MOUNT/.bench_$RUN_ID/fx" ;;   # CAAFS 의 $VIEW_DIR/fx 와 같은 깊이
        nopol) echo "$VIEW_DIR/fx" ;;
        pol)   echo "$VIEW_DIR/fx_pol" ;;
    esac
}
depth_targets() {  # $1=조건 루트 → bench_ops --target 인자들
    local d p i
    for d in 1 5 10 20; do
        p="$1/depth/$d"
        for ((i = 1; i <= d; i++)); do p="$p/d$i"; done
        printf -- '--target depth:%s:%s ' "$d" "$p/target"
    done
}
for m in plain pure nopol pol; do
    [ -f "$(root_of "$m")/data/f_4k.bin" ] || { echo "조건 $m 경로에서 픽스처가 안 보입니다: $(root_of "$m")" >&2; exit 4; }
done

# ---------------------------------------------------------------- 측정
PY="$BENCH_DIR/bench_ops.py"
PYCSV="$RAW_DIR/micro_py.csv"
CCSV="$RAW_DIR/micro_c.csv"

for ((r = 1; r <= ROUNDS; r++)); do
    order=$(bl_rotate $((r - 1)) plain pure nopol pol)
    bl_log "라운드 $r/$ROUNDS — 순서: $order"
    for mode in $order; do
        root="$(root_of "$mode")"
        # micro.sh 와 같은 순서·같은 프로세스 분리(쓰기 계열 → 읽기 계열)
        python3 "$PY" --csv "$PYCSV" --mode "$mode" --round "$r" --group write \
            --root "$root" --runs "$R_RUNS" --warmup "$WARMUP"
        "$BENCH_BIN/syscall_bench" --csv "$CCSV" --mode "$mode" --round "$r" \
            --runs "$R_RUNS" --warmup "$WARMUP" --op create_unlink --path "$root/scratch"
        python3 "$PY" --csv "$PYCSV" --mode "$mode" --round "$r" --group read \
            --root "$root" --runs "$R_RUNS" --warmup "$WARMUP"
        for op in open_close stat; do
            "$BENCH_BIN/syscall_bench" --csv "$CCSV" --mode "$mode" --round "$r" \
                --runs "$R_RUNS" --warmup "$WARMUP" --op "$op" --path "$root/data/f_4k.bin"
        done
        "$BENCH_BIN/syscall_bench" --csv "$CCSV" --mode "$mode" --round "$r" \
            --runs "$R_RUNS" --warmup "$WARMUP" --op readdir --path "$root/data/dir_100"
        if [ "$DO_HEAVY" -eq 1 ]; then
            python3 "$PY" --csv "$PYCSV" --mode "$mode" --round "$r" --group heavy-write \
                --root "$root" --runs "$R_HEAVY" --warmup 1 --large-mib "$LARGE_MIB"
            python3 "$PY" --csv "$PYCSV" --mode "$mode" --round "$r" --group heavy-read \
                --root "$root" --runs "$R_HEAVY" --warmup 1 --large-mib "$LARGE_MIB"
        fi
        for phase in small-create small-read small-unlink; do
            python3 "$PY" --csv "$PYCSV" --mode "$mode" --round "$r" --group "$phase" \
                --root "$root" --count "$SMALL"
        done
        # shellcheck disable=SC2046  # 대상 인자를 낱말로 나누는 것이 의도다(경로에 공백 없음)
        python3 "$PY" --csv "$RAW_DIR/scale.csv" --kind scale --mode "$mode" --round "$r" \
            --group scale --runs "$R_SCALE" --warmup "$WARMUP" $(depth_targets "$root")
    done
done

bl_sanity_counts
bl_collect_env after
bl_log '통계 계산'
python3 "$BENCH_DIR/analyze_pure.py" "$OUT_DIR" || bl_log '[경고] 분석 실패 — 원자료는 raw/ 에 있다'
bl_log "완료: $OUT_DIR/summary.md"
