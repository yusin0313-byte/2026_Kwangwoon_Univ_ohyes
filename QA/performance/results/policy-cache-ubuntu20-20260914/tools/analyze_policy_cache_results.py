#!/usr/bin/env python3
"""Validate and summarize paired inherited-policy cache benchmark runs."""

from __future__ import annotations

import argparse
import csv
import json
import math
import re
import statistics
from collections import defaultdict
from pathlib import Path

DEPTHS = (1, 5, 10, 20)
EXPECTED_RUNS = 1000
EXPECTED_WARMUPS = 50
PROFILE_KEYS = (
    "node_hits", "node_misses", "route_hits", "route_misses",
    "invalidations", "evictions", "xattr_size", "xattr_read",
    "parsed_lines", "memory_limit", "node_limit", "route_limit",
)
OLD_OFFICIAL = {
    1: (8.268, 12.347, 25.105),
    5: (13.729, 18.944, 29.698),
    10: (21.704, 28.571, 31.573),
    20: (42.737, 49.368, 54.921),
}


def percentile(values: list[float], fraction: float) -> float:
    """Linear interpolation at the zero-based index (n - 1) * fraction."""
    ordered = sorted(values)
    index = (len(ordered) - 1) * fraction
    low, high = math.floor(index), math.ceil(index)
    return ordered[low] + (ordered[high] - ordered[low]) * (index - low)


def load_run(path: Path, mode: str) -> tuple[list[dict[str, object]], dict[str, object]]:
    groups: dict[int, list[float]] = defaultdict(list)
    failures: dict[int, list[str]] = defaultdict(list)
    raw_path = path / "raw" / "scalability.csv"
    with raw_path.open(newline="", encoding="utf-8") as handle:
        rows = list(csv.DictReader(handle))
    for row in rows:
        if row["category"] != "inheritance_depth_access":
            failures[-1].append(f"unexpected category: {row['category']}")
            continue
        depth = int(row["level"])
        duration = int(row["duration_ns"])
        if row["status"] == "ok" and duration > 0:
            groups[depth].append(duration / 1_000_000)
        else:
            failures[depth].append(
                f"iteration={row['iteration']} status={row['status']} "
                f"duration_ns={duration} detail={row['detail']}"
            )

    warmup_counts: dict[int, int] = defaultdict(int)
    warmup_failures: dict[int, list[str]] = defaultdict(list)
    warmup_path = path / "warmup" / "inheritance_depth.csv"
    with warmup_path.open(newline="", encoding="utf-8") as handle:
        for row in csv.DictReader(handle):
            depth = int(row["level"])
            duration = int(row["duration_ns"])
            if row["status"] == "ok" and duration > 0:
                warmup_counts[depth] += 1
            else:
                warmup_failures[depth].append(
                    f"iteration={row['iteration']} status={row['status']} "
                    f"duration_ns={duration} detail={row['detail']}"
                )

    summaries: list[dict[str, object]] = []
    outliers: dict[str, dict[str, object]] = {}
    valid = True
    for depth in DEPTHS:
        values = groups[depth]
        valid &= len(values) == EXPECTED_RUNS
        valid &= not failures[depth]
        valid &= warmup_counts[depth] == EXPECTED_WARMUPS
        valid &= not warmup_failures[depth]
        p99 = percentile(values, .99)
        outliers[str(depth)] = {
            "over_100ms": sum(value > 100 for value in values),
            "over_2x_p99": sum(value > 2 * p99 for value in values),
            "max_to_p99_ratio": max(values) / p99,
        }
        summaries.append({
            "depth": depth,
            "mode": f"cache-{mode}",
            "n": len(values),
            "failures": len(failures[depth]),
            "median_ms": statistics.median(values),
            "p95_ms": percentile(values, .95),
            "p99_ms": p99,
            "mean_ms": statistics.fmean(values),
            "min_ms": min(values),
            "max_ms": max(values),
            "stdev_ms": statistics.pstdev(values),
        })

    validation = {
        "mode": mode,
        "path": str(path),
        "raw_rows": len(rows),
        "expected_raw_rows": len(DEPTHS) * EXPECTED_RUNS,
        "warmup_counts": dict(sorted(warmup_counts.items())),
        "expected_warmups_per_depth": EXPECTED_WARMUPS,
        "failures": {str(key): value for key, value in failures.items() if value},
        "warmup_failures": {
            str(key): value for key, value in warmup_failures.items() if value
        },
        "outliers": outliers,
        "valid": valid and len(rows) == len(DEPTHS) * EXPECTED_RUNS,
    }
    return summaries, validation


def parse_profile(path: Path | None) -> dict[str, int]:
    if path is None:
        return {}
    texts = []
    for name in ("fuse_daemon.log", "profile-counters.log", "execution.log"):
        log_path = path / name
        if log_path.exists():
            texts.append(log_path.read_text(encoding="utf-8", errors="replace"))
    lines = [
        line for text in texts for line in text.splitlines()
        if "[POLICY_CACHE_PROFILE]" in line
        or "[POLICY_CACHE_PROFILE_ATTACH]" in line
    ]
    if not lines:
        return {}
    pairs = dict(re.findall(r"([a-z_]+)=([0-9]+)", lines[-1]))
    return {key: int(pairs[key]) for key in PROFILE_KEYS if key in pairs}


