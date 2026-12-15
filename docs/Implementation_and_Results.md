# Trading Systems Laboratory Implementation and Results

Om Deshmukh

M.Tech Computer Science and Engineering, JSPM University Pune

Implementation addendum dated 1 October 2026

## Project outcome

The project implements a local C++20 laboratory for studying order-book correctness, delayed order lifecycles, fault recovery and implementation performance. A Python service exposes the compiled engine and a separate Monte Carlo module to a React dashboard. It is an offline research system with an inspectable event history, not a broker connection or a production HFT system.

The central result is a reproducible correctness and measurement workflow. The baseline book, fixed-slot candidate and communication variants must agree with an independent reference on every execution report and the complete final state before the experiment publishes a successful result. Recovery also compares complete state and audit history, rather than accepting a matching hash alone.

The recorded Windows study does not establish a general speed advantage for the fixed-slot candidate. The single-thread communication baseline has the highest median throughput on this short synthetic burst. These negative results are useful: a plausible optimization needs measurement at an explicitly defined boundary, with correctness held constant.

### Implemented scope

- Price-time matching with limit, market and IOC behavior, cancellation and replacement.
- Separate delayed venue and local market states, strategy, OMS, conservative risk reservations and fault injection.
- Committed event journal, complete checkpoints, replay verification and continuation across a process boundary.
- A declared Nasdaq ITCH subset and independent displayed-order reconstruction, plus an offline MoldUDP64 sequencing API.
- Storage and communication experiments with raw observations, manifests and independent-process summaries.
- Replay and order inspection, protocol replay, experiment controls and synthetic GBM risk analytics in the local dashboard.

This document supplements the preserved system-design blueprint and research proposal. The primary evidence is the repository implementation, module contracts and saved reports. Measured results come from the 30 September 2026 study in reports/research-v1; validation evidence is dated separately where it occurred on 1 October 2026.

## Implemented architecture

The C++ engine owns simulation state and event ordering. The UI never matches orders and the HTTP service never substitutes JavaScript calculations for engine results. Each simulation models one instrument, one venue and one local session. Historical reconstruction is a separate mode and does not feed a live strategy in this release.

[Implemented simulation and control architecture](diagrams/architecture.mmd)

### Ownership and interfaces

| Component | Responsibility | Principal implementation |
| --- | --- | --- |
| Matching and oracle | Production baseline and independent behavioral comparison | OrderBook.cpp and reference/ReferenceBook.cpp |
| Trading engine | Serializable event queue, venue, local market view and OMS | TradingEngine.cpp and RiskGateway.cpp |
| Persistence | Journal framing, commit, checksum chain and snapshots | Persistence.cpp and StateCodec.hpp |
| Protocol | Byte decoding and separate reconstruction state | Itch.cpp and Itch.hpp |
| Experiments | Fixed-slot book and controlled queue comparisons | PooledOrderBook.cpp and Experiments.cpp |
| Control service | Loopback HTTP, bounded jobs and result storage | scripts/server.py and scripts/analytics.py |
| Dashboard | Typed result validation and interactive inspection | ui/src and schema_version 1 contracts |

Simulation, historical reconstruction and performance experiments have different semantics. Simulation times are configured virtual nanoseconds. Experiments measure the host monotonic clock. ITCH prices use 1/10000 currency units; the simulation display uses scale 100. Analytics use the price units supplied by the user. These quantities must not be mixed.

## Event workflow and order safety

The simulator schedules external flow from a seeded generator before execution begins. Pending events contain delivery time, an increasing acceptance serial, event kind, payload and causal audit sequence. The pair of delivery time and serial breaks ties deterministically. Serializing this queue preserves pending work across restart without relying on opaque callbacks or later random draws.

[Delayed trading event workflow](diagrams/workflow.mmd)

### Trading decisions

A venue update captures state at publication and reaches the local market view after the configured feed delay. The quote policy reads only this delivered view. It uses midpoint and bounded linear inventory skew, with a simple tick collar. The implementation is a teaching policy; it does not reproduce the full Avellaneda and Stoikov model or claim an estimated alpha signal.

Risk admission checks order size, notional, worst-case position, data health and a latched kill switch. Approved intents reserve exposure before venue delivery. Buy and sell reservations are separate, so opposing open orders cannot artificially cancel each other's worst-case exposure.

### Lifecycle and failures

