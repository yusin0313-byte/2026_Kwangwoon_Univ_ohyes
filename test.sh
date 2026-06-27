#!/bin/bash
# 사전 조건: /etc/fuse.conf 에 "user_allow_other" 줄이 있어야 함
# 없으면: sudo nano /etc/fuse.conf → "user_allow_other" 추가 후 저장
# sulchi.sh 의 내용 설치 필요
MOUNT="/tmp/fuse_mount"
mkdir -p $MOUNT
export DISPLAY=:0

gnome-terminal --window --title="aggregator" -- bash -c "make context_aggregator && ./context_aggregator; exec bash" &
gnome-terminal --window --title="helper"     -- bash -c "make -C external_module && ./external_module/ext_helper; exec bash" &
gnome-terminal --window --title="fuse"       -- bash -c "make fuse_caafs && sudo ./fuse_caafs $MOUNT -f -s -d -o allow_other; exec bash" &

read -p "fuse 비밀번호 입력 완료 후 Enter..."

WIFI_IF=$(iw dev | awk '/Interface/{print $2}' | head -1)  # WiFi 인터페이스명 자동 탐지
echo "ctrl_interface=/var/run/wpa_supplicant" > /tmp/wpa_caafs.conf
sudo pkill wpa_supplicant 2>/dev/null; sleep 1
sudo wpa_supplicant -B -i "$WIFI_IF" -c /tmp/wpa_caafs.conf
#sudo wpa_supplicant -B -i $WIFI_IF -c <(echo "ctrl_interface=/var/run/wpa_supplicant")  # wpa_supplicant 백그라운드 실행 (wpa_cli 동작에 필요) -> fd 63을 만드는데 sudo가 그걸 닫아서 에러가 있을거라함. 수정했음.
gnome-terminal --window --title="wifi"       -- bash -c "make -C detector wifi_detector && sudo ./detector/wifi_detector; exec bash" &

echo 'on' | sudo tee /sys/bus/usb/devices/usb1/power/control
gnome-terminal --window --title="bt"         -- bash -c "make -C detector bt_detector_dbus && ./detector/bt_detector_dbus; exec bash" &
