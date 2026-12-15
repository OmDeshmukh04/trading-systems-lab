"""Run independent feed-to-decision processes and retain raw reports."""

import argparse
import json
import os
from pathlib import Path
import platform
import shutil
import statistics
import subprocess
import sys
import time


PERF_EVENTS = ("cycles", "instructions", "branches", "branch-misses", "cache-references", "cache-misses")


def summarize(values):
    return {"median": statistics.median(values), "min": min(values), "max": max(values),
            "sample_stdev": statistics.stdev(values) if len(values) > 1 else None}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", type=Path, required=True)
    parser.add_argument("--events", type=int, default=50000)
    parser.add_argument("--seed", type=int, default=42)
    parser.add_argument("--processes", type=int, default=5)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--perf-stat", action="store_true",
                        help="collect Linux process-wide perf counters, retaining raw output")
    args = parser.parse_args()
    if not 1 <= args.events <= 1_000_000:
        parser.error("events must be between 1 and 1000000")
    if not 5 <= args.processes <= 100:
        parser.error("processes must be between 5 and 100")
    if not 0 <= args.seed < 2**64:
        parser.error("seed must be an unsigned 64-bit integer")
    perf = None
    if args.perf_stat:
        if not sys.platform.startswith("linux"):
            parser.error("--perf-stat is available only on Linux")
        perf = shutil.which("perf")
        if not perf:
            parser.error("--perf-stat requested, but perf was not found on PATH")

    executable = args.executable.resolve(strict=True)
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    process_runs = []
    observed = {name: [] for name in (
        "feed_ingest.p50_ns", "feed_ingest.p99_ns", "book_and_quote_policy.p50_ns",
        "book_and_quote_policy.p99_ns", "risk_reserve_and_release.p50_ns",
        "risk_reserve_and_release.p99_ns", "feed_to_risk.p50_ns", "feed_to_risk.p95_ns",
        "feed_to_risk.p99_ns", "feed_to_risk.p99_9_ns", "feed_to_risk.max_ns",
        "service_capacity_events_per_second_from_sum_of_event_intervals")}
    failures = []

    for index in range(args.processes):
        directory = out / f"process_{index:03d}"
        command = [str(executable), "feed-study", "--events", str(args.events),
                   "--seed", str(args.seed), "--out", str(directory)]
        report_path = directory / "feed_to_decision_report.json"
        stdout_path = out / f"process_{index:03d}.stdout.txt"
        stderr_path = out / f"process_{index:03d}.stderr.txt"
        perf_record = None
        started = time.time()
        if args.perf_stat:
            raw_path = out / f"process_{index:03d}.perf-stat.csv"
            perf_stderr_path = out / f"process_{index:03d}.perf-stat.stderr.txt"
            perf_command = [perf, "stat", "-x,", "--no-big-num", "-e", ",".join(PERF_EVENTS),
                            "-o", str(raw_path), "--", *command]
            result = subprocess.run(perf_command, text=True, capture_output=True, check=False)
            stdout_path.write_text(result.stdout or "", encoding="utf-8")
            stderr_path.write_text(result.stderr or "", encoding="utf-8")
            raw = raw_path.read_text(encoding="utf-8", errors="replace") if raw_path.exists() else ""
            diagnostics = result.stderr or ""
            perf_stderr_path.write_text(diagnostics, encoding="utf-8")
            lowered = (raw + "\n" + diagnostics).lower()
            permission_error = any(word in lowered for word in (
                "permission denied", "not permitted", "operation not permitted", "perf_event_paranoid"))
            reported = [event for event in PERF_EVENTS if any(
                field.strip().strip('"') == event for line in raw.splitlines() if not line.lstrip().startswith("#")
                for field in line.split(","))]
            unsupported = [event for event in PERF_EVENTS if event in lowered and any(
                marker in lowered for marker in ("not supported", "unsupported", "unknown event", "event syntax error"))]
            missing = [event for event in PERF_EVENTS if event not in reported]
            status = ("permission_error" if permission_error else "failed" if result.returncode else
                      "completed_with_counter_gaps" if missing or unsupported else "completed")
            perf_record = {"command": perf_command, "status": status, "return_code": result.returncode,
                           "requested_events": list(PERF_EVENTS), "reported_events": reported,
                           "unsupported_events": unsupported, "events_without_output": missing,
                           "raw_output": str(raw_path), "diagnostics": str(perf_stderr_path),
                           "counter_scope": "whole process, including startup, warmup, sample storage, and report writing"}
            if result.returncode != 0 or permission_error:
                failures.append({"process": index, "status": status, "stdout": str(stdout_path),
                                 "stderr": str(stderr_path), "perf_output": str(raw_path)})
        else:
            result = subprocess.run(command, text=True, capture_output=True, check=False)
            stdout_path.write_text(result.stdout or "", encoding="utf-8")
            stderr_path.write_text(result.stderr or "", encoding="utf-8")
            if result.returncode:
                failures.append({"process": index, "return_code": result.returncode,
                                 "stdout": str(stdout_path), "stderr": str(stderr_path)})

        run = {"process": index, "started_unix_seconds": started, "command": command,
               "return_code": result.returncode, "report": str(report_path),
               "stdout": str(stdout_path), "stderr": str(stderr_path)}
        if perf_record:
            run["perf_stat"] = perf_record
        if report_path.exists():
            with report_path.open(encoding="utf-8") as source:
                report = json.load(source)
            if report.get("schema_version") != 1 or report.get("mode") != "synthetic_feed_to_decision":
                raise RuntimeError(f"unexpected report schema: {report_path}")
            if report["workload"]["measured_events"] != args.events or report["workload"]["seed"] != args.seed:
                raise RuntimeError(f"process did not run the requested trace: {report_path}")
            if not report["validation"]["feed_healthy_at_end"] or report["validation"]["risk_reservations_at_end"]:
                raise RuntimeError(f"feed or risk validation failed: {report_path}")
            metrics = report["results"]
            values = {
                "feed_ingest.p50_ns": metrics["feed_ingest"]["p50_ns"],
                "feed_ingest.p99_ns": metrics["feed_ingest"]["p99_ns"],
                "book_and_quote_policy.p50_ns": metrics["book_and_quote_policy"]["p50_ns"],
                "book_and_quote_policy.p99_ns": metrics["book_and_quote_policy"]["p99_ns"],
                "risk_reserve_and_release.p50_ns": metrics["risk_reserve_and_release"]["p50_ns"],
                "risk_reserve_and_release.p99_ns": metrics["risk_reserve_and_release"]["p99_ns"],
                "feed_to_risk.p50_ns": metrics["feed_to_risk"]["p50_ns"],
                "feed_to_risk.p95_ns": metrics["feed_to_risk"]["p95_ns"],
                "feed_to_risk.p99_ns": metrics["feed_to_risk"]["p99_ns"],
                "feed_to_risk.p99_9_ns": metrics["feed_to_risk"]["p99_9_ns"],
                "feed_to_risk.max_ns": metrics["feed_to_risk"]["max_ns"],
                "service_capacity_events_per_second_from_sum_of_event_intervals":
                    metrics["service_capacity_events_per_second_from_sum_of_event_intervals"],
            }
            for name, value in values.items():
                observed[name].append(value)
            run["environment"] = report["environment"]
            run["workload_hash"] = report["workload"]["update_trace_fnv1a64"]
        else:
            failures.append({"process": index, "report_missing": str(report_path)})
        process_runs.append(run)

    summaries = {name: summarize(values) for name, values in observed.items() if values}
    manifest = {
        "schema_version": 1, "mode": "independent_process_feed_study",
        "host": {"platform": platform.platform(), "processor": platform.processor(),
                 "logical_cpu_count": os.cpu_count()},
        "configuration": {"executable": str(executable), "events_per_process": args.events,
                          "seed": args.seed, "processes": args.processes,
                          "perf_stat_enabled": args.perf_stat},
        "processes": process_runs, "process_level_summaries": summaries, "failures": failures,
        "notes": [
            "The same deterministic generator seed is used in every process; the FNV workload hash is retained per run.",
            "Each process report retains its own raw per-event samples; this manifest summarizes process-level quantiles.",
            "Event samples are temporally adjacent and are not treated as independent process replicates.",
            "Host scheduling, affinity, power policy, virtualization, thermal state, and background load are uncontrolled.",
            "perf counters are whole-process counts, not counters scoped to the measured event interval; startup, warmup, and output writing are included.",
            "Unsupported or absent counter values are listed as gaps; no zero is substituted.",
        ],
    }
    path = out / "feed_study_processes.json"
    with path.open("w", encoding="utf-8") as target:
        json.dump(manifest, target, indent=2)
        target.write("\n")
    print(path)
    if failures:
        raise RuntimeError(f"{len(failures)} of {args.processes} feed-study process(es) failed; inspect {path}")


if __name__ == "__main__":
    main()