OMS states include PendingNew, Live, PartiallyFilled, PendingCancel, Filled, Canceled, Rejected and Unknown. A fill can arrive before its new-order acknowledgement. A later acknowledgement must preserve that fill. Cancellation retains reservation until an acknowledgement or execution resolves it. A disconnect leaves uncertain orders Unknown and preserves conservative exposure.

Gap, duplicate and disconnect scenarios exercise blocking and reconciliation. Reconnection consults the simulated venue's execution ledger and remaining orders, applies missing fills idempotently, and resolves outstanding quantities. Reused execution IDs with different payloads fail. The kill switch blocks new admission while cancellation acknowledgements resolve exposure.

Account marking uses cash plus inventory at the delivered midpoint. The scenario has zero fees and can end with inventory. Neither positive marked PnL nor successful replay demonstrates a profitable, executable trading strategy.

## Historical protocol reconstruction

The protocol module reconstructs published displayed orders independently of matching. A crossed add stays crossed until the feed explicitly changes it; the module does not invent trades. Strict big-endian parsing, exact payload lengths, six-byte timestamps and integer price scaling make the binary contract testable against literal byte fixtures.

| ITCH types | Applied meaning | Important boundary |
| --- | --- | --- |
| S and R | Session events and instrument directory | Session and symbol identity checks |
| A and F | Displayed order add, with optional attribution | Unique order references within a session |
| E and C | Published executions | C retains its explicit execution price |
| X and D | Quantity reduction and deletion | No reduction beyond remaining quantity |
| U and H | Replacement and instrument trading state | Replacement preserves side and instrument |

Unknown types fail closed. Full ITCH, non-displayed/cross/broken trade processing, compressed day files and real captures remain outside the implemented subset. The replay UI accepts standard two-byte length-prefixed offline records and limits replay to 5,000 messages. The CLI library has separately documented bounds.

### Transport sequencing API

MoldUDP64 parsing validates the ten-byte session, sequence, count and block lengths. A feed object ignores already-applied sequence prefixes and applies a new contiguous suffix transactionally. An ahead-of-sequence packet raises a high-water boundary but is discarded. Recovery therefore needs the missing prefix and all discarded messages through that boundary. The module generates request bytes but opens no socket and sends no request.

Feed continuity and session/instrument trading permission are distinct gates. A heartbeat can reveal missing messages. A session mismatch latches a fault. An end marker never silently re-enables trading. This API is not wired into the simulation risk gateway; the simulator has its own synthetic feed and disconnect scenarios.

The saved fixture replay contains 17 messages, two remaining orders and 40 executed displayed shares. That count is reconstruction evidence, not consolidated market volume. Tests cover all truncation prefixes, invalid fields, unknown references, multiple instruments, duplicate overlap, gap recovery and transactional rejection. The deterministic corpus smoke runner is not coverage-guided fuzzing.

## Journal checkpoints and recovery

Every scheduled event enters journal.jsonl and receives a commit request before the engine applies it. The implementation flushes the C buffer and calls _commit on Windows or fsync on POSIX. This contract assumes the operating system and storage honor these requests. It does not demonstrate durability under uncontrolled power loss.

[Checkpoint and journal recovery workflow](diagrams/recovery.mmd)

### Persisted state

initial.json supplies versioned startup state. checkpoint.json contains the applied event boundary and checksum, venue book, local market view, OMS, exposure, cash and position, execution deduplication ledger, pending events, counters and audit prefix. Snapshots use a committed temporary file followed by replacement. final.json stores completed state, while run.json supplies the dashboard trace.

The journal uses a chained FNV-1a 64-bit checksum. This detects accidental corruption and boundary changes; it is not authentication or a cryptographic signature. Recovery validates schema, run identity, record order and the expected scheduler event. It replays committed events after the checkpoint, then resumes pending work. Complete state and audit must equal a fresh deterministic run; an existing final.json is also compared in full.

### Recorded restart evidence

The saved restart-release run stopped at event 7 and started a new recovery process. Its recovery.json reports 7 recorded events, 456 resumed events, 463 total events, snapshot event 7, no truncated tail and verified true. This is an orderly process-boundary restart with pending work, not a simulated operating-system crash.

Strict recovery rejects an unterminated tail or a corrupt committed record. A library inspection option can report a valid prefix, but the UI does not silently repair a torn journal or continue it. Single-writer local recovery also cannot establish exactly-once submission to an external venue; a real gateway would need venue reconciliation for uncertain sends.

## Dashboard and local control service

