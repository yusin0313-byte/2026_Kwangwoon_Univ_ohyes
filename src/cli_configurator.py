import os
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

SHM_NAME = "/caafs_context"
SEM_NAME = "/caafs_sema"

# --- 1:1 메모리 매핑 구조체 정의 ---
class BTDevice(ctypes.Structure):
    _fields_ = [
        ("mac", ctypes.c_char * 18),
        ("rssi", ctypes.c_int16),
        ("last_seen", ctypes.c_long)
    ]

class Wifi(ctypes.Structure):
    _fields_ = [
        ("bssid", ctypes.c_char * 18),   # char bssid[18]
        ("signal", ctypes.c_int),        # int signal (4 bytes)
        ("ssid", ctypes.c_char * 33)     # char ssid[33]
    ]

class Context(ctypes.Structure):
    _fields_ = [
        ("bt", BTDevice * MAX_BT_DEVICE),
        ("Wifis", Wifi * WIFI_CONTEXT_NEEDED),
        ("connected_Wifi", Wifi)
    ]

# --- 공유 메모리 읽기 함수 ---
def get_current_context():
    sem = None
    shm = None
    map_file = None
    
    try:
        sem = posix_ipc.Semaphore(SEM_NAME)
        shm = posix_ipc.SharedMemory(SHM_NAME)
        map_file = mmap.mmap(shm.fd, shm.size, mmap.MAP_SHARED, mmap.PROT_READ)
        
        sem.acquire() # 읽는 동안 C 데몬이 쓰지 못하도록 Lock
        
        try:
            ctx = Context.from_buffer_copy(map_file)
            result = {"wifi": [], "bt": [], "connected_wifi": None}
            
            # 1. 주변 Wi-Fi 데이터 추출
            for w in ctx.Wifis:
                if w.signal == 0: continue
                result["wifi"].append({
                    "bssid": w.bssid.decode('utf-8', errors='ignore').strip('\x00'),
                    "ssid": w.ssid.decode('utf-8', errors='ignore').strip('\x00'),
                    "signal": w.signal
                })
                
            # 2. 블루투스 데이터 추출
            for b in ctx.bt:
                if b.rssi == 0: continue
                result["bt"].append({
                    "mac": b.mac.decode('utf-8', errors='ignore').strip('\x00'),
                    "rssi": b.rssi,
                    "last_seen": b.last_seen
                })
                
            return result
            
        finally:
            sem.release() # 반드시 Lock 해제
            
    except posix_ipc.ExistentialError:
        return {"error": "공유 메모리가 존재하지 않습니다. C 데몬이 켜져 있는지 확인하세요."}
    except Exception as e:
        return {"error": f"메모리 읽기 실패: {str(e)}"}
    finally:
        if map_file: map_file.close()
        if shm: shm.close_fd()


