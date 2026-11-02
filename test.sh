#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MOUNT_DIR="${CAAFS_MOUNT_DIR:-/tmp/fuse_mount}"
DATA_DIR="/tmp/fuse_root"
API_PORT="${PORT:-5000}"
FRONTEND_PORT="${FRONTEND_PORT:-5173}"
RUN_MODE="${1:-check}"

WEBUI_STATE_DIR="${ROOT_DIR}/.webui_test"
WEBUI_LOG_DIR="${WEBUI_STATE_DIR}/logs"
WEBUI_PID_DIR="${WEBUI_STATE_DIR}/pids"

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

# 프로그램이 끝나도 오류를 볼 수 있게 창을 셸로 남긴다. 남는 셸의 이름을
# caafs-term-<창이름> 으로 붙여 두어 `./test.sh stop` 이 그 이름으로 창을 닫는다
# (그냥 `exec bash` 면 명령줄이 "bash" 뿐이라 이 프로젝트 창인지 구분할 수 없다).
terminal_cmd() {
    if command -v gnome-terminal >/dev/null 2>&1; then
        gnome-terminal --window --title="$1" -- bash -lc "$2; exec -a 'caafs-term-$1' bash"
    elif command -v x-terminal-emulator >/dev/null 2>&1; then
        x-terminal-emulator -T "$1" -e bash -lc "$2; exec -a 'caafs-term-$1' bash"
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
    run_step make -C detector wifi_detector bt_detector_dbus process_detector gateway_detector dev_detector
    run_step python3 -m py_compile src/backend/api_server.py src/external_app.py
    run_step make test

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

# ============================================================================
# Headless web UI check (no GUI terminals, no manual FUSE mount step).
# Starts just enough of the stack to exercise the dashboard: aggregator,
# FUSE mount, API server, frontend dev server. Detectors and external_app
# are intentionally skipped here -- they need real hardware (Wi-Fi/BT/USB)
# that a VM may not have, and the dashboard/folder-policy/priority-preview
# features being verified don't depend on them (an empty context is fine).
# ============================================================================
start_background_service() {
    local name="$1"
    shift
    log "  -> $name (log: ${WEBUI_LOG_DIR}/${name}.log)"
    setsid "$@" >"${WEBUI_LOG_DIR}/${name}.log" 2>&1 </dev/null &
    echo "$!" >"${WEBUI_PID_DIR}/${name}.pid"
}

wait_for_mount() {
    local mount_dir="$1" timeout="${2:-20}" waited=0
    while ! mountpoint -q "$mount_dir"; do
        sleep 1
        waited=$((waited + 1))
        if [ "$waited" -ge "$timeout" ]; then
            return 1
        fi
    done
    log "[OK] ${mount_dir} mounted"
}

wait_for_port() {
    local port="$1" label="$2" timeout="${3:-20}" waited=0
    while ! (exec 3<>"/dev/tcp/127.0.0.1/${port}") 2>/dev/null; do
        sleep 1
        waited=$((waited + 1))
        if [ "$waited" -ge "$timeout" ]; then
            return 1
        fi
    done
    exec 3>&- 3<&- 2>/dev/null || true
    log "[OK] ${label} responding on port ${port}"
}

run_webui() {
    need_cmd mountpoint
    need_cmd script

    if [ -d "$WEBUI_PID_DIR" ] && find "$WEBUI_PID_DIR" -name '*.pid' -print -quit 2>/dev/null | grep -q .; then
        printf 'A webui session looks like it is already running. Run `%s stop` first.\n' "$0" >&2
        exit 1
    fi

    build_all

    mkdir -p "$MOUNT_DIR"
    mkdir -p -m 0755 "$DATA_DIR"
    mkdir -p "$WEBUI_LOG_DIR" "$WEBUI_PID_DIR"

    log "[1/4] Starting context_aggregator"
    # Runs inside a pty via `script`: it uses ncurses, which needs a real
    # terminal device to initialize even when nothing is watching it live.
    setsid script -qec "${ROOT_DIR}/context_aggregator" "${WEBUI_LOG_DIR}/aggregator.log" \
        </dev/null >/dev/null 2>&1 &
    echo "$!" >"${WEBUI_PID_DIR}/aggregator.pid"
    sleep 1

    log "[2/4] Mounting caafs_daemon (FUSE) at ${MOUNT_DIR}"
    # Run as the invoking user, NOT root.
    #
    # The daemon creates the backing files under $DATA_DIR on our behalf, so
    # whoever runs it ends up owning them. As root, everything under
    # /tmp/fuse_root becomes root-owned, and api_server.py -- which runs as the
    # normal user -- can no longer set the user.cafs.policy xattr on those files
    # (a user.* xattr may only be set by the file's owner, regardless of the
    # file mode). That surfaced as every POST /api/policy returning 500.
    # See 트러블슈팅/2026-08-16_웹UI_정책저장_500.md.
    #
    # Root is not required to mount: fusermount3 is setuid. -o allow_other is
    # not root-only either -- /etc/fuse.conf carries user_allow_other, which
    # SETUP.sh:41 installs.
    #
    # 로그 위치를 CAAFS_LOG_FILE 로 못 박는다. 안 주면 데몬이 '시작한 디렉터리' 를
    # 쓰는데, libfuse 가 chdir("/") 를 하므로 그 전에 굳혀야 한다
    # (init_log_path(), fuse_passthrough.c). 경위는
    # 트러블슈팅/2026-08-18_fuse_log가_루트에_쌓인다.md
    ( cd "$ROOT_DIR" && CAAFS_LOG_FILE="${ROOT_DIR}/fuse_log.txt" \
        exec ./caafs_daemon "$MOUNT_DIR" -f -s -d -o allow_other ) \
        >"${WEBUI_LOG_DIR}/fuse.log" 2>&1 &
    echo "$!" >"${WEBUI_PID_DIR}/fuse.pid"
    if ! wait_for_mount "$MOUNT_DIR" 20; then
        log "FUSE did not mount within 20s. Check ${WEBUI_LOG_DIR}/fuse.log (already mounted, /etc/fuse.conf user_allow_other, libfuse install)."
        exit 1
    fi

    log "[3/4] Starting API server"
    (
        export PORT="$API_PORT"
        export CAAFS_FILE_ROOT="$MOUNT_DIR"
        export CAAFS_POLICY_BACKING_ROOT="$DATA_DIR"
        start_background_service "api" python3 "${ROOT_DIR}/src/backend/api_server.py"
    )
    if ! wait_for_port "$API_PORT" "API server" 20; then
        log "API server did not come up within 20s. Check ${WEBUI_LOG_DIR}/api.log."
        exit 1
    fi

    if [ -f "${ROOT_DIR}/src/frontend/package.json" ]; then
        log "[4/4] Starting frontend dev server"
        (
            cd "${ROOT_DIR}/src/frontend"
            start_background_service "frontend" npm run dev -- --port "$FRONTEND_PORT" --host 127.0.0.1
        )
        if ! wait_for_port "$FRONTEND_PORT" "Frontend" 40; then
            log "Frontend did not come up within 40s. Check ${WEBUI_LOG_DIR}/frontend.log."
            exit 1
        fi
    fi

    log ""
    log "Everything is up."
    log "  Web UI : http://127.0.0.1:${FRONTEND_PORT}"
    log "  API    : http://127.0.0.1:${API_PORT}/api/context"
    log "  Mount  : ${MOUNT_DIR}"
    log "  Logs   : ${WEBUI_LOG_DIR}/"
    log "  Unlock : sudo ./policy-manager/caafs-policy-manager open"
    log ""
    log "Stop with: $0 stop"
    log "Note: detectors and external_app are not started in this mode --"
    log "empty Wi-Fi/BT/process context is expected while checking the web UI."
}

# run 모드는 gnome-terminal 로 띄워서 PID 를 못 잡는다(터미널이 바로 반환하고
# 실제 프로세스는 gnome-terminal-server 밑에 붙는다). 그래서 이름으로 찾아 끈다.
# 패턴은 이 프로젝트 것만 잡히게 구체적으로 쓴다.
stop_by_pattern() {
    local label="$1" pattern="$2" pids

    pids="$(pgrep -f "$pattern" 2>/dev/null || true)"
    [ -z "$pids" ] && return 0

    log "Stopping $label ($(echo $pids))"
    # shellcheck disable=SC2086
    kill -TERM $pids 2>/dev/null || sudo kill -TERM $pids 2>/dev/null || true
    sleep 1

    pids="$(pgrep -f "$pattern" 2>/dev/null || true)"
    if [ -n "$pids" ]; then
        # shellcheck disable=SC2086
        kill -KILL $pids 2>/dev/null || sudo kill -KILL $pids 2>/dev/null || true
    fi
}

stop_webui() {
    local fuse_pid=""

    if [ -d "$WEBUI_PID_DIR" ]; then
        for pid_file in "$WEBUI_PID_DIR"/*.pid; do
            [ -e "$pid_file" ] || continue
            local name pid
            name="$(basename "$pid_file" .pid)"
            pid="$(cat "$pid_file")"
            if [ "$name" = "fuse" ]; then
                fuse_pid="$pid" # torn down below via unmount
                continue
            fi
            if kill -0 "$pid" 2>/dev/null; then
                log "Stopping $name (pid $pid)"
                kill -TERM -- "-$pid" 2>/dev/null || kill -TERM "$pid" 2>/dev/null || true
            fi
            rm -f "$pid_file"
        done
    fi

    if mountpoint -q "$MOUNT_DIR" 2>/dev/null; then
        log "Unmounting FUSE at ${MOUNT_DIR}"
        # We now mount as the normal user, so plain fusermount3 succeeds and no
        # password prompt appears. The sudo fallbacks stay for leftovers from an
        # older run that still mounted as root.
        fusermount3 -u "$MOUNT_DIR" 2>/dev/null \
            || fusermount -u "$MOUNT_DIR" 2>/dev/null \
            || sudo fusermount3 -u "$MOUNT_DIR" 2>/dev/null \
            || sudo umount "$MOUNT_DIR" 2>/dev/null \
            || log "Could not unmount ${MOUNT_DIR} -- check manually."
    fi

    if [ -n "$fuse_pid" ] && kill -0 "$fuse_pid" 2>/dev/null; then
        log "caafs_daemon (pid $fuse_pid) still alive after unmount attempt -- killing it directly."
        kill -TERM "$fuse_pid" 2>/dev/null || sudo kill -TERM "$fuse_pid" 2>/dev/null || true
    fi
    rm -f "${WEBUI_PID_DIR}/fuse.pid"

    # PID 파일에 안 잡히는 것들을 이름으로 쓸어담는다.
    # webui 모드는 위에서 대부분 끝나지만, run 모드(gnome-terminal)로 띄운
    # 스택은 여기서만 정리된다. 감지기와 external_app 도 여기서 잡는다.
    stop_by_pattern "context_aggregator" "context_aggregator"
    stop_by_pattern "api_server" "src/backend/api_server.py"
    stop_by_pattern "external_app" "src/external_app.py"
    stop_by_pattern "frontend" "vite.*--port ${FRONTEND_PORT}|npm run dev -- --port ${FRONTEND_PORT}"
    stop_by_pattern "detectors" "detector/(wifi|bt|process|gateway|dev)_detector|detector/bt_detector_dbus"
    stop_by_pattern "caafs_daemon" "caafs_daemon ${MOUNT_DIR}"

    # 공유 메모리·세마포어 흔적을 지운다. 수집기가 세마포어를 쥔 채 죽었으면 값 0 으로
    # 남아 다음 실행의 데몬·API 가 전부 대기 시간 초과로 떨어진다. 위에서 모두 죽인 뒤라 안전하다.
    # root 로 띄웠던 옛 흔적은 일반 사용자가 못 지우므로 경고만 한다.
    rm -f /dev/shm/caafs_context /dev/shm/sem.caafs_sema 2>/dev/null \
        || log "Could not remove /dev/shm/caafs_context or sem.caafs_sema -- remove manually (sudo)."

    # run 모드 창 중 프로그램이 이미 끝나 셸만 남은 것(fuse 는 언마운트로 먼저 끝나고,
    # frontend 는 위 패턴이 바깥 셸을 못 잡는다)을 닫는다. 대화형 bash 는 TERM 을
    # 무시하므로 HUP 을 보낸다. terminal_cmd 가 붙인 이름만 잡는다.
    if pgrep -f '^caafs-term-' >/dev/null 2>&1; then
        log "Closing leftover terminal windows ($(pgrep -f '^caafs-term-' | tr '\n' ' '))"
        pkill -HUP -f '^caafs-term-' 2>/dev/null || true
    fi

    log "Cleaned up."
}

run_all() {
    build_all

    mkdir -p "$MOUNT_DIR"
    mkdir -p -m 0755 "$DATA_DIR"
    export DISPLAY="${DISPLAY:-:0}"

    log "Launching CAAFS services in separate terminals."
    terminal_cmd "aggregator" "cd '$ROOT_DIR' && ./context_aggregator" &
    sleep 1

    # sudo 없이 띄운다 — 백업 파일을 사용자 소유로 만들어야 api_server 가 정책(xattr)을
    # 쓸 수 있다. 자세한 내용은 트러블슈팅/2026-08-16_웹UI_정책저장_500.md
    terminal_cmd "fuse" "cd '$ROOT_DIR' && CAAFS_LOG_FILE='${ROOT_DIR}/fuse_log.txt' ./caafs_daemon '$MOUNT_DIR' -f -s -d -o allow_other" &
    sleep 1

    # 파이썬 두 컴포넌트는 창에 보이면서 파일에도 쌓는다(창을 닫아도 디버깅 기록이 남게).
    # -u 가 없으면 파이프로 보낼 때 출력이 버퍼에 묶여 늦게 써진다. 실행마다 구분선을 넣고 이어 쓴다.
    mkdir -p "$WEBUI_LOG_DIR"
    for run_log in run_api.log run_external_app.log; do
        printf '\n===== %s test.sh run =====\n' "$(date '+%F %T')" >>"${WEBUI_LOG_DIR}/${run_log}"
    done

    terminal_cmd "api" "cd '$ROOT_DIR' && PORT='$API_PORT' CAAFS_FILE_ROOT='$MOUNT_DIR' CAAFS_POLICY_BACKING_ROOT='$DATA_DIR' python3 -u src/backend/api_server.py 2>&1 | tee -a '${WEBUI_LOG_DIR}/run_api.log'" &
    sleep 1

    terminal_cmd "external-app" "cd '$ROOT_DIR' && CAAFS_DATA_ROOT='$DATA_DIR' CAAFS_MOUNT_DIR='$MOUNT_DIR' CAAFS_CONTEXT_API='http://127.0.0.1:$API_PORT/api/context' python3 -u src/external_app.py 2>&1 | tee -a '${WEBUI_LOG_DIR}/run_external_app.log'" &
    sleep 1

    if [ -f src/frontend/package.json ]; then
        terminal_cmd "frontend" "cd '$ROOT_DIR/src/frontend' && npm run dev -- --host 127.0.0.1 --port '$FRONTEND_PORT'" &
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
    log "Unlock: sudo ./policy-manager/caafs-policy-manager open"
}

case "$RUN_MODE" in
    check)
        build_all
        log "All build checks completed."
        ;;
    run)
        run_all
        ;;
    webui)
        run_webui
        ;;
    stop)
        stop_webui
        ;;
    *)
        printf 'Usage: %s [check|run|webui|stop]\n' "$0" >&2
        exit 1
        ;;
esac
