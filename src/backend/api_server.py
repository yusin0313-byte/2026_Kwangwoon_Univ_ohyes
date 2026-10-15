import ctypes
import errno
import mmap
import os
import re
import secrets
import sys
import threading
import time
from datetime import datetime

import posix_ipc
from flask import Flask, g, jsonify, request
from flask_cors import CORS

# 방 조건(room:) 계산은 src/room_match.py 를 external_app 과 같이 쓴다
_SRC_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if _SRC_DIR not in sys.path:
    sys.path.insert(0, _SRC_DIR)
import room_match  # noqa: E402

try:
    from src.policy_generation import (
        begin_policy_cache_update,
        finish_policy_cache_update,
    )
except ModuleNotFoundError:
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    from policy_generation import (  # type: ignore[no-redef]
        begin_policy_cache_update,
        finish_policy_cache_update,
    )

try:
    # 패키지 import와 `python3 src/backend/api_server.py` 직접 실행을 모두 지원한다.
    from .admin_auth import (
        AdminAuthManager,
        AuthError,
        SESSION_COOKIE_NAME,
        admin_required,
        auth_error_response,
    )
except ImportError:
    try:
        from src.backend.admin_auth import (
            AdminAuthManager,
            AuthError,
            SESSION_COOKIE_NAME,
            admin_required,
            auth_error_response,
        )
    except ImportError:
        from admin_auth import (
            AdminAuthManager,
            AuthError,
            SESSION_COOKIE_NAME,
            admin_required,
            auth_error_response,
        )


# --- C header-compatible constants ---
MAX_BT_DEVICE = 20
MAX_CONNECTED_BT = 8
BT_NAME_SIZE = 248
WIFI_SCAN_MAX = 32
WIFI_CONTEXT_NEEDED = 16  # include/caafs_struct.h 와 같아야 한다 (다르면 Context 필드가 밀린다)
DEVICE_MAX = 64
MAX_PROCESS_CONTEXT = 256
PROCESS_NAME_SIZE = 128
PROCESS_PATH_SIZE = 256

SHM_NAME = "/caafs_context"
SEM_NAME = "/caafs_sema"
# 세마포어 대기 상한(초). FUSE 데몬의 SHM_SEMA_TIMEOUT_MS 와 같은 값이다.
SEM_ACQUIRE_TIMEOUT_SEC = 0.2
XATTR_KEY = "user.cafs.policy"
# 정책 blob 의 상한(바이트). ext4 는 xattr 값 하나가 한 블록(4096B)을 못 넘고,
# 헤더·엔트리·이름 몫을 빼면 실제 최대는 4032 언저리다. 거기서 규칙 한 줄 남짓을
# 더 뺀 값. C 쪽이 blob 을 고정 버퍼로 받는 경로가 있어(fuse_passthrough.c 의
# COPY_HINT_MAX 4096) 그보다도 낮게 잡는다.
MAX_POLICY_BLOB_BYTES = 3900
POLICY_SEPARATOR = "\n"
FILE_BROWSER_ROOT_ENV = "CAAFS_FILE_ROOT"
DEFAULT_FILE_BROWSER_ROOT = "/tmp/fuse_mount"
POLICY_BACKING_ROOT_ENV = "CAAFS_POLICY_BACKING_ROOT"
DEFAULT_POLICY_BACKING_ROOT = "/tmp/fuse_root"
VALID_ACTIONS = {"deny", "read_only", "auto_run", "show"}
# Actions that participate in the allow/deny priority preview below. auto_run is a
# separate concern (it launches something, it doesn't gate access) so it never wins
# or loses against these.
ALLOW_DENY_ACTIONS = {"deny", "read_only", "show"}
POLICY_WRITE_LOCK = threading.Lock()
IGNORE_KEYWORDS = [
    "/usr/lib/systemd",
    "/usr/sbin",
    "/sbin",
    "/lib/",
    "dbus",
    "daemon",
    "systemd",
    "pipewire",
    "pulseaudio",
    "gvfs",
    "ibus",
    "xdg",
    "tracker",
    "at-spi",
    "gnome-shell",
    "context_aggregator",
    "process_detector",
    "bt_detector",
    "wifi_detector",
    "ext_helper",
    "esbuild",
    "/usr/bin/bash",
    "/usr/bin/dash",
    "/usr/bin/node",
    "/usr/bin/python",
    "gjs-console",
    "update-notifier",
    "vmtoolsd",
    "snapd",
    "networkmanager"
]

APP_NAME_KEYWORDS = [
    "firefox",
    "chrome",
    "chromium",
    "code",
    "gedit",
    "nautilus",
    "libreoffice",
    "evince",
    "terminal"
]

APP_KEYWORDS = [
    "/usr/bin",
    "/usr/local/bin",
    "/snap/bin",
    "/opt",
    "/usr/share",
    "/home"
]


# --- 1:1 memory-mapped structures ---
class BTDevice(ctypes.Structure):
    _fields_ = [
        ("mac", ctypes.c_char * 18),
        ("name", ctypes.c_char * BT_NAME_SIZE),
        ("rssi", ctypes.c_int16),
        ("last_seen", ctypes.c_long)
    ]


class Wifi(ctypes.Structure):
    _fields_ = [
        ("bssid", ctypes.c_char * 18),   # char bssid[18]
        ("signal", ctypes.c_int),        # int signal (4 bytes)
        ("ssid", ctypes.c_char * 33)     # char ssid[33]
    ]


class Gateway(ctypes.Structure):
    _fields_ = [
        ("gw_mac", ctypes.c_char * 24),
        ("subnet", ctypes.c_char * 64),
        ("tun0", ctypes.c_int)
    ]


class DeviceInfo(ctypes.Structure):
    _fields_ = [
        ("subsystem", ctypes.c_char * 16),
        ("name", ctypes.c_char * 64),
        ("model", ctypes.c_char * 64),
        ("serial", ctypes.c_char * 64),
        ("connected_at", ctypes.c_long)
    ]


class DeviceTable(ctypes.Structure):
    _fields_ = [
        ("list", DeviceInfo * DEVICE_MAX),
        ("count", ctypes.c_int)
    ]


class ProcessInfo(ctypes.Structure):
    _fields_ = [
        ("pid", ctypes.c_int),
        ("name", ctypes.c_char * PROCESS_NAME_SIZE),
        ("path", ctypes.c_char * PROCESS_PATH_SIZE)
    ]


class ProcessSharedContext(ctypes.Structure):
    _fields_ = [
        ("count", ctypes.c_int),
        ("list", ProcessInfo * MAX_PROCESS_CONTEXT)
    ]


class Context(ctypes.Structure):
    _fields_ = [
        ("bt", BTDevice * MAX_BT_DEVICE),
        ("connected_bt", BTDevice * MAX_CONNECTED_BT),
        ("Wifis", Wifi * WIFI_CONTEXT_NEEDED),
        ("connected_Wifi", Wifi),
        ("GW", Gateway),
        ("Devices", DeviceTable),
        ("process", ProcessSharedContext),

        # 감지기별 마지막 갱신 시각
        ("bt_updated_at", ctypes.c_long),
        ("connected_bt_updated_at", ctypes.c_long),
        ("wifi_updated_at", ctypes.c_long),
        ("connected_wifi_updated_at", ctypes.c_long),
        ("process_updated_at", ctypes.c_long),
        ("gateway_updated_at", ctypes.c_long),
        ("device_updated_at", ctypes.c_long)
    ]


