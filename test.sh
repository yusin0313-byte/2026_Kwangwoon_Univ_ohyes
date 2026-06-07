#!/bin/bash
# 사전 조건: /etc/fuse.conf 에 "user_allow_other" 줄이 있어야 함
# 없으면: sudo nano /etc/fuse.conf → "user_allow_other" 추가 후 저장
MOUNT="/tmp/fuse_mount"
mkdir -p $MOUNT
export DISPLAY=:0

gnome-terminal --window --title="aggregator" -- bash -c "make context_aggregator && ./context_aggregator; exec bash" &
gnome-terminal --window --title="helper"     -- bash -c "make -C external_module && ./external_module/ext_helper; exec bash" &
gnome-terminal --window --title="fuse"       -- bash -c "make fuse_caafs && sudo ./fuse_caafs $MOUNT -f -s -d -o allow_other; exec bash" &

read -p "fuse 비밀번호 입력 완료 후 Enter..."

WIFI_IF=$(iw dev | awk '/Interface/{print $2}' | head -1)  # WiFi 인터페이스명 자동 탐지
sudo wpa_supplicant -B -i $WIFI_IF -c <(echo "ctrl_interface=/var/run/wpa_supplicant")  # wpa_supplicant 백그라운드 실행 (wpa_cli 동작에 필요)
gnome-terminal --window --title="wifi"       -- bash -c "make -C detector wifi_detector && sudo ./detector/wifi_detector; exec bash" &
echo 'on' | sudo tee /sys/bus/usb/devices/usb1/power/control
gnome-terminal --window --title="bt"         -- bash -c "make -C detector bt_detector_dbus && ./detector/bt_detector_dbus; exec bash" &
