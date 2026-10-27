#!/usr/bin/env bash
#
# CAAFS 마이크로 벤치마크 — 시스템 콜 지연(M1·M2), 정책 복잡도(M3), 판정 단독(M4), 데몬 CPU(M8)
#
# QA-LEVEL: L2
# QA-WHAT:  ext4 직접(plain) / FUSE 정책 없음(nopol) / FUSE 불일치 정책(pol) /
#           FUSE 일치 read_only(ro, 읽기만) 네 조건에서 호출당 지연을 라운드 교차로 측정
# QA-NEEDS: Linux, fuse3, setfattr, python3(posix_ipc), gcc, 빌드된 caafs_daemon.
#           context_aggregator·caafs_daemon 이 떠 있으면 안 된다.
# QA-RUN:   bash QA/benchmark/micro.sh            (정식, 약 25~30분 — 2026-10-19 --quick 실측 기준 추정)
#           bash QA/benchmark/micro.sh --quick    (점검용, 약 3분 — 수치 인용 금지)
#
# 측정 설계(근거는 plans/PLAN_성능측정_2026-10-19.md)
# - 기준선: plain 과 nopol 의 차이 = FUSE 몫, nopol 과 pol 의 차이 = CAAFS 판정 몫.
# - 라운드 교차: 반복을 --rounds 개로 나누고 라운드마다 모드 순서를 돌린다(시간 편향 제거).
# - 모드별 픽스처를 따로 둔다(fx_nopol / fx_pol / fx_ro). 정책을 붙였다 뗐다 하면
#   정책 캐시가 매번 비워져 "첫 접근" 비용이 섞이기 때문이다.
# - 깊이 확장성은 정책 없는 같은 깊이도 같이 잰다. entry_timeout=0 이라 깊을수록 FUSE
#   LOOKUP 자체가 늘어나므로, 정책 없는 선을 빼야 "부모 정책 탐색" 비용만 남는다.

source "$(dirname "${BASH_SOURCE[0]}")/bench_lib.sh"

ROUNDS=4          # 조건 4개 — 라운드 수가 4의 배수여야 각 조건이 각 순서에 같은 횟수로 선다
RUNS=1000          # 가벼운 작업: 모드·작업당 총 반복(라운드로 나눔)
WARMUP=20          # 라운드마다 예열
HEAVY_RUNS=20      # 대용량 순차 읽기·쓰기 총 반복
LARGE_MIB=64
SMALL=2000         # 작은 파일: 라운드당 파일 수
SCALE_RUNS=1000
DO_C=1; DO_HEAVY=1; DO_SCALE=1; DO_EVAL=1
OUTPUT_ROOT=""

usage() {
    cat <<EOF
사용: bash QA/benchmark/micro.sh [옵션]
  --rounds N       라운드 수 (기본 $ROUNDS)
  --runs N         가벼운 작업 총 반복 (기본 $RUNS — p99 신뢰구간에 1000 이상 필요)
  --warmup N       라운드마다 예열 (기본 $WARMUP)
  --heavy-runs N   대용량 순차 I/O 총 반복 (기본 $HEAVY_RUNS)
  --large-mib N    대용량 파일 크기 MiB (기본 $LARGE_MIB)
  --small N        작은 파일 라운드당 개수 (기본 $SMALL)
  --scale-runs N   확장성 대상당 총 반복 (기본 $SCALE_RUNS)
  --no-c / --no-heavy / --no-scale / --no-eval   해당 측정 생략
  --daemon-debug   데몬을 test.sh 와 같은 -d(디버그 출력)로 띄운다
  --output DIR     결과 최상위 폴더 (기본 QA/.artifacts/benchmark)
  --quick          점검용 축소 실행(라운드 2, 반복 40 …). 수치 인용 금지
EOF
}

