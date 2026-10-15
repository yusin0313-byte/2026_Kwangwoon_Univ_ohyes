#!/bin/bash
# 레거시 — 현재 시연 경로가 아니다(시연은 ./test.sh run). QA/tools/legacy/ 로 옮겨졌으므로
# 아래 상대경로(./detector, cd src 등)가 맞도록 저장소 루트로 이동한 뒤 실행한다.
cd "$(dirname "$0")/../../.." || exit 1
# 사전 조건: /etc/fuse.conf 에 "user_allow_other" 줄이 있어야 함
# 없으면: sudo nano /etc/fuse.conf → "user_allow_other" 추가 후 저장
# 사전 설치: sudo apt install wmctrl   (창 배치용)
cleanup() {
    echo ""
    echo "[cleanup] 종료 처리 중..."

    # 1. FUSE 언마운트
    # 사용자 권한으로 마운트하므로 fusermount3 만으로 내려간다.
    # sudo 는 예전(root 마운트) 잔존물 대비용 폴백이다.
    fusermount3 -u "$MOUNT" 2>/dev/null || sudo umount "$MOUNT" 2>/dev/null

    # 2. 감지기·aggregator 프로세스 종료
    sudo pkill -f context_aggregator 2>/dev/null
    sudo pkill -f fuse_caafs 2>/dev/null
    sudo pkill -f wifi_detector 2>/dev/null
    sudo pkill -f bt_detector_dbus 2>/dev/null
    sudo pkill -f gateway_detector 2>/dev/null
    sudo pkill -f dev_detector 2>/dev/null

    # 3. 열린 gnome-terminal 창 종료
    for pid in "${TERM_PIDS[@]}"; do
        kill "$pid" 2>/dev/null
    done

    # 4. ens33 복구
    echo "[cleanup] ens33 복구 중..."
    sudo ip link set ens33 up
    sudo nmcli con up "Wired connection 1" 2>/dev/null

    echo "[cleanup] 완료."
}
trap 'cleanup; exit 0' INT     # Ctrl+C만 걸고, 안에서 exit
# 테스트 종료시 정리해주는 명령어였음.

# === 감지기 실행 전 세팅 ======================================================================

MOUNT="/tmp/fuse_mount"
mkdir -p $MOUNT
export DISPLAY=:0

# === 게이트웨이 데모용 동글 핫스팟 셋업 ===
DONGLE="wlx90de803214ba" #다른 기기 사용시 수정 필요

# === 무선 라디오 활성화 (첫 실행 시 rfkill 차단 대비) ===
sudo rfkill unblock all
nmcli radio wifi on
sleep 1
rfkill list | grep -q "Hard blocked: yes" && { echo "하드 차단. VMware USB 재연결 필요."; exit 1; }


read -p "WiFi SSID 입력: " WIFI_SSID
read -rsp "WiFi 비밀번호 입력: " WIFI_PASS; echo   # -s: 비번 화면에 안 보임
sudo ip link set "$DONGLE" up

nmcli dev wifi rescan ifname "$DONGLE" 2>/dev/null; sleep 3
nmcli dev wifi connect "$WIFI_SSID" password "$WIFI_PASS" ifname "$DONGLE" \
  || { echo "핫스팟 연결 실패. ens33 유지하고 중단."; exit 1; }

sudo ip link set ens33 down   # 가짜 NAT GW route 차단 (복구: sudo ip link set ens33 up)
ip route show default         # 동글만 남았는지 확인용 출력



# === 수집기 및 FUSE 실행 ================================================================================================
gnome-terminal --window --zoom=0.7 --title="aggregator" -- bash -c "make context_aggregator && ./context_aggregator; echo '[종료됨] Enter로 창 닫기'; read" &

# sudo 없이 띄운다 — root 로 띄우면 /tmp/fuse_root 의 파일이 root 소유가 되어
# 일반 사용자로 도는 api_server 가 정책(xattr)을 못 쓴다.
# 자세한 내용은 트러블슈팅/2026-08-16_웹UI_정책저장_500.md
# CAAFS_LOG_FILE 로 로그 위치를 못 박는다 — 트러블슈팅/2026-08-18_fuse_log가_루트에_쌓인다.md
gnome-terminal --window --zoom=0.7 --title="fuse"       -- bash -c "make caafs_daemon && CAAFS_LOG_FILE='$PWD/fuse_log.txt' ./caafs_daemon $MOUNT -f -s -d -o allow_other; echo '[종료됨] Enter로 창 닫기'; read" &
read -p "fuse 창이 뜨고 마운트가 올라온 뒤 Enter..."


# === 감지기 실행 ================================================================================================

# === wpa_supplicant 수동 실행 명령어들: ==
#       nmcli connect가 NM 통해 이미 띄우므로 불필요. 직접 띄우면 인터페이스 점유→GW 충돌 
# WIFI_IF=$(iw dev | awk '/Interface/{print $2}' | head -1)  # WiFi 인터페이스명 자동 탐지
# echo "ctrl_interface=/var/run/wpa_supplicant" > /tmp/wpa_caafs.conf
# sudo pkill wpa_supplicant 2>/dev/null; sleep 1 #이전에 켜둔거 있다면 종료시킴
# sudo wpa_supplicant -B -i "$WIFI_IF" -c /tmp/wpa_caafs.conf
# #sudo wpa_supplicant -B -i $WIFI_IF -c <(echo "ctrl_interface=/var/run/wpa_supplicant")  # wpa_supplicant 백그라운드 실행 (wpa_cli 동작에 필요) -> fd 63을 만드는데 sudo가 그걸 닫아서 에러가 있을거라함. 수정했음.
# ====================================

gnome-terminal --window --zoom=0.6 --title="wifi"       -- bash -c "make -C detector wifi_detector && sudo ./detector/wifi_detector; echo '[종료됨] Enter로 창 닫기'; read" &

echo 'on' | sudo tee /sys/bus/usb/devices/usb1/power/control #usb 자동 절전 해제
gnome-terminal --window --zoom=0.6 --title="bt"         -- bash -c "make -C detector bt_detector_dbus && ./detector/bt_detector_dbus; echo '[종료됨] Enter로 창 닫기'; read" &

gnome-terminal --window --zoom=0.6 --title="gateway"    -- bash -c "make -C detector gateway_detector && ./detector/gateway_detector; echo '[종료됨] Enter로 창 닫기'; read" &

gnome-terminal --window --zoom=0.6 --title="device"     -- bash -c "make -C detector dev_detector && ./detector/dev_detector; echo '[종료됨] Enter로 창 닫기'; read" &


# === 창 배치 (wmctrl) =========================================================================================
sleep 5
# 각 창 뜰 때까지 대기 (최대 10초씩)
for title in aggregator fuse wifi bt gateway device; do
    for i in $(seq 10); do
        wmctrl -l | grep -q "$title" && break
        sleep 1
    done
done

# aggregator: 좌측 세로꽉(가로 좁게), fuse: 우상, 감지기 4개: 2x2
wmctrl -r aggregator -e 0,0,0,480,880
wmctrl -r fuse       -e 0,485,0,735,290
wmctrl -r wifi       -e 0,485,290,365,290
wmctrl -r bt         -e 0,855,290,365,300
wmctrl -r gateway    -e 0,485,595,365,300
wmctrl -r device     -e 0,855,595,365,285

sleep infinity #대기
# 인터넷이 안되면 다음을 수행:
# sudo netplan apply
# sudo systemctl restart systemd-networkd
# sudo dhclient ens33
# ip addr show ens33