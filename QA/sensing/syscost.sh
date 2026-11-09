#!/usr/bin/env bash
# QA-LEVEL: L4
# QA-WHAT: B-1. 감지 한 주기 비용 — 감지기마다 perf stat(CPU·문맥 전환)과 strace -c(시스템 콜)를
#          따로 돌려 "주기당 CPU ms·시스템 콜 수" 를 낸다. 코드 수정 없음
# QA-NEEDS: 우분투 VM, ./test.sh run 으로 감지기 5종이 떠 있을 것, sudo, perf(linux-tools)·strace
# QA-RUN: bash QA/sensing/syscost.sh run [초] → bash QA/sensing/syscost.sh report
#
# 사용법
#   bash QA/sensing/syscost.sh run [초]   기본 600초. perf 단계 → strace 단계를 차례로(합계 2배 시간)
#   bash QA/sensing/syscost.sh report     최신 회차 요약 → syscost_*/summary.md
#
# 주의
#   - strace 는 대상을 느리게 만든다. A(idle_cpu.sh) 와 같은 시간에 돌리지 않는다
#   - 감지기 다섯을 동시에 붙인다(서로 다른 프로세스라 간섭이 작다). perf 와 strace 는 서로 다른 구간
#   - wifi_detector 는 root 로 돌고, 다른 감지기도 Ubuntu 의 ptrace 제한(yama) 때문에 sudo 가 필요하다
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
HERE="$ROOT/QA/sensing"
OUT_BASE="$ROOT/QA/.artifacts/sensing"
LIB="$HERE/sensing_lib.py"

die() { echo "[syscost] $*" >&2; exit 1; }

run() {
    local dur="$1"
    command -v strace >/dev/null 2>&1 || die "strace 없음 — sudo apt install strace"
    command -v perf >/dev/null 2>&1 || die "perf 없음 — sudo apt install linux-tools-\$(uname -r) linux-tools-generic"
    sudo -v || die "sudo 가 필요하다"

    local out
    out="$OUT_BASE/syscost_$(date +%m%d_%H%M%S)"
    mkdir -p "$out" || die "결과 폴더를 못 만든다: $out"
    python3 "$LIB" pids detector > "$out/targets.txt"
    [ -s "$out/targets.txt" ] || die "감지기가 하나도 안 떠 있다 — ./test.sh run 먼저"
    {
        echo "duration=$dur"
        echo "started=$(date '+%Y-%m-%d %H:%M:%S')"
        echo "kernel=$(uname -r)"
    } > "$out/meta.txt"
    echo "[syscost] 대상:"
    sed 's/^/    /' "$out/targets.txt"
    [ "$(wc -l < "$out/targets.txt")" -ge 5 ] || echo "[syscost] 경고: 감지기가 5개 미만이다"

    local bg=()
    trap 'echo; echo "[syscost] 중단 — 붙어 있는 도구를 정리한다"; for p in "${bg[@]}"; do sudo kill -INT "$p" 2>/dev/null; done; exit 130' INT TERM

    # 1단계: perf stat — CPU 시간(task-clock)·문맥 전환. 주기당 값은 report 에서 나눈다
    echo "[syscost] 1/2 perf stat ${dur}초 ($(date +%H:%M:%S) ~ $(date -d "+${dur} seconds" +%H:%M:%S))"
    while read -r pid name; do
        sudo perf stat -e task-clock,context-switches,cpu-migrations,page-faults \
            -p "$pid" -o "$out/perf_${name}.txt" -- sleep "$dur" >/dev/null 2>&1 &
        bg+=("$!")
    done < "$out/targets.txt"
    wait
    bg=()

    # 2단계: strace -c — 시스템 콜 횟수. -f 로 자식(popen 한 wpa_cli·ip)까지 센다.
    # timeout 이 SIGINT 를 보내면 strace 가 떨어져 나가면서 표를 쓴다
    echo "[syscost] 2/2 strace -c ${dur}초 ($(date +%H:%M:%S) ~ $(date -d "+${dur} seconds" +%H:%M:%S))"
    while read -r pid name; do
        sudo timeout -s INT "$dur" strace -c -f -p "$pid" -o "$out/strace_${name}.txt" >/dev/null 2>&1 &
        bg+=("$!")
    done < "$out/targets.txt"
    wait
    trap - INT TERM

    sudo chown "$(id -u):$(id -g)" "$out"/* 2>/dev/null   # sudo 로 만든 결과 파일을 내 것으로
    echo "[syscost] 끝 — $out"
    echo "[syscost] 요약은 bash QA/sensing/syscost.sh report"
}

cmd="${1:-}"
case "$cmd" in
    run)
        dur="${2:-600}"
        case "$dur" in ''|*[!0-9]*) die "초는 숫자로: $dur";; esac
        run "$dur"
        ;;
    report)
        python3 "$LIB" syscost-report "$OUT_BASE"
        ;;
    *)
        sed -n '8,16p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
        exit 2
        ;;
esac