class LightweightMVPConfigurator:
    def __init__(self):
        self.console = Console()
        self.xattr_key = "user.cafs.policy"

    def _split_multi_value(self, value):
        if not value or value == "X":
            return []
        return [item.strip() for item in value.split(',') if item.strip()]

    def _join_multi_value(self, values):
        values = [value.strip() for value in values if value and value.strip() and value.strip() != "X"]
        return ",".join(values) if values else "X"

    def _format_time_ranges(self, start_t, end_t):
        starts = self._split_multi_value(start_t)
        ends = self._split_multi_value(end_t)
        if not starts or not ends:
            return "조건 없음"
        ranges = []
        for start, end in zip(starts, ends):
            ranges.append(f"{start}시 ~ {end}시")
        return ", ".join(ranges) if ranges else "조건 없음"

    def _time_range_default(self, start_t, end_t):
        starts = self._split_multi_value(start_t)
        ends = self._split_multi_value(end_t)
        if not starts or not ends:
            return ""
        return ",".join(f"{start}-{end}" for start, end in zip(starts, ends))

    def _parse_time_ranges(self, raw_value):
        raw_value = raw_value.strip()
        if not raw_value:
            return "X", "X"

        starts = []
        ends = []
        for item in raw_value.split(','):
            item = item.strip()
            if not item:
                continue

            if '-' in item:
                start, end = [part.strip() for part in item.split('-', 1)]
            else:
                start = item
                end = item

            if not start.isdigit() or not end.isdigit():
                return None

            start_hour = int(start)
            end_hour = int(end)
            if not 0 <= start_hour <= 23 or not 0 <= end_hour <= 23:
                return None

            starts.append(str(start_hour))
            ends.append(str(end_hour))

        if not starts:
            return "X", "X"
        return ",".join(starts), ",".join(ends)

    def _ask_target_file(self, message):
        target_file = inquirer.text(
            message=message,
            validate=EmptyInputValidator("파일 경로는 필수입니다.")
        ).execute()

        if not os.path.exists(target_file) or not os.path.isfile(target_file):
            self.console.print(f"[bold red]오류: '{target_file}' 경로를 찾을 수 없거나 파일이 아닙니다.[/bold red]")
            return None

        return target_file

    def _parse_policy_string(self, policy_string):
        parts = policy_string.split('|')
        if len(parts) == 7:
            rule_id, start_t, end_t, wifi, bt, action, auto_close = parts
            return {
                "rule_id": rule_id,
                "start_t": start_t,
                "end_t": end_t,
                "wifi": wifi,
                "bt": bt,
                "action": action,
                "auto_close": auto_close,
                "format": "7-field",
            }
        if len(parts) == 6:
            rule_id, start_t, end_t, wifi, bt, action = parts
            return {
                "rule_id": rule_id,
                "start_t": start_t,
                "end_t": end_t,
                "wifi": wifi,
                "bt": bt,
                "action": action,
                "auto_close": "false",
                "format": "6-field",
            }
        if len(parts) == 4:
            rule_id, start_t, end_t, action = parts
            return {
                "rule_id": rule_id,
                "start_t": start_t,
                "end_t": end_t,
                "wifi": "X",
                "bt": "X",
                "action": action,
                "auto_close": "false",
                "format": "4-field",
            }
        return None

    def _policy_to_string(self, policy):
        return (
            f"{policy['rule_id']}|{policy['start_t']}|{policy['end_t']}|"
            f"{policy['wifi']}|{policy['bt']}|{policy['action']}|{policy.get('auto_close', 'false')}"
        )

    def _action_choices(self):
        return [
            Choice(value="deny", name="deny (완전 봉쇄 - 목록 숨김 및 I/O 원천 차단)"),
            Choice(value="read_only", name="read_only (안전 모드 - 읽기 전용, 쓰기/실행 차단)"),
            Choice(value="auto_run", name="auto_run (능동 실행 - 문맥 진입 시 파일/앱 자동 팝업)"),
            Choice(value="show", name="show (강제 허용 - 상위 폴더 deny 정책 등 예외 처리용)")
        ]

    def _context_choices(self, current_wifi="X", current_bt="X"):
        self.console.print("\n[bold cyan]--- 2. 공간/기기 문맥(Wi-Fi & BT) 설정 ---[/bold cyan]")
        self.console.print("[dim]C 데몬의 공유 메모리에서 현재 주변 환경을 읽어옵니다...[/dim]")

        context_data = get_current_context()

        wifi_choices = [Choice(value="X", name="조건 없음 (적용 안 함)")]
        known_wifi = {"X"}
        if "error" not in context_data:
            for w in context_data.get("wifi", []):
                known_wifi.add(w['bssid'])
                wifi_choices.append(Choice(value=w['bssid'], name=f"[Wi-Fi] {w['ssid']} ({w['bssid']}) - 신호: {w['signal']}"))
        else:
            self.console.print(f"[yellow]⚠ Wi-Fi 정보를 불러올 수 없습니다: {context_data['error']}[/yellow]")

        for wifi in reversed(self._split_multi_value(current_wifi)):
            if wifi not in known_wifi:
                wifi_choices.insert(1, Choice(value=wifi, name=f"기존 값 유지 ({wifi})"))

        bt_choices = [Choice(value="X", name="조건 없음 (적용 안 함)")]
        known_bt = {"X"}
        if "error" not in context_data:
            for b in context_data.get("bt", []):
                known_bt.add(b['mac'])
                bt_choices.append(Choice(value=b['mac'], name=f"[Bluetooth] MAC: {b['mac']} - RSSI: {b['rssi']}"))

        for bt in reversed(self._split_multi_value(current_bt)):
            if bt not in known_bt:
                bt_choices.insert(1, Choice(value=bt, name=f"기존 값 유지 ({bt})"))

        return wifi_choices, bt_choices

    def _input_policy_fields(self, existing=None):
        existing = existing or {}
        current_rule_id = existing.get("rule_id", "")
        current_start_t = existing.get("start_t", "")
        current_end_t = existing.get("end_t", "")
        current_wifi = existing.get("wifi", "X")
        current_bt = existing.get("bt", "X")
        current_action = existing.get("action", "deny")
        current_auto_close = existing.get("auto_close", "false") == "true"

        rule_id = inquirer.text(
            message="정책 ID (식별용, 예: night_hide):",
            default=current_rule_id,
            validate=EmptyInputValidator("정책 ID는 필수입니다.")
        ).execute()

        self.console.print("\n[bold yellow]--- 1. 시간 문맥(Time Context) 설정 ---[/bold yellow]")
        while True:
            time_range_in = inquirer.text(
                message="시간 조건 (예: 9-11,13-18 / 단일 시간은 22 / 조건 없으면 엔터):",
                default=self._time_range_default(current_start_t, current_end_t)
            ).execute()
            parsed_time = self._parse_time_ranges(time_range_in)
            if parsed_time:
                start_t, end_t = parsed_time
                break
            self.console.print("[bold red]시간 조건 형식이 올바르지 않습니다. 0~23 범위의 '시작-종료' 목록으로 입력하세요.[/bold red]")

        wifi_choices, bt_choices = self._context_choices(current_wifi, current_bt)
        current_wifi_values = self._split_multi_value(current_wifi)
        current_bt_values = self._split_multi_value(current_bt)

        wifi_selected = inquirer.checkbox(
            message="연결할 Wi-Fi 문맥을 선택하세요 (복수 선택 가능):",
            choices=wifi_choices,
            default=current_wifi_values
        ).execute()

        bt_selected = inquirer.checkbox(
            message="연결할 Bluetooth 기기(스마트워치/폰)를 선택하세요 (복수 선택 가능):",
            choices=bt_choices,
            default=current_bt_values
        ).execute()
        wifi_val = "X" if "X" in wifi_selected else self._join_multi_value(wifi_selected)
        bt_val = "X" if "X" in bt_selected else self._join_multi_value(bt_selected)

        # --- 액션 설정 ---
        self.console.print("\n[bold red]--- 3. 집행 액션(Action) 설정 ---[/bold red]")
        action_val = inquirer.select(
            message="조건 부합 시 집행할 상태/동작:",
            choices=self._action_choices(),
            default=current_action
        ).execute()

        auto_close_val = "false"
        if action_val == "auto_run":
            auto_close_val = "true" if inquirer.confirm(
                message="문맥 조건이 비활성화될 때 자동 실행한 파일/앱을 닫을까요?",
                default=current_auto_close
            ).execute() else "false"

        return {
            "rule_id": rule_id.strip(),
            "start_t": start_t,
            "end_t": end_t,
            "wifi": wifi_val,
            "bt": bt_val,
            "action": action_val,
            "auto_close": auto_close_val,
        }

    def apply_policy_to_file(self):
        """지정한 단일 파일에만 6단계 확장 정책 주입 (Wi-Fi, BT 포함)"""
        self.console.print(Panel.fit("[bold blue]CAAFS 정책 주입 (Context-Aware Control)[/bold blue]"))

        target_file = self._ask_target_file("정책을 적용할 대상 파일 경로 (예: /mnt/cafs_test/secret.txt):")
        if not target_file:
            return

        policy = self._input_policy_fields()

        # 경량 문자열 조립: rule_id|start|end|wifi|bt|action (6단계)
        policy_string = self._policy_to_string(policy)
        xattr_value = policy_string.encode('utf-8')

        # 커널 기록
        try:
            os.setxattr(target_file, self.xattr_key, xattr_value)
            self.console.print(f"\n[bold green]✔ xattr 주입 성공[/bold green]")
            self.console.print(f"[dim]대상 파일: {target_file}[/dim]")
            self.console.print(f"[dim]주입된 데이터: {policy_string}[/dim]\n")
        except OSError as e:
            self.console.print(f"\n[bold red]xattr 주입 실패: {e}[/bold red]\n")

    def edit_policy_for_file(self):
        """기존 xattr 정책을 읽어서 현재 값을 기본값으로 수정"""
        self.console.print(Panel.fit("[bold blue]CAAFS 정책 수정[/bold blue]"))

        target_file = self._ask_target_file("정책을 수정할 대상 파일 경로 (예: /mnt/cafs_test/secret.txt):")
        if not target_file:
            return

        try:
            policy_string = os.getxattr(target_file, self.xattr_key).decode('utf-8')
        except OSError:
            self.console.print(f"[bold yellow]해당 파일에 수정할 정책(xattr)이 존재하지 않습니다.[/bold yellow]\n")
            return

        existing_policy = self._parse_policy_string(policy_string)
        if not existing_policy:
            self.console.print(f"[bold red]기존 정책 형식을 해석할 수 없습니다: {policy_string}[/bold red]\n")
            return

        if existing_policy["format"] == "4-field":
            self.console.print("[yellow]기존 4필드 정책을 6필드 정책으로 변환하여 저장합니다.[/yellow]")

        self.console.print(f"[dim]현재 정책: {policy_string}[/dim]")
        updated_policy = self._input_policy_fields(existing_policy)
        updated_policy_string = self._policy_to_string(updated_policy)

        try:
            os.setxattr(target_file, self.xattr_key, updated_policy_string.encode('utf-8'))
            self.console.print(f"\n[bold green]✔ 정책 수정 성공[/bold green]")
            self.console.print(f"[dim]대상 파일: {target_file}[/dim]")
            self.console.print(f"[dim]수정된 데이터: {updated_policy_string}[/dim]\n")
        except OSError as e:
            self.console.print(f"\n[bold red]정책 수정 실패: {e}[/bold red]\n")

    def view_policies(self):
        """디렉토리를 스캔하여 6단계 파이프라인의 xattr 적용 현황 한눈에 조회"""
        mount_point = inquirer.text(
            message="현황을 조회할 마운트 폴더 경로 (예: /mnt/cafs_test):",
            validate=EmptyInputValidator("경로는 필수입니다.")
        ).execute()

        if not os.path.exists(mount_point) or not os.path.isdir(mount_point):
            self.console.print(f"[bold red]오류: '{mount_point}' 폴더를 찾을 수 없습니다.[/bold red]")
            return

        # 6단계에 맞춰 테이블 컬럼 확장
        table = Table(title=f"'{mount_point}' 내 개별 파일 정책 현황 (Live Scan)")
        table.add_column("파일명", style="cyan")
        table.add_column("Rule ID", style="magenta")
        table.add_column("Time (Start-End)", style="green")
        table.add_column("Wi-Fi BSSID", style="blue")
        table.add_column("BT MAC", style="yellow")
        table.add_column("Action", style="red")

        file_found = False
        for item in os.listdir(mount_point):
            file_path = os.path.join(mount_point, item)
            if os.path.isfile(file_path):
                try:
                    xattr_bytes = os.getxattr(file_path, self.xattr_key)
                    policy_string = xattr_bytes.decode('utf-8')
                    
                    parts = policy_string.split('|')
                    
                    # 7단계 규격 (자동 실행 종료 옵션 포함)
                    if len(parts) == 7:
                        rule_id, start_t, end_t, wifi, bt, action, auto_close = parts
                        time_str = self._format_time_ranges(start_t, end_t)
                        wifi_str = wifi if wifi != "X" else "-"
                        bt_str = bt if bt != "X" else "-"
                        action_str = f"{action} + auto_close" if auto_close == "true" else action
                        table.add_row(item, rule_id, time_str, wifi_str, bt_str, action_str)

                    # 6단계 규격
                    elif len(parts) == 6:
                        rule_id, start_t, end_t, wifi, bt, action = parts
                        time_str = self._format_time_ranges(start_t, end_t)
                        wifi_str = wifi if wifi != "X" else "-"
                        bt_str = bt if bt != "X" else "-"
                        table.add_row(item, rule_id, time_str, wifi_str, bt_str, action)
                    # 4단계 규격 (이전 버전 호환성)
                    elif len(parts) == 4:
                        rule_id, start_t, end_t, action = parts
                        time_str = self._format_time_ranges(start_t, end_t)
                        table.add_row(item, rule_id, time_str, "[dim]old format[/dim]", "[dim]old format[/dim]", action)
                    
                    else:
                        table.add_row(item, "[red]형식 오류[/red]", policy_string, "-", "-", "-")
                        
                    file_found = True
                except OSError:
                    table.add_row(item, "[dim]None[/dim]", "[dim]-[/dim]", "[dim]-[/dim]", "[dim]-[/dim]", "[dim]-[/dim]")
                    file_found = True

        if file_found:
            self.console.print(table)
        else:
            self.console.print("[dim]디렉토리에 파일이 없습니다.[/dim]")
        print()

    def remove_policy_from_file(self):
        """지정한 단일 파일의 xattr 정책 삭제"""
        target_file = inquirer.text(
            message="정책을 삭제할 대상 파일 경로 (예: /mnt/cafs_test/secret.txt):",
            validate=EmptyInputValidator("파일 경로는 필수입니다.")
        ).execute()

        if not os.path.exists(target_file) or not os.path.isfile(target_file):
            self.console.print(f"[bold red]오류: 파일을 찾을 수 없습니다.[/bold red]")
            return

        try:
            os.removexattr(target_file, self.xattr_key)
            self.console.print(f"[bold green]✔ '{target_file}'의 정책이 삭제되었습니다.[/bold green]\n")
        except OSError:
            self.console.print(f"[bold yellow]해당 파일에 삭제할 정책(xattr)이 존재하지 않습니다.[/bold yellow]\n")

    def run(self):
        while True:
            choice = inquirer.select(
                message="CAAFS Policy Configurator",
                choices=[
                    "1. 개별 파일 정책 주입 (Wi-Fi/BT 통합)",
                    "2. 폴더 내 파일 현황 스캔",
                    "3. 개별 파일 정책 수정",
                    "4. 개별 파일 정책 삭제",
                    "5. 종료",
                ],
            ).execute()

            if choice.startswith("1"): self.apply_policy_to_file()
            elif choice.startswith("2"): self.view_policies()
            elif choice.startswith("3"): self.edit_policy_for_file()
            elif choice.startswith("4"): self.remove_policy_from_file()
            elif choice.startswith("5"): break

if __name__ == "__main__":
    app = LightweightMVPConfigurator()
    app.run()
