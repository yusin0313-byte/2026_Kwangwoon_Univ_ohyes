#!/usr/bin/env bash
# SETUP.sh — 신규 Ubuntu 22.04(jammy)에서 1회 실행하는 사전 환경 세팅 스크립트
# 위치: 프로젝트 루트
# 사용법: bash SETUP.sh   (어느 디렉터리에서 호출해도 무관)
set -euo pipefail

[[ $EUID -eq 0 ]] && { echo "sudo 없이 일반 사용자로 실행하십시오"; exit 1; }

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"

for f in Makefile detector/Makefile requirements.txt src/frontend/package.json; do
  [[ -e "$ROOT/$f" ]] || { echo "[FAIL] $f 없음 — 프로젝트 루트에 SETUP.sh 를 두십시오"; exit 1; }
done

echo "== 1/7 부트스트랩 =="
sudo apt update
sudo apt install -y curl python3-pip git ca-certificates

echo "== 2/7 시스템 패키지 =="
# python3-nautilus 는 universe 섹션 → 최소 설치본 대비
sudo add-apt-repository -y universe
sudo apt update
# python3-uno: .pptx/.docx 를 auto_close 할 때 LibreOffice 를 UNO 로 조종해 저장 후 닫는다.
#              없으면 wmctrl 로 닫으려다 저장 대화상자에 막혀 창이 안 닫힌다.
# fio        : mem/ 의 메모리 측정에서 파일 I/O 부하를 만든다(없으면 dd 로 대체됨).
sudo apt install -y build-essential pkg-config libglib2.0-dev libfuse3-dev \
  fuse3 libudev-dev libncurses-dev wpasupplicant iw network-manager wmctrl \
  gnome-terminal python3-tk python3-nautilus attr python3-uno fio

# LibreOffice 본체(soffice)는 우분투 데스크톱에 기본으로 있지만, 최소 설치본에는 없다.
# auto_close 가 UNO 로 붙을 대상이므로 없으면 알려만 준다(수백 MB 라 자동 설치는 안 한다).
command -v soffice >/dev/null 2>&1 \
  || echo "[WARN] soffice 없음 — .pptx/.docx auto_close 를 쓰려면 libreoffice 설치 필요"

echo "== 3/7 Node.js 22 =="
# Vite 6 요구: Node 18 / 20 / 22+
NODE_MAJOR=0
command -v node >/dev/null && NODE_MAJOR=$(node -v | sed 's/^v\([0-9]*\).*/\1/')
if [[ "$NODE_MAJOR" -lt 18 ]]; then
  sudo apt remove -y nodejs nodejs-doc libnode72 2>/dev/null || true
  sudo apt autoremove -y
  curl -fsSL https://deb.nodesource.com/setup_22.x | sudo -E bash -
  sudo apt install -y nodejs
fi
node -v

echo "== 4/7 fuse.conf =="
grep -qxF 'user_allow_other' /etc/fuse.conf 2>/dev/null \
  || echo 'user_allow_other' | sudo tee -a /etc/fuse.conf

echo "== 5/7 Python 패키지 =="
pip3 install --user -r "$ROOT/requirements.txt"
[[ -e "$ROOT/src/requirements.txt" ]] \
  && pip3 install --user -r "$ROOT/src/requirements.txt"
# root 승인 CLI는 저장소에서 직접 실행하므로 실행 비트를 보장한다.
chmod 0755 "$ROOT/policy-manager/caafs-policy-manager"

echo "== 6/7 프론트엔드 =="
( cd "$ROOT/src/frontend" && npm install )

