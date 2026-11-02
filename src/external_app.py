import socket
import os
import errno
import signal
import threading
import queue
import re
import subprocess
import time
import json
import shutil
import collections                 # OrderedDict — 연 파일 표를 오래된 순으로 밀어내려고
from urllib import request as urllib_request
from urllib.error import URLError
from urllib.parse import quote as url_quote
from datetime import datetime
import sys

try:
    from src.policy_generation import (
        begin_policy_cache_update,
        finish_policy_cache_update,
    )
except ModuleNotFoundError:
    from policy_generation import (  # type: ignore[no-redef]
        begin_policy_cache_update,
        finish_policy_cache_update,
    )

import builtins


def print(*args, **kwargs):  # noqa: A001 — 이 모듈의 print 를 가린다
    """모든 출력 앞에 [YYYY-MM-DD HH:MM:SS] 를 붙인다.

    언제 열었는지·닫았는지·문맥이 낡았는지를 fuse_log.txt 와 시각으로 맞춰 보기 위해서다.
    메시지가 줄바꿈으로 시작하면 빈 줄을 먼저 내보내고 시각은 그다음 줄에 붙인다.
    builtins.print 를 호출 시점에 찾으므로 테스트의 mock.patch("builtins.print") 도 그대로 잡는다.
    """
    stamp = datetime.now().strftime("[%Y-%m-%d %H:%M:%S]")
    if args and isinstance(args[0], str) and args[0].startswith("\n"):
        stripped = args[0].lstrip("\n")
        builtins.print("\n" * (len(args[0]) - len(stripped)), end="")
        args = (stripped,) + args[1:]
    builtins.print(stamp, *args, **kwargs)


BASE_DIR = os.path.dirname(os.path.abspath(__file__))

# 방 조건(room:) 계산은 src/room_match.py 를 api_server 와 같이 쓴다
if BASE_DIR not in sys.path:
    sys.path.insert(0, BASE_DIR)
import room_match  # noqa: E402

# auto_run 의 방 판정 — 최근 3회 스캔·지문별 직전 안/밖을 감시 루프 동안 들고 있다(데몬과 같은 3상태)
def _log_room_judge(fingerprint, inside, info):
    """새 스캔으로 방을 판정할 때마다 한 줄 — 거리가 어떻게 흔들리는지 보는 용도.
    distance = 판정에 쓰는 값(최근 3회 중앙값), raw = 방금 스캔 하나만의 값,
    aps = 지문 AP 중 방금 스캔에 보인 수/전체, scan_age = 그 스캔이 들어온 뒤 지난 초.
    직전 스캔과 내용이 똑같으면 "same_as_prev"(갱신시각만 바뀐 중복 의심),
    처음 판정·안/밖 전환 줄 끝에는 "← 전환" 을 붙인다. 지문(BSSID·세기)은 위치 정보라 남기지 않는다."""
    stamp = info.get("stamp")
    age = f"{time.time() - stamp:.0f}s" if isinstance(stamp, (int, float)) and stamp > 0 else "-"
    print(f"[ROOM] {fingerprint['name']} {'IN' if inside else 'OUT'} "
          f"distance={info['dist']:.1f} raw={info['raw']:.1f} "
          f"aps={info['seen']}/{info['total']} scan_age={age} "
          f"(in<={fingerprint['t_in']:.0f} out>={fingerprint['t_out']:.0f})"
          f"{' same_as_prev' if info['same_as_prev'] else ''}"
          f"{' ← 전환' if info['changed'] else ''}")


ROOM_JUDGE = room_match.RoomJudge(on_judge=_log_room_judge)
HEADER_FILE_PATH = os.path.join(BASE_DIR, "..", "include", "caafs_socket.h")
MOUNT_POINT = os.environ.get("CAAFS_DATA_ROOT", "/tmp/fuse_root")

# 문서를 열어 줄 때 쓰는 마운트 경로(FUSE). test.sh 가 데몬 마운트 위치와 같은 값을 넘긴다.
# 정책 스캔·백업·복구는 위 MOUNT_POINT(백킹)에서 한다 — 마운트에서는 정책 xattr 이
# 숨겨져 있어(caf_getxattr) 읽을 수 없기 때문이다.
# 없으면 백킹으로 연다 — 데몬 없이 도는 QA/autorun 용 폴백. 이때는 데몬 판정을 안 탄다.
VIEW_ROOT = os.environ.get("CAAFS_MOUNT_DIR") or None
CONTEXT_API_URL = os.environ.get("CAAFS_CONTEXT_API", "http://127.0.0.1:5000/api/context")

# 문맥 축별 갱신시간 임계(초). 키는 GET /api/context 의 "updated_at" 키와 같다.
# 값은 src/policy_eval.c 의 *_TIMEOUT_SEC 과 반드시 같아야 한다 — 한쪽만 바꾸면
# 데몬 판정과 auto_run 판정이 갈린다.
CONTEXT_TIMEOUT_SEC = {
    "bt": 30,
    "connected_bt": 30,
    "wifi": 90,
    "connected_wifi": 90,
    "process": 5,
    "gateway": 90,
    "device": 30,
}

# 문맥 API 가 이 횟수만큼 연속으로 실패하면 문맥을 모르는 것으로 보고
# 열린 auto_close 창을 닫는다. 1회 실패(재시작 순간 등)는 견딘다.
CONTEXT_FAIL_LIMIT = 2

def to_view_path(backing_path):
    """백킹 경로를 사용자에게 열어 줄 마운트 경로로 바꾼다.

    마운트가 설정되지 않았거나 백킹 루트 밖의 경로면 그대로 돌려준다.
    """
    if not VIEW_ROOT:
        return backing_path                       # 폴백 — 백킹으로 연다(예전 동작)
    root = os.path.abspath(MOUNT_POINT)
    path = os.path.abspath(backing_path)
    if path != root and not path.startswith(root + os.sep):
        return backing_path                       # 루트 밖 — 바꿀 근거가 없다
    return os.path.normpath(os.path.join(VIEW_ROOT, os.path.relpath(path, root)))


def to_backing_path(view_path):
    """to_view_path() 의 반대 — 마운트 경로를 백킹 경로로 바꾼다.

    마운트가 설정되지 않았거나 마운트 밖의 경로면 None. 열린 문서(마운트 경로)를
    저장·정책 복구할 때(백킹) 쓴다.
    """
    if not VIEW_ROOT:
        return None
    root = os.path.abspath(VIEW_ROOT)
    path = os.path.abspath(view_path)
    if path != root and not path.startswith(root + os.sep):
        return None
    return os.path.normpath(os.path.join(os.path.abspath(MOUNT_POINT),
                                         os.path.relpath(path, root)))


def get_socket_path_from_header(header_path, define_macro):
    """C 헤더 파일에서 소켓 경로 동적 추출"""
    try:
        with open(header_path, 'r', encoding='utf-8') as f:
            content = f.read()
            pattern = rf'#define\s+{define_macro}\s+"([^"]+)"'
            match = re.search(pattern, content)
            if match: return match.group(1)
            else: raise ValueError("매크로 누락")
    except Exception as e:
        print(f"[오류] 헤더 파싱 실패: {e}")
        exit(1)

EXT_SOCK_PATH = get_socket_path_from_header(HEADER_FILE_PATH, "EXT_SOCK_PATH")
msg_queue = queue.Queue()
POLICY_WRITE_LOCK = threading.Lock()


def restore_policy_xattr(file_path, policy_xattr):
    """Restore a policy xattr without allowing persistent stale cache reuse."""
    with POLICY_WRITE_LOCK:
        token = begin_policy_cache_update()
        try:
            os.setxattr(file_path, "user.cafs.policy", policy_xattr)
        except OSError:
            try:
                finish_policy_cache_update(token, committed=False)
            except OSError:
                pass
            raise
        finish_policy_cache_update(token, committed=True)


def load_tkinter():
    """Load the optional GUI dependency only when the popup service starts."""
    try:
        import tkinter as tk
    except ModuleNotFoundError as exc:
        raise RuntimeError(
            "Tkinter is required to run external_app.py. "
            "On Ubuntu, install it with: sudo apt install python3-tk"
        ) from exc
    return tk

