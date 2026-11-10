#!/usr/bin/env python3
"""실제 문맥 변화 → 차단/해제까지의 종단 반응 시간 실측(M7). 사람이 상태를 바꾸는 방식.

QA-LEVEL: L3
QA-WHAT:  USB·WiFi·BT·게이트웨이 변화(사람)와 프로세스 시작·종료(자동) 뒤 파일 판정이
          바뀌기까지의 시간. 감지기 주기로 계산한 범위와 비교한다.
QA-NEEDS: 전체 스택(./test.sh run — 실제 감지기 포함), 해당 하드웨어(동글·USB·BT 기기·핫스폿)
QA-RUN:   python3 QA/benchmark/reaction.py check
          python3 QA/benchmark/reaction.py setup wifi aa:bb:cc:dd:ee:ff
          python3 QA/benchmark/reaction.py trial wifi-off      (상태를 바꾸는 순간 Enter)
          python3 QA/benchmark/reaction.py process-auto 20
          python3 QA/benchmark/reaction.py report
          python3 QA/benchmark/reaction.py cleanup

측정 방법
- 대상 파일 하나에 "조건에서 벗어나면 숨김+차단"(deny, hide=true, mode:mismatch) 정책을 건다.
  조건이 있으면 보이고, 없어지면 숨는다.
- 판정은 stat() 으로 본다. 숨김이면 ENOENT. open() 으로 보면 차단될 때마다 데몬이
  external_app 에 팝업을 보내는데 빈도 제한이 없어, 해제를 기다리는 동안 팝업이 쏟아진다.
  stat 의 숨김 판정도 open 과 같은 정책 평가(그 순간의 공유 메모리 스냅샷)를 탄다.
- 시각은 Enter 를 누른 순간(t0)과 판정이 뒤집힌 첫 stat(t1). 사람 반응 오차(~0.3초)는
  WiFi 15초·BT 20초 만료에 비해 작다. USB 는 오차가 상대적으로 크니 여러 번 한다.
- 50ms 간격으로 본다 — 해상도 50ms.

결과: QA/.artifacts/benchmark/reaction/reaction.csv (실행할 때마다 이어 쓴다)
"""

import argparse
import csv
import os
import shutil
import signal
import subprocess
import sys
import time

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(REPO_ROOT, "src"))
from policy_generation import begin_policy_cache_update, finish_policy_cache_update  # noqa: E402

BACKING = os.environ.get("CAAFS_DATA_ROOT", "/tmp/fuse_root")
MOUNT = os.environ.get("CAAFS_MOUNT_DIR", "/tmp/fuse_mount")
REL = ".caafs_bench_reaction/target.txt"   # 점 폴더 — external_app 의 auto_run 스캔에서 빠진다
OUT = os.path.join(REPO_ROOT, "QA", ".artifacts", "benchmark", "reaction")
CSV_PATH = os.path.join(OUT, "reaction.csv")
STATE_PATH = os.path.join(OUT, "setup.txt")
PROC_BIN = "/tmp/caafs_bench_proc_sleep"

POLL_SEC = 0.05
AXES = ("wifi", "bt", "process", "network", "device")

# 코드에서 계산한 감지 지연(2026-10-19 확인). report 가 실측과 나란히 보여 준다.
EXPECTED = {
    "wifi": "약 0~20초 (15초 주기 + 스캔 내 5초 대기, wifi_detector.c:36,142)",
    "bt": "사라짐 약 20~30초 (EXPIRE_SEC 20 + 10초 타이머) / 나타남 미확인",
    "process": "약 0~1초 (1초 주기, process_detector.c:230)",
    "network": "gw·subnet·vpn 약 0~30초 (30초 주기)",
    "device": "약 0~1초 (udev 이벤트, 0.1초 폴링)",
}


def target_paths():
    return os.path.join(BACKING, REL), os.path.join(MOUNT, REL)


