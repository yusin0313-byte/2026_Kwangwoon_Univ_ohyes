#!/bin/bash
# 사전 조건: /etc/fuse.conf 에 "user_allow_other" 줄이 있어야 함
# 없으면: sudo nano /etc/fuse.conf → "user_allow_other" 추가 후 저장
# sulchi.sh 의 내용 설치 필요
MOUNT="/tmp/fuse_mount"
mkdir -p $MOUNT
export DISPLAY=:0

# === 게이트웨이 데모용 동글 핫스팟 셋업 ===
DONGLE="wlx90de803214ba" #다른 기기 사용시 수정 필요
read -p "WiFi SSID 입력: " HOTSPOT_SSID
read -rsp "WiFi 비밀번호 입력: " HOTSPOT_PASS; echo   # -s: 비번 화면에 안 보임
sudo ip link set "$DONGLE" up
nmcli dev wifi connect "$HOTSPOT_SSID" password "$HOTSPOT_PASS" ifname "$DONGLE"
sudo ip link set ens33 down   # 가짜 NAT GW route 차단 (복구: sudo ip link set ens33 up)
ip route show default         # 동글만 남았는지 확인용 출력

gnome-terminal --window --geometry=120x50 --title="aggregator" -- bash -c "make context_aggregator && ./context_aggregator; exec bash" &

# gnome-terminal --window --title="helper"     -- bash -c "make -C external_module && ./external_module/ext_helper; exec bash" &

gnome-terminal --window --title="fuse"       -- bash -c "make fuse_caafs && sudo ./fuse_caafs $MOUNT -f -s -d -o allow_other; exec bash" &
read -p "fuse 비밀번호 입력 완료 후 Enter..."


# === wpa_supplicant 수동 실행: nmcli connect가 NM 통해 이미 띄우므로 불필요. 직접 띄우면 인터페이스 점유→GW 충돌 ===
# WIFI_IF=$(iw dev | awk '/Interface/{print $2}' | head -1)  # WiFi 인터페이스명 자동 탐지
# echo "ctrl_interface=/var/run/wpa_supplicant" > /tmp/wpa_caafs.conf
# sudo pkill wpa_supplicant 2>/dev/null; sleep 1 #이전에 켜둔거 있다면 종료시킴
# sudo wpa_supplicant -B -i "$WIFI_IF" -c /tmp/wpa_caafs.conf
# #sudo wpa_supplicant -B -i $WIFI_IF -c <(echo "ctrl_interface=/var/run/wpa_supplicant")  # wpa_supplicant 백그라운드 실행 (wpa_cli 동작에 필요) -> fd 63을 만드는데 sudo가 그걸 닫아서 에러가 있을거라함. 수정했음.
# ===================================================================================================================
gnome-terminal --window --title="wifi"       -- bash -c "make -C detector wifi_detector && sudo ./detector/wifi_detector; exec bash" &

echo 'on' | sudo tee /sys/bus/usb/devices/usb1/power/control
gnome-terminal --window --title="bt"         -- bash -c "make -C detector bt_detector_dbus && ./detector/bt_detector_dbus; exec bash" &

gnome-terminal --window --title="gateway"    -- bash -c "make -C detector gateway_detector && ./detector/gateway_detector; exec bash" &

gnome-terminal --window --title="device"     -- bash -c "make -C detector dev_detector && ./detector/dev_detector; exec bash" &


# 인터넷이 안되면 다음을 수행:
# sudo netplan apply
# sudo systemctl restart systemd-networkd
# sudo dhclient ens33
# ip addr show ens33