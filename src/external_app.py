import socket
import os
import threading
import queue
import tkinter as tk
import re

HEADER_FILE_PATH = "../include/caafs_socket.h"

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
    # 기존에 남아있는 소켓 파일 찌꺼기 삭제
    if os.path.exists(EXT_SOCK_PATH):
        os.remove(EXT_SOCK_PATH)

    # AF_UNIX (로컬 통신), SOCK_DGRAM (데이터그램) 소켓 생성
    server = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    server.bind(EXT_SOCK_PATH)

    print(f"[*] 외부 에이전트가 {EXT_SOCK_PATH} 에서 FUSE 신호를 대기 중입니다...")

    while True:
        try:
            # C 구조체 크기를 고려해 넉넉한 버퍼 할당
            data, _ = server.recvfrom(2048)
            
            # C 구조체의 문자열은 NULL(\x00)로 끝남. 이를 파싱하여 분리
            decoded_data = data.decode('utf-8', errors='ignore')
            parts = [p for p in decoded_data.split('\x00') if p.strip()]
            
            if len(parts) >= 2:
                opcode = parts[0].strip()
                target_path = parts[1].strip()

                print(f"[수신] OP: {opcode} | PATH: {target_path}")
                msg_queue.put((opcode, target_path))
            else:
                print(f"[경고] 규격에 맞지 않는 소켓 데이터 수신 : {parts}")
                opcode = "UNKNOWN"
                target_path = decoded_data.replace('\x00', ' ').strip()

            print(f"[수신] OP: {opcode} | PATH: {target_path}")
            
            # 수신된 데이터를 GUI를 띄우기 위해 큐에 삽입
            msg_queue.put((opcode, target_path))
            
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
    lbl_title = tk.Label(popup, text="🚫 파일 접근 거부됨 (Access Denied)", font=("Arial", 14, "bold"), fg="red")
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