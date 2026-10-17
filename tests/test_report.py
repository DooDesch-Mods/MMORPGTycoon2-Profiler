"""Report tests use explicitly synthetic fixtures; they are not native performance evidence."""
import copy
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
TEST_ROOT = HERE / "test-artifacts"
TEST_ROOT.mkdir(exist_ok=True)
spec = importlib.util.spec_from_file_location("profiler_report", HERE / "../tools/profiler_report.py")
report = importlib.util.module_from_spec(spec)
spec.loader.exec_module(report)


def fixture():
    node = {"id": 1, "parent": 0, "name": "game_update_interval", "section": 0,
            "calls": 3, "inclusive_ns": 60000000, "exclusive_ns": 60000000, "max_ns": 30000000,
            "cpu_ns": 30000000, "cpu_samples": 3, "cpu_failed": 0, "first_cpu_error": 0}
    return {"schema": 1, "state": "stopped", "capture_id": "00000000-0000-0000-0000-000000000001",
            "owner": {"pid": 123, "process_creation_filetime": 123456, "game_thread_id": 4, "source": "synthetic_unit_fixture"},
            "started_monotonic_ns": 1000, "ended_monotonic_ns": 60001000, "completed_updates": 3,
            "stop_reason": "requested", "events_dropped": 0, "nodes_dropped": 0,
            "frame_intervals_ns": [10000000, 20000000, 30000000], "nodes": [node],
            "events": [{"node": 1, "frame": 0, "start_ns": 0, "wall_ns": 10000000, "cpu_ns": 5000000, "cpu_valid": True}],
            "counter_start": {"apply_parts": {"memory_virtual_query": {"count": 100, "total_ns": 1000, "max_ns": 999}}},
            "counter_end": {"apply_parts": {"memory_virtual_query": {"count": 120, "total_ns": 2000, "max_ns": 999}}},
            "instrumentation": {"multiplayer_sections": "not instrumented"}}


class ReportTests(unittest.TestCase):
    def test_real_values_and_limits_are_explicit(self):
        text = report.markdown(fixture())
        for value in ("mean 20.000 ms", "p95 30.000 ms", "50.000 updates/s", "not rendered FPS", "not instrumented", "cannot be subtracted", "not arbitrary sampled native stacks"):
            self.assertIn(value, text)

    def test_cpu_unavailable_is_not_zero(self):
        value = fixture(); value["nodes"][0].update(cpu_ns=0, cpu_samples=0, cpu_failed=3, first_cpu_error=5)
        self.assertIsNone(report.rows(value)[0]["cpu_ms_per_call"])
        self.assertIn("unavailable | 0/3", report.markdown(value))

    def test_overlaps_keep_distinct_exclusive_cost(self):
        value = fixture(); value["nodes"][0]["exclusive_ns"] = 30000000
        child = copy.deepcopy(value["nodes"][0]); child.update(id=2, parent=1, name="client_take")
        value["nodes"].append(child)
        rows = {row["path"]: row for row in report.rows(value)}
        self.assertEqual(rows["game_update_interval"]["inclusive_ms_per_update"], 20)
        self.assertEqual(rows["game_update_interval"]["exclusive_ms_per_update"], 10)
        self.assertIn("game_update_interval/client_take", rows)

    def test_drop_counts_do_not_reduce_aggregate_rows(self):
        value = fixture(); value["events_dropped"] = 2000; value["nodes_dropped"] = 5
        self.assertIn("Dropped raw spans: 2000", report.markdown(value))
        self.assertEqual(report.rows(value)[0]["calls"], 3)

    def test_comparison_uses_path_and_normalizes_updates(self):
        baseline = fixture(); baseline["nodes"][0]["exclusive_ns"] = 30000000
        text = report.markdown(fixture(), baseline)
        self.assertIn("| `game_update_interval` | 10.000 | 20.000 | 10.000 |", text)
        self.assertIn("Differences are descriptive", text)

    def test_export_readback_csv_and_no_overwrite(self):
        with tempfile.TemporaryDirectory(prefix="mt2-profiler-report-", dir=TEST_ROOT) as temp:
            path = Path(temp) / "capture"
            receipt = report.export(fixture(), path)
            self.assertEqual(json.loads((path / "capture.json").read_text()), fixture())
            self.assertEqual(len(receipt["raw_sha256"]), 64)
            self.assertIn("inclusive_ns,exclusive_ns", (path / "sections.csv").read_text())
            with self.assertRaises(FileExistsError):
                report.export(fixture(), path)

    def test_reject_active_or_unowned_capture(self):
        for key, value in (("state", "recording"), ("owner", {})):
            bad = fixture(); bad[key] = value
            with self.assertRaises(ValueError):
                report.validate(bad)

    def test_reject_cycle_unknown_node_or_invalid_cpu(self):
        for change in (lambda value: value["nodes"][0].update(parent=1),
                       lambda value: value["events"][0].update(node=55),
                       lambda value: value["nodes"][0].update(cpu_samples=4),
                       lambda value: value["nodes"][0].update(exclusive_ns=999999999)):
            value = fixture(); change(value)
            with self.assertRaises(ValueError):
                report.validate(value)

    def test_counter_decrease_has_cause_and_writes_nothing(self):
        value = fixture(); value["counter_end"]["apply_parts"]["memory_virtual_query"]["count"] = 99
        with tempfile.TemporaryDirectory(prefix="mt2-profiler-report-", dir=TEST_ROOT) as temp:
            path = Path(temp) / "capture"
            with self.assertRaisesRegex(ValueError, "Counter decreased"):
                report.export(value, path)
            self.assertFalse(path.exists())

    def test_bounded_input_and_empty_interval(self):
        value = fixture(); value.update(completed_updates=0, frame_intervals_ns=[], events=[], nodes=[])
        self.assertIn("mean unavailable", report.markdown(value))
        self.assertEqual(report.rows(value), [])
        value["events"] = [fixture()["events"][0]] * 2049
        with self.assertRaisesRegex(ValueError, "bounded raw events"):
            report.validate(value)


if __name__ == "__main__":
    unittest.main()
