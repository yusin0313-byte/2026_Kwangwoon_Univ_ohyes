"""tail_latency trace CSV와 기존 context_to_block.csv의 상관 분석 회귀 검사."""

import csv
import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[1]
ANALYZER_PATH = REPO_ROOT / "QA" / "performance" / "analyze_tail_latency.py"
SPEC = importlib.util.spec_from_file_location("tail_latency_analyzer", ANALYZER_PATH)
ANALYZER = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
sys.modules[SPEC.name] = ANALYZER
SPEC.loader.exec_module(ANALYZER)


class TailLatencyAnalysisTests(unittest.TestCase):
    def write_context_csv(self, raw: Path) -> Path:
        path = raw / "context_to_block.csv"
        with path.open("w", newline="", encoding="utf-8") as output:
            writer = csv.writer(output)
            writer.writerow([
                "category", "iteration", "shm_write_start_monotonic_ns",
                "shm_write_end_monotonic_ns", "access_denied_monotonic_ns",
                "delay_ns", "attempts", "status", "detail",
            ])
            writer.writerow(["shared_memory_to_access_denied", 1, 100, 200, 10_200_000,
                             10_200_000 - 200, 1, "ok", "EACCES observed"])
        return path

    def test_trace_stages_join_measurement_event_id(self):
        with tempfile.TemporaryDirectory() as directory:
            raw = Path(directory) / "raw"
            raw.mkdir()
            context_csv = self.write_context_csv(raw)
            trace = raw / "tail_latency_trace.measurement.csv"
            with trace.open("w", newline="", encoding="utf-8") as output:
                writer = csv.writer(output)
                writer.writerow(["event_type", "event_id", "run_id", "iteration", "monotonic_ns",
                                 "process_id", "thread_id", "path_id", "context_generation",
                                 "policy_status", "result", "errno", "detail"])
                event = "42"
                for event_type, timestamp, detail in [
                    ("shared_memory_write_start", 100, ""),
                    ("shared_memory_write_end", 200, ""),
                    ("fuse_context_change_detected", 300, "source=request_snapshot"),
                    ("policy_resolution_start", 310, "semaphore_wait_ns=12"),
                    ("policy_resolution_end", 510, "semaphore_wait_ns=12"),
                    ("fuse_open_returns_EACCES", 600, ""),
                    ("measurement_open_observed", 10_200_000, ""),
                ]:
                    writer.writerow([event_type, event, "unit", 1, timestamp, 1, 1,
                                     "", 7, 2, "EACCES", 13, detail])

            samples, _, _ = ANALYZER.read_samples(context_csv)
            stages, _ = ANALYZER.load_trace_stages(context_csv, samples)
            stage = stages[id(samples[0])]
            self.assertEqual(stage["event_id"], "42")
            self.assertEqual(stage["generation"], "7")
            self.assertEqual(stage["write_to_observed_ns"], 100)
            self.assertEqual(stage["snapshot_wait_ns"], 12)
            self.assertEqual(stage["policy_resolution_ns"], 200)
            self.assertEqual(stage["return_after_policy_ns"], 90)

    def test_missing_trace_is_explicitly_reported(self):
        with tempfile.TemporaryDirectory() as directory:
            raw = Path(directory) / "raw"
            raw.mkdir()
            context_csv = self.write_context_csv(raw)
            samples, _, _ = ANALYZER.read_samples(context_csv)
            stages, note = ANALYZER.load_trace_stages(context_csv, samples)
            self.assertEqual(stages, {})
            self.assertIn("trace CSV 없음", note)


if __name__ == "__main__":
    unittest.main()
