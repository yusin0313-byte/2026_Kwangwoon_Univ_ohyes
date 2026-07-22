#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MOUNT_DIR="${CAAFS_MOUNT_DIR:-/tmp/fuse_mount}"
DATA_DIR="/tmp/fuse_root"
API_PORT="${PORT:-5000}"
FRONTEND_PORT="${FRONTEND_PORT:-5173}"
RUN_MODE="${1:-check}"

cd "$ROOT_DIR"

log() {
    printf '\n[%s] %s\n' "$(date '+%H:%M:%S')" "$*"
}

need_cmd() {
    if ! command -v "$1" >/dev/null 2>&1; then
        printf 'Missing required command: %s\n' "$1" >&2
        exit 1
    fi
}

run_step() {
    log "$*"
    "$@"
}

terminal_cmd() {
    if command -v gnome-terminal >/dev/null 2>&1; then
        gnome-terminal --window --title="$1" -- bash -lc "$2; exec bash"
    elif command -v x-terminal-emulator >/dev/null 2>&1; then
        x-terminal-emulator -T "$1" -e bash -lc "$2; exec bash"
    else
        printf 'No supported terminal emulator found. Install gnome-terminal or run each command manually.\n' >&2
        printf '[%s] %s\n' "$1" "$2" >&2
        exit 1
    fi
}

build_all() {
    need_cmd make
    need_cmd python3

    run_step make context_aggregator
    run_step make caafs_daemon
    run_step make -C external_module
    run_step make -C detector wifi_detector bt_detector_dbus process_detector gateway_detector dev_detector
    run_step python3 -m py_compile src/backend/api_server.py src/external_app.py

    if [ -f src/frontend/package.json ]; then
        need_cmd npm
        (
            cd src/frontend
            if [ ! -d node_modules ]; then
                run_step npm install
            fi
            run_step npm run build
        )
    fi
}

prepare_wifi_cli() {
    if ! command -v iw >/dev/null 2>&1 || ! command -v wpa_cli >/dev/null 2>&1; then
        log "Skipping Wi-Fi helper setup; iw or wpa_cli is missing."
        return
    fi

    local wifi_if
    wifi_if="$(iw dev | awk '/Interface/{print $2; exit}')"
    if [ -z "$wifi_if" ]; then
        log "Skipping Wi-Fi helper setup; no wireless interface found."
        return
    fi

    if wpa_cli status >/dev/null 2>&1; then
        log "wpa_cli is already available."
        return
    fi

    log "Starting minimal wpa_supplicant control interface for $wifi_if."
    sudo wpa_supplicant -B -i "$wifi_if" -c <(printf 'ctrl_interface=/var/run/wpa_supplicant\n') || true
}

run_all() {
    build_all

    mkdir -p "$MOUNT_DIR"
    mkdir -p -m 0755 "$DATA_DIR"
    export DISPLAY="${DISPLAY:-:0}"

    log "Launching CAAFS services in separate terminals."
    terminal_cmd "aggregator" "cd '$ROOT_DIR' && ./context_aggregator" &
    sleep 1

    terminal_cmd "fuse" "cd '$ROOT_DIR' && sudo ./caafs_daemon '$MOUNT_DIR' -f -s -d -o allow_other" &
    sleep 1

    terminal_cmd "api" "cd '$ROOT_DIR' && PORT='$API_PORT' CAAFS_FILE_ROOT='$MOUNT_DIR' python3 src/backend/api_server.py" &
    sleep 1

    terminal_cmd "external-app" "cd '$ROOT_DIR' && CAAFS_DATA_ROOT='$DATA_DIR' CAAFS_CONTEXT_API='http://127.0.0.1:$API_PORT/api/context' python3 src/external_app.py" &
    sleep 1

    if [ -f src/frontend/package.json ]; then
        terminal_cmd "frontend" "cd '$ROOT_DIR/src/frontend' && npm run dev -- --port '$FRONTEND_PORT'" &
        sleep 1
    fi

    prepare_wifi_cli
    terminal_cmd "wifi" "cd '$ROOT_DIR' && sudo ./detector/wifi_detector" &
    sleep 1

    if [ -w /sys/bus/usb/devices/usb1/power/control ]; then
        printf 'on' | sudo tee /sys/bus/usb/devices/usb1/power/control >/dev/null || true
    fi
    terminal_cmd "bt" "cd '$ROOT_DIR' && ./detector/bt_detector_dbus" &
    sleep 1

    terminal_cmd "process" "cd '$ROOT_DIR' && ./detector/process_detector" &
    sleep 1

    terminal_cmd "gateway" "cd '$ROOT_DIR' && ./detector/gateway_detector" &
    sleep 1

    terminal_cmd "device" "cd '$ROOT_DIR' && ./detector/dev_detector" &

    log "Started. API: http://127.0.0.1:${API_PORT}/api/context"
    log "Frontend: http://127.0.0.1:${FRONTEND_PORT}"
    log "FUSE mount: ${MOUNT_DIR}"
}

case "$RUN_MODE" in
    check)
        build_all
        log "All build checks completed."
        ;;
    run)
        run_all
        ;;
    *)
        printf 'Usage: %s [check|run]\n' "$0" >&2
        exit 1
        ;;
esac
