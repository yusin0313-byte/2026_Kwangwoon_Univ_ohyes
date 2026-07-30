#!/usr/bin/env bash
# 사전 조건: /etc/fuse.conf 에 "user_allow_other" 필요
# 사전 설치: sudo apt install wmctrl

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MOUNT_DIR="${CAAFS_MOUNT_DIR:-/tmp/fuse_mount}"
API_PORT="${PORT:-5000}"
FRONTEND_PORT="${FRONTEND_PORT:-5173}"
DONGLE="${CAAFS_DONGLE:-wlx90de803214ba}"   # 기기별 수정
WIRED_IF="${CAAFS_WIRED_IF:-ens33}"
RUN_MODE="${1:-check}"

TERM_PIDS=()

cd "$ROOT_DIR"

log() { printf '\n[%s] %s\n' "$(date '+%H:%M:%S')" "$*"; }

need_cmd() {
    command -v "$1" >/dev/null 2>&1 || { printf 'Missing required command: %s\n' "$1" >&2; exit 1; }
}

run_step() { log "$*"; "$@"; }

# $1=title  $2=cmd  $3=zoom(선택, gnome-terminal만 적용)
terminal_cmd() {
    local title="$1" cmd="$2" zoom="${3:-}"
    if command -v gnome-terminal >/dev/null 2>&1; then
        if [ -n "$zoom" ]; then
            gnome-terminal --window --zoom="$zoom" --title="$title" \
                -- bash -lc "$cmd; echo '[종료됨] Enter로 창 닫기'; read"
        else
            gnome-terminal --window --title="$title" \
                -- bash -lc "$cmd; echo '[종료됨] Enter로 창 닫기'; read"
        fi
    elif command -v x-terminal-emulator >/dev/null 2>&1; then
        x-terminal-emulator -T "$title" -e bash -lc "$cmd; exec bash"
    else
        printf 'No supported terminal emulator found.\n' >&2
        printf '[%s] %s\n' "$title" "$cmd" >&2
        exit 1
    fi
}

# cleanup에서 창을 닫으려면 PID 필요 → 래핑
spawn() {
    terminal_cmd "$@" &
    TERM_PIDS+=("$!")
    sleep 1
}

# setup_gateway()가 유선을 내리므로 정리 없이 종료하면 인터넷 끊김
cleanup() {
    set +e
    echo ""
    log "[cleanup] 종료 처리 중..."

    sudo umount "$MOUNT_DIR" 2>/dev/null

    for p in context_aggregator caafs_daemon fuse_caafs wifi_detector \
             bt_detector_dbus process_detector gateway_detector dev_detector; do
        sudo pkill -f "$p" 2>/dev/null
    done
    pkill -f api_server.py 2>/dev/null
    pkill -f "vite" 2>/dev/null

    for pid in "${TERM_PIDS[@]:-}"; do
        kill "$pid" 2>/dev/null
    done

    log "[cleanup] ${WIRED_IF} 복구 중..."
    sudo ip link set "$WIRED_IF" up 2>/dev/null
    sudo nmcli con up "Wired connection 1" 2>/dev/null

    log "[cleanup] 완료."
}

build_all() {
    need_cmd make
    need_cmd python3

    run_step make context_aggregator
    run_step make caafs_daemon
    run_step make -C detector wifi_detector bt_detector_dbus process_detector \
                              gateway_detector dev_detector
    run_step python3 -m py_compile src/backend/api_server.py

    if [ -f src/frontend/package.json ]; then
        need_cmd npm
        (
            cd src/frontend
            [ -d node_modules ] || run_step npm install
            run_step npm run build
        )
    fi
}

