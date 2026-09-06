#!/usr/bin/env python3
"""
CAAFS 정책 집행 지연 원시값에서 꼬리 표본을 분리하는 독립 실행 도구.

QA-LEVEL: L0
QA-WHAT: context_to_block.csv의 공유 메모리 갱신 완료→최초 EACCES 지연을 재분석한다.
QA-NEEDS: Python 3 표준 라이브러리와 성능 평가 결과 폴더 또는 CSV 하나.
QA-RUN: python3 QA/performance/analyze_tail_latency.py <결과_폴더|context_to_block.csv>

입력 CSV는 절대 수정하지 않는다. 기본 출력은 입력 결과 묶음의 최상위 폴더에
tail_latency_summary.md와 tail_latency_outliers.csv로 쓴다.
"""

from __future__ import annotations

import argparse
import csv
import math
import re
import statistics
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable


# 현재 run_performance_eval.sh가 기록하는 CSV에서 성공 표본 분석에 반드시 필요한 열이다.
REQUIRED_COLUMNS = {
    "iteration",
    "shm_write_end_monotonic_ns",
    "access_denied_monotonic_ns",
    "delay_ns",
    "status",
}


@dataclass(frozen=True)
class Sample:
    """원본 행과 정수로 검증된 지연값을 함께 보존한다."""

    row: dict[str, str]
    delay_ns: int


class InputError(ValueError):
    """사용자가 해결할 수 있는 입력·CSV 형식 오류를 구분한다."""


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="CAAFS context_to_block.csv의 10 ms/p95/p99 꼬리 표본을 분리합니다."
    )
    parser.add_argument(
        "input",
        type=Path,
        help="성능 실행 결과 폴더 또는 raw/context_to_block.csv 경로",
    )
    parser.add_argument(
        "--output-dir",
        type=Path,
        help="Markdown/CSV 산출물을 쓸 폴더 (기본: 성능 결과 폴더)",
    )
    parser.add_argument(
        "--overwrite",
        action="store_true",
        help="동일한 이름의 기존 분석 산출물을 덮어쓴다.",
    )
    parser.add_argument(
        "--no-output-files",
        action="store_true",
        help="파일을 쓰지 않고 Markdown 요약만 표준 출력으로 보낸다.",
    )
    return parser.parse_args()


def locate_csv(input_path: Path) -> Path:
    """결과 묶음과 직접 CSV 입력을 구분하고, 모호한 재귀 검색은 거부한다."""
    if not input_path.exists():
        raise InputError(f"입력 경로가 없습니다: {input_path}")
    if input_path.is_file():
        return input_path
    if not input_path.is_dir():
        raise InputError(f"입력은 파일 또는 디렉터리여야 합니다: {input_path}")

    direct = input_path / "context_to_block.csv"
    raw = input_path / "raw" / "context_to_block.csv"
    candidates = [path for path in (raw, direct) if path.is_file()]
    if not candidates:
        matches = sorted(input_path.rglob("context_to_block.csv"))
        if len(matches) == 1:
            return matches[0]
        if len(matches) > 1:
            listed = "\n  ".join(str(path) for path in matches)
            raise InputError(
                "결과 폴더 아래에 context_to_block.csv가 여러 개입니다. "
                "분석할 CSV를 직접 지정하세요:\n  " + listed
            )
        raise InputError(
            "context_to_block.csv를 찾지 못했습니다. "
            "성능 결과 폴더 또는 해당 CSV 파일을 입력하세요."
        )
    return candidates[0]


def percentile(values: list[int], fraction: float) -> float:
    """기존 성능 평가기와 같은 선형 보간 분위수 정의를 사용한다."""
    ordered = sorted(values)
    if not ordered:
        raise InputError("성공한 지연 표본이 없어 분위수를 계산할 수 없습니다.")
    if len(ordered) == 1:
        return float(ordered[0])
    index = (len(ordered) - 1) * fraction
    low, high = math.floor(index), math.ceil(index)
    return ordered[low] + (ordered[high] - ordered[low]) * (index - low)