# --- Shared-memory reader ---
def get_current_context():
    sem = None
    shm = None
    map_file = None

    try:
        sem = posix_ipc.Semaphore(SEM_NAME)
        shm = posix_ipc.SharedMemory(SHM_NAME)
        map_file = mmap.mmap(shm.fd, shm.size, mmap.MAP_SHARED, mmap.PROT_READ)

        # 무한 대기하지 않는다 — 수집기가 세마포어를 쥔 채 죽으면 요청 스레드가 영원히 매달린다.
        # 획득에 실패했으면 release 하면 안 되므로 아래 try/finally 밖에서 돌려준다.
        try:
            sem.acquire(timeout=SEM_ACQUIRE_TIMEOUT_SEC)
        except posix_ipc.BusyError:
            return {"error": "Semaphore is busy. The context aggregator may be stuck or died while holding it."}

        try:
            ctx = Context.from_buffer_copy(map_file)
            result = {
                "wifi": [],
                "bt": [],
                "process": [],
                "all_processes": [],
                "visible_processes": [],
                "hidden_processes": [],
                "connected_wifi": None,
                "connected_bt": [],
                "gateway": None,
                "devices": [],
                "updated_at": {}
            }

            for w in ctx.Wifis:
                if w.signal == 0:
                    continue
                result["wifi"].append({
                    "bssid": w.bssid.decode("utf-8", errors="ignore").strip("\x00"),
                    "ssid": w.ssid.decode("utf-8", errors="ignore").strip("\x00"),
                    "signal": w.signal
                })

            for b in ctx.bt:
                if b.rssi == 0:
                    continue
                result["bt"].append({
                    "mac": decode_c_string(b.mac),
                    "name": decode_c_string(b.name),
                    "rssi": b.rssi,
                    "last_seen": b.last_seen
                })

            for b in ctx.connected_bt:
                mac = decode_c_string(b.mac)
                if not mac:
                    continue
                result["connected_bt"].append({
                    "mac": mac,
                    "name": decode_c_string(b.name),
                    "rssi": b.rssi,
                    "last_seen": b.last_seen
                })

            if ctx.connected_Wifi.signal != 0:
                result["connected_wifi"] = {
                    "bssid": decode_c_string(ctx.connected_Wifi.bssid),
                    "ssid": decode_c_string(ctx.connected_Wifi.ssid),
                    "signal": ctx.connected_Wifi.signal
                }

            gateway_mac = decode_c_string(ctx.GW.gw_mac)
            gateway_subnet = decode_c_string(ctx.GW.subnet)
            if gateway_mac or gateway_subnet or ctx.GW.tun0:
                result["gateway"] = {
                    "gw_mac": gateway_mac,
                    "subnet": gateway_subnet,
                    "tun0": ctx.GW.tun0
                }

            device_count = min(ctx.Devices.count, DEVICE_MAX)
            for index in range(device_count):
                device = ctx.Devices.list[index]
                result["devices"].append({
                    "subsystem": decode_c_string(device.subsystem),
                    "name": decode_c_string(device.name),
                    "model": decode_c_string(device.model),
                    "serial": decode_c_string(device.serial),
                    "connected_at": device.connected_at
                })

            process_count = min(ctx.process.count, MAX_PROCESS_CONTEXT)
            for index in range(process_count):
                process = ctx.process.list[index]
                if process.pid <= 0:
                    continue

                result["all_processes"].append({
                    "pid": process.pid,
                    "name": process.name.decode("utf-8", errors="ignore").strip("\x00"),
                    "path": process.path.decode("utf-8", errors="ignore").strip("\x00")
                })

            visible_processes, hidden_processes = split_processes_for_display(result["all_processes"])
            result["visible_processes"] = visible_processes
            result["hidden_processes"] = hidden_processes
            result["process"] = visible_processes

            result["updated_at"] = {
                "bt": ctx.bt_updated_at,
                "connected_bt": ctx.connected_bt_updated_at,
                "wifi": ctx.wifi_updated_at,
                "connected_wifi": ctx.connected_wifi_updated_at,
                "process": ctx.process_updated_at,
                "gateway": ctx.gateway_updated_at,
                "device": ctx.device_updated_at
            }

            return result

        finally:
            sem.release()

    except posix_ipc.ExistentialError:
        return {"error": "Shared memory or semaphore does not exist. Check whether the C daemon is running."}
    except Exception as e:
        return {"error": f"Failed to read shared memory: {str(e)}"}
    finally:
        if map_file:
            map_file.close()
        if shm:
            shm.close_fd()


# ============================================================================
# 방 조건(room:) — 등록(지문 만들기)·저장 시 지문 채워 넣기·응답에서 지문 빼기
#
# 지문(BSSID·세기)은 위치 정보라 **이 서버 밖(브라우저)으로 내보내지 않는다.**
#   - 등록: 평소 모아 둔 최근 스캔으로 지문을 만들어 서버 메모리에 두고 ref 만 돌려준다
#   - 저장: network 의 "room:이름@ref" / "room:이름" 을 서버에서 실제 지문 토큰으로 바꿔 넣는다
#   - 조회: 저장된 지문 토큰을 "room:이름" 으로 줄여서 돌려준다
# 계획서 plans/PLAN_wifi_방등록_2026-09-30.md "API" 절.
# ============================================================================
ROOM_SCAN_BUFFER_SIZE = 10          # 15초 주기 × 10 ≈ 2.5분
ROOM_SCAN_POLL_SEC = 5              # 공유 메모리를 보는 간격 — 새 스캔(wifi_updated_at 변화)만 쌓는다
ROOM_CAPTURE_TTL_SEC = 30 * 60      # 등록하고 저장하지 않은 지문은 30분 뒤 버린다
ROOM_SCAN_INTERVAL_SEC = 15         # wifi_detector.c WIFI_SCAN_INTERVAL_SEC 의 사본 — 남은 시간 추정용
ROOM_CAPTURE_SCANS_NEEDED = 3       # room_match.build_fingerprint_token() 이 모으는 비슷한 스캔 수

_room_scan_lock = threading.Lock()
_room_scans = []                    # 최근 것부터 {bssid12: dBm}
_room_scan_stamp = None
_room_scan_thread = None

_room_capture_lock = threading.Lock()
_room_captures = {}                 # ref → {name, range, token, used, created}

# 저장된 지문 토큰 "room:이름~범위~지문" 을 "room:이름" 으로 줄이는 패턴(쉼표·파이프·줄바꿈 전까지)
_ROOM_TOKEN_FULL_RE = re.compile(r"room:([^~,|\n]*)~[^,|\n]*")


def room_scan_observe(context):
    """문맥에 새 WiFi 스캔이 있으면 버퍼에 넣는다(최근 것부터, 최대 ROOM_SCAN_BUFFER_SIZE)."""
    global _room_scan_stamp
    if not context or "error" in context:
        return
    stamp = (context.get("updated_at") or {}).get("wifi")
    with _room_scan_lock:
        if not stamp or stamp == _room_scan_stamp:
            return
        _room_scans.insert(0, room_match.scan_from_context(context))
        del _room_scans[ROOM_SCAN_BUFFER_SIZE:]
        _room_scan_stamp = stamp


def _room_scan_loop():
    while True:
        try:
            room_scan_observe(get_current_context())
        except Exception as e:      # 스캔 보관이 죽어도 API 는 계속 돈다
            print(f"{time.strftime('[%Y-%m-%d %H:%M:%S]')} [room scan] {e}")
        time.sleep(ROOM_SCAN_POLL_SEC)


def start_room_scan_thread():
    """스캔 보관 스레드를 한 번만 띄운다(서버 시작 때, 또는 첫 등록 요청 때)."""
    global _room_scan_thread
    if _room_scan_thread is None:
        _room_scan_thread = threading.Thread(target=_room_scan_loop, daemon=True)
        _room_scan_thread.start()


def _room_capture_try_build(entry):
    """보관한 스캔으로 지문을 만들어 본다. 됐으면 entry["token"] 을 채운다."""
    with _room_scan_lock:
        scans = list(_room_scans)
    token, used = room_match.build_fingerprint_token(entry["name"], entry["range"], scans)
    entry["used"] = used
    if token is not None:
        entry["token"] = token


def _room_capture_eta(used, now=None):
    """pending 등록이 끝나기까지 남은 초(추정). 스캔이 하나도 없으면 None.

    남은 스캔 수 × 15초에서 마지막 스캔 뒤 지난 시간을 뺀다. 그사이 자리를 옮기면
    비슷한 스캔이 처음부터 다시 쌓이고, 스캔이 실패하면 15초씩 밀리므로 추정치다.
    """
    with _room_scan_lock:
        stamp = _room_scan_stamp
    if not stamp or used <= 0:
        return None
    now = time.time() if now is None else now
    # 마지막 스캔 나이를 0~주기로 자른다(시계 어긋남·스캔 실패로 범위를 벗어날 수 있다)
    age = min(max(now - stamp, 0), ROOM_SCAN_INTERVAL_SEC)
    remaining_scans = max(ROOM_CAPTURE_SCANS_NEEDED - used, 1)
    eta = (remaining_scans - 1) * ROOM_SCAN_INTERVAL_SEC + (ROOM_SCAN_INTERVAL_SEC - age)
    return max(int(round(eta)), 0)


def _room_capture_public(ref, entry):
    """브라우저로 보내는 등록 상태 — 지문(BSSID·세기)은 넣지 않는다."""
    fingerprint = room_match.parse_token(entry["token"]) if entry.get("token") else None
    used = entry.get("used", 0)
    return {
        "ref": ref,
        "name": entry["name"],
        "range": entry["range"],
        "status": "ready" if fingerprint else "pending",
        "scans_used": used,
        "ap_count": len(fingerprint["aps"]) if fingerprint else 0,
        # pending 일 때만 남은 초(추정). 프론트가 받은 시각부터 1초마다 줄여 보여 준다
        "eta_sec": None if fingerprint else _room_capture_eta(used),
    }


def _room_captures_expire(now=None):
    now = time.time() if now is None else now
    for ref in [r for r, e in _room_captures.items() if now - e["created"] > ROOM_CAPTURE_TTL_SEC]:
        del _room_captures[ref]


def strip_room_fingerprints(value):
    """문자열 안의 지문 토큰을 "room:이름" 으로 줄인다 — API 응답용."""
    if not isinstance(value, str) or "room:" not in value:
        return value
    return _ROOM_TOKEN_FULL_RE.sub(lambda m: f"room:{m.group(1)}", value)


def strip_policy_for_response(policy):
    """정책 dict(또는 그 목록 행)의 network·raw_policy 에서 지문을 뺀다."""
    if not isinstance(policy, dict):
        return policy
    stripped = dict(policy)
    for key in ("network", "raw_policy"):
        if key in stripped:
            stripped[key] = strip_room_fingerprints(stripped[key])
    if "has_room" not in stripped:
        stripped["has_room"] = "room:" in str(policy.get("network", ""))
    return stripped