The React and TypeScript dashboard is a control and inspection surface for saved engine output. It validates schema-versioned JSON rather than treating arbitrary files as trusted state. A simulation selector filters completed simulation runs from a catalog that also contains protocol, experiment and analytics jobs.

| View | Available workflow | Evidence boundary |
| --- | --- | --- |
| Replay | Create run, step or play events, inspect causes, compare local and venue depth, import and export JSON | Virtual event trace, not live market data |
| Orders | Select an order, inspect state transitions and jump to associated events | OMS history for the selected run |
| Protocol | Replay fixture or upload supported binary input | Independent historical reconstruction |
| Experiments | Start measurements and inspect returned comparison rows | Host timing under the recorded environment |
| Risk Analytics | Configure seeded GBM samples, view loss distribution and convergence | Synthetic model with explicit assumptions |

Replay verification is available for server-owned simulations with their persisted journal and checkpoint. Importing run.json permits inspection, but a standalone imported trace does not include all recovery evidence and cannot invoke server recovery as if it did.

### API and execution boundary

The standard-library Python service binds to 127.0.0.1 and serves ui/dist from the same origin. POST /api/runs starts a simulation. POST /api/runs/:id/replay invokes recovery. Protocol, experiments and analytics have separate routes. Each job receives a managed UUID directory under reports/runs with configuration, metadata, logs and results.

The server invokes only the fixed release binary using an argument list without a shell. It bounds requests, results, concurrent handlers and compute work. A single compute job runs at a time. Host and Origin checks, strict JSON parsing, timeouts and static-path validation reduce local browser-origin attack exposure. Programs already running as the same OS user remain outside that boundary.

The launcher selects a free loopback port from 8765 through 8785 and returns the actual URL and process ID. It does not build dependencies. The API health ready flag means the release executable exists, not that all modules, UI behavior or security have passed verification. Browser checks and automated tests are separate evidence.

## Synthetic risk analytics

The NumPy module samples terminal geometric Brownian motion prices. It is separate from the tick-based trading simulation and does not estimate risk from a historical market dataset. The inputs are spot price, annual drift, annual volatility, horizon in years, signed position, sample count, confidence and seed.

```text
S_T = S_0 * exp((mu - sigma^2 / 2) * T + sigma * sqrt(T) * Z)
Z is a standard normal draw
PnL = position * (S_T - S_0)
loss = -PnL
E[S_T] = S_0 * exp(mu * T)
SD[S_T] = E[S_T] * sqrt(expm1(sigma^2 * T))
```

These are terminal samples, not discretized trajectories. Zero volatility or zero horizon has a deterministic result. A negative position reverses the relevant loss tail. Prices and PnL use input price units; no simulation or ITCH tick conversion applies.

### Tail conventions

For N losses sorted ascending and confidence alpha, VaR is the observation at one-based rank ceil(alpha times N). There is no interpolation and no floor at zero. Expected shortfall is the mean of exactly the largest ceil((1 minus alpha) times N) losses. Tied observations count individually. Decimal rank calculations avoid adding an observation because of binary rounding.

At N = 50,000 and alpha = 0.99, VaR uses rank 49,500 and expected shortfall averages the largest 500 losses. The loss histogram conserves the sample count. Convergence points use growing prefixes of the same seeded sample and are therefore related observations, not independent replications.

### Model checks and limitations

Tests compare sample moments with analytic moments using Monte Carlo tolerances, check deterministic seeds and limiting cases, and cover signed positions and boundary parameters. Extreme volatility and horizon can create heavy tails that finite samples miss. Analytical comparison diagnoses behavior; it does not make an uncalibrated model financially reliable.

The module excludes jumps, changing volatility, transaction costs, liquidity, financing and portfolio dependence. Its output supports numerical learning and interface validation. It is not an investment recommendation, a regulatory capital model or a guarantee about future losses. Reproducibility depends on the pinned NumPy version and the execution environment.

## Experimental design

RQ1 asks whether fixed-slot order storage improves measured behavior while preserving matching semantics. RQ2 asks what a bounded queue and producer-consumer handoff add relative to direct execution. RQ3 asks whether deterministic persisted recovery preserves the complete local trading state after an interrupted process. The first two questions use measured host timings; the third uses state equivalence and fault tests.

