#!/usr/bin/env bash
#
# fake_wpa_cli.sh — WiFi 스캔 실패를 스위치처럼 켜고 끄는 도구
#
# 무엇을 위한 것인가
#     wifi_detector 는 스캔이 실패해도 죽지 않고 다음 주기에 재시도한다
#     (2026-09-20 변경, detector/wifi_detector.c:487). 그 동작을 확인하려면
#     "스캔이 실패하는 상황" 을 사람이 만들 수 있어야 하는데, 동글을 뽑았다
#     꽂는 방식은 재현이 안 되고 되돌리기도 번거롭다.
#
# 어떻게 가로채나
#     wifi_detector 는 wpa_cli 를 절대경로가 아니라 **이름으로** 부른다
#     (`system("wpa_cli scan ...")`, `popen("wpa_cli scan_results")`).
#     그래서 PATH 앞쪽에 같은 이름의 스텁을 놓으면 그 스텁이 대신 불린다.
#     감지기 소스는 한 줄도 건드리지 않는다.
#
#         PATH=/tmp/caafs_fakebin:$PATH
#                      │
#                      └─ wpa_cli (스텁) ─┬─ 모드 파일 있음 → 실패 흉내
#                                          └─ 없음          → 진짜 wpa_cli 에 위임
#
# 어떤 실패를 만드나 (둘은 결과가 다르다 — 그게 핵심이다)
#     fail    출력을 한 줄도 안 낸다.
#             → scan_wifi() 의 첫 fgets 가 NULL → **-1 반환**
#             → 감지기가 이벤트를 안 보냄 → wifi_updated_at 이 멈춤
#             → 90초 뒤 WiFi 조건 정책이 CONTEXT_TIMEOUT 으로 차단 (의도된 동작)
#
#     empty   헤더 두 줄만 내고 AP 는 0개.
#             → scan_wifi() 는 **성공(0개)** 으로 본다. -1 이 아니다
#             → 이벤트를 계속 보내므로 wifi_updated_at 이 갱신된다
#             → **"주변에 AP 가 하나도 없다" 는 문맥이 신선한 것으로 흐른다.**
#             wpa_supplicant 가 죽었을 때 wpa_cli 가 오류 메시지를 stdout 으로
#             찍으면 실제로 이 모양이 된다. 재시도 로직으로는 못 막는 구멍이라
#             따로 확인하려고 모드를 나눠 두었다.
#
# 사용 순서
#     bash QA/tools/fake_wpa_cli.sh install     # 스텁 설치 (한 번)
#     bash QA/tools/fake_wpa_cli.sh cmd         # 감지기 실행 명령을 받아서 직접 실행
#     bash QA/tools/fake_wpa_cli.sh fail        # 실패 시작 → 화면 1행 카운터 확인
#     bash QA/tools/fake_wpa_cli.sh ok          # 복구 → 카운터가 지워지는지 확인
#     bash QA/tools/fake_wpa_cli.sh uninstall   # 정리
#
# 주의
#     이 도구는 감지기를 직접 띄우지 않는다. sudo 가 필요하고 curses TUI 라
#     대화형이기 때문이다. `cmd` 가 출력하는 줄을 사람이 복사해서 실행한다.
#
set -u

# 스텁을 놓을 자리. PATH 앞에 끼워 넣을 디렉터리 하나.
FAKE_BIN_DIR="/tmp/caafs_fakebin"
FAKE_WPA_CLI="${FAKE_BIN_DIR}/wpa_cli"

# 스텁이 매번 읽는 모드 파일. 내용은 "fail" 또는 "empty".
# 파일이 없으면 스텁은 진짜 wpa_cli 에 그대로 넘긴다.
MODE_FILE="/tmp/caafs_wpa_mode"

# install 시점에 찾아낸 진짜 wpa_cli 경로를 적어 두는 곳.
# 스텁이 자기 자신을 다시 부르는 무한 재귀를 막으려면 절대경로가 필요하다.
REAL_PATH_FILE="${FAKE_BIN_DIR}/.real_wpa_cli"