def _room_tokens_in_blob(blob):
    """정책 blob 의 network 칸들에서 지문 토큰 목록."""
    tokens = []
    for policy in parse_policy_blob(blob):
        for token in (policy.get("network") or "").split(","):
            token = token.strip()
            if token.startswith(room_match.ROOM_TOKEN_PREFIX) and room_match.parse_token(token):
                tokens.append(token)
    return tokens


def _iter_policy_blobs(storage_root):
    """storage_root 아래 정책 blob 들 — (경로, blob). 숨김 폴더(.qa_* 등)는 건너뛴다."""
    for current, dirs, files in os.walk(storage_root):
        dirs[:] = [d for d in dirs if not d.startswith(".")]
        for name in [None] + files:
            path = current if name is None else os.path.join(current, name)
            try:
                yield path, os.getxattr(path, XATTR_KEY).decode("utf-8")
            except (OSError, AttributeError):
                continue


def find_room_token_by_name(name, storage_target_file, storage_root):
    """저장된 정책에서 그 이름의 지문 토큰을 찾는다 — 대상 파일의 기존 것 우선, 없으면 범위 안 다른 정책."""
    try:
        own_blob = read_policy_blob(storage_target_file)
    except (OSError, AttributeError):
        own_blob = ""
    for token in _room_tokens_in_blob(own_blob):
        if room_match.token_name(token) == name:
            return token
    for _path, blob in _iter_policy_blobs(storage_root):
        for token in _room_tokens_in_blob(blob):
            if room_match.token_name(token) == name:
                return token
    return None


def list_room_names(storage_root):
    names = set()
    for _path, blob in _iter_policy_blobs(storage_root):
        for token in _room_tokens_in_blob(blob):
            names.add(room_match.token_name(token))
    return sorted(names)


def resolve_room_tokens(network, storage_target_file, storage_root):
    """저장 직전 network 칸의 방 토큰을 실제 지문 토큰으로 바꾼다. 못 바꾸면 ValueError.

      room:이름@ref  → 등록해 둔 지문(ready 여야 한다)
      room:이름      → 저장된 정책의 같은 이름 지문
      room:이름~…    → 그대로(형식만 검사)
    """
    if network in ("X", "", None) or "room:" not in network:
        return network
    resolved = []
    with _room_capture_lock:
        _room_captures_expire()
        captures = dict(_room_captures)
    for token in network.split(","):
        token = token.strip()
        if not token.startswith(room_match.ROOM_TOKEN_PREFIX):
            resolved.append(token)
            continue
        if "~" in token:
            if room_match.parse_token(token) is None:
                raise ValueError("Invalid room condition.")
            resolved.append(token)
            continue
        body = token[len(room_match.ROOM_TOKEN_PREFIX):]
        name, _, ref = body.partition("@")
        if not room_match.room_name_is_valid(name):
            raise ValueError("Invalid room name.")
        if ref:
            entry = captures.get(ref)
            if entry is None or entry["name"] != name:
                raise ValueError("Room capture not found or expired. Register the room again.")
            if not entry.get("token"):
                raise ValueError("Room capture is still collecting scans. Try again shortly.")
            resolved.append(entry["token"])
        else:
            found = find_room_token_by_name(name, storage_target_file, storage_root)
            if found is None:
                raise ValueError(f"Unknown room '{name}'. Register it first.")
            resolved.append(found)
    return ",".join(resolved)