# ====================================================================
# 🧠 [모듈 1] 능동형 인메모리 레지스트리 (디스크 I/O 제로)
# ====================================================================
class ContextRegistry:
    def __init__(self, mount_point):
        # 정책별로 마지막에 찍은 "안 여는 이유" — 바뀔 때만 다시 찍어 로그가 넘치지 않게 한다
        self.wait_reasons = {}
        self.mount_point = mount_point
        self.registry = {}       # 정책 데이터 메모리 저장소
        self.triggered = set()   # 중복 실행 방지용
        self.processes = {}      # 자동 실행된 프로세스 추적용
        self.xattr_key = "user.cafs.policy"

    def build_initial_registry(self):
        print(f"\n[*] 시스템 부팅: '{self.mount_point}' 하위 폴더 전수 스캔 시작...")
        self.refresh_registry()
        print(f"[*] 초기화 완료: 총 {len(self.registry)}개의 자동 실행(auto_run) 대기 중\n")

    def refresh_registry(self):
        """Discover auto_run policies added after the initial mount scan."""
        next_registry = {}
        for root, dirs, files in os.walk(self.mount_point):
            dirs[:] = [d for d in dirs if not d.startswith('.')]
            # A folder can carry its own auto_run policy (e.g. "open a file
            # manager here on context entry"), not just the files inside it.
            self._scan_single_file(root, next_registry)
            for file in files:
                # LibreOffice 잠금 파일은 건너뛴다. 마운트로 연 문서를 읽은 직후(5초 안) LO 가
                # 잠금 파일을 만들면 copy_hint 가 문서의 정책(auto_run 줄 포함)을 붙여,
                # 잠금 파일이 auto_run 대상으로 등록돼 따로 열릴 수 있다.
                if file.startswith(".~lock."):
                    continue
                self._scan_single_file(os.path.join(root, file), next_registry)

        removed_keys = set(self.registry) - set(next_registry)
        for registry_key in removed_keys:
            if registry_key in self.processes:
                close_auto_run_process(self, registry_key)
            self.triggered.discard(registry_key)

        self.registry = next_registry

    def _scan_single_file(self, file_path, target_registry=None):
        target_registry = self.registry if target_registry is None else target_registry
        try:
            xattr_bytes = os.getxattr(file_path, self.xattr_key)
            for raw_policy in xattr_bytes.decode('utf-8').splitlines():
                policy = self._parse_policy(raw_policy)
                if not policy or policy["action"] != "auto_run":
                    continue

                conditions = {
                    field: self._parse_context_condition(policy[field])
                    for field in ("wifi", "bt", "process", "network", "device")
                }
                time_ranges = self._parse_time_ranges(policy["start"], policy["end"])
                weekday_condition = self._parse_weekdays(policy["weekdays"])
                if not time_ranges or weekday_condition is None:
                    continue
                if (policy["mode"] == "mismatch" and
                        not self._has_configured_condition(time_ranges, weekday_condition, conditions)):
                    continue

                registry_key = f"{file_path}#{policy['rule_id']}"
                target_registry[registry_key] = {
                    "file_path": file_path,
                    "rule_id": policy["rule_id"],
                    "time_ranges": time_ranges,
                    "weekdays": weekday_condition,
                    "wifi": conditions["wifi"],
                    "bt": conditions["bt"],
                    "process": conditions["process"],
                    "network": conditions["network"],
                    "device": conditions["device"],
                    "mode": policy["mode"],
                    "auto_close": policy["auto_close"],
                }
        except OSError:
            pass

    @staticmethod
    def _parse_policy(raw_policy):
        parts = [part.strip() for part in raw_policy.split('|')]
        option = "false"
        network = device = "X"
        weekdays = "X"
        mode = "match"
        if parts and parts[-1].startswith("mode:"):
            mode = parts[-1][5:].strip().lower()
            if mode not in ("match", "mismatch"):
                return None
            parts = parts[:-1]

        if len(parts) == 4:
            rule_id, start, end, action = parts
            wifi = bt = process = "X"
        elif len(parts) == 6:
            rule_id, start, end, wifi, bt, action = parts
            process = "X"
        elif len(parts) == 7:
            if parts[6].lower() in ("true", "false"):
                rule_id, start, end, wifi, bt, action, option = parts
                process = "X"
            else:
                rule_id, start, end, wifi, bt, process, action = parts
        elif len(parts) == 8:
            rule_id, start, end, wifi, bt, process, action, option = parts
        elif len(parts) == 9:
            rule_id, start, end, wifi, bt, process, network, device, action = parts
        elif len(parts) == 10:
            rule_id, start, end, wifi, bt, process, network, device, action, trailing = parts
            if trailing.lower() in ("true", "false"):
                option = trailing
            else:
                weekdays = trailing
        elif len(parts) == 11:
            rule_id, start, end, wifi, bt, process, network, device, action, option, weekdays = parts
            if option.lower() not in ("true", "false"):
                return None
        else:
            return None

        if ContextRegistry._parse_weekdays(weekdays) is None:
            return None
        if any(ContextRegistry._parse_context_condition(value) is None
               for value in (wifi, bt, process, network, device)):
            return None
        # wifi 의 min<K> 토큰 형식이 틀리면 잘못된 줄 — C 데몬도 이런 줄은 무시한다
        if _split_wifi_condition(ContextRegistry._parse_context_condition(wifi)) is None:
            return None
        # network 의 room: 토큰 형식이 틀려도 잘못된 줄 — C 데몬과 같다
        if any(token.startswith(room_match.ROOM_TOKEN_PREFIX) and room_match.parse_token(token) is None
               for token in ContextRegistry._parse_context_condition(network)):
            return None

        return {
            "rule_id": rule_id,
            "start": start,
            "end": end,
            "wifi": wifi,
            "bt": bt,
            "process": process,
            "network": network,
            "device": device,
            "weekdays": weekdays,
            "mode": mode,
            "action": action,
            "auto_close": action == "auto_run" and option.lower() == "true",
        }

    @staticmethod
    def _has_configured_condition(time_ranges, weekdays, conditions):
        return (bool(weekdays) or any(start != -1 for start, _end in time_ranges) or
                any(conditions.values()))

    @staticmethod
    def _parse_values(raw_value):
        if not raw_value or raw_value.strip().upper() == "X":
            return []
        return [value.strip() for value in raw_value.split(',') if value.strip()]

    @staticmethod
    def _parse_context_condition(raw_value):
        """Return positive CSV values, or None for an invalid xattr field."""
        value = (raw_value or "").strip()
        if value.upper() == "X":
            return []
        if not value:
            return None
        values = [item.strip() for item in value.split(',')]
        if (any(not item for item in values) or any("!" in item for item in values) or
                any(item.upper() == "X" for item in values)):
            return None
        return values

    def _parse_time_ranges(self, start_raw, end_raw):
        if start_raw.strip().upper() == "X" and end_raw.strip().upper() == "X":
            return [(-1, -1)]
        if start_raw.strip().upper() == "X" or end_raw.strip().upper() == "X":
            return []

        starts = [item.strip() for item in start_raw.split(',') if item.strip()]
        ends = [item.strip() for item in end_raw.split(',') if item.strip()]
        if not starts or len(starts) != len(ends):
            return []
        ranges = []
        for start, end in zip(starts, ends):
            start_minutes = self._parse_time_token(start)
            end_minutes = self._parse_time_token(end)
            if start_minutes is None or end_minutes is None:
                return []
            ranges.append((start_minutes, end_minutes))
        return ranges

    @staticmethod
    def _parse_time_token(raw_value, allow_legacy=True):
        text = str(raw_value).strip()
        # 분을 안 적은 옛 값(H / HH)은 00분으로 읽는다 — 시작·끝이 같은 규칙이다.
        if allow_legacy and text.isdigit() and len(text) <= 2:
            hour = int(text)
            return hour * 60 if 0 <= hour <= 23 else None
        # H:MM / HH:MM — 분은 1분 단위로 0~59 를 모두 받는다.
        parts = text.split(":")
        if len(parts) != 2:
            return None
        hour_text, minute_text = parts
        if not (hour_text.isdigit() and 1 <= len(hour_text) <= 2):
            return None
        if not (minute_text.isdigit() and len(minute_text) == 2):
            return None
        hour, minute = int(hour_text), int(minute_text)
        return hour * 60 + minute if 0 <= hour <= 23 and 0 <= minute <= 59 else None

    @staticmethod
    def _parse_weekdays(raw_value):
        value = (raw_value or "").strip()
        if not value or value.upper() == "X":
            return []
        if "!" in value:
            return None
        days = []
        for day_value in value.split(","):
            day_value = day_value.strip()
            if not day_value.isdigit() or not 1 <= int(day_value) <= 7:
                return None
            day = int(day_value)
            if day not in days:
                days.append(day)
        return days

def list_open_windows():
    """Return X11 window metadata keyed by window ID."""
    if not shutil.which("wmctrl"):
        return {}

    try:
        result = subprocess.run(
            ["wmctrl", "-lpx"],
            capture_output=True,
            text=True,
            timeout=2,
            check=False,
        )
    except (OSError, subprocess.SubprocessError):
        return {}

    windows = {}
    for line in result.stdout.splitlines():
        parts = line.split(None, 5)
        if len(parts) < 5:
            continue
        window_id, _desktop, pid, window_class, host = parts[:5]
        windows[window_id] = {
            "window_id": window_id,
            "pid": int(pid) if pid.isdigit() else None,
            "window_class": window_class,
            "host": host,
            "title": parts[5] if len(parts) > 5 else "",
        }
    return windows


def find_windows_for_file(file_path):
    """이 파일의 창을 제목으로 찾는다 (닫을 때 쓴다).

    열 때 잡아둔 창 ID 를 믿으면 안 된다 — LibreOffice 로고 창이 먼저 뜨고,
    이미 떠 있으면 빈 창을 재사용해 "새 창"이 아예 안 생긴다.
    """
    if not shutil.which("wmctrl"):
        return []

    file_name = os.path.basename(file_path).casefold()
    file_stem = os.path.splitext(file_name)[0]

    matches = []
    for window in list_open_windows().values():
        title = window["title"].casefold()

        # 확장자를 뗀 이름은 너무 짧으면 쓰지 않는다 — 무관한 창까지 걸린다.
        if file_name in title or (len(file_stem) >= 3 and file_stem in title):
            matches.append(window)

    return matches


# ---------------------------------------------------------------------------
# gedit 탭 저장 후 닫기 (#5·H13)
#
# gedit 는 수정된 채 창을 닫으면 저장 대화상자에 막히고, 창을 통째로 닫으면
# 같은 창의 다른 탭까지 닫힌다. UNO 같은 원격 API 는 없지만 GtkApplication 이라
# D-Bus(org.gtk.Actions)로 메뉴 동작을 부를 수 있다. 순서:
#   Open(같은 경로) → 그 탭이 앞으로 → xprop 으로 창의 D-Bus 경로
#   → save → 제목의 "*" 가 사라질 때까지 대기 → close(그 탭만)
#   → 마지막 탭이었으면 남는 빈 창(제목 "gedit") 닫기 → 원래 활성 창으로 포커스 복귀
# save 는 저장을 시작만 하고 응답하며, 저장 중인 탭의 close 는 무시된다
# (2026-10-18 우분투 gedit 41 실측). 그래서 저장 완료를 확인한 뒤 close 한다.
# ---------------------------------------------------------------------------

GEDIT_BUS_NAME = "org.gnome.gedit"
GEDIT_APP_PATH = "/org/gnome/gedit"
GEDIT_WAIT_SEC = 2.0          # 탭 전환·저장 완료를 기다리는 최대 시간
GEDIT_POLL_SEC = 0.2


def _is_gedit_window(window):
    return "gedit" in (window.get("window_class") or "").casefold()


def _run_quiet(args, timeout=3):
    """명령을 돌려 표준 출력을 돌려준다. 실패(없음·시간 초과·0 아닌 종료)면 None."""
    try:
        result = subprocess.run(args, capture_output=True, text=True,
                                timeout=timeout, check=False)
    except (OSError, subprocess.SubprocessError):
        return None
    if result.returncode != 0:
        return None
    return result.stdout


def _opens_with_gedit(file_path):
    """이 파일의 기본 앱이 gedit 인가 — auto_run 의 xdg-open 이 gedit 로 열었는지.

    gedit 로 연 파일이 아닌데 D-Bus Open 을 부르면 gedit 가 그 파일을 새로 연다.
    파일 형식은 백킹 경로로 묻는다(마운트는 이탈 순간 읽기가 막힐 수 있다).
    """
    mime = _run_quiet(["xdg-mime", "query", "filetype", file_path])
    if not mime or not mime.strip():
        return False
    default_app = _run_quiet(["xdg-mime", "query", "default", mime.strip()])
    return bool(default_app) and "gedit" in default_app.casefold()


def _gedit_call(object_path, method, *args):
    """gdbus 로 gedit 에 메서드 하나를 보낸다."""
    return _run_quiet(["gdbus", "call", "--session", "--dest", GEDIT_BUS_NAME,
                       "--object-path", object_path, "--method", method,
                       *args]) is not None


def _gedit_object_path(window_id):
    """X 창 → gedit D-Bus 경로. GTK 가 붙이는 _GTK_WINDOW_OBJECT_PATH 를 읽는다."""
    out = _run_quiet(["xprop", "-id", window_id, "_GTK_WINDOW_OBJECT_PATH"], timeout=2)
    # 출력 예: _GTK_WINDOW_OBJECT_PATH(UTF8_STRING) = "/org/gnome/gedit/window/1"
    match = re.search(r'"(/org/gnome/gedit/window/\d+)"', out or "")
    return match.group(1) if match else None


def _active_window_id():
    """지금 활성 창 ID. 출력 예: _NET_ACTIVE_WINDOW(WINDOW): window id # 0x2c0000a"""
    out = _run_quiet(["xprop", "-root", "_NET_ACTIVE_WINDOW"], timeout=2)
    match = re.search(r"#\s*(0x[0-9a-fA-F]+)", out or "")
    if not match or int(match.group(1), 16) == 0:          # 0x0 = 활성 창 없음
        return None
    return match.group(1)


def _same_window(a, b):
    """창 ID 비교. xprop 은 0x2c0000a, wmctrl 은 0x02c0000a 처럼 자릿수가 달라 숫자로 비교한다."""
    try:
        return int(a, 16) == int(b, 16)
    except (TypeError, ValueError):
        return False


def _wait_until(check, timeout=GEDIT_WAIT_SEC):
    """check() 가 참 값을 돌려줄 때까지 기다린다. 시간이 지나면 마지막 값."""
    deadline = time.monotonic() + timeout
    value = check()
    while not value and time.monotonic() < deadline:
        time.sleep(GEDIT_POLL_SEC)
        value = check()
    return value


