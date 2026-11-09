#!/usr/bin/env python3
"""purefuse.sh 결과 → summary.md / summary.csv (ext4 / 순수 FUSE / CAAFS 정책 없음 / CAAFS 정책 있음).

QA-LEVEL: L1
QA-WHAT:  analyze.py 의 통계 함수(중앙값·bootstrap 95% CI·차이 구간)를 그대로 쓰고,
          조건과 비교 쌍만 바꿔 "순수 FUSE 몫" · "CAAFS 데몬 기본 몫" · "정책 판정 몫" 으로 나눈다.
          pol 이 없는 옛 결과 폴더(3조건)도 그대로 분석된다
QA-NEEDS: python3 3.10 이상(표준 라이브러리만), 같은 폴더의 analyze.py
QA-RUN:   python3 QA/benchmark/analyze_pure.py <purefuse 결과 폴더>

analyze.py 를 고치지 않으려고 모듈 전역(MODES·MODE_KO·CONTRASTS)을 이 실행 안에서만 바꾼다.
analyze.section_latency 는 호출 시점의 전역을 읽으므로 그대로 동작한다.
"""

import argparse
import csv
import os
import random
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import analyze as A  # noqa: E402

A.MODES = ["plain", "pure", "nopol", "pol"]
A.MODE_KO = {"plain": "ext4 직접", "pure": "순수 FUSE(passthrough)", "nopol": "CAAFS·정책 없음",
             "pol": "CAAFS·정책 있음(불일치)"}
A.CONTRASTS = [("pure", "plain", "순수 FUSE 몫"),
               ("nopol", "pure", "CAAFS 데몬 기본 몫"),
               ("pol", "nopol", "정책 판정 몫"),
               ("nopol", "plain", "FUSE+데몬 기본 몫(합)"),
               ("pol", "plain", "전체(ext4 대비)")]

LABELS = [("open_close", "파일 열기(open+close)"), ("stat", "속성 조회(stat)"),
          ("create_unlink", "파일 생성+삭제"), ("readdir", "폴더 목록(100항목)"),
          ("readdir_100", "폴더 목록(100항목)"), ("read_4k", "4KB 읽기"),
          ("small_create", "작은 파일 대량 생성(파일당)"), ("small_read", "작은 파일 대량 읽기(파일당)"),
          ("seq_read_big", "대용량 순차 읽기"), ("seq_write_big_fsync", "대용량 순차 쓰기")]

SLOPES = {}


def section_depth(groups, md):
    """깊이 1·5·10·20 회귀 기울기를 조건별로 — 단마다 늘어나는 시간."""
    if not groups:
        return
    md.append("### 폴더 깊이 회귀 기울기(표본 전체 최소제곱)\n")
    md.append("| 작업 | 조건 | 기울기(단당) | R² |")
    md.append("|---|---|---:|---:|")
    for op in ("open", "stat"):
        for mode in A.MODES:
            xs, ys = [], []
            for (kind, m, level, md_), g in groups.items():
                if m == f"depth_{op}" and md_ == mode:
                    xs += [float(level)] * len(g["ok"])
                    ys += g["ok"]
            if len(set(xs)) < 2:
                continue
            slope, _ = statistics.linear_regression(xs, ys)
            SLOPES[(op, mode)] = slope
            md.append(f"| {op} | {A.MODE_KO[mode]} | {A.fmt_t(slope)} | {statistics.correlation(xs, ys) ** 2:.2f} |")
        if (op, "pure") in SLOPES and (op, "nopol") in SLOPES:
            md.append(f"| {op} | CAAFS − 순수 FUSE | **{A.fmt_t(SLOPES[(op, 'nopol')] - SLOPES[(op, 'pure')])}** | |")
        if (op, "pol") in SLOPES and (op, "nopol") in SLOPES:
            md.append(f"| {op} | 정책 − CAAFS 정책 없음 | **{A.fmt_t(SLOPES[(op, 'pol')] - SLOPES[(op, 'nopol')])}** | |")
    md.append("")