def create_app(config=None):
    app = Flask(__name__)
    app.config.update({
        "CAAFS_POLICY_MANAGER_PUBLIC_KEY": os.environ.get(
            "CAAFS_POLICY_MANAGER_PUBLIC_KEY",
            "/etc/caafs/policy-manager-public.pem",
        ),
        "CAAFS_ADMIN_COOKIE_SECURE": os.environ.get(
            "CAAFS_ADMIN_COOKIE_SECURE", "false"
        ).lower() in {"1", "true", "yes", "on"},
        "CAAFS_ADMIN_ALLOWED_ORIGINS": os.environ.get(
            "CAAFS_ADMIN_ALLOWED_ORIGINS",
            "http://127.0.0.1:5173,http://localhost:5173",
        ),
    })
    if config:
        app.config.update(config)

    auth_manager = AdminAuthManager(app.config)
    app.extensions["caafs_admin_auth"] = auth_manager
    # 전체 허용 CORS 대신 로컬 정책 설정기 origin과 자격 증명만 허용한다.
    CORS(
        app,
        resources={r"/api/*": {"origins": sorted(auth_manager.allowed_origins)}},
        supports_credentials=True,
        allow_headers=["Content-Type", "X-CSRF-Token"],
        methods=["GET", "POST", "DELETE", "OPTIONS"],
    )

    @app.before_request
    def cleanup_expired_auth_state():
        # 프론트엔드의 주기적 요청을 이용해 별도 root/background 서비스 없이 정리한다.
        auth_manager.cleanup()

    @app.errorhandler(400)
    def bad_request(error):
        return jsonify({"error": "bad_request", "message": str(error)}), 400

    @app.errorhandler(404)
    def not_found(error):
        return jsonify({"error": "not_found", "message": str(error)}), 404

    @app.errorhandler(500)
    def internal_error(error):
        return jsonify({"error": "internal_server_error", "message": str(error)}), 500

    @app.after_request
    def refresh_admin_cookie(response):
        """정상 인증 활동에서 서버 세션과 브라우저 쿠키 만료를 함께 갱신한다."""
        session_id = getattr(g, "caafs_admin_session_id", None)
        if session_id:
            response.set_cookie(
                SESSION_COOKIE_NAME,
                session_id,
                max_age=int(app.config.get("CAAFS_ADMIN_SESSION_SECONDS", 30 * 60)),
                httponly=True,
                secure=bool(app.config["CAAFS_ADMIN_COOKIE_SECURE"]),
                samesite="Strict",
                path="/api",
            )
        return response

    @app.get("/api/context")
    def api_context():
        context = get_current_context()
        if "error" in context:
            return jsonify(context), 500
        return jsonify(context), 200

    @app.get("/api/auth/status")
    def api_auth_status():
        session = auth_manager.get_session(
            request.cookies.get(SESSION_COOKIE_NAME), touch=False
        )
        return jsonify({
            "authenticated": session is not None,
            "manager_configured": auth_manager.manager_configured(),
            "expires_at": session.expires_at if session else None,
            # HttpOnly 세션 쿠키를 가진 동일 브라우저만 이 값을 받을 수 있다.
            "csrf_token": session.csrf_token if session else None,
            "active_sessions": auth_manager.active_session_count(),
            # 비밀이 아닌 challenge 값이며 root 서명 없이는 권한으로 사용할 수 없다.
            "server_instance": auth_manager.instance_id,
        }), 200

    @app.post("/api/auth/exchange")
    def api_auth_exchange():
        try:
            auth_manager.require_allowed_origin()
            payload = request.get_json(silent=True) or {}
            session_id, csrf_token, expires_at = auth_manager.exchange(payload.get("token"))
        except AuthError as error:
            return auth_error_response(error)

        response = jsonify({
            "authenticated": True,
            "csrf_token": csrf_token,
            "expires_at": expires_at,
        })
        response.set_cookie(
            SESSION_COOKIE_NAME,
            session_id,
            max_age=int(app.config.get("CAAFS_ADMIN_SESSION_SECONDS", 30 * 60)),
            httponly=True,
            secure=bool(app.config["CAAFS_ADMIN_COOKIE_SECURE"]),
            samesite="Strict",
            path="/api",
        )
        return response, 200

    @app.post("/api/auth/logout")
    @admin_required(auth_manager, require_csrf=True, require_origin=True)
    def api_auth_logout():
        auth_manager.logout(request.cookies.get(SESSION_COOKIE_NAME))
        # after_request의 sliding cookie 갱신보다 logout 삭제가 우선해야 한다.
        g.caafs_admin_session_id = None
        response = jsonify({"authenticated": False, "message": "로그아웃되었습니다."})
        response.delete_cookie(
            SESSION_COOKIE_NAME,
            secure=bool(app.config["CAAFS_ADMIN_COOKIE_SECURE"]),
            httponly=True,
            samesite="Strict",
            path="/api",
        )
        return response, 200

    @app.post("/api/auth/revoke")
    def api_auth_revoke():
        """브라우저 세션이 아니라 root 서명 capability만 받는 로컬 CLI 전용 경로."""
        try:
            payload = request.get_json(silent=True) or {}
            revoked_count = auth_manager.revoke_all(payload.get("token"))
        except AuthError as error:
            return auth_error_response(error)
        return jsonify({
            "revoked": True,
            "revoked_sessions": revoked_count,
        }), 200

    @app.get("/api/files")
    @admin_required(auth_manager)
    def api_files():
        requested_path = request.args.get("path", "")

        try:
            root = get_file_browser_root()
            backing_root = get_policy_backing_root()
            logical_path = resolve_safe_browser_path(requested_path, root)
            absolute_path = browser_to_backing_path(logical_path, root, backing_root)
        except ValueError as e:
            return jsonify({"success": False, "error": str(e)}), 403

        if not os.path.exists(absolute_path):
            return jsonify({"success": False, "error": "Path does not exist."}), 404

        if not os.path.isdir(absolute_path):
            return jsonify({"success": False, "error": "Path is not a directory."}), 400

        try:
            entries = [
                serialize_file_entry(
                    os.path.join(absolute_path, entry_name),
                    backing_root,
                    browser_root=root,
                )
                for entry_name in os.listdir(absolute_path)
                if not entry_name.startswith(".")
            ]
        except PermissionError:
            return jsonify({"success": False, "error": "Permission denied."}), 403
        except OSError as e:
            return jsonify({"success": False, "error": f"Failed to list directory: {str(e)}"}), 500

        items = [entry for entry in entries if entry is not None]
        items.sort(key=lambda item: (item["type"] != "directory", item["name"].lower()))

        current_path = path_relative_to_root(absolute_path, backing_root)
        current_logical_path = backing_to_browser_path(absolute_path, backing_root, root)
        parent_path = None
        if current_path:
            parent_absolute_path = os.path.dirname(absolute_path)
            if is_path_within_root(backing_root, parent_absolute_path):
                parent_path = path_relative_to_root(parent_absolute_path, backing_root)

        return jsonify({
            "success": True,
            "root": root,
            "current_path": current_path,
            "current_absolute_path": current_logical_path,
            "parent_path": parent_path,
            "items": items
        }), 200

    @app.get("/api/policies")
    @admin_required(auth_manager)
    def api_policies():
        directory_path = request.args.get("path", "").strip()
        if not directory_path:
            return jsonify({"error": "missing_path", "message": "Query parameter 'path' is required."}), 400

        try:
            logical_directory_path, storage_directory_path = resolve_policy_storage_path(directory_path)
        except ValueError as e:
            return jsonify({"error": "path_outside_policy_roots", "message": str(e)}), 403

        if not os.path.isdir(storage_directory_path):
            return jsonify({"error": "invalid_path", "message": "The supplied path is not a valid directory."}), 400

        policies = []

        def collect_policies(storage_path, logical_path, file_name, target_type, is_scan_root=False):
            try:
                raw_policy = os.getxattr(storage_path, XATTR_KEY).decode("utf-8")
            except (OSError, AttributeError):
                # AttributeError: os.getxattr doesn't exist on non-Linux platforms
                # (e.g. running the test suite on Windows) -- treat as "no policy".
                return False

            parsed_policies = parse_policy_blob(raw_policy)
            if not parsed_policies:
                policies.append({
                    "file_name": file_name,
                    "target_file": logical_path,
                    "target_type": target_type,
                    "is_scan_root": is_scan_root,
                    "policy_state": "direct",
                    "raw_policy": raw_policy,
                    "parse_error": "Expected a supported 4-11 field policy format."
                })
                return True

            for parsed_policy in parsed_policies:
                policies.append({
                    "file_name": file_name,
                    "target_file": logical_path,
                    "target_type": target_type,
                    "is_scan_root": is_scan_root,
                    "policy_state": "direct",
                    **parsed_policy
                })
            return True

        # The scanned folder's own policy (if any) applies to every child below it that
        # doesn't have a more specific rule of its own -- surface it as a row too, not
        # just implicitly, so it can be seen/edited/deleted like any other policy.
        collect_policies(
            storage_directory_path,
            logical_directory_path,
            "(스캔 폴더 자체)",
            "directory",
            is_scan_root=True,
        )

        try:
            directory_entries = os.listdir(storage_directory_path)
        except OSError as e:
            return jsonify({"error": "list_directory_failed", "message": str(e)}), 500

        policyless_entries = []
        for entry_name in directory_entries:
            entry_path = os.path.join(storage_directory_path, entry_name)
            logical_entry_path = os.path.join(logical_directory_path, entry_name)
            if os.path.isdir(entry_path):
                has_policy = collect_policies(entry_path, logical_entry_path, entry_name, "directory")
                if not has_policy:
                    policyless_entries.append((logical_entry_path, entry_name, "directory"))
            elif os.path.isfile(entry_path):
                has_policy = collect_policies(entry_path, logical_entry_path, entry_name, "file")
                if not has_policy:
                    policyless_entries.append((logical_entry_path, entry_name, "file"))

        context = get_current_context()
        now = datetime.now()
        if "error" not in context:
            annotate_priority_preview(policies, context, now.hour, now.minute, now.isoweekday())

        scan_root_effective_policy = None
        for policy in policies:
            if policy.get("is_scan_root") and policy.get("effective_now"):
                scan_root_effective_policy = {
                    "rule_id": policy["rule_id"],
                    "action": policy["action"],
                    "hide": policy.get("hide", False),
                    "note": (
                        "이 폴더 자체에 지금 적용 중인 정책입니다. "
                        "자체 규칙이 없는 하위 항목은 이 정책의 영향을 받을 수 있습니다."
                    )
                }
                break

        for target_file, file_name, target_type in policyless_entries:
            storage_target = browser_to_backing_path(
                target_file, get_file_browser_root(), get_policy_backing_root()
            )
            inheritance = resolve_inherited_policy_preview(
                storage_target,
                context if "error" not in context else None,
                now.hour,
                now.minute,
                now.isoweekday(),
            )
            inherited = inheritance["source"] is not None
            policies.append({
                "file_name": file_name,
                "target_file": target_file,
                "target_type": target_type,
                "is_scan_root": False,
                "policy_state": "inherited" if inherited else "none",
                "direct_policies": [],
                "direct_policy_present": False,
                "inherited_from": inheritance["source"],
                "applied_policy_source": inheritance["source"] if inheritance["effective_policy"] else None,
                "inheritance_depth": inheritance["depth"],
                "inherited_policies": inheritance["policies"],
                "effective_action": inheritance["effective_policy"].get("action") if inheritance["effective_policy"] else None,
                "effective_hide": inheritance["effective_policy"].get("hide", False) if inheritance["effective_policy"] else False,
                "inherited_rule_id": inheritance["effective_policy"].get("rule_id") if inheritance["effective_policy"] else None,
            })

        return jsonify({
            # 지문(BSSID·세기)은 브라우저로 내보내지 않는다 — room:이름 으로 줄인다
            "policies": [strip_policy_for_response(policy) for policy in policies],
            "scan_root_effective_policy": scan_root_effective_policy
        }), 200

    @app.post("/api/policy")
    @admin_required(auth_manager, require_csrf=True, require_origin=True)
    def api_set_policy():
        payload = request.get_json(silent=True) or {}
        payload.setdefault("process", "X")
        payload.setdefault("network", "X")
        payload.setdefault("device", "X")
        payload.setdefault("weekdays", "X")
        payload.setdefault("mode", "match")
        required_fields = ["target_file", "policy_root", "rule_id", "start", "end", "wifi", "bt", "process", "network", "device", "action"]
        missing_fields = [field for field in required_fields if field not in payload]
        if missing_fields:
            return jsonify({
                "error": "missing_fields",
                "message": "Required JSON fields are missing.",
                "fields": missing_fields
            }), 400

        target_file = str(payload["target_file"]).strip()
        try:
            logical_target_file, storage_target_file = resolve_policy_storage_path(target_file)
        except ValueError as e:
            return jsonify({"error": "target_outside_policy_roots", "message": str(e)}), 403
        if not os.path.exists(storage_target_file):
            return jsonify({"error": "invalid_target_file", "message": "Target file or directory does not exist."}), 400

        policy_root_raw = str(payload["policy_root"]).strip()
        if not policy_root_raw:
            return jsonify({"error": "invalid_policy_root", "message": "Policy root is required."}), 400
        try:
            _logical_policy_root, storage_policy_root = resolve_policy_storage_path(policy_root_raw)
        except ValueError as e:
            return jsonify({"error": "policy_root_outside_policy_roots", "message": str(e)}), 403
        target_realpath = os.path.realpath(storage_target_file)
        if not os.path.isdir(storage_policy_root):
            return jsonify({"error": "invalid_policy_root", "message": "Policy root is not a valid directory."}), 400
        if not is_path_within_root(storage_policy_root, target_realpath):
            return jsonify({
                "error": "target_outside_policy_root",
                "message": "Target file must be inside policy_root."
            }), 400

        action = str(payload["action"]).strip()
        if action not in VALID_ACTIONS:
            return jsonify({
                "error": "invalid_action",
                "message": f"Action must be one of: {', '.join(sorted(VALID_ACTIONS))}."
            }), 400

        rule_id = str(payload["rule_id"]).strip()
        if not rule_id:
            return jsonify({"error": "invalid_rule_id", "message": "Rule ID must not be empty."}), 400

        try:
            payload["weekdays"] = normalize_weekdays(payload.get("weekdays"))
            validate_time_ranges(payload["start"], payload["end"])
        except ValueError as e:
            return jsonify({"error": "invalid_schedule", "message": str(e)}), 400

        try:
            for field in CONTEXT_CONDITION_FIELDS:
                payload[field] = normalize_context_condition(payload.get(field))
            # wifi 는 min<K> 토큰 형식과 K ≤ 물리 AP 수를 추가로 본다
            payload["wifi"] = normalize_wifi_condition(payload["wifi"])
            payload["mode"] = normalize_policy_mode(payload.get("mode"))
        except ValueError as e:
            return jsonify({"error": "invalid_policy_condition", "message": str(e)}), 400

        if payload["mode"] == "mismatch" and not policy_has_configured_condition(payload):
            return jsonify({
                "error": "invalid_policy_condition",
                "message": "At least one time, weekday, or context condition is required for mismatch mode."
            }), 400

        # network 의 방 조건(room:이름@ref / room:이름)을 서버가 가진 실제 지문으로 바꿔 넣는다
        try:
            payload["network"] = resolve_room_tokens(payload["network"], storage_target_file, storage_policy_root)
        except ValueError as e:
            return jsonify({"error": "invalid_room_condition", "message": str(e)}), 400

        policy_string = format_policy_string(payload)
        with POLICY_WRITE_LOCK:
            conflicting_target = find_rule_id_conflict(storage_policy_root, target_realpath, rule_id)
            if conflicting_target:
                browser_root = get_file_browser_root()
                backing_root = get_policy_backing_root()
                logical_conflict = (
                    backing_to_browser_path(conflicting_target, backing_root, browser_root)
                    if is_path_within_root(backing_root, conflicting_target)
                    else conflicting_target
                )
                return jsonify({
                    "error": "duplicate_rule_id",
                    "message": f"Rule ID '{rule_id}' is already used by another policy under policy_root.",
                    "conflicting_target_file": logical_conflict
                }), 409
            try:
                cache_update_token = begin_policy_cache_update()
            except OSError as e:
                return jsonify({
                    "error": "cache_invalidation_unavailable",
                    "message": f"Policy was not changed because cache invalidation could not start: {e}",
                }), 503
            try:
                existing_policy_blob = read_policy_blob(storage_target_file)
                existing_policies = [
                    policy
                    for policy in parse_policy_blob(existing_policy_blob)
                    if policy["rule_id"] != rule_id
                ]
                existing_policies.append(parse_policy_string(policy_string))
                next_policy_blob = format_policy_blob(existing_policies)
                encoded_blob = next_policy_blob.encode("utf-8")
                # 정책은 파일 하나에 blob 으로 모여 저장된다. 한도를 넘으면 setxattr 이
                # 통째로 실패하므로(원자적이라 기존 값은 남는다) 먼저 이유를 알려준다.
                if len(encoded_blob) > MAX_POLICY_BLOB_BYTES:
                    try:
                        finish_policy_cache_update(cache_update_token, committed=False)
                    except OSError:
                        # 쓰기는 시작하지 않았고 FUSE는 안전한 비캐시 경로를 유지한다.
                        pass
                    return jsonify({
                        "error": "policy_too_long",
                        "message": (
                            f"이 파일에 걸 수 있는 정책 용량을 넘었습니다 "
                            f"({len(encoded_blob)}B / 한도 {MAX_POLICY_BLOB_BYTES}B, "
                            f"현재 규칙 {len(existing_policies)}개). "
                            f"쓰지 않는 규칙을 지우고 다시 시도하세요."
                        )
                    }), 400
                os.setxattr(storage_target_file, XATTR_KEY, encoded_blob)
            except OSError as e:
                try:
                    finish_policy_cache_update(cache_update_token, committed=False)
                except OSError:
                    # Leaving UPDATING published intentionally keeps FUSE on
                    # the safe uncached path until an operator invalidates it.
                    pass
                # 사전 검사를 통과해도 같은 파일에 다른 xattr 이 있으면 블록을 나눠 쓰므로
                # 한도가 더 낮아진다. 그 구간은 여기서 잡는다. errno 는 파일시스템마다 다르다.
                if e.errno in (errno.ENOSPC, errno.E2BIG, errno.ERANGE):
                    return jsonify({
                        "error": "policy_too_long",
                        "message": (
                            f"파일시스템이 이 크기의 정책을 더 받지 못합니다 "
                            f"({len(encoded_blob)}B). 쓰지 않는 규칙을 지우고 다시 시도하세요."
                        ),
                        "detail": str(e)
                    }), 400
                return jsonify({
                    "error": "setxattr_failed",
                    "message": "정책 저장에 실패했습니다.",
                    "detail": str(e)
                }), 500

            try:
                finish_policy_cache_update(cache_update_token, committed=True)
            except OSError as e:
                return jsonify({
                    "error": "cache_invalidation_incomplete",
                    "message": (
                        "Policy was written, but cache invalidation could not finish; "
                        "FUSE will stay on the safe uncached path."
                    ),
                    "detail": str(e),
                    "policy_applied": True,
                }), 503

        return jsonify({
            "message": "Policy applied successfully.",
            "target_file": logical_target_file,
            # 응답에는 지문을 싣지 않는다 — room:이름 으로 줄인다
            "policy": strip_policy_for_response(parse_policy_string(policy_string)),
            "policies": [strip_policy_for_response(policy) for policy in existing_policies],
            "raw_policy": strip_room_fingerprints(next_policy_blob)
        }), 200

    # ---- 방 조건 등록 ----------------------------------------------------
    @app.post("/api/room-capture")
    def api_room_capture():
        """지금 위치를 방으로 — 최근 스캔으로 지문을 만들어 서버에 두고 ref 만 돌려준다."""
        payload = request.get_json(silent=True) or {}
        name = str(payload.get("name") or "").strip()
        rng = room_match.range_name(payload.get("range") or room_match.DEFAULT_RANGE)
        if not room_match.room_name_is_valid(name):
            return jsonify({
                "error": "invalid_room_name",
                "message": "방 이름은 비어 있지 않고 31바이트(한글 약 10자) 이하, , | : ~ ; = 와 탭·줄바꿈 없이."
            }), 400
        if rng is None:
            return jsonify({"error": "invalid_room_range", "message": "범위는 좁게 / 보통 / 넓게 중 하나."}), 400

        start_room_scan_thread()
        room_scan_observe(get_current_context())      # 스레드가 막 떴어도 지금 스캔은 들어가게

        entry = {"name": name, "range": rng, "token": None, "used": 0, "created": time.time()}
        _room_capture_try_build(entry)
        ref = secrets.token_hex(8)
        with _room_capture_lock:
            _room_captures_expire()
            _room_captures[ref] = entry
        return jsonify(_room_capture_public(ref, entry)), 200

    @app.get("/api/room-capture/<ref>")
    def api_room_capture_status(ref):
        """등록 상태 — pending 이면 그사이 모인 스캔으로 다시 만들어 본다(자동 완료)."""
        with _room_capture_lock:
            _room_captures_expire()
            entry = _room_captures.get(ref)
        if entry is None:
            return jsonify({"error": "room_capture_not_found", "message": "등록 요청이 없거나 만료됐습니다."}), 404
        if not entry.get("token"):
            room_scan_observe(get_current_context())
            _room_capture_try_build(entry)
        return jsonify(_room_capture_public(ref, entry)), 200

    @app.get("/api/rooms")
    def api_rooms():
        """저장된 정책들에 있는 방 이름 목록 — 이름만."""
        directory_path = request.args.get("path", "").strip()
        if not directory_path:
            return jsonify({"error": "missing_path", "message": "Query parameter 'path' is required."}), 400
        try:
            _logical, storage_path = resolve_policy_storage_path(directory_path)
        except ValueError as e:
            return jsonify({"error": "path_outside_policy_roots", "message": str(e)}), 403
        if not os.path.isdir(storage_path):
            return jsonify({"error": "invalid_path", "message": "The supplied path is not a valid directory."}), 400
        return jsonify({"rooms": list_room_names(storage_path)}), 200

    @app.delete("/api/policy")
    @admin_required(auth_manager, require_csrf=True, require_origin=True)
    def api_delete_policy():
        payload = request.get_json(silent=True) or {}
        target_file = (payload.get("target_file") or request.args.get("target_file") or "").strip()
        if not target_file:
            return jsonify({"error": "missing_target_file", "message": "target_file is required."}), 400

        try:
            logical_target_file, storage_target_file = resolve_policy_storage_path(target_file)
        except ValueError as e:
            return jsonify({"error": "target_outside_policy_roots", "message": str(e)}), 403
        if not os.path.exists(storage_target_file):
            return jsonify({"error": "invalid_target_file", "message": "Target file or directory does not exist."}), 400

        rule_id = str(payload.get("rule_id") or request.args.get("rule_id") or "").strip()

        with POLICY_WRITE_LOCK:
            if rule_id:
                existing_policies = parse_policy_blob(read_policy_blob(storage_target_file))
                next_policies = [policy for policy in existing_policies if policy["rule_id"] != rule_id]

                if len(next_policies) == len(existing_policies):
                    return jsonify({
                        "message": "No matching policy existed on the target file.",
                        "target_file": target_file,
                        "rule_id": rule_id
                    }), 200

            try:
                cache_update_token = begin_policy_cache_update()
            except OSError as e:
                return jsonify({
                    "error": "cache_invalidation_unavailable",
                    "message": f"Policy was not changed because cache invalidation could not start: {e}",
                }), 503

            try:
                if rule_id and next_policies:
                    os.setxattr(storage_target_file, XATTR_KEY, format_policy_blob(next_policies).encode("utf-8"))
                else:
                    os.removexattr(storage_target_file, XATTR_KEY)
            except OSError as e:
                try:
                    finish_policy_cache_update(cache_update_token, committed=False)
                except OSError:
                    pass
                return jsonify({
                    "message": "No policy xattr existed on the target file.",
                    "target_file": target_file,
                    "detail": str(e)
                }), 200

            try:
                finish_policy_cache_update(cache_update_token, committed=True)
            except OSError as e:
                return jsonify({
                    "error": "cache_invalidation_incomplete",
                    "message": (
                        "Policy was removed, but cache invalidation could not finish; "
                        "FUSE will stay on the safe uncached path."
                    ),
                    "detail": str(e),
                    "policy_applied": True,
                }), 503

        return jsonify({"message": "Policy removed successfully.", "target_file": logical_target_file, "rule_id": rule_id or None}), 200

    return app