QUICK=0
while [ $# -gt 0 ]; do
    case "$1" in
        --rounds) ROUNDS="$2"; shift 2 ;;
        --runs) RUNS="$2"; shift 2 ;;
        --warmup) WARMUP="$2"; shift 2 ;;
        --heavy-runs) HEAVY_RUNS="$2"; shift 2 ;;
        --large-mib) LARGE_MIB="$2"; shift 2 ;;
        --small) SMALL="$2"; shift 2 ;;
        --scale-runs) SCALE_RUNS="$2"; shift 2 ;;
        --no-c) DO_C=0; shift ;;
        --no-heavy) DO_HEAVY=0; shift ;;
        --no-scale) DO_SCALE=0; shift ;;
        --no-eval) DO_EVAL=0; shift ;;
        --daemon-debug) DAEMON_DEBUG=1; shift ;;
        --output) OUTPUT_ROOT="$2"; shift 2 ;;
        --quick) QUICK=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) printf '알 수 없는 옵션: %s\n' "$1" >&2; usage >&2; exit 2 ;;
    esac
done
if [ "$QUICK" -eq 1 ]; then
    ROUNDS=2; RUNS=40; WARMUP=5; HEAVY_RUNS=2; LARGE_MIB=8; SMALL=200; SCALE_RUNS=40
fi
per_round() { echo $(( ($1 + ROUNDS - 1) / ROUNDS )); }
R_RUNS=$(per_round "$RUNS")
R_HEAVY=$(per_round "$HEAVY_RUNS")
R_SCALE=$(per_round "$SCALE_RUNS")

bl_preflight_isolated
if [ "$DO_C" -eq 1 ] || [ "$DO_EVAL" -eq 1 ] || [ "$DO_SCALE" -eq 1 ]; then
    make -s -C "$BENCH_DIR" >/dev/null || { echo 'C 측정기 빌드 실패: make -C QA/benchmark' >&2; exit 3; }
fi

CPU_PID=""
stop_cpu() {
    if [ -n "$CPU_PID" ]; then
        kill -TERM "$CPU_PID" 2>/dev/null || true
        wait "$CPU_PID" 2>/dev/null || true
    fi
    CPU_PID=""
}
EXTRA_CLEANUP=stop_cpu
trap bl_cleanup EXIT INT TERM

bl_init_run micro "$OUTPUT_ROOT"
{
    echo "rounds=$ROUNDS runs=$RUNS(라운드당 $R_RUNS) warmup=$WARMUP/라운드"
    echo "heavy_runs=$HEAVY_RUNS(라운드당 $R_HEAVY) large_mib=$LARGE_MIB small=$SMALL/라운드"
    echo "scale_runs=$SCALE_RUNS(라운드당 $R_SCALE) quick=$QUICK daemon_debug=$DAEMON_DEBUG"
} | tee "$OUT_DIR/parameters.txt"
bl_collect_env before

# 정책 줄 — 문맥(bench_context.py)에 없는 BSSID 라 불일치(통과), 있는 BSSID 라 일치.
NONMATCH='bm|X|X|de:ad:be:ef:00:01|X|X|X|X|deny|false|mode:match'
RO_MATCH='br|X|X|aa:bb:cc:00:00:01|X|X|X|X|read_only|mode:match'

bl_log '문맥 기록 + 갱신기 시작'
bl_context_start
bl_daemon_start

# ---------------------------------------------------------------- 픽스처
make_fixture() {
    local root="$1" big="$2"
    mkdir -p "$root/data/dir_100" "$root/scratch" "$root/small"
    head -c 4096 /dev/urandom >"$root/data/f_4k.bin"
    head -c 1048576 /dev/urandom >"$root/data/f_1m.bin"
    [ "$big" -eq 1 ] && head -c $((LARGE_MIB * 1048576)) /dev/urandom >"$root/data/f_big.bin"
    local i
    for i in $(seq -w 1 100); do printf 'e%s' "$i" >"$root/data/dir_100/e$i"; done
}
# 폴더·파일 전부에 정책을 붙인다(dir_100 의 항목은 부모 상속으로 판정되게 정책 없이 둔다).
apply_policy_tree() {
    local root="$1" line="$2" p
    for p in "$root" "$root/data" "$root/data/dir_100" "$root/scratch" "$root/small" \
             "$root/data/f_4k.bin" "$root/data/f_1m.bin" "$root/data/f_big.bin"; do
        [ -e "$p" ] && bl_set_policy "$p" "$line"
    done
}

