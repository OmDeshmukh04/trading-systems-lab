# M5 implementation experiments

These are measurements of two implementation changes under the same deterministic
synthetic trace. Correctness is a gate: all `EventOutcome` fields, every trade in
order, the complete ordered final snapshot, and total traded quantity must equal
the independent `ReferenceBook` before a run row is saved. The baseline is also
checked against that reference. A state hash is an audit identifier, not the
equality test. `experiments.json` is written only after every run passes.

## Integration and use

`include/Experiments.hpp` exposes:

```cpp
void quant::runExperiments(std::size_t count, std::uint64_t seed,
                          std::size_t repetitions,
                          const std::filesystem::path& directory);

quant::ExperimentRun quant::runCommunicationWorkload(
    const std::vector<quant::InputEvent>& inputs,
    quant::CommunicationVariant variant,
    quant::CommunicationConfig config = {});
```

Compile `src/PooledOrderBook.cpp` and `src/Experiments.cpp`; link the existing
`OrderBook`, `Workload`, `ReferenceBook`, `Threads::Threads`, `readerwriterqueue`,
and nlohmann JSON dependencies. `Json.hpp` supplies `quant::Json`. Define
`QUANT_BUILD_TYPE` and `QUANT_SOURCE_HASH` on the target compiling
`Experiments.cpp`; otherwise its manifest truthfully records `unknown`.
Compile `tests/performance_test.cpp` into the GoogleTest test executable.
The parent owns CMake, the CLI and UI integration.

The integrated CLI command is:

```text
trading_lab experiment --events 10000 --seed 42 --repetitions 5 --out reports/m5-run-001
```

Counts are limited to 1..2,000,000 and repetitions to 5..100. Choose a fresh
directory: the runner refuses to overwrite an existing `experiments.json`.
A failed run may leave raw files, but does not publish a successful summary.
Inputs, retained outcomes and samples have finite memory proportional to event
count. Disk use scales with events times repetitions; trade and state CSVs are
retained as audit evidence. The defaults are intended for exploratory runs.

Each call repeats with fresh books/queues in one process. These repetitions
are **not independent process runs**. To meet the blueprint's separate-process
study design, use the optional standard-library Python launcher:

```text
python scripts/run_experiments.py --executable build/release/trading_lab.exe --events 10000 --seed 42 --repetitions 5 --processes 5 --out reports/m5-process-study
```

Use the executable path without `.exe` on Linux. The launcher keeps all child
reports, commands, and environment/config records, and writes
`experiment_processes.json`. It reports min, max, median and sample standard
deviation across each process's median measurements. This does not manufacture
confidence intervals or treat adjacent events as independent samples.

## Storage comparison

`map_deque_baseline` is the existing ordered-map/deque implementation with scans
within a level for lookup and removal. `fixed_slot_pool` keeps orders in one
fixed-size PMR vector, maintains intrusive previous/next slot indices for each
price FIFO, and has a direct ID-to-slot index. Prices remain ordered maps.
Cancellation unlinks a known slot without scanning or shifting a deque; lookup
uses the direct index. Price selection and removal of empty levels retain
ordered-map costs. Slot reuse does not allocate new order storage.

`PooledOrderBook(capacity = 65536)` supports `submit`, `submitLimit`, `cancel`,
`replace`, `find`, `snapshot`, `top`, depth queries, `liveOrderCount`,
`totalTradedQuantity`, `stateHash` and `invariantViolation`. Price and FIFO
semantics match the baseline: arrival sequence determines FIFO even for
non-monotonic timestamps; every valid replacement loses priority, including a
quantity reduction. Missing replacements return no report before validating
the new fields, matching the baseline. Market and IOC residuals are canceled.
The class is a single-owner book; concurrent book mutation is unsupported.

