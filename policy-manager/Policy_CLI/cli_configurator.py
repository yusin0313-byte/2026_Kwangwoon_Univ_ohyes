import os
import sys
from rich.console import Console
from rich.table import Table
from rich.panel import Panel
from InquirerPy import inquirer
from InquirerPy.validator import EmptyInputValidator
from InquirerPy.base.control import Choice
import ctypes
import posix_ipc
import mmap

# --- C 헤더와 동일한 상수 세팅 ---
MAX_BT_DEVICE = 20
WIFI_SCAN_MAX = 32
WIFI_CONTEXT_NEEDED = 5

MAX_PROCESS_CONTEXT = 256
PROCESS_BATCH_SIZE = 32
PROCESS_NAME_SIZE = 128
PROCESS_PATH_SIZE = 256

DEVICE_MAX = 64
MAX_DEV_SHOW = 12

SHM_NAME = "/caafs_context"
SEM_NAME = "/caafs_sema"

# 실제 공유 메모리를 읽으려면 False
TEST_MODE = False


def has_policy_admin_privileges(platform_name=None, geteuid=None):
    """Linux 실사용에서는 root만 허용하고 Windows 테스트는 명시적으로 분리한다.

    geteuid 인자를 받을 수 있어 실제 권한을 바꾸지 않고 단위 테스트할 수 있다.
    """
    platform_name = platform_name or sys.platform
    if not platform_name.startswith("linux"):
        return True
    effective_uid = geteuid or os.geteuid
    return effective_uid() == 0


def resolve_policy_storage_target(target_file):
    """FUSE 마운트 경로는 동일 상대경로의 백업 저장소 파일로 변환한다.

    FUSE는 정책 xattr 직접 변경을 차단하므로 root라도 마운트 경로에 setxattr하면
    실패한다. 백업 파일에 xattr만 쓰며 chmod/chown은 하지 않아 기존 소유권을 보존한다.
    """
    mount_root = os.path.realpath(os.environ.get("CAAFS_FILE_ROOT", "/tmp/fuse_mount"))
    backing_root = os.path.realpath(
        os.environ.get("CAAFS_POLICY_BACKING_ROOT", "/tmp/fuse_root")
    )
    target_realpath = os.path.realpath(target_file)
    try:
        target_in_mount = os.path.commonpath([mount_root, target_realpath]) == mount_root
    except ValueError:
        # Windows의 서로 다른 drive처럼 commonpath를 계산할 수 없으면 기존 경로를 쓴다.
        target_in_mount = False
    if target_in_mount:
        relative_path = os.path.relpath(target_realpath, mount_root)
        storage_target = os.path.realpath(os.path.join(backing_root, relative_path))
        if os.path.commonpath([backing_root, storage_target]) != backing_root:
            raise ValueError("정책 대상이 백업 저장소 밖을 가리킵니다.")
        return storage_target
    return target_realpath


# --- 1:1 메모리 매핑 구조체 정의 ---
class BTDevice(ctypes.Structure):
    _fields_ = [
        ("mac", ctypes.c_char * 18),
        ("rssi", ctypes.c_int16),
        ("last_seen", ctypes.c_long)
    ]


class Wifi(ctypes.Structure):
    _fields_ = [
        ("bssid", ctypes.c_char * 18),
        ("signal", ctypes.c_int),
        ("ssid", ctypes.c_char * 33)
    ]

