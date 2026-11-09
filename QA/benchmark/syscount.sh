#!/usr/bin/env bash
#
# 데몬 요청당 시스템 콜 세기 — 순수 FUSE / CAAFS 정책 없음 / CAAFS 정책 있음
#
# QA-LEVEL: L2
# QA-WHAT:  purefuse.sh 와 같은 조건으로 세 데몬을 띄우고, 같은 작업을 N번 하는 동안
#           데몬 쪽 시스템 콜을 strace -c 로 센다. 결과는 "작업 1번당 콜 수" 표.
#           nopol − pure 에서 느는 콜 = 데몬 기본 몫 후보, pol − nopol 에서 느는 콜 = 정책 판정 몫 후보.
#           strace 가 데몬을 느리게 만들므로 시간 값은 쓰지 않고 횟수만 본다.
# QA-NEEDS: Linux, fuse3, strace, sudo(ptrace), python3(posix_ipc), 빌드된 caafs_daemon. 스택이 떠 있으면 안 된다.
#           --perf 를 주면 perf 도 필요(linux-tools-$(uname -r)).
# QA-RUN:   bash QA/benchmark/syscount.sh               (기본 N=1000, 약 2~3분)
#           bash QA/benchmark/syscount.sh --runs 500 --perf
#
# 계획: plans/PLAN_데몬_시스템콜_측정_2026-11-09.md

source "$(dirname "${BASH_SOURCE[0]}")/bench_lib.sh"

RUNS=1000
WARMUP=50
DO_PERF=0
while [ $# -gt 0 ]; do
    case "$1" in
        --runs) RUNS="$2"; shift 2 ;;
        --perf) DO_PERF=1; shift ;;
        -h|--help) sed -n '2,16p' "$0"; exit 0 ;;
        *) printf '알 수 없는 옵션: %s\n' "$1" >&2; exit 2 ;;
    esac
done

bl_preflight_isolated
bl_need_cmd strace
[ "$DO_PERF" -eq 1 ] && bl_need_cmd perf
if pgrep -f 'benchmark/bin/pure_fuse ' >/dev/null 2>&1; then
    echo '이전 pure_fuse 가 남아 있습니다. bash QA/benchmark/cleanup_leftovers.sh --fix 후 다시 실행하세요.' >&2
    exit 3
fi
make -s -C "$BENCH_DIR" >/dev/null || { echo 'C 측정기 빌드 실패: make -C QA/benchmark' >&2; exit 3; }
# 다른 프로세스에 strace 를 붙이려면 root 가 필요하다(Ubuntu 기본 ptrace_scope=1). 암호는 여기서 한 번만 묻는다.
sudo -v || { echo 'sudo 권한이 필요합니다(strace 부착용).' >&2; exit 3; }

# ---------------------------------------------------------------- 순수 FUSE 데몬(purefuse.sh 와 같은 정리)
PURE_PID=""
PURE_MOUNT=""
TRACER_PID=""
stop_pure() {
    # 남은 추적기부터 끝낸다(데몬에 붙은 채 데몬을 죽이면 정리가 꼬인다)
    if [ -n "$TRACER_PID" ] && kill -0 "$TRACER_PID" 2>/dev/null; then
        sudo kill -INT "$TRACER_PID" 2>/dev/null || true
        wait "$TRACER_PID" 2>/dev/null || true
    fi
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
    if [ -n "$PURE_MOUNT" ] && [[ "$PURE_MOUNT" == /tmp/caafs_bench_mount_pure_* ]] && [ -d "$PURE_MOUNT" ]; then
        rmdir -- "$PURE_MOUNT" 2>/dev/null || true
    fi
    PURE_PID=""
    return 0
}
EXTRA_CLEANUP=stop_pure
trap bl_cleanup EXIT INT TERM

bl_init_run syscount
echo "runs=$RUNS warmup=$WARMUP perf=$DO_PERF" | tee "$OUT_DIR/parameters.txt"

