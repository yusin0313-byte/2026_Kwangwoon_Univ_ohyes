#!/usr/bin/env python3
"""프로세스 CPU 시간·문맥 전환 수를 /proc 에서 읽는다(sysstat 없이).

QA-LEVEL: L2
QA-WHAT:  데몬·감지기 등의 CPU 사용률(%)과 자발/비자발 문맥 전환 수
QA-NEEDS: Linux /proc
QA-RUN:   python3 QA/benchmark/cpu_sampler.py snapshot <pid>
          python3 QA/benchmark/cpu_sampler.py watch --pid <pid> --csv out.csv [--interval 1]
          python3 QA/benchmark/cpu_sampler.py stack --seconds 600 --csv out.csv
                (전체 스택이 떠 있을 때 — 유휴 상태 컴포넌트별 CPU)

왜 따로 재나: FAST'17 은 처리량과 별도로 "FUSE 가 CPU 를 31% 더 쓴다" 를 보고했다.
같은 처리량이라도 CPU 를 더 쓰면 배터리·다른 작업에 영향이 있다.
/proc/<pid>/stat 의 utime·stime 은 클럭 틱 단위(보통 1/100초)라 1초 간격 표본이면
1% 해상도다. 그보다 짧은 구간은 누적값 차이로 본다.
"""

import argparse
import csv
import os
import re
import signal
import sys
import time

TICK = os.sysconf("SC_CLK_TCK") if hasattr(os, "sysconf") else 100

# 유휴 측정 대상 — 이름은 /proc/<pid>/cmdline 에서 찾는다
STACK = {
    "context_aggregator": r"(^|/)context_aggregator(\s|$)",
    "caafs_daemon": r"(^|/)caafs_daemon(\s|$)",
    "wifi_detector": r"(^|/)wifi_detector(\s|$)",
    "bt_detector_dbus": r"(^|/)bt_detector_dbus(\s|$)",
    "gateway_detector": r"(^|/)gateway_detector(\s|$)",
    "dev_detector": r"(^|/)dev_detector(\s|$)",
    "process_detector": r"(^|/)process_detector(\s|$)",
    "api_server": r"api_server\.py",
    "external_app": r"external_app\.py",
    "soffice": r"soffice\.bin",
}


def snapshot(pid):
    """(cpu_초, 자발 전환, 비자발 전환). 프로세스가 없으면 None."""
    try:
        with open(f"/proc/{pid}/stat") as fp:
            # comm 에 공백·괄호가 있을 수 있어 마지막 ')' 뒤부터 자른다
            fields = fp.read().rsplit(")", 1)[1].split()
        utime, stime = int(fields[11]), int(fields[12])
        vol = nonvol = 0
        with open(f"/proc/{pid}/status") as fp:
            for line in fp:
                if line.startswith("voluntary_ctxt_switches"):
                    vol = int(line.split()[1])
                elif line.startswith("nonvoluntary_ctxt_switches"):
                    nonvol = int(line.split()[1])
        return (utime + stime) / TICK, vol, nonvol
    except (FileNotFoundError, ProcessLookupError, IndexError):
        return None


def find_stack():
    found = {}
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            with open(f"/proc/{entry}/cmdline", "rb") as fp:
                cmd = fp.read().replace(b"\0", b" ").decode(errors="replace").strip()
        except OSError:
            continue
        for name, pattern in STACK.items():
            # sudo·script 같은 래퍼가 아니라 실제 프로세스만 고른다
            if re.search(pattern, cmd) and not cmd.startswith(("sudo ", "script ", "bash ", "/bin/sh ")):
                found.setdefault(name, []).append(int(entry))
    return found


def watch(pids, csv_path, interval, seconds=None):
    """pids: {이름: [pid…]} 를 interval 마다 표본으로 남긴다."""
    stop = {"flag": False}
    signal.signal(signal.SIGTERM, lambda *_: stop.update(flag=True))
    prev = {(n, p): snapshot(p) for n, ps in pids.items() for p in ps}
    t_prev = time.monotonic()
    t_end = t_prev + seconds if seconds else None
    with open(csv_path, "w", newline="", encoding="utf-8") as fp:
        w = csv.writer(fp, lineterminator="\n")
        w.writerow(["monotonic_s", "name", "pid", "cpu_pct", "vol_ctxsw", "nonvol_ctxsw"])
        while not stop["flag"] and (t_end is None or time.monotonic() < t_end):
            time.sleep(interval)
            now = time.monotonic()
            for key, old in prev.items():
                cur = snapshot(key[1])
                if old is None or cur is None:
                    continue
                dt = now - t_prev
                w.writerow([f"{now:.3f}", key[0], key[1],
                            f"{(cur[0] - old[0]) / dt * 100:.2f}",
                            cur[1] - old[1], cur[2] - old[2]])
                prev[key] = cur
            fp.flush()
            t_prev = now


def main():
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("snapshot")
    s.add_argument("pid", type=int)
    w = sub.add_parser("watch")
    w.add_argument("--pid", type=int, required=True)
    w.add_argument("--name", default="caafs_daemon")
    w.add_argument("--csv", required=True)
    w.add_argument("--interval", type=float, default=1.0)
    st = sub.add_parser("stack")
    st.add_argument("--seconds", type=int, default=600)
    st.add_argument("--csv", required=True)
    st.add_argument("--interval", type=float, default=1.0)
    a = p.parse_args()

    if a.cmd == "snapshot":
        snap = snapshot(a.pid)
        if snap is None:
            sys.exit(1)
        print(f"{snap[0]:.2f} {snap[1]} {snap[2]}")   # cpu_초 자발 비자발
    elif a.cmd == "watch":
        watch({a.name: [a.pid]}, a.csv, a.interval)
    elif a.cmd == "stack":
        found = find_stack()
        if not found:
            sys.exit("CAAFS 프로세스를 찾지 못했다. ./test.sh run 으로 스택을 띄운 뒤 다시 실행하세요.")
        for name, pids in sorted(found.items()):
            print(f"{name}: {pids}")
        missing = sorted(set(STACK) - set(found))
        if missing:
            print("없음:", ", ".join(missing))
        watch(found, a.csv, a.interval, a.seconds)
        print(f"완료: {a.csv}  (요약: python3 QA/benchmark/analyze.py --cpu {a.csv})")


if __name__ == "__main__":
    main()
