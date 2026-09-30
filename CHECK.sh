#!/usr/bin/env bash
# CHECK.sh — CAAFS 데모 직전 장치/환경 사전 점검 (읽기 전용, 시스템 상태 변경 없음)
# 위치: 프로젝트 루트
# 사용법: bash CHECK.sh          (일부 항목은 sudo 비밀번호를 물음)
#
# set -e 를 쓰지 않음: 개별 점검 실패로 중단되면 나머지 항목을 볼 수 없음.

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"

DONGLE="${CAAFS_DONGLE:-wlx90de803214ba}"
WIRED_IF="${CAAFS_WIRED_IF:-ens33}"
MOUNT_DIR="${CAAFS_MOUNT_DIR:-/tmp/fuse_mount}"

PASS=0; WARN=0; FAIL=0

ok()   { printf '  \033[32m[OK]\033[0m   %s\n' "$*"; PASS=$((PASS+1)); }
warn() { printf '  \033[33m[WARN]\033[0m %s\n' "$*"; WARN=$((WARN+1)); }
bad()  { printf '  \033[31m[FAIL]\033[0m %s\n' "$*"; FAIL=$((FAIL+1)); }
sec()  { printf '\n=== %s ===\n' "$*"; }

# ---------------------------------------------------------------------------
sec "1. 빌드 산출물"
for b in context_aggregator caafs_daemon; do
    [[ -x "$ROOT/$b" ]] && ok "$b" || bad "$b 없음 — make 필요"
done
for b in wifi_detector bt_detector_dbus process_detector gateway_detector dev_detector; do
    [[ -x "$ROOT/detector/$b" ]] && ok "detector/$b" || bad "detector/$b 없음 — make -C detector 필요"
done

# ---------------------------------------------------------------------------
sec "2. 필수 명령"
for c in make gcc pkg-config python3 npm node nmcli iw wpa_cli ip rfkill wmctrl gnome-terminal fusermount3 setfattr; do
    command -v "$c" >/dev/null && ok "$c" || bad "$c 없음"
done

sec "2a. auto_close(.pptx/.docx) 준비물"
# 이 둘은 없어도 다른 기능은 다 돈다. 그래서 FAIL 이 아니라 WARN 이다.
# 다만 없으면 .pptx/.docx 를 auto_close 할 때 wmctrl 로 닫으려다 저장 대화상자에
# 막혀 창이 안 닫힌다. import uno 가 함수 안에 있어서 에러도 안 나고 조용히 넘어간다.
command -v soffice >/dev/null \
    && ok "soffice" \
    || warn "soffice 없음 — .pptx/.docx auto_close 불가 (sudo apt install libreoffice)"
python3 -c 'import uno' 2>/dev/null \
    && ok "python3-uno" \
    || warn "python3-uno 없음 — auto_close 가 wmctrl 폴백으로 떨어진다 (sudo apt install python3-uno)"

sec "2b. pkg-config 모듈"
for m in fuse3 gio-2.0 libudev; do
    pkg-config --exists "$m" \
        && ok "$m ($(pkg-config --modversion "$m"))" \
        || bad "$m 없음"
done

sec "2c. Python 패키지"
for p in flask flask_cors posix_ipc rich InquirerPy; do
    python3 -c "import ${p/-/_}" 2>/dev/null && ok "$p" || bad "$p 미설치"
done

# ---------------------------------------------------------------------------
sec "3. FUSE"
if grep -qxF 'user_allow_other' /etc/fuse.conf 2>/dev/null; then
    ok "/etc/fuse.conf: user_allow_other"
else
    bad "/etc/fuse.conf 에 user_allow_other 없음 → -o allow_other 실패"
fi
if mountpoint -q "$MOUNT_DIR" 2>/dev/null; then
    warn "$MOUNT_DIR 이미 마운트됨 → sudo umount $MOUNT_DIR"
else
    ok "$MOUNT_DIR 미마운트"
fi

# ---------------------------------------------------------------------------
sec "4. 무선 (rfkill / NetworkManager)"
# NM state file 이 false 면 장치 등록 시마다 soft block 재적용됨.
# rfkill unblock 으로는 수 초 내 되돌아감 → nmcli radio wifi on 이 해법.
NM_STATE=/var/lib/NetworkManager/NetworkManager.state
if [[ -r "$NM_STATE" ]]; then
    if grep -q '^WirelessEnabled=true' "$NM_STATE"; then
        ok "NM state: WirelessEnabled=true"
    else
        bad "NM state: WirelessEnabled=false → 'nmcli radio wifi on' 실행 필요"
    fi
else
    warn "$NM_STATE 읽기 불가 — nmcli radio wifi 로 대체 확인"