| Study dimension | Recorded configuration |
| --- | --- |
| Input | 20,000 synthetic mixed events, including invalid requests, seed 42 |
| Replication | Five separate sequential processes, five repeats per variant in each process |
| Variants | Two storage variants and three communication variants |
| Warmup | 2,000 prefix events per variant and repeat on disposable state |
| Arrival model | Finite burst, all events scheduled at epoch zero |
| Queue and pool | Logical queue capacity 256, pool capacity 372 from validated peak live orders |
| Environment | Windows, GCC 16.1.0, Release, 14 reported hardware threads |

All variants receive the same precomputed trace and schedule. Storage ordering alternates; communication ordering rotates and reverses. Each repeat creates fresh state. The independent ReferenceBook checks every outcome and trade in order, the complete ordered snapshot and total traded quantity before a successful summary is written. Invalid and unaffected requests still count as serviced.

### Timing boundary

Service is finish minus start around applyEvent and report materialization. Response is finish minus scheduled arrival, including backlog, admission retries and producer delay. Throughput is serviced requests divided by the elapsed time from epoch to final finish. Setup, warmup, oracle checks and file output are outside timing. Worker wakeup, clocks and intervening bookkeeping can still influence observations.

The study contains 2,500,000 event measurements in total, but only 500,000 per variant and one underlying trace. Those observations are dependent. The aggregate summarizes medians within each process, then reports their median and dispersion across five processes. It does not pool events into independent samples or establish a p99.9 confidence interval.

CPU affinity, power policy and background load were uncontrolled. The host was not isolated; RAM and virtualization metadata are unknown. The reported CPU identifier is Intel64 Family 6 Model 197 Stepping 2, GenuineIntel. These are exploratory local measurements, not production network latency or isolated Linux results.

## Measured results and interpretation

The following values are medians across the five process medians in reports/research-v1/experiment_processes.json. Service p99 uses microseconds, response p99 uses milliseconds, and throughput uses millions of serviced requests per second. The two comparison groups have separate repeated runs even when they use the same baseline book.

| Group and variant | Service p99 us | Response p99 ms | Throughput M per s | Throughput range M per s |
| --- | --- | --- | --- | --- |
| Storage baseline | 1.4 | 4.2180 | 4.688 | 4.475 to 4.856 |
| Fixed slot pool | 1.3 | 4.2758 | 4.634 | 4.346 to 4.938 |
| Communication direct | 1.3 | 4.0524 | 4.882 | 4.457 to 5.008 |
| Bounded mutex queue | 1.6 | 10.1763 | 1.958 | 1.771 to 1.980 |
| Moodycamel SPSC | 1.5 | 5.4330 | 3.647 | 3.138 to 3.871 |

### Storage finding

The pool's service p99 is slightly lower in this aggregation, but its median throughput is about 1.2 percent lower and its response p99 is slightly higher. The throughput ranges overlap. This study therefore does not support a general pool speedup. Direct slot lookup reduces a particular cancellation cost, but price maps, index nodes and execution-report preparation retain costs that can offset it.

Allocation accounting is deliberately limited. The pool records operation PMR calls and report-vector growth; baseline allocation counts are null because the baseline is not instrumented. Requested allocator bytes are not resident memory. These measurements do not demonstrate zero allocations or an apples-to-apples total allocation reduction.

### Communication finding

SPSC median throughput exceeds the mutex queue by about 86 percent, but remains about 25 percent below direct execution. The mutex result is about 60 percent below direct execution. Both queued variants have higher response p99. This is consistent with handoff and scheduling overhead dominating small per-event work, but the experiment does not isolate each causal component.

Response p99 reaches milliseconds because all requests share a zero scheduled time and accumulate finite-burst backlog. It is not comparable to a service p99 in microseconds or to a steady-state network round trip. One workload, a shared Windows host and clock/bookkeeping overhead limit generalization. No statistical significance or industry latency target is claimed.

The benchmark source fingerprint is 42ba0dbf28433aab4c35b0fcf426d6c4fda3f3265ecd56117598249359294e66. The manifest records compiler flags as not captured; consult the saved CMake cache and compile commands when reproducing the build. Future code changes require a new run and a new result identity.

## Validation and reproduction

The dated evidence supports specific local claims. On 1 October 2026, final Debug and Release CTest builds each completed 77 of 77 checks, including an additional independent Mold recovery test. The Python suite, with real CLI integration enabled, completed 26 of 26 tests in approximately 25.3 seconds with no skips. It exercised default and maximum 100-round simulations, recovery, protocol fixture upload, experiments and analytics over HTTP. The dashboard production build completed. Browser verification created a 463-event default run and verified its persisted replay; broader browser QA remains a separate handoff record.

