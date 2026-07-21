import ctypes
import mmap
import os
import threading

import posix_ipc
from flask import Flask, jsonify, request
from flask_cors import CORS


# --- C header-compatible constants ---
MAX_BT_DEVICE = 20
MAX_CONNECTED_BT = 8
BT_NAME_SIZE = 248
WIFI_SCAN_MAX = 32
WIFI_CONTEXT_NEEDED = 5
DEVICE_MAX = 64
MAX_PROCESS_CONTEXT = 256
PROCESS_NAME_SIZE = 128
PROCESS_PATH_SIZE = 256

SHM_NAME = "/caafs_context"
SEM_NAME = "/caafs_sema"
XATTR_KEY = "user.cafs.policy"
POLICY_SEPARATOR = "\n"
FILE_BROWSER_ROOT_ENV = "CAAFS_FILE_ROOT"
DEFAULT_FILE_BROWSER_ROOT = "/tmp/fuse_mount"
VALID_ACTIONS = {"deny", "read_only", "auto_run", "show"}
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
        ("process", ProcessSharedContext)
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

        sem.acquire()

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
                "devices": []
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


def create_app():
    app = Flask(__name__)
    CORS(app)

    @app.errorhandler(400)
    def bad_request(error):
        return jsonify({"error": "bad_request", "message": str(error)}), 400

    @app.errorhandler(404)
    def not_found(error):
        return jsonify({"error": "not_found", "message": str(error)}), 404

    @app.errorhandler(500)
    def internal_error(error):
        return jsonify({"error": "internal_server_error", "message": str(error)}), 500

    @app.get("/api/context")
    def api_context():
        context = get_current_context()
        if "error" in context:
            return jsonify(context), 500
        return jsonify(context), 200

    @app.get("/api/files")
    def api_files():
        requested_path = request.args.get("path", "")

        try:
            root = get_file_browser_root()
            absolute_path = resolve_safe_browser_path(requested_path, root)
        except ValueError as e:
            return jsonify({"success": False, "error": str(e)}), 403

        if not os.path.exists(absolute_path):
            return jsonify({"success": False, "error": "Path does not exist."}), 404

        if not os.path.isdir(absolute_path):
            return jsonify({"success": False, "error": "Path is not a directory."}), 400

        try:
            entries = [
                serialize_file_entry(os.path.join(absolute_path, entry_name), root)
                for entry_name in os.listdir(absolute_path)
                if not entry_name.startswith(".")
            ]
        except PermissionError:
            return jsonify({"success": False, "error": "Permission denied."}), 403
        except OSError as e:
            return jsonify({"success": False, "error": f"Failed to list directory: {str(e)}"}), 500

        items = [entry for entry in entries if entry is not None]
        items.sort(key=lambda item: (item["type"] != "directory", item["name"].lower()))

        current_path = path_relative_to_root(absolute_path, root)
        parent_path = None
        if current_path:
            parent_absolute_path = os.path.dirname(absolute_path)
            if is_path_within_root(root, parent_absolute_path):
                parent_path = path_relative_to_root(parent_absolute_path, root)

        return jsonify({
            "success": True,
            "root": root,
            "current_path": current_path,
            "current_absolute_path": absolute_path,
            "parent_path": parent_path,
            "items": items
        }), 200

    @app.get("/api/policies")
    def api_policies():
        directory_path = request.args.get("path", "").strip()
        if not directory_path:
            return jsonify({"error": "missing_path", "message": "Query parameter 'path' is required."}), 400

        if not os.path.isdir(directory_path):
            return jsonify({"error": "invalid_path", "message": "The supplied path is not a valid directory."}), 400

        policies = []
        try:
            directory_entries = os.listdir(directory_path)
        except OSError as e:
            return jsonify({"error": "list_directory_failed", "message": str(e)}), 500

        for entry_name in directory_entries:
            file_path = os.path.join(directory_path, entry_name)
            if not os.path.isfile(file_path):
                continue

            try:
                raw_policy = os.getxattr(file_path, XATTR_KEY).decode("utf-8")
            except OSError:
                continue

            parsed_policies = parse_policy_blob(raw_policy)
            if not parsed_policies:
                policies.append({
                    "file_name": entry_name,
                    "target_file": file_path,
                    "raw_policy": raw_policy,
                    "parse_error": "Expected 4, 6, 7, 8, 9, or 10 policy fields."
                })
                continue

            for parsed_policy in parsed_policies:
                policies.append({
                    "file_name": entry_name,
                    "target_file": file_path,
                    **parsed_policy
                })

        return jsonify({"policies": policies}), 200

    @app.post("/api/policy")
    def api_set_policy():
        payload = request.get_json(silent=True) or {}
        payload.setdefault("process", "X")
        payload.setdefault("network", "X")
        payload.setdefault("device", "X")
        required_fields = ["target_file", "policy_root", "rule_id", "start", "end", "wifi", "bt", "process", "network", "device", "action"]
        missing_fields = [field for field in required_fields if field not in payload]
        if missing_fields:
            return jsonify({
                "error": "missing_fields",
                "message": "Required JSON fields are missing.",
                "fields": missing_fields
            }), 400

        target_file = str(payload["target_file"]).strip()
        if not os.path.isfile(target_file):
            return jsonify({"error": "invalid_target_file", "message": "Target file does not exist."}), 400

        policy_root_raw = str(payload["policy_root"]).strip()
        if not policy_root_raw:
            return jsonify({"error": "invalid_policy_root", "message": "Policy root is required."}), 400
        policy_root = os.path.realpath(policy_root_raw)
        target_realpath = os.path.realpath(target_file)
        if not os.path.isdir(policy_root):
            return jsonify({"error": "invalid_policy_root", "message": "Policy root is not a valid directory."}), 400
        if not is_path_within_root(policy_root, target_realpath):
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

        policy_string = format_policy_string(payload)
        with POLICY_WRITE_LOCK:
            conflicting_target = find_rule_id_conflict(policy_root, target_realpath, rule_id)
            if conflicting_target:
                return jsonify({
                    "error": "duplicate_rule_id",
                    "message": f"Rule ID '{rule_id}' is already used by another policy under policy_root.",
                    "conflicting_target_file": conflicting_target
                }), 409
            try:
                existing_policy_blob = read_policy_blob(target_file)
                existing_policies = [
                    policy
                    for policy in parse_policy_blob(existing_policy_blob)
                    if policy["rule_id"] != rule_id
                ]
                existing_policies.append(parse_policy_string(policy_string))
                next_policy_blob = format_policy_blob(existing_policies)
                os.setxattr(target_file, XATTR_KEY, next_policy_blob.encode("utf-8"))
            except OSError as e:
                return jsonify({"error": "setxattr_failed", "message": str(e)}), 500

        return jsonify({
            "message": "Policy applied successfully.",
            "target_file": target_file,
            "policy": parse_policy_string(policy_string),
            "policies": existing_policies,
            "raw_policy": next_policy_blob
        }), 200

    @app.delete("/api/policy")
    def api_delete_policy():
        payload = request.get_json(silent=True) or {}
        target_file = (payload.get("target_file") or request.args.get("target_file") or "").strip()
        if not target_file:
            return jsonify({"error": "missing_target_file", "message": "target_file is required."}), 400

        if not os.path.isfile(target_file):
            return jsonify({"error": "invalid_target_file", "message": "Target file does not exist."}), 400

        rule_id = str(payload.get("rule_id") or request.args.get("rule_id") or "").strip()

        try:
            if rule_id:
                existing_policies = parse_policy_blob(read_policy_blob(target_file))
                next_policies = [policy for policy in existing_policies if policy["rule_id"] != rule_id]

                if len(next_policies) == len(existing_policies):
                    return jsonify({
                        "message": "No matching policy existed on the target file.",
                        "target_file": target_file,
                        "rule_id": rule_id
                    }), 200

                if next_policies:
                    os.setxattr(target_file, XATTR_KEY, format_policy_blob(next_policies).encode("utf-8"))
                else:
                    os.removexattr(target_file, XATTR_KEY)
            else:
                os.removexattr(target_file, XATTR_KEY)
        except OSError as e:
            return jsonify({
                "message": "No policy xattr existed on the target file.",
                "target_file": target_file,
                "detail": str(e)
            }), 200

        return jsonify({"message": "Policy removed successfully.", "target_file": target_file, "rule_id": rule_id or None}), 200

    return app