# ── 진짜 wpa_cli 찾기 ────────────────────────────────────────────────
#
# command -v 를 그냥 쓰면 안 된다 — 이미 스텁이 설치된 상태에서 부르면
# 스텁 자신을 찾아낸다. 그래서 PATH 에서 FAKE_BIN_DIR 를 뺀 뒤에 찾고,
# 그래도 못 찾으면 흔한 자리를 직접 뒤진다(sbin 은 일반 사용자 PATH 에
# 없는 배포판도 있다).
find_real_wpa_cli() {
    local clean_path
    clean_path=$(echo "$PATH" | tr ':' '\n' | grep -v "^${FAKE_BIN_DIR}$" | paste -sd:)

    local found
    found=$(PATH="$clean_path" command -v wpa_cli 2>/dev/null)

    if [ -n "$found" ] && [ "$found" != "$FAKE_WPA_CLI" ]; then
        echo "$found"
        return 0
    fi

    local candidate
    for candidate in /sbin/wpa_cli /usr/sbin/wpa_cli /usr/bin/wpa_cli /bin/wpa_cli; do
        if [ -x "$candidate" ]; then
            echo "$candidate"
            return 0
        fi
    done

    return 1
}

# ── install ──────────────────────────────────────────────────────────
cmd_install() {
    local real
    if ! real=$(find_real_wpa_cli); then
        echo "[FAIL] 진짜 wpa_cli 를 못 찾았다. wpasupplicant 가 설치돼 있는지 확인할 것." >&2
        echo "       (설치돼 있는데도 못 찾으면 REAL_PATH_FILE 에 경로를 직접 적어도 된다)" >&2
        return 1
    fi

    mkdir -p "$FAKE_BIN_DIR"
    echo "$real" > "$REAL_PATH_FILE"

    # 스텁 본체.
    #
    # 주의 둘:
    #   - 진짜 경로를 **절대경로로** exec 한다. 이름으로 부르면 PATH 앞의
    #     자기 자신을 다시 불러 무한 재귀가 된다.
    #   - 모드 파일은 실행할 때마다 읽는다. 스텁을 다시 설치하지 않고
    #     fail/ok 를 왔다 갔다 할 수 있어야 하기 때문이다.
    #     감지기는 sudo 로 도는데 모드 파일은 일반 사용자가 만들므로,
    #     읽기만 하는 이 구조라야 권한 문제가 안 생긴다.
    cat > "$FAKE_WPA_CLI" <<'STUB'
#!/bin/sh
#
# CAAFS QA 용 wpa_cli 스텁 — QA/tools/fake_wpa_cli.sh 가 만든다.
# 손으로 고치지 말고 install 로 다시 만들 것.

MODE_FILE="/tmp/caafs_wpa_mode"
REAL_PATH_FILE="/tmp/caafs_fakebin/.real_wpa_cli"

MODE=""
[ -f "$MODE_FILE" ] && MODE=$(cat "$MODE_FILE" 2>/dev/null)

case "$MODE" in
fail)
    # 아무것도 출력하지 않고 실패로 끝낸다.
    # scan_wifi() 의 첫 fgets 가 NULL 이 되어 -1 로 빠진다.
    exit 1
    ;;
empty)
    # scan_results 일 때만 헤더 두 줄을 낸다. AP 는 0개.
    # scan_wifi() 는 이것을 "성공, 0개" 로 읽는다 — -1 이 아니다.
    #
    # `wpa_cli status`(get_connected_wifi, wifi_detector.c:182) 도 이 모드에서는
    # 빈 출력이 된다 — "연결된 WiFi 도 없다" 가 되어 주변/연결이 함께 비는데,
    # 이게 wpa_supplicant 가 죽은 실제 상황과 같은 모양이라 의도한 것이다.
    if [ "${1:-}" = "scan_results" ]; then
        echo "Selected interface 'wlan0'"
        echo "bssid / frequency / signal level / flags / ssid"
    fi
    exit 0
    ;;
esac

# 모드가 없으면 진짜에게 그대로 넘긴다.
REAL=$(cat "$REAL_PATH_FILE" 2>/dev/null)

if [ -z "$REAL" ] || [ ! -x "$REAL" ]; then
    echo "fake_wpa_cli: 진짜 wpa_cli 경로가 없다 ($REAL_PATH_FILE)" >&2
    exit 127
fi

