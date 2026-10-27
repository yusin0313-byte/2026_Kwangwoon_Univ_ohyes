#!/usr/bin/env python3
"""벤치마크 원자료(raw/*.csv) → 통계 요약(summary.md / summary.csv).

QA-LEVEL: L1
QA-WHAT:  중앙값·p95·p99 와 bootstrap 95% 신뢰구간, 모드 간 오버헤드 분해(FUSE 몫·정책 몫),
          확장성 회귀 기울기, 라운드 간 흔들림, 측정 오염 점검
QA-NEEDS: python3 3.10 이상(표준 라이브러리만)
QA-RUN:   python3 QA/benchmark/analyze.py <결과 폴더>
          python3 QA/benchmark/analyze.py --cpu <cpu_sampler stack 출력 CSV>

통계 원칙(TOS'08 지침)
- 표본은 status=ok 만 쓴다. warmup 은 빼고, error 는 "실패" 로 센다(0 이어야 정상).
- 신뢰구간은 percentile bootstrap(시드 고정 — 다시 돌려도 같은 값). p95 는 n≥100,
  p99 는 n≥1000 일 때만 구간을 낸다. 그보다 적으면 꼬리 표본이 몇 개 안 돼 구간이 무의미하다.
- 중앙값 구간 반폭이 중앙값의 5% 를 넘으면 ⚠ — 측정 오류나 잡음을 의심하고 원인을 찾는다.
- 이상치는 버리지 않는다.
"""

import argparse
import csv
import glob
import math
import os
import random
import statistics
import sys
from collections import defaultdict

SEED = 20261019
B_DEFAULT = 1000

# "한눈에 보기" 에 올릴 숫자를 절마다 모아 둔다. 키 → 값(아래 highlights() 가 문장으로 만든다)
KEY = {}
FAIL_TOTAL = [0]
MODES = ["plain", "nopol", "pol", "ro"]
MODE_KO = {"plain": "ext4 직접", "nopol": "FUSE·정책 없음", "pol": "FUSE·불일치 정책",
           "ro": "FUSE·일치 read_only"}
# 오버헤드 분해: (비교 대상, 기준, 의미)
CONTRASTS = [("nopol", "plain", "FUSE+데몬 기본 몫"), ("pol", "nopol", "정책 판정 몫"),
             ("ro", "nopol", "일치 정책 몫"), ("pol", "plain", "전체")]


# ------------------------------------------------------------------ 통계 도구
def pct(sorted_values, q):
    """선형 보간 백분위(numpy 기본과 같은 방식)."""
    n = len(sorted_values)
    if n == 0:
        return float("nan")
    idx = (n - 1) * q
    lo, hi = math.floor(idx), math.ceil(idx)
    return sorted_values[lo] + (sorted_values[hi] - sorted_values[lo]) * (idx - lo)


def bootstrap(values, b, rng):
    """(중앙값, p95, p99) 의 재표본 분포 세 개를 돌려준다."""
    n = len(values)
    meds, p95s, p99s = [], [], []
    for _ in range(b):
        s = sorted(rng.choices(values, k=n))
        meds.append(pct(s, 0.5)); p95s.append(pct(s, 0.95)); p99s.append(pct(s, 0.99))
    return meds, p95s, p99s


def ci(dist):
    s = sorted(dist)
    return pct(s, 0.025), pct(s, 0.975)


