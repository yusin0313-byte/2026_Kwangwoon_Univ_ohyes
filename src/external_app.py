import socket
import os
import threading
import queue
import tkinter as tk
import re

HEADER_FILE_PATH = "../include/caafs_socket.h"

class ContextRegistry:
    def __init__(self, mount_point):
        self.mount_point = mount_point
        # 인메모리 레지스트리: 디스크 대신 파이썬 메모리에 정책을 올려둡니다.
        # 구조: { "/mnt/cafs_test/sub/doc.txt": {"start": 9, "end": 18, "action": "auto_run"} }
        self.registry = {} 
        self.xattr_key = "user.cafs.policy"

    def build_initial_registry(self):
        """부팅 시 딱 1번 실행되어 하위 폴더까지 모든 파일의 정책을 긁어옵니다."""
        print(f"[*] 시스템 부팅: '{self.mount_point}' 및 하위 폴더 전수 스캔을 시작합니다...")
        
        # 🔍 os.walk를 사용하여 끝단까지 파고드는 재귀(Recursive) 탐색
        for root, dirs, files in os.walk(self.mount_point):
            # [엔지니어링 팁] .git이나 휴지통 같은 불필요한 시스템 폴더는 스캔에서 제외
            dirs[:] = [d for d in dirs if not d.startswith('.')]
            
            for file in files:
                full_path = os.path.join(root, file)
                self._scan_single_file(full_path)
                
        print(f"[*] 초기화 완료: 총 {len(self.registry)}개의 자동 실행 대상이 레지스트리에 등록되었습니다.")

    def _scan_single_file(self, file_path):
        """단일 파일의 xattr을 읽고 auto_run 정책이 있으면 메모리에 저장합니다."""
        try:
            xattr_bytes = os.getxattr(file_path, self.xattr_key)
            policy_string = xattr_bytes.decode('utf-8')
            
            # 파이썬 규격(rule_id | start | end | action) 파싱
            parts = policy_string.split('|')
            if len(parts) == 4:
                action = parts[3].strip()
                
                # '자동 실행(auto_run)' 정책을 가진 파일만 레지스트리에 올림 (메모리 절약)
                if action == "auto_run":
                    self.registry[file_path] = {
                        "rule_id": parts[0].strip(),
                        "start_t": int(parts[1]) if parts[1].strip().isdigit() else -1,
                        "end_t": int(parts[2]) if parts[2].strip().isdigit() else -1,
                        "action": action
                    }
        except OSError:
            pass # 정책이 부여되지 않은 일반 파일은 조용히 무시합니다.

def get_socket_path_from_header(header_path, define_macro):
    """C 헤더 파일에서 특정 매크로(#define)의 문자열 값을 추출합니다."""
    try:
        with open(header_path, 'r', encoding='utf-8') as f:
            content = f.read()
            # 정규식: #define EXT_SOCK_PATH "/tmp/어쩌구.sock" 패턴 찾기
            pattern = rf'#define\s+{define_macro}\s+"([^"]+)"'
            match = re.search(pattern, content)
            
            if match:
                return match.group(1) # 큰따옴표 안의 경로 문자열 반환
            else:
                raise ValueError(f"헤더 파일에서 '{define_macro}' 매크로를 찾을 수 없습니다.")
    except FileNotFoundError:
        print(f"[오류] '{header_path}' 파일을 찾을 수 없습니다. 경로를 확인하세요.")
        exit(1)

# 하드코딩 대신 헤더 파일에서 경로를 동적으로 읽어옵니다.
EXT_SOCK_PATH = get_socket_path_from_header(HEADER_FILE_PATH, "EXT_SOCK_PATH")

# 백그라운드 소켓 스레드와 메인 GUI 스레드 간의 통신 큐
msg_queue = queue.Queue()