class Gateway(ctypes.Structure):
    _fields_ = [
        ("gw_mac", ctypes.c_char * 24),
        ("subnet", ctypes.c_char * 64),
        ("tun0", ctypes.c_int)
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


class Context(ctypes.Structure):
    _fields_ = [
        ("bt", BTDevice * MAX_BT_DEVICE),
        ("Wifis", Wifi * WIFI_CONTEXT_NEEDED),
        ("connected_Wifi", Wifi),
        ("process", ProcessSharedContext),
        ("GW", Gateway),
        ("Devices", DeviceTable)
    ]


def decode_c_string(value):
    return value.decode("utf-8", errors="ignore").strip("\x00")

def is_user_friendly_process(process):
    name = process["name"].lower()
    path = process["path"].lower()

    # 숨길 백그라운드/시스템성 프로세스
    ignore_keywords = [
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
        "vmtoolsd",
        "snapd",
        "networkmanager"
    ]

    for keyword in ignore_keywords:
        if keyword in name or keyword in path:
            return False

    # 사용자 앱으로 볼 만한 경로
    app_keywords = [
        "/usr/bin",
        "/usr/local/bin",
        "/snap/bin",
        "/opt",
        "/usr/share",
        "/home"
    ]

    for keyword in app_keywords:
        if keyword in path:
            return True

    return False


def build_process_choices(processes, show_all=False):
    choices = [
        Choice(value="X", name="조건 없음 (적용 안 함)"),
        Choice(value="__REFRESH__", name="새로고침"),
        Choice(value="__MANUAL__", name="직접 경로 입력")
    ]

    if not show_all:
        choices.append(
            Choice(value="__SHOW_ALL__", name="더보기 - 백그라운드/시스템 프로그램까지 보기")
        )

    seen_paths = set()

    for p in processes:
        path = p["path"]

        if not path or path in seen_paths:
            continue

        if not show_all and not is_user_friendly_process(p):
            continue

        seen_paths.add(path)

        choices.append(
            Choice(
                value=path,
                name=f"[Process] {p['name']} (PID: {p['pid']}) - {path}"
            )
        )

    return choices

# --- 공유 메모리 읽기 함수 ---
def get_current_context():
    if TEST_MODE:
        return {
            "wifi": [
                {"bssid": "1c:ec:72:1f:09:36", "ssid": "Kwangwoon_Lab_5G", "signal": -45},
                {"bssid": "00:27:1c:8d:db:20", "ssid": "STARBUCKS_WIFI", "signal": -62}
            ],
            "bt": [
                {"mac": "2D:A1:F7:77:A3:28", "rssi": -30, "last_seen": 1718000000},
                {"mac": "FF:EE:DD:CC:BB:AA", "rssi": -75, "last_seen": 1718000050}
            ],
            "connected_wifi": {
                "bssid": "1c:ec:72:1f:09:36",
                "ssid": "Kwangwoon_Lab_5G",
                "signal": -45
            },
            "process": [
                {"pid": 1201, "name": "firefox", "path": "/usr/lib/firefox/firefox"},
                {"pid": 1550, "name": "code", "path": "/usr/share/code/code"},
                {"pid": 1888, "name": "gedit", "path": "/usr/bin/gedit"}
            ],
        "gateway": {
        "gw_mac": "00:50:56:e0:9d:f7",
        "subnet": "192.168.28.129/24",
        "tun0": 0
        }
        }

    sem = None
    shm = None
    map_file = None

    try:
        sem = posix_ipc.Semaphore(SEM_NAME)
        shm = posix_ipc.SharedMemory(SHM_NAME)
        map_file = mmap.mmap(
            shm.fd,
            shm.size,
            mmap.MAP_SHARED,
            mmap.PROT_READ
        )

        sem.acquire()

        try:
            ctx = Context.from_buffer_copy(map_file)

            result = {
                "wifi": [],
                "bt": [],
                "connected_wifi": None,
                "process": [],
                "gateway": None,
                "devices": []
            }

            # 1. 주변 Wi-Fi 데이터 추출
            for w in ctx.Wifis:
                if w.signal == 0:
                    continue

                result["wifi"].append({
                    "bssid": decode_c_string(w.bssid),
                    "ssid": decode_c_string(w.ssid),
                    "signal": w.signal
                })

            # 2. 블루투스 데이터 추출
            for b in ctx.bt:
                if b.rssi == 0:
                    continue

                result["bt"].append({
                    "mac": decode_c_string(b.mac),
                    "rssi": b.rssi,
                    "last_seen": b.last_seen
                })

            # 3. 현재 연결 Wi-Fi 데이터 추출
            if ctx.connected_Wifi.signal != 0:
                result["connected_wifi"] = {
                    "bssid": decode_c_string(ctx.connected_Wifi.bssid),
                    "ssid": decode_c_string(ctx.connected_Wifi.ssid),
                    "signal": ctx.connected_Wifi.signal
                }

            # 4. 실행 중인 프로그램 데이터 추출
            process_count = max(0, min(ctx.process.count, MAX_PROCESS_CONTEXT))

            for i in range(process_count):
                p = ctx.process.list[i]

                name = decode_c_string(p.name)
                path = decode_c_string(p.path)

                if not name and not path:
                    continue

                result["process"].append({
                    "pid": p.pid,
                    "name": name,
                    "path": path
                })

            # 5. Gateway 데이터 추출
            result["gateway"] = {
                "gw_mac": decode_c_string(ctx.GW.gw_mac),
                "subnet": decode_c_string(ctx.GW.subnet),
                "tun0": ctx.GW.tun0
            }

            # 6. 연결 장치 데이터 추출
            device_count = max(0, min(ctx.Devices.count, DEVICE_MAX))

            for i in range(device_count):
                d = ctx.Devices.list[i]

                subsystem = decode_c_string(d.subsystem)
                name = decode_c_string(d.name)
                model = decode_c_string(d.model)
                serial = decode_c_string(d.serial)

                if not subsystem and not name and not model and not serial:
                    continue

                result["devices"].append({
                    "subsystem": subsystem,
                    "name": name,
                    "model": model,
                    "serial": serial,
                    "connected_at": d.connected_at
                })

            return result

        finally:
            sem.release()

    except posix_ipc.ExistentialError:
        return {
            "error": "공유 메모리가 존재하지 않습니다. C 데몬이 켜져 있는지 확인하세요."
        }

    except Exception as e:
        return {
            "error": f"메모리 읽기 실패: {str(e)}"
        }

    finally:
        if map_file:
            map_file.close()

        if shm:
            shm.close_fd()


class LightweightMVPConfigurator:
    def __init__(self):
        self.console = Console()
        self.xattr_key = "user.cafs.policy"

    def apply_policy_to_file(self):
        """지정한 단일 파일에 시간/Wi-Fi/BT/Process/Gateway/Device 정책 주입"""

        self.console.print(
            Panel.fit(
                "[bold blue]CAAFS 정책 주입 (Context-Aware Control)[/bold blue]"
            )
        )

        target_file = inquirer.text(
            message="정책을 적용할 대상 파일 경로 (예: /mnt/cafs_test/secret.txt):",
            validate=EmptyInputValidator("파일 경로는 필수입니다.")
        ).execute()

        if not os.path.exists(target_file) or not os.path.isfile(target_file):
            self.console.print(
                f"[bold red]오류: '{target_file}' 경로를 찾을 수 없거나 파일이 아닙니다.[/bold red]"
            )
            return

        rule_id = inquirer.text(
            message="정책 ID (식별용, 예: night_hide):",
            validate=EmptyInputValidator("정책 ID는 필수입니다.")
        ).execute()

        # 1. 시간 문맥
        self.console.print(
            "\n[bold yellow]--- 1. 시간 문맥(Time Context) 설정 ---[/bold yellow]"
        )

        start_time_in = inquirer.text(
            message="시작 시간 (0~23 / 조건 없으면 엔터):"
        ).execute()

        end_time_in = inquirer.text(
            message="종료 시간 (0~23 / 조건 없으면 엔터):"
        ).execute()

        start_t = (
            start_time_in.strip()
            if start_time_in.strip().isdigit()
            else "X"
        )

        end_t = (
            end_time_in.strip()
            if end_time_in.strip().isdigit()
            else "X"
        )

        # 공유 메모리 문맥 로드
        self.console.print(
            "\n[bold cyan]--- 2. 현재 문맥 정보 로드 ---[/bold cyan]"
        )

        self.console.print(
            "[dim]C 데몬의 공유 메모리에서 Wi-Fi, BT, 실행 프로그램, 망, 장치 정보를 읽어옵니다...[/dim]"
        )

        context_data = get_current_context()

        if "error" in context_data:
            self.console.print(
                f"[yellow]⚠ 문맥 정보를 불러올 수 없습니다: {context_data['error']}[/yellow]"
            )

        # 2. Wi-Fi 선택
        wifi_choices = [
            Choice(value="X", name="조건 없음 (적용 안 함)")
        ]

        if "error" not in context_data:
            for w in context_data.get("wifi", []):
                wifi_choices.append(
                    Choice(
                        value=w["bssid"],
                        name=(
                            f"[Wi-Fi] {w['ssid']} "
                            f"({w['bssid']}) - 신호: {w['signal']}"
                        )
                    )
                )

        wifi_val = inquirer.select(
            message="Wi-Fi 문맥을 선택하세요:",
            choices=wifi_choices
        ).execute()

        # 3. Bluetooth 선택
        bt_choices = [
            Choice(value="X", name="조건 없음 (적용 안 함)")
        ]

        if "error" not in context_data:
            for b in context_data.get("bt", []):
                bt_choices.append(
                    Choice(
                        value=b["mac"],
                        name=(
                            f"[Bluetooth] MAC: {b['mac']} "
                            f"- RSSI: {b['rssi']}"
                        )
                    )
                )

        bt_val = inquirer.select(
            message="Bluetooth 기기 문맥을 선택하세요:",
            choices=bt_choices
        ).execute()

        # 4. 실행 프로그램 선택
        self.console.print(
            "\n[bold magenta]--- 3. 실행 프로그램(Process Context) 설정 ---[/bold magenta]"
        )

        show_all_process = False

        while True:
            context_data = get_current_context()

            if "error" in context_data:
                self.console.print(
                    f"[yellow]⚠ 실행 프로그램 정보를 불러올 수 없습니다: {context_data['error']}[/yellow]"
                )
                process_val = "X"
                break

            process_choices = build_process_choices(
                context_data.get("process", []),
                show_all=show_all_process
            )

            process_val = inquirer.select(
                message="정책 조건으로 사용할 실행 프로그램을 선택하세요:",
                choices=process_choices
            ).execute()

            if process_val == "__REFRESH__":
                continue

            if process_val == "__SHOW_ALL__":
                show_all_process = True
                continue

            if process_val == "__MANUAL__":
                manual_path = inquirer.text(
                    message="프로그램 실행 경로를 직접 입력하세요:"
                ).execute().strip()

                process_val = manual_path if manual_path else "X"
                break

            break

        # 5. Gateway / Network 선택
        self.console.print(
            "\n[bold cyan]--- 3. 망 문맥(Gateway Context) 설정 ---[/bold cyan]"
        )

        gateway_val = "X"
        subnet_val = "X"
        tun_val = "X"

        if "error" not in context_data:
            gateway = context_data.get("gateway")

            if gateway:
                gateway_choices = [
                    Choice(
                        value="X",
                        name="조건 없음 (적용 안 함)"
                    ),
                    Choice(
                        value="gateway",
                        name=(
                            f"현재 게이트웨이 MAC 사용: "
                            f"{gateway['gw_mac']}"
                        )
                    ),
                    Choice(
                        value="subnet",
                        name=(
                            f"현재 IP/프리픽스 사용: "
                            f"{gateway['subnet']}"
                        )
                    ),
                    Choice(
                        value="tun",
                        name=(
                            f"현재 VPN 상태 사용: "
                            f"{gateway['tun0']}"
                        )
                    ),
                    Choice(
                        value="all",
                        name=(
                            f"현재 망 정보 전체 사용 "
                            f"(GW: {gateway['gw_mac']}, "
                            f"Subnet: {gateway['subnet']}, "
                            f"VPN: {gateway['tun0']})"
                        )
                    )
                ]

                network_choice = inquirer.select(
                    message="정책 조건으로 사용할 망 문맥을 선택하세요:",
                    choices=gateway_choices
                ).execute()

                if network_choice == "gateway":
                    gateway_val = gateway["gw_mac"]

                elif network_choice == "subnet":
                    subnet_val = gateway["subnet"]

                elif network_choice == "tun":
                    tun_val = str(gateway["tun0"])

                elif network_choice == "all":
                    gateway_val = gateway["gw_mac"]
                    subnet_val = gateway["subnet"]
                    tun_val = str(gateway["tun0"])

            else:
                self.console.print(
                    "[yellow]현재 Gateway 정보가 없습니다.[/yellow]"
                )

        # 6. 연결 장치 선택
        self.console.print(
            "\n[bold green]--- 5. 장치 문맥(Device Context) 설정 ---[/bold green]"
        )

        device_val = "X"
        device_choices = [
            Choice(value="X", name="조건 없음 (적용 안 함)")
        ]

        if "error" not in context_data:
            seen_devices = set()

            for d in context_data.get("devices", []):
                serial = d["serial"]
                subsystem = d["subsystem"]
                name = d["name"]
                model = d["model"]

                if serial and serial.upper() != "NULL":
                    value = f"serial={serial}"
                else:
                    value = (
                        f"subsystem={subsystem};"
                        f"name={name};"
                        f"model={model}"
                    )

                if value in seen_devices:
                    continue

                seen_devices.add(value)

                device_choices.append(
                    Choice(
                        value=value,
                        name=(
                            f"[Device] {name or '(이름 없음)'} "
                            f"/ subsystem: {subsystem or '-'} "
                            f"/ model: {model or '-'} "
                            f"/ serial: {serial or '-'}"
                        )
                    )
                )

        device_val = inquirer.select(
            message="정책 조건으로 사용할 연결 장치를 선택하세요:",
            choices=device_choices
        ).execute()

        # 7. 액션 설정
        self.console.print(
            "\n[bold red]--- 6. 집행 액션(Action) 설정 ---[/bold red]"
        )

        action_val = inquirer.select(
            message="조건 부합 시 집행할 상태/동작:",
            choices=[
                Choice(
                    value="deny",
                    name="deny (완전 봉쇄 - 목록 숨김 및 I/O 원천 차단)"
                ),
                Choice(
                    value="read_only",
                    name="read_only (안전 모드 - 읽기 전용, 쓰기/실행 차단)"
                ),
                Choice(
                    value="auto_run",
                    name="auto_run (능동 실행 - 문맥 진입 시 파일/앱 자동 팝업)"
                ),
                Choice(
                    value="auto_close",
                    name="auto_close (능동 종료 - 문맥 이탈 시 프로세스 회수)"
                ),
                Choice(
                    value="show",
                    name="show (강제 허용 - 상위 폴더 deny 정책 등 예외 처리용)"
                )
            ]
        ).execute()

        # 11단계 정책 형식
        # rule_id|start|end|wifi|bt|gateway|subnet|tun|device|process_path|action
        policy_string = (
            f"{rule_id}|"
            f"{start_t}|"
            f"{end_t}|"
            f"{wifi_val}|"
            f"{bt_val}|"
            f"{gateway_val}|"
            f"{subnet_val}|"
            f"{tun_val}|"
            f"{device_val}|"
            f"{process_val}|"
            f"{action_val}"
        )

        xattr_value = policy_string.encode("utf-8")
        storage_target = resolve_policy_storage_target(target_file)

        try:
            os.setxattr(
                storage_target,
                self.xattr_key,
                xattr_value
            )

            self.console.print(
                "\n[bold green]✔ xattr 주입 성공[/bold green]"
            )

            self.console.print(
                f"[dim]대상 파일: {target_file}[/dim]"
            )

            self.console.print(
                f"[dim]주입된 데이터: {policy_string}[/dim]\n"
            )

        except OSError as e:
            self.console.print(
                f"\n[bold red]xattr 주입 실패: {e}[/bold red]\n"
            )

    def view_policies(self):
        """디렉토리를 스캔하여 xattr 정책 현황 조회"""

        mount_point = inquirer.text(
            message="현황을 조회할 마운트 폴더 경로 (예: /mnt/cafs_test):",
            validate=EmptyInputValidator("경로는 필수입니다.")
        ).execute()

        if not os.path.exists(mount_point) or not os.path.isdir(mount_point):
            self.console.print(
                f"[bold red]오류: '{mount_point}' 폴더를 찾을 수 없습니다.[/bold red]"
            )
            return

        table = Table(
            title=f"'{mount_point}' 내 개별 파일 정책 현황 (Live Scan)"
        )

        table.add_column("파일명", style="cyan")
        table.add_column("Rule ID", style="magenta")
        table.add_column("Time", style="green")
        table.add_column("Wi-Fi BSSID", style="blue")
        table.add_column("BT MAC", style="yellow")
        table.add_column("Gateway MAC", style="cyan")
        table.add_column("Subnet", style="blue")
        table.add_column("VPN", style="yellow")
        table.add_column("Device", style="green")
        table.add_column("Process Path", style="magenta")
        table.add_column("Action", style="red")

        file_found = False

        for item in os.listdir(mount_point):
            file_path = os.path.join(mount_point, item)

            if not os.path.isfile(file_path):
                continue

            try:
                xattr_bytes = os.getxattr(
                    file_path,
                    self.xattr_key
                )

                policy_string = xattr_bytes.decode("utf-8")
                parts = policy_string.split("|")

                # 최신 11단계 정책 형식
                if len(parts) == 11:
                    (
                        rule_id,
                        start_t,
                        end_t,
                        wifi,
                        bt,
                        gateway,
                        subnet,
                        tun,
                        device,
                        process_path,
                        action
                    ) = parts

                    time_str = (
                        f"{start_t}시 ~ {end_t}시"
                        if start_t != "X"
                        else "조건 없음"
                    )

                    table.add_row(
                        item,
                        rule_id,
                        time_str,
                        wifi if wifi != "X" else "-",
                        bt if bt != "X" else "-",
                        gateway if gateway != "X" else "-",
                        subnet if subnet != "X" else "-",
                        tun if tun != "X" else "-",
                        device if device != "X" else "-",
                        process_path if process_path != "X" else "-",
                        action
                    )

                # 기존 10단계 정책 형식
                elif len(parts) == 10:
                    (
                        rule_id,
                        start_t,
                        end_t,
                        wifi,
                        bt,
                        gateway,
                        subnet,
                        tun,
                        process_path,
                        action
                    ) = parts

                    time_str = (
                        f"{start_t}시 ~ {end_t}시"
                        if start_t != "X"
                        else "조건 없음"
                    )

                    table.add_row(
                        item,
                        rule_id,
                        time_str,
                        wifi if wifi != "X" else "-",
                        bt if bt != "X" else "-",
                        gateway if gateway != "X" else "-",
                        subnet if subnet != "X" else "-",
                        tun if tun != "X" else "-",
                        "[dim]old format[/dim]",
                        process_path if process_path != "X" else "-",
                        action
                    )

                # 기존 7단계 정책 형식
                elif len(parts) == 7:
                    (
                        rule_id,
                        start_t,
                        end_t,
                        wifi,
                        bt,
                        process_path,
                        action
                    ) = parts

                    time_str = (
                        f"{start_t}시 ~ {end_t}시"
                        if start_t != "X"
                        else "조건 없음"
                    )

                    table.add_row(
                        item,
                        rule_id,
                        time_str,
                        wifi if wifi != "X" else "-",
                        bt if bt != "X" else "-",
                        "[dim]old format[/dim]",
                        "[dim]old format[/dim]",
                        "[dim]old format[/dim]",
                        "[dim]old format[/dim]",
                        process_path if process_path != "X" else "-",
                        action
                    )

                elif len(parts) == 6:
                    rule_id, start_t, end_t, wifi, bt, action = parts

                    time_str = (
                        f"{start_t}시 ~ {end_t}시"
                        if start_t != "X"
                        else "조건 없음"
                    )

                    table.add_row(
                        item,
                        rule_id,
                        time_str,
                        wifi if wifi != "X" else "-",
                        bt if bt != "X" else "-",
                        "[dim]old format[/dim]",
                        "[dim]old format[/dim]",
                        "[dim]old format[/dim]",
                        "[dim]old format[/dim]",
                        "[dim]old format[/dim]",
                        action
                    )

                elif len(parts) == 4:
                    rule_id, start_t, end_t, action = parts

                    time_str = (
                        f"{start_t}시 ~ {end_t}시"
                        if start_t != "X"
                        else "조건 없음"
                    )

                    table.add_row(
                        item,
                        rule_id,
                        time_str,
                        "[dim]old format[/dim]",
                        "[dim]old format[/dim]",
                        "[dim]old format[/dim]",
                        "[dim]old format[/dim]",
                        "[dim]old format[/dim]",
                        "[dim]old format[/dim]",
                        "[dim]old format[/dim]",
                        action
                    )

                else:
                    table.add_row(
                        item,
                        "[red]형식 오류[/red]",
                        policy_string,
                        "-",
                        "-",
                        "-",
                        "-",
                        "-",
                        "-",
                        "-",
                        "-"
                    )

                file_found = True

            except OSError:
                table.add_row(
                    item,
                    "[dim]None[/dim]",
                    "[dim]-[/dim]",
                    "[dim]-[/dim]",
                    "[dim]-[/dim]",
                    "[dim]-[/dim]",
                    "[dim]-[/dim]"
                )

                file_found = True

        if file_found:
            self.console.print(table)
        else:
            self.console.print(
                "[dim]디렉토리에 파일이 없습니다.[/dim]"
            )

        print()

    def remove_policy_from_file(self):
        """지정한 단일 파일의 xattr 정책 삭제"""

        target_file = inquirer.text(
            message="정책을 삭제할 대상 파일 경로 (예: /mnt/cafs_test/secret.txt):",
            validate=EmptyInputValidator("파일 경로는 필수입니다.")
        ).execute()

        if not os.path.exists(target_file) or not os.path.isfile(target_file):
            self.console.print(
                "[bold red]오류: 파일을 찾을 수 없습니다.[/bold red]"
            )
            return

        try:
            storage_target = resolve_policy_storage_target(target_file)
            os.removexattr(
                storage_target,
                self.xattr_key
            )

            self.console.print(
                f"[bold green]✔ '{target_file}'의 정책이 삭제되었습니다.[/bold green]\n"
            )

        except OSError:
            self.console.print(
                "[bold yellow]해당 파일에 삭제할 정책(xattr)이 존재하지 않습니다.[/bold yellow]\n"
            )

    def run(self):
        while True:
            choice = inquirer.select(
                message="CAAFS Policy Configurator",
                choices=[
                    "1. 개별 파일 정책 주입 (Wi-Fi/BT/Process/Gateway/Device 통합)",
                    "2. 폴더 내 파일 현황 스캔",
                    "3. 개별 파일 정책 삭제",
                    "4. 종료"
                ]
            ).execute()

            if choice.startswith("1"):
                self.apply_policy_to_file()

            elif choice.startswith("2"):
                self.view_policies()

            elif choice.startswith("3"):
                self.remove_policy_from_file()

            elif choice.startswith("4"):
                break


if __name__ == "__main__":
    if not has_policy_admin_privileges():
        Console().print(
            "[bold red]오류: 기존 CLI 정책 설정기는 관리자 권한으로 실행해야 합니다. "
            "sudo를 사용하세요.[/bold red]"
        )
        raise SystemExit(1)
    app = LightweightMVPConfigurator()
    app.run()
