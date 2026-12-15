# C++20 Trading Systems Laboratory

My M.Tech project at JSPM University explores how a limit order book behaves under delayed messages, failed processes and competing orders. A C++20 engine runs synthetic scenarios, a Python API exposes the results, and a React dashboard lets you replay each event.

**Start with** [order matching](src/OrderBook.cpp), [the independent reference book](reference/ReferenceBook.cpp) and [the differential test](tests/differential_test.cpp). The test runs 64 seeded workloads of 4,096 commands each and compares the execution reports, book state and traded quantity after each command.

The lab runs locally with synthetic orders and protocol fixtures. It has no exchange or broker connection.

## Run the Application

After the first setup below, run these commands from the repository root in PowerShell.

```powershell
$lab = ./scripts/start_lab.ps1
$lab | Select-Object URL, ProcessId, Stdout, Stderr
# When finished with this particular server:
Stop-Process -Id $lab.ProcessId
```

Open the returned loopback URL, normally http://127.0.0.1:8765. The launcher skips occupied ports through 8785, never replaces another server, and runs hidden. Create a **New run** to populate replay and order views. **Strategy Lab** compares algorithms or delivery stresses with paired seeds and replay links. **Risk** analyzes the selected account path and provides a separate GBM model. **Protocol** reconstructs ITCH fixtures; **Experiments** measures storage/queue variants. Results come from real local jobs, not canned chart data.

### First Setup on Another Windows Machine

Prerequisites on PATH: Python 3.12+, Node.js 22.12+, CMake 3.24+, and a C++20 GCC toolchain. This release was tested using Windows, MSYS2 UCRT64 GCC 16.1.0, CMake 4.4.2, and Python 3.14. Keep the compiler runtime DLL directory on PATH when executing the engine.

```powershell
./scripts/setup.ps1
$lab = ./scripts/start_lab.ps1
$lab.URL
```

Setup creates a project-local Python environment, installs pinned NumPy and npm lockfile dependencies, builds Release, runs CTest, and builds the UI. The build helper uses installed Ninja or installs pinned Ninja into ignored `.tools/`. Initial setup downloads dependencies; normal operation is offline. `setup.ps1 -SkipInstall` reuses installed dependencies.

## Delivered Modules

| Module | Implemented behavior | Main files |
| --- | --- | --- |
| Matching | Integer prices, price/FIFO priority, GTC/IOC/market, partial fills, cancel/replace | `OrderBook`, independent `ReferenceBook` |
| Historical protocol | Nasdaq ITCH S/R/A/F/E/C/X/D/U/H subset, separate reconstruction, strict framing, MoldUDP64 sequencing and recovery fixtures | `Itch.hpp/.cpp`, [protocol contract](docs/PROTOCOL.md) |
| Trading simulation | Deterministic scheduler, delayed feed/orders/reports, OMS, midpoint, inventory-skew and weighted-microprice policies | `TradingEngine.hpp/.cpp` |
| Risk and faults | Exposure reservations, pending-cancel safety, execution deduplication, gap/disconnect gating, reconciliation, drawdown circuit and kill switch | `RiskGateway.hpp/.cpp`, `TradingEngine.cpp` |
| Integrated risk | Event-sampled drawdown, worst-case exposure, time-weighted inventory, feed downtime, cost sensitivity and fixed-inventory shocks | `scripts/run_risk.py` |
| Scenario studies | Three algorithms or baseline/feed/report delay scenarios, one to three paired seeds, validated child runs | `scripts/server.py`, `ui/src/pages/Studies.tsx` |
| Durable recovery | Commit-before-apply journal, checksummed snapshots, exact suffix replay, process restart and full-state comparison | `Persistence.hpp/.cpp`, [recovery contract](docs/RECOVERY.md) |
| Experiments | Map/deque vs fixed-slot pool; single-thread vs bounded mutex vs moodycamel SPSC; full reference agreement, raw timing samples | `Experiments.hpp/.cpp`, [experiment contract](docs/EXPERIMENTS.md) |
| Feed-to-decision study | Deterministic MoldUDP64/ITCH replay through transactional reconstruction, shared microprice quote policy and pre-trade risk; per-stage raw timings and independent-process runner | `FeedStudy.hpp/.cpp`, `QuotePolicy.hpp/.cpp`, [study method](docs/FEED_TO_DECISION_STUDY.md) |
| Analytics | Seeded NumPy terminal GBM, signed-position VaR/ES, histograms, convergence and analytic moment checks | `scripts/analytics.py` |
| Application | Loopback-only validated API, persistent run catalog, replay, book depth, order lifecycle, protocol, experiments, analytics | [API contract](docs/API.md), [UI](ui/README.md) |

Simulation uses a single instrument and price scale 100. ITCH reconstruction uses protocol scale 10,000 and does not invent matching executions. The historical protocol path and synthetic strategy simulator are separate modes, not a historical strategy backtester.

## System Workflow