`PoolExhausted`, derived from `std::length_error`, rejects an operation that
would need another resting slot after projected matching and replacement
removal. The execution report is planned before mutation and the destination
level/index entry is prepared before committing. Validation, bounded slot
exhaustion, and allocation failures during preparation leave orders, FIFO and
traded quantity unchanged; instrumentation counters may change. A full pool
can still process a market/IOC request, reuse a fully filled slot, or replace
an existing order. Exhaustion is not an invalid-input rejection and is not
swallowed by `applyEvent`.

For measured traces, the pool is sized to the maximum live-order count found
in the validated baseline pass (minimum one). This is an offline experimental
sizing rule, not a production capacity estimator. Independent tests exercise
actual exhaustion with smaller capacities.

`resources()` records capacity, live/peak slots, acquisitions/releases,
exhaustions, and slot-buffer bytes. A counting PMR resource tracks allocation
calls and requested bytes for slots, price maps and the ID index. Report-vector
capacity growth is counted separately. The row's `allocations` is measured
operation PMR calls plus report-vector growth; setup counters are separated in
`resources_before` and `resources_after`. Baseline allocation counts are
`null` because they are not instrumented. Map/index nodes and trade vectors
still allocate. Snapshots, runtime, thread stacks, allocator metadata and
harness allocations are excluded: **no zero-total-allocation claim is made**.
PMR requested bytes are not RSS. Planning full reports adds work and can make
the pool slower; the measurements decide whether the candidate is worthwhile.

## Communication comparison

All variants use the unchanged `OrderBook` and identical precomputed events:

| Variant | Execution |
| --- | --- |
| `single_thread` | Caller directly applies every event |
| `bounded_mutex_queue` | Caller produces; one worker consumes through a fixed vector ring under a mutex |
| `moodycamel_spsc` | Same roles through the established ReaderWriterQueue library |