echo "== 7/7 Nautilus 확장 =="
EXT_DIR="$HOME/.local/share/nautilus-python/extensions"
mkdir -p "$EXT_DIR"
# 경로를 고정한다 — find 로 찾으면 Claude/ 백업 사본 같은 엉뚱한 사본을 집을 수 있다
SRC_REFRESH="$ROOT/src/caafs_refresh.py"
[[ -f "$SRC_REFRESH" ]] || SRC_REFRESH=""
if [[ -n "$SRC_REFRESH" ]]; then
  cp "$SRC_REFRESH" "$EXT_DIR/"
  echo "배치 완료: $EXT_DIR/caafs_refresh.py"
else
  echo "[WARN] caafs_refresh.py 못 찾음 — 수동 배치 필요"
fi

echo
echo "== 빌드 =="
# 루트 make 기본 타깃 = context_aggregator + caafs_daemon
make -C "$ROOT" && make -C "$ROOT/detector"

cat <<'EOF'

[완료] 다음 단계:
  bash CHECK.sh     # 장치/환경 사전 점검

[수동 확인 항목]
  1. nautilus -q          # 확장 로드 (GUI 세션에서만 유효)
  2. nmcli radio wifi on  # rfkill unblock 아님
  3. VMware USB 동글 passthrough 확인 (WiFi/BT)
  4. ip link              # 동글 인터페이스명 확인 (CAAFS_DONGLE 기본값과 일치?)
EOF


