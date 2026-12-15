"""Offline, terminal-price GBM experiments in user-specified price units."""

from decimal import Decimal, ROUND_CEILING
import math

import numpy as np


DEFAULTS = {
    "paths": 50_000,
    "seed": 42,
    "spot": 100.0,
    "drift": 0.05,
    "volatility": 0.2,
    "years": 1.0,
    "confidence": 0.99,
    "position": 100.0,
}


def validate_config(value):
    if not isinstance(value, dict):
        raise ValueError("analytics config must be a JSON object")
    if set(value) - DEFAULTS.keys():
        raise ValueError("unknown analytics config field")
    config = DEFAULTS | value
    for key, low, high in (("paths", 1000, 1_000_000), ("seed", 0, 2**32 - 1)):
        number = config[key]
        if type(number) is not int or not low <= number <= high:
            raise ValueError(f"{key} must be an integer in [{low}, {high}]")
    for key, low, high in (
        ("spot", 0.000001, 1_000_000_000),
        ("drift", -1, 1),
        ("volatility", 0, 3),
        ("years", 0, 30),
        ("confidence", 0.5, 0.9999),
        ("position", -1_000_000_000, 1_000_000_000),
    ):
        number = config[key]
        if type(number) not in (int, float) or not low <= number <= high:
            raise ValueError(f"{key} must be a finite number in [{low}, {high}]")
        config[key] = float(number)
        if not math.isfinite(config[key]):
            raise ValueError(f"{key} must be finite")
    return config


def _risk(losses, confidence):
    # Decimal prevents 0.99 from accidentally including 501 of 50,000 losses.
    alpha = Decimal(str(confidence))
    count = len(losses)
    rank = int((alpha * count).to_integral_value(rounding=ROUND_CEILING))
    tail = int(((1 - alpha) * count).to_integral_value(rounding=ROUND_CEILING))
    ordered = np.sort(losses)
    return float(ordered[rank - 1]), float(np.mean(ordered[-tail:]))


def run_analytics(value):
    config = validate_config(value)
    paths, spot, years = config["paths"], config["spot"], config["years"]
    drift, volatility = config["drift"], config["volatility"]
    analytic_mean = spot * math.exp(drift * years)
    analytic_stdev = analytic_mean * math.sqrt(math.expm1(volatility**2 * years))
    deterministic = years == 0 or volatility == 0
    if deterministic:
        terminal = np.full(paths, analytic_mean)
    else:
        normal = np.random.default_rng(config["seed"]).standard_normal(paths)
        terminal = spot * np.exp(
            (drift - volatility**2 / 2) * years + volatility * math.sqrt(years) * normal
        )
    pnl = config["position"] * (terminal - spot)
    losses = -pnl
    var_loss, expected_shortfall = _risk(losses, config["confidence"])
    if np.all(losses == losses[0]):
        histogram = [{"loss": float(losses[0]), "count": paths}]
    else:
        counts, edges = np.histogram(losses, bins=40)
        histogram = [
            {"loss": float(left + (right - left) / 2), "count": int(count)}
            for left, right, count in zip(edges[:-1], edges[1:], counts)
        ]
    checkpoints = sorted({1000, paths, *(int(n) for n in np.geomspace(1000, paths, 8))})
    convergence = [
        {
            "paths": count,
            "mean_terminal": analytic_mean if deterministic else float(np.mean(terminal[:count])),
            "var_loss": _risk(losses[:count], config["confidence"])[0],
        }
        for count in checkpoints
    ]
    return {
        "schema_version": 1,
        "config": config,
        "summary": {
            "var_loss": var_loss,
            "expected_shortfall": expected_shortfall,
            "mean_terminal": analytic_mean if deterministic else float(np.mean(terminal)),
            "analytic_mean": analytic_mean,
            "stdev_terminal": 0.0 if deterministic else float(np.std(terminal, ddof=0)),
            "analytic_stdev": analytic_stdev,
            "mean_pnl": float(np.mean(pnl)),
            "loss_probability": float(np.mean(losses > 0)),
            "paths": paths,
        },
        "histogram": histogram,
        "convergence": convergence,
        "notes": [
            "Synthetic offline GBM terminal prices; no market data or empirical calibration.",
            "Loss = -position * (terminal - spot), in price units times signed shares; negative loss is profit.",
            "VaR is the ascending loss at rank ceil(confidence * paths), without interpolation or a zero floor.",
            "Expected shortfall averages exactly the largest ceil((1 - confidence) * paths) losses, including ties by count.",
            "Tail counts use the decimal representation of confidence; they are not conditional averages over losses >= VaR.",
            "Terminal standard deviation uses ddof=0. Histogram loss values are bin centers; counts sum to paths.",
            "Convergence uses nested prefixes of one seeded sample, not independent repeated trials.",
            f"NumPy {np.__version__} default_rng (PCG64); reproducibility assumes this pinned dependency and environment.",
            "Constant drift and volatility; no jumps, liquidity, transaction costs, financing, or live trading.",
        ],
    }