The SPSC implementation is pinned to [readerwriterqueue v1.0.7, commit
8b2176698e9bdaba653cdc20c32b54737a934b47](https://github.com/cameron314/readerwriterqueue/tree/8b2176698e9bdaba653cdc20c32b54737a934b47).
Only `try_enqueue`/`try_dequeue` are used; the allocating `enqueue` is not used.
The constructor reserves enough queue storage before timing. A common atomic
admission counter bounds both threaded variants to 256 entries by default.
The library may allocate additional physical capacity due to its block sizing;
`queue_storage_capacity` reports that actual capacity in entries. Metadata,
padding and stacks are not included in that entry count.

Queue payloads are indices into the same immutable input vector. Both producer
and consumer yield on retry. The producer retries full admissions until they
succeed, keeping original scheduled time: no drops and no overwrite policy.
Sequence checks detect skipped, duplicated or reordered input. Worker errors
are propagated after joining, and failure wakes the producer so it cannot
hang on a full queue.

`backpressure` counts events encountering at least one failed admission;
`backpressure_attempts` counts individual failed attempts. `max_depth` is the
observed high-water mark of admission occupancy, including a brief reservation
before publication and a dequeued entry before its admission is released.
It is not a sampled `size_approx()` or a claim about instantaneous library
occupancy. The same instrumentation and logical capacity apply to both queues.
Single-thread runs have zero queue occupancy and backpressure counters.

`runCommunicationWorkload` permits other finite capacities and fixed intervals
up to 1,000,000 ns, with total schedules at most 30 seconds. Its test option
`prefillBeforeConsumer` keeps the worker gated until the first full-admission
retry (or the end of a short input); production experiments disable this.
Capacity-one and other small-capacity tests therefore prove saturation without
relying on favorable thread scheduling. That API returns unvalidated raw data;
its caller must compare reports and state with an oracle.

## Timing and outputs

Each run uses one `std::chrono::steady_clock` epoch. The default offered load
is a **finite burst** with every event scheduled at zero. There is no finite
steady offered rate to report. Every variant sees the identical schedule.

| Quantity | Definition |
| --- | --- |
| Scheduled | Precomputed intended arrival, never reset after backpressure |
| Start | Immediately before `applyEvent` |
| Finish | Immediately after the result has been stored |
| Service | Finish minus start, including validation and report materialization |
| Queue | Start minus scheduled, including producer delay and bookkeeping |
| Response | Finish minus scheduled, including backpressure |
| Throughput | Serviced requests divided by last finish minus epoch |

Rejected invalid requests and unaffected cancel/replace requests still count
as serviced. `late` counts start later than schedule; the burst normally makes
all events late. Pool exhaustion is a fatal experiment error because its
outcome cannot equal the baseline. Setup, warmup, thread construction/join,
oracle validation, snapshots and output are outside timing. Worker wakeup after
the epoch is inside response/throughput. Finish timestamp and per-event
bookkeeping affect later queue/response measurements. Both direct storage runs
and all communication runs use exactly the same service boundaries.

Before each measured variant, up to 2,000 prefix events run on a disposable
fresh book/queue. Measured books start empty. Storage order alternates;
communication order rotates and reverses; comparison-group order alternates.
Seed and zero-based repeat determine order and `execution_order` records it.
Report writing between variants and uncontrolled cache state remain caveats.

`experiments.json` has `schema_version: 1`, `mode: "measured"`, environment,
config, two comparison objects (`storage`, `communication`) each with a common
boundary and rows, and limitations in `notes`. Each row includes repeat,
events, service and response quantiles, throughput, serviced/rejected/unaffected
counts, backpressure, depth, validated equality, and raw file paths. Quantiles
use nearest rank. No fixed performance claims are embedded.

`inputs.csv` records the exact common workload and the manifest records a
stable numeric-field FNV-1a input hash. Every row has:

- `*_samples.csv`: scheduled/start/finish/service/queue/response, result fields,
  trade count, per-event backpressure attempts.
- `*_trades.csv`: every trade with event and trade indices.
- `*_state.csv`: all live orders in exact snapshot/FIFO order.
- `*_manifest.json`: row, environment, configuration, boundary and validation.

Environment records include OS, compiler, hardware concurrency, clock period,
build type/source hash when provided, and CPU/RAM when available. Missing
metadata stays `unknown`; compiler flags require the saved CMake cache and
compile commands. Affinity, power, virtualization and background work are not
controlled. Windows and shared-machine results are local exploratory evidence,
not isolated native-Linux findings or network/strategy latency. Native Linux
GCC/Clang, ASan/UBSan, and separate ThreadSanitizer CI remain parent verification
responsibilities. A small p99.9 sample has limited tail evidence; the blueprint
calls for at least one million observations per condition for that study.

## Verification

The tests compare reports and snapshots against both baseline and independent
reference after every randomized event, including live targeted cancellations
and replacements. They exercise FIFO, price priority, timestamp independence,
invalid replacements, full pools, slot recycling, IOC/market residuals,
saturation/backpressure, preserved schedules and short-input worker shutdown.
The output test runs five repeats, reopens each manifest and CSV, reconstructs
every trade and final snapshot, and independently compares them with reference
results. Run the parent GoogleTest target with
`--gtest_filter=PooledBook.*:Communication.*:Experiments.*` for this module.

Local verification on 30 September 2026 used Windows, GCC 16.1.0, C++20,
Release/NDEBUG and the parent integration in `build/performance-agent`.
The isolated implementation compilation used `-Wall -Wextra -Wpedantic
-Wconversion -Wshadow` and completed without warnings. All nine module tests
passed, including 16 randomized 2,048-event traces and the capacity-one queue
saturation test. The five-process launcher also completed a 64-event,
five-repeat-per-process smoke study. Those deliberately small runs establish
artifact and control-flow behavior, not useful tail-latency or speedup evidence.
No Linux, ASan/UBSan or ThreadSanitizer execution was performed in this local
verification. The parent runs the full project suite.
