"""Launch independent experiment processes, retaining every raw report and manifest."""

import argparse
import json
from pathlib import Path
import re
import shutil
import statistics
import subprocess
import sys
import time


PERF_EVENTS = (
    "cycles",
    "instructions",
    "branches",
    "branch-misses",
    "cache-references",
    "cache-misses",
)


def unsupported_perf_events(raw_output, diagnostics):
    markers = ("not supported", "unsupported", "unknown event", "event syntax error")
    unsupported = set()
    for line in (raw_output + "\n" + diagnostics).splitlines():
        lowered = line.lower()
        if any(marker in lowered for marker in markers):
            for event in PERF_EVENTS:
                if re.search(rf"(?<![a-z0-9_-]){re.escape(event)}(?![a-z0-9_-])", line, re.IGNORECASE):
                    unsupported.add(event)
    return [event for event in PERF_EVENTS if event in unsupported]


def reported_perf_events(raw_output):
    reported = set()
    for line in raw_output.splitlines():
        if line.lstrip().startswith("#"):
            continue
        fields = [field.strip().strip('"') for field in line.split(",")]
        for event in PERF_EVENTS:
            if event in fields:
                reported.add(event)
    return [event for event in PERF_EVENTS if event in reported]


def is_perf_permission_error(raw_output, diagnostics):
    combined = (raw_output + "\n" + diagnostics).lower()
    return any(marker in combined for marker in (
        "permission denied", "no permission", "not permitted", "operation not permitted",
        "access denied", "perf_event_paranoid",
    ))