def visible():
    """마운트에서 대상이 보이나(=허용). 숨김이면 False."""
    try:
        os.stat(target_paths()[1])
        return True
    except FileNotFoundError:
        return False


def set_policy(line):
    backing, _ = target_paths()
    token = begin_policy_cache_update()   # 데몬 정책 캐시 세대 토큰(웹 UI 와 같은 경로)
    ok = False
    try:
        os.setxattr(backing, "user.cafs.policy", line.encode())
        ok = True
    finally:
        finish_policy_cache_update(token, ok)


def policy_line(axis, condition, mode):
    fields = {a: "X" for a in AXES}
    fields[axis] = condition
    return (f"rx|X|X|{fields['wifi']}|{fields['bt']}|{fields['process']}|"
            f"{fields['network']}|{fields['device']}|deny|true|mode:{mode}")


def stack_ok():
    if not os.path.ismount(MOUNT):
        print(f"[중단] {MOUNT} 가 마운트돼 있지 않다. ./test.sh run 으로 스택을 띄우세요.")
        return False
    if subprocess.run(["pgrep", "-f", "context_aggregator"], capture_output=True).returncode != 0:
        print("[중단] context_aggregator 가 없다.")
        return False
    return True


def cmd_setup(axis, condition, mode="mismatch"):
    if not stack_ok():
        return 1
    backing, _ = target_paths()
    os.makedirs(os.path.dirname(backing), exist_ok=True)
    with open(backing, "w") as fp:
        fp.write("reaction target\n")
    line = policy_line(axis, condition, mode)
    set_policy(line)
    os.makedirs(OUT, exist_ok=True)
    with open(STATE_PATH, "w") as fp:
        fp.write(f"{axis}\n{line}\n")
    time.sleep(0.5)
    print(f"정책: {line}")
    print(f"지금 상태: {'보임(허용)' if visible() else '숨김(차단)'}")
    return 0


def current_axis():
    try:
        with open(STATE_PATH) as fp:
            return fp.readline().strip()
    except FileNotFoundError:
        return ""


def wait_flip(start_state, timeout):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if visible() != start_state:
            return time.time_ns()
        time.sleep(POLL_SEC)
    return 0


def record(axis, label, direction, t0, t1, note=""):
    os.makedirs(OUT, exist_ok=True)
    new = not os.path.exists(CSV_PATH)
    with open(CSV_PATH, "a", newline="", encoding="utf-8") as fp:
        w = csv.writer(fp, lineterminator="\n")
        if new:
            w.writerow(["axis", "label", "direction", "t_action_ns", "t_flip_ns", "latency_s", "status", "note"])
        if t1:
            w.writerow([axis, label, direction, t0, t1, f"{(t1 - t0) / 1e9:.3f}", "ok", note])
        else:
            w.writerow([axis, label, direction, t0, "", "", "timeout", note])


def cmd_trial(label, timeout):
    axis = current_axis()
    if not axis or not stack_ok():
        print("먼저 setup 을 하세요.")
        return 1
    start = visible()
    direction = "block" if start else "unblock"
    print(f"[{axis}] 지금 {'보임' if start else '숨김'} → {direction} 을 잰다.")
    input("상태를 바꾸는(동글 끄기·USB 뽑기 등) 바로 그 순간 Enter ▶ ")
    t0 = time.time_ns()
    t1 = wait_flip(start, timeout)
    record(axis, label, direction, t0, t1)
    print(f"  → {((t1 - t0) / 1e9):.2f} 초" if t1 else f"  → {timeout}초 안에 안 바뀜(timeout)")
    return 0


