#!/usr/bin/env python3
# QA-LEVEL: L4
# QA-WHAT: 문맥 감지 비용 측정(A·B-1) 공용 — 대상 프로세스 찾기, /proc 스냅샷, 보고서 계산
# QA-NEEDS: 리눅스 /proc. 감지기·수집기·데몬이 떠 있어야 의미가 있다(s0 기준선은 예외)
# QA-RUN: 직접 부르지 않는다. idle_cpu.sh / syscost.sh 가 부른다
"""문맥 감지 비용 측정 공용 모듈.

  python3 sensing_lib.py pids [caafs|detector|system|all]   # "pid 이름" 한 줄씩
  python3 sensing_lib.py snap <out.json>                    # 대상 프로세스 CPU·문맥전환 스냅샷
  python3 sensing_lib.py idle-report <artifacts_dir>        # A 보고서
  python3 sensing_lib.py syscost-report <artifacts_dir>     # B-1 보고서

CPU 는 pidstat 대신 /proc/<pid>/stat 의 utime+stime 차이로 계산한다 — 출력 형식이 버전마다 다른
pidstat 에 기대지 않으려고. 자식 프로세스(wpa_cli·ip 같은 popen)의 몫은 cutime+cstime 으로 따로 본다
(부모가 wait 한 자식만 더해진다).
"""

import glob
import json
import os
import re
import sys
import time
from datetime import datetime

# ---------------------------------------------------------------------------
# 대상 프로세스 정의
#   (표시명, 묶음, 판별 함수)
#   묶음: caafs = 우리 컴포넌트, detector = 감지기(caafs 의 부분집합으로도 센다), system = 시스템 데몬
# ---------------------------------------------------------------------------


def _argv0_base(argv):
    """argv[0] 의 파일명. sudo 래퍼(argv0 = sudo)는 대상이 아니므로 그대로 sudo 가 나온다."""
    return os.path.basename(argv[0]) if argv else ""


def _is_python_script(argv, script):
    """python3 -u src/backend/api_server.py 같은 형태인지."""
    return bool(argv) and _argv0_base(argv).startswith("python") and \
        any(os.path.basename(a) == script for a in argv[1:])


# 감지기 주기(초) — B-1 에서 "주기당 비용" 을 낼 때 쓴다. 코드 상수의 사본이다
#   process_detector.c:260 sleep(1) / dev_detector.c 10초 재전송 / gateway_detector.c:237 30초
#   bt_detector_dbus.c:711 10초 타이머 / wifi_detector.c:41 WIFI_SCAN_INTERVAL_SEC 15
DETECTOR_PERIOD_SEC = {
    "process_detector": 1,
    "dev_detector": 10,
    "gateway_detector": 30,
    "bt_detector_dbus": 10,
    "wifi_detector": 15,
}

TARGETS = [
    ("context_aggregator", "caafs", lambda a, c: _argv0_base(a) == "context_aggregator"),
    ("caafs_daemon", "caafs", lambda a, c: _argv0_base(a) == "caafs_daemon"),
    ("process_detector", "detector", lambda a, c: _argv0_base(a) == "process_detector"),
    ("dev_detector", "detector", lambda a, c: _argv0_base(a) == "dev_detector"),
    ("gateway_detector", "detector", lambda a, c: _argv0_base(a) == "gateway_detector"),
    ("bt_detector_dbus", "detector", lambda a, c: _argv0_base(a) == "bt_detector_dbus"),
    ("wifi_detector", "detector", lambda a, c: _argv0_base(a) == "wifi_detector"),
    ("api_server.py", "caafs", lambda a, c: _is_python_script(a, "api_server.py")),
    ("external_app.py", "caafs", lambda a, c: _is_python_script(a, "external_app.py")),
    ("vite(frontend)", "caafs", lambda a, c: _argv0_base(a) == "node" and any("vite" in x for x in a)),
    ("soffice(UNO)", "caafs", lambda a, c: c == "soffice.bin"),
    # 시스템 데몬 — 감지기가 일을 시키는 쪽. S1 − S0 증가분이 "감지기가 시킨 일" 이다
    ("wpa_supplicant", "system", lambda a, c: c == "wpa_supplicant"),
    ("bluetoothd", "system", lambda a, c: c == "bluetoothd"),
    ("systemd-udevd", "system", lambda a, c: c == "systemd-udevd"),
    ("NetworkManager", "system", lambda a, c: c == "NetworkManager"),
    ("dbus-daemon", "system", lambda a, c: c == "dbus-daemon"),
]