def read_samples(csv_path: Path) -> tuple[list[Sample], int, list[str]]:
    """status=ok 행만 분석하되, 제외된 행 수와 형식 오류를 호출자에게 돌려준다."""
    try:
        with csv_path.open(newline="", encoding="utf-8-sig") as source:
            reader = csv.DictReader(source)
            if reader.fieldnames is None:
                raise InputError(f"CSV 헤더가 없습니다: {csv_path}")
            missing = sorted(REQUIRED_COLUMNS - set(reader.fieldnames))
            if missing:
                raise InputError(
                    "필수 CSV 열이 없습니다: " + ", ".join(missing)
                    + ". 현재 공식 실행기의 context_to_block.csv를 사용하세요."
                )

            samples: list[Sample] = []
            skipped = 0
            errors: list[str] = []
            for line_number, row in enumerate(reader, start=2):
                if row.get("status") != "ok":
                    skipped += 1
                    continue
                try:
                    delay_ns = int(row["delay_ns"])
                    write_end = int(row["shm_write_end_monotonic_ns"])
                    denied_at = int(row["access_denied_monotonic_ns"])
                except (TypeError, ValueError) as exc:
                    errors.append(f"{line_number}행: 숫자 timestamp/delay 파싱 실패 ({exc})")
                    continue
                if delay_ns < 0 or write_end < 0 or denied_at < 0:
                    errors.append(f"{line_number}행: 음수 timestamp 또는 delay_ns")
                    continue
                samples.append(Sample(row=row, delay_ns=delay_ns))
    except OSError as exc:
        raise InputError(f"CSV를 읽을 수 없습니다: {csv_path} ({exc})") from exc

    if errors:
        preview = "\n  ".join(errors[:5])
        suffix = "\n  ..." if len(errors) > 5 else ""
        raise InputError("성공(status=ok) 행의 형식이 올바르지 않습니다:\n  " + preview + suffix)
    if not samples:
        raise InputError(
            "status=ok인 지연 표본이 없습니다. timeout/error 행만 있는지 CSV의 status/detail 열을 확인하세요."
        )
    return samples, skipped, list(reader.fieldnames)


def fmt_ms(value_ns: float | int) -> str:
    return f"{value_ns / 1_000_000:.3f} ms"


def load_trace_stages(csv_path: Path, samples: list[Sample]) -> tuple[dict[int, dict[str, int | str]], str]:
    """trace CSV의 측정 process EACCES event를 기존 원시 표본에 연결한다."""
    trace_paths = sorted(csv_path.parent.glob("tail_latency_trace*.csv"))
    if not trace_paths:
        return {}, "trace CSV 없음 — 단계별 분해를 수행하지 않았다."

    events: dict[str, dict[str, list[dict[str, str]]]] = {}
    for trace_path in trace_paths:
        with trace_path.open(newline="", encoding="utf-8-sig") as source:
            reader = csv.DictReader(source)
            if reader.fieldnames is None or not {"event_type", "event_id", "monotonic_ns"} <= set(reader.fieldnames):
                continue
            for row in reader:
                event_id = row.get("event_id", "")
                if event_id and event_id != "0":
                    events.setdefault(event_id, {}).setdefault(row["event_type"], []).append(row)

    def first_time(group: dict[str, list[dict[str, str]]], event_type: str, after: int = 0) -> int:
        values = [int(row["monotonic_ns"]) for row in group.get(event_type, [])
                  if int(row["monotonic_ns"]) >= after]
        return min(values) if values else 0

    measurement = [(int(row["monotonic_ns"]), event_id)
                   for event_id, group in events.items()
                   for row in group.get("measurement_open_observed", [])]
    stages: dict[int, dict[str, int | str]] = {}
    for sample in samples:
        denied_at = int(sample.row["access_denied_monotonic_ns"])
        if not measurement:
            break
        difference, event_id = min((abs(timestamp - denied_at), candidate)
                                   for timestamp, candidate in measurement)
        if difference > 1_000_000:
            continue
        group = events[event_id]
        write_end = first_time(group, "shared_memory_write_end")
        observed = first_time(group, "fuse_context_change_detected", write_end)
        policy_start = first_time(group, "policy_resolution_start")
        policy_end = first_time(group, "policy_resolution_end", policy_start)
        fuse_return = first_time(group, "fuse_open_returns_EACCES", policy_end)
        received = first_time(group, "aggregator_event_received")
        detail = (group.get("policy_resolution_end") or [{}])[0].get("detail", "")
        wait = re.search(r"semaphore_wait_ns=(\d+)", detail)
        stages[id(sample)] = {
            "event_id": event_id,
            "generation": (group.get("policy_resolution_end") or [{}])[0].get("context_generation", ""),
            "aggregator_to_write_ns": max(0, write_end - received) if received and write_end else 0,
            "write_to_observed_ns": max(0, observed - write_end) if observed and write_end else 0,
            "snapshot_wait_ns": int(wait.group(1)) if wait else 0,
            "policy_resolution_ns": max(0, policy_end - policy_start) if policy_end and policy_start else 0,
            "return_after_policy_ns": max(0, fuse_return - policy_end) if fuse_return and policy_end else 0,
            "measurement_after_return_ns": max(0, denied_at - fuse_return) if fuse_return else 0,
        }
    return stages, f"trace CSV {len(trace_paths)}개, 원시 표본 {len(stages)}개를 event_id로 연결했다."


