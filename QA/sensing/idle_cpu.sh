#!/usr/bin/env bash
# QA-LEVEL: L4
# QA-WHAT: A. 유휴 CPU·문맥 전환 — 감지기·수집기·데몬이 파일 작업 없이 상주할 때 CPU 를 얼마나 먹는지,
#          시스템 데몬(wpa_supplicant·bluetoothd·udev·NM·dbus)에 일을 얼마나 시키는지(s1 − s0)
# QA-NEEDS: 우분투 VM, 실제 감지기(동글·BT). pidstat(sysstat)는 있으면 시계열을 덤으로 남긴다
# QA-RUN: bash QA/sensing/idle_cpu.sh s0 → ./test.sh run → bash QA/sensing/idle_cpu.sh s1 → … report
#
# 사용법
#   bash QA/sensing/idle_cpu.sh s0 [초]   기준선 — 스택을 내린 상태(./test.sh stop 뒤). 시스템 데몬만 잰다
#   bash QA/sensing/idle_cpu.sh s1 [초]   유휴 — ./test.sh run 으로 전체 스택, 파일 작업 없이 둔다
#   bash QA/sensing/idle_cpu.sh s2 [초]   문맥 많음 — s1 + 앱 여러 개·BT 기기 많은 곳 (선택)
#   bash QA/sensing/idle_cpu.sh report    회차 전부 요약 → QA/.artifacts/sensing/idle_report_*.md
#   기본 600초. 재는 동안 마우스·키보드를 건드리지 않는다(화면 갱신도 CPU 다)
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
HERE="$ROOT/QA/sensing"
OUT_BASE="$ROOT/QA/.artifacts/sensing"
LIB="$HERE/sensing_lib.py"

die() { echo "[idle_cpu] $*" >&2; exit 1; }

# 우리 컴포넌트가 몇 개 떠 있나 — s0 은 0 이어야 하고 s1/s2 는 수집기·데몬이 있어야 한다
count_ours() { { python3 "$LIB" pids caafs; python3 "$LIB" pids detector; } | wc -l; }
count_detectors() { python3 "$LIB" pids detector | wc -l; }

measure() {
    local state="$1" dur="$2"
    local stamp out
    stamp="$(date +%m%d_%H%M%S)"
    out="$OUT_BASE/idle_${state}_${stamp}"
    mkdir -p "$out" || die "결과 폴더를 못 만든다: $out"

    # 실행 조건을 남긴다 — 데몬을 -d 로 띄웠는지가 수치 해석에 필요하다
    local daemon_pid daemon_cmd=""
    daemon_pid="$(python3 "$LIB" pids caafs | awk '$2=="caafs_daemon"{print $1; exit}')"
    if [ -n "$daemon_pid" ]; then
        daemon_cmd="$(tr '\0' ' ' < "/proc/$daemon_pid/cmdline" 2>/dev/null)"
    fi
    {
        echo "state=$state"
        echo "duration=$dur"
        echo "started=$(date '+%Y-%m-%d %H:%M:%S')"
        echo "kernel=$(uname -r)"
        echo "ncpu=$(nproc)"
        echo "daemon_cmdline=$daemon_cmd"
    } > "$out/meta.txt"
    python3 "$LIB" pids all > "$out/targets.txt"

    echo "[idle_cpu] $state — ${dur}초 잰다. 대상:"
    sed 's/^/    /' "$out/targets.txt"
    case "$daemon_cmd" in
        *" -d"*) echo "[idle_cpu] 참고: 데몬이 -d 로 떠 있다(test.sh 기본). 파일 요청이 없으면 출력이 거의 없어 영향은 작다";;
    esac

    # 시계열(덤) — pidstat 이 있으면 1초 간격으로 남긴다. 수치는 /proc 스냅샷 차이로 계산한다
    local pidstat_pid=""
    if command -v pidstat >/dev/null 2>&1; then
        local pids
        pids="$(awk '{print $1}' "$out/targets.txt" | paste -sd, -)"
        if [ -n "$pids" ]; then
            pidstat -h -u -w -r -t -p "$pids" 1 "$dur" > "$out/pidstat.txt" 2>&1 &
            pidstat_pid=$!
        fi
    else
        echo "[idle_cpu] pidstat 없음 — 시계열은 건너뛴다(sudo apt install sysstat)"
    fi

    # Ctrl+C 면 pidstat 을 정리하고 끝낸다. 이 회차는 after.json 이 없어 보고에서 빠진다
    trap '[ -n "$pidstat_pid" ] && kill "$pidstat_pid" 2>/dev/null; echo; echo "[idle_cpu] 중단 — $out 은 보고에서 빠진다"; exit 130' INT TERM

    python3 "$LIB" snap "$out/before.json" || die "스냅샷 실패"
    echo "[idle_cpu] 시작 $(date +%H:%M:%S), 끝 예정 $(date -d "+${dur} seconds" +%H:%M:%S)"
    local left="$dur"
    while [ "$left" -gt 0 ]; do                        # 1분마다 남은 시간만 알린다
        local step=$(( left < 60 ? left : 60 ))
        sleep "$step"
        left=$(( left - step ))
        [ "$left" -gt 0 ] && echo "[idle_cpu]   남은 ${left}초"
    done
    python3 "$LIB" snap "$out/after.json" || die "스냅샷 실패"
    [ -n "$pidstat_pid" ] && wait "$pidstat_pid" 2>/dev/null
    trap - INT TERM
    echo "[idle_cpu] 끝 — $out"
    echo "[idle_cpu] 요약은 bash QA/sensing/idle_cpu.sh report"
}

cmd="${1:-}"
dur="${2:-600}"
case "$dur" in ''|*[!0-9]*) die "초는 숫자로: $dur";; esac

case "$cmd" in
    s0)
        [ "$(count_ours)" -eq 0 ] || die "CAAFS 컴포넌트가 떠 있다 — ./test.sh stop 먼저 (python3 $LIB pids caafs 로 확인)"
        measure s0 "$dur"
        ;;
    s1|s2)
        python3 "$LIB" pids caafs | grep -q ' context_aggregator$' || die "수집기가 안 떠 있다 — ./test.sh run 먼저"
        python3 "$LIB" pids caafs | grep -q ' caafs_daemon$' || die "데몬이 안 떠 있다 — ./test.sh run 먼저"
        n="$(count_detectors)"
        [ "$n" -ge 5 ] || echo "[idle_cpu] 경고: 감지기가 ${n}개만 떠 있다(5개 기대). 없는 축은 0 으로 나온다"
        measure "$cmd" "$dur"
        ;;
    report)
        python3 "$LIB" idle-report "$OUT_BASE"
        ;;
    *)
        sed -n '9,15p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
        exit 2
        ;;
esac