# purefuse.sh 와 같은 불일치 정책(문맥에 없는 BSSID → 판정은 하되 통과)
NONMATCH='bm|X|X|de:ad:be:ef:00:01|X|X|X|X|deny|false|mode:match'

bl_log '문맥 기록 + 갱신기 시작'
bl_context_start
bl_daemon_start

PURE_MOUNT="$(mktemp -d /tmp/caafs_bench_mount_pure_XXXXXX)"
bl_log "순수 FUSE 데몬 기동: $PURE_MOUNT"
(
    trap - INT TERM
    # CAAFS 와 같은 백킹 루트에 마운트해 경로 깊이를 맞춘다(2026-11-09 — 전에는 $BACKING_DIR 에 붙여 CAAFS 쪽이 .bench_<RUN_ID> 한 단 깊었다)
    exec "$BENCH_BIN/pure_fuse" "$BACKING_ROOT" "$PURE_MOUNT" -f -s
) >>"$OUT_DIR/pure_fuse_stdout.log" 2>&1 &
PURE_PID=$!
for _ in $(seq 1 50); do
    mountpoint -q "$PURE_MOUNT" 2>/dev/null && break
    sleep 0.2
done
mountpoint -q "$PURE_MOUNT" 2>/dev/null || { echo "순수 FUSE 마운트 실패" >&2; exit 4; }

# ---------------------------------------------------------------- 픽스처(purefuse.sh 의 data 부분과 같은 배치)
make_fixture() {  # $1=루트 $2=정책 줄(빈 값이면 정책 없음)
    local root="$1" line="$2" i p
    mkdir -p "$root/data/dir_100"
    head -c 4096 /dev/urandom >"$root/data/f_4k.bin"
    for i in $(seq -w 1 100); do printf 'e%s' "$i" >"$root/data/dir_100/e$i"; done
    [ -n "$line" ] || return 0
    for p in "$root" "$root/data" "$root/data/dir_100" "$root/data/f_4k.bin"; do
        bl_set_policy "$p" "$line"
    done
}
bl_log '픽스처 생성'
make_fixture "$BACKING_DIR/fx" ""
make_fixture "$BACKING_DIR/fx_pol" "$NONMATCH"

root_of() {
    case "$1" in
        pure)  echo "$PURE_MOUNT/.bench_$RUN_ID/fx" ;;   # CAAFS 의 $VIEW_DIR/fx 와 같은 깊이
        nopol) echo "$VIEW_DIR/fx" ;;
        pol)   echo "$VIEW_DIR/fx_pol" ;;
    esac
}
pid_of() {
    case "$1" in
        pure) echo "$PURE_PID" ;;
        *)    echo "$DAEMON_PID" ;;
    esac
}
path_of() {  # $1=조건 $2=작업
    case "$2" in
        readdir) echo "$(root_of "$1")/data/dir_100" ;;
        *)       echo "$(root_of "$1")/data/f_4k.bin" ;;
    esac
}

# ---------------------------------------------------------------- 측정
MODES="pure nopol pol"
OPS="open_close stat readdir"
TRACE_DIR="$OUT_DIR/strace"
mkdir -p "$TRACE_DIR"