def markdown_table(samples: Iterable[Sample], ranks: dict[int, int]) -> str:
    rows = list(samples)
    if not rows:
        return "_해당 표본 없음._"
    output = [
        "| 순위 | iteration | delay | shm_write_start_monotonic_ns | shm_write_end_monotonic_ns | access_denied_monotonic_ns | attempts | status | detail |",
        "| ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- |",
    ]
    for sample in rows:
        row = sample.row
        # detail에 파이프가 있어도 Markdown 열이 깨지지 않도록 이스케이프한다.
        detail = (row.get("detail") or "").replace("|", "\\|").replace("\n", " ")
        output.append(
            "| {rank} | {iteration} | {delay} | {write_start} | {write_end} | {denied_at} | {attempts} | {status} | {detail} |".format(
                rank=ranks[id(sample)],
                iteration=row.get("iteration", ""),
                delay=fmt_ms(sample.delay_ns),
                write_start=row.get("shm_write_start_monotonic_ns", "(열 없음)"),
                write_end=row.get("shm_write_end_monotonic_ns", ""),
                denied_at=row.get("access_denied_monotonic_ns", ""),
                attempts=row.get("attempts", "(열 없음)"),
                status=row.get("status", ""),
                detail=detail,
            )
        )
    return "\n".join(output)


