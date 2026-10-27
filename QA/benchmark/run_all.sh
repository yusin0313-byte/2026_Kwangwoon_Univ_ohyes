#!/usr/bin/env bash
#
# 자동 벤치마크 3종(micro → macro → pipeline)을 이어서 돌리고 결과를 한 문서로 모은다
#
# QA-LEVEL: L2
# QA-WHAT:  사람 개입이 필요 없는 측정 전부. 끝나면 각 결과의 "한눈에 보기" 를 모은 INDEX.md 를 만든다
# QA-NEEDS: micro/macro/pipeline 과 같다. 스택(./test.sh run)이 떠 있으면 안 된다.
# QA-RUN:   bash QA/benchmark/run_all.sh            (정식, 약 40~50분)
#           bash QA/benchmark/run_all.sh --quick    (점검, 약 6~8분)
#           bash QA/benchmark/run_all.sh --daemon-debug   (데몬을 test.sh 와 같은 -d 로)
#
# 하나가 실패해도 다음 측정은 계속한다(각 스크립트가 자기 정리를 한다). Ctrl+C 는 지금
# 측정을 정리한 뒤 나머지를 건너뛰고 멈춘다.
# 사람이 해야 하는 반응 시간 실측(reaction.py)·유휴 CPU 는 여기 없다 — 스택을 띄워야 해서다.

BENCH_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
REPO_ROOT="$(cd "$BENCH_DIR/../.." && pwd -P)"

PASS_ARGS=()
for arg in "$@"; do
    case "$arg" in
        --quick|--daemon-debug) PASS_ARGS+=("$arg") ;;
        -h|--help) sed -n '2,16p' "$0"; exit 0 ;;
        *) printf '알 수 없는 옵션: %s (--quick, --daemon-debug 만 받는다)\n' "$arg" >&2; exit 2 ;;
    esac
done

STAMP="$(date +%Y%m%d_%H%M%S)"
INDEX_DIR="$REPO_ROOT/QA/.artifacts/benchmark/run_all_$STAMP"
mkdir -p "$INDEX_DIR"
INDEX="$INDEX_DIR/INDEX.md"

STOP=0
trap 'STOP=1' INT TERM   # 자식이 먼저 신호를 받아 정리한다. 여기서는 다음 측정만 막는다.

# C 측정기는 먼저 한 번 빌드해 둔다(각 스크립트도 확인하지만 실패를 앞에서 알리려고).
if ! make -s -C "$BENCH_DIR" >/dev/null; then
    echo 'C 측정기 빌드 실패: make -C QA/benchmark 출력을 보세요.' >&2
    exit 3
fi

declare -A RESULT_DIR STATUS ELAPSED
ORDER=(micro macro pipeline)

for name in "${ORDER[@]}"; do
    if [ "$STOP" -eq 1 ]; then
        STATUS[$name]="건너뜀(중단)"
        continue
    fi
    printf '\n==================== %s 시작 (%s) ====================\n' "$name" "$(date '+%H:%M:%S')"
    log="$INDEX_DIR/$name.console.log"
    t0=$(date +%s)
    # tee 가 Ctrl+C 로 먼저 죽으면 자식의 정리 출력이 SIGPIPE 로 끊긴다 — tee 는 신호를 무시한다
    bash "$BENCH_DIR/$name.sh" "${PASS_ARGS[@]}" 2>&1 | (trap '' INT TERM; exec tee "$log")
    rc=${PIPESTATUS[0]}
    ELAPSED[$name]=$(( $(date +%s) - t0 ))
    # 각 스크립트가 첫 줄쯤에 찍는 "결과 폴더: …" 에서 위치를 얻는다
    RESULT_DIR[$name]="$(grep -m1 -o '결과 폴더: .*' "$log" | sed 's/^결과 폴더: //')"
    if [ "$rc" -eq 0 ]; then STATUS[$name]="완료"; else STATUS[$name]="실패(종료 코드 $rc)"; fi
    [ "$STOP" -eq 1 ] && STATUS[$name]="중단됨"
done

# ---------------------------------------------------------------- INDEX.md
{
    echo "# 벤치마크 묶음 결과 — $STAMP"
    echo
    echo "옵션: ${PASS_ARGS[*]:-(정식)}"
    echo
    echo "| 측정 | 상태 | 걸린 시간 | 결과 폴더 |"
    echo "|---|---|---:|---|"
    for name in "${ORDER[@]}"; do
        sec=${ELAPSED[$name]:-0}
        printf '| %s | %s | %d분 %02d초 | `%s` |\n' "$name" "${STATUS[$name]}" $((sec / 60)) $((sec % 60)) \
            "${RESULT_DIR[$name]:-—}"
    done
    echo
    for name in "${ORDER[@]}"; do
        dir="${RESULT_DIR[$name]:-}"
        echo "## $name"
        echo
        if [ -n "$dir" ] && [ -f "$dir/summary.md" ]; then
            # summary.md 의 "한눈에 보기" 절만 옮긴다(다음 빈 줄 뒤 인용문 앞까지)
            awk '/^## 한눈에 보기/{on=1; next} on && /^> /{exit} on && /^### /{exit} on' "$dir/summary.md"
            echo "상세: \`$dir/summary.md\`"
        else
            echo "요약 없음 — \`$INDEX_DIR/$name.console.log\` 를 보세요."
        fi
        echo
    done
    echo "## 정리 확인"
    echo
    bash "$BENCH_DIR/cleanup_leftovers.sh" | sed 's/^/    /'
} >"$INDEX"

printf '\n==================== 전체 끝 (%s) ====================\n' "$(date '+%H:%M:%S')"
sed -n '1,/^## micro/p' "$INDEX" | sed '$d'
echo "묶음 요약: $INDEX"
tail -n 3 "$INDEX"