def describe(values, b, rng):
    s = sorted(values)
    n = len(s)
    out = {"n": n, "median": pct(s, .5), "p95": pct(s, .95), "p99": pct(s, .99),
           "mean": statistics.fmean(s), "min": s[0], "max": s[-1],
           "median_ci": None, "p95_ci": None, "p99_ci": None}
    if n >= 20:
        bb = b if n <= 5000 else max(200, b // 2)   # 큰 표본은 재표본 횟수를 줄여 시간을 아낀다
        meds, p95s, p99s = bootstrap(values, bb, rng)
        out["median_ci"] = ci(meds)
        if n >= 100:
            out["p95_ci"] = ci(p95s)
        if n >= 1000:
            out["p99_ci"] = ci(p99s)
    return out


def diff_ci(a, b_vals, b, rng):
    """중앙값 차이(a−b)와 비율((a−b)/b) 의 bootstrap 95% 구간."""
    diffs, ratios = [], []
    for _ in range(b):
        ma = statistics.median(rng.choices(a, k=len(a)))
        mb = statistics.median(rng.choices(b_vals, k=len(b_vals)))
        diffs.append(ma - mb)
        ratios.append((ma - mb) / mb * 100 if mb else float("nan"))
    return ci(diffs), ci(ratios)


def fmt_t(ns):
    if ns is None or (isinstance(ns, float) and math.isnan(ns)):
        return "—"
    a = abs(ns)
    if a < 1e6:
        return f"{ns / 1e3:.1f} µs"
    if a < 1e9:
        return f"{ns / 1e6:.2f} ms"
    return f"{ns / 1e9:.2f} s"


def fmt_ci(c):
    return "—" if c is None else f"{fmt_t(c[0])} ~ {fmt_t(c[1])}"


def wide_flag(d):
    c = d["median_ci"]
    if c is None or d["median"] == 0:
        return ""
    return " ⚠" if (c[1] - c[0]) / 2 > 0.05 * d["median"] else ""


# ------------------------------------------------------------------ 읽기
def read_csv(path):
    if not os.path.exists(path):
        return []
    with open(path, newline="", encoding="utf-8") as fp:
        return list(csv.DictReader(fp))


def group_samples(rows):
    """(kind, metric, level, mode) → {'ok': [...], 'fail': n, 'rounds': {r: [...]}}"""
    g = defaultdict(lambda: {"ok": [], "fail": 0, "rounds": defaultdict(list), "fail_detail": ""})
    for row in rows:
        key = (row["kind"], row["metric"], row.get("level", ""), row["mode"])
        st = row["status"]
        if st == "ok":
            v = int(row["duration_ns"])
            g[key]["ok"].append(v)
            g[key]["rounds"][row.get("round", "")].append(v)
        elif st != "warmup":
            g[key]["fail"] += 1
            g[key]["fail_detail"] = g[key]["fail_detail"] or row.get("detail", "")
    return g


# ------------------------------------------------------------------ 절별 보고
def section_latency(title, groups, b, rng, md, out_rows, contrast=True):
    if not groups:
        return
    md.append(f"## {title}\n")
    md.append("| 작업 | 수준 | 조건 | n | 실패 | 중앙값 [95% CI] | p95 [95% CI] | p99 [95% CI] | 최대 | 라운드 중앙값 최대/최소 |")
    md.append("|---|---|---|---:|---:|---|---|---|---:|---:|")
    stats = {}
    metrics = sorted({(k[0], k[1], k[2]) for k in groups}, key=lambda x: (x[1], _num(x[2])))
    for kind, metric, level in metrics:
        for mode in MODES + sorted({k[3] for k in groups} - set(MODES)):
            key = (kind, metric, level, mode)
            if key not in groups or not groups[key]["ok"]:
                if key in groups and groups[key]["fail"]:
                    md.append(f"| {metric} | {level} | {MODE_KO.get(mode, mode)} | 0 | {groups[key]['fail']} | — | — | — | — | — |")
                continue
            g = groups[key]
            d = describe(g["ok"], b, rng)
            stats[key] = (d, g["ok"])
            rmeds = [statistics.median(v) for v in g["rounds"].values() if v]
            drift = max(rmeds) / min(rmeds) if len(rmeds) > 1 and min(rmeds) > 0 else float("nan")
            drift_txt = "—" if math.isnan(drift) else f"{drift:.2f}" + (" ⚠" if drift > 1.2 else "")
            fail_txt = f"**{g['fail']}**" if g["fail"] else "0"
            FAIL_TOTAL[0] += g["fail"]
            md.append(f"| {metric} | {level} | {MODE_KO.get(mode, mode)} | {d['n']} | {fail_txt} | "
                      f"{fmt_t(d['median'])} [{fmt_ci(d['median_ci'])}]{wide_flag(d)} | "
                      f"{fmt_t(d['p95'])} [{fmt_ci(d['p95_ci'])}] | {fmt_t(d['p99'])} [{fmt_ci(d['p99_ci'])}] | "
                      f"{fmt_t(d['max'])} | {drift_txt} |")
            out_rows.append({"section": title, "kind": kind, "metric": metric, "level": level, "mode": mode,
                             "n": d["n"], "fail": g["fail"], "median_ns": d["median"],
                             "median_ci_lo": _c(d["median_ci"], 0), "median_ci_hi": _c(d["median_ci"], 1),
                             "p95_ns": d["p95"], "p95_ci_lo": _c(d["p95_ci"], 0), "p95_ci_hi": _c(d["p95_ci"], 1),
                             "p99_ns": d["p99"], "p99_ci_lo": _c(d["p99_ci"], 0), "p99_ci_hi": _c(d["p99_ci"], 1),
                             "mean_ns": d["mean"], "min_ns": d["min"], "max_ns": d["max"], "round_drift": drift})
    md.append("")
    if not contrast:
        return stats
    md.append(f"### {title} — 오버헤드 분해(중앙값 기준)\n")
    md.append("| 작업 | 수준 | 비교 | 의미 | 차이 [95% CI] | 비율 [95% CI] |")
    md.append("|---|---|---|---|---|---|")
    for kind, metric, level in metrics:
        for a, base, meaning in CONTRASTS:
            ka, kb = (kind, metric, level, a), (kind, metric, level, base)
            if ka in stats and kb in stats:
                va, vb = stats[ka][1], stats[kb][1]
                (dlo, dhi), (rlo, rhi) = diff_ci(va, vb, max(200, b // 2), rng)
                ma, mb = stats[ka][0]["median"], stats[kb][0]["median"]
                KEY[("contrast", kind, metric, a, base)] = (ma - mb, (ma - mb) / mb * 100, rlo, rhi)
                md.append(f"| {metric} | {level} | {a} − {base} | {meaning} | {fmt_t(ma - mb)} "
                          f"[{fmt_t(dlo)} ~ {fmt_t(dhi)}] | {(ma - mb) / mb * 100:+.1f}% [{rlo:+.1f}% ~ {rhi:+.1f}%] |")
    md.append("")
    return stats


def section_scale(groups, md):
    """깊이·줄 수 회귀 기울기. 깊이는 정책 없는 선을 빼야 '부모 정책 탐색' 몫이 남는다."""
    if not groups:
        return
    md.append("### 확장성 회귀 기울기(표본 전체 최소제곱)\n")
    md.append("| 축 | 작업 | 조건 | 기울기(단계당) | R² | 해석 |")
    md.append("|---|---|---|---:|---:|---|")
    slopes = {}
    for axis in ("depth", "lines"):
        for op in ("open", "stat"):
            metric = f"{axis}_{op}"
            for mode in ("plain", "nopol", "pol"):
                xs, ys = [], []
                for (kind, m, level, md_), g in groups.items():
                    if m == metric and md_ == mode:
                        xs += [float(level)] * len(g["ok"]); ys += g["ok"]
                if len(set(xs)) < 2:
                    continue
                slope, _ = statistics.linear_regression(xs, ys)
                r2 = statistics.correlation(xs, ys) ** 2
                slopes[(metric, mode)] = slope
                note = {"plain": "ext4 경로 탐색", "nopol": "FUSE LOOKUP 증가",
                        "pol": "FUSE + 부모 정책 탐색"}[mode] if axis == "depth" else "정책 줄 1개당"
                md.append(f"| {axis} | {op} | {MODE_KO[mode]} | {fmt_t(slope)} | {r2:.2f} | {note} |")
    for op in ("open", "stat"):
        a, b = slopes.get((f"depth_{op}", "pol")), slopes.get((f"depth_{op}", "nopol"))
        if a is not None and b is not None:
            md.append(f"| depth | {op} | pol − nopol | **{fmt_t(a - b)}** | | 깊이 1단당 정책 판정 몫 |")
            KEY[("depth_slope", op)] = (a - b, b)
    if ("lines_open", "pol") in slopes:
        KEY[("lines_slope",)] = slopes[("lines_open", "pol")]
    md.append("")


def section_eval(rows, md):
    if not rows:
        return
    md.append("## 판정 함수 단독(M4) — 호출당 ns, batch 중앙값\n")
    md.append("| 조건 종류 | 파싱(캐시 miss) | 판정(캐시 hit) | 판정 min~max | 마지막 판정 | 점검 |")
    md.append("|---|---:|---:|---|---|---|")
    g = defaultdict(lambda: defaultdict(list))
    last = {}
    for r in rows:
        if r["phase"] in ("parse", "eval") and r["ns_per_call"] not in ("", "0"):
            g[r["case"]][r["phase"]].append(float(r["ns_per_call"]))
        if r["phase"] == "eval":
            last[r["case"]] = (r["last_status"], r["last_action"])
        if r["last_status"] == "parse_error":
            last[r["case"]] = ("parse_error", "")
    for case in sorted(set(g) | set(last)):
        p, e = g[case]["parse"], g[case]["eval"]
        st, act = last.get(case, ("", ""))
        if not p or not e:
            md.append(f"| {case} | — | — | — | {st} | ⚠ 측정값 없음(파싱 실패?) |")
            continue
        bad = "CONTEXT_TIMEOUT" in act or st not in ("0",)
        KEY[("eval", case)] = (statistics.median(p), statistics.median(e), bad)
        md.append(f"| {case} | {statistics.median(p):.0f} ns | {statistics.median(e):.0f} ns | "
                  f"{min(e):.0f}~{max(e):.0f} | {st} {act} | {'⚠ 의도한 경로 아님' if bad else 'OK(ALLOW)'} |")
    md.append("")


def section_macro(rows, md):
    if not rows:
        return
    md.append("## 매크로(M5) — 작업 전체 시간(라운드별 1회, n=라운드 수)\n")
    md.append("| 작업 | 조건 | n | 실패 | 중앙값 | 최소~최대 | plain 대비 | 데몬 CPU(중앙값) | 데몬 문맥 전환(중앙값) |")
    md.append("|---|---|---:|---:|---:|---|---:|---:|---:|")
    g = defaultdict(list)
    fails = defaultdict(int)
    for r in rows:
        key = (r["metric"], r["mode"])
        if r["status"] == "ok":
            g[key].append(r)
        else:
            fails[key] += 1
            FAIL_TOTAL[0] += 1   # 매크로 실패도 "측정 유효성" 에 넣는다(빠뜨리면 실패해도 정상으로 보인다)
            KEY.setdefault(("macro_fail",), set()).add(f"{r['metric']}/{r['mode']}")
    metrics = sorted({k[0] for k in g} | {k[0] for k in fails})
    for metric in metrics:
        base = g.get((metric, "plain"))
        base_med = statistics.median(int(x["duration_ns"]) for x in base) if base else None
        for mode in ("plain", "nopol", "pol"):
            rs = g.get((metric, mode), [])
            if not rs:
                continue
            d = [int(x["duration_ns"]) for x in rs]
            med = statistics.median(d)
            rel = f"{(med - base_med) / base_med * 100:+.1f}%" if base_med and mode != "plain" else "—"
            if base_med and mode != "plain":
                KEY[("macro", metric, mode)] = (med, (med - base_med) / base_med * 100)
            cpu = statistics.median(float(x["daemon_cpu_s"]) for x in rs)
            sw = statistics.median(int(x["daemon_vol_ctxsw"]) + int(x["daemon_nonvol_ctxsw"]) for x in rs)
            md.append(f"| {metric} | {MODE_KO[mode]} | {len(d)} | {fails.get((metric, mode), 0)} | {fmt_t(med)} | "
                      f"{fmt_t(min(d))}~{fmt_t(max(d))} | {rel} | {cpu:.2f} s | {sw:.0f} |")
    md.append("\n`soffice_convert` 는 프로그램 기동 시간이 대부분이라 오버헤드(%)로 읽지 않는다.\n")


def section_pipeline(rows, b, rng, md):
    if not rows:
        return
    md.append("## 반응 파이프라인(M6) — 감지기 이벤트 → 공유 메모리 → 판정 뒤집힘\n")
    md.append("감지 주기(WiFi 15초 스캔 등)는 포함하지 않는다. 종단 시간 = 감지 지연 + 아래 total.\n")
    md.append("| 방향 | 구간 | n | 중앙값 [95% CI] | p95 [95% CI] | p99 [95% CI] | 최대 |")
    md.append("|---|---|---:|---|---|---|---:|")
    status = defaultdict(int)
    for direction in ("block", "unblock"):
        rs = [r for r in rows if r["direction"] == direction and r["status"] != "warmup"]
        for r in rs:
            status[(direction, r["status"])] += 1
        ok = [r for r in rs if r["status"] == "ok"]
        for col, label in (("send_to_shm_ns", "sendto → 공유 메모리"),
                           ("shm_to_access_ns", "공유 메모리 → 판정 뒤집힘"),
                           ("total_ns", "total")):
            vals = [int(r[col]) for r in ok]
            if not vals:
                continue
            d = describe(vals, b, rng)
            if col == "total_ns":
                KEY[("pipeline", direction)] = (d["median"], d["p99"], d["max"], d["n"])
            md.append(f"| {direction} | {label} | {d['n']} | {fmt_t(d['median'])} [{fmt_ci(d['median_ci'])}] | "
                      f"{fmt_t(d['p95'])} [{fmt_ci(d['p95_ci'])}] | {fmt_t(d['p99'])} [{fmt_ci(d['p99_ci'])}] | {fmt_t(d['max'])} |")
        if ok:
            md.append(f"| {direction} | 판정까지 open 횟수(중앙값) | {len(ok)} | "
                      f"{statistics.median(int(r['opens']) for r in ok):.0f} | | | |")
    md.append("")
    md.append("상태 집계: " + ", ".join(f"{d}/{s}={n}" for (d, s), n in sorted(status.items())) + "\n")


def section_cpu_file(path, md, title):
    rows = read_csv(path)
    if not rows:
        return
    g = defaultdict(list)
    sw = defaultdict(int)
    for r in rows:
        g[r["name"]].append(float(r["cpu_pct"]))
        sw[r["name"]] += int(r["vol_ctxsw"]) + int(r["nonvol_ctxsw"])
    md.append(f"## {title}\n")
    md.append("| 프로세스 | 표본(초) | CPU 평균 | CPU 최대 | 문맥 전환/초 |")
    md.append("|---|---:|---:|---:|---:|")
    for name, v in sorted(g.items()):
        md.append(f"| {name} | {len(v)} | {statistics.fmean(v):.2f}% | {max(v):.2f}% | {sw[name] / len(v):.1f} |")
    md.append("\nCPU % 는 코어 1개 기준(100% = 코어 하나를 다 씀). 1초 표본·클럭 틱 해상도라 1% 미만은 거칠다.\n")


# ------------------------------------------------------------------ 보조
def _num(x):
    try:
        return float(x)
    except (TypeError, ValueError):
        return -1.0


def _c(c, i):
    return "" if c is None else c[i]


CONTRAST_LABEL = [
    ("open_close", "파일 열기(open+close)"), ("stat", "속성 조회(stat)"),
    ("create_unlink", "파일 생성+삭제"), ("readdir", "폴더 목록(100항목)"),
    ("readdir_100", "폴더 목록(100항목)"), ("read_4k", "4KB 읽기"),
    ("small_create", "작은 파일 대량 생성(파일당)"), ("small_read", "작은 파일 대량 읽기(파일당)"),
]


def highlights():
    """절마다 모아 둔 KEY 로 '한눈에 보기' 문장을 만든다. 없는 항목은 건너뛴다."""
    out = []
    t, c = KEY.get(("sanity",), (None, None))
    if t is not None:
        ok = (t == 0 and c == 0 and FAIL_TOTAL[0] == 0)
        out.append(f"- **측정 유효성**: {'정상' if ok else '⚠ 확인 필요'} — "
                   f"CONTEXT_TIMEOUT {t}줄, POLICY_COPY {c}줄, 실패한 호출 {FAIL_TOTAL[0]}개 (전부 0 이어야 정상)")
    if ("macro_fail",) in KEY:
        out.append(f"- ⚠ **실패한 매크로 작업**: {', '.join(sorted(KEY[('macro_fail',)]))} — "
                   "결과 폴더의 `task_errors.log` 를 보세요")
    seen = set()
    for metric, label in CONTRAST_LABEL:
        for kind in ("c", "py"):          # 비율은 C 값이 정확하다 — 있으면 C 를 쓴다
            fuse = KEY.get(("contrast", kind, metric, "nopol", "plain"))
            pol = KEY.get(("contrast", kind, metric, "pol", "nopol"))
            if fuse and pol and label not in seen:
                seen.add(label)
                src = "C" if kind == "c" else "파이썬"
                out.append(f"- **{label}**: FUSE+데몬 기본 {fmt_t(fuse[0])}({fuse[1]:+.0f}%), "
                           f"정책 판정 몫 **{fmt_t(pol[0])}({pol[1]:+.1f}%, 95% CI {pol[2]:+.1f}~{pol[3]:+.1f}%)** — {src} 측정")
                break
    for op in ("open", "stat"):
        if ("depth_slope", op) in KEY:
            pol_only, fuse_only = KEY[("depth_slope", op)]
            out.append(f"- **폴더 깊이 1단당**({op}): 정책 판정 몫 {fmt_t(pol_only)}, FUSE 경로 탐색 몫 {fmt_t(fuse_only)}")
    if ("lines_slope",) in KEY:
        out.append(f"- **정책 줄 1개당**(open): {fmt_t(KEY[('lines_slope',)])}")
    evals = {k[1]: v for k, v in KEY.items() if k[0] == "eval"}
    if evals:
        worst = max(evals.items(), key=lambda kv: kv[1][1])
        out.append(f"- **판정 함수 단독**(캐시 hit): {min(v[1] for v in evals.values()):.0f}~{worst[1][1]:.0f} ns/줄 "
                   f"(가장 무거운 조건: {worst[0]}), 파싱(캐시 miss) 최대 {max(v[0] for v in evals.values()):.0f} ns"
                   + (" ⚠ 의도한 경로가 아닌 항목 있음" if any(v[2] for v in evals.values()) else ""))
    for direction, ko in (("block", "차단"), ("unblock", "해제")):
        if ("pipeline", direction) in KEY:
            med, p99, mx, n = KEY[("pipeline", direction)]
            out.append(f"- **문맥 변화 → {ko}**(감지 주기 제외, n={n}): 중앙값 {fmt_t(med)}, p99 {fmt_t(p99)}, 최대 {fmt_t(mx)}")
    for metric in ("tar_extract", "ls_lR", "read_all", "cp_r"):
        if ("macro", metric, "pol") in KEY:
            nop = KEY.get(("macro", metric, "nopol"))
            pol = KEY[("macro", metric, "pol")]
            out.append(f"- **{metric}** 전체 시간: FUSE·정책 없음 {nop[1]:+.0f}%, FUSE·정책 {pol[1]:+.0f}% (ext4 대비)"
                       if nop else f"- **{metric}**: FUSE·정책 {pol[1]:+.0f}% (ext4 대비)")
    return out


GUIDE = """### 읽는 순서

1. 위 **측정 유효성**이 정상인지 본다. 아니면 아래 수치를 쓰지 않는다.
2. **오버헤드 분해** 표에서 `pol − nopol`(정책 판정 몫)이 CAAFS 가 만든 비용이다. `nopol − plain` 은 FUSE 왕복에 정책이 없어도 데몬이 매 요청 하는 일(조상 xattr 조회·로그)을 더한 기본 비용이다.
3. 비율(%)은 **C 교차 측정** 표 값을 쓴다(파이썬은 호출마다 고정 비용이 붙어 비율이 작게 나온다).
4. ⚠ 가 붙은 행은 잡음이 크다 — 다시 재거나 원인을 본다.

### 결과 폴더

| 파일 | 내용 |
|---|---|
| `summary.md` | 이 문서 |
| `summary.csv` | 표 수치(기계용) |
| `raw/*.csv` | 원자료 — 호출 하나가 한 줄 |
| `parameters.txt` / `environment-before.txt` / `environment-after.txt` | 실행 조건·환경(부하 포함) |
| `fuse_daemon.log(.gz)` / `sanity.txt` | 데몬 로그·오염 점검 |
| `execution.log` | 실행 중 출력 |
"""


def sanity(out_dir, md):
    path = os.path.join(out_dir, "sanity.txt")
    if not os.path.exists(path):
        return
    vals = dict(line.strip().split("=", 1) for line in open(path) if "=" in line)
    t, c = int(vals.get("context_timeout_lines", 0)), int(vals.get("policy_copy_lines", 0))
    KEY[("sanity",)] = (t, c)
    if t or c:
        md.append(f"> ⚠ **측정 오염 가능** — 데몬 로그에 CONTEXT_TIMEOUT {t}줄, POLICY_COPY {c}줄. "
                  "통과 경로 대신 차단 경로를 쟀거나 생성 측정에 정책 복사가 섞였을 수 있다.\n")
    else:
        md.append("> 오염 점검: 데몬 로그에 CONTEXT_TIMEOUT 0줄, POLICY_COPY 0줄 — 정상.\n")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("out_dir", nargs="?")
    p.add_argument("--cpu", help="cpu_sampler.py stack 출력 CSV 만 요약")
    p.add_argument("--bootstrap", type=int, default=B_DEFAULT)
    a = p.parse_args()

    if a.cpu:
        md = []
        section_cpu_file(a.cpu, md, "유휴 상태 컴포넌트별 CPU")
        print("\n".join(md))
        return 0
    if not a.out_dir:
        p.error("결과 폴더를 주세요")

    rng = random.Random(SEED)
    raw = os.path.join(a.out_dir, "raw")
    head = [f"# 벤치마크 요약 — {os.path.basename(os.path.abspath(a.out_dir))}\n"]
    sanity(a.out_dir, head)
    md = ["## 실행 조건\n"]
    params = os.path.join(a.out_dir, "parameters.txt")
    if os.path.exists(params):
        md.append("```\n" + open(params, encoding="utf-8").read().strip() + "\n```\n")
    md.append("모든 시간은 CLOCK_MONOTONIC 차이. 중앙값 구간 반폭이 5% 를 넘으면 ⚠, "
              "라운드별 중앙값의 최대/최소가 1.2 를 넘으면 ⚠(시간에 따른 흔들림).\n")

    out_rows = []
    py = group_samples(read_csv(os.path.join(raw, "micro_py.csv")))
    c = group_samples(read_csv(os.path.join(raw, "micro_c.csv")))
    sc = group_samples(read_csv(os.path.join(raw, "scale.csv")))
    section_latency("시스템 콜 지연 — 파이썬(M1)", py, a.bootstrap, rng, md, out_rows)
    section_latency("시스템 콜 지연 — C 교차 측정(M2, 비율은 이 값으로 보고)", c, a.bootstrap, rng, md, out_rows)
    section_latency("정책 확장성(M3)", sc, a.bootstrap, rng, md, out_rows, contrast=False)
    section_scale(sc, md)
    section_eval(read_csv(os.path.join(raw, "eval.csv")), md)
    section_macro(read_csv(os.path.join(raw, "macro.csv")), md)
    section_pipeline(read_csv(os.path.join(raw, "pipeline.csv")), a.bootstrap, rng, md)
    section_cpu_file(os.path.join(raw, "cpu_daemon.csv"), md, "측정 중 데몬 CPU(M8)")

    # 맨 위: 한눈에 보기(핵심 숫자) → 오염 점검 → 읽는 순서·파일 안내 → 상세 표
    hl = highlights()
    top = head[:1] + ["## 한눈에 보기\n"] + (hl or ["- (요약할 항목이 없다 — 원자료를 확인)"]) + [""] \
        + head[1:] + [GUIDE]
    with open(os.path.join(a.out_dir, "summary.md"), "w", encoding="utf-8") as fp:
        fp.write("\n".join(top + md) + "\n")
    if out_rows:
        with open(os.path.join(a.out_dir, "summary.csv"), "w", newline="", encoding="utf-8") as fp:
            w = csv.DictWriter(fp, fieldnames=list(out_rows[0]), lineterminator="\n")
            w.writeheader()
            w.writerows(out_rows)
    # 터미널에도 핵심만 보여 준다 — 파일을 안 열어도 결과가 보이게.
    # 파일을 다 쓴 뒤에 출력한다(터미널 인코딩 문제로 print 가 실패해도 결과는 남는다).
    try:
        print("\n".join(["", "=== 한눈에 보기 ==="] + hl + ["", f"상세: {os.path.join(a.out_dir, 'summary.md')}"]))
    except UnicodeEncodeError:
        print(f"summary: {os.path.join(a.out_dir, 'summary.md')}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