def decode_c_string(value):
    return bytes(value).split(b"\0", 1)[0].decode("utf-8", errors="ignore")


def get_file_browser_root():
    configured_root = os.environ.get(FILE_BROWSER_ROOT_ENV, DEFAULT_FILE_BROWSER_ROOT)
    return os.path.realpath(os.path.abspath(os.path.expanduser(configured_root)))


def get_policy_backing_root():
    configured_root = os.environ.get(POLICY_BACKING_ROOT_ENV)
    if not configured_root:
        # A custom browser root historically meant "read this directory directly".
        # Preserve that development/test behavior unless a distinct backing root is
        # explicitly configured. The production defaults remain mount -> backing.
        configured_root = (
            os.environ.get(FILE_BROWSER_ROOT_ENV)
            or DEFAULT_POLICY_BACKING_ROOT
        )
    return os.path.realpath(os.path.abspath(os.path.expanduser(configured_root)))


def resolve_safe_browser_path(requested_path, root=None):
    root = root or get_file_browser_root()
    requested_path = str(requested_path or "").strip()

    if os.path.isabs(requested_path):
        candidate = requested_path
    else:
        candidate = os.path.join(root, requested_path)

    candidate = os.path.realpath(os.path.abspath(os.path.expanduser(candidate)))
    if not is_path_within_root(root, candidate):
        raise ValueError("Path is outside the allowed file browser root.")

    return candidate


