#!/usr/bin/env bash
# CAAFS 메모리 사용량 수집기
#
# 계획서: plans/PLAN_메모리사용량측정_2026-09-08.md
# 진행 순서: mem/README.md
# 결과: mem/out/*.csv
#
# run 하나로 한 회차가 끝난다. 기동·부하·정리까지 스크립트가 한다.
# 사람이 하는 건 중간에 USB 를 꽂았다 빼는 것뿐이고, 그것도 30초 지나면 넘어간다.
#
#   bash mem/mem.sh run [횟수]        한 회차를 통째로 (기동→S1→부하→S2→정리). 이것만 돌리면 된다
#   ※ sudo 를 붙이지 말 것 — gnome-terminal 이 안 떠서 아무것도 측정되지 않는다.
#     root 가 필요한 곳(slab, wifi_detector)만 스크립트가 알아서 sudo 를 쓴다.
#
#   낱개로 부를 때:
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

# sudo 로 돌리면 결과 파일이 root 소유가 되어, 다음 회차에 일반 사용자로 덮어쓸 때 막힌다.
# 그래서 끝날 때 원래 사용자에게 돌려준다.
fix_owner() {
    [ -n "${SUDO_USER:-}" ] || return 0
    chown -R "$SUDO_USER" "$OUT"      2>/dev/null
    chown -h "$SUDO_USER" "$HERE/out" 2>/dev/null
    return 0
}
trap 'fix_owner; stop_keepalive' EXIT

# run 은 돌릴 때마다 out.<월일_시분>/ 을 새로 만들고 mem/out 이 거기를 가리키게 한다.
# 이렇게 해야 다시 돌려도 지난 결과가 안 지워진다.
# report 나 낱개 명령은 늘 mem/out(= 가장 최근 것)을 본다.
# 지난 결과를 보려면 mem/out.0909_2230/ 처럼 폴더를 직접 열면 된다.
start_new_out() {
    local d="$HERE/out.$(date +%m%d_%H%M)"
    mkdir -p "$d"
    # mem/out 이 링크가 아니라 진짜 디렉터리면(첫 실행 등) 비켜 둔다.
    # 비어 있으면 그냥 지우고, 안에 뭐가 있으면 이름을 바꿔 남긴다.
    if [ -d "$HERE/out" ] && [ ! -L "$HERE/out" ]; then
        rmdir "$HERE/out" 2>/dev/null || mv "$HERE/out" "$d.prev"
    fi
    ln -sfn "$d" "$HERE/out"
    OUT="$d"
    echo "[결과 폴더] $d"
    echo "            mem/out 이 여기를 가리킨다 — report 는 그냥 쓰면 된다"
}

# Ctrl+C 로 중간에 끊어도 뒷정리는 하고 끝낸다.
# 안 그러면 스택과 부하 프로세스가 뜬 채로 남아 다음 측정의 기준점이 오염된다.
# (여기까지 쌓인 CSV 는 그대로 남는다 — 완료된 라벨은 그냥 쓰면 된다)
on_interrupt() {
    echo
    echo "[중단] 정리하고 끝낸다. 잠시 기다려라."
    [ -n "$S3_LOAD" ] && kill "$S3_LOAD" 2>/dev/null
    load_stop 2>/dev/null
    do_reset  2>/dev/null
    exit 130
}
trap on_interrupt INT TERM

