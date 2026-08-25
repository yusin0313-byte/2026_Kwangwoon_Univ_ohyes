import socket
import os
import threading
import queue
import re
import subprocess
import time
import json
import shutil
from urllib import request as urllib_request
from urllib.error import URLError
from datetime import datetime

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
HEADER_FILE_PATH = os.path.join(BASE_DIR, "..", "include", "caafs_socket.h")
MOUNT_POINT = os.environ.get("CAAFS_DATA_ROOT", "/tmp/fuse_root")
CONTEXT_API_URL = os.environ.get("CAAFS_CONTEXT_API", "http://127.0.0.1:5000/api/context")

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
                        not self._has_configured_condition(time_ranges, weekday_condition[1], conditions)):
                    continue

                registry_key = f"{file_path}#{policy['rule_id']}"
                target_registry[registry_key] = {
                    "file_path": file_path,
                    "rule_id": policy["rule_id"],
                    "time_ranges": time_ranges,
                    "weekdays": weekday_condition[1],
                    "schedule_negated": weekday_condition[0],
                    "wifi": conditions["wifi"][1],
                    "wifi_negated": conditions["wifi"][0],
                    "bt": conditions["bt"][1],
                    "bt_negated": conditions["bt"][0],
                    "process": conditions["process"][1],
                    "process_negated": conditions["process"][0],
                    "network": conditions["network"][1],
                    "network_negated": conditions["network"][0],
                    "device": conditions["device"][1],
                    "device_negated": conditions["device"][0],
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
                any(values for _negated, values in conditions.values()))

    @staticmethod
    def _parse_values(raw_value):
        if not raw_value or raw_value.strip().upper() == "X":
            return []
        return [value.strip() for value in raw_value.split(',') if value.strip()]

    @staticmethod
    def _parse_context_condition(raw_value):
        """Return (is_negative, values), or None for an invalid xattr field."""
        value = (raw_value or "").strip()
        if value.upper() == "X":
            return False, []
        if not value:
            return None
        is_negative = value.startswith("!")
        values_text = value[1:].strip() if is_negative else value
        if not values_text:
            return None
        values = [item.strip() for item in values_text.split(',')]
        if (any(not item for item in values) or any("!" in item for item in values) or
                any(item.upper() == "X" for item in values)):
            return None
        return is_negative, values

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
            start_minutes = self._parse_time_token(start, is_end=False)
            end_minutes = self._parse_time_token(end, is_end=True)
            if start_minutes is None or end_minutes is None:
                return []
            ranges.append((start_minutes, end_minutes))
        return ranges

    @staticmethod
    def _parse_time_token(raw_value, is_end, allow_legacy=True):
        if allow_legacy and raw_value.isdigit():
            hour = int(raw_value)
            return hour * 60 + (59 if is_end else 0) if 0 <= hour <= 23 else None
        parts = raw_value.split(":")
        if len(parts) != 2 or not all(part.isdigit() and len(part) == 2 for part in parts):
            return None
        hour, minute = (int(part) for part in parts)
        return hour * 60 + minute if 0 <= hour <= 23 and minute in (0, 30) else None

    @staticmethod
    def _parse_weekdays(raw_value):
        value = (raw_value or "").strip()
        if not value or value.upper() == "X":
            return False, []
        is_negative = value.startswith("!")
        values_text = value[1:].strip() if is_negative else value
        if not values_text:
            return None
        if values_text.upper() == "X":
            return is_negative, []
        days = []
        for day_value in values_text.split(","):
            day_value = day_value.strip()
            if not day_value.isdigit() or not 1 <= int(day_value) <= 7:
                return None
            day = int(day_value)
            if day not in days:
                days.append(day)
        return is_negative, days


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


def find_opened_window(previous_windows, file_path, launcher_pid, timeout=4):
    """Find the new X11 window most likely created for file_path."""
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
    previous_windows = list_open_windows() if track_window else {}
    process = subprocess.Popen(["xdg-open", file_path])
    window = find_opened_window(previous_windows, file_path, process.pid) if track_window else None
    return {
        "launcher_process": process,
        "window_id": window["window_id"] if window else None,
        "window_class": window["window_class"] if window else None,
        "window_title": window["title"] if window else None,
        "file_path": file_path,
    }