bl_log '픽스처 생성'
make_fixture "$BACKING_DIR/fx_nopol" 1
make_fixture "$BACKING_DIR/fx_pol" 1
make_fixture "$BACKING_DIR/fx_ro" 0
apply_policy_tree "$BACKING_DIR/fx_pol" "$NONMATCH"
apply_policy_tree "$BACKING_DIR/fx_ro" "$RO_MATCH"

root_of() {
    case "$1" in
        plain) echo "$BACKING_DIR/fx_nopol" ;;
        nopol) echo "$VIEW_DIR/fx_nopol" ;;
        pol)   echo "$VIEW_DIR/fx_pol" ;;
        ro)    echo "$VIEW_DIR/fx_ro" ;;
    esac
}

# ---------------------------------------------------------------- 확장성 픽스처
SC="$BACKING_DIR/sc"
if [ "$DO_SCALE" -eq 1 ]; then
    bl_log '확장성 픽스처 생성(깊이·줄 수·조건 종류)'
    for d in 1 5 10 20; do
        for kind in nopol pol; do
            p="$SC/depth_$kind/$d"
            mkdir -p "$p"
            for ((i = 1; i <= d; i++)); do
                p="$p/d$i"; mkdir -p "$p"
                [ "$kind" = pol ] && bl_set_policy "$p" "$NONMATCH"
            done
            printf 'depth%s' "$d" >"$p/target"
        done
    done
    for n in 1 5 20 50; do
        mkdir -p "$SC/lines/$n"; printf 'x' >"$SC/lines/$n/target"
        blob=""
        for ((i = 1; i <= n; i++)); do
            blob+="l$i|X|X|de:ad:be:ef:00:$(printf '%02x' "$i")|X|X|X|X|deny|false|mode:match"
            [ "$i" -lt "$n" ] && blob+=$'\n'
        done
        bl_set_policy "$SC/lines/$n/target" "$blob"
    done
    # 조건 종류별 줄은 C 판정 측정기와 같은 문자열을 쓴다(한 곳에서만 정의).
    "$BENCH_BIN/policy_eval_bench" --print-cases >"$OUT_DIR/eval_cases.tsv"
    while IFS=$'\t' read -r name line; do
        mkdir -p "$SC/cond/$name"; printf 'x' >"$SC/cond/$name/target"
        bl_set_policy "$SC/cond/$name/target" "$line"
    done <"$OUT_DIR/eval_cases.tsv"
fi

depth_path() {  # $1=기준 경로 $2=kind $3=깊이
    local p="$1/depth_$2/$3" i
    for ((i = 1; i <= $3; i++)); do p="$p/d$i"; done
    echo "$p/target"
}
scale_targets() {  # 모드별 확장성 대상 → --target 인자들
    local mode="$1" base
    case "$mode" in
        plain) base="$SC" ;;
        *)     base="$VIEW_DIR/sc" ;;
    esac
    local d n name
    for d in 1 5 10 20; do
        case "$mode" in
            plain|nopol) printf -- '--target depth:%s:%s ' "$d" "$(depth_path "$base" nopol "$d")" ;;
            pol)         printf -- '--target depth:%s:%s ' "$d" "$(depth_path "$base" pol "$d")" ;;
        esac
    done
    if [ "$mode" = pol ]; then
        for n in 1 5 20 50; do printf -- '--target lines:%s:%s ' "$n" "$base/lines/$n/target"; done
        while IFS=$'\t' read -r name _; do
            printf -- '--target cond_%s:1:%s ' "$name" "$base/cond/$name/target"
        done <"$OUT_DIR/eval_cases.tsv"
    fi
}

# ---------------------------------------------------------------- 측정
PY="$BENCH_DIR/bench_ops.py"
PYCSV="$RAW_DIR/micro_py.csv"
CCSV="$RAW_DIR/micro_c.csv"