def _read(path):
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError:
        return None


def _parse_stat(raw):
    """/proc/<pid>/stat → dict. comm 에 공백·괄호가 있을 수 있어 마지막 ')' 로 자른다."""
    text = raw.decode("utf-8", errors="replace")
    close = text.rfind(")")
    comm = text[text.find("(") + 1:close]
    rest = text[close + 2:].split()
    # rest[0] = state(3번 필드) → n번 필드는 rest[n-3]
    return {
        "comm": comm,
        "utime": int(rest[11]),     # 14
        "stime": int(rest[12]),     # 15
        "cutime": int(rest[13]),    # 16 — wait 한 자식 몫
        "cstime": int(rest[14]),    # 17
        "starttime": int(rest[19]),  # 22 — pid 재사용 판별용
    }


def _parse_status_csw(raw):
    """/proc/.../status 의 자발·비자발 문맥 전환 횟수."""
    v = nv = 0
    if raw:
        for line in raw.decode("utf-8", errors="replace").splitlines():
            if line.startswith("voluntary_ctxt_switches:"):
                v = int(line.split()[1])
            elif line.startswith("nonvoluntary_ctxt_switches:"):
                nv = int(line.split()[1])
    return v, nv


def find_targets(groups=("caafs", "detector", "system")):
    """대상 프로세스 목록 [(표시명, 묶음, pid, argv)]. 같은 이름이 여럿이면 전부 넣는다."""
    found = []
    for pid_dir in glob.glob("/proc/[0-9]*"):
        pid = int(os.path.basename(pid_dir))
        if pid == os.getpid():
            continue
        cmd = _read(pid_dir + "/cmdline")
        stat = _read(pid_dir + "/stat")
        if cmd is None or stat is None:
            continue
        argv = [x.decode("utf-8", errors="replace") for x in cmd.split(b"\0") if x]
        comm = _parse_stat(stat)["comm"]
        for name, group, match in TARGETS:
            if group in groups and match(argv, comm):
                found.append((name, group, pid, argv))
                break
    found.sort(key=lambda x: (x[1], x[0], x[2]))
    return found


def snapshot():
    """대상 프로세스·스레드의 CPU 틱과 문맥 전환, /proc/stat 전체 CPU 를 한 번에 찍는다."""
    procs = []
    for name, group, pid, argv in find_targets():
        stat_raw = _read(f"/proc/{pid}/stat")
        if stat_raw is None:
            continue                                   # 찾는 사이에 끝남
        st = _parse_stat(stat_raw)
        tasks = []
        for task_dir in sorted(glob.glob(f"/proc/{pid}/task/[0-9]*")):
            t_raw = _read(task_dir + "/stat")
            if t_raw is None:
                continue
            ts = _parse_stat(t_raw)
            v, nv = _parse_status_csw(_read(task_dir + "/status"))
            tasks.append({"tid": int(os.path.basename(task_dir)), "comm": ts["comm"],
                          "utime": ts["utime"], "stime": ts["stime"], "vcsw": v, "nvcsw": nv})
        procs.append({"name": name, "group": group, "pid": pid, "argv": argv,
                      "starttime": st["starttime"], "utime": st["utime"], "stime": st["stime"],
                      "cutime": st["cutime"], "cstime": st["cstime"], "tasks": tasks})
    cpu_line = (_read("/proc/stat") or b"").decode().splitlines()[0].split()
    return {
        "t_mono": time.monotonic(),
        "t_wall": time.time(),
        "clk_tck": os.sysconf("SC_CLK_TCK"),
        "ncpu": os.cpu_count(),
        "cpu_total": [int(x) for x in cpu_line[1:]],
        "procs": procs,
    }