def close_auto_run_process(registry_obj, registry_key):
    policy = registry_obj.registry.get(registry_key, {})
    file_path = policy.get("file_path", registry_key)
    session = registry_obj.processes.pop(registry_key, None)
    if isinstance(session, dict):
        process = session.get("launcher_process")
        window_id = session.get("window_id")
    else:
        process = session
        window_id = None

    window_closed = False
    if window_id and shutil.which("wmctrl"):
        result = subprocess.run(
            ["wmctrl", "-ic", window_id],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        window_closed = result.returncode == 0

    if process and process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            process.kill()

    if not window_closed:
        # Fallback for Wayland, reused application windows, or apps without a trackable X11 window.
        subprocess.run(["pkill", "-f", file_path], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)

    close_method = f"window {window_id}" if window_closed else "process fallback"
    print(f"[auto_close] closed via {close_method}: {file_path}")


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


def _matches_context_condition(required, available, is_negative=False):
    """Match A,B positively or !A,B negatively, preserving X as a wildcard."""
    matched = bool(set(required) & set(available))
    if not required:
        return True
    return not matched if is_negative else matched


def policy_matches_context(policy, context, current_hour, current_minute=0, iso_weekday=None):
    """Evaluate the AND condition set, then apply the optional whole-policy mode."""
    iso_weekday = datetime.now().isoweekday() if iso_weekday is None else iso_weekday
    weekdays = policy.get("weekdays", [])
    schedule_negated = policy.get("schedule_negated", False)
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
    if schedule_negated and has_schedule_constraint:
        time_matches = not time_matches
    wifi_values = [item.get("bssid", "") for item in context.get("wifi", [])]
    connected_wifi = context.get("connected_wifi") or {}
    if connected_wifi.get("bssid"):
        wifi_values.append(connected_wifi["bssid"])

    bt_values = [item.get("mac", "") for item in context.get("bt", [])]
    bt_values.extend(item.get("mac", "") for item in context.get("connected_bt", []))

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

    device_values = [
        "device:{subsystem}:{model}:{serial}:{name}".format(
            subsystem=item.get("subsystem") or "unknown",
            model=item.get("model") or "NULL",
            serial=item.get("serial") or "NULL",
            name=item.get("name") or "unknown",
        )
        for item in context.get("devices", [])
    ]

    all_conditions_match = all((
        time_matches,
        _matches_context_condition(policy["wifi"], wifi_values, policy.get("wifi_negated", False)),
        _matches_context_condition(policy["bt"], bt_values, policy.get("bt_negated", False)),
        _matches_context_condition(policy["process"], process_values, policy.get("process_negated", False)),
        _matches_context_condition(policy["network"], network_values, policy.get("network_negated", False)),
        _matches_context_condition(policy["device"], device_values, policy.get("device_negated", False)),
    ))
    mode = policy.get("mode", "match")
    if mode == "mismatch":
        has_condition = has_schedule_constraint or any(policy.get(field, []) for field in
                                                        ("wifi", "bt", "process", "network", "device"))
        return has_condition and not all_conditions_match
    return mode == "match" and all_conditions_match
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
    while True:
        registry_obj.refresh_registry()
        now = datetime.now()
        context = fetch_current_context()

        if context is None or "error" in context:
            time.sleep(10)
            continue

        for registry_key, policy in list(registry_obj.registry.items()):
            file_path = policy["file_path"]
            is_active_context = policy_matches_context(
                policy, context, now.hour, now.minute, now.isoweekday())

            if is_active_context and registry_key not in registry_obj.triggered:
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
            elif not is_active_context and registry_key in registry_obj.triggered:
                if policy.get("auto_close"):
                    close_auto_run_process(registry_obj, registry_key)
                registry_obj.triggered.remove(registry_key)
                print(f"[auto_run reset] {file_path}")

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
                print(f"[수신 정상] OP: {opcode} | PATH: {target_path}")
                msg_queue.put((opcode, target_path))
        except Exception:
            pass

def check_queue(root):
    try:
        while True:
            opcode, target_path = msg_queue.get_nowait()
            show_popup(opcode, target_path)
    except queue.Empty:
        pass
    finally:
        root.after(100, check_queue, root)

def show_popup(opcode, target_path):
    """안전한 기본 렌더링 팝업창"""
    os.environ['LIBGL_ALWAYS_SOFTWARE'] = '1' # X11 하드웨어 가속 충돌 방지
    
    valid_actions = ["DENY", "hide", "read_only"] 
    if not any(action in opcode for action in valid_actions): return

    tk = load_tkinter()
    popup = tk.Toplevel()
    popup.title("CAAFS Security")
    popup.geometry("450x150")
    popup.attributes('-topmost', True) 
    
    # 💥 [안전 패치] 이모지 제외, font 속성 완전 제거하여 Render 에러 차단
    lbl_title = tk.Label(popup, text="ACCESS DENIED", fg="red")
    lbl_title.pack(pady=10)
    
    lbl_info = tk.Label(popup, text=f"[발동된 정책] {opcode}\n[타겟 경로] {target_path}")
    lbl_info.pack(pady=5)
    
    btn_ok = tk.Button(popup, text="확인 (닫기)", command=popup.destroy, width=15)
    btn_ok.pack(pady=10)

# ====================================================================
# 🚀 메인 런처
# ====================================================================
def main():
    tk = load_tkinter()
    registry = ContextRegistry(MOUNT_POINT)
    registry.build_initial_registry()

    t_monitor = threading.Thread(target=context_monitor_thread, args=(registry,), daemon=True)
    t_monitor.start()

    t_udp = threading.Thread(target=udp_server_thread, daemon=True)
    t_udp.start()

    root = tk.Tk()
    root.withdraw()
    root.after(100, check_queue, root)
    root.mainloop()

if __name__ == "__main__":
    main()
