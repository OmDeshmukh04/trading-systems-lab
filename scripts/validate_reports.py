"""Validate benchmark artifacts without requiring third-party Python packages."""

import argparse
import csv
import math
from pathlib import Path


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_csv(path):
    with path.open(newline="", encoding="utf-8") as stream:
        return list(csv.DictReader(stream))


def validate(directory):
    with (directory / "manifest.txt").open(encoding="utf-8") as stream:
        manifest = dict(line.rstrip("\n").split("=", 1) for line in stream if "=" in line)
    count = int(manifest["events"])
    interval = int(manifest["arrival_interval_ns"])
    require(count > 0 and interval >= 0, "invalid workload dimensions")
    require(manifest["state_and_all_reports_equal"] == "true", "C++ comparison did not pass")
    require(manifest["quantiles"] == "nearest_rank", "unsupported quantile method")
    inputs = read_csv(directory / "inputs.csv")
    require(len(inputs) == count, "input row count mismatch")
    require([int(row["event_index"]) for row in inputs] == list(range(count)), "input indices mismatch")
    summaries = read_csv(directory / "summary.csv")
    require(len(summaries) == 2, "expected exactly two engine summaries")
    require({row["engine"] for row in summaries} == {"map_deque_baseline", "scan_reference"}, "unexpected engines")
    outcomes = []
    for summary in summaries:
        engine = summary["engine"]
        rows = read_csv(directory / (engine + "_samples.csv"))
        require(len(rows) == count == int(summary["events"]), engine + ": sample count mismatch")
        previous_finish = 0
        flags = []
        service, response = [], []
        for index, raw in enumerate(rows):
            row = {key: int(value) for key, value in raw.items()}
            prefix = f"{engine}: row {index}: "
            scheduled, start, finish = row["scheduled_ns"], row["start_ns"], row["finish_ns"]
            require(row["event_index"] == index, prefix + "event index mismatch")
            require(scheduled == index * interval, prefix + "arrival schedule mismatch")
            require(finish >= start >= scheduled and start >= previous_finish, prefix + "nonmonotonic timestamp")
            require(row["service_ns"] == finish - start, prefix + "service arithmetic mismatch")
            require(row["queue_ns"] == start - scheduled, prefix + "queue arithmetic mismatch")
            require(row["response_ns"] == finish - scheduled, prefix + "response arithmetic mismatch")
            require(row["rejected"] in (0, 1) and row["affected"] in (0, 1), prefix + "invalid outcome flag")
            require(not (row["rejected"] and row["affected"]), prefix + "rejected command affected state")
            service.append(row["service_ns"])
            response.append(row["response_ns"])
            flags.append((row["rejected"], row["affected"]))
            previous_finish = finish
        elapsed = int(summary["elapsed_ns"])
        require(elapsed >= previous_finish, engine + ": elapsed time precedes last completion")
        expected_rate = count * 1e9 / max(1, elapsed)
        require(math.isclose(float(summary["events_per_second"]), expected_rate, rel_tol=1e-5), engine + ": throughput mismatch")
        require(int(summary["rejected"]) == sum(flag[0] for flag in flags), engine + ": rejection count mismatch")
        require(int(summary["unaffected"]) == sum(not flag[1] for flag in flags), engine + ": unaffected count mismatch")
        for name, values in (("service", sorted(service)), ("response", sorted(response))):
            for label, numerator in (("p50", 500), ("p95", 950), ("p99", 990), ("p999", 999)):
                rank = (count * numerator + 999) // 1000
                require(int(summary[f"{name}_{label}_ns"]) == values[rank - 1], engine + ": quantile mismatch")
            require(int(summary[f"{name}_max_ns"]) == values[-1], engine + ": maximum mismatch")
        outcomes.append(flags)
    require(outcomes[0] == outcomes[1], "per-event outcome flags disagree")
    print(f"PASS {directory}: {count:,} events per engine; timing arithmetic, quantiles, and flags verified")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directories", type=Path, nargs="+")
    args = parser.parse_args()
    try:
        for directory in args.directories:
            validate(directory)
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(1, f"Validation failed: {error}\n")


if __name__ == "__main__":
    main()
