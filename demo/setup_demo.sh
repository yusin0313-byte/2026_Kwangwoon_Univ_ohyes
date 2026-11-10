#!/usr/bin/env bash
# =============================================================================
# 전시회 시연 환경 세팅 (BT + USB)
#
#   bash demo/setup_demo.sh check                         # 스택·문맥·도구 점검
#   bash demo/setup_demo.sh list                          # 지금 보이는 BT·장치 목록
#   bash demo/setup_demo.sh apply --bt <번호|MAC|이름일부> --device <번호|device:…|이름일부>
#   bash demo/setup_demo.sh status                        # 걸린 정책 + 지금 문맥
#   bash demo/setup_demo.sh open                          # Nautilus·gedit·Calc 로 열기
#   bash demo/setup_demo.sh probe [--every N]             # Enter 마다(또는 N초마다) 판정 표시
#   bash demo/setup_demo.sh reset                         # 시연 파일 정책 제거
#
# 순서: ./test.sh run → bash demo/make_demo_files.sh → check → list → apply → open → probe
#
# 정책 (계획 plans/PLAN_전시회시연_2026-11-10.md)
#   실적표.csv   : USB 없으면 read_only, 폰(BT) 없으면 deny
#   고객명단.csv : 폰(BT) 없으면 deny + hide
#
# 정책은 웹 UI 대신 백킹 xattr 에 직접 쓴다 — POST /api/policy 는 관리자 인증이 필요하다.
# 직접 쓸 때는 정책 세대 토큰을 같이 올려야 데몬 캐시가 버려진다
# (src/policy_generation.py 의 begin/finish_policy_cache_update).
#
# 폰 MAC·USB 시리얼은 소지품 정보라 저장소가 아니라 /tmp/caafs_demo.conf(600)에 둔다.
# =============================================================================
set -uo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MOUNT_DIR="${CAAFS_MOUNT_DIR:-/tmp/fuse_mount}"
BACKING_ROOT="/tmp/fuse_root"                 # fuse_passthrough.c 의 rootdir (하드코딩)
DEMO_REL="기밀"
DEMO_DIR="$MOUNT_DIR/$DEMO_REL"
SALES="$DEMO_DIR/실적표.csv"
CUSTOMERS="$DEMO_DIR/고객명단.csv"
API_PORT="${PORT:-5000}"
export REPO MOUNT_DIR BACKING_ROOT DEMO_REL API_PORT

# 색 — 판정 결과 표시용
C_GREEN=$'\e[1;32m'; C_YELLOW=$'\e[1;33m'; C_RED=$'\e[1;31m'
C_MAGENTA=$'\e[1;35m'; C_DIM=$'\e[2m'; C_OFF=$'\e[0m'

PASS=0; WARN=0; FAIL=0
ok()   { echo "  ${C_GREEN}PASS${C_OFF} $*"; PASS=$((PASS + 1)); }
warn() { echo "  ${C_YELLOW}WARN${C_OFF} $*"; WARN=$((WARN + 1)); }
bad()  { echo "  ${C_RED}FAIL${C_OFF} $*"; FAIL=$((FAIL + 1)); }

