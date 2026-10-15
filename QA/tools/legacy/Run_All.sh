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
    sudo pkill -f caafs_daemon 2>/dev/null
    sudo pkill -f wifi_detector 2>/dev/null
    sudo pkill -f bt_detector_dbus 2>/dev/null
    sudo pkill -f gateway_detector 2>/dev/null
    sudo pkill -f dev_detector 2>/dev/null
    sudo pkill -f process_detector 2>/dev/null   # 프로세스 감지기 종료

    # backend/frontend 종료
    pkill -f api_server.py 2>/dev/null
    pkill -f vite 2>/dev/null
    pkill -f external_app.py 2>/dev/null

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

trap 'cleanup; exit 0' INT


# === 감지기 실행 전 세팅 ======================================================================

MOUNT="/tmp/fuse_mount"
TERM_PIDS=()

mkdir -p $MOUNT

export DISPLAY=:0


# === 게이트웨이 데모용 동글 핫스팟 셋업 ===
DONGLE="wlx90de803214ba" #다른 기기 사용시 수정 필요


# === 무선 라디오 활성화 (첫 실행 시 rfkill 차단 대비) ===
sudo rfkill unblock all
nmcli radio wifi on
sleep 1

rfkill list | grep -q "Hard blocked: yes" && { 
    echo "하드 차단. VMware USB 재연결 필요."; 
    exit 1; 
}


read -p "WiFi SSID 입력: " WIFI_SSID
read -rsp "WiFi 비밀번호 입력: " WIFI_PASS; echo

sudo ip link set "$DONGLE" up


nmcli dev wifi rescan ifname "$DONGLE" 2>/dev/null
sleep 3


nmcli dev wifi connect "$WIFI_SSID" password "$WIFI_PASS" ifname "$DONGLE" \
|| { 
    echo "핫스팟 연결 실패. ens33 유지하고 중단."; 
    exit 1; 
}


unset WIFI_PASS


sudo ip link set ens33 down   # 가짜 NAT GW route 차단 (복구: sudo ip link set ens33 up)

ip route show default         # 동글만 남았는지 확인용 출력



# === 수집기와 FUSE 실행 ================================================================================================


gnome-terminal --window --zoom=0.5 --title="aggregator" -- bash -c "make context_aggregator && ./context_aggregator; echo '[종료됨] Enter로 창 닫기'; read" &


# sudo 없이 띄운다 — root 로 띄우면 /tmp/fuse_root 의 파일이 root 소유가 되어
# 일반 사용자로 도는 api_server 가 정책(xattr)을 못 쓴다(POST /api/policy 가 500).
# 마운트에 root 는 필요 없다(fusermount3 이 setuid). -o allow_other 도 /etc/fuse.conf 의
# user_allow_other 로 일반 사용자가 쓸 수 있다.
# 자세한 내용은 트러블슈팅/2026-08-16_웹UI_정책저장_500.md
# CAAFS_LOG_FILE 로 로그 위치를 못 박는다 — 트러블슈팅/2026-08-18_fuse_log가_루트에_쌓인다.md
gnome-terminal --window --zoom=0.7 --title="fuse"       -- bash -c "make caafs_daemon && CAAFS_LOG_FILE='$PWD/fuse_log.txt' ./caafs_daemon $MOUNT -f -s -d -o allow_other; echo '[종료됨] Enter로 창 닫기'; read" &


# 비밀번호 입력이 없어졌지만, 마운트가 올라올 때까지는 기다려야 한다.
# 아래 external_app 이 /tmp/fuse_root 를 필요로 한다.
read -p "fuse 창이 뜨고 마운트가 올라온 뒤 Enter..."

# === External App 실행 ==================================================
# 접근 거부(deny)/읽기전용 위반 팝업 표시, auto_run 정책 자동 실행 담당.
# fuse 데몬이 백업 디렉토리(/tmp/fuse_root)를 먼저 만들어야 하므로 fuse 이후에 실행.
# external_app.py 내부에서 "../include/caafs_socket.h"를 상대경로로 읽으므로 src/ 안에서 실행해야 함.

gnome-terminal --window --zoom=0.6 --title="external" \
-- bash -c "
cd src &&
python3 external_app.py;
echo '[종료됨] Enter로 창 닫기';
read" &

# === Backend API 실행 ==================================================

gnome-terminal --window --zoom=0.6 --title="api" \
-- bash -c "
PORT=5000 \
CAAFS_FILE_ROOT=$MOUNT \
python3 src/backend/api_server.py;
echo '[종료됨] Enter로 창 닫기';
read" &

# === Frontend 실행 ==================================================

if [ -f src/frontend/package.json ]; then