def highlights():
    out = []
    t, c = A.KEY.get(("sanity",), (None, None))
    if t is not None:
        ok = (t == 0 and c == 0 and A.FAIL_TOTAL[0] == 0)
        out.append(f"- **측정 유효성**: {'정상' if ok else '⚠ 확인 필요'} — "
                   f"CONTEXT_TIMEOUT {t}줄, POLICY_COPY {c}줄, 실패한 호출 {A.FAIL_TOTAL[0]}개 (전부 0 이어야 정상)")
    seen = set()
    for metric, label in LABELS:
        for kind in ("c", "py"):           # 비율은 C 값이 정확하다 — 있으면 C
            fuse = A.KEY.get(("contrast", kind, metric, "pure", "plain"))
            daemon = A.KEY.get(("contrast", kind, metric, "nopol", "pure"))
            total = A.KEY.get(("contrast", kind, metric, "nopol", "plain"))
            if fuse and daemon and total and label not in seen:
                seen.add(label)
                share = daemon[0] / total[0] * 100 if total[0] else float("nan")
                src = "C" if kind == "c" else "파이썬"
                line = (f"- **{label}**: 순수 FUSE 몫 {A.fmt_t(fuse[0])}(ext4 대비 ×{1 + fuse[1] / 100:.1f}), "
                        f"CAAFS 데몬 기본 몫 **{A.fmt_t(daemon[0])}(순수 FUSE 대비 {daemon[1]:+.0f}%, "
                        f"95% CI {daemon[2]:+.0f}~{daemon[3]:+.0f}%)** → 기본 비용 중 데몬 몫 **{share:.0f}%**")
                # pol 이 있으면 정책 판정 몫과 전체(pol − plain) 중 층별 비중을 덧붙인다
                pol = A.KEY.get(("contrast", kind, metric, "pol", "nopol"))
                whole = A.KEY.get(("contrast", kind, metric, "pol", "plain"))
                if pol and whole and whole[0]:
                    line += (f", 정책 판정 몫 **{A.fmt_t(pol[0])}({pol[1]:+.1f}%, 95% CI {pol[2]:+.1f}~{pol[3]:+.1f}%)**"
                             f" / 전체 중 FUSE {fuse[0] / whole[0] * 100:.0f}% · 데몬 {daemon[0] / whole[0] * 100:.0f}%"
                             f" · 정책 {pol[0] / whole[0] * 100:.0f}%")
                out.append(line + f" — {src} 측정")
                break
    for op in ("open", "stat"):
        if (op, "pure") in SLOPES and (op, "nopol") in SLOPES:
            pol_txt = f", CAAFS·정책 {A.fmt_t(SLOPES[(op, 'pol')])}" if (op, "pol") in SLOPES else ""
            out.append(f"- **폴더 깊이 1단당**({op}): ext4 {A.fmt_t(SLOPES.get((op, 'plain')))}, "
                       f"순수 FUSE {A.fmt_t(SLOPES[(op, 'pure')])}, CAAFS {A.fmt_t(SLOPES[(op, 'nopol')])}{pol_txt}")
    return out


GUIDE = """### 읽는 순서

1. 위 **측정 유효성**이 정상인지 본다. 아니면 아래 수치를 쓰지 않는다.
2. **오버헤드 분해** 표에서 `pure − plain` 이 FUSE 구조 자체의 비용, `nopol − pure` 가 CAAFS 데몬이
   정책이 없어도 요청마다 하는 일(조상 정책 xattr 조회·로그 기록·문맥 처리)의 비용이다.
3. "기본 비용 중 데몬 몫" = (nopol − pure) / (nopol − plain). 100% 에 가까우면 느린 원인이 CAAFS 데몬이다.
   `pol − nopol` 은 정책 판정 몫(조건이 안 맞는 deny 정책 — 판정은 하되 통과)이고, "전체 중" 비중은 pol − plain 기준이다.
4. 비율(%)은 **C 교차 측정** 값을 쓴다(파이썬은 호출마다 고정 비용이 붙어 비율이 작게 나온다).
"""


def main():
    p = argparse.ArgumentParser()
    p.add_argument("out_dir")
    p.add_argument("--bootstrap", type=int, default=A.B_DEFAULT)
    a = p.parse_args()

    rng = random.Random(A.SEED)
    raw = os.path.join(a.out_dir, "raw")
    head = [f"# 순수 FUSE 기준선 요약 — {os.path.basename(os.path.abspath(a.out_dir))}\n"]
    A.sanity(a.out_dir, head)
    md = ["## 실행 조건\n"]
    params = os.path.join(a.out_dir, "parameters.txt")
    if os.path.exists(params):
        md.append("```\n" + open(params, encoding="utf-8").read().strip() + "\n```\n")
    md.append("모든 시간은 CLOCK_MONOTONIC 차이. 중앙값 구간 반폭이 5% 를 넘으면 ⚠, "
              "라운드별 중앙값의 최대/최소가 1.2 를 넘으면 ⚠.\n")

    out_rows = []
    py = A.group_samples(A.read_csv(os.path.join(raw, "micro_py.csv")))
    c = A.group_samples(A.read_csv(os.path.join(raw, "micro_c.csv")))
    sc = A.group_samples(A.read_csv(os.path.join(raw, "scale.csv")))
    A.section_latency("시스템 콜 지연 — 파이썬", py, a.bootstrap, rng, md, out_rows)
    A.section_latency("시스템 콜 지연 — C 교차 측정(비율은 이 값으로 보고)", c, a.bootstrap, rng, md, out_rows)
    A.section_latency("폴더 깊이", sc, a.bootstrap, rng, md, out_rows)
    section_depth(sc, md)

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
    try:
        print("\n".join(["", "=== 한눈에 보기 ==="] + hl + ["", f"상세: {os.path.join(a.out_dir, 'summary.md')}"]))
    except UnicodeEncodeError:
        print(f"summary: {os.path.join(a.out_dir, 'summary.md')}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
