"""Validate the separate raw-feed report delta with explicit unit fixtures."""
import importlib.util
import tempfile
from pathlib import Path
import unittest

import test_report as shared

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("raw_profiler_report", HERE / "../tools/profiler_report.py")
report = importlib.util.module_from_spec(spec)
spec.loader.exec_module(report)
shared.report = report


class RawReportTests(unittest.TestCase):
    def fixture(self):
        value=shared.fixture()
        value["native_trace_events"]=[{"epoch": 1, "sequence": 1, "nanoseconds": 1000, "thread": 4, "token": 1, "frame": 1, "section": 0, "kind": 3}]
        value["raw_feed"]={"producer_dropped": 3, "incomplete_frames_excluded": 2, "sequence_errors": 1}
        value["scope_complete"]=False
        return value

    def test_incomplete_coverage_and_native_export(self):
        value=self.fixture()
        with tempfile.TemporaryDirectory(prefix="mt2-native-report-", dir=shared.TEST_ROOT) as temp:
            output=Path(temp)/"out"
            receipt=report.export(value,output)
            self.assertIn("native-events.csv",receipt["files"])
            text=(output/"report.md").read_text()
            self.assertIn("incomplete frames excluded: 2",text)
            self.assertIn("Only complete, balanced frames",text)
            self.assertIn("epoch,sequence,nanoseconds,thread",(output/"native-events.csv").read_text())

    def test_native_cap_and_negative_timestamp_rejected(self):
        value=self.fixture();value["native_trace_events"]*=2049
        with self.assertRaises(ValueError):report.validate(value)
        value=self.fixture();value["native_trace_events"][0]["nanoseconds"]=-1
        with self.assertRaises(ValueError):report.validate(value)


if __name__ == "__main__":
    suite=unittest.TestSuite([unittest.defaultTestLoader.loadTestsFromTestCase(shared.ReportTests),unittest.defaultTestLoader.loadTestsFromTestCase(RawReportTests)])
    result=unittest.TextTestRunner(verbosity=1).run(suite)
    raise SystemExit(not result.wasSuccessful())