for op in $OPS; do
    for mode in $MODES; do
        pid="$(pid_of "$mode")"
        path="$(path_of "$mode" "$op")"
        # 캐시를 데워 둔다(첫 접근의 xattr 조회·LOOKUP 이 섞이지 않게) — 추적 없이
        "$BENCH_BIN/syscall_bench" --csv /dev/null --mode "$mode" --round 0 \
            --runs "$WARMUP" --warmup 0 --op "$op" --path "$path" >/dev/null

        # 데몬의 모든 스레드(ctx_watch 등 포함)에 붙인다
        targets=()
        for t in /proc/"$pid"/task/*; do targets+=(-p "${t##*/}"); done
        out="$TRACE_DIR/${op}_${mode}.txt"
        sudo strace -c -f -q -o "$out" "${targets[@]}" &
        TRACER_PID=$!
        sleep 1   # 부착 대기

        if [ "$DO_PERF" -eq 1 ]; then
            sudo perf record -q -F 999 -g -p "$pid" -o "$TRACE_DIR/${op}_${mode}.perf.data" &
            PERF_PID=$!
            sleep 1
        fi

        "$BENCH_BIN/syscall_bench" --csv /dev/null --mode "$mode" --round 1 \
            --runs "$RUNS" --warmup 0 --op "$op" --path "$path" >/dev/null

        if [ "$DO_PERF" -eq 1 ]; then
            sudo kill -INT "$PERF_PID" 2>/dev/null || true
            wait "$PERF_PID" 2>/dev/null || true
        fi
        sudo kill -INT "$TRACER_PID" 2>/dev/null || true
        # sudo 가 받은 INT 를 strace 로 넘긴다. 남아 있으면 strace 를 직접 찾아 끝낸다.
        sleep 0.5
        sudo pkill -INT -f "^strace -c -f -q -o $out" 2>/dev/null || true
        wait "$TRACER_PID" 2>/dev/null || true
        TRACER_PID=""
        bl_log "완료: $op / $mode → $out"
    done
done

# ---------------------------------------------------------------- 요약 — 작업 1번당 콜 수
# strace -c 표: % time | seconds | usecs/call | calls | errors | syscall  (errors 칸은 비어 있을 수 있다)
# calls 는 항상 4번째, 이름은 마지막 칸이다.
SUMMARY="$OUT_DIR/summary.md"
{
    echo "# 데몬 시스템 콜 — 작업 1번당 횟수 ($RUN_ID)"
    echo
    echo "- N=$RUNS (워밍업 $WARMUP 회는 추적 밖). 값 = 데몬 쪽 콜 수 / N. 시간은 strace 영향으로 쓰지 않는다."
    echo "- \`nopol − pure\` 가 큰 콜 = 데몬 기본 몫 후보, \`pol − nopol\` 이 큰 콜 = 정책 판정 몫 후보."
    echo "- 0.05 미만은 생략(문맥 감시 스레드 등 주기 작업이 섞인 것)."
    for op in $OPS; do
        echo
        echo "## $op"
        echo
        echo '| syscall | pure | nopol | pol | nopol − pure | pol − nopol |'
        echo '|---|---:|---:|---:|---:|---:|'
        awk -v n="$RUNS" '
            # 파일 순서: pure, nopol, pol
            FNR == 1 { m++ }
            $1 ~ /^[0-9.]+$/ && $4 ~ /^[0-9]+$/ { c[$NF, m] = $4; names[$NF] = 1 }
            END {
                for (s in names) {
                    p = c[s,1] / n; q = c[s,2] / n; r = c[s,3] / n
                    if (p < 0.05 && q < 0.05 && r < 0.05) continue
                    # total 은 맨 아래로 가도록 정렬 키를 크게 준다
                    key = (s == "total") ? -1 : r
                    printf "%012.4f|| %s | %.2f | %.2f | %.2f | %+.2f | %+.2f |\n", key + 1, s, p, q, r, q - p, r - q
                }
            }' "$TRACE_DIR/${op}_pure.txt" "$TRACE_DIR/${op}_nopol.txt" "$TRACE_DIR/${op}_pol.txt" \
            | sort -t'|' -k1,1r | sed 's/^[^|]*||/|/'
    done
    if [ "$DO_PERF" -eq 1 ]; then
        echo
        echo "## perf 상위 함수(self 기준)는 strace/<작업>_<조건>.perf.txt"
    fi
} >"$SUMMARY"

if [ "$DO_PERF" -eq 1 ]; then
    for f in "$TRACE_DIR"/*.perf.data; do
        sudo perf report -i "$f" --stdio --no-children --sort symbol 2>/dev/null | head -60 >"${f%.data}.txt"
    done
fi
# strace·perf 가 root 로 만든 파일을 사용자 소유로 돌려 둔다(정리·복사 편하게)
sudo chown -R "$(id -u):$(id -g)" "$TRACE_DIR"

bl_log "완료: $SUMMARY"
