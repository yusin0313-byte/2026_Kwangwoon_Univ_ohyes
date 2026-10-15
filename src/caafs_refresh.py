import os, socket
import gi
gi.require_version('Nautilus', '3.0')
from gi.repository import Nautilus, GObject, GLib

SOCK = "/tmp/caafs.sock"
MOUNT_URI = "file:///tmp/fuse_mount"   # 실제 마운트 경로로 수정

class CaafsRefresh(GObject.GObject, Nautilus.LocationWidgetProvider):
    def __init__(self):
        self._windows = set()
        if os.path.exists(SOCK):
            os.unlink(SOCK)
        s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        s.bind(SOCK)
        s.setblocking(False)
        self._sock = s
        GLib.io_add_watch(s.fileno(), GLib.IO_IN, self._on_msg)

    def get_widget(self, uri, window):
        print("[caafs] get_widget:", uri, flush=True)
        if uri.startswith(MOUNT_URI):
            self._windows.add(window)
            window.connect("destroy", lambda w: self._windows.discard(w))
        return None
	
    def _on_msg(self, fd, condition):
        try:
            self._sock.recv(64)
        except BlockingIOError:
            return True
        for w in list(self._windows):
            GObject.idle_add(w.activate_action, "reload", None)
        return True