fi
[[ "$(nmcli -t radio wifi 2>/dev/null)" == "enabled" ]] \
    && ok "nmcli radio wifi: enabled" \
    || bad "nmcli radio wifi: disabled → nmcli radio wifi on"

# 주의: rfkill -n -o 출력 컬럼 형식은 실기 미검증(util-linux 2.37 기준 지원 예상).
# 파싱 실패 시 이 블록은 조용히 건너뜀 — 위 nmcli/state 확인이 주 판정 근거.
if command -v rfkill >/dev/null; then
    while read -r _id type soft hard; do
        [[ "$soft" == "unblocked" && "$hard" == "unblocked" ]] \
            && ok "rfkill $type: unblocked" \
            || bad "rfkill $type: soft=$soft hard=$hard"
    done < <(rfkill -n -o ID,TYPE,SOFT,HARD list 2>/dev/null)
fi

# ---------------------------------------------------------------------------
sec "5. 네트워크 인터페이스"
if ip link show "$DONGLE" >/dev/null 2>&1; then
    ST=$(ip -br link show "$DONGLE" | awk '{print $2}')
    ok "WiFi 동글 $DONGLE (state $ST)"
else
    bad "$DONGLE 없음 — VMware USB passthrough 확인. 현재 무선 인터페이스:"
    iw dev 2>/dev/null | awk '/Interface/{print "         " $2}'
fi
ip link show "$WIRED_IF" >/dev/null 2>&1 \
    && ok "유선 $WIRED_IF ($(ip -br link show "$WIRED_IF" | awk '{print $2}'))" \
    || warn "$WIRED_IF 없음"

sec "5b. 기본 경로 (gateway_detector 대상)"
DEF=$(ip route show default 2>/dev/null)
if [[ -z "$DEF" ]]; then
    warn "기본 경로 없음 — WiFi 미접속 상태"
else
    echo "$DEF" | sed 's/^/         /'
    DEF_IF=$(echo "$DEF" | awk '/default/{print $5; exit}')
    [[ "$DEF_IF" == "$DONGLE" ]] \
        && ok "기본 경로 = $DONGLE (실제 AP 감지 가능)" \
        || warn "기본 경로 = $DEF_IF — 동글이 아니면 가짜 NAT GW 감지 위험"
fi

# ---------------------------------------------------------------------------
sec "6. Bluetooth"
if command -v bluetoothctl >/dev/null; then
    BT_LIST=$(timeout 5s bluetoothctl list 2>/dev/null)
    BT_RC=$?
    if [[ "$BT_RC" -eq 124 ]]; then
        warn "bluetoothctl list 시간 초과(5초) — Bluetooth 판정 건너뜀"
    else
        ADAPTERS=$(printf '%s\n' "$BT_LIST" | grep -c .)
        if [[ "$ADAPTERS" -gt 0 ]]; then
            ok "BT 어댑터 ${ADAPTERS}개"
            printf '%s\n' "$BT_LIST" | sed 's/^/         /'
        else
            bad "BT 어댑터 없음 — VMware passthrough 확인"
        fi
    fi
    systemctl is-active --quiet bluetooth \
        && ok "bluetooth.service active (org.bluez 사용 가능)" \
        || bad "bluetooth.service 비활성 → sudo systemctl start bluetooth"
else
    warn "bluetoothctl 없음 — hciconfig 로 대체 확인 필요"
fi

sec "6b. USB autosuspend (BT 동글 끊김 방지)"
PC=/sys/bus/usb/devices/usb1/power/control
if [[ -r "$PC" ]]; then
    [[ "$(cat "$PC")" == "on" ]] \
        && ok "usb1 power/control = on" \
        || warn "usb1 power/control = $(cat "$PC") → echo 'on' | sudo tee $PC"
else
    warn "$PC 읽기 불가"
fi

# ---------------------------------------------------------------------------
sec "7. IPC 잔존물 (재시작 시 bind 실패 원인)"
for s in /tmp/aggregator_sock.sock /tmp/caafs_ext_sock /tmp/caafs.sock; do
    [[ -e "$s" ]] && warn "$s 잔존 — 소유 프로세스 없으면 삭제" || ok "$s 없음"
done
[[ -e /dev/shm/caafs_context ]] \
    && warn "/dev/shm/caafs_context 잔존 (aggregator 실행 중이면 정상)" \
    || ok "/dev/shm/caafs_context 없음"
[[ -e /dev/shm/sem.caafs_sema ]] \
    && warn "/dev/shm/sem.caafs_sema 잔존 (aggregator 실행 중이면 정상)" \
    || ok "/dev/shm/sem.caafs_sema 없음"