###############################################################################
# 한계점 / 스크립트가 처리하지 못하는 것
###############################################################################
#
# [A] 스크립트로 자동화 불가능한 항목 (구조적 한계)
#
#  A-1. 프로젝트 소스 확보
#       SETUP.sh 가 프로젝트 루트에 있다는 전제. 소스 자체를 가져오지 않음.
#       repo URL 확보 시 1단계 앞에 git clone 추가 가능.
#
#  A-2. VMware USB passthrough (WiFi 동글, BT 동글)
#       호스트 측 VM 설정 영역. 게스트 셸에서 제어 불가. 100% 수동.
#       passthrough 미설정 시 wifi_detector / bt_detector_dbus 전부 무동작.
#
#  A-3. Nautilus 확장의 실제 로드
#       파일 배치(7단계)까지만 자동화. `nautilus -q`는 GUI 세션 안에서만 유효하며
#       SSH/TTY에서 실행하면 무의미. 데스크톱 환경에서 수동 재시작 필요.
#
#  A-4. 동글 인터페이스명
#       wlx90de803214ba 는 MAC 파생 이름. 동글 교체 시 변경됨.
#       실행 스크립트의 CAAFS_DONGLE 기본값을 매번 확인할 것.
#
# [B] 검증 완료 사항 (근거 명시)
#
#  B-1. python3-nautilus — jammy 1.2.3-3.1build1, universe 섹션으로 확정.
#       nautilus-python 은 소스 패키지명이므로 apt install 대상 아님(폴백 불필요).
#       Depends: gir1.2-nautilus-3.0 / python3-gi / libgtk-3-0 → 별도 명시 불필요.
#       GTK3 기반 → caafs_refresh.py 의 require_version('Nautilus','3.0') 유효.
#       noble(24.04)은 4.0 → 이관 시 확장 코드 수정 필요.
#       [출처: packages.ubuntu.com/jammy/python/python3-nautilus]
#
#  B-2. Node 최소 버전 — Vite 6 은 Node 18/20/22+ 지원. NODE_MAJOR<18 판정 정확.
#       Vite 7 로 올리면 Node 20.19+/22.12+ 필요 → 조건 재검토.
#       [출처: vite.dev/blog/announcing-vite6, vite.dev/guide/migration]
#
#  B-3. python3-tk — src/external_app.py:5 `import tkinter as tk` 확인. 필수.
#
#  B-4. fuse3 — jammy main 섹션, 데스크톱 메타패키지 의존(기본 설치됨).
#       명시해도 무해하며 서버/최소 설치본 대비용으로 유지.
#       rfkill 바이너리는 util-linux 포함 → 별도 패키지 불필요. 또한
#       rfkill unblock 은 NM state file 이 재적용하므로 해법이 아님(C-4 참조).
#
#  B-5. Python 의존성 — 루트 requirements.txt 에 백엔드(flask, flask-cors,
#       posix-ipc)와 CLI(rich, inquirerpy) 몫이 모두 핀 버전으로 포함됨. 확인 완료.
#       src/requirements.txt 는 현재 저장소에 없음. 45행의 [[ -e ]] 가드로 건너뛴다.
#       [출처: requirements.txt, Doc/claude/의존성_패키지_목록.md 2절]
#
#  B-6. make 기본 타깃이 context_aggregator / caafs_daemon 둘 다 생성.
#       타깃 명시 불필요. [출처: Makefile:30 `all: $(TARGET_CTX) $(TARGET_FUSE)`]
#
#  B-7. attr — setfattr / getfattr 제공. 정책은 user.* 네임스페이스의
#       user.cafs.policy 에 저장·확인한다(trusted.* 아님 → sudo 불필요).
#       [출처: src/fuse_passthrough.c:384, src/backend/api_server.py:25]
#       기본 설치에 없어 명시적으로 추가.
#       주의: user.* 는 tmpfs 에서 커널 6.6+ 부터만 지원된다. 백업 경로
#       /tmp/fuse_root 가 tmpfs 위에 있으면 22.04 기본 커널(5.15)에서 실패한다.
#       CHECK.sh 10절이 실제 백업 디렉터리에서 이를 점검한다.
#
# [C] 미검증 / 실행 시 주의
#
#  C-1. libfuse 버전 가정
#       apt libfuse3-dev(3.10.5) 사용 전제. Makefile PKG_MODULES := gio-2.0 fuse3.
#       FUSE 버전에 따라 PKG_MODULES 를 fuse↔fuse3 로 조정해야 할 수 있음.
#       libfuse 3.16.2 소스 빌드를 원하면 meson, ninja-build 추가 필요 — 이 스크립트는
#       소스 빌드 경로를 다루지 않음. 둘 중 하나만 선택할 것.
#
#  C-2. set -e + sudo → 중간 실패 시 즉시 중단. 단계 번호(N/7)로 중단 지점 식별.
#
#  C-3. pip3 install --user 사용 (시스템 Python 오염 회피).
#       ~/.local/bin 이 PATH에 없으면 CLI 실행 시 경로 지정 필요:
#         export PATH="$HOME/.local/bin:$PATH"
#       주의: api_server.py 를 sudo 로 실행하면 --user 패키지가 안 보임.
#       현재 실행 스크립트는 sudo 없이 띄우므로 문제 없음.
#
#  C-4. 재부팅 시 초기화되어 스크립트에 넣지 않은 항목:
#       - BT USB autosuspend 해제:
#           echo 'on' | sudo tee /sys/bus/usb/devices/usb1/power/control
#       - 무선 활성화:
#           nmcli radio wifi on
#         (NetworkManager.state 의 WirelessEnabled=false 가 원인일 때
#          rfkill unblock 은 NM 이 수 초 내 되돌림. nmcli 만 영구 반영)
#       → 데모 직전 실행 스크립트 쪽에서 처리할 것. CHECK.sh 가 상태를 점검함.
#
#  C-5. 3·6단계는 인터넷 필수(NodeSource curl, npm install).
#       실행 스크립트가 유선(ens33)을 down 한 상태에서 이 스크립트를 돌리면 실패.
#       세팅 → 실행 순서 준수.
#
#  C-6. WiFi detector + Gateway detector 동글 충돌은 환경 세팅과 무관한
#       코드 레벨 미해결 항목. 이 스크립트가 해결하지 않음.
#
#  C-7. 소켓 파일 잔존(/tmp/aggregator_sock.sock, /tmp/caafs_ext_sock,
#       /tmp/caafs.sock) 정리는 실행 스크립트 책임. CHECK.sh 가 잔존을 경고함.
###############################################################################
