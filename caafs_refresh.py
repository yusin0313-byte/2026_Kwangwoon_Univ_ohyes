import gi
gi.require_version('Nautilus', '3.0')
from gi.repository import Nautilus, GObject
import signal, os

class CaafsRefresh(GObject.GObject, Nautilus.LocationWidgetProvider):
    def __init__(self):
        # 현재 열린 Nautilus 창 목록
        self._windows = []

        # SIGUSR1 수신 시 _on_signal 호출 등록
        signal.signal(signal.SIGUSR1, self._on_signal)

        # 확장 로드 확인용 로그 (PID 포함, FUSE에서 kill 시 사용)
        print(f"[CAAFS] extension loaded, PID={os.getpid()}")

    def get_widget(self, uri, window):
        # Nautilus가 새 창/탭을 열 때 호출됨
        # 창 목록에 추가해서 나중에 reload 대상으로 사용
        if window not in self._windows:
            self._windows.append(window)
        return None  # UI 위젯은 추가하지 않음

    def _on_signal(self, signum, frame):
        # SIGUSR1 수신 시 호출
        # GLib 메인루프에서 안전하게 reload 실행 (signal handler는 직접 GUI 조작 불가)
        GObject.idle_add(self._reload_all)

    def _reload_all(self):
        # 열린 모든 Nautilus 창 reload
        for w in self._windows:
            try:
                w.reload()
            except Exception as e:
                print(f"[CAAFS] reload error: {e}")
        return False  # idle_add 콜백은 False 반환 시 1회만 실행
