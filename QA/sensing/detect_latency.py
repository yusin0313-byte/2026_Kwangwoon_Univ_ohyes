#!/usr/bin/env python3
# QA-LEVEL: L4
# QA-WHAT: C. 감지 지연 실측 — 실제 상황 변화(USB 꽂기·핫스팟 끄기·BT 끄기·프로세스 실행 등)부터
#          데몬 판정이 바뀔 때까지(deny+hide 파일이 숨거나 다시 보일 때까지) 몇 초 걸리는지
# QA-NEEDS: 우분투 VM, ./test.sh run 전체 스택(실제 감지기), API(기본 127.0.0.1:5000). USB·핫스팟·BT 기기는 축마다
# QA-RUN: show → setup <축> <값> → run <축> → report → clear  (아래 사용법)
"""감지 지연 실측 도우미.

  python3 QA/sensing/detect_latency.py show                 # 지금 문맥 값(조건 후보) 보기
  python3 QA/sensing/detect_latency.py setup <축> [값]      # 측정용 파일 + deny+hide 정책 걸기
  python3 QA/sensing/detect_latency.py run <축> [--count N] # 측정 (process 는 자동, 나머지는 사람 조작)
  python3 QA/sensing/detect_latency.py report               # 축·방향별 분포 → QA/.artifacts/sensing/latency_report_*.md
  python3 QA/sensing/detect_latency.py clear                # 측정용 파일·정책·프로세스 사본 정리

축: process / usb / wifi / bt / gateway
  process  값 생략 — /tmp/caafs_sense_proc (sleep 사본)을 스크립트가 직접 띄우고 죽인다
  usb      값 = show 의 device:<subsystem>:<model>:<serial>:<name>
  wifi     값 = 핫스팟 BSSID (aa:bb:cc:dd:ee:ff)
  bt       값 = 주변 BT 기기 MAC
  gateway  값 = gw:<게이트웨이 MAC>  (유선↔무선 전환 등으로 게이트웨이를 바꿀 수 있을 때만)

원리
  정책은 "조건이 있으면 deny+hide"(mode:match) 한 줄이다. 조건이 생기면 파일이 숨고(stat → ENOENT),
  사라지면 다시 보인다. 그래서 정책 하나로 두 방향(나타남·사라짐)의 감지 지연을 다 잰다.
  stat 만 쓰는 이유: 숨김은 팝업을 안 띄운다(open 폴링은 차단 팝업을 쏟아낸다 — 성능측정 R11).
  사라짐 방향의 지연 = "문맥을 벗어난 뒤에도 그대로인 시간" — mode:mismatch 정책이 풀려 있는 시간과 같다.

시각
  사람 조작은 Enter 를 누른 시각이 기준이다 — **Enter 를 누르고 바로 조작한다**(반응 시간만큼 길게 나온다).
  usb 는 udevadm monitor 의 커널 이벤트 시각도 같이 찍어 그걸 기준으로 쓴다(CLOCK_MONOTONIC, 같은 시계).
  process 는 스크립트가 띄우고 죽이는 순간이 기준이다.

유효성
  감지 순간 그 축의 updated_at 이 신선도 임계를 넘었으면 그 행은 무효다 — 낡으면 데몬이 CONTEXT_TIMEOUT
  (deny, 숨김 아님)으로 판정해 "다시 보임" 이 감지 때문이 아니게 된다.
"""

import argparse
import csv
import glob
import json
import os
import random
import re
import shutil
import signal
import statistics
import subprocess
import sys
import threading
import time
import urllib.request
from datetime import datetime

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "src"))
from policy_generation import begin_policy_cache_update, finish_policy_cache_update  # noqa: E402

