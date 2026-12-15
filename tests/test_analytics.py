import json
import math
import unittest

import numpy as np

from scripts.analytics import DEFAULTS, _risk, run_analytics, validate_config


class AnalyticsTests(unittest.TestCase):
    def test_defaults_and_typed_validation(self):
        self.assertEqual(validate_config({}), DEFAULTS)
        invalid = [[], None, {"unknown": 1}, {"paths": True}, {"paths": 999},
                   {"paths": 1_000_001}, {"paths": 1000.0}, {"seed": -1},
                   {"seed": 2**32}, {"spot": 0}, {"spot": "100"},
                   {"spot": True}, {"drift": -1.1}, {"drift": 1.1},
                   {"volatility": -0.1}, {"volatility": 3.1}, {"years": -1},
                   {"years": 31}, {"confidence": 0.499}, {"confidence": 1},
                   {"position": 1e10}, {"position": -1e10}]
        for field in ("spot", "drift", "volatility", "years", "confidence", "position"):
            invalid.extend({field: value} for value in (float("nan"), float("inf"), -float("inf")))
        for config in invalid:
            with self.subTest(config=config), self.assertRaises(ValueError):
                validate_config(config)

    def test_analytic_moments_and_monte_carlo_tolerance(self):
        result = run_analytics({"paths": 300_000, "seed": 123, "spot": 80,
                                "drift": 0.08, "volatility": 0.35, "years": 2})
        summary = result["summary"]
        mean = 80 * math.exp(0.08 * 2)
        stdev = mean * math.sqrt(math.exp(0.35**2 * 2) - 1)
        self.assertAlmostEqual(summary["analytic_mean"], mean)
        self.assertAlmostEqual(summary["analytic_stdev"], stdev)
        self.assertLess(abs(summary["mean_terminal"] - mean), 5 * stdev / math.sqrt(300_000))
        self.assertLess(abs(summary["stdev_terminal"] / stdev - 1), 0.015)
        self.assertGreaterEqual(summary["expected_shortfall"], summary["var_loss"])

    def test_nearest_rank_and_exact_tail_convention(self):
        losses = np.arange(50_000, dtype=float)
        var, es = _risk(losses, 0.99)
        self.assertEqual(var, 49_499)
        self.assertEqual(es, (49_500 + 49_999) / 2)
        self.assertEqual(_risk(np.array([1, 2, 3, 4, 5]), 0.75), (4, 4.5))
        self.assertEqual(_risk(np.array([1, 4, 4, 4, 5]), 0.6), (4, 4.5))

    def test_seed_determinism_and_convergence(self):
        result = run_analytics({"paths": 12345})
        self.assertEqual(result, run_analytics({"paths": 12345}))
        self.assertNotEqual(result["summary"], run_analytics({"paths": 12345, "seed": 43})["summary"])
        self.assertEqual(sum(row["count"] for row in result["histogram"]), 12345)
        self.assertEqual(result["convergence"][-1]["var_loss"], result["summary"]["var_loss"])
        self.assertEqual(result["convergence"][-1]["mean_terminal"], result["summary"]["mean_terminal"])
        counts = [row["paths"] for row in result["convergence"]]
        self.assertEqual(counts, sorted(set(counts)))
        self.assertEqual(counts[0], 1000)
        self.assertEqual(counts[-1], 12345)
        json.dumps(result, allow_nan=False)

    def test_zero_years_volatility_and_position(self):
        for position in (-100, 0, 100):
            result = run_analytics({"years": 0, "position": position})
            summary = result["summary"]
            for field in ("stdev_terminal", "analytic_stdev", "var_loss", "expected_shortfall", "mean_pnl", "loss_probability"):
                self.assertEqual(summary[field], 0)
            self.assertEqual(summary["mean_terminal"], 100)
            self.assertEqual(result["histogram"], [{"loss": 0, "count": 50_000}])
        summary = run_analytics({"volatility": 0, "drift": 0.1})["summary"]
        self.assertEqual(summary["stdev_terminal"], 0)
        self.assertEqual(summary["mean_terminal"], 100 * math.exp(0.1))
        self.assertAlmostEqual(summary["var_loss"], -100 * (100 * math.exp(0.1) - 100))
        self.assertEqual(summary["loss_probability"], 0)
        self.assertEqual(run_analytics({"position": 0})["summary"]["expected_shortfall"], 0)

    def test_signed_positions_recompute_opposite_tail(self):
        long = run_analytics({"paths": 1000, "position": 7})["summary"]
        short = run_analytics({"paths": 1000, "position": -7})["summary"]
        self.assertEqual(long["mean_terminal"], short["mean_terminal"])
        self.assertAlmostEqual(long["mean_pnl"], -short["mean_pnl"])
        self.assertAlmostEqual(long["loss_probability"] + short["loss_probability"], 1)
        terminal = 100 * np.exp(0.03 + 0.2 * np.random.default_rng(42).standard_normal(1000))
        sorted_short_losses = np.sort(7 * (terminal - 100))
        self.assertAlmostEqual(short["var_loss"], sorted_short_losses[989])
        self.assertAlmostEqual(short["expected_shortfall"], np.mean(sorted_short_losses[-10:]))
        self.assertNotEqual(short["var_loss"], -long["var_loss"])

    def test_maximum_paths_and_extreme_valid_parameters_are_finite(self):
        for config in ({"paths": 1_000_000}, {"paths": 1000, "spot": 1e9, "drift": 1,
                       "volatility": 3, "years": 30, "position": -1e9, "confidence": 0.9999},
                       {"paths": 1000, "spot": 1e-6, "drift": -1, "years": 30}):
            with self.subTest(config=config):
                result = run_analytics(config)
                json.dumps(result, allow_nan=False)
                self.assertEqual(sum(row["count"] for row in result["histogram"]), config["paths"])


if __name__ == "__main__":
    unittest.main()
