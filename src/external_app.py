import socket
import os
import threading
import queue
import tkinter as tk
import re
import subprocess
import time
from datetime import datetime

HEADER_FILE_PATH = "../include/caafs_socket.h"
MOUNT_POINT = "/tmp/fuse_root"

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
        for root, dirs, files in os.walk(self.mount_point):
            dirs[:] = [d for d in dirs if not d.startswith('.')]
            for file in files:
                self._scan_single_file(os.path.join(root, file))
    def _scan_single_file(self, file_path):
        try:
            xattr_bytes = os.getxattr(file_path, self.xattr_key)
            for raw_policy in xattr_bytes.decode('utf-8').splitlines():
                parts = raw_policy.split('|')
                if len(parts) < 4:
                    continue

                action = None
                auto_close = False
                if len(parts) >= 8:
                    action = parts[6].strip()
                    auto_close = parts[7].strip().lower() == "true"
                elif len(parts) == 7:
                    if parts[6].strip().lower() in ("true", "false"):
                        action = parts[5].strip()
                        auto_close = parts[6].strip().lower() == "true"
                    else:
                        action = parts[6].strip()
                elif len(parts) == 6:
                    action = parts[5].strip()
                elif len(parts) == 4:
                    action = parts[3].strip()

                if action == "auto_run":
                    rule_id = parts[0].strip()
                    registry_key = f"{file_path}#{rule_id}"
                    self.registry[registry_key] = {
                        "file_path": file_path,
                        "rule_id": rule_id,
                        "time_ranges": self._parse_time_ranges(parts[1], parts[2]),
                        "auto_close": auto_close,
                    }
        except OSError:
            pass

    def _parse_time_ranges(self, start_raw, end_raw):
        if start_raw.strip() == "X":
            return [(-1, -1)]

        starts = [item.strip() for item in start_raw.split(',') if item.strip()]
        ends = [item.strip() for item in end_raw.split(',') if item.strip()]
        ranges = []
        for start, end in zip(starts, ends):
            if start.isdigit() and end.isdigit():
                ranges.append((int(start), int(end)))
        return ranges or [(-1, -1)]


def close_auto_run_process(registry_obj, registry_key):
    policy = registry_obj.registry.get(registry_key, {})
    file_path = policy.get("file_path", registry_key)
    process = registry_obj.processes.pop(registry_key, None)
    if process and process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            process.kill()

    # xdg-open often exits after delegating to the real desktop app. Best-effort cleanup
    # for viewers/editors that keep the opened file path in their command line.
    subprocess.run(["pkill", "-f", file_path], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    print(f"[자동 종료] 문맥 이탈로 자동 실행 대상을 종료 시도했습니다: {file_path}")
# ====================================================================
# ⏰ [모듈 2] 문맥 모니터링 및 자동 실행 스레드
# ====================================================================
def legacy_context_monitor_thread(registry_obj):
    """지정된 주기마다 조건이 맞으면 파일을 자동 실행"""
    while True:
        current_hour = datetime.now().hour
        
        for registry_key, policy in registry_obj.registry.items():
            file_path = policy["file_path"]
            is_active_context = False
            for start_t, end_t in policy["time_ranges"]:
                if start_t == -1:
                    is_active_context = True
                elif start_t <= end_t:
                    if start_t <= current_hour <= end_t: is_active_context = True
                else:
                    if current_hour >= start_t or current_hour <= end_t: is_active_context = True

                if is_active_context:
                    break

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
    """Run auto_run policies when their time context becomes active."""
    while True:
        registry_obj.refresh_registry()
        current_hour = datetime.now().hour

        for registry_key, policy in list(registry_obj.registry.items()):
            file_path = policy["file_path"]
            is_active_context = False

            for start_t, end_t in policy["time_ranges"]:
                if start_t == -1:
                    is_active_context = True
                elif start_t <= end_t:
                    is_active_context = start_t <= current_hour <= end_t
                else:
                    is_active_context = current_hour >= start_t or current_hour <= end_t

                if is_active_context:
                    break

            if is_active_context and registry_key not in registry_obj.triggered:
                print(f"[auto_run] context matched, opening: {file_path}")
                try:
                    process = subprocess.Popen(["xdg-open", file_path])
                    if policy.get("auto_close"):
                        registry_obj.processes[registry_key] = process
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