def browser_to_backing_path(logical_path, browser_root=None, backing_root=None):
    browser_root = browser_root or get_file_browser_root()
    backing_root = backing_root or get_policy_backing_root()
    logical_path = resolve_safe_browser_path(logical_path, browser_root)
    relative_path = os.path.relpath(logical_path, browser_root)
    candidate = os.path.realpath(os.path.join(backing_root, relative_path))
    if not is_path_within_root(backing_root, candidate):
        raise ValueError("Path is outside the policy backing root.")
    return candidate


def backing_to_browser_path(storage_path, backing_root=None, browser_root=None):
    backing_root = backing_root or get_policy_backing_root()
    browser_root = browser_root or get_file_browser_root()
    storage_path = os.path.realpath(storage_path)
    if not is_path_within_root(backing_root, storage_path):
        raise ValueError("Path is outside the policy backing root.")
    relative_path = os.path.relpath(storage_path, backing_root)
    return os.path.normpath(os.path.join(browser_root, relative_path))


def resolve_policy_storage_path(requested_path):
    """Return (UI/logical path, backing path) for policy administration.

    Paths under CAAFS_FILE_ROOT are always translated to the management backing
    root so deny+hide cannot blind the policy manager. Direct paths outside that
    root retain the legacy test/development behavior only when no explicit
    CAAFS_POLICY_BACKING_ROOT is configured.
    """
    browser_root = get_file_browser_root()
    backing_root = get_policy_backing_root()
    requested_path = os.path.expanduser(str(requested_path or "").strip())
    if not os.path.isabs(requested_path):
        requested_path = os.path.join(browser_root, requested_path)
    requested_path = os.path.realpath(os.path.abspath(requested_path))

    if is_path_within_root(browser_root, requested_path):
        return requested_path, browser_to_backing_path(
            requested_path, browser_root, backing_root
        )

    if is_path_within_root(backing_root, requested_path):
        return backing_to_browser_path(
            requested_path, backing_root, browser_root
        ), requested_path

    if os.environ.get(POLICY_BACKING_ROOT_ENV):
        raise ValueError("Path is outside the configured policy roots.")

    return requested_path, requested_path


def is_path_within_root(root, candidate):
    try:
        return os.path.commonpath([root, candidate]) == root
    except ValueError:
        return False


def path_relative_to_root(path, root):
    relative_path = os.path.relpath(path, root)
    return "" if relative_path == "." else relative_path


def serialize_file_entry(path, root, browser_root=None):
    try:
        real_path = os.path.realpath(path)
        if not is_path_within_root(root, real_path):
            return None

        stat_result = os.stat(real_path)
    except PermissionError:
        return None
    except OSError:
        return None

    if os.path.isdir(real_path):
        entry_type = "directory"
        size = None
        selectable = False
    elif os.path.isfile(real_path):
        entry_type = "file"
        size = stat_result.st_size
        selectable = True
    else:
        return None

    logical_path = (
        backing_to_browser_path(real_path, root, browser_root)
        if browser_root is not None
        else real_path
    )

    return {
        "name": os.path.basename(path),
        "path": path_relative_to_root(real_path, root),
        "absolute_path": logical_path,
        "type": entry_type,
        "size": size,
        "modified_at": int(stat_result.st_mtime),
        "selectable": selectable
    }


def split_processes_for_display(processes):
    visible_processes = []
    hidden_processes = []

    for process in dedupe_processes_by_path(processes):
        classified_process = {
            **process,
            **classify_process(process)
        }

        if classified_process["classification"] == "visible":
            visible_processes.append(classified_process)
        else:
            hidden_processes.append(classified_process)

    return visible_processes, hidden_processes


def dedupe_processes_by_path(processes):
    grouped = {}

    for process in processes:
        path = process.get("path") or ""
        name = process.get("name") or ""
        key = path or name
        if not key:
            continue

        if key not in grouped:
            grouped[key] = {
                **process,
                "pids": [],
                "process_count": 0
            }

        grouped[key]["pids"].append(process["pid"])
        grouped[key]["process_count"] = len(grouped[key]["pids"])

    return list(grouped.values())


def classify_process(process):
    process_name = (process.get("name") or "").lower()
    process_text = f"{process_name} {process.get('path', '')}".lower()

    for keyword in APP_NAME_KEYWORDS:
        if keyword.lower() in process_name:
            return {
                "classification": "visible",
                "classification_reason": f"matched app name keyword: {keyword}"
            }

    for keyword in IGNORE_KEYWORDS:
        if keyword.lower() in process_text:
            return {
                "classification": "hidden",
                "classification_reason": f"matched ignore keyword: {keyword}"
            }

    for keyword in APP_KEYWORDS:
        if keyword.lower() in process_text:
            return {
                "classification": "visible",
                "classification_reason": f"matched app keyword: {keyword}"
            }

    return {
        "classification": "hidden",
        "classification_reason": "no app keyword matched"
    }


def read_policy_blob(target_file):
    try:
        return os.getxattr(target_file, XATTR_KEY).decode("utf-8")
    except (OSError, UnicodeDecodeError, AttributeError):
        # AttributeError: os.getxattr doesn't exist on non-Linux platforms
        # (e.g. running the test suite on Windows) -- treat as "no policy".
        return ""


def parse_policy_blob(policy_blob):
    return [
        parsed_policy
        for parsed_policy in (
            parse_policy_string(line.strip())
            for line in policy_blob.splitlines()
            if line.strip()
        )
        if parsed_policy
    ]


def format_policy_blob(policies):
    return POLICY_SEPARATOR.join(format_policy_string(policy) for policy in policies)


def parse_policy_string(policy_string):
    parts = policy_string.split("|")
    option_enabled = False
    network = device = "X"
    weekdays = "X"
    mode = "match"
    if parts and parts[-1].strip().startswith("mode:"):
        try:
            mode = normalize_policy_mode(parts[-1].strip()[5:])
        except ValueError:
            return None
        parts = parts[:-1]
    if len(parts) == 4:
        rule_id, start, end, action = parts
        wifi = bt = process = "X"
    elif len(parts) == 6:
        rule_id, start, end, wifi, bt, action = parts
        process = "X"
    elif len(parts) == 7:
        if parts[6].strip().lower() in ("true", "false"):
            rule_id, start, end, wifi, bt, action, option = parts
            process = "X"
            option_enabled = option.strip().lower() == "true"
        else:
            rule_id, start, end, wifi, bt, process, action = parts
    elif len(parts) == 8:
        rule_id, start, end, wifi, bt, process, action, option = parts
        option_enabled = option.strip().lower() == "true"
    elif len(parts) == 9:
        rule_id, start, end, wifi, bt, process, network, device, action = parts
    elif len(parts) == 10:
        rule_id, start, end, wifi, bt, process, network, device, action, trailing = parts
        if trailing.strip().lower() in ("true", "false"):
            option_enabled = trailing.strip().lower() == "true"
        else:
            weekdays = trailing
    elif len(parts) == 11:
        rule_id, start, end, wifi, bt, process, network, device, action, option, weekdays = parts
        if option.strip().lower() not in ("true", "false"):
            return None
        option_enabled = option.strip().lower() == "true"
    else:
        return None

    rule_id, start, end, wifi, bt, process, network, device, raw_action = (
        value.strip()
        for value in (rule_id, start, end, wifi, bt, process, network, device, action)
    )
    try:
        weekdays = normalize_weekdays(weekdays)
        validate_time_ranges(start, end, allow_legacy=True)
        wifi, bt, process, network, device = (
            normalize_context_condition(value)
            for value in (wifi, bt, process, network, device)
        )
        # 저장된 wifi 의 min 토큰 형식이 틀리면 잘못된 줄로 본다(C 는 이런 줄을 무시한다)
        wifi = normalize_wifi_condition(wifi, check_count=False)
        # network 의 방 토큰은 지문까지 온전해야 한다 — 틀리면 잘못된 줄(C 데몬도 그 줄을 무시한다).
        # 이름만 있는 "room:이름" 은 저장 직전 resolve_room_tokens() 가 지문으로 바꾸므로 저장본에는 없다
        for token in ([] if network == "X" else network.split(",")):
            if token.startswith(room_match.ROOM_TOKEN_PREFIX) and room_match.parse_token(token) is None:
                raise ValueError("invalid room token")
    except ValueError:
        return None
    action = "deny" if raw_action == "hide" else raw_action
    parsed_policy = {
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
        "hide": raw_action == "hide" or (action == "deny" and option_enabled),
        "auto_close": action.strip() == "auto_run" and option_enabled
    }
    if mode == "mismatch" and not policy_has_configured_condition(parsed_policy):
        return None
    return parsed_policy