# ===========================================================================
#  1) 동글 up
#  2) nmcli 로 WiFi 접속 (NM이 wpa_supplicant도 함께 띄움)
#     → wpa_supplicant 수동 실행 금지. 직접 띄우면 인터페이스 점유로 GW 충돌
#  3) 유선 down → 가짜 NAT GW 기본 경로 차단.
#     기본 경로에 동글만 남아야 gateway_detector가 실제 AP를 봄
# ===========================================================================
setup_gateway() {
    read -rp "WiFi SSID 입력: " WIFI_SSID
    read -rsp "WiFi 비밀번호 입력: " WIFI_PASS; echo

    nmcli dev wifi connect "$WIFI_SSID" password "$WIFI_PASS" ifname "$DONGLE"
    unset WIFI_PASS                         # 자식 프로세스 환경에 비번 잔류 방지

    sudo ip link set "$WIRED_IF" down
    log "현재 기본 경로:"
    ip route show default
}

# 해상도 1227x919 기준. api/frontend/process 창은 배치 제외
arrange_windows() {
    command -v wmctrl >/dev/null 2>&1 || { log "wmctrl 없음 - 배치 생략"; return; }
    sleep 5
    for title in aggregator fuse wifi bt gateway device; do
        for _ in $(seq 10); do
            wmctrl -l | grep -q "$title" && break
            sleep 1
        done
    done
    wmctrl -r aggregator -e 0,0,0,480,880
    wmctrl -r fuse       -e 0,485,0,735,290
    wmctrl -r wifi       -e 0,485,290,365,290
    wmctrl -r bt         -e 0,855,290,365,300
    wmctrl -r gateway    -e 0,485,595,365,300
    wmctrl -r device     -e 0,855,595,365,285
}

run_all() {
    build_all

    mkdir -p "$MOUNT_DIR"
    export DISPLAY="${DISPLAY:-:0}"

    setup_gateway

    log "Launching CAAFS services in separate terminals."
    spawn "aggregator" "cd '$ROOT_DIR' && ./context_aggregator" 0.7

    spawn "fuse" "cd '$ROOT_DIR' && sudo ./caafs_daemon '$MOUNT_DIR' -f -s -d -o allow_other" 0.7
    read -rp "fuse 비밀번호 입력 완료 후 Enter..."

    spawn "api" "cd '$ROOT_DIR' && PORT='$API_PORT' CAAFS_FILE_ROOT='$MOUNT_DIR' python3 src/backend/api_server.py"

    if [ -f src/frontend/package.json ]; then
        spawn "frontend" "cd '$ROOT_DIR/src/frontend' && npm run dev -- --port '$FRONTEND_PORT'"
    fi

    spawn "wifi" "cd '$ROOT_DIR' && sudo ./detector/wifi_detector" 0.6

    # USB autosuspend 해제 (BT 동글 끊김 방지)
    if [ -w /sys/bus/usb/devices/usb1/power/control ]; then
        printf 'on' | sudo tee /sys/bus/usb/devices/usb1/power/control >/dev/null || true
    fi
    spawn "bt" "cd '$ROOT_DIR' && ./detector/bt_detector_dbus" 0.6

    spawn "process" "cd '$ROOT_DIR' && ./detector/process_detector" 0.6
    spawn "gateway" "cd '$ROOT_DIR' && ./detector/gateway_detector" 0.6
    spawn "device"  "cd '$ROOT_DIR' && ./detector/dev_detector" 0.6

    arrange_windows

    log "Started. API: http://127.0.0.1:${API_PORT}/api/context"
    log "Frontend: http://127.0.0.1:${FRONTEND_PORT}"
    log "FUSE mount: ${MOUNT_DIR}"
    log "Ctrl+C 로 전체 종료 및 복구."
    sleep infinity
}

case "$RUN_MODE" in
    check)
        build_all
        log "All build checks completed."
        ;;
    run)
        set +e
        trap 'cleanup; exit 0' INT
        run_all
        ;;
    *)
        printf 'Usage: %s [check|run]\n' "$0" >&2
        exit 1
        ;;
esac

# 인터넷 복구 안 되면:
#   sudo netplan apply
#   sudo systemctl restart systemd-networkd
#   sudo dhclient ens33
#   ip addr show ens33