BACKING = os.environ.get("CAAFS_DATA_ROOT", "/tmp/fuse_root")
MOUNT = os.environ.get("CAAFS_MOUNT_DIR", "/tmp/fuse_mount")
API = os.environ.get("CAAFS_CONTEXT_API", "http://127.0.0.1:5000/api/context")
PROBE_DIR = "sensing_probe"                       # 점으로 시작하면 안 된다 — 숨김 폴더처럼 다루는 도구가 있다
OUT_BASE = os.path.join(ROOT, "QA", ".artifacts", "sensing")
SETUP_FILE = os.path.join(OUT_BASE, "latency_setup.json")
PROC_PATH = "/tmp/caafs_sense_proc"              # process 축 전용 실행 파일(경로로 판정하므로 고유해야 한다)
POLICY_XATTR = "user.cafs.policy"
POLL_SEC = 0.005                                  # 상태 확인 간격 — 감지 지연(초 단위)에 비해 충분히 작다

# 축 정의
#   field: 정책의 어느 칸에 값을 넣나 / fresh: API updated_at 키 / stale: 신선도 임계(policy_eval.c:381-385 사본)
#   timeout: 한 번에 기다리는 상한 / expect: 코드로 계산한 기대 범위(초) — report 에서 비교
AXES = {
    "process": {"field": "process", "fresh": "process", "stale": 5, "timeout": 10,
                "expect": {"appear": (0.0, 1.2), "disappear": (0.0, 1.2)},
                "why": "process_detector 1초 주기(sleep(1)) + /proc 순회"},
    "usb": {"field": "device", "fresh": "device", "stale": 30, "timeout": 20,
            "expect": {"appear": (0.0, 1.0), "disappear": (0.0, 1.0)},
            "why": "dev_detector 는 udev add/remove 즉시 전송(0.1초 폴링). 기준은 커널 udev 이벤트 시각"},
    "wifi": {"field": "wifi", "fresh": "wifi", "stale": 90, "timeout": 90,
             "expect": {"appear": (0.0, 20.0), "disappear": (5.0, 20.0)},
             "why": "15초 스캔 주기 + 스캔 안 5초 대기, bss_expiration_scan_count 1. 나타남은 핫스팟 기동 시간이 더해진다"},
    "bt": {"field": "bt", "fresh": "bt", "stale": 30, "timeout": 150,
           "expect": {"appear": (0.0, 10.0), "disappear": (0.0, 70.0)},
           "why": "D-Bus 시그널은 즉시, 전송은 10초 타이머. 사라짐은 BlueZ 가 기기 객체를 지우면 다음 타이머, 아니면 EXPIRE_SEC 60초 + 10초"},
    "gateway": {"field": "network", "fresh": "gateway", "stale": 90, "timeout": 120,
                "expect": {"appear": (0.0, 30.0), "disappear": (0.0, 30.0)},
                "why": "gateway_detector 30초 주기"},
}

# 사람에게 보여 줄 조작 안내 — (나타나게, 사라지게)
GUIDE = {
    "usb": ("USB 를 꽂는다", "USB 를 뽑는다"),
    "wifi": ("핫스팟을 켠다", "핫스팟을 끈다"),
    "bt": ("측정 대상 기기의 블루투스를 켠다", "측정 대상 기기의 블루투스를 끈다"),
    "gateway": ("그 게이트웨이로 연결을 바꾼다", "다른 게이트웨이로 연결을 바꾼다"),
}


def die(msg):
    print(f"[detect_latency] {msg}", file=sys.stderr)
    sys.exit(1)


def fetch_context():
    """API 의 문맥. 실패하면 None — 측정은 계속하되 유효성 칸이 비게 된다."""
    try:
        with urllib.request.urlopen(API, timeout=2) as resp:
            return json.loads(resp.read().decode("utf-8"))
    except Exception:
        return None


def axis_age(axis):
    """그 축의 updated_at 나이(초). API 가 안 되면 None."""
    ctx = fetch_context()
    if not ctx:
        return None
    stamp = (ctx.get("updated_at") or {}).get(AXES[axis]["fresh"])
    if not stamp:
        return float("inf")                        # 0 = 감지기가 한 번도 안 보냄 → 낡음
    return time.time() - stamp


def probe_paths(axis):
    rel = os.path.join(PROBE_DIR, f"{axis}.txt")
    return os.path.join(BACKING, rel), os.path.join(MOUNT, rel)