# -----------------------------------------------------------------------------
# 파이썬 도우미 — 문맥 조회(API)·정책 xattr 쓰기. 첫 인자가 하위 명령이다.
# -----------------------------------------------------------------------------
py() {
python3 - "$@" <<'PY'
import errno, json, os, re, sys, time, urllib.request

sys.path.insert(0, os.path.join(os.environ["REPO"], "src"))

BACKING_DIR = os.path.join(os.environ["BACKING_ROOT"], os.environ["DEMO_REL"])
SALES = os.path.join(BACKING_DIR, "실적표.csv")
CUSTOMERS = os.path.join(BACKING_DIR, "고객명단.csv")
CONF = "/tmp/caafs_demo.conf"
XATTR = "user.cafs.policy"
MAC_RE = re.compile(r"^[0-9A-Fa-f]{2}(:[0-9A-Fa-f]{2}){5}$")
STALE_SEC = 30                     # bt·device 신선도 임계(policy_eval.c 와 같은 값)


def get_context():
    url = f"http://127.0.0.1:{os.environ['API_PORT']}/api/context"
    try:
        with urllib.request.urlopen(url, timeout=3) as response:
            data = json.load(response)
    except Exception as error:
        sys.exit(f"[FAIL] API 문맥 조회 실패({url}): {error} — api_server 가 떠 있나?")
    if "error" in data:
        sys.exit(f"[FAIL] API: {data['error']}")
    return data


def device_token(device):
    # policy_eval.c device_matches() 가 만드는 문자열과 같아야 한다
    return "device:{subsystem}:{model}:{serial}:{name}".format(**device)


def age(context, axis):
    stamp = context.get("updated_at", {}).get(axis, 0)
    return None if not stamp else int(time.time() - stamp)


def load_conf():
    try:
        with open(CONF, encoding="utf-8") as conf_file:
            return json.load(conf_file)
    except OSError:
        return None


def ask(question):
    # 표준 입력은 이 스크립트 본문이므로 터미널에서 직접 읽는다
    with open("/dev/tty", encoding="utf-8") as tty:
        sys.stdout.write(question)
        sys.stdout.flush()
        return tty.readline().strip().lower()


def pick(kind, items, wanted, label):
    """번호 / 정확한 값 / 이름 일부 로 하나를 고른다."""
    if wanted.isdigit():
        index = int(wanted)
        if 0 <= index < len(items):
            return items[index]
        sys.exit(f"[FAIL] {kind} 번호 {index} 가 없다 — list 로 다시 보자(목록은 10초마다 바뀔 수 있다)")
    exact = [item for item in items if label(item) == wanted]
    if exact:
        return exact[0]
    partial = [item for item in items if wanted.lower() in label(item).lower()
               or wanted.lower() in item.get("name", "").lower()]
    if len(partial) == 1:
        return partial[0]
    if not partial:
        sys.exit(f"[FAIL] {kind} '{wanted}' 를 지금 문맥에서 못 찾았다")
    sys.exit(f"[FAIL] {kind} '{wanted}' 가 {len(partial)}개와 맞는다 — 더 길게 적거나 번호로")


def write_policy(path, lines):
    """정책 세대 토큰을 올리고 xattr 을 쓴다(빈 목록이면 지운다)."""
    from policy_generation import begin_policy_cache_update, finish_policy_cache_update
    token = begin_policy_cache_update()
    committed = False
    try:
        if lines:
            os.setxattr(path, XATTR, "\n".join(lines).encode("utf-8"))
        else:
            try:
                os.removexattr(path, XATTR)
            except OSError as error:
                if error.errno != errno.ENODATA:
                    raise
        committed = True
    finally:
        finish_policy_cache_update(token, committed=committed)


def read_policy(path):
    try:
        return os.getxattr(path, XATTR).decode("utf-8")
    except OSError:
        return ""


def cmd_list(_args):
    context = get_context()
    print(f"[BT 주변 장치]  (갱신 {age(context, 'bt')}초 전)")
    for index, item in enumerate(context.get("bt", [])):
        print(f"  {index:2d}. {item['mac']}  {item['rssi']:4d} dBm  {item.get('name') or '-'}")
    if not context.get("bt"):
        print("  (없음 — 폰 블루투스 설정 화면을 열어 두면 검색에 잡힌다)")
    print(f"\n[연결 장치]  (갱신 {age(context, 'device')}초 전)")
    for index, item in enumerate(context.get("devices", [])):
        print(f"  {index:2d}. {device_token(item)}")
    print("\n보안 USB 는 subsystem 이 usb 인 줄을 고르면 된다(block 줄은 파티션마다 생길 수 있다).")


def cmd_apply(args):
    bt_wanted = device_wanted = None
    it = iter(args)
    for arg in it:
        if arg == "--bt":
            bt_wanted = next(it, None)
        elif arg == "--device":
            device_wanted = next(it, None)
    if not bt_wanted or not device_wanted:
        sys.exit("사용법: apply --bt <번호|MAC|이름일부> --device <번호|device:…|이름일부>")

    for path in (SALES, CUSTOMERS):
        if not os.path.exists(path):
            sys.exit(f"[FAIL] {path} 가 없다 — 먼저 bash demo/make_demo_files.sh")

    context = get_context()
    if MAC_RE.match(bt_wanted):
        mac = bt_wanted.upper()          # 판정은 대소문자를 구분한다. BlueZ 는 대문자
        if not any(item["mac"] == mac for item in context.get("bt", [])):
            print(f"[WARN] {mac} 가 지금 BT 목록에 없다 — 적용하면 바로 deny 다")
    else:
        mac = pick("BT", context.get("bt", []), bt_wanted, lambda item: item["mac"])["mac"]

    if device_wanted.startswith("device:"):
        token = device_wanted
    else:
        token = device_token(pick("장치", context.get("devices", []), device_wanted, device_token))
    if any(ch in token for ch in ",|\n"):
        sys.exit(f"[FAIL] 장치 문자열에 , | 줄바꿈이 있어 정책에 못 넣는다: {token}")

    sales_policy = [
        f"demo_usb_ro|X|X|X|X|X|X|{token}|read_only|mode:mismatch",
        f"demo_bt_deny|X|X|X|{mac}|X|X|X|deny|false|mode:mismatch",
    ]
    customer_policy = [
        f"demo_bt_hide|X|X|X|{mac}|X|X|X|deny|true|mode:mismatch",
    ]
    print(f"  폰(BT) : {mac}")
    print(f"  보안USB: {token}")
    print("  실적표.csv  : USB 없으면 read_only / 폰 없으면 deny")
    print("  고객명단.csv: 폰 없으면 deny + hide")
    if ask("적용할까? [y/N] ") != "y":
        sys.exit("취소")

    write_policy(SALES, sales_policy)
    write_policy(CUSTOMERS, customer_policy)
    with open(os.open(CONF, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w",
              encoding="utf-8") as conf_file:
        json.dump({"mac": mac, "device": token}, conf_file)
    print("[OK] 정책 적용 — bash demo/setup_demo.sh probe 로 확인")


def cmd_reset(_args):
    for path in (SALES, CUSTOMERS):
        if os.path.exists(path):
            write_policy(path, [])
            print(f"[OK] 정책 제거: {path}")
    print("     (/tmp/caafs_demo.conf 는 남겨 둔다 — 다시 apply 할 때 참고)")


def cmd_status(_args):
    for path in (SALES, CUSTOMERS):
        print(f"[{os.path.basename(path)}]")
        print("  " + (read_policy(path).replace("\n", "\n  ") or "(정책 없음)"))
    cmd_ctxline([])


def cmd_ctxline(_args):
    """probe 머리줄 — 폰·USB 가 지금 문맥에 있는가 + 갱신 경과."""
    conf = load_conf()
    if not conf:
        print("문맥: (apply 전 — /tmp/caafs_demo.conf 없음)")
        return
    context = get_context()
    bt_on = any(item["mac"] == conf["mac"] for item in context.get("bt", []))
    usb_on = any(device_token(item) == conf["device"] for item in context.get("devices", []))
    bt_age, dev_age = age(context, "bt"), age(context, "device")

    def mark(present, seconds):
        if seconds is None or seconds > STALE_SEC:
            return f"\033[1;35m낡음({seconds}s)\033[0m"     # 감지기 멈춤 → CONTEXT_TIMEOUT
        return ("\033[1;32m있음\033[0m" if present else "\033[1;31m없음\033[0m") + f" \033[2m({seconds}s)\033[0m"

    print(f"문맥: USB {mark(usb_on, dev_age)}   폰(BT) {mark(bt_on, bt_age)}")


def cmd_ages(_args):
    """check 용 — 'bt초 device초' 출력(없으면 -1)."""
    context = get_context()
    values = [age(context, axis) for axis in ("bt", "device")]
    print(*[-1 if value is None else value for value in values])   # 0초도 정상 값이다


COMMANDS = {"list": cmd_list, "apply": cmd_apply, "reset": cmd_reset,
            "status": cmd_status, "ctxline": cmd_ctxline, "ages": cmd_ages}
COMMANDS[sys.argv[1]](sys.argv[2:])
PY
}

# -----------------------------------------------------------------------------
# check — 시연 직전 점검(시스템 상태를 바꾸지 않는다)
# -----------------------------------------------------------------------------
cmd_check() {
    echo "[1] 프로세스"
    local name
    for name in context_aggregator caafs_daemon api_server.py external_app.py bt_detector_dbus dev_detector; do
        if pgrep -f "$name" >/dev/null; then ok "$name"; else bad "$name 안 떠 있음 — ./test.sh run"; fi
    done
    # external_app 이 마운트 경로를 알아야 deny 때 열린 창을 닫는다
    local ext_pid
    ext_pid="$(pgrep -f external_app.py | head -n1)"
    if [ -n "$ext_pid" ]; then
        if tr '\0' '\n' < "/proc/$ext_pid/environ" 2>/dev/null | grep -q '^CAAFS_MOUNT_DIR='; then
            ok "external_app 에 CAAFS_MOUNT_DIR 있음(deny 시 창 닫기 동작)"
        else
            warn "external_app 에 CAAFS_MOUNT_DIR 없음(또는 확인 불가) — 열린 창이 안 닫힐 수 있다"
        fi
    fi

    echo "[2] 마운트·파일"
    if grep -qs " $MOUNT_DIR fuse" /proc/mounts; then ok "$MOUNT_DIR 마운트"; else bad "$MOUNT_DIR 마운트 안 됨"; fi
    for f in "$SALES" "$CUSTOMERS"; do
        if [ -e "$f" ]; then ok "$(basename "$f")"; else warn "$(basename "$f") 없음(또는 지금 숨김) — make_demo_files.sh"; fi
    done

    echo "[3] 문맥 신선도 (30초 넘으면 그 축 정책은 전부 차단)"
    local ages bt_age dev_age
    if ages="$(py ages 2>&1)"; then
        read -r bt_age dev_age <<<"$ages"
        if [ "$bt_age" -ge 0 ] && [ "$bt_age" -le 30 ]; then ok "bt ${bt_age}초 전"; else bad "bt 갱신 없음(${bt_age}) — BT 어댑터·bt_detector 확인"; fi
        if [ "$dev_age" -ge 0 ] && [ "$dev_age" -le 30 ]; then ok "device ${dev_age}초 전"; else bad "device 갱신 없음(${dev_age}) — dev_detector 확인"; fi
    else
        bad "$ages"
    fi

    echo "[4] 도구·환경"
    for name in gedit libreoffice nautilus rfkill; do
        if command -v "$name" >/dev/null; then ok "$name"; else warn "$name 없음"; fi
    done
    case "${LANG:-}" in
        *UTF-8*|*utf8*) ok "LANG=$LANG" ;;
        *) warn "LANG=${LANG:-(없음)} — UTF-8 이 아니면 한글 파일명·이름이 깨진다" ;;
    esac
    if pgrep -x soffice.bin >/dev/null && ! pgrep -f 'soffice.*accept=socket' >/dev/null; then
        warn "LibreOffice 가 UNO 리스너 없이 떠 있다 — Calc 창이 deny 때 안 닫힌다. LO 를 다 닫고 external_app 재시작"
    fi

    echo
    echo "PASS $PASS / WARN $WARN / FAIL $FAIL"
    [ "$FAIL" -eq 0 ]
}