def decode_c_string(value):
    return bytes(value).split(b"\0", 1)[0].decode("utf-8", errors="ignore")


def get_file_browser_root():
    configured_root = os.environ.get(FILE_BROWSER_ROOT_ENV, DEFAULT_FILE_BROWSER_ROOT)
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


def is_path_within_root(root, candidate):
    try:
        return os.path.commonpath([root, candidate]) == root
    except ValueError:
        return False


def path_relative_to_root(path, root):
    relative_path = os.path.relpath(path, root)
    return "" if relative_path == "." else relative_path


def serialize_file_entry(path, root):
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

    return {
        "name": os.path.basename(path),
        "path": path_relative_to_root(real_path, root),
        "absolute_path": real_path,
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
    except (OSError, UnicodeDecodeError):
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
        rule_id, start, end, wifi, bt, process, network, device, action, option = parts
        option_enabled = option.strip().lower() == "true"
    else:
        return None

    rule_id, start, end, wifi, bt, process, network, device, raw_action = (
        value.strip()
        for value in (rule_id, start, end, wifi, bt, process, network, device, action)
    )
    action = "deny" if raw_action == "hide" else raw_action
    return {
        "rule_id": rule_id,
        "start": start,
        "end": end,
        "wifi": wifi,
        "bt": bt,
        "process": process,
        "network": network,
        "device": device,
        "action": action,
        "hide": raw_action == "hide" or (action == "deny" and option_enabled),
        "auto_close": action.strip() == "auto_run" and option_enabled
    }


def format_policy_string(payload):
    fields = [
        normalize_policy_value(payload[field])
        for field in ["rule_id", "start", "end", "wifi", "bt", "process", "network", "device", "action"]
    ]
    if fields[-1] == "deny":
        fields.append("true" if payload.get("hide") is True else "false")
    elif fields[-1] == "auto_run":
        fields.append("true" if payload.get("auto_close") is True else "false")
    return "|".join(fields)


def find_rule_id_conflict(policy_root, target_file, rule_id):
    """Return another file below policy_root that already uses rule_id."""
    target_file = os.path.realpath(target_file)
    for root, _dirs, files in os.walk(policy_root):
        for file_name in files:
            candidate = os.path.realpath(os.path.join(root, file_name))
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


app = create_app()


if __name__ == "__main__":
    app.run(host="0.0.0.0", port=int(os.environ.get("PORT", "5000")))