def format_policy_string(payload):
    fields = [
        normalize_policy_value(payload[field])
        if field not in CONTEXT_CONDITION_FIELDS else normalize_context_condition(payload[field])
        for field in ["rule_id", "start", "end", "wifi", "bt", "process", "network", "device", "action"]
    ]
    if fields[-1] == "deny":
        fields.append("true" if payload.get("hide") is True else "false")
    elif fields[-1] == "auto_run":
        fields.append("true" if payload.get("auto_close") is True else "false")
    weekdays = normalize_weekdays(payload.get("weekdays"))
    if weekdays != "X":
        fields.append(weekdays)
    fields.append(f"mode:{normalize_policy_mode(payload.get('mode'))}")
    return "|".join(fields)


def find_rule_id_conflict(policy_root, target_file, rule_id):
    """Return another file or directory below policy_root that already uses rule_id."""
    target_file = os.path.realpath(target_file)
    for root, _dirs, files in os.walk(policy_root):
        candidate_paths = [root] + [os.path.join(root, file_name) for file_name in files]
        for candidate_path in candidate_paths:
            candidate = os.path.realpath(candidate_path)
            if candidate == target_file:
                continue
            for policy in parse_policy_blob(read_policy_blob(candidate)):
                if policy["rule_id"].strip() == rule_id:
                    return candidate
    return None


def normalize_policy_value(value):
    if isinstance(value, list):
        cleaned_values = [str(item).strip() for item in value if str(item).strip()]
        return ",".join(cleaned_values) if cleaned_values else "X"

    text_value = str(value).strip()
    return text_value if text_value else "X"


CONTEXT_CONDITION_FIELDS = ("wifi", "bt", "process", "network", "device")


def normalize_policy_mode(value):
    mode = str(value or "match").strip().lower()
    if mode not in ("match", "mismatch"):
        raise ValueError("Policy mode must be match or mismatch.")
    return mode


def policy_has_configured_condition(policy):
    """Return whether the policy has a real schedule or context predicate."""
    try:
        weekdays = normalize_weekdays(policy.get("weekdays"))
        schedule_restricted = (
            normalize_policy_value(policy.get("start")) != "X" or
            normalize_policy_value(policy.get("end")) != "X" or
            weekdays != "X"
        )
        if schedule_restricted:
            return True
        return any(parse_context_condition(policy.get(field)) not in ([], None)
                   for field in CONTEXT_CONDITION_FIELDS)
    except ValueError:
        return False


def normalize_context_condition(value):
    """Validate and normalize a positive CSV (A,B) or X."""
    if isinstance(value, list):
        if not value:
            return "X"
        text_value = ",".join(str(item) for item in value)
    else:
        text_value = str(value).strip() if value is not None else ""
    if text_value.upper() == "X":
        return "X"
    if not text_value:
        raise ValueError("Context conditions must be X or A,B with no empty values.")

    values = [item.strip() for item in text_value.split(",")]
    if (any(not item for item in values) or any("!" in item for item in values) or
            any(item.upper() == "X" for item in values)):
        raise ValueError("Context conditions must be X or A,B with no empty or mixed values.")
    return ",".join(values)


# ----------------------------------------------------------------------------
# wifi 필드의 K-of-N (min<K> 토큰) — src/policy_eval.c 의 wifi_min_k()/wifi_matches() 와 같은 규칙.
# 한쪽을 바꾸면 다른 쪽과 src/external_app.py 도 같이 바꾼다.
#   "aa:..,bb:.."       → 토큰 없음. 옛 OR 판정
#   "min3,aa:..,bb:.."  → 등록 BSSID 중 로컬 관리 MAC 을 빼고, 지금 보이는 것을
#                         앞 5바이트(기기 키) 단위로 세어 K 대 이상이면 참
# ----------------------------------------------------------------------------
WIFI_DEVICE_KEY_LEN = 14   # "aa:bb:cc:dd:ee" — 같은 AP 의 SSID 별 BSSID 는 보통 여기까지 같다


def parse_wifi_min_token(token):
    """'min3' → 3 / min 토큰이 아니면 0 / min 인데 형식이 틀리면 -1 (K 는 1~WIFI_CONTEXT_NEEDED)."""
    text = str(token).strip()
    if not text.startswith("min"):
        return 0
    digits = text[3:]
    if not digits.isdigit():
        return -1
    k = int(digits)
    return k if 1 <= k <= WIFI_CONTEXT_NEEDED else -1


def bssid_is_locally_administered(bssid):
    """첫 바이트의 로컬 관리 비트(0x02). 형식이 이상해도 True — 세지 않는 쪽이 안전하다."""
    try:
        return bool(int(str(bssid)[:2], 16) & 0x02)
    except ValueError:
        return True


def wifi_device_key(bssid):
    return str(bssid).strip().lower()[:WIFI_DEVICE_KEY_LEN]


def split_wifi_condition(values):
    """wifi CSV 목록 → (K, 등록 BSSID 목록). 잘못된 min 토큰이면 ValueError.

    K 가 0 이면 토큰이 없는 옛 형식이고 등록 목록은 전체다.
    """
    if not values:
        return 0, []
    k = parse_wifi_min_token(values[0])
    if k < 0:
        raise ValueError("Wi-Fi min token must be min1 through min%d." % WIFI_CONTEXT_NEEDED)
    if any(parse_wifi_min_token(item) != 0 for item in values[1:]):
        raise ValueError("Wi-Fi min token may only be the first item.")
    if k == 0:
        return 0, list(values)
    registered = list(values[1:])
    if not registered:
        raise ValueError("Wi-Fi min token needs at least one BSSID.")
    return k, registered


def wifi_physical_ap_count(bssids):
    """로컬 관리 MAC 을 빼고 기기 키 종류 수 — K 가 가질 수 있는 최댓값."""
    return len({wifi_device_key(b) for b in bssids if not bssid_is_locally_administered(b)})


def normalize_wifi_condition(value, check_count=True):
    """wifi 필드 정규화 + min 토큰 검사.

    check_count=True(저장할 때)면 K 가 등록 목록의 물리 AP 수를 넘을 때도 거부한다 —
    절대 만족할 수 없는 정책이기 때문이다. 저장된 값을 읽을 때는 형식만 본다(C 판정과 같음).
    """
    normalized = normalize_context_condition(value)
    if normalized == "X":
        return normalized
    k, registered = split_wifi_condition(normalized.split(","))
    if check_count and k > 0 and k > wifi_physical_ap_count(registered):
        raise ValueError(
            "Wi-Fi min%d needs at least %d physical APs; locally administered BSSIDs are not counted." % (k, k))
    return normalized


def parse_context_condition(raw_value):
    """Return CSV values, or None for a malformed stored xattr field."""
    try:
        normalized = normalize_context_condition(raw_value)
    except ValueError:
        return None
    if normalized == "X":
        return []
    return normalized.split(",")


def normalize_weekdays(value):
    """Return ISO weekday CSV (Monday=1 ... Sunday=7), or X when unrestricted."""
    if value is None or value == "":
        return "X"
    raw_value = ",".join(str(item) for item in value) if isinstance(value, list) else str(value)
    raw_value = raw_value.strip()
    if raw_value.upper() == "X":
        return "X"
    raw_values = raw_value.split(",")
    days = []
    for raw_value in raw_values:
        text = str(raw_value).strip()
        if not text.isdigit() or not 1 <= int(text) <= 7:
            raise ValueError("Weekdays must be a CSV of ISO values 1 through 7.")
        day = int(text)
        if day not in days:
            days.append(day)
    normalized = ",".join(str(day) for day in sorted(days)) if days else "X"
    return normalized


# ============================================================================
# Priority preview (UI display only)
#
# These functions estimate, for the policy configurator dashboard, which policy
# would actually take effect right now. They are NOT the enforcement engine --
# the FUSE daemon (src/fuse_passthrough.c) makes the real decision at access time
# and does not call into this code. This is an independent, preview-only mirror
# of the same context-matching semantics. Inherited-source metadata walks from
# the target's parent through the configured backing root, like FUSE. If the
# real matching semantics change, this needs to be updated separately.
# ============================================================================
def _condition_values(raw_value):
    text_value = (raw_value or "").strip()
    if not text_value or text_value.upper() == "X":
        return None
    return [item.strip() for item in text_value.split(",") if item.strip()]