def write_manifest(path, manifest):
    with path.open("w", encoding="utf-8") as target:
        json.dump(manifest, target, indent=2)
        target.write("\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", type=Path, required=True)
    parser.add_argument("--events", type=int, default=10000)
    parser.add_argument("--seed", type=int, default=42)
    parser.add_argument("--repetitions", type=int, default=5)
    parser.add_argument("--processes", type=int, default=5)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--perf-stat", action="store_true",
                        help="wrap each process with Linux perf stat and retain raw counter output")
    args = parser.parse_args()
    if not 1 <= args.events <= 2_000_000 or not 5 <= args.repetitions <= 100 or not 5 <= args.processes <= 100:
        parser.error("events must be 1..2000000; repetitions and processes must be 5..100")
    if not 0 <= args.seed < 2**64:
        parser.error("seed must be an unsigned 64-bit integer")
    perf_executable = None
    if args.perf_stat:
        if not sys.platform.startswith("linux"):
            parser.error("--perf-stat is available only on Linux")
        perf_executable = shutil.which("perf")
        if perf_executable is None:
            parser.error("--perf-stat requested, but 'perf' was not found on PATH; install Linux perf or omit --perf-stat")
    executable = args.executable.resolve(strict=True)
    args.out.mkdir(parents=True, exist_ok=False)
    runs = []
    by_variant = {}
    perf_failures = []
    missing_report_error = None
    for process_index in range(args.processes):
        directory = (args.out / f"process_{process_index:03d}").resolve()
        command = [str(executable), "experiment", "--events", str(args.events), "--seed", str(args.seed),
                   "--repetitions", str(args.repetitions), "--out", str(directory)]
        report_path = directory / "experiments.json"
        started = time.time()
        perf_record = None
        if args.perf_stat:
            raw_path = (args.out / f"process_{process_index:03d}.perf-stat.txt").resolve()
            diagnostics_path = (args.out / f"process_{process_index:03d}.perf-stat.stderr.txt").resolve()
            perf_command = [perf_executable, "stat", "-x,", "--no-big-num", "-e", ",".join(PERF_EVENTS),
                            "-o", str(raw_path), "--", *command]
            result = subprocess.run(perf_command, check=False, stderr=subprocess.PIPE, text=True)
            diagnostics = result.stderr or ""
            diagnostics_path.write_text(diagnostics, encoding="utf-8")
            if diagnostics:
                sys.stderr.write(diagnostics)
            if not raw_path.exists():
                raw_path.write_text("", encoding="utf-8")
            raw_output = raw_path.read_text(encoding="utf-8", errors="replace")
            unsupported = unsupported_perf_events(raw_output, diagnostics)
            reported = reported_perf_events(raw_output)
            events_without_output = [event for event in PERF_EVENTS if event not in reported]
            permission_error = is_perf_permission_error(raw_output, diagnostics)
            if permission_error:
                status = "permission_error"
            elif result.returncode == 0 and (unsupported or events_without_output):
                status = "completed_with_counter_gaps"
            elif result.returncode == 0:
                status = "completed"
            elif unsupported or events_without_output:
                status = "failed_with_counter_gaps"
            else:
                status = "failed"
            perf_record = {
                "command": perf_command,
                "raw_output": str(raw_path),
                "diagnostics": str(diagnostics_path),
                "requested_events": list(PERF_EVENTS),
                "reported_events": reported,
                "unsupported_events": unsupported,
                "events_without_output": events_without_output,
                "status": status,
                "return_code": result.returncode,
            }
            if result.returncode != 0 or permission_error:
                detail = diagnostics.strip() or raw_output.strip() or "perf stat returned no diagnostic output"
                perf_failures.append({"process": process_index, "status": status,
                                      "return_code": result.returncode, "detail": detail,
                                      "raw_output": str(raw_path), "diagnostics": str(diagnostics_path)})
        else:
            subprocess.run(command, check=True)
        if args.perf_stat and not report_path.exists():
            run = {"process": process_index, "started_unix_seconds": started,
                   "command": command, "report": str(report_path),
                   "report_status": "missing", "perf_stat": perf_record}
            runs.append(run)
            missing_report_error = f"experiment report was not produced: {report_path}"
            break
        with report_path.open(encoding="utf-8") as source:
            report = json.load(source)
        if report["schema_version"] != 1 or report["mode"] != "measured":
            raise RuntimeError("unexpected experiment schema")
        for comparison in report["comparisons"]:
            grouped = {}
            for row in comparison["rows"]:
                if not row["state_equal"] or not row["all_reports_equal"] or row["serviced"] != args.events:
                    raise RuntimeError("unvalidated or incomplete experiment")
                grouped.setdefault(row["variant"], []).append(row)
            for variant, rows in grouped.items():
                key = (comparison["name"], variant)
                medians = {metric: statistics.median(row[metric] for row in rows)
                           for metric in ("service_p50_ns", "service_p99_ns", "response_p99_ns", "throughput")}
                by_variant.setdefault(key, []).append({"process": process_index, **medians})
        run = {"process": process_index, "started_unix_seconds": started,
               "command": command, "report": str(report_path),
               "environment": report["environment"], "config": report["config"]}
        if args.perf_stat:
            run["perf_stat"] = perf_record
        runs.append(run)
    dispersion = []
    for (comparison, variant), samples in by_variant.items():
        metrics = {}
        for metric in ("service_p50_ns", "service_p99_ns", "response_p99_ns", "throughput"):
            values = [sample[metric] for sample in samples]
            metrics[metric] = {"median": statistics.median(values), "min": min(values), "max": max(values),
                               "sample_stdev": statistics.stdev(values) if len(values) > 1 else None}
        dispersion.append({"comparison": comparison, "variant": variant, "process_medians": samples,
                           "dispersion_across_process_medians": metrics})
    manifest = {"schema_version": 1, "mode": "measured", "processes": runs, "comparisons": dispersion,
                "notes": ["Separate sequential child processes use the identical seed and trace.",
                          "Within each process the runner alternates variant order and uses fresh books/queues.",
                          "Dispersion is over process medians; event samples are not pooled into independent observations.",
                          "Process separation does not control affinity, power, background load or machine isolation."]}
    if args.perf_stat:
        manifest["perf_stat"] = {"enabled": True, "events": list(PERF_EVENTS),
                                 "output_format": "raw perf stat output with comma delimiter",
                                 "unsupported_events_policy": "reported per process; no counter value is substituted",
                                 "missing_events_policy": "events without output are listed per process; no zero is substituted"}
    if missing_report_error:
        manifest["notes"].append("The run stopped because a process did not produce a report; comparisons may be incomplete.")
    manifest_path = args.out / "experiment_processes.json"
    write_manifest(manifest_path, manifest)
    print(manifest_path)
    if missing_report_error:
        if perf_failures:
            first = perf_failures[0]
            reason = "perf permission denied" if first["status"] == "permission_error" else "perf stat failed"
            raise RuntimeError(f"{reason} for process {first['process']} (exit {first['return_code']}); "
                               f"{missing_report_error}; see {first['raw_output']} and {first['diagnostics']}; "
                               f"manifest: {manifest_path}. Check perf_event permissions or omit --perf-stat.")
        raise RuntimeError(missing_report_error)
    if perf_failures:
        first = perf_failures[0]
        reason = "perf permission denied" if first["status"] == "permission_error" else "perf stat failed"
        raise RuntimeError(f"{reason} for process {first['process']} (exit {first['return_code']}); "
                           f"see {first['raw_output']} and {first['diagnostics']}; manifest: {manifest_path}. "
                           "Check perf_event permissions or omit --perf-stat.")


if __name__ == "__main__":
    main()