exec "$REAL" "$@"
STUB

    chmod +x "$FAKE_WPA_CLI"
    rm -f "$MODE_FILE"

    echo "[OK] 스텁 설치: $FAKE_WPA_CLI"
    echo "     진짜 wpa_cli: $real"
    echo "     현재 모드: 정상 (스텁이 진짜에게 넘긴다)"
    echo
    echo "다음: 아래 명령으로 감지기를 띄운다"
    echo
    cmd_cmd
}

# ── 모드 전환 ────────────────────────────────────────────────────────
cmd_fail() {
    echo "fail" > "$MODE_FILE"
    echo "[OK] 모드 = fail — 출력 0줄. scan_wifi() 가 -1 을 반환한다"
    echo "     볼 것: 감지기 화면 1행에 [WIFI] scan failed (N) 카운터가 올라간다"
    echo "     볼 것: 90초 뒤 WiFi 조건 정책이 막히고 fuse_log.txt 에 CONTEXT_TIMEOUT"
}

cmd_empty() {
    echo "empty" > "$MODE_FILE"
    echo "[OK] 모드 = empty — 헤더만, AP 0개. scan_wifi() 는 성공으로 본다"
    echo "     볼 것: 카운터가 **안** 올라간다(실패가 아니므로)"
    echo "     볼 것: GET /api/context 의 주변 WiFi 가 빈 채로 계속 갱신된다"
    echo "            → 재시도 로직으로는 못 막는 구멍인지 여기서 갈린다"
}

cmd_ok() {
    rm -f "$MODE_FILE"
    echo "[OK] 모드 해제 — 스텁이 진짜 wpa_cli 에게 넘긴다"
    echo "     볼 것: 실패 카운터가 0 으로 돌아가고 1행이 지워진다"
}

# ── 상태 / 실행 명령 / 정리 ──────────────────────────────────────────
cmd_status() {
    if [ -x "$FAKE_WPA_CLI" ]; then
        echo "스텁      : 설치됨 ($FAKE_WPA_CLI)"
        echo "진짜 경로 : $(cat "$REAL_PATH_FILE" 2>/dev/null || echo '(없음)')"
    else
        echo "스텁      : 설치 안 됨 — 먼저 install"
    fi

    if [ -f "$MODE_FILE" ]; then
        echo "모드      : $(cat "$MODE_FILE")"
    else
        echo "모드      : 정상"
    fi
}

# 감지기를 직접 띄우지 않고 명령만 출력한다.
#
# sudo 는 보안상 PATH 를 secure_path 로 갈아치우기 때문에, 그냥 sudo 로
# 띄우면 스텁이 무시되고 진짜 wpa_cli 가 불린다. `sudo env "PATH=..."` 로
# PATH 를 명시해 넘겨야 가로채기가 먹는다. 이 한 줄이 이 도구의 함정이다.
cmd_cmd() {
    local repo_root
    repo_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)

    echo "    sudo env \"PATH=${FAKE_BIN_DIR}:\$PATH\" ${repo_root}/detector/wifi_detector"
    echo
    echo "    (sudo 가 PATH 를 갈아치우므로 env 로 넘겨야 스텁이 먹는다)"
}

cmd_uninstall() {
    rm -f "$MODE_FILE"
    rm -rf "$FAKE_BIN_DIR"
    echo "[OK] 정리 완료 — 스텁과 모드 파일을 지웠다"
    echo "     감지기를 스텁 PATH 로 띄워 뒀다면 다시 띄울 것"
}

usage() {
    cat <<USAGE
사용법: bash QA/tools/fake_wpa_cli.sh <서브커맨드>

  install     스텁 설치 (진짜 wpa_cli 경로를 자동으로 찾는다)
  cmd         감지기 실행 명령 출력 (sudo PATH 함정을 피한 형태)
  fail        스캔 실패 시작 — scan_wifi() 가 -1 을 반환한다
  empty       AP 0개 — 실패가 아니라 "성공, 0개" 로 흐른다
  ok          정상 복귀
  status      현재 상태
  uninstall   정리
USAGE
}

case "${1:-}" in
install)   cmd_install ;;
fail)      cmd_fail ;;
empty)     cmd_empty ;;
ok)        cmd_ok ;;
status)    cmd_status ;;
cmd)       cmd_cmd ;;
uninstall) cmd_uninstall ;;
*)         usage; exit 1 ;;
esac