def _values_match(condition_values, available_values):
    if condition_values is None:
        return True
    return bool(set(condition_values) & set(available_values))


def _context_condition_matches(raw_value, available_values):
    values = parse_context_condition(raw_value)
    if values is None:
        return False
    if not values:
        return True
    return bool(set(values) & set(available_values))


def network_kind_groups(values):
    """network 토큰을 종류(첫 ':' 앞, 없으면 값 전체)별로 묶는다 — {종류: [토큰...]} (순서 유지)."""
    groups = {}
    for token in values:
        kind = token.split(":", 1)[0]
        groups.setdefault(kind, []).append(token)
    return groups


def _network_condition_matches(raw_value, available_values):
    """network 필드 판정 — 종류가 **다르면 AND, 같으면 OR** (policy_eval.c 의 network_matches() 와 같다).

    2026-09-30 변경 — 전에는 전부 OR 였다. 같은 규칙이 external_app.py 에도 있다.
    """
    values = parse_context_condition(raw_value)
    if values is None:
        return False
    if not values:
        return True
    available = set(available_values)
    return all(any(token in available for token in tokens)
               for tokens in network_kind_groups(values).values())


def _wifi_condition_matches(raw_value, scanned_bssids):
    """wifi 필드 미리보기 판정 — policy_eval.c 의 wifi_matches() 와 같은 규칙."""
    values = parse_context_condition(raw_value)
    if values is None:
        return False
    if not values:
        return True
    try:
        k, registered = split_wifi_condition(values)
    except ValueError:
        return False
    if k == 0:
        # 옛 OR — 완전 일치(대소문자 구분) 그대로
        return bool(set(registered) & set(scanned_bssids))
    wanted = {b.strip().lower() for b in registered}
    seen_devices = {
        wifi_device_key(b)
        for b in scanned_bssids
        if b and not bssid_is_locally_administered(b) and b.strip().lower() in wanted
    }
    return len(seen_devices) >= k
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


def validate_time_ranges(start_raw, end_raw, allow_legacy=False):
    starts = _condition_values(start_raw)
    ends = _condition_values(end_raw)
    if starts is None and ends is None:
        return
    if starts is None or ends is None or len(starts) != len(ends):
        raise ValueError("Start and end times must be paired.")
    if any(_parse_time_token(start, allow_legacy=allow_legacy) is None or
           _parse_time_token(end, allow_legacy=allow_legacy) is None
           for start, end in zip(starts, ends)):
        raise ValueError("Times must use HH:MM with minutes 00 or 30.")


def _time_matches(start_raw, end_raw, current_minute):
    """테스트용 헬퍼다. 하루 기준 분(0~1439)을 받는다 — 시(hour)가 아니다.
    실제 판정은 요일까지 함께 보는 _schedule_matches() 가 한다."""
    starts = _condition_values(start_raw)
    ends = _condition_values(end_raw)
    if starts is None:
        return ends is None
    if ends is None:
        return False
    if len(starts) != len(ends):
        return False

    for start_text, end_text in zip(starts, ends):
        start = _parse_time_token(start_text)
        end = _parse_time_token(end_text)
        if start is None or end is None:
            return False
        now = current_minute
        if start <= end:
            if start <= now <= end:
                return True
        else:
            if now >= start or now <= end:
                return True
    return False


def _schedule_matches(policy, current_hour, current_minute=0, iso_weekday=None):
    iso_weekday = datetime.now().isoweekday() if iso_weekday is None else iso_weekday
    try:
        normalized_weekdays = normalize_weekdays(policy.get("weekdays"))
    except ValueError:
        return False
    weekday_set = None if normalized_weekdays == "X" else {int(value) for value in normalized_weekdays.split(",")}

    starts = _condition_values(policy.get("start"))
    ends = _condition_values(policy.get("end"))
    if starts is None:
        if ends is not None:
            return False
        if weekday_set is None:
            return True
        return iso_weekday in weekday_set
    if ends is None:
        return False
    if len(starts) != len(ends):
        return False

    now = current_hour * 60 + current_minute
    schedule_matches = False
    for start_text, end_text in zip(starts, ends):
        start = _parse_time_token(start_text)
        end = _parse_time_token(end_text)
        if start is None or end is None:
            return False
        anchor_weekday = iso_weekday
        if start <= end:
            matches = start <= now <= end
        elif now >= start:
            matches = True
        elif now <= end:
            matches = True
            anchor_weekday = 7 if iso_weekday == 1 else iso_weekday - 1
        else:
            matches = False
        if matches and (weekday_set is None or anchor_weekday in weekday_set):
            schedule_matches = True
            break
    return schedule_matches


def policy_matches_now(policy, context, current_hour, current_minute=0, iso_weekday=None):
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
        _schedule_matches(policy, current_hour, current_minute, iso_weekday),
        _wifi_condition_matches(policy.get("wifi"), wifi_values),
        _context_condition_matches(policy.get("bt"), bt_values),
        _context_condition_matches(policy.get("process"), process_values),
        _network_condition_matches(policy.get("network"), network_values),
        _context_condition_matches(policy.get("device"), device_values),
    ))
    try:
        mode = normalize_policy_mode(policy.get("mode"))
    except ValueError:
        return False
    if mode == "mismatch":
        return policy_has_configured_condition(policy) and not all_conditions_match
    return all_conditions_match


def _policy_severity(policy):
    action = policy.get("action")
    if action == "show":
        return 5
    if action == "deny" and policy.get("hide"):
        return 4
    if action == "deny":
        return 3
    if action == "read_only":
        return 2
    if action == "auto_run":
        return 1
    return 0


def resolve_inherited_policy_preview(storage_target, context, current_hour,
                                     current_minute=0, iso_weekday=None):
    """Mirror FUSE's nearest *matching* ancestor rule for display metadata.

    Every ancestor carrying an xattr remains a candidate.  A nearer conditional
    policy that does not match now does not hide a matching policy above it.
    """
    backing_root = get_policy_backing_root()
    browser_root = get_file_browser_root()
    current = os.path.dirname(os.path.realpath(storage_target))
    depth = 1
    nearest_source = None
    nearest_depth = None
    nearest_policies = []

    while is_path_within_root(backing_root, current):
        candidate_policies = parse_policy_blob(read_policy_blob(current))
        if candidate_policies:
            source = backing_to_browser_path(current, backing_root, browser_root)
            if nearest_source is None:
                nearest_source = source
                nearest_depth = depth
                nearest_policies = candidate_policies

            if context is not None:
                matching = [
                    policy for policy in candidate_policies
                    if policy_matches_now(
                        policy, context, current_hour, current_minute, iso_weekday
                    )
                ]
                if matching:
                    winner = max(matching, key=_policy_severity)
                    return {
                        "source": source,
                        "depth": depth,
                        "policies": candidate_policies,
                        "effective_policy": winner,
                    }

        if os.path.realpath(current) == os.path.realpath(backing_root):
            break
        parent = os.path.dirname(current)
        if parent == current:
            break
        current = parent
        depth += 1

    return {
        "source": nearest_source,
        "depth": nearest_depth,
        "policies": nearest_policies,
        "effective_policy": None,
    }


def annotate_priority_preview(rows, context, current_hour, current_minute=0, iso_weekday=None):
    """Mark each row as matching-now / winning-now among same-target rows.

    Cross-target precedence (a file's own rule beating its parent folder's rule)
    is handled by the caller only including rows within one scan; here we just
    resolve same-target ties by severity: show > deny > read_only. auto_run rows
    are annotated with context_match_now for display but never compete for
    effective_now/overridden_by since they aren't an access decision.
    """
    by_target = {}
    for row in rows:
        # 방 조건이 걸린 정책은 미리보기를 하지 않는다 — 3상태(직전 유지)를 데몬만 알아서
        # 여기서 판정하면 화면이 실제와 갈린다(2026-09-30 사용자 결정)
        row["preview_unavailable"] = "room:" in str(row.get("network", ""))
        row["context_match_now"] = (
            False if "parse_error" in row or row["preview_unavailable"] else policy_matches_now(
                row, context, current_hour, current_minute, iso_weekday
            )
        )
        row["effective_now"] = False
        row["overridden_by"] = None
        by_target.setdefault(row["target_file"], []).append(row)

    for target_rows in by_target.values():
        matching_rows = [
            row for row in target_rows
            if row["context_match_now"] and row.get("action") in ALLOW_DENY_ACTIONS
        ]
        if not matching_rows:
            continue

        winner = max(matching_rows, key=_policy_severity)
        winner["effective_now"] = True
        for row in matching_rows:
            if row is winner:
                continue
            row["overridden_by"] = {
                "rule_id": winner["rule_id"],
                "action": winner["action"],
                "same_priority": _policy_severity(row) == _policy_severity(winner),
            }

    return rows


app = create_app()


if __name__ == "__main__":
    start_room_scan_thread()     # 방 등록을 대기 없이 하려고 평소에 최근 스캔을 모아 둔다
    # 외부 노출은 명시적 환경 변수 설정이 있을 때만 허용한다.
    app.run(
        host=os.environ.get("CAAFS_API_HOST", "127.0.0.1"),
        port=int(os.environ.get("PORT", "5000")),
    )