def is_hidden(view_path):
    """마운트에서 안 보이면 True(조건 있음 → deny+hide). 다른 오류는 그대로 올린다."""
    try:
        os.stat(view_path)
        return False
    except FileNotFoundError:
        return True


def set_policy(backing_path, blob):
    """API 와 같은 방식(세대 토큰으로 감싸기)으로 백킹에 정책을 쓴다 — 데몬 정책 캐시가 바로 버려진다."""
    token = begin_policy_cache_update()
    ok = False
    try:
        if blob is None:
            try:
                os.removexattr(backing_path, POLICY_XATTR)
            except OSError:
                pass
        else:
            os.setxattr(backing_path, POLICY_XATTR, blob.encode("utf-8"))
        ok = True
    finally:
        finish_policy_cache_update(token, ok)


def load_setup():
    if not os.path.exists(SETUP_FILE):
        return {}
    with open(SETUP_FILE, encoding="utf-8") as f:
        return json.load(f)


def save_setup(data):
    os.makedirs(OUT_BASE, exist_ok=True)
    with open(SETUP_FILE, "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=False, indent=2)


# ---------------------------------------------------------------------------
# show / setup / clear
# ---------------------------------------------------------------------------


def cmd_show(_args):
    ctx = fetch_context()
    if not ctx:
        die(f"API 응답 없음: {API} — ./test.sh run 으로 스택을 띄웠는지 확인")
    now = time.time()
    print("== 신선도(초 전 갱신) ==")
    for key, stamp in (ctx.get("updated_at") or {}).items():
        print(f"  {key:15s} {('%.0f' % (now - stamp)) if stamp else '한 번도 안 옴'}")
    print("\n== usb 후보 (setup usb '<이 값>') ==")
    for d in ctx.get("devices", []):
        print(f"  device:{d['subsystem']}:{d['model']}:{d['serial']}:{d['name']}")
    print("\n== wifi 후보 (BSSID, SSID, dBm) ==")
    for w in ctx.get("wifi", []):
        print(f"  {w['bssid']}  {w['ssid']}  {w['signal']}")
    print("\n== bt 후보 (MAC, 이름, RSSI) ==")
    for b in ctx.get("bt", []):
        print(f"  {b['mac']}  {b['name']}  {b['rssi']}")
    gw = ctx.get("gateway") or {}
    print("\n== gateway 후보 ==")
    if gw.get("gw_mac"):
        print(f"  gw:{gw['gw_mac']}")
    print("\n이 값들은 위치 정보다 — 결과 파일(QA/.artifacts/sensing/)을 커밋하지 않는다")


def cmd_setup(args):
    axis = args.axis
    value = args.value
    if axis == "process":
        value = PROC_PATH
        sleep_bin = shutil.which("sleep") or "/bin/sleep"
        shutil.copy2(sleep_bin, PROC_PATH)        # 고유 경로의 sleep 사본 — 다른 프로세스와 안 겹친다
        os.chmod(PROC_PATH, 0o755)
    elif not value:
        die(f"{axis} 는 값이 필요하다 — show 로 후보를 본다")
    if axis == "gateway" and not value.startswith("gw:"):
        value = "gw:" + value
    if axis == "usb" and not value.startswith("device:"):
        die("usb 값은 device:<subsystem>:<model>:<serial>:<name> 형식이다 — show 출력을 그대로 쓴다")

    backing_path, view_path = probe_paths(axis)
    if not os.path.isdir(MOUNT):
        die(f"마운트가 없다: {MOUNT}")
    os.makedirs(os.path.dirname(backing_path), exist_ok=True)
    with open(backing_path, "w", encoding="utf-8") as f:
        f.write(f"감지 지연 측정용 ({axis})\n")

    # 정책: rule_id|start|end|wifi|bt|process|network|device|deny|hide|mode:match
    fields = {"wifi": "X", "bt": "X", "process": "X", "network": "X", "device": "X"}
    fields[AXES[axis]["field"]] = value
    blob = "|".join([f"sense_{axis}", "X", "X", fields["wifi"], fields["bt"], fields["process"],
                     fields["network"], fields["device"], "deny", "true", "mode:match"])
    set_policy(backing_path, blob)

    data = load_setup()
    data[axis] = {"value": value, "backing": backing_path, "view": view_path, "policy": blob,
                  "at": datetime.now().isoformat(timespec="seconds")}
    save_setup(data)
    time.sleep(0.5)
    state = "숨음(조건 있음)" if is_hidden(view_path) else "보임(조건 없음)"
    print(f"[setup] {axis} 정책을 걸었다: {blob}")
    print(f"[setup] 지금 상태: {state} — {view_path}")


def cmd_clear(_args):
    data = load_setup()
    for axis, info in data.items():
        try:
            set_policy(info["backing"], None)
        except OSError:
            pass
        for path in (info["backing"],):
            try:
                os.unlink(path)
            except OSError:
                pass
        print(f"[clear] {axis} 정리")
    try:
        os.rmdir(os.path.join(BACKING, PROBE_DIR))
    except OSError:
        pass
    subprocess.run(["pkill", "-f", f"^{PROC_PATH} "], check=False)
    try:
        os.unlink(PROC_PATH)
    except OSError:
        pass
    if os.path.exists(SETUP_FILE):
        os.unlink(SETUP_FILE)
    print("[clear] 끝")


# ---------------------------------------------------------------------------
# run
# ---------------------------------------------------------------------------


class UdevWatch:
    """usb 축 — udevadm monitor --kernel 을 띄워 두고, 기준 시각 이후 첫 usb add/remove 의 커널 시각을 꺼낸다."""

    LINE = re.compile(r"^KERNEL\[(\d+\.\d+)\]\s+(add|remove)\s+(\S+)\s+\((usb)\)")

    def __init__(self):
        self.proc = subprocess.Popen(["udevadm", "monitor", "--kernel", "--subsystem-match=usb"],
                                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, bufsize=1)
        self.events = []
        self.lock = threading.Lock()
        # 읽기는 별도 스레드가 막힌 채로 한다 — 메인 루프의 폴링을 방해하지 않게
        self.reader = threading.Thread(target=self._read_loop, daemon=True)
        self.reader.start()

    def _read_loop(self):
        for line in self.proc.stdout:
            m = self.LINE.match(line)
            if m:
                with self.lock:
                    self.events.append((float(m.group(1)), m.group(2)))

    def first_after(self, t0, action):
        time.sleep(0.2)                            # 마지막 줄이 읽기 스레드에 들어올 시간
        with self.lock:
            events = list(self.events)
        for ts, act in events:
            # Enter 보다 살짝 먼저 꽂은 경우(-2초)는 받고, 너무 먼 값은 시계가 다른 것으로 보고 버린다
            if act == action and t0 - 2.0 <= ts <= t0 + 60.0:
                return ts
        return None

    def reset(self):
        with self.lock:
            self.events.clear()

    def close(self):
        self.proc.terminate()


def wait_state(view_path, want_hidden, timeout):
    """상태가 want_hidden 이 될 때까지 폴링. 반환: (도달 시각 monotonic 또는 None, 시도 횟수)."""
    deadline = time.monotonic() + timeout
    tries = 0
    while time.monotonic() < deadline:
        tries += 1
        if is_hidden(view_path) == want_hidden:
            return time.monotonic(), tries
        time.sleep(POLL_SEC)
    return None, tries


def cmd_run(args):
    axis = args.axis
    info = load_setup().get(axis)
    if not info:
        die(f"{axis} 는 setup 이 안 돼 있다 — setup {axis} <값> 먼저")
    view_path = info["view"]
    cfg = AXES[axis]
    os.makedirs(OUT_BASE, exist_ok=True)
    out = os.path.join(OUT_BASE, f"latency_{axis}_{datetime.now():%m%d_%H%M%S}.csv")
    fields = ["axis", "iteration", "direction", "t0_mono", "t_event_mono", "t_detect_mono",
              "latency_s", "latency_from_t0_s", "tries", "result", "axis_age_s", "valid", "note"]
    count = args.count or (30 if axis == "process" else {"usb": 5, "wifi": 10, "bt": 5, "gateway": 3}[axis])

    udev = UdevWatch() if axis == "usb" else None
    child = None

    def cleanup(*_):
        if child and child.poll() is None:
            child.kill()
        if udev:
            udev.close()

    signal.signal(signal.SIGTERM, lambda *_: (cleanup(), sys.exit(130)))
    print(f"[run] {axis} — 방향마다 {count}회. 결과 {out}")
    print(f"[run] 기대: {cfg['why']}")
    rows = []
    try:
        with open(out, "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, fieldnames=fields)
            w.writeheader()
            iteration = 0
            done = {"appear": 0, "disappear": 0}
            while min(done.values()) < count:
                hidden_now = is_hidden(view_path)
                direction = "disappear" if hidden_now else "appear"
                if done[direction] >= count:
                    # 이 방향은 다 했다 — 반대 방향으로 가려면 상태부터 돌려놔야 한다
                    if axis == "process":
                        die("process 상태가 꼬였다 — clear 후 다시")
                    input(f"\n[run] {direction} 은 다 쟀다. 반대 상태로 만든 뒤 Enter (측정 안 함) ")
                    continue
                iteration += 1
                t_event = None
                note = ""
                if axis == "process":
                    # 감지기 주기 위상을 고르게 섞으려고 0~1.5초 기다렸다가 조작한다
                    time.sleep(random.uniform(0.0, 1.5))
                    t0 = time.monotonic()
                    if direction == "appear":
                        child = subprocess.Popen([PROC_PATH, "100000"])
                    else:
                        if child is None:
                            subprocess.run(["pkill", "-f", f"^{PROC_PATH} "], check=False)
                        else:
                            child.kill()
                            child.wait()
                            child = None
                else:
                    if udev:
                        udev.reset()
                    act = GUIDE[axis][0 if direction == "appear" else 1]
                    input(f"\n[{iteration}] {direction}: Enter 를 누르고 바로 → {act} ")
                    t0 = time.monotonic()
                    print("    기다리는 중…", flush=True)
                t_detect, tries = wait_state(view_path, direction == "appear", cfg["timeout"])
                age = axis_age(axis)
                if udev:
                    t_event = udev.first_after(t0, "add" if direction == "appear" else "remove")
                    if t_event is None:
                        note = "udev 이벤트 못 찾음 — Enter 기준"
                base = t_event if t_event is not None else t0
                valid = age is not None and age <= cfg["stale"]
                if age is None:
                    note = (note + "; " if note else "") + "API 안 됨 — 유효성 모름"
                row = {
                    "axis": axis, "iteration": iteration, "direction": direction,
                    "t0_mono": f"{t0:.6f}", "t_event_mono": f"{t_event:.6f}" if t_event else "",
                    "t_detect_mono": f"{t_detect:.6f}" if t_detect else "",
                    "latency_s": f"{t_detect - base:.3f}" if t_detect else "",
                    "latency_from_t0_s": f"{t_detect - t0:.3f}" if t_detect else "",
                    "tries": tries, "result": "ok" if t_detect else "timeout",
                    "axis_age_s": f"{age:.1f}" if age not in (None, float("inf")) else ("inf" if age else ""),
                    "valid": "yes" if valid else "no", "note": note,
                }
                w.writerow(row)
                f.flush()
                rows.append(row)
                if t_detect:
                    done[direction] += 1
                    print(f"    {direction} {float(row['latency_s']):.2f}초"
                          f"{'' if valid else '  (무효 — 축이 낡음)'}")
                else:
                    print(f"    {cfg['timeout']}초 안에 안 바뀌었다(timeout) — 상태를 확인하고 계속")
    except KeyboardInterrupt:
        print("\n[run] 중단 — 지금까지 결과는 남는다")
    finally:
        cleanup()
    print(f"[run] 끝 — {out}")


# ---------------------------------------------------------------------------
# report
# ---------------------------------------------------------------------------


def _pct(values, p):
    s = sorted(values)
    if not s:
        return None
    k = (len(s) - 1) * p / 100
    lo, hi = int(k), min(int(k) + 1, len(s) - 1)
    return s[lo] + (s[hi] - s[lo]) * (k - lo)


def cmd_report(_args):
    files = sorted(glob.glob(os.path.join(OUT_BASE, "latency_*.csv")))
    if not files:
        die(f"결과가 없다: {OUT_BASE}/latency_*.csv")
    groups = {}
    for path in files:
        with open(path, encoding="utf-8") as f:
            for r in csv.DictReader(f):
                groups.setdefault((r["axis"], r["direction"]), []).append(r)
    lines = [f"# C. 감지 지연 실측 보고 ({datetime.now():%Y-%m-%d %H:%M:%S})", "",
             "- 지연 = 조작(usb 는 커널 udev 이벤트, 사람 조작은 Enter, process 는 실행·kill) → 마운트에서 숨김/보임이 바뀐 순간",
             "- 나타남 = 조건이 생김 → deny+hide 적용, 사라짐 = 조건이 없어짐 → 해제. **사라짐 지연은 `mode:mismatch` 정책이 문맥을 벗어난 뒤 풀려 있는 시간과 같다**",
             "- 무효 = 감지 순간 그 축이 신선도 임계를 넘은 행(낡음 판정이 섞임). 통계에서 뺀다", "",
             "| 축 | 방향 | 유효 n | 중앙값(초) | p90 | 최소 | 최대 | timeout | 무효 | 기대(초) | 기대 안 |",
             "|---|---|---|---|---|---|---|---|---|---|---|"]
    for axis in AXES:
        for direction in ("appear", "disappear"):
            rows = groups.get((axis, direction))
            if not rows:
                continue
            ok = [float(r["latency_s"]) for r in rows if r["result"] == "ok" and r["valid"] == "yes"]
            timeouts = sum(1 for r in rows if r["result"] == "timeout")
            invalid = sum(1 for r in rows if r["result"] == "ok" and r["valid"] != "yes")
            lo, hi = AXES[axis]["expect"][direction]
            inside = sum(1 for v in ok if lo <= v <= hi)
            label = "나타남" if direction == "appear" else "사라짐"
            if ok:
                lines.append(f"| {axis} | {label} | {len(ok)} | {statistics.median(ok):.2f} | {_pct(ok, 90):.2f} | "
                             f"{min(ok):.2f} | {max(ok):.2f} | {timeouts} | {invalid} | {lo:g}~{hi:g} | {inside}/{len(ok)} |")
            else:
                lines.append(f"| {axis} | {label} | 0 | - | - | - | - | {timeouts} | {invalid} | {lo:g}~{hi:g} | - |")
    lines += ["", "## 기대 범위 근거", ""]
    for axis, cfg in AXES.items():
        lines.append(f"- **{axis}**: {cfg['why']}")
    lines += ["", "사람 조작 축(wifi·bt·gateway)은 Enter → 실제 조작 사이 반응 시간만큼 길게 나온다. "
              "wifi 나타남에는 핫스팟이 켜져 비컨을 내기까지의 시간도 들어 있다.", ""]
    out = os.path.join(OUT_BASE, f"latency_report_{datetime.now():%m%d_%H%M%S}.md")
    with open(out, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    print(f"\n보고서: {out}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="cmd", required=True)
    sub.add_parser("show").set_defaults(func=cmd_show)
    p = sub.add_parser("setup")
    p.add_argument("axis", choices=list(AXES))
    p.add_argument("value", nargs="?")
    p.set_defaults(func=cmd_setup)
    p = sub.add_parser("run")
    p.add_argument("axis", choices=list(AXES))
    p.add_argument("--count", type=int, default=0, help="방향마다 횟수(기본 process 30, usb 5, wifi 10, bt 5, gateway 3)")
    p.set_defaults(func=cmd_run)
    sub.add_parser("report").set_defaults(func=cmd_report)
    sub.add_parser("clear").set_defaults(func=cmd_clear)
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