# -----------------------------------------------------------------------------
# open — 같은 파일을 여러 앱으로 연다(앱 무관 통제 장면)
# -----------------------------------------------------------------------------
cmd_open() {
    [ -e "$SALES" ] || { echo "[FAIL] $SALES 없음(또는 숨김)"; exit 1; }
    nautilus "$DEMO_DIR" >/dev/null 2>&1 &
    gedit "$SALES" >/dev/null 2>&1 &
    # --infilter: CSV 가져오기 대화상자 생략 (구분자 , / 따옴표 " / UTF-8 / 1행부터)
    libreoffice --calc --infilter="CSV:44,34,76,1" "$SALES" >/dev/null 2>&1 &
    echo "[OK] Nautilus·gedit·Calc 실행 — Calc 는 잠금 파일 .~lock.실적표.csv# 를 폴더에 만든다(정상)"
}

# -----------------------------------------------------------------------------
# probe — 한 번 판정해서 한 줄로 보여준다
#   실적표: 읽기 → 실패면 DENY/HIDDEN, 성공이면 쓰기 열기(내용 안 바꿈) → ALLOW/READ_ONLY
#   고객명단: 보이는가(getattr) — hide 는 ENOENT
# 차단될 때마다 데몬이 팝업을 보내므로 1초 자동 루프는 하지 않는다.
# -----------------------------------------------------------------------------
probe_once() {
    local sales_state err
    if err="$(head -c1 -- "$SALES" 2>&1 >/dev/null)"; then
        if ( : >> "$SALES" ) 2>/dev/null; then     # O_APPEND 로 열기만 — 내용·mtime 안 바뀜
            sales_state="${C_GREEN}ALLOW      ${C_OFF} 읽기 O / 쓰기 O"
        else
            sales_state="${C_YELLOW}READ_ONLY  ${C_OFF} 읽기 O / 쓰기 X"
        fi
    else
        case "$err" in
            *"No such file"*)      sales_state="${C_MAGENTA}HIDDEN     ${C_OFF} 목록에서 사라짐" ;;
            *"Permission denied"*) sales_state="${C_RED}DENY       ${C_OFF} 읽기 X / 쓰기 X" ;;
            *)                     sales_state="${C_RED}ERROR${C_OFF} $err" ;;
        esac
    fi

    local customer_state
    if [ -e "$CUSTOMERS" ]; then
        customer_state="${C_GREEN}보임${C_OFF}"
    else
        customer_state="${C_MAGENTA}숨김(HIDDEN)${C_OFF}"
    fi

    echo "${C_DIM}$(date +%T)${C_OFF}  $(py ctxline 2>&1)"
    echo "           실적표.csv   ${sales_state}"
    echo "           고객명단.csv ${customer_state}"
}

cmd_probe() {
    local every=""
    [ "${1:-}" = "--every" ] && every="${2:-5}"
    if [ -n "$every" ]; then
        echo "${every}초마다 판정 (Ctrl-C 로 끝). 차단 중에는 판정마다 팝업이 뜬다."
        while true; do probe_once; echo; sleep "$every"; done
    fi
    echo "Enter = 판정, q = 끝"
    while true; do
        probe_once; echo
        read -r -p "> " key || break
        [ "$key" = "q" ] && break
    done
}

# -----------------------------------------------------------------------------
case "${1:-}" in
    check)  cmd_check ;;
    list)   py list ;;
    apply)  shift; py apply "$@" ;;
    status) py status ;;
    open)   cmd_open ;;
    probe)  shift; cmd_probe "$@" ;;
    reset)  py reset ;;
    *)
        sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'
        exit 1 ;;
esac