# ---------------------------------------------------------------------------
# A 보고서
# ---------------------------------------------------------------------------


def _load(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def _meta(run_dir):
    meta = {}
    path = os.path.join(run_dir, "meta.txt")
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            for line in f:
                if "=" in line:
                    k, v = line.rstrip("\n").split("=", 1)
                    meta[k] = v
    return meta


def idle_rows(run_dir):
    """한 회차(before/after)를 프로세스별 행으로. 반환: (행 목록, 전체 CPU %, 구간 초)."""
    b = _load(os.path.join(run_dir, "before.json"))
    a = _load(os.path.join(run_dir, "after.json"))
    dt = a["t_mono"] - b["t_mono"]
    hz = b["clk_tck"]
    after = {(p["pid"], p["starttime"]): p for p in a["procs"]}
    rows = []
    for p in b["procs"]:
        q = after.get((p["pid"], p["starttime"]))
        if q is None:
            rows.append({"name": p["name"], "group": p["group"], "pid": p["pid"], "gone": True})
            continue
        cpu = (q["utime"] + q["stime"] - p["utime"] - p["stime"]) / hz
        child = (q["cutime"] + q["cstime"] - p["cutime"] - p["cstime"]) / hz
        bt = {t["tid"]: t for t in p["tasks"]}
        v = nv = 0
        threads = []
        for t in q["tasks"]:
            o = bt.get(t["tid"])
            if o is None:
                continue                               # 구간 중에 생긴 스레드는 뺀다
            dv, dnv = t["vcsw"] - o["vcsw"], t["nvcsw"] - o["nvcsw"]
            v += dv
            nv += dnv
            threads.append({"tid": t["tid"], "comm": t["comm"],
                            "main": t["tid"] == p["pid"],
                            "cpu_pct": (t["utime"] + t["stime"] - o["utime"] - o["stime"]) / hz / dt * 100,
                            "csw_s": (dv + dnv) / dt})
        rows.append({"name": p["name"], "group": p["group"], "pid": p["pid"], "gone": False,
                     "cpu_pct": cpu / dt * 100, "child_pct": child / dt * 100,
                     "vcsw_s": v / dt, "nvcsw_s": nv / dt, "threads": threads})
    # 새로 생긴 대상(구간 중 시작)은 표시만
    before_keys = {(p["pid"], p["starttime"]) for p in b["procs"]}
    for key, q in after.items():
        if key not in before_keys:
            rows.append({"name": q["name"], "group": q["group"], "pid": q["pid"], "gone": False,
                         "new": True})
    # user nice system idle iowait irq softirq steal 까지만 더한다 — guest 칸은 user 에 이미 들어 있다
    tb, ta = b["cpu_total"][:8], a["cpu_total"][:8]
    total = sum(ta) - sum(tb)
    idle = (ta[3] + ta[4]) - (tb[3] + tb[4])            # idle + iowait
    busy_pct = (total - idle) / total * 100 if total else 0.0
    return rows, busy_pct, dt


def _sum_by_name(rows, group):
    """같은 이름(dbus-daemon 여러 개 등)을 합친 CPU %."""
    out = {}
    for r in rows:
        if r["group"] == group and not r.get("gone") and not r.get("new"):
            out[r["name"]] = out.get(r["name"], 0.0) + r["cpu_pct"]
    return out


def idle_report(base):
    runs = sorted(d for d in glob.glob(os.path.join(base, "idle_*")) if os.path.isdir(d)
                  and os.path.exists(os.path.join(d, "after.json")))
    if not runs:
        print(f"회차가 없다: {base}/idle_*/after.json")
        return 1
    lines = [f"# A. 유휴 CPU·문맥 전환 보고 ({datetime.now():%Y-%m-%d %H:%M:%S})", "",
             "CPU % 는 **코어 1개 기준**(100% = 코어 하나를 꽉 씀). 자식 % 는 wait 한 자식 프로세스(popen 한 `wpa_cli`·`ip` 등) 몫.", ""]
    latest = {}
    for run in runs:
        meta = _meta(run)
        state = meta.get("state", "?")
        rows, busy, dt = idle_rows(run)
        latest[state] = rows
        lines += [f"## {os.path.basename(run)} — 상태 {state}, {dt:.0f}초, 전체 CPU 사용 {busy:.2f}% (코어 {meta.get('ncpu', '?')}개 평균)", ""]
        if meta.get("daemon_cmdline"):
            lines += [f"- 데몬: `{meta['daemon_cmdline']}`", ""]
        lines += ["| 프로세스 | 묶음 | pid | CPU % | 자식 % | 자발 전환/s | 비자발 전환/s |", "|---|---|---|---|---|---|---|"]
        for r in rows:
            if r.get("gone"):
                lines.append(f"| {r['name']} | {r['group']} | {r['pid']} | (구간 중 끝남) | | | |")
            elif r.get("new"):
                lines.append(f"| {r['name']} | {r['group']} | {r['pid']} | (구간 중 시작 — 제외) | | | |")
            else:
                lines.append(f"| {r['name']} | {r['group']} | {r['pid']} | {r['cpu_pct']:.3f} | {r['child_pct']:.3f} | {r['vcsw_s']:.1f} | {r['nvcsw_s']:.1f} |")
        lines.append("")
        for r in rows:
            if r["name"] == "caafs_daemon" and not r.get("gone") and not r.get("new"):
                lines += ["데몬 스레드별(메인 = FUSE 요청 루프, 그 밖 = `ctx_watch` 등):", "",
                          "| tid | 이름 | 메인 | CPU % | 전환/s |", "|---|---|---|---|---|"]
                for t in r["threads"]:
                    lines.append(f"| {t['tid']} | {t['comm']} | {'예' if t['main'] else ''} | {t['cpu_pct']:.3f} | {t['csw_s']:.1f} |")
                lines.append("")
        det = sum(r["cpu_pct"] + r["child_pct"] for r in rows
                  if r["group"] == "detector" and not r.get("gone") and not r.get("new"))
        cafs = sum(r["cpu_pct"] + r["child_pct"] for r in rows
                   if r["group"] in ("caafs", "detector") and not r.get("gone") and not r.get("new"))
        if cafs:
            lines += [f"- 감지기 5종 합계(자식 포함): **{det:.3f}%**, CAAFS 전체 합계: **{cafs:.3f}%**", ""]
    if "s0" in latest and ("s1" in latest or "s2" in latest):
        lines += ["## 감지기가 시스템 데몬에 시킨 일 (최신 회차끼리, 상태 − s0)", "",
                  "| 시스템 데몬 | s0 CPU % | s1 − s0 | s2 − s0 |", "|---|---|---|---|"]
        s0 = _sum_by_name(latest["s0"], "system")
        s1 = _sum_by_name(latest.get("s1", []), "system")
        s2 = _sum_by_name(latest.get("s2", []), "system")
        for name in sorted(set(s0) | set(s1) | set(s2)):
            d1 = f"{s1.get(name, 0) - s0.get(name, 0):+.3f}" if "s1" in latest else "-"
            d2 = f"{s2.get(name, 0) - s0.get(name, 0):+.3f}" if "s2" in latest else "-"
            lines.append(f"| {name} | {s0.get(name, 0):.3f} | {d1} | {d2} |")
        lines += ["", "증가분에는 감지기 말고 api_server·Nautilus 등 다른 원인도 섞일 수 있다 — 같은 조건에서 여러 번 재서 흔들림을 본다.", ""]
    out = os.path.join(base, f"idle_report_{datetime.now():%m%d_%H%M%S}.md")
    with open(out, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    print(f"\n보고서: {out}")
    return 0


# ---------------------------------------------------------------------------
# B-1 보고서 (perf stat · strace -c 결과 해석)
# ---------------------------------------------------------------------------


def _perf_values(path):
    """perf stat -o 파일에서 task-clock(ms)·context-switches·page-faults."""
    out = {}
    if not os.path.exists(path):
        return out
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = re.match(r"\s*([\d.,]+)\s+(?:msec\s+)?(task-clock|context-switches|cpu-migrations|page-faults)", line)
            if m:
                out[m.group(2)] = float(m.group(1).replace(",", ""))
    return out


def _strace_values(path):
    """strace -c 표에서 (총 호출 수, 상위 5개 [(이름, 호출 수)])."""
    rows, total = [], 0
    if not os.path.exists(path):
        return total, rows
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            parts = line.split()
            # % time / seconds / usecs/call / calls / [errors] / syscall
            if len(parts) >= 5 and re.match(r"^[\d.]+$", parts[0]) and parts[3].isdigit():
                name = parts[-1]
                if name == "total":
                    total = int(parts[3])
                else:
                    rows.append((name, int(parts[3])))
    rows.sort(key=lambda x: -x[1])
    return total, rows[:5]


def syscost_report(base):
    runs = sorted(d for d in glob.glob(os.path.join(base, "syscost_*")) if os.path.isdir(d))
    if not runs:
        print(f"회차가 없다: {base}/syscost_*")
        return 1
    run = runs[-1]
    meta = _meta(run)
    dur = float(meta.get("duration", "0") or 0)
    lines = [f"# B-1. 감지 한 주기 비용 ({os.path.basename(run)})", "",
             f"- 측정 시간: 감지기마다 perf {dur:.0f}초 + strace {dur:.0f}초 (따로 돌림)",
             "- 주기 수 = 측정 시간 ÷ 코드상 주기. 이벤트로 도는 몫(dev 의 udev, bt 의 D-Bus 시그널)도 평균에 섞인다",
             "- perf 는 측정 시작 뒤 새로 만든 자식 프로세스(popen)를 안 센다 — 자식 몫은 A 보고서의 '자식 %' 를 본다",
             "- strace 는 `-f` 라 자식 프로세스의 시스템 콜까지 센다", "",
             "| 감지기 | 주기(초) | 주기 수 | CPU ms/주기 | 문맥 전환/주기 | 시스템 콜/주기 | 상위 시스템 콜(호출 수) |",
             "|---|---|---|---|---|---|---|"]
    for name, period in DETECTOR_PERIOD_SEC.items():
        perf = _perf_values(os.path.join(run, f"perf_{name}.txt"))
        total, top = _strace_values(os.path.join(run, f"strace_{name}.txt"))
        if not perf and not total:
            lines.append(f"| {name} | {period} | - | (결과 없음 — 안 떠 있었거나 권한 부족) | | | |")
            continue
        cycles = dur / period if period else 0
        cpu = perf.get("task-clock")
        csw = perf.get("context-switches")
        lines.append("| {} | {} | {:.0f} | {} | {} | {} | {} |".format(
            name, period, cycles,
            f"{cpu / cycles:.3f}" if cpu is not None and cycles else "-",
            f"{csw / cycles:.1f}" if csw is not None and cycles else "-",
            f"{total / cycles:.1f}" if total and cycles else "-",
            ", ".join(f"{n}({c})" for n, c in top) or "-"))
    lines.append("")
    out = os.path.join(run, "summary.md")
    with open(out, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    print(f"\n보고서: {out}")
    return 0


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    cmd = argv[1]
    if cmd == "pids":
        which = argv[2] if len(argv) > 2 else "all"
        groups = ("caafs", "detector", "system") if which == "all" else (which,)
        for name, group, pid, _ in find_targets(groups):
            print(pid, name)
        return 0
    if cmd == "snap":
        with open(argv[2], "w", encoding="utf-8") as f:
            json.dump(snapshot(), f, ensure_ascii=False)
        return 0
    if cmd == "idle-report":
        return idle_report(argv[2])
    if cmd == "syscost-report":
        return syscost_report(argv[2])
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
