import copy
import importlib.util
import io
from pathlib import Path
import unittest
from unittest.mock import mock_open, patch


spec = importlib.util.spec_from_file_location(
    "validate_reports", Path(__file__).resolve().parents[1] / "scripts" / "validate_reports.py"
)
validator = importlib.util.module_from_spec(spec)
spec.loader.exec_module(validator)


class ReportValidationTests(unittest.TestCase):
    def setUp(self):
        self.manifest = (
            "events=2\narrival_interval_ns=10\n"
            "state_and_all_reports_equal=true\nquantiles=nearest_rank\n"
        )
        self.samples = [
            dict(event_index=0, scheduled_ns=0, start_ns=1, finish_ns=3,
                 service_ns=2, queue_ns=1, response_ns=3, rejected=0, affected=1),
            dict(event_index=1, scheduled_ns=10, start_ns=11, finish_ns=13,
                 service_ns=2, queue_ns=1, response_ns=3, rejected=0, affected=1),
        ]
        self.summaries = []
        for engine in ("map_deque_baseline", "scan_reference"):
            summary = dict(engine=engine, events=2, elapsed_ns=20,
                           events_per_second=100000000, rejected=0, unaffected=0)
            for boundary, value in (("service", 2), ("response", 3)):
                for quantile in ("p50", "p95", "p99", "p999", "max"):
                    summary[f"{boundary}_{quantile}_ns"] = value
            self.summaries.append(summary)

    def run_validator(self, alternate=None):
        def rows(path):
            if path.name == "inputs.csv":
                return [dict(event_index=0), dict(event_index=1)]
            if path.name == "summary.csv":
                return self.summaries
            if alternate is not None and path.name == "scan_reference_samples.csv":
                return alternate
            return self.samples
        with patch.object(Path, "open", mock_open(read_data=self.manifest)), \
             patch.object(validator, "read_csv", side_effect=rows), \
             patch("sys.stdout", new_callable=io.StringIO):
            validator.validate(Path("fixture"))

    def test_valid_report(self):
        self.run_validator()

    def test_corrupt_service_time(self):
        self.samples[0]["service_ns"] = 7
        with self.assertRaisesRegex(ValueError, "service arithmetic mismatch"):
            self.run_validator()

    def test_corrupt_quantile(self):
        self.summaries[0]["service_p99_ns"] = 8
        with self.assertRaisesRegex(ValueError, "quantile mismatch"):
            self.run_validator()

    def test_cross_engine_outcome_difference(self):
        alternate = copy.deepcopy(self.samples)
        alternate[0]["affected"] = 0
        self.summaries[1]["unaffected"] = 1
        with self.assertRaisesRegex(ValueError, "outcome flags disagree"):
            self.run_validator(alternate)


if __name__ == "__main__":
    unittest.main()