# slab 과 wifi_detector 값은 root 만 읽는다. 매번 비번을 묻지 않도록 시작할 때 한 번
# 인증해 두고, 측정이 길어서 인증이 만료되지 않게 50초마다 갱신한다.
# (스크립트 자체를 sudo 로 돌리면 gnome-terminal 이 안 떠서 아무것도 측정되지 않는다)
SUDO_KEEPALIVE=""
S3_LOAD=""
ensure_sudo() {
    if [ -n "${SUDO_USER:-}" ]; then
        echo "[경고] 이 스크립트를 sudo 로 돌리면 gnome-terminal 이 뜨지 않아"
        echo "       측정 대상이 하나도 안 잡힌다. sudo 를 빼고 다시 실행할 것."
        exit 1
    fi
    sudo -v || { echo "sudo 인증이 필요하다(slab, wifi_detector 읽기)."; exit 1; }
    ( while :; do sudo -n true 2>/dev/null; sleep 50; done ) &
    SUDO_KEEPALIVE=$!
}
stop_keepalive() { [ -n "$SUDO_KEEPALIVE" ] && kill "$SUDO_KEEPALIVE" 2>/dev/null; return 0; }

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
# 결과는 PSS_V / SWAP_V 에 넣는다. 값을 리턴하지 않는 이유:
#   vals="$(read_pss ...)" 처럼 명령 치환을 쓰면 호출마다 서브셸이 뜬다.
#   awk 를 부르는 것도 마찬가지다. 프로세스 10개를 0.1초마다 읽으려면
#   그 fork 비용 때문에 간격을 못 맞춘다 — 실제로 0.1초로 잡았는데 0.4초가 나왔다
#   (2026-09-10 측정, mem/결과분석_0910_2049.md). 그래서 bash 내장으로만 읽는다.
PSS_V=""; SWAP_V=""
read_pss() {
    local f="/proc/$1/smaps_rollup" k v
    PSS_V=""; SWAP_V=""

    # [ -r ] 로 판단하면 안 된다. smaps_rollup 은 파일 모드가 0444 라 -r 은 참인데,
    # 커널이 ptrace 권한을 따로 보므로 남의 프로세스면 실제 open 에서 EACCES 다.
    # 그래서 "열어 보고" 판단한다. exec 로 미리 여는 이유는 리다이렉션 실패 메시지가
    # 2>/dev/null 로 안 막히고 화면에 쏟아지기 때문이다(2026-09-10 실제로 겪음).
    if exec 9< "$f" 2>/dev/null; then
        while read -r k v _; do
            case "$k" in
                Pss:)     PSS_V="$v" ;;
                SwapPss:) SWAP_V="$v" ;;
            esac
        done <&9
        exec 9<&-
    else
        # wifi_detector 는 sudo 로 떠 있어서 root 만 읽는다.
        # 여기만 어쩔 수 없이 외부 명령을 쓴다(프로세스 하나뿐이라 감수한다).
        while read -r k v _; do
            case "$k" in
                Pss:)     PSS_V="$v" ;;
                SwapPss:) SWAP_V="$v" ;;
            esac
        done < <(sudo -n cat "$f" 2>/dev/null)
    fi
    [ -n "$PSS_V" ]
}

# 지금 살아 있는 대상들의 (이름, pid) 목록을 만든다.
# pgrep 은 한 번에 수십 ms 걸려서 0.1초 간격 수집 때 매번 부르면 간격이 밀린다.
# 그래서 목록을 만들어 두고 재사용한다.
NAMES=(); PIDS=()

# test.sh 는 컴포넌트를 bash -c "cd ... && ./caafs_daemon ..." 로 띄운다.
# 그래서 pgrep -f 에 셸 래퍼와 진짜 프로세스가 둘 다 걸린다 —
# 거르지 않으면 프로세스마다 값이 두 개씩 들어와 중앙값이 래퍼 값(~400kB)으로 나온다.
# (2026-09-10 측정에서 실제로 겪음. mem/결과분석_0910_2049.md)
is_wrapper() {
    local exe
    exe="$(readlink -f "/proc/$1/exe" 2>/dev/null)" \
        || exe="$(sudo -n readlink -f "/proc/$1/exe" 2>/dev/null)"
    case "$exe" in
        */bash|*/sh|*/dash|*/zsh|*/sudo|*/env) return 0 ;;   # 껍데기
        *) return 1 ;;                                        # 진짜 프로세스
    esac
}