def cmd_process_auto(count):
    """가짜 프로세스를 띄웠다 죽이며 자동 반복. 프로세스가 돌면 숨김(mode:match)."""
    shutil.copy("/bin/sleep", PROC_BIN)
    if cmd_setup("process", PROC_BIN, mode="match") != 0:
        return 1
    if not visible():
        print("[중단] 시작 상태가 숨김이다 — 같은 경로 프로세스가 이미 떠 있는지 보세요.")
        return 1
    proc = None
    try:
        for i in range(1, count + 1):
            t0 = time.time_ns()
            proc = subprocess.Popen([PROC_BIN, "600"])
            t1 = wait_flip(True, 30)
            record("process", f"auto{i}", "block", t0, t1, "자동")
            time.sleep(0.5)
            t0 = time.time_ns()
            proc.send_signal(signal.SIGTERM)
            proc.wait()
            proc = None
            t1 = wait_flip(False, 30)
            record("process", f"auto{i}", "unblock", t0, t1, "자동")
            print(f"  {i}/{count}")
            time.sleep(1.0 + (i % 7) * 0.13)   # 1초 주기와 맞물리지 않게 간격을 흔든다
    finally:
        # Ctrl+C 로 끊어도 가짜 프로세스가 600초 동안 남지 않게 한다
        if proc is not None and proc.poll() is None:
            proc.kill()
            proc.wait()
    print("끝. 요약: python3 QA/benchmark/reaction.py report / 정리: … cleanup")
    return 0


def cmd_report():
    if not os.path.exists(CSV_PATH):
        print("기록이 없다.")
        return 1
    groups = {}
    with open(CSV_PATH, newline="", encoding="utf-8") as fp:
        for row in csv.DictReader(fp):
            key = (row["axis"], row["direction"])
            groups.setdefault(key, {"ok": [], "timeout": 0})
            if row["status"] == "ok":
                groups[key]["ok"].append(float(row["latency_s"]))
            else:
                groups[key]["timeout"] += 1
    print("| 축 | 방향 | n | 최소 | 중앙값 | 최대 | timeout | 코드상 예상 |")
    print("|---|---|---:|---:|---:|---:|---:|---|")
    for (axis, direction), g in sorted(groups.items()):
        v = sorted(g["ok"])
        if v:
            med = v[len(v) // 2] if len(v) % 2 else (v[len(v) // 2 - 1] + v[len(v) // 2]) / 2
            print(f"| {axis} | {direction} | {len(v)} | {v[0]:.2f} | {med:.2f} | {v[-1]:.2f} | "
                  f"{g['timeout']} | {EXPECTED.get(axis, '')} |")
        else:
            print(f"| {axis} | {direction} | 0 | - | - | - | {g['timeout']} | {EXPECTED.get(axis, '')} |")
    return 0


def cmd_cleanup():
    backing, _ = target_paths()
    folder = os.path.dirname(backing)
    if folder.endswith(".caafs_bench_reaction") and os.path.isdir(folder):
        shutil.rmtree(folder)
    for path in (STATE_PATH, PROC_BIN):
        if os.path.exists(path):
            os.remove(path)
    print("정리 완료(기록 CSV 는 남긴다).")
    return 0


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("check")
    s = sub.add_parser("setup")
    s.add_argument("axis", choices=AXES)
    s.add_argument("condition", help="그 축의 조건 값(정책 문자열 그대로, 예: aa:bb:… / device:usb:…)")
    t = sub.add_parser("trial")
    t.add_argument("label")
    t.add_argument("--timeout", type=float, default=180)
    pa = sub.add_parser("process-auto")
    pa.add_argument("count", type=int, nargs="?", default=20)
    sub.add_parser("report")
    sub.add_parser("cleanup")
    a = p.parse_args()

    if a.cmd == "check":
        ok = stack_ok()
        print("스택 OK" if ok else "")
        return 0 if ok else 1
    if a.cmd == "setup":
        return cmd_setup(a.axis, a.condition)
    if a.cmd == "trial":
        return cmd_trial(a.label, a.timeout)
    if a.cmd == "process-auto":
        return cmd_process_auto(a.count)
    if a.cmd == "report":
        return cmd_report()
    return cmd_cleanup()


if __name__ == "__main__":
    sys.exit(main())