sec "7b. 실행 중인 CAAFS 프로세스"
FOUND=0
for p in context_aggregator caafs_daemon wifi_detector bt_detector_dbus \
         process_detector gateway_detector dev_detector api_server.py; do
    if pgrep -af "$p" >/dev/null 2>&1; then
        warn "$p 실행 중 — 중복 실행 주의"; FOUND=1
    fi
done
[[ "$FOUND" -eq 0 ]] && ok "잔류 프로세스 없음"

# ---------------------------------------------------------------------------
sec "8. 포트"
for port in 5000 5173; do
    if ss -ltn 2>/dev/null | grep -q ":${port}\b"; then
        warn "포트 $port 사용 중"
    else
        ok "포트 $port 여유"
    fi
done

# ---------------------------------------------------------------------------
sec "9. Nautilus 확장"
EXT="$HOME/.local/share/nautilus-python/extensions/caafs_refresh.py"
if [[ -f "$EXT" ]]; then
    ok "확장 배치됨"
    python3 -c "import ast,sys; ast.parse(open('$EXT').read())" 2>/dev/null \
        && ok "확장 문법 정상 (TabError 없음)" \
        || bad "확장 문법 오류 — 탭/스페이스 혼용 확인"
else
    bad "$EXT 없음 → SETUP.sh 7단계 재실행"
fi
dpkg -l python3-nautilus 2>/dev/null | grep -q '^ii' \
    && ok "python3-nautilus 설치됨" \
    || bad "python3-nautilus 미설치"

# ---------------------------------------------------------------------------
sec "10. xattr user 네임스페이스 (정책 저장)"
# 정책은 user.cafs.policy 에 저장된다.
#   src/fuse_passthrough.c:384   lgetxattr(..., "user.cafs.policy", ...)
#   src/backend/api_server.py:25 XATTR_KEY = "user.cafs.policy"
# trusted.* 가 아니므로 sudo 는 불필요하다(API 서버도 sudo 없이 쓴다).
# 대신 user.* 는 tmpfs 에서 커널 6.6 미만이면 지원되지 않으므로,
# /tmp 가 아니라 실제 백업 디렉터리를 대상으로 검사해야 의미가 있다.
BACKING_DIR="${CAAFS_ROOT_DIR:-/tmp/fuse_root}"
if ! command -v setfattr >/dev/null; then
    bad "setfattr 없음 → sudo apt install attr"
else
    # 이 스크립트는 시스템 상태를 바꾸지 않는다 → 백업 디렉터리를 만들지 않고,
    # 없으면 그 상위 디렉터리에서 대신 검사한다(대리 검사임을 WARN 으로 알림).
    if [[ -d "$BACKING_DIR" ]]; then
        PROBE_DIR="$BACKING_DIR"
    else
        PROBE_DIR="$(dirname "$BACKING_DIR")"
        warn "$BACKING_DIR 아직 없음(caafs_daemon 최초 실행 시 생성) → $PROBE_DIR 로 대리 검사"
    fi

    PROBE_FS=$(stat -f -c %T "$PROBE_DIR" 2>/dev/null || echo unknown)
    XPROBE="$PROBE_DIR/.caafs_xattr_probe.$$"

    if : > "$XPROBE" 2>/dev/null; then
        if setfattr -n user.cafs.policy -v probe "$XPROBE" 2>/dev/null; then
            ok "user.cafs.policy 쓰기 가능 ($PROBE_DIR, fstype $PROBE_FS)"
            setfattr -x user.cafs.policy "$XPROBE" 2>/dev/null
        else
            bad "user.* xattr 쓰기 실패 — $PROBE_DIR (fstype $PROBE_FS) 가 user 네임스페이스 미지원"
            echo "         (tmpfs 는 커널 6.6+ 에서만 user.* 지원. 22.04 기본 커널은 5.15)"
        fi
        rm -f "$XPROBE"
    else
        bad "$PROBE_DIR 에 파일 생성 불가 — 경로/권한 확인"
    fi
fi

# ---------------------------------------------------------------------------
sec "11. DISPLAY (터미널 창 자동 배치)"
[[ -n "${DISPLAY:-}" ]] \
    && ok "DISPLAY=$DISPLAY" \
    || bad "DISPLAY 미설정 — GUI 세션에서 실행하십시오 (SSH/TTY 불가)"

# ---------------------------------------------------------------------------
printf '\n===========================================\n'
printf ' PASS %d / WARN %d / FAIL %d\n' "$PASS" "$WARN" "$FAIL"
printf '===========================================\n'
[[ "$FAIL" -gt 0 ]] && { echo "FAIL 항목 해결 후 test.sh run 실행하십시오."; exit 1; }
[[ "$WARN" -gt 0 ]] && { echo "WARN 항목 확인 권장. 진행은 가능합니다."; exit 0; }
echo "전체 정상."
exit 0

