#!/usr/bin/env bash
# CAAFS 메모리 사용량 수집기
#
# 계획서: plans/PLAN_메모리사용량측정_2026-09-08.md
# 진행 순서: mem/README.md
# 결과: mem/out/*.csv
#
# 이 스크립트는 "재기"만 한다. 스택을 띄우는 것(./test.sh run)과 부하를 만드는 것은
# 사람이 하고, 그 상태에서 아래 명령을 부른다.
#
#   bash mem/mem.sh s0            끈 상태 기준점 (MemAvailable + slab)
#   bash mem/mem.sh s1            워밍업 기다렸다가 1초 간격 5분
#   bash mem/mem.sh s2 [초]       0.1초 간격 (기본 300초)
#   bash mem/mem.sh s3            60초 간격 6시간
#   bash mem/mem.sh uno           soffice(UNO 리스너) 1회
#   bash mem/mem.sh shm           공유 메모리 1회
#   bash mem/mem.sh slab <라벨>   커널 slab 1회
#   bash mem/mem.sh mem <라벨>    MemAvailable 1회
#   bash mem/mem.sh baseline      빈 Flask 앱 값 (api_server 에서 빼려고)
#   bash mem/mem.sh reset         스택 정지 + soffice 정리 + 확인
#   bash mem/mem.sh report <라벨> 요약 보기
set -u

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
OUT="$HERE/out"
mkdir -p "$OUT"

# 측정 대상 — "표시이름:찾을 문자열"
#  soffice 는 사용자가 연 문서 창이 아니라 external_app 이 띄우는 UNO 리스너다.
#  wpa_cli 는 wifi_detector 가 5초마다 잠깐 띄우는 자식이라 합계에서 뺀다.
TARGETS='
caafs_daemon:caafs_daemon
context_aggregator:context_aggregator
bt_detector:detector/bt_detector_dbus
wifi_detector:detector/wifi_detector
gateway_detector:detector/gateway_detector
dev_detector:detector/dev_detector
process_detector:detector/process_detector
api_server:backend/api_server.py
external_app:src/external_app.py
soffice_uno:accept=socket,host=127.0.0.1,port=2002
wpa_cli:wpa_cli
'

# ------------------------------------------------------------ 값 읽기

# 프로세스 하나의 Pss / SwapPss (kB). 못 읽으면 아무것도 안 찍는다.
read_pss() {
    awk '/^Pss:/{p=$2} /^SwapPss:/{s=$2} END{if(p!="")print p+0, s+0}' \
        "/proc/$1/smaps_rollup" 2>/dev/null
}

# 지금 살아 있는 대상들의 (이름, pid) 목록을 만든다.
# pgrep 은 한 번에 수십 ms 걸려서 0.1초 간격 수집 때 매번 부르면 간격이 밀린다.
# 그래서 목록을 만들어 두고 재사용한다.
NAMES=(); PIDS=()
find_targets() {
    NAMES=(); PIDS=()
    local entry name pat pid
    for entry in $TARGETS; do
        name="${entry%%:*}"
        pat="${entry#*:}"
        for pid in $(pgrep -f "$pat" 2>/dev/null); do
            NAMES+=("$name"); PIDS+=("$pid")
        done
    done
}

# 만들어 둔 목록으로 한 줄씩 CSV 에 적는다.
# 죽은 프로세스가 있으면 1(재조회 필요)을 돌려준다.
snap() {
    local csv="$1" i vals miss=0
    for i in "${!PIDS[@]}"; do
        vals="$(read_pss "${PIDS[$i]}")"
        if [ -z "$vals" ]; then miss=1; continue; fi
        echo "$EPOCHSECONDS,${NAMES[$i]},${PIDS[$i]},${vals% *},${vals#* }" >> "$csv"
    done
    return "$miss"
}

# 대상 전체 Pss 합계 (kB). 워밍업 판정에 쓴다. wpa_cli 는 뺀다.
total_pss() {
    local sum=0 i vals
    find_targets
    for i in "${!PIDS[@]}"; do
        [ "${NAMES[$i]}" = "wpa_cli" ] && continue
        vals="$(read_pss "${PIDS[$i]}")"
        [ -z "$vals" ] && continue
        sum=$(( sum + ${vals% *} ))
    done
    echo "$sum"
}

# 상태가 끝날 때 VmHWM 을 따로 남긴다.
# 0.1초 간격으로도 놓치는 순간 피크를 커널이 대신 기록해 둔 값이다.
save_hwm() {
    local label="$1" f="$OUT/$1_vmhwm.txt" i hwm
    : > "$f"
    find_targets
    for i in "${!PIDS[@]}"; do
        hwm="$(awk '/^VmHWM:/{print $2}' "/proc/${PIDS[$i]}/status" 2>/dev/null)"
        [ -n "$hwm" ] && echo "${NAMES[$i]} ${PIDS[$i]} $hwm kB" >> "$f"
    done
    echo "[VmHWM] $f"
}

# ------------------------------------------------------------ 워밍업