gnome-terminal --window --zoom=0.6 --title="frontend" \
-- bash -c "
cd src/frontend &&
npm run dev -- --host 127.0.0.1 --port 5173;
echo '[종료됨] Enter로 창 닫기';
read" &

fi
# === wpa_supplicant 수동 실행 명령어들: ==
#       nmcli connect가 NM 통해 이미 띄우므로 불필요.
#       직접 띄우면 인터페이스 점유→GW 충돌
#
# WIFI_IF=$(iw dev | awk '/Interface/{print $2}' | head -1)
# echo "ctrl_interface=/var/run/wpa_supplicant" > /tmp/wpa_caafs.conf
# sudo pkill wpa_supplicant 2>/dev/null; sleep 1
# sudo wpa_supplicant -B -i "$WIFI_IF" -c /tmp/wpa_caafs.conf
# ====================================



# === WiFi Detector 실행 ================================================

gnome-terminal --window --zoom=0.6 --title="wifi" \
-- bash -c "
make -C detector wifi_detector &&
sudo ./detector/wifi_detector;
echo '[종료됨] Enter로 창 닫기';
read" &



# === Bluetooth Detector 실행 ============================================

# USB 자동 절전 해제
# BT 동글 연결 끊김 방지 목적

echo 'on' | sudo tee /sys/bus/usb/devices/usb1/power/control

gnome-terminal --window --zoom=0.6 --title="bt" \
-- bash -c "
make -C detector bt_detector_dbus

./detector/bt_detector_dbus

echo '[종료됨] Enter로 창 닫기'
read" &



# === Gateway Detector 실행 =============================================

gnome-terminal --window --zoom=0.6 --title="gateway" \
-- bash -c "
make -C detector gateway_detector &&
./detector/gateway_detector;
echo '[종료됨] Enter로 창 닫기';
read" &

# 수집기의 창이 작은 경우 9개 여도 2만 짤려서 출력 되는 경우가 있으나, 새 장치를 꽂거나 하면 정상 출력됨
# (해결됨) 장치 remove 시 이전 행이 화면에 남던 문제는 context_aggregator.c 에서 처리됨.
#          항목 수가 줄면 남은 행을 지운다: BT 189행, DEVICE 429-433행, WiFi/PROCESS 동일 처리.


# === Device Detector 실행 ==============================================

gnome-terminal --window --zoom=0.6 --title="device" \
-- bash -c "
make -C detector dev_detector

stdbuf -oL -eL ./detector/dev_detector

echo '[종료됨] Enter로 창 닫기'
read" &


# === Process Detector 실행 =============================================
# /proc 폴링 방식, sleep(1) 주기로 전체 프로세스 목록을 aggregator에 전송
# aggregator가 먼저 떠 있어야 sendto ENOENT 안 남 → 감지기 그룹 마지막에 배치
# sudo 없음: /proc/PID/exe readlink 권한 때문에 현재 사용자 프로세스만 수집
#            (chrome/slack 등 데스크톱 앱 대상이면 충분. root 데몬까지 보려면 sudo 추가)

gnome-terminal --window --zoom=0.6 --title="process" \
-- bash -c "
make -C detector process_detector &&
./detector/process_detector;
echo '[종료됨] Enter로 창 닫기';
read" &


# === 창 배치 (wmctrl) =========================================================================================
# 각 프로그램 창을 보기 쉽게 배치
#
# aggregator : 좌측 세로
# fuse       : 우측 상단
# detector 4개 : 2x2 배치
#
# process    : 좌측 하단 (aggregator 높이를 880 → 580으로 줄여 공간 확보)

sleep 5


# 각 창 뜰 때까지 대기
for title in aggregator fuse wifi bt gateway device process api frontend; do
    for i in $(seq 10); do
        wmctrl -l | grep -q "$title" && break
        sleep 1
    done
done



wmctrl -r aggregator -e 0,0,0,480,1000

wmctrl -r process    -e 0,0,1005,480,290

wmctrl -r fuse       -e 0,485,0,735,290

wmctrl -r wifi       -e 0,485,290,365,290

wmctrl -r bt         -e 0,855,290,365,300

wmctrl -r gateway    -e 0,485,595,365,300

wmctrl -r device     -e 0,855,595,365,285



echo ""
echo "======================================"
echo "API      : http://127.0.0.1:5000"
echo "Frontend : http://127.0.0.1:5173"
echo "Mount    : $MOUNT"
echo "Admin URL: sudo ./policy-manager/caafs-policy-manager open"
echo "======================================"

sleep 5
echo ""
echo "[FUSE 마운트 확인] ls -la $MOUNT"
ls -la "$MOUNT"

sleep infinity



# 인터넷이 안되면 다음 수행:
# sudo netplan apply
# sudo systemctl restart systemd-networkd
# sudo dhclient ens33
# ip addr show ens33