find_targets() {
    NAMES=(); PIDS=()
    local entry name pat pid
    for entry in $TARGETS; do
        name="${entry%%:*}"
        pat="${entry#*:}"
        for pid in $(pgrep -f "$pat" 2>/dev/null); do
            is_wrapper "$pid" && continue
            NAMES+=("$name"); PIDS+=("$pid")
        done
    done
}

# 만들어 둔 목록으로 한 줄씩 CSV 에 적는다.
# 죽은 프로세스가 있으면 1(재조회 필요)을 돌려준다.
snap() {
    local csv="$1" i miss=0 out=""
    for i in "${!PIDS[@]}"; do
        if ! read_pss "${PIDS[$i]}"; then miss=1; continue; fi
        out="$out$EPOCHSECONDS,${NAMES[$i]},${PIDS[$i]},$PSS_V,${SWAP_V:-0}
"
    done
    # 한 바퀴치를 모아서 한 번에 쓴다(프로세스마다 파일을 열고 닫지 않는다).
    [ -n "$out" ] && printf '%s' "$out" >> "$csv"
    return "$miss"
}

# 대상 전체 Pss 합계 (kB). 워밍업 판정에 쓴다. wpa_cli 는 뺀다.
total_pss() {
    local sum=0 i
    find_targets
    for i in "${!PIDS[@]}"; do
        [ "${NAMES[$i]}" = "wpa_cli" ] && continue
        read_pss "${PIDS[$i]}" || continue
        sum=$(( sum + PSS_V ))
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

    # 값을 못 읽는 대상이 있으면 조용히 빠진다. 시작 전에 한 번 확인해서 알린다.
    # (2026-09-10 에 wifi_detector 가 이렇게 빠진 채로 측정됐다)
    local i bad=""
    for i in "${!PIDS[@]}"; do
        read_pss "${PIDS[$i]}" || bad="$bad ${NAMES[$i]}(${PIDS[$i]})"
    done
    [ -n "$bad" ] && echo "[경고] 값을 못 읽는 대상:$bad — 이 프로세스는 결과에서 빠진다"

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
    # 간격이 실제로 지켜졌는지 알려 준다. 크게 모자라면 그 사실을 기록해야 한다.
    local got want
    got="$(awk -F, -v p="${PIDS[0]:-0}" 'FNR>1 && $3==p' "$csv" | wc -l)"
    want="$(awk -v d="$dur" -v g="$gap" 'BEGIN{printf "%d", d/g}')"
    echo "[$label] 끝 — 프로세스당 $got 샘플 (기대 $want) → bash mem/mem.sh report $label"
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
    # /proc/slabinfo 는 root 만 읽는다. 리다이렉션은 셸이 하므로 파일 소유자는 그대로다.
    if ! sudo -n grep -E '^(fuse_inode|fuse_request)' /proc/slabinfo > "$f" 2>/dev/null; then
        echo "(못 읽었다 — sudo 가 필요하다)" > "$f"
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
    if ! read_pss "$pid"; then
        echo "[uno] pid=$pid 의 값을 못 읽었다"
        return 0
    fi
    echo "[uno] pid=$pid  Pss=$PSS_V kB" | tee -a "$OUT/uno.txt"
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
    if read_pss "$pid"; then
        echo "[기준선C] 빈 Flask 앱 Pss=$PSS_V kB" | tee -a "$OUT/baseline.txt"
        echo "          (파이썬만 띄운 값 3693 kB 를 빼면 Flask 몫이다)"
    else
        echo "[기준선C] 앱이 안 떴다 — 5099 포트가 이미 쓰이는지 확인할 것"
    fi
    kill "$pid" 2>/dev/null
    rm -f "$py"
}

# ------------------------------------------------------------ 한 회차 자동 진행