def udp_server_thread():
    """백그라운드에서 FUSE 데몬의 UNIX 소켓 신호를 수신하는 스레드"""
    if os.path.exists(EXT_SOCK_PATH):
        os.remove(EXT_SOCK_PATH)

    server = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    server.bind(EXT_SOCK_PATH)

    print(f"[*] 외부 에이전트가 {EXT_SOCK_PATH} 에서 FUSE 신호를 대기 중입니다...")

    while True:
        try:
            data, _ = server.recvfrom(2048)
            
            # 1. 널 바이트 덩어리나 쓰레기 값을 안전하게 필터링
            decoded_data = data.decode('utf-8', errors='ignore').strip('\x00')
            parts = [p for p in decoded_data.split('\x00') if p.strip()]
            
            # 2. 정확히 2개(opcode, path)의 데이터가 들어왔을 때만 큐에 단 1번 삽입
            if len(parts) >= 2:
                opcode = parts[0].strip()
                target_path = parts[1].strip()
                print(f"[수신 정상] OP: {opcode} | PATH: {target_path}")
                msg_queue.put((opcode, target_path))
            else:
                print(f"[수신 무시] 알 수 없는 데이터 형식 (길이: {len(parts)}): {parts}")
                
        except Exception as e:
            print(f"[소켓 에러] {e}")

def check_queue(root):
    """메인 GUI 스레드에서 0.1초마다 큐를 확인하여 팝업을 트리거"""
    try:
        while True:
            # 큐에 데이터가 없으면 queue.Empty 에러 발생 후 탈출
            opcode, target_path = msg_queue.get_nowait()
            show_popup(opcode, target_path)
    except queue.Empty:
        pass
    finally:
        # 100ms 후 이 함수를 다시 실행하도록 스케줄링
        root.after(100, check_queue, root)

def show_popup(opcode, target_path):
    """실제 화면 중앙에 경고 팝업을 띄우는 함수"""
    
    #렌더링 충돌 방지
    os.environ['LIBGL_ALWAYS_SOFTWARE'] = '1'
    
    # 1. 방어적 로직: C 데몬에서 온 신호가 '차단(DENY, hide, crypto_lock 등)'과 관련이 없으면 무시
    valid_actions = ["DENY", "hide", "read_only"] 
    if not any(action in opcode for action in valid_actions):
        print(f"[무시됨] 차단 액션이 아님 (단순 로그): {opcode}")
        return

    popup = tk.Toplevel()
    popup.title("CAAFS 보안 시스템")
    popup.geometry("500x160")
    
    # 창을 화면 최상단에 강제로 고정
    popup.attributes('-topmost', True) 
    
    # 2. UI 문구 개선: 사용자가 직관적으로 '차단 당했음'을 알 수 있도록 붉은색 경고 강화
    lbl_title = tk.Label(popup, text="ACCESS DENIED", fg="red")
    lbl_title.pack(pady=10)
    
    lbl_info = tk.Label(popup, text=f"문맥 보안 정책에 의해 해당 파일의 I/O가 커널 수준에서 차단되었습니다.\n\n[발동된 정책] {opcode}\n[타겟 경로] {target_path}", font=("Arial", 10))
    lbl_info.pack(pady=5)
    
    btn_ok = tk.Button(popup, text="확인 (닫기)", command=popup.destroy, width=15)
    btn_ok.pack(pady=10)

def main():
    # 1. 소켓 수신용 백그라운드 데몬 스레드 시작
    t = threading.Thread(target=udp_server_thread, daemon=True)
    t.start()

    # 2. 메인 GUI 환경 설정
    root = tk.Tk()
    root.withdraw() # 메인 윈도우(빈 창)는 화면에서 숨김 처리
    
    # 3. 큐 확인 타이머 시작
    root.after(100, check_queue, root)
    
    # 4. GUI 이벤트 루프 시작 (이 루프가 돌아야 팝업이 렌더링됨)
    root.mainloop()

if __name__ == "__main__":
    main()