python3 "$BENCH_DIR/cpu_sampler.py" watch --pid "$DAEMON_PID" --csv "$RAW_DIR/cpu_daemon.csv" &
CPU_PID=$!

for ((r = 1; r <= ROUNDS; r++)); do
    order=$(bl_rotate $((r - 1)) plain nopol pol ro)
    bl_log "라운드 $r/$ROUNDS — 순서: $order"
    for mode in $order; do
        root="$(root_of "$mode")"
        # 쓰기 계열 먼저, 읽기 계열과 다른 프로세스로(copy_hint 회피)
        if [ "$mode" != ro ]; then
            python3 "$PY" --csv "$PYCSV" --mode "$mode" --round "$r" --group write \
                --root "$root" --runs "$R_RUNS" --warmup "$WARMUP"
            [ "$DO_C" -eq 1 ] && "$BENCH_BIN/syscall_bench" --csv "$CCSV" --mode "$mode" --round "$r" \
                --runs "$R_RUNS" --warmup "$WARMUP" --op create_unlink --path "$root/scratch"
        fi
        python3 "$PY" --csv "$PYCSV" --mode "$mode" --round "$r" --group read \
            --root "$root" --runs "$R_RUNS" --warmup "$WARMUP"
        if [ "$DO_C" -eq 1 ]; then
            for op in open_close stat; do
                "$BENCH_BIN/syscall_bench" --csv "$CCSV" --mode "$mode" --round "$r" \
                    --runs "$R_RUNS" --warmup "$WARMUP" --op "$op" --path "$root/data/f_4k.bin"
            done
            "$BENCH_BIN/syscall_bench" --csv "$CCSV" --mode "$mode" --round "$r" \
                --runs "$R_RUNS" --warmup "$WARMUP" --op readdir --path "$root/data/dir_100"
        fi
        [ "$mode" = ro ] && continue
        if [ "$DO_HEAVY" -eq 1 ]; then
            # 쓰기를 먼저, 읽기와 다른 프로세스로(copy_hint 회피)
            python3 "$PY" --csv "$PYCSV" --mode "$mode" --round "$r" --group heavy-write \
                --root "$root" --runs "$R_HEAVY" --warmup 1 --large-mib "$LARGE_MIB"
            python3 "$PY" --csv "$PYCSV" --mode "$mode" --round "$r" --group heavy-read \
                --root "$root" --runs "$R_HEAVY" --warmup 1 --large-mib "$LARGE_MIB"
        fi
        for phase in small-create small-read small-unlink; do
            python3 "$PY" --csv "$PYCSV" --mode "$mode" --round "$r" --group "$phase" \
                --root "$root" --count "$SMALL"
        done
    done
    if [ "$DO_SCALE" -eq 1 ]; then
        for mode in $(bl_rotate $((r - 1)) plain nopol pol); do
            # shellcheck disable=SC2046  # 대상 인자를 낱말로 나누는 것이 의도다(경로에 공백 없음)
            python3 "$PY" --csv "$RAW_DIR/scale.csv" --kind scale --mode "$mode" --round "$r" \
                --group scale --runs "$R_SCALE" --warmup "$WARMUP" $(scale_targets "$mode")
        done
    fi
done
stop_cpu

if [ "$DO_EVAL" -eq 1 ]; then
    bl_log '판정 함수 단독 측정(M4)'
    # 정식 30 batch(약 2분), --quick 은 5 batch
    "$BENCH_BIN/policy_eval_bench" --csv "$RAW_DIR/eval.csv" --batches "$([ "$QUICK" -eq 1 ] && echo 5 || echo 30)"
fi

bl_sanity_counts
bl_collect_env after
bl_log '통계 계산'
python3 "$BENCH_DIR/analyze.py" "$OUT_DIR" || bl_log '[경고] 분석 실패 — 원자료는 raw/ 에 있다'
bl_log "완료: $OUT_DIR/summary.md"