The browser's default scenario ended with position -9, cash 90,182 ticks, marked PnL 182 ticks and zero buy/sell reservations. These are deterministic synthetic trace values, not financial performance evidence. The added test did not change the C++ implementation used for the saved research-v1 benchmark fingerprint.

### Coverage and unverified areas

Matching tests include FIFO and price priority, replacement semantics and randomized differential comparison. Protocol tests cover malformed byte streams and transport state. Persistence tests cover boundaries, corruption and restored state. Performance tests validate outcomes and output artifacts, including saturated bounded queues. Python tests cover API contracts, request rejection, job handling and numerical conventions.

Native Linux sanitizers, ThreadSanitizer and coverage-guided libFuzzer were not run for this evidence set. A deterministic corpus runner does not replace them. No real exchange capture, socket recovery, external venue or uncontrolled power-loss experiment has been validated. Test counts describe executed checks, not complete correctness or security proof.

### Reproducible commands

Run these from the repository root in PowerShell. Use a new output directory each time. Build scripts also run CTest; consult README.md and module contracts for dependency setup.

```powershell
.\scripts\build.ps1 -Preset release
.\scripts\build.ps1 -Preset debug
$env:QUANT_LAB_INTEGRATION = '1'
.\.venv\Scripts\python.exe -B -m unittest discover -s tests -p 'test_*.py' -v
Remove-Item Env:QUANT_LAB_INTEGRATION
npm --prefix ui run build
.\build\release\trading_lab.exe simulate --out reports/restart-new --stop-after 7
.\build\release\trading_lab.exe recover --input reports/restart-new
.\.venv\Scripts\python.exe scripts/run_experiments.py `
  --executable build/release/trading_lab.exe --events 20000 --seed 42 `
  --repetitions 5 --processes 5 --out reports/research-new
.\scripts\start_lab.ps1
```

Retain configurations, all process reports, raw sample/trade/state CSVs, manifests and the exact binary or source fingerprint. Comparing only screenshots or headline medians loses the evidence needed to explain a regression. Server-created results live in reports/runs; the saved research-v1 study is a separate CLI research artifact.

## Conclusions and evidence map

The implemented contribution is a reproducible local laboratory that links matching semantics, delayed lifecycle behavior, recoverable state and controlled implementation experiments. It makes the timing boundary and correctness oracle explicit. It does not claim a new market-making theory, a novel exchange protocol, guaranteed trading profit or production readiness.

The strongest next study would run the same correctness gates on an isolated native Linux host, record exact build flags and hardware settings, and repeat across seeds, order mixes, book depths and arrival schedules. Allocation accounting should cover both candidates before comparing total memory behavior. Steady arrivals and controlled bursts would distinguish service cost from backlog. Coverage-guided fuzzing, sanitizers and power-failure testing need their own evidence before any stronger reliability claim.

### Repository evidence

| Evidence | What it supports |
| --- | --- |
| docs/RECOVERY.md and docs/PROTOCOL.md | Exact recovery and binary protocol contracts |
| docs/EXPERIMENTS.md and docs/API.md | Measurement boundaries, API limits and analytics conventions |
| reports/research-v1/experiment_processes.json | Five-process aggregate and environment records |
| reports/research-v1/process_000 through process_004 | Raw samples, trades, states and manifests |
| reports/restart-release/recovery.json | Recorded 7-event stop and 456-event continuation |
| tests and build/release/Testing/Temporary | Executable checks and local CTest evidence |

### Selected references

[1] Nasdaq. TotalView ITCH 5.0 specification. Protocol contract referenced by docs/PROTOCOL.md. https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/NQTVITCHSpecification.pdf

[2] Nasdaq. MoldUDP64 V1.00 specification. Offline transport framing and sequencing reference. https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/moldudp64.pdf

[3] Cameron Desrochers. ReaderWriterQueue v1.0.7, pinned commit 8b2176698e9bdaba653cdc20c32b54737a934b47. https://github.com/cameron314/readerwriterqueue/tree/8b2176698e9bdaba653cdc20c32b54737a934b47

[4] NumPy. Generator and default_rng documentation. The project pins NumPy 2.5.3. https://numpy.org/doc/stable/reference/random/generator.html

The original proposal contains the academic literature survey, including ABIDES, ABIDES Gym, Avellaneda and Stoikov, and Cont et al. Those works motivate the design; this implementation does not claim equivalence to their complete models or validation studies.