# 막 띄운 직후에는 라이브러리를 올리고 첫 스캔을 도느라 값이 오르내린다.
# 5초마다 총합을 보다가, 최근 30초 동안 변동이 1% 미만이면 안정된 것으로 본다.
# 30초인 이유: external_app 이 10초마다 도니까 세 바퀴다.
warmup() {
    local i=0 v lo hi
    local -a win=()
    echo "[워밍업] 값이 안정될 때까지 기다린다 (최대 5분)"
    while [ "$i" -lt 60 ]; do
        v="$(total_pss)"
        win+=("$v")
        [ "${#win[@]}" -gt 6 ] && win=("${win[@]:1}")
        if [ "${#win[@]}" -eq 6 ]; then
            lo="$(printf '%s\n' "${win[@]}" | sort -n | head -1)"
            hi="$(printf '%s\n' "${win[@]}" | sort -n | tail -1)"
            if [ "$hi" -gt 0 ] && [ $(( (hi - lo) * 100 / hi )) -lt 1 ]; then
                echo "[워밍업] 됐다 — 총 ${hi} kB, $(( i * 5 ))초 걸림"
                return 0
            fi
        fi
        sleep 5
        i=$(( i + 1 ))
    done
    echo "[워밍업] 5분 안에 안 잡혔다. 그대로 진행하되 이 사실을 기록할 것."
}

# ------------------------------------------------------------ 수집

# $1=라벨  $2=간격(초)  $3=총시간(초)
sample() {
    local label="$1" gap="$2" dur="$3" csv end n=0
    csv="$OUT/$label.csv"
    echo "ts,name,pid,pss_kb,swappss_kb" > "$csv"
    find_targets
    echo "[$label] 대상 ${#PIDS[@]}개, ${gap}초 간격으로 ${dur}초 수집"
    end=$(( EPOCHSECONDS + dur ))
    while [ "$EPOCHSECONDS" -lt "$end" ]; do
        # 프로세스가 죽었거나(읽기 실패), 10번에 한 번은 목록을 다시 만든다.
        # soffice 는 마지막 문서를 닫으면 죽었다 다시 뜨므로 특히 필요하다.
        snap "$csv" || n=99
        n=$(( n + 1 ))
        [ "$n" -ge 10 ] && { find_targets; n=0; }
        sleep "$gap"
    done
    save_hwm "$label"
    echo "[$label] 끝 → bash mem/mem.sh report $label"
}

# ------------------------------------------------------------ 한 번씩만 재는 것

meminfo_once() {
    local v; v="$(awk '/^MemAvailable:/{print $2}' /proc/meminfo)"
    echo "$EPOCHSECONDS,$1,$v" >> "$OUT/memavailable.csv"
    echo "[MemAvailable] $1 = $v kB"
}

slab_once() {
    local f="$OUT/slab_$1.txt"
    # fuse_inode 는 파일을 연 흔적이라 남지만, fuse_request 는 처리 중인 요청이라
    # 부하가 끝나면 사라진다 → S2 가 "도는 중"에 한 번 찍어야 한다.
    if ! grep -E '^(fuse_inode|fuse_request)' /proc/slabinfo > "$f" 2>/dev/null; then
        echo "(못 읽었다 — root 로 실행해야 한다)" > "$f"
    fi
    echo "[slab] $1"; cat "$f"
}