# 정책 줄이 여러 개 걸린 파일을 하나 만들어 둔다.
# 데몬이 파일을 볼 때마다 이 줄들을 파싱하면서 메모리를 잡았다 놓는다.
# 0~1시 조건이라 평소에는 안 걸린다 — 막히지 않고 파싱만 하게 하려는 것이다.
prepare_policy() {
    local data="${CAAFS_DATA_ROOT:-/tmp/fuse_root}" f v="" i
    f="$data/mem_policy_probe.txt"
    echo probe > "$f" 2>/dev/null || return 0
    for i in 1 2 3 4 5 6 7 8 9 10; do
        v="${v}r$i|0|1|X|X|X|X|X|read_only
"
    done
    if setfattr -n user.cafs.policy -v "$v" "$f" 2>/dev/null; then
        echo "[준비] 정책 10줄짜리 파일: $f"
    else
        # 조용히 넘어가면 부하 조건이 달라진 줄 모른 채 측정하게 된다.
        echo "[경고] 정책을 못 걸었다 — setfattr(attr 패키지)이 있는지 확인할 것."
        echo "       이 회차는 '정책 파싱 부하' 없이 측정된다."
    fi
}

# S2 부하 — 마운트 위에서 파일을 쓰고 읽는다. 백킹이 아니라 마운트여야
# FUSE 를 거친다.
LOAD_PIDS=""
load_start() {
    local mnt="${CAAFS_MOUNT_DIR:-/tmp/fuse_mount}"
    mkdir -p "$mnt/mem_load" 2>/dev/null
    if command -v fio >/dev/null 2>&1; then
        fio --name=caafs --directory="$mnt/mem_load" --size=64M --rw=randrw \
            --numjobs=2 --time_based --runtime=99999 --ioengine=sync \
            >/dev/null 2>&1 &
    else
        # fio 가 없으면 dd 로 대신한다. 부하 모양이 단순하지만 없는 것보다 낫다.
        ( while :; do
            dd if=/dev/zero of="$mnt/mem_load/f" bs=1M count=32 2>/dev/null
            cat "$mnt/mem_load/f" >/dev/null 2>&1
          done ) &
    fi
    LOAD_PIDS="$!"
    # 목록 조회와 파일 열기를 반복해서 정책 판정을 계속 돌게 한다.
    ( while :; do
        ls -l "$mnt" >/dev/null 2>&1
        cat "$mnt"/*.txt >/dev/null 2>&1
        sleep 0.2
      done ) &
    LOAD_PIDS="$LOAD_PIDS $!"
    echo "[부하] 시작 (fio 또는 dd + 정책 파일 반복 접근)"
}
load_stop() {
    # shellcheck disable=SC2086
    kill $LOAD_PIDS 2>/dev/null
    pkill -f 'fio --name=caafs' 2>/dev/null
    # 서브셸을 죽여도 그 안에서 돌던 dd 는 고아로 남아 계속 쓴다.
    pkill -f "dd if=/dev/zero of=.*mem_load" 2>/dev/null
    LOAD_PIDS=""
}

# 측정하려고 만든 것을 전부 지운다. 안 지우면 다음에 프로젝트를 띄웠을 때
# 마운트 안에 부하 파일과 정책 걸린 파일이 그대로 보인다.
clean_artifacts() {
    local data="${CAAFS_DATA_ROOT:-/tmp/fuse_root}"
    local mnt="${CAAFS_MOUNT_DIR:-/tmp/fuse_mount}"
    rm -rf "$mnt/mem_load" "$data/mem_load" 2>/dev/null
    rm -f  "$data/mem_policy_probe.txt" 2>/dev/null
    echo "[뒷정리] 부하 파일과 정책 프로브 삭제"
}

# 6시간 관찰. run 과 달리 스택을 띄우지 않는다 — 이미 떠 있어야 한다.
# 그냥 두고 보면 감시할 것이 안 눌리므로(정책 판정·파일 접근이 안 일어난다)
# 30초마다 마운트를 훑는 가벼운 부하를 같이 돌린다.
S3_LOAD=""
do_s3() {
    local mnt="${CAAFS_MOUNT_DIR:-/tmp/fuse_mount}"
    ensure_sudo

    find_targets
    if [ "${#PIDS[@]}" -lt 5 ]; then
        echo "[중단] 대상이 ${#PIDS[@]}개뿐이다. 스택이 안 떠 있다."
        echo "       먼저 다른 터미널에서 ./test.sh run 을 실행하고 다시 부를 것."
        exit 1
    fi
    start_new_out
    echo "[s3] 대상 ${#PIDS[@]}개 확인. 6시간 뒤에 끝난다."

    prepare_policy
    # 경부하 — 30초마다 목록 조회 + 정책 걸린 파일 열기.
    # 데몬이 6시간 내내 정책을 파싱하게 만드는 것이 목적이다.
    ( while :; do
        ls -l "$mnt" >/dev/null 2>&1
        cat "$mnt"/*.txt >/dev/null 2>&1
        sleep 30
      done ) &
    S3_LOAD=$!

    sample s3 60 21600

    kill "$S3_LOAD" 2>/dev/null; S3_LOAD=""
    clean_artifacts
    echo
    echo "[s3] 끝. 요약:  bash mem/mem.sh report s3"
    echo "     복귀 확인: 스택을 그대로 둔 채  bash mem/mem.sh s1  을 한 번 더 재고,"
    echo "                그 값이 처음 S1 값과 같으면 누수가 아니다."
}

# $1 = 반복 횟수 (기본 1)
do_run() {
    local rounds="${1:-1}" r spid
    ensure_sudo
    start_new_out

    # 앞서 띄워 둔 스택이 남아 있으면 "끈 상태" 기준점이 오염된다. 먼저 내리고 시작한다.
    if pgrep -f 'caafs_daemon|context_aggregator' >/dev/null 2>&1; then
        echo "[준비] 스택이 이미 떠 있다 — 기준점을 재기 전에 내린다"
        do_reset
    fi

    for r in $(seq 1 "$rounds"); do
        echo; echo "===================== $r / $rounds 회차 ====================="

        meminfo_once "s0_stopped"
        slab_once "mount_before_$r"
        uno_once                      # 여기서는 "없음"이 정상

        echo "[기동] ./test.sh run"
        ( cd "$ROOT" && ./test.sh run )
        sleep 20                      # 터미널 8개가 다 뜰 때까지

        # 진짜로 떴는지 여기서 막는다. test.sh 는 터미널이 안 떠도 "Started" 를 찍기 때문에
        # 이 확인이 없으면 아무것도 안 뜬 채로 45분을 측정하게 된다(2026-09-09 실제로 겪음).
        find_targets
        if [ "${#PIDS[@]}" -lt 5 ]; then
            echo
            echo "[중단] 대상 프로세스가 ${#PIDS[@]}개뿐이다. 스택이 제대로 안 떴다."
            echo "       gnome-terminal 이 안 떴을 가능성이 크다. 아래를 확인할 것:"
            echo "         - 이 스크립트를 sudo 로 돌리지 않았는가 (sudo 로 돌리면 안 뜬다)"
            echo "         - 데스크톱 세션(GUI)에서 실행했는가"
            echo "         - ./test.sh run 을 직접 돌려서 창 8개가 뜨는가"
            do_reset
            exit 1
        fi
        echo "[기동] 대상 ${#PIDS[@]}개 확인"

        uno_once                      # 이번엔 값이 나온다 = soffice 몫
        # 정책 프로브는 매 회차 다시 만든다 — 회차 끝의 뒷정리가 지우기 때문이다.
        # 1회차에만 만들면 2·3회차는 부하 조건이 달라져 비교가 성립하지 않는다.
        prepare_policy
        # 공유 메모리는 크기가 고정이라 1회만 본다.
        [ "$r" = "1" ] && shm_once

        warmup
        meminfo_once "s1_running"
        sample "s1_$r" 1 300
        slab_once "s1_end_$r"

        echo
        echo ">>> USB 를 꽂았다 빼라. 엔터를 누르거나 30초 지나면 넘어간다."
        read -t 30 -r _ || true

        load_start
        sample "s2_$r" 0.1 300 &
        spid=$!
        sleep 150
        slab_once "s2_during_$r"      # fuse_request 는 부하가 도는 중에만 보인다
        wait "$spid"
        load_stop
        slab_once "s2_end_$r"

        do_reset
        meminfo_once "after_stop"
        echo "===================== $r 회차 끝 ====================="
    done
    echo
    echo "요약: bash mem/mem.sh report s1_1   (s1_2, s2_1 ... 도 같은 식)"
    echo "측정이 다 끝났으면 스왑을 되돌릴 것: sudo swapon /swapfile"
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
    clean_artifacts
}

# ------------------------------------------------------------ 요약

# 회차 번호 없이 부르면(예: report s1) s1_1 s1_2 s1_3 을 묶어서
# "회차별 중앙값 → 중앙값 (min~max)" 로 보여 준다. 보고서에 그대로 들어갈 형태다.
do_report_multi() {
    local label="$1" files f n m meds sorted med lo hi
    files="$(ls "$OUT/${label}_"*.csv 2>/dev/null)"
    [ -n "$files" ] || { echo "그런 라벨 없다: $label"; exit 1; }

    echo "== $label — $(echo "$files" | wc -l)회 묶음 =="
    printf "%-20s %-24s %10s %s\n" "프로세스" "회차별 중앙값" "중앙값" "min~max"
    # shellcheck disable=SC2086
    for n in $(awk -F, 'FNR>1{print $2}' $files | sort -u); do
        meds=""
        for f in $files; do
            m="$(awk -F, -v t="$n" 'FNR>1 && $2==t{print $4}' "$f" | sort -n \
                 | awk '{a[NR]=$1} END{if(NR)print a[int((NR+1)/2)]}')"
            [ -n "$m" ] && meds="$meds $m"
        done
        [ -z "$meds" ] && continue
        sorted="$(printf '%s\n' $meds | sort -n)"
        med="$(echo "$sorted" | sed -n "$(( ($(echo "$sorted" | wc -l) + 1) / 2 ))p")"
        lo="$(echo "$sorted" | head -1)"
        hi="$(echo "$sorted" | tail -1)"
        printf "%-20s %-24s %10d %d~%d\n" "$n" "${meds# }" "$med" "$lo" "$hi"
    done
    echo
    echo "회차별 자세한 값: bash mem/mem.sh report ${label}_1"
}

do_report() {
    local csv="$OUT/$1.csv" n vals cnt med max smed=0 smax=0
    # 회차 번호가 없는 라벨이면 묶어서 본다.
    if [ ! -f "$csv" ]; then do_report_multi "$1"; return; fi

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
    run)      do_run "${2:-1}" ;;
    s0)       ensure_sudo; meminfo_once "s0_stopped"; slab_once "s0" ;;
    s1)       ensure_sudo; warmup; meminfo_once "s1_running"; sample s1 1 300 ;;
    s2)       ensure_sudo; sample s2 0.1 "${2:-300}" ;;
    s3)       do_s3 ;;
    uno)      uno_once ;;
    shm)      shm_once ;;
    slab)     ensure_sudo; slab_once "${2:?라벨을 적어라 (mount_before, s2_during 등)}" ;;
    mem)      meminfo_once "${2:?라벨을 적어라 (after_stop 등)}" ;;
    baseline) baseline_flask ;;
    reset)    do_reset ;;
    report)   do_report "${2:?라벨을 적어라 (s1 등)}" ;;
    *)        sed -n '2,25p' "$0" ;;
esac
