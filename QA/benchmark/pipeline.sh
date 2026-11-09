#!/usr/bin/env bash
#
# CAAFS 반응 파이프라인 벤치마크(M6) — 감지기 이벤트 → 공유 메모리 → 차단/해제
#
# QA-LEVEL: L2
# QA-WHAT:  실제 context_aggregator 와 caafs_daemon 을 띄우고, 가짜 WiFi 감지기 이벤트를
#           보내 공유 메모리 반영·접근 판정이 뒤집히기까지의 지연을 차단·해제 두 방향으로 잰다
# QA-NEEDS: Linux, fuse3, script(util-linux), gcc, python3. 스택이 떠 있으면 안 된다.
# QA-RUN:   bash QA/benchmark/pipeline.sh            (기본 1000쌍)
#           bash QA/benchmark/pipeline.sh --quick    (점검용 30쌍)
#
# 감지 주기(WiFi 15초 스캔 등)는 여기 없다. 종단 시간 = 감지 지연 + 이 값이다.
# 감지 지연 실측은 reaction.sh.
#
# fake_context.py 를 쓰지 않는다 — aggregator 와 동시에 쓰면 writer 가 둘이 된다.

source "$(dirname "${BASH_SOURCE[0]}")/bench_lib.sh"

RUNS=1000
WARMUP=20
OUTPUT_ROOT=""
while [ $# -gt 0 ]; do
    case "$1" in
        --runs) RUNS="$2"; shift 2 ;;
        --daemon-debug) DAEMON_DEBUG=1; shift ;;
        --output) OUTPUT_ROOT="$2"; shift 2 ;;
        --quick) RUNS=30; WARMUP=5; shift ;;
        -h|--help) sed -n '2,16p' "$0"; exit 0 ;;
        *) printf '알 수 없는 옵션: %s\n' "$1" >&2; exit 2 ;;
    esac
done

bl_preflight_isolated
bl_need_cmd script
make -s -C "$BENCH_DIR" >/dev/null || { echo 'C 측정기 빌드 실패: make -C QA/benchmark' >&2; exit 3; }
[ -x "$REPO_ROOT/context_aggregator" ] || { echo 'context_aggregator 가 없습니다. make 하세요.' >&2; exit 3; }

AGG_WRAPPER_PID=""
stop_aggregator() {
    [ -n "$AGG_WRAPPER_PID" ] || return 0
    # script 래퍼의 자식(=aggregator)만 고른다 — 다른 곳에서 띄운 aggregator 는 건드리지 않는다.
    pkill -TERM -P "$AGG_WRAPPER_PID" 2>/dev/null || true
    kill -TERM "$AGG_WRAPPER_PID" 2>/dev/null || true
    local _
    for _ in $(seq 1 30); do
        kill -0 "$AGG_WRAPPER_PID" 2>/dev/null || break
        sleep 0.1
    done
    pkill -KILL -P "$AGG_WRAPPER_PID" 2>/dev/null || true
    kill -KILL "$AGG_WRAPPER_PID" 2>/dev/null || true
    # 신호로 죽으면 aggregator 가 소켓 파일을 못 지울 수 있다(다음 기동 때 지우긴 한다).
    pgrep -f '(^|/)context_aggregator([[:space:]]|$)' >/dev/null 2>&1 || rm -f /tmp/aggregator_sock.sock
    AGG_WRAPPER_PID=""
    return 0
}
EXTRA_CLEANUP=stop_aggregator
trap bl_cleanup EXIT INT TERM

bl_init_run pipeline "$OUTPUT_ROOT"
echo "runs=$RUNS warmup=$WARMUP daemon_debug=$DAEMON_DEBUG" | tee "$OUT_DIR/parameters.txt"
bl_collect_env before

# aggregator 는 ncurses 라 터미널이 필요하다 — test.sh webui 와 같이 script 의 pty 안에서 띄운다.
bl_log 'context_aggregator 기동'
setsid script -qec "$REPO_ROOT/context_aggregator" "$OUT_DIR/aggregator.typescript" \
    </dev/null >/dev/null 2>&1 &
AGG_WRAPPER_PID=$!
IPC_CREATED=1
for _ in $(seq 1 50); do
    [ -e /dev/shm/caafs_context ] && [ -S /tmp/aggregator_sock.sock ] && break
    sleep 0.1
done
[ -e /dev/shm/caafs_context ] || { echo 'aggregator 가 공유 메모리를 만들지 못했습니다.' >&2; exit 4; }

# 데몬은 aggregator 뒤에 띄운다 — 시작할 때 한 번만 공유 메모리에 붙는다.
bl_daemon_start

TARGET_BACKING="$BACKING_DIR/pipe/target.txt"
mkdir -p "$(dirname "$TARGET_BACKING")"
printf 'pipeline' >"$TARGET_BACKING"
# 주변 WiFi 에 aa:bb:cc:dd:ee:01 이 보이면 deny (pipeline_probe.c 의 BSSID_BLOCK)
bl_set_policy "$TARGET_BACKING" 'pp|X|X|aa:bb:cc:dd:ee:01|X|X|X|X|deny|false|mode:match'

bl_log "측정: $RUNS 쌍(해제·차단)"
"$BENCH_BIN/pipeline_probe" --csv "$RAW_DIR/pipeline.csv" \
    --target "$VIEW_DIR/pipe/target.txt" --runs "$RUNS" --warmup "$WARMUP"

bl_sanity_counts
bl_collect_env after
python3 "$BENCH_DIR/analyze.py" "$OUT_DIR" || bl_log '[경고] 분석 실패 — 원자료는 raw/ 에 있다'
bl_log "완료: $OUT_DIR/summary.md"