shm_once() {
    local f="$OUT/shm.txt" pat pid v
    {
        echo "--- /dev/shm ---"
        ls -l /dev/shm/ 2>/dev/null
        du /dev/shm/* 2>/dev/null
        echo "--- Pss_Shmem (쓰는 쪽 1개 + 읽는 쪽 2개) ---"
        for pat in context_aggregator caafs_daemon backend/api_server.py; do
            for pid in $(pgrep -f "$pat" 2>/dev/null); do
                v="$(awk '/^Pss_Shmem:/{print $2}' "/proc/$pid/smaps_rollup" 2>/dev/null)"
                [ -n "$v" ] && echo "$pat $pid $v kB"
            done
        done
    } > "$f"
    echo "[shm]"; cat "$f"
}

uno_once() {
    local pid v
    pid="$(pgrep -f 'accept=socket,host=127.0.0.1,port=2002' | head -1)"
    if [ -z "$pid" ]; then
        echo "[uno] soffice 리스너 없음"
        echo "      external_app 을 아직 안 띄웠다면 정상이다 — 이게 '띄우기 전' 값이다."
        echo "      이미 띄웠는데 없다면, LibreOffice 를 사람이 먼저 열어 둔 것이다(측정 불가)."
        return 0
    fi
    v="$(read_pss "$pid")"
    echo "[uno] pid=$pid  Pss=${v% *} kB" | tee -a "$OUT/uno.txt"
}

# 빈 Flask 앱 하나를 띄워서 값을 잰다.
# api_server 값에서 이걸 빼야 "Flask 몫"과 "우리 코드 몫"이 갈린다.
baseline_flask() {
    local py pid v
    if ! python3 -c 'import flask' 2>/dev/null; then
        echo "[기준선C] flask 가 없다 — pip3 install flask 후 다시"
        return 1
    fi
    py="$(mktemp /tmp/mem_flask_XXXXXX.py)"
    cat > "$py" <<'PYEOF'
from flask import Flask
app = Flask(__name__)
app.run(port=5099)
PYEOF
    python3 "$py" >/dev/null 2>&1 &
    pid=$!
    sleep 5                      # 서버가 다 뜰 때까지
    v="$(read_pss "$pid")"
    if [ -z "$v" ]; then
        echo "[기준선C] 앱이 안 떴다 — 5099 포트가 이미 쓰이는지 확인할 것"
    else
        echo "[기준선C] 빈 Flask 앱 Pss=${v% *} kB" | tee -a "$OUT/baseline.txt"
        echo "          (파이썬만 띄운 값 3693 kB 를 빼면 Flask 몫이다)"
    fi
    kill "$pid" 2>/dev/null
    rm -f "$py"
}

# ------------------------------------------------------------ 정리

do_reset() {
    echo "[정리] 스택 내린다"
    ( cd "$ROOT" && ./test.sh stop )
    # test.sh 는 soffice 를 안 죽인다(정리 목록에 없다).
    # 남겨 두면 MemAvailable 이 원래대로 안 돌아와서, 멀쩡한 걸 결함으로 읽게 된다.
    pkill -f 'accept=socket,host=127.0.0.1,port=2002' 2>/dev/null
    sleep 2
    echo "[정리] 남은 soffice:"; pgrep -a soffice || echo "  없음 (정상)"
    echo "[정리] /dev/shm:";     ls -A /dev/shm/    || echo "  비어 있음 (정상)"
    echo "[정리] 뭔가 남아 있으면 그 자체가 적어 둘 결함이다."
}

# ------------------------------------------------------------ 요약

do_report() {
    local csv="$OUT/$1.csv" n vals cnt med max smed=0 smax=0
    [ -f "$csv" ] || { echo "그런 라벨 없다: $1"; exit 1; }

    echo "== $1 =="
    printf "%-20s %10s %10s %7s\n" "프로세스" "중앙값kB" "최대kB" "샘플수"
    for n in $(awk -F, 'NR>1{print $2}' "$csv" | sort -u); do
        vals="$(awk -F, -v t="$n" 'NR>1 && $2==t {print $4}' "$csv" | sort -n)"
        cnt="$(echo "$vals" | wc -l)"
        med="$(echo "$vals" | sed -n "$(( (cnt + 1) / 2 ))p")"
        max="$(echo "$vals" | tail -1)"
        printf "%-20s %10d %10d %7d\n" "$n" "$med" "$max" "$cnt"
        if [ "$n" != "wpa_cli" ]; then
            smed=$(( smed + med )); smax=$(( smax + max ))
        fi
    done
    printf "%-20s %10d %10d\n" "합계(wpa_cli 빼고)" "$smed" "$smax"

    # 스왑을 껐으니 SwapPss 는 0 이어야 한다. 0 이 아니면 조건이 깨진 것이다.
    if awk -F, 'NR>1 && $5+0>0 {found=1} END{exit !found}' "$csv"; then
        echo
        echo "*** SwapPss 가 0 이 아니다 — swapoff 가 풀렸다. 이 회차는 버릴 것 ***"
    fi

    [ -f "$OUT/$1_vmhwm.txt" ] && { echo; echo "-- VmHWM(최고 기록) --"; cat "$OUT/$1_vmhwm.txt"; }

    # 6시간짜리는 늘어나는 추세가 있는지 본다(단순 최소자승).
    if [ "$1" = "s3" ]; then
        echo
        echo "-- 시간당 증가량 --"
        awk -F, 'NR>1 && $2!="wpa_cli" {t[$1]+=$4}
        END {
            for (k in t) { n++; x[n]=k; y[n]=t[k] }
            if (n < 3) { print "  포인트가 모자라다"; exit }
            for (i=1;i<=n;i++) { sx+=x[i]; sy+=y[i] }
            mx=sx/n; my=sy/n
            for (i=1;i<=n;i++) { num+=(x[i]-mx)*(y[i]-my); den+=(x[i]-mx)^2 }
            if (den>0) printf "  %.1f kB/시간 (포인트 %d개)\n", num/den*3600, n
        }' "$csv"
        echo "  양수라고 바로 누수는 아니다. 스택을 평소 상태로 돌린 뒤 s1 값과 비교할 것."
    fi
}

# ------------------------------------------------------------ 진입점

case "${1:-help}" in
    s0)       meminfo_once "s0_stopped"; slab_once "s0" ;;
    s1)       warmup; meminfo_once "s1_running"; sample s1 1 300 ;;
    s2)       sample s2 0.1 "${2:-300}" ;;
    s3)       sample s3 60 21600 ;;
    uno)      uno_once ;;
    shm)      shm_once ;;
    slab)     slab_once "${2:?라벨을 적어라 (mount_before, s2_during 등)}" ;;
    mem)      meminfo_once "${2:?라벨을 적어라 (after_stop 등)}" ;;
    baseline) baseline_flask ;;
    reset)    do_reset ;;
    report)   do_report "${2:?라벨을 적어라 (s1 등)}" ;;
    *)        sed -n '2,25p' "$0" ;;
esac
