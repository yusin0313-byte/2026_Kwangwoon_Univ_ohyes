# -*- coding: utf-8 -*-
"""
CAAFS 아키텍처 구조도 생성 스크립트
PROJECT_OVERVIEW.md 의 ASCII 다이어그램을 matplotlib 그림(PNG)으로 그린다.
실행: python draw_architecture.py  ->  architecture.png 생성
"""

import matplotlib
matplotlib.use("Agg")  # 화면 없이 파일로 저장
import matplotlib.pyplot as plt
from matplotlib.patches import FancyBboxPatch, FancyArrowPatch
from matplotlib.font_manager import FontProperties

# --- 한글 폰트 설정 (Windows 맑은 고딕) ---
FONT = FontProperties(fname="C:/Windows/Fonts/malgun.ttf")
FONT_BD = FontProperties(fname="C:/Windows/Fonts/malgunbd.ttf")
plt.rcParams["axes.unicode_minus"] = False

# --- 색상 팔레트 (계층별) ---
C_DETECTOR = "#E8F0FE"   # 감지기 계층 (연파랑)
C_AGG      = "#FCE8B2"   # 수집기 (노랑)
C_FUSE     = "#D7F0DB"   # FUSE 데몬 (연초록)
C_BACKEND  = "#F3D9FA"   # 백엔드 API (연보라)
C_EXT      = "#FADBD8"   # 외부 실행기 (연분홍)
C_FRONT    = "#D6EAF8"   # 프론트엔드 (하늘)
C_POLICY   = "#EAEDED"   # 정책 도구 (회색)
EDGE       = "#5D6D7E"

fig, ax = plt.subplots(figsize=(15, 11))
ax.set_xlim(0, 100)
ax.set_ylim(0, 100)
ax.axis("off")


def box(x, y, w, h, title, lines, face, title_size=13, body_size=9.5):
    """둥근 모서리 박스 + 제목 + 본문 여러 줄."""
    ax.add_patch(FancyBboxPatch(
        (x, y), w, h,
        boxstyle="round,pad=0.6,rounding_size=1.2",
        linewidth=1.6, edgecolor=EDGE, facecolor=face, zorder=2))
    ax.text(x + w / 2, y + h - 3.2, title,
            ha="center", va="top", fontproperties=FONT_BD,
            fontsize=title_size, color="#1B2631", zorder=3)
    if lines:
        ax.text(x + w / 2, y + h - 7.2, "\n".join(lines),
                ha="center", va="top", fontproperties=FONT,
                fontsize=body_size, color="#212F3D", zorder=3,
                linespacing=1.5)


def arrow(x1, y1, x2, y2, label="", style="-|>", color=EDGE,
          lw=1.8, ls="-", label_dx=0, label_dy=0, fs=8.5):
    ax.add_patch(FancyArrowPatch(
        (x1, y1), (x2, y2), arrowstyle=style, mutation_scale=18,
        linewidth=lw, color=color, linestyle=ls, zorder=1,
        shrinkA=2, shrinkB=2))
    if label:
        ax.text((x1 + x2) / 2 + label_dx, (y1 + y2) / 2 + label_dy, label,
                ha="center", va="center", fontproperties=FONT,
                fontsize=fs, color="#7B241C",
                bbox=dict(boxstyle="round,pad=0.25", fc="white",
                          ec="none", alpha=0.85), zorder=4)


# ===================== 제목 =====================
ax.text(50, 98, "CAAFS — Context-Aware FUSE File System 아키텍처",
        ha="center", va="top", fontproperties=FONT_BD, fontsize=17,
        color="#154360")

# ===================== 1) 감지기 계층 =====================
box(3, 82, 46, 13, "[ 감지기 계층 / Detectors (C) ]",
    ["bt_detector_dbus · wifi_detector · gateway_detector",
     "dev_detector · process_detector",
     "각자 UNIX DGRAM 소켓으로 DGRAM_Event 전송"],
    C_DETECTOR)

# ===================== 2) 문맥 수집기 =====================
box(3, 62, 46, 15, "[ 문맥 수집기 / context_aggregator (C) ]",
    ["· 모든 감지기 이벤트 → 하나의 Context 로 통합",
     "· 공유메모리(/caafs_context) + 세마포어(/caafs_sema) 기록",
     "· ncurses 로 현재 문맥 실시간 출력"],
    C_AGG)