def close_gedit_tab(file_path):
    """gedit 로 열린 이 파일의 탭 하나만 저장하고 닫는다.

    True  — gedit 경로로 처리했다(닫기 요청까지 보냄). 호출자는 wmctrl 을 쓰지 않는다.
    False — gedit 가 아니거나 도중에 실패. 호출자는 예전 wmctrl 경로로 간다.
    """
    if not all(shutil.which(cmd) for cmd in ("wmctrl", "xprop", "gdbus", "xdg-mime")):
        return False
    if not any(_is_gedit_window(w) for w in list_open_windows().values()):
        return False
    if not _opens_with_gedit(file_path):
        return False

    # Open 이 gedit 창을 앞으로 끌어오므로, 지금 쓰던 창을 기억해 뒀다가 ⑥ 에서 돌려준다
    previous_active = _active_window_id()

    # ① 그 파일 탭을 앞으로. 열 때(xdg-open)와 같은 경로를 줘야 gedit 가
    #    새 탭을 만들지 않고 이미 열린 탭으로 전환한다.
    uri = "file://" + url_quote(os.path.abspath(to_view_path(file_path)))
    if not _gedit_call(GEDIT_APP_PATH, "org.gtk.Application.Open",
                       f"['{uri}']", "", "{}"):
        return False

    # ② 창 찾기 — 제목은 앞에 있는 탭 이름만 보여 주므로 ① 뒤에야 찾힌다.
    targets = _wait_until(lambda: [w for w in find_windows_for_file(file_path)
                                   if _is_gedit_window(w)])
    if not targets:
        return False
    window = targets[0]
    window_id = window["window_id"]
    object_path = _gedit_object_path(window_id)
    if not object_path:
        return False

    # ③ 저장 — 제목 앞의 "*" 는 "저장 안 한 변경 있음" 표시다.
    if window["title"].startswith("*"):
        _gedit_call(object_path, "org.gtk.Actions.Activate", "save", "[]", "{}")

        def saved():
            current = list_open_windows().get(window_id)
            return current is None or not current["title"].startswith("*")

        if _wait_until(saved):
            print(f"[auto_close] gedit 저장됨: {file_path}")
        else:
            # 이탈 순간 데몬이 마운트 쓰기를 막으면 여기로 온다.
            # 그래도 닫기는 보낸다 — gedit 가 저장 대화상자를 띄우는 것은 예전과 같다.
            print(f"[auto_close] gedit 저장 확인 안 됨 (쓰기 차단 가능): {file_path}")

    # ④ 그 탭만 닫기
    if not _gedit_call(object_path, "org.gtk.Actions.Activate", "close", "[]", "{}"):
        return False

    # ⑤ 탭이 사라졌는지 본다. 저장 대화상자에 막혔으면 탭이 남아 None 이 된다.
    def after_close():
        if any(w["window_id"] == window_id for w in find_windows_for_file(file_path)):
            return None                                    # 아직 그 파일 탭이 앞에 있다
        return list_open_windows().get(window_id, {"title": ""})   # 창째 사라졌으면 빈 제목

    remaining = _wait_until(after_close)
    if remaining:
        # 마지막 탭이었으면 gedit 는 탭 없는 빈 창(제목 "gedit")을 남긴다 → 그 창만 닫는다.
        # 다른 탭이 남은 창은 제목이 그 탭 이름이라 여기 걸리지 않는다.
        if remaining["title"].strip() == "gedit":
            subprocess.run(["wmctrl", "-ic", window_id],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)

        # ⑥ ① 의 Open 이 gedit 창을 앞으로 끌어왔으니, 사용자가 쓰던 창으로 포커스를 돌려준다.
        #    탭이 남았으면(대화상자) 돌려주지 않는다 — 대화상자가 뒤로 숨는다.
        if previous_active and not _same_window(previous_active, window_id):
            subprocess.run(["wmctrl", "-ia", previous_active],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    return True


def find_opened_window(previous_windows, file_path, launcher_pid, timeout=4):
    """Find the new X11 window most likely created for file_path.

    현재 미사용 — 자동 닫기는 `find_windows_for_file()` 로 바뀌었다.
    """
    if not shutil.which("wmctrl"):
        return None

    deadline = time.monotonic() + timeout
    file_name = os.path.basename(file_path).casefold()
    file_stem = os.path.splitext(file_name)[0]

    while time.monotonic() < deadline:
        current_windows = list_open_windows()
        candidates = [
            window for window_id, window in current_windows.items()
            if window_id not in previous_windows
        ]
        title_matches = [
            window for window in candidates
            if file_name in window["title"].casefold()
            or (file_stem and file_stem in window["title"].casefold())
        ]
        pid_matches = [window for window in candidates if window["pid"] == launcher_pid]

        if len(title_matches) == 1:
            return title_matches[0]
        if len(pid_matches) == 1:
            return pid_matches[0]
        if len(candidates) == 1:
            return candidates[0]
        time.sleep(0.25)

    return None


def open_auto_run_session(file_path, track_window=False):
    """파일을 연다. 창은 잡아두지 않는다 — 닫을 때 파일명으로 다시 찾는다.

    `track_window` 는 옛 호출부 호환용이며 쓰이지 않는다.
    """
    # 마운트 경로로 연다 — 열린 문서의 읽기·쓰기·저장이 데몬 판정과
    # 저장 시 정책 보존(caf_rename, E33)을 탄다. file_path 자체는 백킹 경로(레지스트리 키)다.
    process = subprocess.Popen(["xdg-open", to_view_path(file_path)])
    return {
        "launcher_process": process,
        "window_id": None,
        "window_class": None,
        "window_title": None,
        "file_path": file_path,
    }

UNO_PORT = 2002
_uno_listener_started_at = None    # start_uno_listener 를 마지막으로 부른 시각(monotonic)


def start_uno_listener():
    """LibreOffice 를 UNO 리스너로 띄운다.

    LibreOffice 는 단일 인스턴스라, 먼저 리스너를 열어 두면 이후 `xdg-open` 으로
    연 문서도 같은 인스턴스에 들어와 UNO 로 잡힌다.
    `--headless` 를 쓰면 안 된다 — 그 인스턴스에 붙은 문서는 창이 안 뜬다.
    `--nodefault` 는 리스너만 열고 Start Center 를 띄우지 않는다.
    """
    global _uno_listener_started_at
    if not shutil.which("soffice"):
        return

    # 띄운 직후에는 soffice 는 있는데 포트가 아직 안 열렸다 — keep_uno_listener_alive 가
    # 이 시각을 보고 "리스너 없이 떠 있다" 로 오판하지 않는다
    _uno_listener_started_at = time.monotonic()
    subprocess.Popen(
        ["soffice",
         f"--accept=socket,host=127.0.0.1,port={UNO_PORT};urp;",
         "--norestore", "--nologo", "--nodefault"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def ensure_uno_listener(port=UNO_PORT):
    """리스너가 살아 있으면 그대로, 죽었으면 다시 띄운다.

    마지막 문서를 `doc.close()` 로 닫으면 soffice 가 같이 종료되면서 리스너도
    사라진다. 프로세스 목록을 뒤지는 대신 포트에 직접 붙어 확인한다 —
    soffice 가 살아 있어도 리스너가 없는 경우까지 걸러내기 때문이다.
    """
    probe = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    probe.settimeout(0.3)

    try:
        probe.connect(("127.0.0.1", port))
        return True                 # 살아 있다
    except OSError:
        start_uno_listener()
        time.sleep(2)               # 기동 대기
        return False
    finally:
        probe.close()


# 문서가 열 때 쓴 필터를 못 알아냈을 때만 쓰는 확장자별 기본 필터
DEFAULT_EXPORT_FILTERS = {
    ".pptx": "Impress MS PowerPoint 2007 XML",
    ".docx": "MS Word 2007 XML",
}


def _document_filter_name(doc, file_path):
    """문서를 열 때 쓴 필터 이름. 같은 필터로 저장해야 형식이 안 바뀐다."""
    try:
        for arg in doc.getArgs():                 # 열 때의 MediaDescriptor
            if arg.Name == "FilterName" and arg.Value:
                return arg.Value
    except Exception:
        pass                                      # 못 읽으면 확장자 기본값으로
    return DEFAULT_EXPORT_FILTERS.get(os.path.splitext(file_path)[1].lower())


def _uno_property(uno, name, value):
    prop = uno.createUnoStruct("com.sun.star.beans.PropertyValue")
    prop.Name = name
    prop.Value = value
    return prop


def store_document_to_backing(uno, doc, backing_path):
    """수정된 문서를 백킹 경로에 직접 저장한다.

    문서는 마운트 경로로 열려 있어 doc.store() 는 마운트에 쓴다. 문맥을 벗어난 뒤면
    데몬이 그 쓰기를 막아 저장 대화상자에 걸린다(파일·폴더의 deny/read_only mismatch,
    감지기 정지로 CONTEXT_TIMEOUT). storeToURL 은 문서 위치는 그대로 두고 내용만
    지정한 곳에 쓰므로, 백킹에 쓰면 데몬을 거치지 않는다.
    의도된 우회 — 이탈 후 닫히기 전(최대 10초) 문맥 밖에서 고친 내용도 같이 저장된다.
    """
    props = [_uno_property(uno, "Overwrite", True)]
    filter_name = _document_filter_name(doc, backing_path)
    if filter_name:
        props.append(_uno_property(uno, "FilterName", filter_name))
    doc.storeToURL(uno.systemPathToFileUrl(os.path.abspath(backing_path)), tuple(props))
    doc.setModified(False)                        # 안 지우면 close 때 "저장하시겠습니까?" 가 뜬다


def remove_stale_lock_file(backing_path):
    """문서를 닫은 뒤 남은 LibreOffice 잠금 파일(.~lock.<이름>#)을 백킹에서 지운다.

    마운트로 연 문서는 LO 가 잠금 파일 삭제도 마운트로 하는데, 폴더 deny 를 상속 중이면
    데몬이 막아 남는다 → 다음에 열 때 "사용 중" 대화상자. 문서가 닫혔으니 필요 없는 파일이다.
    """
    lock_path = os.path.join(os.path.dirname(backing_path),
                             f".~lock.{os.path.basename(backing_path)}#")
    try:
        os.remove(lock_path)
        print(f"[auto_close] 잠금 파일 정리: {lock_path}")
    except FileNotFoundError:
        pass                                      # LO 가 이미 지웠다 — 정상
    except OSError as e:
        print(f"[auto_close] 잠금 파일 정리 실패: {lock_path}: {e}")


def save_and_close_libreoffice_document(file_path):
    lower_path = file_path.lower()

    if not (lower_path.endswith(".pptx") or lower_path.endswith(".docx")):
        return False

    # LibreOffice 저장 중 xattr가 사라질 수 있으므로 정책 임시 백업
    policy_xattr = None

    try:
        policy_xattr = os.getxattr(
            file_path,
            "user.cafs.policy"
        )
    except OSError:
        pass

    try:
        # UNO 는 시스템 패키지(python3-uno)라 없는 PC 도 있다. 최상단에서 import 하면
        # 모듈 전체가 ImportError 로 죽어 auto_run 과 팝업까지 못 쓰게 된다.
        import uno

        # 리스너가 죽어 있으면 여기서 되살린다.
        ensure_uno_listener()

        local_ctx = uno.getComponentContext()

        resolver = local_ctx.ServiceManager.createInstanceWithContext(
            "com.sun.star.bridge.UnoUrlResolver",
            local_ctx
        )

        ctx = resolver.resolve(
            "uno:socket,host=127.0.0.1,port=2002;"
            "urp;StarOffice.ComponentContext"
        )

        desktop = ctx.ServiceManager.createInstanceWithContext(
            "com.sun.star.frame.Desktop",
            ctx
        )

        components = desktop.getComponents()
        enum = components.createEnumeration()

        # LibreOffice 가 기억하는 문서 위치는 연 경로(마운트)다. file_path 는 백킹 경로라 바꿔서 비교한다.
        target_path = os.path.realpath(to_view_path(file_path))

        while enum.hasMoreElements():
            doc = enum.nextElement()

            try:
                doc_url = doc.getURL()

                if not doc_url.startswith("file://"):
                    continue

                doc_path = uno.fileUrlToSystemPath(doc_url)
                doc_path = os.path.realpath(doc_path)

                if doc_path != target_path:
                    continue

                # 수정된 경우 자동 저장
                if doc.isModified():
                    print(f"[auto_save] saving to backing: {file_path}")

                    # doc.store() 는 마운트에 써서 이탈 직후면 데몬에 막힌다 — 백킹에 직접 쓴다
                    store_document_to_backing(uno, doc, file_path)

                    print(f"[auto_save] saved: {file_path}")
                    print(
                        f"[auto_save] modified after store: "
                        f"{doc.isModified()}"
                    )
                else:
                    print(f"[auto_save] no changes: {file_path}")

                # LibreOffice 저장 후 정책 xattr 복구
                if policy_xattr is not None:
                    try:
                        restore_policy_xattr(file_path, policy_xattr)

                        print(
                            f"[auto_save] policy restored: {file_path}"
                        )

                    except OSError as e:
                        print(
                            f"[auto_save] xattr restore failed: {e}"
                        )

                # 강제 종료하지 않고 UNO를 이용해 정상 종료
                print(f"[auto_close] UNO closing: {file_path}")

                doc.close(True)

                print(f"[auto_close] UNO closed: {file_path}")

                # 마운트로 연 문서의 잠금 파일은 데몬에 막혀 남을 수 있다 — 백킹에서 정리
                remove_stale_lock_file(file_path)

                return True

            except Exception as e:
                print(
                    f"[auto_save/close document failed] "
                    f"{file_path}: {e}"
                )
                return False

        print(
            f"[auto_save] LibreOffice document not found: {file_path}"
        )
        return False

    except Exception as e:
        print(
            f"[auto_save/close connection failed] "
            f"{file_path}: {e}"
        )
        return False

# UNO 저장·닫기를 기다리는 최대 시간. 넘으면 대화상자에 막힌 것으로 보고 포기한다
# (큰 pptx 저장 시간 기준. 우분투에서 너무 짧으면 늘린다)
UNO_CLOSE_TIMEOUT_SEC = 15
_stuck_uno_worker = None      # 시간 안에 안 끝난 UNO 작업자 — 살아 있는 동안 UNO 를 다시 안 부른다

# UNO 를 부르는 스레드가 둘이다(auto_run 감시·deny 닫기 감시). 같은 LO 에 동시에 붙거나
# 같은 문서를 두 경로가 함께 닫지 않게, 그리고 _stuck_uno_worker 를 같이 고치지 않게 묶는다.
UNO_LOCK = threading.Lock()


def _run_uno_job(job, timeout, label, target=""):
    """UNO 작업 하나를 시간 제한 작업자 스레드로 돌린다. (끝났는가, 결과) 를 돌려준다.

    UNO 호출에는 타임아웃이 없어, LO 에 모달 대화상자가 떠 있으면 부른 스레드가 영영
    멈춘다. 파이썬은 스레드를 강제로 못 죽이므로 막힌 작업자는 남는다 — 그동안은 새 UNO
    호출을 하지 않는다(같은 곳에 또 걸려 스레드가 쌓인다).
    작업 안에서 난 예외는 로그만 남기고 결과 None 으로 돌려준다.
    """
    global _stuck_uno_worker
    if not UNO_LOCK.acquire(timeout=timeout):
        print(f"[{label}] 다른 UNO 작업이 끝나지 않았다 — 이번에는 건너뛴다: {target}")
        return False, None
    try:
        if _stuck_uno_worker is not None and _stuck_uno_worker.is_alive():
            print(f"[{label}] 이전 UNO 작업이 아직 막혀 있다 — UNO 를 건너뛴다: {target}")
            return False, None
        _stuck_uno_worker = None                  # 끝났으면 다시 UNO 를 쓴다

        result = {"value": None}

        def work():
            try:
                result["value"] = job()
            except Exception as e:                # import uno 실패·연결 실패 등
                print(f"[{label}] UNO 작업 실패: {target}: {e}")

        worker = threading.Thread(target=work, daemon=True)   # daemon — 프로그램 종료를 막지 않게
        worker.start()
        worker.join(timeout)
        if worker.is_alive():
            _stuck_uno_worker = worker
            print(f"[{label}] UNO 응답 없음({timeout}초) — "
                  f"대화상자에 막힌 것으로 본다: {target}")
            return False, None
        return True, result["value"]
    finally:
        UNO_LOCK.release()


def _save_and_close_with_timeout(file_path):
    """UNO 저장·닫기를 별도 스레드로 돌리고 시간 안에 끝나지 않으면 포기한다.

    막히면 False — 호출자(auto_close)는 wmctrl 폴백으로 넘어간다.
    """
    done, ok = _run_uno_job(lambda: save_and_close_libreoffice_document(file_path),
                            UNO_CLOSE_TIMEOUT_SEC, "auto_close", file_path)
    return bool(done and ok)


def close_auto_run_process(registry_obj, registry_key):
    policy = registry_obj.registry.get(registry_key, {})
    file_path = policy.get("file_path", registry_key)

    # PPTX / DOCX는 LibreOffice UNO로 저장 후 정상 종료
    lower_path = file_path.lower()

    if lower_path.endswith(".pptx") or lower_path.endswith(".docx"):
        # 대화상자에 막혀도 감시 루프가 멈추지 않게 시간 제한을 둔다
        success = _save_and_close_with_timeout(file_path)

        if success:
            # 기존 세션 정보만 제거
            registry_obj.processes.pop(registry_key, None)

            print(
                f"[auto_close] LibreOffice document handled by UNO: "
                f"{file_path}"
            )

            # 아래 기존 강제 종료 코드로 내려가지 않음
            return

        print(
            f"[auto_close] UNO failed, using fallback: {file_path}"
        )

    # gedit 는 그 파일 탭만 저장 후 닫는다 — 창을 통째로 닫으면 다른 탭까지 닫힌다
    if close_gedit_tab(file_path):
        registry_obj.processes.pop(registry_key, None)
        # 닫혔는지는 제목으로 본다. 저장 대화상자에 막히면 탭이 남는다.
        if _wait_until(lambda: not find_windows_for_file(file_path), timeout=1.0):
            print(f"[auto_close] gedit 탭 닫음: {file_path}")
        else:
            print(f"[auto_close] 닫히지 않았다 — gedit 탭이 남음 "
                  f"(저장 대화상자로 막혔을 수 있다): {file_path}")
        return

    # PDF / TXT 또는 UNO 실패 시 기존 방식
    session = registry_obj.processes.pop(registry_key, None)

    # ↓ 여기부터 원래 있던 종료 로직
    if isinstance(session, dict):
        process = session.get("launcher_process")
    else:
        process = session

    # 열 때 잡아둔 창 ID 는 믿을 수 없다(로고 창·창 재사용).
    # 닫을 때 파일명으로 창을 다시 찾는다.
    targets = find_windows_for_file(file_path)
    for window in targets:
        subprocess.run(
            ["wmctrl", "-ic", window["window_id"]],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )

    # `wmctrl -ic` 는 × 버튼과 같아 저장 대화상자에 막힐 수 있다.
    # 반환값이 아니라 창이 실제로 사라졌는지로 판정한다.
    remaining = targets
    for _ in range(3):
        if not remaining:
            break
        time.sleep(0.3)
        remaining = find_windows_for_file(file_path)

    # 런처(xdg-open)는 보통 이미 끝나 있다.
    if process and process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            process.kill()

    # `pkill -f <경로>` 폴백은 두지 않는다 — LibreOffice 는 문서 여러 개를 한
    # 프로세스가 들고 있어 사용자가 따로 열어둔 문서까지 죽는다.
    if not targets:
        print(f"[auto_close] 창을 찾지 못했다 (이미 닫혔거나 제목이 다르다): {file_path}")
    elif remaining:
        print(f"[auto_close] 닫히지 않았다 — 창 {len(remaining)}개 남음 "
              f"(저장 대화상자로 막혔을 수 있다): {file_path}")
    else:
        print(f"[auto_close] closed {len(targets)} window(s): {file_path}")


# ===========================================================================
# deny 시 사용자가 직접 연 창 닫기 (H24·H25)
#
# deny 는 열기·읽기를 막지만, LibreOffice·gedit 는 문서를 메모리에 올려 쓰므로 이미 열린
# 창에는 내용이 남는다. 그래서 5초마다:
#   ① 열린 문서 찾기   LO = UNO 문서 목록, gedit = 창 제목
#   ② 판정            그 문서의 마운트 경로를 open() 해 보고 데몬의 대답을 그대로 쓴다
#                     (정책 평가를 여기서 다시 만들지 않는다 — 판정 사본이 늘어난다)
#   ③ 확인            2회 연속 deny 면 닫는다(1회차에 경고 팝업)
#   ④ 닫기            LO = 백킹에 저장 후 닫기(auto_close 와 같은 코드)
#                     gedit = 저장 없이 그 탭만 닫기, 수정된 탭이면 gedit 를 끈다
#                     (deny 면 마운트 쓰기가 막혀 gedit 는 저장할 수 없다 — 2026-10-27 결정)
# 계획: plans/PLAN_deny시_열린창_닫기_2026-10-18.md
# ===========================================================================

DENY_CLOSE_INTERVAL_SEC = 5        # 탐침 주기
DENY_CLOSE_CONSECUTIVE = 2         # 이만큼 연속 deny 면 닫는다 → deny 후 5~10초
PROBE_TIMEOUT_SEC = 2              # 탐침 open 을 기다리는 최대 시간(데몬이 -s 라 멈추면 영영 블록)
UNO_LIST_TIMEOUT_SEC = 5           # UNO 문서 나열을 기다리는 최대 시간
DENY_CLOSE_LO_EXTS = (".pptx", ".docx")   # 백킹 저장 경로가 검증된 형식만
DENY_CLOSE_WARNING_OP = "DENY_CLOSE_WARNING"   # 경고 팝업을 tk 스레드로 넘길 때 쓰는 opcode
GEDIT_KILL_WAIT_SEC = 1.0          # SIGTERM 뒤 SIGKILL 까지 기다리는 시간
UNO_LISTENER_START_GRACE_SEC = 30  # 리스너를 띄운 뒤 포트가 열릴 때까지 봐주는 시간(콜드 기동이 20초 남짓)

_stuck_probe_worker = None         # 시간 안에 안 끝난 탐침 — 살아 있는 동안 탐침을 건너뛴다

# 닫는 중(연속 deny 1회 이상)인 문서의 FUSE 경로("/a/b.docx"). 탐침 open 이 거부되면
# 데몬이 ACCESS DENIED 팝업을 보내는데, 그 경로면 버린다 — 경고 팝업이 따로 뜬다.
_deny_close_paths = set()
_deny_close_paths_lock = threading.Lock()

_listener_note = None              # 리스너 상태 로그를 바뀔 때만 찍으려고 들고 있다

# --- 아무 앱이나 닫기 (plans/PLAN_deny닫기_pid추적_2026-11-01.md) -----------
# 데몬이 open 성공마다 "OPENED:<pid>" + 경로를 보낸다 → 경로별로 연 프로세스를 적어 두고,
# 그 경로가 deny 되면 그 프로세스의 창을 닫는다. LO·gedit 는 위 경로가 따로 닫는다.
OPENED_PREFIX = "OPENED:"          # 데몬 open_notify() 의 opcode 머리 — 뒤는 요청자 pid(스레드 id 일 수 있다)
OPENED_TABLE_MAX = 256             # 기억하는 경로 수 — 넘으면 오래된 것부터 버린다
# 이름(comm)에 이 문자열이 들어간 프로세스는 표에 안 적는다
#   nautilus = 썸네일·미리보기로 열어도 파일 관리자 창을 닫으면 안 된다
#   soffice·gedit = 위 LO·gedit 경로가 따로 닫는다
# 창 없는 프로세스(썸네일러·tracker·cat 등)는 적혀도 닫을 창이 없어 건너뛰므로 넣지 않는다
OPENED_SKIP_COMMS = ("nautilus", "soffice", "gedit")
PID_WINDOW_CLOSE_WAIT_SEC = 2.0    # wmctrl 로 닫은 창이 사라지길 기다리는 시간 — 넘으면 프로세스를 끈다

# 경로 → {프로세스 id: 프로세스 이름}. 앱이 파일을 닫아도(release) 지우지 않는다 —
# 대부분 앱은 읽자마자 fd 를 닫고 화면에는 계속 보여 준다. 지우는 때는 셋뿐:
# 그 프로세스가 죽었을 때, deny 닫기로 닫은 뒤, 상한을 넘어 밀려날 때
_opened = collections.OrderedDict()
_opened_lock = threading.Lock()    # 수신 스레드가 쓰고 deny 닫기 스레드가 읽는다


# --- ① 열린 문서 찾기: LibreOffice -----------------------------------------
def _uno_port_open(port=UNO_PORT):
    """UNO 리스너 포트에 붙을 수 있나."""
    probe = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    probe.settimeout(0.3)
    try:
        probe.connect(("127.0.0.1", port))
        return True
    except OSError:
        return False
    finally:
        probe.close()


def _soffice_running():
    """soffice 프로세스가 떠 있나. pgrep 이 없으면 떠 있다고 본다(괜히 새로 띄우지 않게)."""
    if not shutil.which("pgrep"):
        return True
    return _run_quiet(["pgrep", "-u", str(os.getuid()), "-x", "soffice.bin"]) is not None


def keep_uno_listener_alive():
    """리스너가 없고 soffice 도 없으면 리스너를 다시 띄운다.

    마지막 문서를 닫으면 soffice 와 리스너가 같이 사라진다. 그 뒤 사용자가 문서를 열면
    리스너 없는 soffice 가 떠서 UNO 로 못 닫는다 — 미리 띄워 둬야 그 인스턴스로 들어온다.
    soffice 가 리스너 없이 떠 있으면(사용자가 LO 를 먼저 띄움) 손대지 않는다 — 기존 한계.
    """
    global _listener_note
    if _uno_port_open():
        _listener_note = None
        return
    if _soffice_running():
        # 방금 우리가 띄운 soffice 가 아직 포트를 못 연 것 — 기다린다(시작 직후·재기동 직후)
        started = _uno_listener_started_at
        if started is not None and time.monotonic() - started < UNO_LISTENER_START_GRACE_SEC:
            return
        if _listener_note != "no_listener":
            print("[deny_close] soffice 가 리스너 없이 떠 있다 — LibreOffice 문서는 닫지 못한다")
            _listener_note = "no_listener"
        return
    if not shutil.which("soffice"):
        return
    print("[deny_close] UNO 리스너를 다시 띄운다")
    _listener_note = "restarted"
    start_uno_listener()


def _uno_list_document_paths():
    """UNO 로 LO 에 열린 문서의 파일 경로 목록을 받는다. UNO_LOCK 안에서만 부른다."""
    import uno     # python3-uno 가 없는 PC 에서도 모듈 전체가 죽지 않게 함수 안에서

    local_ctx = uno.getComponentContext()
    resolver = local_ctx.ServiceManager.createInstanceWithContext(
        "com.sun.star.bridge.UnoUrlResolver", local_ctx)
    ctx = resolver.resolve(
        f"uno:socket,host=127.0.0.1,port={UNO_PORT};urp;StarOffice.ComponentContext")
    desktop = ctx.ServiceManager.createInstanceWithContext("com.sun.star.frame.Desktop", ctx)

    paths = []
    enum = desktop.getComponents().createEnumeration()
    while enum.hasMoreElements():
        doc = enum.nextElement()
        try:
            url = doc.getURL()                    # 문서가 아닌 컴포넌트(시작 센터 등)는 없거나 빈 값
        except Exception:
            continue
        if url and url.startswith("file://"):
            paths.append(uno.fileUrlToSystemPath(url))
    return paths


def list_libreoffice_mount_documents():
    """LO 에 열린 문서 중 마운트 아래 문서 목록.

    .pptx/.docx 는 "lo"(백킹에 저장 후 닫기), 그 밖의 형식(xlsx·odt 등)은 "lo_nosave"(저장 없이 닫기).
    리스너가 없으면 빈 목록 — 여기서 LO 를 띄우지 않는다(keep_uno_listener_alive 가 한다).
    """
    if not VIEW_ROOT or not _uno_port_open():
        return []
    done, paths = _run_uno_job(_uno_list_document_paths, UNO_LIST_TIMEOUT_SEC, "deny_close")
    if not done or not paths:
        return []

    documents = []
    for view_path in paths:
        # realpath 는 쓰지 않는다 — 마운트에 lstat 을 보내 hide 경로에서 판정이 섞인다
        view_path = os.path.abspath(view_path)
        if view_path.lower().endswith(DENY_CLOSE_LO_EXTS):    # pptx·docx 라면
            app = "lo"                                        # 백킹에 저장 후 닫는다
        else:                                                 # 저장 경로가 검증 안 된 형식이라면
            app = "lo_nosave"                                 # 저장 없이 닫는다
        backing_path = to_backing_path(view_path)
        if backing_path:                                      # 마운트 밖 문서는 to_backing_path 가 None
            documents.append({"app": app, "view_path": view_path,
                              "backing_path": backing_path})
    return documents


def close_libreoffice_without_save(view_path, backing_path):
    """LO 문서를 저장 없이 닫는다 — 백킹 저장이 검증 안 된 형식(xlsx·odt 등)용. UNO_LOCK 안에서만 부른다."""
    import uno                                                # python3-uno 없는 PC 에서도 모듈이 안 죽게

    local_ctx = uno.getComponentContext()
    resolver = local_ctx.ServiceManager.createInstanceWithContext(
        "com.sun.star.bridge.UnoUrlResolver", local_ctx)
    ctx = resolver.resolve(
        f"uno:socket,host=127.0.0.1,port={UNO_PORT};urp;StarOffice.ComponentContext")
    desktop = ctx.ServiceManager.createInstanceWithContext("com.sun.star.frame.Desktop", ctx)

    enum = desktop.getComponents().createEnumeration()
    while enum.hasMoreElements():                             # 열린 LO 문서를 하나씩 보며
        doc = enum.nextElement()
        try:
            url = doc.getURL()                                # 시작 센터 등은 URL 이 없다
        except Exception:
            continue
        if not url or not url.startswith("file://"):
            continue
        if os.path.abspath(uno.fileUrlToSystemPath(url)) != view_path:   # 그 파일인 문서 찾기
            continue
        doc.setModified(False)                                # 안 지우면 "저장하시겠습니까?" 에 막힌다
        doc.close(True)                                       # 저장 없이 닫기
        remove_stale_lock_file(backing_path)                  # 데몬에 막혀 남은 .~lock 정리
        return True
    return False                                              # 그새 사용자가 닫았다면


# --- ① 열린 문서 찾기: gedit -----------------------------------------------
# gedit 41 set_title() 이 만드는 창 제목:
#   [*]이름[ [읽기 전용]] (디렉터리) - gedit       디렉터리가 없으면 " (디렉터리)" 가 빠진다
#   - "*" 는 저장 안 한 변경, "[...]" 는 읽기 전용 표시(번역된다)
#   - 디렉터리는 길면 가운데가 "…" 로 잘리고(최소 20자), 홈은 "~" 로 줄인다
#   - 이름이 100자를 넘으면 이름이 잘리고 디렉터리가 빠진다
#   - 문서가 없는 빈 창은 제목이 "gedit" 뿐이다
GEDIT_TITLE_RE = re.compile(
    # 디렉터리에 괄호를 허용하지 않는다 — 허용하면 "a (1).txt (/tmp)" 의 이름이 "a" 로 잘린다
    r"^(?P<modified>\*?)(?P<name>.+?)(?: \[[^\]]+\])?(?: \((?P<directory>[^()]+)\))? - gedit$")
GEDIT_ELLIPSIS = "…"          # "…"


def _parse_gedit_title(title):
    """gedit 창 제목 → (이름, 디렉터리 또는 None, 수정됨). gedit 문서 창이 아니면 None."""
    match = GEDIT_TITLE_RE.match(title or "")
    if not match:
        return None                               # 빈 창("gedit")·다른 형식
    return match.group("name"), match.group("directory"), bool(match.group("modified"))


def _display_directory(directory):
    """gedit 가 제목에 쓰는 꼴로 디렉터리를 바꾼다(홈 → "~")."""
    home = os.path.expanduser("~")
    if directory == home or directory.startswith(home + os.sep):
        return "~" + directory[len(home):]
    return directory


def _resolve_gedit_view_path(name, directory):
    """제목의 이름·디렉터리로 마운트 경로를 하나로 정한다. 못 정하면 None.

    디렉터리가 온전하면 그대로 붙인다. 잘렸거나 없으면 백킹에서 같은 이름을 찾고,
    잘린 디렉터리의 앞·뒤 조각과 맞는 것만 남겨 **하나뿐일 때만** 쓴다 —
    엉뚱한 파일로 판정하면 열린 창을 잘못 닫는다.
    """
    if not VIEW_ROOT or GEDIT_ELLIPSIS in name:
        return None                               # 이름이 잘리면 찾을 근거가 없다
    view_root = os.path.abspath(VIEW_ROOT)

    if directory and GEDIT_ELLIPSIS not in directory:
        path = os.path.abspath(os.path.join(os.path.expanduser(directory), name))
        if path.startswith(view_root + os.sep):
            return path
        return None                               # 마운트 밖 파일 — 대상 아님

    prefix = suffix = None
    if directory:
        prefix, suffix = directory.split(GEDIT_ELLIPSIS, 1)

    candidates = []
    backing_root = os.path.abspath(MOUNT_POINT)
    for current, _dirs, files in os.walk(backing_root):
        if name not in files:
            continue
        view_dir = os.path.normpath(os.path.join(view_root, os.path.relpath(current, backing_root)))
        shown = _display_directory(view_dir)
        if prefix is not None and not (shown.startswith(prefix) and shown.endswith(suffix)):
            continue
        candidates.append(os.path.join(view_dir, name))
        if len(candidates) > 1:
            return None                           # 둘 이상 — 어느 것인지 모른다
    return candidates[0] if candidates else None


def list_gedit_mount_documents():
    """gedit 창마다 앞에 보이는 탭이 마운트 아래 파일이면 그 정보.

    뒤 탭은 제목에 안 나와 못 찾는다 — 화면에도 안 보인다. 사용자가 그 탭으로 바꾸면
    앞 탭이 되어 다음 주기에 찾힌다.
    """
    if not VIEW_ROOT or not shutil.which("wmctrl"):
        return []
    documents = []
    for window in list_open_windows().values():
        if not _is_gedit_window(window):
            continue
        parsed = _parse_gedit_title(window["title"])
        if not parsed:
            continue
        name, directory, modified = parsed
        view_path = _resolve_gedit_view_path(name, directory)
        if not view_path:
            continue
        documents.append({"app": "gedit", "view_path": view_path,
                          "backing_path": to_backing_path(view_path),
                          "window_id": window["window_id"], "pid": window.get("pid"),
                          "name": name, "modified": modified})
    return documents


# --- ② 판정: 데몬에게 묻는다 ----------------------------------------------
def _open_errno(view_path):
    """마운트 경로를 읽기로 열어 보고 바로 닫는다. 성공이면 0, 실패면 errno."""
    try:
        fd = os.open(view_path, os.O_RDONLY | os.O_NONBLOCK)
    except OSError as e:
        return e.errno
    os.close(fd)
    return 0


def probe_mount_access(view_path, backing_path):
    """데몬 판정을 그대로 받아 온다.

    "allow"   열렸다 (read_only 포함 — 보는 것은 허용이다)
    "deny"    EACCES = deny 또는 CONTEXT_TIMEOUT / ENOENT 인데 백킹엔 있음 = deny+hide
    "gone"    ENOENT 이고 백킹에도 없음 = 실제로 지워지거나 옮겨짐
    "unknown" 시간 초과·그 밖의 오류 — 판단하지 않는다
    """
    global _stuck_probe_worker
    if _stuck_probe_worker is not None and _stuck_probe_worker.is_alive():
        return "unknown"                          # 데몬이 아직 이전 탐침에 답하지 않았다
    _stuck_probe_worker = None

    result = {"errno": None}

    def work():
        result["errno"] = _open_errno(view_path)

    worker = threading.Thread(target=work, daemon=True)
    worker.start()
    worker.join(PROBE_TIMEOUT_SEC)
    if worker.is_alive():
        _stuck_probe_worker = worker
        print(f"[deny_close] 탐침 시간 초과({PROBE_TIMEOUT_SEC}초) — 데몬 응답 없음: {view_path}")
        return "unknown"

    code = result["errno"]
    if code == 0:
        return "allow"
    if code in (errno.EACCES, errno.EPERM):
        return "deny"
    if code == errno.ENOENT:
        return "deny" if backing_path and os.path.exists(backing_path) else "gone"
    return "unknown"


# --- ③ 확인: 2회 연속 ------------------------------------------------------
def _deny_close_tick(state, verdicts):
    """한 주기의 판정을 반영한다(순수 함수 — 테스트하려고 떼어 냈다).

    state    {문서 키: 연속 deny 횟수}. 이 함수가 고친다.
    verdicts {문서 키: probe_mount_access() 결과} — 지금 열려 있는 문서 전부
    반환     (경고할 키, 닫을 키, 취소된 키)
    """
    warn, close, cancel = [], [], []
    for key, verdict in verdicts.items():
        count = state.get(key, 0)
        if verdict == "deny":
            count += 1
            if count >= DENY_CLOSE_CONSECUTIVE:
                close.append(key)
                state.pop(key, None)              # 닫기에 실패하면 다음 주기에 처음부터 센다
            else:
                state[key] = count
                if count == 1:
                    warn.append(key)
        elif verdict in ("allow", "gone"):
            if count:
                cancel.append(key)
            state.pop(key, None)
        # "unknown" — 횟수 그대로. 판단 못 한 주기로 닫지도 풀지도 않는다

    for key in list(state):                       # 사용자가 그새 닫은 문서는 잊는다
        if key not in verdicts:
            state.pop(key)
    return warn, close, cancel


# --- ④ 닫기 ----------------------------------------------------------------
def _pid_is_gedit(pid):
    """pid 가 gedit 인가 — 창 pid 가 재사용됐으면 엉뚱한 프로세스를 죽이게 된다."""
    try:
        with open(f"/proc/{pid}/comm", encoding="utf-8") as f:
            return "gedit" in f.read().strip().casefold()
    except OSError:
        return False


def _terminate_gedit(pid, label):
    """gedit 프로세스를 끈다 — SIGTERM, 안 죽으면 SIGKILL. 다른 탭·창도 같이 닫힌다."""
    if not pid or not _pid_is_gedit(pid):
        print(f"[deny_close] gedit pid 를 확인하지 못해 끄지 않았다: {label}")
        return False
    try:
        os.kill(pid, signal.SIGTERM)
        deadline = time.monotonic() + GEDIT_KILL_WAIT_SEC
        while time.monotonic() < deadline:
            time.sleep(0.1)
            os.kill(pid, 0)                       # 살아 있나 — 죽었으면 ProcessLookupError
        os.kill(pid, signal.SIGKILL)
    except ProcessLookupError:
        pass                                      # 이미 끝났다
    except PermissionError as e:
        print(f"[deny_close] gedit 를 끄지 못했다: {label}: {e}")
        return False
    print(f"[deny_close] gedit 종료(저장 안 함 — 같은 gedit 의 다른 탭도 닫힘): {label}")
    return True


def close_gedit_denied(document):
    """deny 걸린 gedit 탭을 저장 없이 닫는다. 수정된 탭이면 gedit 를 끈다.

    그 탭은 창의 앞 탭으로 찾았으므로 Open 으로 전환하지 않고 바로 close 한다
    (deny 중에 Open 을 부르면 gedit 가 파일을 다시 읽으려다 오류 탭을 만들 수 있다).
    """
    window_id, name = document["window_id"], document["name"]

    # 닫기 직전 제목을 다시 본다 — 그 사이 사용자가 탭을 바꿨으면 다른 탭을 닫게 된다
    current = list_open_windows().get(window_id)
    parsed = _parse_gedit_title(current["title"]) if current else None
    if not parsed or parsed[0] != name:
        print(f"[deny_close] gedit 앞 탭이 바뀌었다 — 이번에는 건너뛴다: {document['view_path']}")
        return False
    if parsed[2]:                                 # 수정됨 — deny 라 저장할 수 없다
        return _terminate_gedit(document.get("pid"), document["view_path"])

    object_path = _gedit_object_path(window_id)
    if not object_path or not _gedit_call(object_path, "org.gtk.Actions.Activate",
                                          "close", "[]", "{}"):
        print(f"[deny_close] gedit 탭 닫기 요청 실패 — gedit 를 끈다: {document['view_path']}")
        return _terminate_gedit(document.get("pid"), document["view_path"])

    def after_close():
        window = list_open_windows().get(window_id)
        if window is None:
            return {"title": ""}                  # 창째 사라졌다
        now = _parse_gedit_title(window["title"])
        return None if now and now[0] == name else window

    remaining = _wait_until(after_close)
    if not remaining:
        print(f"[deny_close] gedit 탭이 안 닫혔다 — gedit 를 끈다: {document['view_path']}")
        return _terminate_gedit(document.get("pid"), document["view_path"])
    if remaining["title"].strip() == "gedit":     # 마지막 탭이었다 — 남은 빈 창을 닫는다
        subprocess.run(["wmctrl", "-ic", window_id],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    print(f"[deny_close] gedit 탭 닫음(저장 안 함): {document['view_path']}")
    return True


# --- 아무 앱이나: 연 파일 표 ------------------------------------------------
def _process_of(pid):
    """스레드 id 일 수도 있는 pid → (프로세스 id, 프로세스 이름). 이미 끝났으면 (None, None).

    파일을 연 스레드는 금방 끝나므로 받는 즉시 부른다(2026-11-02 우분투 확인 — eog·evince 는
    작업 스레드로 연다). /proc/<tid>/status 는 /proc 목록에 안 보여도 읽힌다."""
    try:
        with open(f"/proc/{pid}/status", encoding="utf-8") as f:                    # 스레드여도 열린다
            tgid = next(int(line.split()[1]) for line in f if line.startswith("Tgid:"))  # 소속 프로세스 id 찾기
        with open(f"/proc/{tgid}/comm", encoding="utf-8") as f:                     # 스레드 이름이 아닌 프로세스 이름
            return tgid, f.read().strip()
    except (OSError, StopIteration, ValueError, IndexError):                        # 이미 끝났거나 형식이 다르면
        return None, None


def record_open(pid_text, fuse_path):
    """데몬의 OPENED 알림을 표에 적는다."""
    if not VIEW_ROOT or not pid_text.isdigit():               # 마운트 모르거나 pid 가 숫자가 아니면 무시
        return
    tgid, comm = _process_of(int(pid_text))                   # 스레드 id → 창을 가진 프로세스 id
    if tgid is None or tgid == os.getpid():                   # 이미 끝났거나, 우리 탐침이 연 것이면 무시
        return
    if any(skip in comm.casefold() for skip in OPENED_SKIP_COMMS):   # 파일 관리자·LO·gedit 라면 무시
        return
    view_path = os.path.join(os.path.abspath(VIEW_ROOT), fuse_path.lstrip("/"))  # "/a/b.png" → 마운트 경로
    with _opened_lock:
        entry = _opened.pop(view_path, {})                    # 있던 것을 빼서 다시 넣어 "최근" 으로 올린다
        entry[tgid] = comm                                    # 같은 프로세스면 덮어쓴다(중복 정리)
        _opened[view_path] = entry
        while len(_opened) > OPENED_TABLE_MAX:                # 상한을 넘으면
            _opened.popitem(last=False)                       # 가장 오래된 경로부터 버린다


def _pid_alive_as(pid, comm):
    """pid 가 아직 같은 프로그램인가 — pid 가 재사용됐으면 엉뚱한 프로세스를 끄게 된다."""
    try:
        with open(f"/proc/{pid}/comm", encoding="utf-8") as f:
            return f.read().strip() == comm                   # 살아 있고 이름도 같으면 참
    except OSError:                                           # 죽었으면
        return False


def list_pid_documents():
    """표에 있는 경로들 — 그 경로를 연 프로세스가 아직 살아 있는 것만."""
    documents = []
    with _opened_lock:
        for view_path in list(_opened):
            alive = {pid: comm for pid, comm in _opened[view_path].items()
                     if _pid_alive_as(pid, comm)}             # 살아 있는 프로세스만 남기기
            if not alive:                                     # 연 프로세스가 다 끝났으면
                del _opened[view_path]                        # 그 경로는 잊는다
                continue
            _opened[view_path] = alive
            documents.append({"app": "pid", "view_path": view_path,
                              "backing_path": to_backing_path(view_path),  # 탐침의 deny+hide 판정용
                              "pids": dict(alive)})
    return documents


def _terminate_pid(pid, comm, label):
    """프로세스를 끈다 — SIGTERM, 안 죽으면 SIGKILL. 끄기 직전 이름을 다시 확인한다."""
    if not _pid_alive_as(pid, comm):                          # 이미 끝났거나 다른 프로그램이 됐으면 안 끈다
        return False
    try:
        os.kill(pid, signal.SIGTERM)                          # 먼저 점잖게 끄기
        deadline = time.monotonic() + GEDIT_KILL_WAIT_SEC
        while time.monotonic() < deadline:
            time.sleep(0.1)
            os.kill(pid, 0)                                   # 살아 있나 — 죽었으면 ProcessLookupError
        os.kill(pid, signal.SIGKILL)                          # 1초 안에 안 죽으면 강제로
    except ProcessLookupError:                                # 끝났다 — 정상
        pass
    except PermissionError as e:                              # 남의 계정 프로세스라면
        print(f"[deny_close] {comm}(pid={pid}) 를 끄지 못했다: {label}: {e}")
        return False
    print(f"[deny_close] {comm}(pid={pid}) 종료 — 창이 안 닫혀서: {label}")
    return True


def close_pid_windows(document):
    """그 파일을 연 프로세스의 창을 전부 닫는다(무관한 창도 같이 — 2026-11-01 결정).

    창이 없는 프로세스(cat·cp·썸네일러 등)는 건드리지 않는다. 2초 안에 안 닫히면 프로세스를 끈다."""
    label = document["view_path"]
    for pid, comm in document["pids"].items():
        if not _pid_alive_as(pid, comm):                      # 그새 끝났거나 pid 가 재사용됐으면 건너뛰기
            continue
        window_ids = [w["window_id"] for w in list_open_windows().values()
                      if w.get("pid") == pid]                 # 이 프로세스가 가진 창 찾기
        if not window_ids:                                    # 창 없는 프로세스라면 건드리지 않는다
            continue
        for window_id in window_ids:
            subprocess.run(["wmctrl", "-ic", window_id],      # 창마다 닫기 요청(앱의 X 버튼과 같다)
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
        deadline = time.monotonic() + PID_WINDOW_CLOSE_WAIT_SEC
        while time.monotonic() < deadline:                    # 창이 다 사라질 때까지 기다리기
            if not any(w in list_open_windows() for w in window_ids):
                print(f"[deny_close] {comm}(pid={pid}) 창 {len(window_ids)}개 닫음: {label}")
                break
            time.sleep(0.2)
        else:                                                 # 2초 안에 안 닫혔다면(저장 대화상자 등)
            _terminate_pid(pid, comm, label)                  # 프로세스를 끈다
    with _opened_lock:
        _opened.pop(label, None)                              # 닫았으니 잊는다 — 다시 열면 다시 적힌다
    return True


def close_denied_document(document):
    """앱에 맞는 방식으로 닫는다."""
    if document["app"] == "pid":                              # 표로 찾은 일반 앱이라면
        return close_pid_windows(document)
    if document["app"] == "lo_nosave":                        # 저장 경로 미검증 LO 형식이라면
        done, ok = _run_uno_job(
            lambda: close_libreoffice_without_save(document["view_path"], document["backing_path"]),
            UNO_CLOSE_TIMEOUT_SEC, "deny_close", document["view_path"])   # 대화상자에 막혀도 15초면 포기
        if done and ok:
            print(f"[deny_close] LibreOffice 저장 없이 닫음: {document['view_path']}")
            return True
        print(f"[deny_close] LibreOffice 닫지 못함 — 다음 주기에 다시: {document['view_path']}")
        return False
    if document["app"] == "lo":
        # 백킹에 저장 후 닫기 — auto_close 와 같은 코드. 정책 복구·잠금 파일 정리도 한다
        if _save_and_close_with_timeout(document["backing_path"]):
            print(f"[deny_close] LibreOffice 저장 후 닫음: {document['view_path']}")
            return True
        print(f"[deny_close] LibreOffice 닫지 못함(UNO 실패) — 다음 주기에 다시: "
              f"{document['view_path']}")
        return False
    return close_gedit_denied(document)


# --- 한 주기 ---------------------------------------------------------------
def _fuse_path(view_path):
    """마운트 경로 → 데몬이 팝업에 싣는 경로("/a/b.docx")."""
    return "/" + os.path.relpath(view_path, os.path.abspath(VIEW_ROOT))


def _popup_suppressed(target_path):
    """닫는 중인 문서에 대한 ACCESS DENIED 팝업인가 — 탐침이 만든 것이다."""
    with _deny_close_paths_lock:
        return target_path in _deny_close_paths


def deny_close_once(registry_obj, state):
    """deny 닫기 한 주기. state 는 _deny_close_tick 의 연속 횟수 표."""
    keep_uno_listener_alive()
    documents = list_libreoffice_mount_documents() + list_gedit_mount_documents()
    known = {doc["view_path"] for doc in documents}           # LO·gedit 경로가 이미 찾은 문서
    documents += [doc for doc in list_pid_documents()
                  if doc["view_path"] not in known]           # 그 밖의 앱이 연 문서 더하기

    # auto_run+auto_close 로 연 문서는 기존 경로(_monitor_tick)가 닫는다
    managed = {policy.get("file_path")
               for key, policy in list(registry_obj.registry.items())
               if key in registry_obj.processes}
    by_key = {(doc["app"], doc["view_path"]): doc
              for doc in documents if doc["backing_path"] not in managed}

    # 탐침 전에 먼저 거를 목록에 넣는다 — 첫 deny 탐침이 만든 팝업이 아래 갱신보다
    # 먼저 check_queue 에 잡히면 경고 팝업과 ACCESS DENIED 가 같이 뜬다
    with _deny_close_paths_lock:
        _deny_close_paths.update(_fuse_path(key[1]) for key in by_key)

    verdicts = {key: probe_mount_access(doc["view_path"], doc["backing_path"])
                for key, doc in by_key.items()}
    warn, close, cancel = _deny_close_tick(state, verdicts)

    # 1회차 이상 deny 이거나 지금 닫는 문서만 남긴다 — 탐침이 만든 팝업을 버린다
    with _deny_close_paths_lock:
        _deny_close_paths.clear()
        _deny_close_paths.update(_fuse_path(key[1]) for key in list(state) + close)

    for key in warn:
        print(f"[deny_close] deny 1/{DENY_CLOSE_CONSECUTIVE} — 곧 닫는다: {key[1]}")
        msg_queue.put((DENY_CLOSE_WARNING_OP, key[1]))
    for key in cancel:
        print(f"[deny_close] 취소 — 다시 허용됨: {key[1]}")
    for key in close:
        try:
            close_denied_document(by_key[key])
        except Exception as e:                    # 한 문서 실패로 주기 전체가 죽지 않게
            print(f"[deny_close] 닫기 실패: {key[1]}: {e}")


def deny_close_thread(registry_obj):
    """5초마다 deny_close_once. auto_run 감시와 따로 돈다 — 탐침·UNO 가 막혀도 서로 안 멈춘다."""
    state = {}
    while True:
        try:
            deny_close_once(registry_obj, state)
        except Exception as e:
            print(f"[deny_close] 주기 실패: {e}")
        time.sleep(DENY_CLOSE_INTERVAL_SEC)


def fetch_current_context():
    """Read the detector context exposed by the local Flask backend."""
    try:
        with urllib_request.urlopen(CONTEXT_API_URL, timeout=3) as response:
            return json.loads(response.read().decode("utf-8"))
    except (URLError, TimeoutError, OSError, ValueError) as error:
        print(f"[context unavailable] {error}")
        return None


def _matches_any(required, available):
    return not required or bool(set(required) & set(available))


def _matches_context_condition(required, available):
    """Match a positive A,B condition while preserving X as a wildcard."""
    if not required:
        return True
    return bool(set(required) & set(available))


def _matches_network_condition(required, available):
    """network 필드 판정 — 종류(첫 ':' 앞, 없으면 값 전체)가 **다르면 AND, 같으면 OR**.

    src/policy_eval.c 의 network_matches(), api_server.py 의 _network_condition_matches() 와 같은 규칙.
    2026-09-30 변경 — 전에는 전부 OR 였다.
    """
    if not required:
        return True
    groups = {}
    for token in required:
        groups.setdefault(token.split(":", 1)[0], []).append(token)
    available = set(available)
    return all(any(token in available for token in tokens) for tokens in groups.values())


# ----------------------------------------------------------------------------
# wifi 필드의 K-of-N (min<K> 토큰) — src/policy_eval.c 의 wifi_min_k()/wifi_matches(),
# src/backend/api_server.py 의 split_wifi_condition()/_wifi_condition_matches() 와 같은 규칙.
# 한쪽을 바꾸면 셋 다 바꾼다.
# ----------------------------------------------------------------------------
WIFI_MIN_K_MAX = 16          # include/caafs_struct.h 의 WIFI_CONTEXT_NEEDED 사본
WIFI_DEVICE_KEY_LEN = 14     # BSSID 앞 5바이트 "aa:bb:cc:dd:ee" — 같은 AP 로 보는 키


def _parse_wifi_min_token(token):
    """'min3' → 3 / min 토큰이 아니면 0 / min 인데 형식이 틀리면 -1."""
    text = str(token).strip()
    if not text.startswith("min"):
        return 0
    digits = text[3:]
    if not digits.isdigit():
        return -1
    k = int(digits)
    return k if 1 <= k <= WIFI_MIN_K_MAX else -1


def _split_wifi_condition(values):
    """wifi 조건 목록 → (K, 등록 BSSID 목록). 잘못된 min 토큰이면 None.

    K 가 0 이면 토큰이 없는 옛 형식(OR)이다. 빈 목록(X)은 (0, []).
    """
    if not values:
        return 0, []
    k = _parse_wifi_min_token(values[0])
    if k < 0 or any(_parse_wifi_min_token(item) != 0 for item in values[1:]):
        return None
    if k == 0:
        return 0, list(values)
    if len(values) < 2:
        return None          # 토큰만 있고 BSSID 가 없다
    return k, list(values[1:])


def _bssid_is_locally_administered(bssid):
    """첫 바이트의 로컬 관리 비트(0x02) — 이동형·가상 AP. 형식이 이상해도 True(세지 않는다)."""
    try:
        return bool(int(str(bssid)[:2], 16) & 0x02)
    except ValueError:
        return True


def _matches_wifi_condition(required, scanned_bssids):
    """wifi 조건 판정. 토큰이 없으면 옛 OR, min<K> 면 물리 AP K 대 이상."""
    if not required:
        return True
    split = _split_wifi_condition(required)
    if split is None:
        return False
    k, registered = split
    if k == 0:
        return bool(set(registered) & set(scanned_bssids))
    wanted = {b.strip().lower() for b in registered}
    seen_devices = {
        b.strip().lower()[:WIFI_DEVICE_KEY_LEN]
        for b in scanned_bssids
        if b and not _bssid_is_locally_administered(b) and b.strip().lower() in wanted
    }
    return len(seen_devices) >= k


def policy_matches_context(policy, context, current_hour, current_minute=0, iso_weekday=None):
    """Evaluate the AND condition set, then apply the optional whole-policy mode."""
    return evaluate_policy(policy, context, current_hour, current_minute, iso_weekday)[0]


def evaluate_policy(policy, context, current_hour, current_minute=0, iso_weekday=None):
    """(일치 여부, 불일치 이유) 를 돌려준다. 이유는 로그용이고 일치하면 None.

    match 모드면 안 맞은 조건 이름들(예: "불일치: time,network"),
    mismatch 모드면 조건이 전부 맞아서 적용이 안 된다는 뜻의 문구다.
    """
    iso_weekday = datetime.now().isoweekday() if iso_weekday is None else iso_weekday
    weekdays = policy.get("weekdays", [])
    now = current_hour * 60 + current_minute
    time_matches = False
    for start_t, end_t in policy["time_ranges"]:
        if start_t == -1:
            matches, anchor_weekday = True, iso_weekday
        elif start_t <= end_t:
            matches, anchor_weekday = start_t <= now <= end_t, iso_weekday
        elif now >= start_t:
            matches, anchor_weekday = True, iso_weekday
        elif now <= end_t:
            matches, anchor_weekday = True, (7 if iso_weekday == 1 else iso_weekday - 1)
        else:
            matches, anchor_weekday = False, iso_weekday
        if matches and (not weekdays or anchor_weekday in weekdays):
            time_matches = True
            break
    has_schedule_constraint = bool(weekdays) or any(start_t != -1 for start_t, _end_t in policy["time_ranges"])
    # wifi 후보는 스캔 목록만 — C 판정(wifi_matches)이 연결 AP 를 안 본다.
    # 연결 AP 조건은 network 의 connected_wifi: 가 따로 본다.
    wifi_values = [item.get("bssid", "") for item in context.get("wifi", [])]
    connected_wifi = context.get("connected_wifi") or {}

    bt_values = [item.get("mac", "") for item in context.get("bt", [])]
    # 연결된 BT 는 여기 섞지 않는다 — network 의 connected_bt: 조건이 따로 본다.

    process_values = [
        item.get("path", "")
        for item in context.get("all_processes", context.get("process", []))
    ]

    network_values = []
    gateway = context.get("gateway") or {}
    if gateway.get("gw_mac"):
        network_values.append(f"gw:{gateway['gw_mac']}")
    if gateway.get("subnet"):
        network_values.append(f"subnet:{gateway['subnet']}")
    network_values.append(f"vpn:{'on' if gateway.get('tun0') else 'off'}")
    if connected_wifi.get("bssid"):
        network_values.append(f"connected_wifi:{connected_wifi['bssid']}")
    for item in context.get("connected_bt", []):
        if item.get("mac"):
            network_values.append(f"connected_bt:{item['mac']}")
    # 방 조건 — 지금 그 방 안이면 그 토큰을 "있는 값" 으로 넣는다. 그러면 아래 종류별 AND/OR 가 그대로 적용된다
    for token in policy.get("network", []):
        if token.startswith(room_match.ROOM_TOKEN_PREFIX) and ROOM_JUDGE.inside(token, context):
            network_values.append(token)

    device_values = [
        "device:{subsystem}:{model}:{serial}:{name}".format(
            subsystem=item.get("subsystem") or "unknown",
            model=item.get("model") or "NULL",
            serial=item.get("serial") or "NULL",
            name=item.get("name") or "unknown",
        )
        for item in context.get("devices", [])
    ]

    # 조건별 결과 — 로그에 어느 조건이 안 맞았는지 남기려고 이름과 같이 둔다
    results = (
        ("time", time_matches),
        ("wifi", _matches_wifi_condition(policy["wifi"], wifi_values)),
        ("bt", _matches_context_condition(policy["bt"], bt_values)),
        ("process", _matches_context_condition(policy["process"], process_values)),
        ("network", _matches_network_condition(policy["network"], network_values)),
        ("device", _matches_context_condition(policy["device"], device_values)),
    )
    failed = [name for name, ok in results if not ok]
    all_conditions_match = not failed
    mode = policy.get("mode", "match")
    if mode == "mismatch":
        has_condition = has_schedule_constraint or any(policy.get(field, []) for field in
                                                        ("wifi", "bt", "process", "network", "device"))
        if not has_condition:
            return False, "mode:mismatch 인데 조건이 없다"
        if all_conditions_match:
            return False, "mode:mismatch — 조건이 전부 맞아 적용 안 함"
        return True, None
    if mode != "match":
        return False, f"알 수 없는 mode: {mode}"
    if failed:
        return False, f"불일치: {','.join(failed)}"
    return True, None


def referenced_context_axes(policy):
    """정책이 실제로 쓰는 문맥 축의 updated_at 키 목록.

    조건이 X(빈 목록)인 축은 넣지 않는다 — 안 그러면 감지기 없는 축이나
    시간 조건만 쓰는 정책까지 낡음으로 잠긴다. network 는 토큰 접두어마다
    보는 갱신시각이 다르다(policy_eval.c 의 policy_context_timeout() 과 같다).
    """
    axes = []
    for field in ("wifi", "bt", "process", "device"):
        if policy.get(field):
            axes.append(field)

    for token in policy.get("network", []):
        if token.startswith(("gw:", "subnet:", "vpn:")):
            axis = "gateway"
        elif token.startswith("connected_wifi:"):
            axis = "connected_wifi"
        elif token.startswith("connected_bt:"):
            axis = "connected_bt"
        elif token.startswith(room_match.ROOM_TOKEN_PREFIX):
            axis = "wifi"           # 방 판정은 주변 WiFi 스캔으로 한다
        else:
            continue            # 모르는 접두어는 데몬도 신선도를 안 본다
        if axis not in axes:
            axes.append(axis)

    return axes


def _timestamp_expired(now, updated_at, timeout_sec):
    """policy_eval.c 의 timestamp_expired() 와 같은 규칙.
    값이 없거나 0 이하(감지기가 한 번도 안 뜸), 미래, 임계 초과면 낡음이다."""
    if not isinstance(updated_at, (int, float)) or isinstance(updated_at, bool):
        return True
    return updated_at <= 0 or updated_at > now or (now - updated_at) > timeout_sec


def policy_stale_axes(policy, updated_at, now):
    """정책이 참조하는 축 가운데 낡은 것의 목록. 비어 있으면 신선하다."""
    updated_at = updated_at or {}
    return [
        axis for axis in referenced_context_axes(policy)
        if _timestamp_expired(now, updated_at.get(axis), CONTEXT_TIMEOUT_SEC[axis])
    ]


def _monitor_tick(registry_obj, context, fail_count, now=None, now_epoch=None):
    """감시 루프 한 주기. 다음 주기에 쓸 연속 실패 횟수를 돌려준다.

    판정은 셋이다.
      True  — 조건 일치: 아직 안 열었으면 연다
      False — 조건 불일치(문맥 이탈): 열려 있으면 auto_close 로 닫고 재진입 대기
      None  — 판단 불가(참조 축이 낡음 / 문맥 API 연속 실패)
              열지 않는다. auto_close 창은 닫는다(fail-close).
              auto_close 가 아니면 triggered 를 유지한다 — 이탈이 아니므로,
              다시 신선해졌을 때 같은 파일을 또 열면 안 된다.
    """
    if context is None or "error" in context:
        fail_count += 1
        if fail_count < CONTEXT_FAIL_LIMIT:
            print(f"[context unavailable] {fail_count}/{CONTEXT_FAIL_LIMIT} — 이번 주기는 건너뛴다")
            return fail_count
        context = None          # 연속 실패: 문맥을 모르는 채로 판정한다
    else:
        fail_count = 0

    now = datetime.now() if now is None else now
    now_epoch = time.time() if now_epoch is None else now_epoch

    for registry_key, policy in list(registry_obj.registry.items()):
        file_path = policy["file_path"]
        reason = None

        if context is None:
            if referenced_context_axes(policy):
                state, reason = None, "context unavailable"
            else:
                # 시간 조건만 쓰는 정책은 문맥 없이도 판정할 수 있다(데몬과 같다).
                state, reason = evaluate_policy(
                    policy, {}, now.hour, now.minute, now.isoweekday())
        else:
            stale = policy_stale_axes(policy, context.get("updated_at"), now_epoch)
            if stale:
                state, reason = None, f"context stale ({','.join(stale)})"
            else:
                state, reason = evaluate_policy(
                    policy, context, now.hour, now.minute, now.isoweekday())

        # 아직 안 열린 정책이 왜 대기 중인지 — 이유가 바뀔 때만 한 줄 찍는다.
        # 열리면(또는 이유가 사라지면) 기록을 지워, 다시 대기로 돌아갔을 때 또 찍히게 한다.
        if state is not True and registry_key not in registry_obj.triggered:
            if registry_obj.wait_reasons.get(registry_key) != reason:
                print(f"[auto_run wait] {file_path} — {reason}")
                registry_obj.wait_reasons[registry_key] = reason
        else:
            registry_obj.wait_reasons.pop(registry_key, None)

        if state is True and registry_key not in registry_obj.triggered:
            print(f"[auto_run] context matched, opening: {file_path}")
            try:
                session = open_auto_run_session(
                    file_path,
                    track_window=policy.get("auto_close", False),
                )
                if policy.get("auto_close"):
                    registry_obj.processes[registry_key] = session
                registry_obj.triggered.add(registry_key)
            except Exception as e:
                print(f"[auto_run failed] {file_path}: {e}")
        elif state is False and registry_key in registry_obj.triggered:
            if policy.get("auto_close"):
                # 닫기가 실패해도 감시 스레드는 계속 돌아야 한다 —
                # 여기서 예외가 새면 auto_run 까지 같이 멈춘다.
                try:
                    close_auto_run_process(registry_obj, registry_key)
                except Exception as e:
                    print(f"[auto_close failed] {file_path}: {e}")
            registry_obj.triggered.remove(registry_key)
            print(f"[auto_run reset] {file_path}")
        elif (state is None and registry_key in registry_obj.triggered
              and policy.get("auto_close")):
            print(f"[auto_close] {reason}: {file_path}")
            try:
                close_auto_run_process(registry_obj, registry_key)
            except Exception as e:
                print(f"[auto_close failed] {file_path}: {e}")
            registry_obj.triggered.remove(registry_key)

    return fail_count
# ====================================================================
# ⏰ [모듈 2] 문맥 모니터링 및 자동 실행 스레드
# ====================================================================
def legacy_context_monitor_thread(registry_obj):
    """지정된 주기마다 조건이 맞으면 파일을 자동 실행"""
    while True:
        now = datetime.now()

        for registry_key, policy in registry_obj.registry.items():
            file_path = policy["file_path"]
            is_active_context = False
            is_active_context = policy_matches_context(
                policy, {}, now.hour, now.minute, now.isoweekday()
            )

            # 격발 (조건 부합 & 최초 실행)
            if is_active_context and registry_key not in registry_obj.triggered:
                print(f"[능동 실행] 문맥 진입 감지! 자동 오픈: {file_path}")
                try:
                    process = subprocess.Popen(["xdg-open", file_path])
                    if policy.get("auto_close"):
                        registry_obj.processes[registry_key] = process
                    registry_obj.triggered.add(registry_key)
                except Exception as e:
                    print(f"[실행 실패] {file_path} : {e}")

            # 조건 이탈 시 상태 초기화
            elif not is_active_context and file_path in registry_obj.triggered:
                if policy.get("auto_close"):
                    close_auto_run_process(registry_obj, file_path)
                registry_obj.triggered.remove(file_path)
                print(f"[문맥 이탈] {file_path} 실행 대기 상태로 초기화됨.")

        time.sleep(10) # 10초마다 상태 검사

# ====================================================================
# 🛡️ [모듈 3] 소켓 통신 및 방어 팝업 스레드 (렌더링 안정화)
# ====================================================================
def context_monitor_thread(registry_obj):
    """Run auto_run policies when all configured context dimensions match."""
    fail_count = 0              # 문맥 API 연속 실패 횟수
    while True:
        registry_obj.refresh_registry()
        context = fetch_current_context()
        # 판정·열기·닫기는 _monitor_tick() 이 한다(테스트하려고 떼어냈다).
        fail_count = _monitor_tick(registry_obj, context, fail_count)
        time.sleep(10)


def udp_server_thread():
    if os.path.exists(EXT_SOCK_PATH): os.remove(EXT_SOCK_PATH)
    server = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    server.bind(EXT_SOCK_PATH)
    print(f"[*] 외부 에이전트가 {EXT_SOCK_PATH} 에서 보안 신호를 대기 중입니다...")

    while True:
        try:
            data, _ = server.recvfrom(2048)
            decoded_data = data.decode('utf-8', errors='ignore').strip('\x00')
            parts = [p for p in decoded_data.split('\x00') if p.strip()]

            if len(parts) >= 2:
                opcode, target_path = parts[0].strip(), parts[1].strip()
                if opcode.startswith(OPENED_PREFIX):          # 열기 알림이라면 표에만 적는다(로그·팝업 없음)
                    record_open(opcode[len(OPENED_PREFIX):], target_path)
                    continue
                print(f"[수신 정상] OP: {opcode} | PATH: {target_path}")
                msg_queue.put((opcode, target_path))
        except Exception:
            pass

def check_queue(root):
    try:
        while True:
            opcode, target_path = msg_queue.get_nowait()
            if opcode == DENY_CLOSE_WARNING_OP:
                show_close_warning(target_path)
                continue
            if _popup_suppressed(target_path):
                continue                          # deny 닫기 탐침이 만든 팝업 — 경고가 따로 떴다
            show_popup(opcode, target_path)
    except queue.Empty:
        pass
    finally:
        root.after(100, check_queue, root)

def show_popup(opcode, target_path):
    """안전한 기본 렌더링 팝업창"""
    os.environ['LIBGL_ALWAYS_SOFTWARE'] = '1' # X11 하드웨어 가속 충돌 방지

    # CONTEXT_TIMEOUT 은 정책에 걸린 것이 아니라 문맥 갱신시간이 초과돼 막힌 것이다.
    # 여기 안 넣으면 데몬이 보내도 필터에서 걸러져 팝업이 조용히 사라진다.
    valid_actions = ["DENY", "hide", "read_only", "CONTEXT_TIMEOUT"]
    if not any(action in opcode for action in valid_actions): return

    is_context_timeout = "CONTEXT_TIMEOUT" in opcode

    tk = load_tkinter()
    popup = tk.Toplevel()
    popup.title("CAFS")
    popup.geometry("450x150")
    popup.attributes('-topmost', True)

    # 💥 [안전 패치] 이모지 제외, font 속성 완전 제거하여 Render 에러 차단
    # 문맥 초과는 "막았다" 가 아니라 "지금 상태를 모른다" 이므로 제목부터 구분한다.
    lbl_title = tk.Label(
        popup,
        text="CONTEXT OUT OF DATE" if is_context_timeout else "ACCESS DENIED",
        fg="red")
    lbl_title.pack(pady=10)

    if is_context_timeout:
        info_text = (f"[사유] 문맥이 오래되었습니다 - 감지기를 확인하세요\n"
                     f"[타겟 경로] {target_path}")
    else:
        info_text = f"[발동된 정책] {opcode}\n[타겟 경로] {target_path}"

    lbl_info = tk.Label(popup, text=info_text)
    lbl_info.pack(pady=5)
    btn_ok = tk.Button(popup, text="확인 (닫기)", command=popup.destroy, width=15)
    btn_ok.pack(pady=10)


def show_close_warning(view_path):
    """deny 가 걸려 열린 문서를 곧 닫는다는 팝업 (deny 닫기 1회차)."""
    os.environ['LIBGL_ALWAYS_SOFTWARE'] = '1'
    tk = load_tkinter()
    popup = tk.Toplevel()
    popup.title("CAFS")
    popup.geometry("450x170")
    popup.attributes('-topmost', True)
    tk.Label(popup, text="CLOSING DOCUMENT", fg="red").pack(pady=10)
    tk.Label(popup,
             text=(f"문맥을 벗어나 이 문서가 막혔습니다 - 곧 닫습니다\n"
                   f"[대상] {view_path}")).pack(pady=5)
    tk.Button(popup, text="확인 (닫기)", command=popup.destroy, width=15).pack(pady=10)

# ====================================================================
# 🚀 메인 런처
# ====================================================================
def main():
    tk = load_tkinter()

    # 사용자가 LibreOffice 를 먼저 열어 버리면(단일 인스턴스) 그 뒤로는 리스너를
    # 붙일 수 없다. 그래서 시작할 때 선점해 둔다.
    if not VIEW_ROOT:
        # 폴백이 조용히 일어나지 않게 — 손으로 띄우며 환경변수를 빠뜨리면 보호 없이 열린다
        print("[경고] CAAFS_MOUNT_DIR 이 없다 — auto_run 문서를 백킹 경로로 연다(데몬 판정 없음)")
    else:
        print(f"[*] auto_run 문서는 마운트 경로로 연다: {VIEW_ROOT}")
    start_uno_listener()

    registry = ContextRegistry(MOUNT_POINT)
    registry.build_initial_registry()

    t_monitor = threading.Thread(target=context_monitor_thread, args=(registry,), daemon=True)
    t_monitor.start()

    # deny 걸린 문서의 열린 창 닫기 — 데몬에게 물어봐야 하므로 마운트가 있을 때만
    if VIEW_ROOT:
        t_deny_close = threading.Thread(target=deny_close_thread, args=(registry,), daemon=True)
        t_deny_close.start()

    t_udp = threading.Thread(target=udp_server_thread, daemon=True)
    t_udp.start()

    root = tk.Tk()
    root.withdraw()
    root.after(100, check_queue, root)
    root.mainloop()

if __name__ == "__main__":
    main()
