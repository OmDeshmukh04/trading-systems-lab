# Synthetic Feed-to-Decision Study

This study adds an end-to-end software replay measurement to the existing matching and queue experiments. It passes deterministic, generated MoldUDP64 datagrams through the production feed decoder, sequence checks, ITCH decoder, reconstructed book, the same pure quote policy used by `TradingEngine`, and pre-trade risk reservation. The feed path remains separate from the synthetic venue simulator.

## Run it

One process, useful while developing:

```powershell
./build/release/trading_lab.exe feed-study --events 50000 --seed 42 --out reports/feed-study/local
```

Five sequential independent processes with retained raw samples and a process-level summary:

```powershell
./.venv/Scripts/python.exe scripts/run_feed_study.py --executable build/release/trading_lab.exe --events 50000 --seed 42 --processes 5 --out reports/feed-study/process-study
```

Native Linux run with optional PMU counters:

```sh
cmake --preset release
cmake --build --preset release --parallel 4
python3 scripts/run_feed_study.py --executable build/release/trading_lab --events 50000 --seed 42 --processes 5 --perf-stat --out reports/feed-study/linux-process-study
```

`--perf-stat` requests cycles, instructions, branches, branch misses, cache references, and cache misses. It requires Linux `perf` and permission to access performance counters. The runner retains raw `perf` output and reports missing/unsupported events as gaps. It does not substitute zero. Counters cover the whole process, including startup, warmup, and report writing; they are not isolated to the measured event loop.

Each C++ run writes `feed_to_decision_report.json` and `feed_to_decision_samples.csv`. The process runner retains each child report and adds `feed_study_processes.json`, stdout/stderr, and (when requested) raw counter files. It validates that all processes used the requested seed/event count and ended with a healthy feed and no risk reservations.

## Workload and boundaries

The workload bootstraps one synthetic ITCH session with one instrument and two resting orders. Each measured datagram deletes and replaces the bid and ask, keeping the live book at two orders. A fixed SplitMix64 generator derives prices and displayed sizes from the seed and event index. Each run performs 1,000 warmup updates, then records up to 1,000,000 measured updates. The report stores an FNV-1a hash over the generated measured datagrams, source hash, compiler/build metadata, seed, event count, stage quantiles, and raw samples.

| Stage | Included work |
| --- | --- |
| Feed ingest | MoldUDP64 framing, sequence handling, transactional book copy, ITCH decode, and four book mutations |
| Book and quote policy | Reconstructed top-level aggregation and the shared microprice/inventory-skew quote calculation |
| Risk | Reserve both quote sides, then locally acknowledge cancellation to return risk state to zero |
| Feed-to-risk | One monotonic-clock interval from just before ingest through risk-reservation cleanup |

Packet generation/input delivery, sockets, kernel/network handling, exchange response, startup/warmup, and file writing are outside the event interval. `steady_clock` reads bracket each stage and the total path, so clock instrumentation is inside the measurement. Quantiles use nearest rank. The reported event service capacity is measured events divided by the sum of measured event intervals; it does not represent a networked system's sustained throughput.

The feed currently copies the reconstruction book to validate each datagram transactionally before publishing it. That cost is intentionally included because it is the implementation under study. The quote stage aggregates book levels from the reconstructed order map. Those design choices make this a useful integration baseline and expose concrete optimization targets; they are not claims of a production-optimized feed handler.

## Interpreting results

Read the per-process p50/p95/p99/p99.9 and maximum beside process-level medians/ranges, then inspect the retained raw samples. A single run's many adjacent events are not independent replicates. The generated two-sided book is controlled and very small; it does not measure large-book scaling, burst loss, packet capture, exchange-to-strategy latency, order-entry latency, market impact, strategy profitability, or production HFT performance. Host affinity, power state, thermal conditions, virtualization, and background work are not controlled.

The current development host is Windows and has no installed WSL distribution. Its local feed-study numbers are Windows software-replay evidence only. The Linux runner and counter path are provided for a later native Linux run; no Linux counter result is claimed until that run actually occurs.