# ===================== 3) FUSE 데몬 =====================
box(3, 34, 44, 22, "[ FUSE 데몬 / caafs_daemon ]",
    ["fuse_passthrough.c",
     "· 마운트: /tmp/fuse_mount",
     "· 파일 접근마다 evaluate_policy",
     "   (xattr 정책 + 현재 문맥)",
     "· hide / deny / read_only 적용",
     "· ActionEvent 를 외부 실행기로 전송"],
    C_FUSE)

# ===================== 4) 백엔드 API =====================
box(54, 62, 43, 15, "[ 백엔드 API / Flask :5000 ]",
    ["src/backend/api_server.py",
     "· SHM 읽어 문맥을 JSON 제공",
     "· xattr 정책 CRUD (파일 대상)",
     "· 서버 파일 브라우저  (/api/*)"],
    C_BACKEND)

# ===================== 5) 프론트엔드 =====================
box(54, 40, 43, 15, "[ 프론트엔드 / React + Vite :5173 ]",
    ["Tailwind CSS",
     "· 문맥 대시보드 (BT/WiFi/장치/프로세스)",
     "· 정책 설정 UI + 서버 파일 브라우저",
     "· 백엔드 API 를 HTTP(CORS)로 호출"],
    C_FRONT)

# ===================== 6) 외부 실행기 =====================
box(3, 12, 44, 15, "[ 외부 실행기 / external_app (Python) ]",
    ["tkinter GUI · 인메모리 레지스트리(디스크 I/O 0)",
     "· 정책 트리거 시 데스크톱 알림 / 프로그램 자동실행",
     "· 중복 실행 방지, 실행 프로세스 추적"],
    C_EXT)

# ===================== 7) 정책 설정 도구 =====================
box(54, 12, 43, 15, "[ 정책 설정 도구 ]",
    ["· Web UI (React) — 백엔드 경유 xattr 주입/조회/삭제",
     "· CLI (cli_configurator.py, rich+InquirerPy)",
     "   SHM 문맥 읽어 사용자 선택으로 xattr 직접 주입"],
    C_POLICY)

# ===================== 화살표 (데이터 흐름) =====================
# 감지기 -> 수집기
arrow(26, 82, 26, 77.5,
      "/tmp/aggregator_sock.sock  (UNIX DGRAM)", label_dx=0, label_dy=0, fs=8)
# 수집기 -> FUSE (SHM)
arrow(20, 62, 20, 56.5, "SHM (읽기전용 mmap)", label_dx=-1, label_dy=0, fs=8)
# 수집기 -> 백엔드 (SHM)
arrow(49, 68, 54, 68, "SHM", label_dy=1.6, fs=8)
# 백엔드 <-> 프론트 (HTTP)
arrow(75.5, 62, 75.5, 55, "HTTP (CORS)", label_dx=6, fs=8)
# FUSE -> 외부실행기 (ActionEvent)
arrow(25, 34, 25, 27,
      "UNIX 소켓 (ActionEvent / DGRAM_External)", label_dx=0, fs=7.5)
# 정책도구(Web) -> 백엔드  (정책 주입 경로)
arrow(70, 27, 70, 40, "정책 주입", style="-|>", ls="--",
      color="#884EA0", label_dx=6, fs=8)
# 정책도구(CLI) -> FUSE의 xattr (파일에 직접) : 수집기 SHM도 읽음
arrow(54, 19.5, 47, 19.5, "xattr 직접 주입", style="-|>", ls="--",
      color="#884EA0", label_dy=-2, fs=8)

# ===================== 범례 =====================
legend_items = [
    ("감지기 (C)", C_DETECTOR),
    ("수집기 (C)", C_AGG),
    ("FUSE 데몬 (C)", C_FUSE),
    ("백엔드 (Python)", C_BACKEND),
    ("외부 실행기 (Python)", C_EXT),
    ("프론트 (React)", C_FRONT),
    ("정책 도구", C_POLICY),
]
lx, ly = 3, 4
for i, (name, color) in enumerate(legend_items):
    ex = lx + i * 13.5
    ax.add_patch(FancyBboxPatch(
        (ex, ly), 2.2, 2.2, boxstyle="round,pad=0.1,rounding_size=0.4",
        linewidth=1, edgecolor=EDGE, facecolor=color))
    ax.text(ex + 2.9, ly + 1.1, name, ha="left", va="center",
            fontproperties=FONT, fontsize=8.5, color="#212F3D")

plt.tight_layout()
out = "architecture.png"
plt.savefig(out, dpi=170, bbox_inches="tight", facecolor="white")
print(f"[완료] 구조도 저장: {out}")