def render_summary(
    csv_path: Path, samples: list[Sample], skipped: int, columns: list[str],
    trace_stages: dict[int, dict[str, int | str]], trace_note: str,
) -> tuple[str, list[Sample], float, float]:
    """통계와 세 범주의 표본 목록을 같은 기준으로 만든다."""
    ordered = sorted(samples, key=lambda sample: sample.delay_ns, reverse=True)
    values = [sample.delay_ns for sample in samples]
    p95 = percentile(values, 0.95)
    p99 = percentile(values, 0.99)
    threshold_10ms = 10_000_000
    over_10ms = [sample for sample in ordered if sample.delay_ns >= threshold_10ms]
    top_5pct = [sample for sample in ordered if sample.delay_ns >= p95]
    top_1pct = [sample for sample in ordered if sample.delay_ns >= p99]
    # Sample 안의 원본 CSV 행은 dict라 해시할 수 없다. 객체 identity로 순위를 연결한다.
    ranks = {id(sample): rank for rank, sample in enumerate(ordered, start=1)}

    lines = [
        "# CAAFS 정책 집행 꼬리 지연 분석",
        "",
        f"- 입력 CSV: `{csv_path}`",
        "- 분석 구간: `shm_write_end_monotonic_ns → access_denied_monotonic_ns` (`delay_ns`)",
        "- 포함 조건: `status=ok` 행만 포함; 기존 평가기와 같은 선형 보간 p95/p99 사용",
        f"- 제외한 timeout/error 행: {skipped}",
        f"- 확인한 CSV 열: {', '.join(columns)}",
        "",
        "## 전체 통계",
        "",
        "| N | 평균 | 중앙값 | 최소 | p95 | p99 | 최대 |",
        "| ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
        "| {n} | {mean} | {median} | {minimum} | {p95} | {p99} | {maximum} |".format(
            n=len(values),
            mean=fmt_ms(statistics.fmean(values)),
            median=fmt_ms(statistics.median(values)),
            minimum=fmt_ms(min(values)),
            p95=fmt_ms(p95),
            p99=fmt_ms(p99),
            maximum=fmt_ms(max(values)),
        ),
        "",
        "## 10 ms 이상 표본",
        "",
        f"{len(over_10ms)} / {len(samples)} ({len(over_10ms) / len(samples) * 100:.2f}%) — 기준: `delay_ns >= 10,000,000`.",
        "",
        markdown_table(over_10ms, ranks),
        "",
        "## 상위 5% 표본",
        "",
        f"p95 경계값: {fmt_ms(p95)}. 동률을 보존하기 위해 `delay_ns >= p95`인 {len(top_5pct)}개를 모두 표시한다.",
        "",
        markdown_table(top_5pct, ranks),
        "",
        "## 상위 1% 표본",
        "",
        f"p99 경계값: {fmt_ms(p99)}. 동률을 보존하기 위해 `delay_ns >= p99`인 {len(top_1pct)}개를 모두 표시한다.",
        "",
        markdown_table(top_1pct, ranks),
        "",
        "## Trace 단계별 분해 (10 ms 이상 표본)",
        "",
        trace_note,
        "",
        "| iteration | event_id | generation | aggregator→write | write→FUSE 관측 | semaphore snapshot 대기 | 정책 해석 | 판정→EACCES 반환 | 반환→측정 관측 |",
        "| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for sample in over_10ms:
        stage = trace_stages.get(id(sample))
        if stage is None:
            lines.append(f"| {sample.row.get('iteration', '')} | — | — | — | — | — | — | — | — |")
            continue
        lines.append(
            "| {iteration} | {event_id} | {generation} | {aggregator} | {observed} | {wait} | {policy} | {returned} | {measurement} |".format(
                iteration=sample.row.get("iteration", ""), event_id=stage["event_id"],
                generation=stage["generation"], aggregator=fmt_ms(stage["aggregator_to_write_ns"]),
                observed=fmt_ms(stage["write_to_observed_ns"]), wait=fmt_ms(stage["snapshot_wait_ns"]),
                policy=fmt_ms(stage["policy_resolution_ns"]), returned=fmt_ms(stage["return_after_policy_ns"]),
                measurement=fmt_ms(stage["measurement_after_return_ns"]),
            )
        )
    lines += [
        "",
        "## 해석 한계",
        "",
        "이 CSV는 측정 프로세스가 공유 메모리 쓰기를 끝낸 시각과, 측정 프로세스가 `open()`의 `EACCES`를 받은 시각만 담는다. FUSE daemon 내부의 문맥 감지·semaphore 대기·정책 판정 시작/종료·스케줄러 지연·CPU·page fault·로그 I/O timestamp는 없으므로, 이 목록만으로 꼬리 지연의 원인을 확정할 수 없다.",
    ]
    return "\n".join(lines) + "\n", ordered, p95, p99


def default_output_dir(csv_path: Path) -> Path:
    """표준 결과 구조(raw/context_to_block.csv)에서는 raw의 상위 결과 폴더에 쓴다."""
    return csv_path.parent.parent if csv_path.parent.name == "raw" else csv_path.parent


def write_outliers(
    output_path: Path, ordered: list[Sample], p95: float, p99: float, overwrite: bool,
    trace_stages: dict[int, dict[str, int | str]],
) -> None:
    if output_path.exists() and not overwrite:
        raise InputError(f"분석 산출물이 이미 있습니다: {output_path} (--overwrite로 덮어쓰기 가능)")
    fieldnames = [
        "rank", "delay_ns", "delay_ms", "is_ge_10ms", "is_top_5pct", "is_top_1pct",
        "category", "iteration", "shm_write_start_monotonic_ns", "shm_write_end_monotonic_ns",
        "access_denied_monotonic_ns", "attempts", "status", "detail",
        "trace_event_id", "trace_generation", "aggregator_to_write_ns", "write_to_observed_ns",
        "snapshot_wait_ns", "policy_resolution_ns", "return_after_policy_ns", "measurement_after_return_ns",
    ]
    with output_path.open("w", newline="", encoding="utf-8") as destination:
        writer = csv.DictWriter(destination, fieldnames=fieldnames)
        writer.writeheader()
        for rank, sample in enumerate(ordered, start=1):
            if sample.delay_ns < 10_000_000 and sample.delay_ns < p95 and sample.delay_ns < p99:
                continue
            row = sample.row
            stage = trace_stages.get(id(sample), {})
            writer.writerow({
                "rank": rank,
                "delay_ns": sample.delay_ns,
                "delay_ms": f"{sample.delay_ns / 1_000_000:.6f}",
                "is_ge_10ms": str(sample.delay_ns >= 10_000_000).lower(),
                "is_top_5pct": str(sample.delay_ns >= p95).lower(),
                "is_top_1pct": str(sample.delay_ns >= p99).lower(),
                **{name: row.get(name, "") for name in fieldnames[6:14]},
                "trace_event_id": stage.get("event_id", ""),
                "trace_generation": stage.get("generation", ""),
                **{name: stage.get(name, "") for name in fieldnames[16:]},
            })


def main() -> int:
    args = parse_args()
    try:
        csv_path = locate_csv(args.input)
        samples, skipped, columns = read_samples(csv_path)
        trace_stages, trace_note = load_trace_stages(csv_path, samples)
        summary, ordered, p95, p99 = render_summary(csv_path, samples, skipped, columns, trace_stages, trace_note)
        if not args.no_output_files:
            output_dir = args.output_dir or default_output_dir(csv_path)
            if not output_dir.exists() or not output_dir.is_dir():
                raise InputError(f"출력 폴더가 없거나 폴더가 아닙니다: {output_dir}")
            summary_path = output_dir / "tail_latency_summary.md"
            outlier_path = output_dir / "tail_latency_outliers.csv"
            if not args.overwrite:
                existing = [path for path in (summary_path, outlier_path) if path.exists()]
                if existing:
                    raise InputError(
                        "분석 산출물이 이미 있습니다: " + ", ".join(str(path) for path in existing)
                        + " (--overwrite로 덮어쓰기 가능)"
                    )
            summary_path.write_text(summary, encoding="utf-8")
            write_outliers(outlier_path, ordered, p95, p99, overwrite=True, trace_stages=trace_stages)
            print(f"분석 요약: {summary_path}")
            print(f"outlier CSV: {outlier_path}")
        print(summary)
        return 0
    except InputError as exc:
        print(f"오류: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