```text
Synthetic venue -> delayed feed -> local market view -> quote policy
       ^                                      |             |
       |                                      |        pretrade risk
       +---------- delayed order <------------+-------------+
       |
       +-> delayed execution/ack -> OMS -> reservations + cash/position
                                            |
Every scheduled event -> durable journal -> state transition -> audit
                                            |
                                      snapshot + recovery
                                            |
                                  local API -> React debugger

Historical ITCH/Mold fixtures -> strict decoder -> reconstruction book
Matching workloads -> reference validation -> storage/queue experiments
NumPy GBM -> independent offline risk experiment
```

A feed gap blocks approvals, requests cancellation, and keeps exposure reserved until actual acknowledgements or fills arrive. Recovery restores the pending event queue and deduplication state. Replaying a durable run checks full state, not just its hash.

## Verify

```powershell
./scripts/verify.ps1
```

This builds/tests Debug and Release, runs Python tests with actual Release CLI integration, validates raw matching reports, runs UI tests, and produces the UI build. `-SkipBuild` uses existing C++ binaries. The integration tests create additional managed runs under `reports/runs/`.

The [progress ledger](docs/PROGRESS.md) records the exact observed test counts and manual browser checks. Linux sanitizer, thread-sanitizer, and coverage-guided fuzz jobs are configured but have **not** been run on this Windows host.

## Reproduce Research and Recovery

Choose a fresh output directory for each experiment:

```powershell
./build/release/trading_lab.exe simulate --out reports/my-simulation
./build/release/trading_lab.exe recover --input reports/my-simulation

# Deliberately stop after seven committed events, then resume in another process:
./build/release/trading_lab.exe simulate --out reports/my-restart --stop-after 7
./build/release/trading_lab.exe recover --input reports/my-restart

./build/release/trading_lab.exe protocol-demo --out reports/my-protocol
./build/release/trading_lab.exe protocol --input tests/fixtures/itch/demo.itch --out reports/my-itch
./.venv/Scripts/python.exe scripts/run_experiments.py --executable build/release/trading_lab.exe --events 20000 --seed 42 --repetitions 5 --processes 5 --out reports/my-research
./build/release/trading_lab.exe feed-study --events 50000 --seed 42 --out reports/my-feed-study
./.venv/Scripts/python.exe scripts/run_feed_study.py --executable build/release/trading_lab.exe --events 50000 --seed 42 --processes 5 --out reports/my-feed-study-processes
```

Use `trading_lab --help` for the original M1 `demo` and `benchmark` commands. `simulate` and `experiment` refuse existing run files; other CLI tools may overwrite their named output files. The dashboard always uses unique directories.

The original local study (raw logs excluded) covered five process runs, each with five repetitions of five variants on the same 20,000-event trace: **2.5 million timing rows**, not 2.5 million independent market observations. Pool storage was not consistently faster than map/deque; single-thread processing beat both queues on this small synthetic workload. See [implementation and results](docs/Implementation_and_Results.md) for numerical findings and limitations.

Service time is `finish - start`; scheduled response is `finish - scheduled`. Burst arrival times are all zero, so response includes backlog/backpressure. Neither metric is wire-to-wire or live tick-to-order latency. CPU affinity, power policy and background load were uncontrolled. Do not market these results as production latency guarantees.

The feed-to-decision study adds a separate synthetic MoldUDP64/ITCH replay through reconstruction, the simulator's shared quote policy and pre-trade risk. It excludes network and packet delivery. Its transactional feed path copies the book per datagram, which is included in the measurement. See [the study methodology](docs/FEED_TO_DECISION_STUDY.md); Windows evidence is not Linux PMU evidence.

## Linux build

With GCC/Clang, CMake and Ninja installed:

```sh
cmake --preset release
cmake --build --preset release --parallel 4
ctest --preset release
python3 -m venv .venv
.venv/bin/pip install -r scripts/requirements.txt
QUANT_LAB_INTEGRATION=1 .venv/bin/python -m unittest discover -s tests -p 'test_*.py'
npm ci --prefix ui
npm test --prefix ui
npm run build --prefix ui
.venv/bin/python scripts/server.py --port 8765
```

The `sanitized` preset enables ASan+UBSan. Separate `QUANT_THREAD_SANITIZER` and `QUANT_FUZZING` CMake options provide TSan and Clang libFuzzer builds.

## Boundaries That Matter

- No broker/exchange connection, live orders, commercial dataset, colocation, FPGA, kernel bypass or production deployment.
- ITCH support is intentionally partial and fails closed on unsupported messages. Mold sequencing is in-memory fixture-driven, without network sockets or exchange snapshot service.
- GBM and synthetic order flow are uncalibrated. Reported simulation PnL excludes fees, liquidation and market impact; it is not strategy validation.
- Baseline cancellation scans a price level. Pool slots do not eliminate map/index/report allocations; reported allocation counters have a defined limited scope.
- FNV checksums detect ordinary corruption but are not authentication. This is a trusted local recovery model, not an external-exchange exactly-once guarantee.
- Single-session execution deduplication and local reconciliation are not a production OMS/FIX implementation.
- Data races and undefined behavior have not been cleared by a Linux sanitizer run. This remains a visible verification gap.