def scan_logs(paths: list[Path]) -> list[dict[str, str]]:
    pattern = re.compile(
        r"EACCES|ENOENT|mount.*fail|daemon.*crash|timeout|generation.*error|"
        r"invalidat(?:e|ion).*error|\[ERROR\]",
        re.IGNORECASE,
    )
    findings: list[dict[str, str]] = []
    for run in paths:
        for name in ("execution.log", "fuse_daemon.log"):
            file_path = run / name
            if not file_path.exists():
                continue
            for number, line in enumerate(
                file_path.read_text(encoding="utf-8", errors="replace").splitlines(), 1
            ):
                if pattern.search(line):
                    findings.append({
                        "file": str(file_path), "line": str(number), "text": line
                    })
    return findings


def write_csv(path: Path, rows: list[dict[str, object]]) -> None:
    with path.open("w", newline="", encoding="utf-8") as handle:
        writer = csv.DictWriter(
            handle, fieldnames=list(rows[0]), lineterminator="\n"
        )
        writer.writeheader()
        writer.writerows(rows)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--off", type=Path, required=True)
    parser.add_argument("--on", type=Path, required=True)
    parser.add_argument("--profile", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)

    off_rows, off_validation = load_run(args.off, "off")
    on_rows, on_validation = load_run(args.on, "on")
    all_rows = [item for pair in zip(off_rows, on_rows) for item in pair]
    write_csv(args.output / "summary.csv", all_rows)

    by_mode_depth = {(row["mode"], row["depth"]): row for row in all_rows}
    changes: list[dict[str, object]] = []
    for depth in DEPTHS:
        off = by_mode_depth[("cache-off", depth)]
        on = by_mode_depth[("cache-on", depth)]
        changes.append({
            "depth": depth,
            "median_change_pct": (on["median_ms"] - off["median_ms"]) / off["median_ms"] * 100,
            "p95_change_pct": (on["p95_ms"] - off["p95_ms"]) / off["p95_ms"] * 100,
            "p99_change_pct": (on["p99_ms"] - off["p99_ms"]) / off["p99_ms"] * 100,
            "off_over_on_median": off["median_ms"] / on["median_ms"],
        })
    write_csv(args.output / "comparison.csv", changes)

    profile = parse_profile(args.profile)
    log_findings = scan_logs([args.off, args.on] + ([args.profile] if args.profile else []))
    validation = {
        "cache_off": off_validation,
        "cache_on": on_validation,
        "official_ok_samples": sum(int(row["n"]) for row in all_rows),
        "expected_official_ok_samples": len(DEPTHS) * EXPECTED_RUNS * 2,
        "profile": profile,
        "profile_hits_observed": profile.get("node_hits", 0) > 0 and profile.get("route_hits", 0) > 0,
        "log_findings": log_findings,
    }
    validation["valid"] = (
        off_validation["valid"] and on_validation["valid"]
        and validation["official_ok_samples"] == validation["expected_official_ok_samples"]
        and validation["profile_hits_observed"]
        and not log_findings
    )
    (args.output / "validation.json").write_text(
        json.dumps(validation, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )

    with (args.output / "summary.md").open("w", encoding="utf-8") as handle:
        handle.write("# Paired policy cache benchmark summary\n\n")
        handle.write("All values are recomputed from raw CSV. Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is the population standard deviation.\n\n")
        handle.write("| 깊이 | 모드 | n | 실패 | 중앙값 | p95 | p99 | 평균 | 최소 | 최대 | 표준편차 |\n")
        handle.write("| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n")
        for row in all_rows:
            handle.write(
                f"| {row['depth']} | {row['mode']} | {row['n']} | {row['failures']} | "
                f"{row['median_ms']:.3f} | {row['p95_ms']:.3f} | {row['p99_ms']:.3f} | "
                f"{row['mean_ms']:.3f} | {row['min_ms']:.3f} | {row['max_ms']:.3f} | "
                f"{row['stdev_ms']:.3f} |\n"
            )
        handle.write("\n| 깊이 | 중앙값 변화율 | p95 변화율 | p99 변화율 | cache-off/cache-on 배수 |\n")
        handle.write("| ---: | ---: | ---: | ---: | ---: |\n")
        for row in changes:
            handle.write(
                f"| {row['depth']} | {row['median_change_pct']:+.3f}% | "
                f"{row['p95_change_pct']:+.3f}% | {row['p99_change_pct']:+.3f}% | "
                f"{row['off_over_on_median']:.3f}x |\n"
            )
        handle.write("\n## 기존 공식 100회 결과(보조 비교)\n\n")
        handle.write("| 깊이 | 기존 중앙값 | 기존 p95 | 기존 p99 |\n")
        handle.write("| ---: | ---: | ---: | ---: |\n")
        for depth, values in OLD_OFFICIAL.items():
            handle.write(f"| {depth} | {values[0]:.3f} ms | {values[1]:.3f} ms | {values[2]:.3f} ms |\n")
        handle.write("\nThe earlier 100-sample figures are auxiliary only; hardware, OS, load, and sample-count differences prevent direct attribution.\n")
        handle.write("\n## Profile counters\n\n")
        for key in PROFILE_KEYS:
            handle.write(f"- {key}: {profile.get(key, 'missing')}\n")
        handle.write(f"\nValidation status: {'PASS' if validation['valid'] else 'FAIL'}\n")
    return 0 if validation["valid"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
