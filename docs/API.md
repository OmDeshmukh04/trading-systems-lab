# Local Laboratory API

This API runs only on `127.0.0.1`. All simulation, ITCH reconstruction,
benchmarking, and Monte Carlo work is offline. It has no live trading, broker,
market-data, cloud, or network execution integration.

## Setup and Launch

From the project directory, using Python 3.12 or newer (verified with 3.14):

```powershell
python -m venv .venv
.venv/Scripts/python.exe -m pip install --only-binary=:all: -r scripts/requirements.txt
$lab = ./scripts/start_lab.ps1
$lab | Select-Object URL, ProcessId, Stdout, Stderr
```

The dependency is pinned to `numpy==2.5.3`. Installation needs a wheel or network
access to PyPI; the running application does not need network access.

The launcher uses the project's `.venv`, starts Python with
`Start-Process -WindowStyle Hidden`, and scans loopback ports 8765 through 8785.
`-Port 8770` starts the scan at 8770. Occupied ports are skipped; an existing
process is never stopped or replaced. The returned object includes `URL`,
`ProcessId`, the process object, and two fresh logs under `reports/` named
`serverstdout-PORT-UUID.log` and `serverstderr-PORT-UUID.log`. Prior logs are not
overwritten. The launcher probes HTTP startup; engine readiness is separate.

Build `build/release/trading_lab.exe` and `ui/dist` through the project's existing
build workflows. This launcher does not build or install anything. A missing
engine still permits analytics; a missing UI returns HTTP 503 for static routes.

Foreground alternative and explicit shutdown of the process you launched:

```powershell
.venv/Scripts/python.exe -B scripts/server.py --port 8765
# For a background process launched above:
Stop-Process -Id $lab.ProcessId
```

The server uses its script location to resolve the project. Its command-line
option is only `--port`; HTTP requests cannot select a binary, shell command,
project root, output directory, or input path.

## HTTP Contract

Use relative `/api/...` URLs from the UI served by this same server. Success
responses are HTTP 200 JSON. Every POST requires UTF-8 `application/json`, an
explicit `Content-Length`, and a JSON object. Use `{}` for replay and defaults.
Unknown configuration fields, duplicate JSON keys, strings in numeric fields,
booleans in numeric fields, NaN, Infinity, and overflowing floats are rejected.

| Method | Route | Request / response |
| --- | --- | --- |
| GET | `/api/health` | `{ready: boolean, version: "1.0.0"}`. `ready` means the fixed release binary exists; it does not validate CLI capabilities or UI availability. |
| GET | `/api/runs` | `{runs: [{id, created_at, mode, seed, event_count, status, summary}]}` sorted newest first. |
| GET | `/api/runs/:id` | The completed simulation's `run.json`, with the server UUID in `run_id`. |
| POST | `/api/runs` | Simulation config; returns and persists `run.json` with `run_id` set to the server UUID. |
| POST | `/api/runs/:id/replay` | `{}`; returns `recovery.json` including `{verified, events, snapshot_event, detail}`. |
| POST | `/api/runs/:id/risk` | `{fee_ticks, slippage_ticks}`; analyzes marked PnL, drawdown, worst-case exposure, downtime, and fixed-inventory shocks. |
| GET | `/api/studies` | `{available: false}` or the latest paired scenario study with `available: true`. |
| POST | `/api/studies` | `{config?, sweep?, seed_count?}`; runs paired strategy, delivery-latency, or feed-fault scenarios through the C++ engine and validates each child run. |
| GET | `/api/protocol` | Latest successful upload/demo result, or invokes `protocol-demo` once if no cached result exists. |
| POST | `/api/protocol` | `{filename: string, base64: string}`; returns the CLI's `protocol.json`. |
| GET | `/api/experiments` | `{available: false}` or `{...Experiment, available: true}`. |
| POST | `/api/experiments` | Experiment config; returns the CLI's `experiments.json` and saves it for subsequent GETs. |
| GET | `/api/analytics` | `{available: false}` or `{...Analytics, available: true}`. |
| POST | `/api/analytics` | Analytics config; returns and persists the result described below. No CLI process is needed. |
| GET / HEAD | `/`, static assets, SPA routes | Files under `ui/dist`; extensionless missing routes fall back to `index.html`. Missing assets return 404; missing UI returns 503. |

Catalog modes are `simulation`, `protocol`, `protocol-demo`, `experiment`,
`analytics`, and `study`. A simulation selector must filter on `mode === "simulation"` and
`status === "completed"`. `GET /api/runs/:id` and replay accept only completed
simulations. `id` is a lowercase UUIDv4; `created_at` is UTC ISO 8601. Protocol
jobs have seed 0 (a catalog sentinel, not a stochastic seed). `event_count` is
the output event-array length when present, requested events for experiments,
and paths for analytics. Status is `running`, `completed`, or `failed`. A process
terminated mid-job may leave `running` metadata; the API does not resume it.

Errors have the UI-compatible shape:

```json
{"error":"rounds must be an integer in [2, 100]","code":"invalid_request"}
```

Status codes: 400 invalid JSON/config/framing, 403 Host/Origin/path rejection,
404 unknown route/run/asset, 405 unsupported method, 408 request timeout,
411 missing length, 413 oversized body/upload, 415 wrong content type,
429 another job is running (`Retry-After: 1`), 502 engine failure or invalid
result, 503 missing/unstartable engine or UI, and 504 engine timeout.
CLI stderr stays in the job directory; arbitrary local diagnostics are not
returned over HTTP.

## Configuration

All fields are optional; omitted fields take the following defaults. Defaults
are filled before cross-field checks, so reducing `max_position` below 5 also
requires reducing `quote_quantity`.

| Simulation field | Type / inclusive range | Default |
| --- | --- | --- |
| `seed` | integer 0..4294967295 | 42 |
| `rounds` | integer 2..100 | 24 |
| `order_latency_ns` | integer 0..1000000 | 500 |
| `feed_latency_ns` | integer 0..1000000 | 800 |
| `report_latency_ns` | integer 0..1000000 | 700 |
| `fault` | `none`, `gap`, `disconnect`, `duplicate`, `all` | `all` |
| `max_position` | integer 1..1000 | 20 |
| `quote_quantity` | integer 1..100 and no greater than `max_position` | 5 |

Scenario studies accept `sweep` values `strategy`, `latency`, or `fault` and
`seed_count` from 1 to 3. Strategy sweeps compare inventory-skew, midpoint, and
microprice quoting. Latency sweeps compare baseline, 100x feed delay, and 100x
report delay (clamped to the configured limit). Fault sweeps compare no fault,
sequence gap, feed disconnect, and duplicate delivery. Every scenario uses the
same seed within its paired group; every child run must pass trace, recovery,
and exposure checks. Studies are limited to 24 rounds per child run.

Experiments accept integer `events` 1..2000000 (default 20000), `seed`
0..4294967295 (default 42), and `repetitions` 5..20 (default 5).
`events * repetitions` cannot exceed 10000000. The API's repetition ceiling is
intentionally tighter than the CLI's 100; the CLI requires at least five.

| Analytics field | Type / inclusive range | Default |
| --- | --- | --- |
| `paths` | integer 1000..1000000 | 50000 |
| `seed` | integer 0..4294967295 | 42 |
| `spot` | finite number 0.000001..1000000000 | 100 |
| `drift` | finite number -1..1, annual rate | 0.05 |
| `volatility` | finite number 0..3, annual volatility | 0.2 |
| `years` | finite number 0..30 | 1 |
| `confidence` | finite number 0.5..0.9999 | 0.99 |
| `position` | finite signed shares -1000000000..1000000000 | 100 |

## Monte Carlo Definitions

For independent standard normal draws `Z` from NumPy's `default_rng(seed)`:

```text
S_T = spot * exp((drift - volatility^2 / 2) * years + volatility * sqrt(years) * Z)
PnL = position * (S_T - spot)
loss = -PnL
E[S_T] = spot * exp(drift * years)
SD[S_T] = E[S_T] * sqrt(expm1(volatility^2 * years))
```

These are terminal-price samples, not discretized price trajectories. Zero
volatility or zero years is computed deterministically. Signed positions are
supported; a short position uses the opposite loss tail. Price and PnL values
use input price units, not simulation ticks or ITCH's 10000 price scale.

For `N` losses sorted ascending and confidence `alpha`, `var_loss` is the value
at one-based rank `ceil(alpha * N)`, with no interpolation or floor at zero.
`expected_shortfall` is the mean of exactly the largest
`ceil((1-alpha) * N)` losses. Ties count as individual observations; this is
not the mean of every observation greater than or equal to VaR. Rank and tail
counts use decimal arithmetic on the supplied confidence's decimal
representation, avoiding an extra tail observation from binary roundoff.
For `N=50000, alpha=0.99`, VaR is rank 49500 and ES averages 500 observations.

```text
{
  schema_version: 1,
  config: {paths, seed, spot, drift, volatility, years, confidence, position},
  summary: {var_loss, expected_shortfall, mean_terminal, analytic_mean,
            stdev_terminal, analytic_stdev, mean_pnl, loss_probability, paths},
  histogram: [{loss, count}],
  convergence: [{paths, mean_terminal, var_loss}],
  notes: [string]
}
```

`stdev_terminal` uses population normalization (`ddof=0`). `loss_probability`
is the fraction with strictly positive losses. Histogram values are centers
of 40 equal-width bins, or one point for identical losses; counts sum to paths.
Convergence uses increasing prefixes of the same seeded sample, ending at all
paths. This is synthetic GBM with no empirical calibration, jumps, liquidity,
costs, or financing. Extreme volatility/horizons produce very heavy tails;
finite samples can miss rare outcomes and differ greatly from analytic moments.
Reproducibility assumes the pinned NumPy version and environment.

NumPy references: [Generator and default_rng](https://numpy.org/doc/stable/reference/random/generator.html),
[quantile conventions](https://numpy.org/doc/stable/reference/generated/numpy.quantile.html),
[pinned package](https://pypi.org/project/numpy/2.5.3/).

## CLI Integration and Files

Only the resolved project binary `build/release/trading_lab.exe` (Windows) or
`build/release/trading_lab` (other platforms) is executed. There is no PATH
lookup. Commands are argument lists with `shell=False`, no stdin, a 120-second
timeout, and `CREATE_NO_WINDOW` on Windows. `subprocess.run` terminates and waits
for the direct child on timeout. The trusted CLI is expected not to spawn children.

Every new job gets `reports/runs/<UUIDv4>/` with `config.json`, `metadata.json`,
the result, and, for CLI jobs, `engine.stdout.log` and `engine.stderr.log`.
Writes to API-owned JSON use a temporary file followed by atomic replacement.
Existing user reports and unrecognized UUID directories are not imported,
changed, or deleted. Only directories carrying the API's metadata marker are
cataloged. Replay targets an existing API-created simulation and lets the CLI
write its `recovery.json`; its logs are appended.

| Operation | Exact argument sequence after the fixed binary | Required result |
| --- | --- | --- |
| Simulation | `simulate --config <UUID-dir>/config.json --out <UUID-dir>` | `run.json`; CLI also supplies `journal.jsonl`, `checkpoint.json`, `initial.json`, `verification.json`, and any recovery artifacts such as `final.json`. |
| Recovery | `recover --input <UUID-dir>` | `recovery.json`: boolean `verified`, nonnegative integer `events` and `snapshot_event`, string `detail`; extra fields pass through. |
| Protocol demo | `protocol-demo --out <UUID-dir>` | `protocol.json` and `fixture.itch`. |
| Protocol upload | `protocol --input <UUID-dir>/upload-<random-UUID>.itch --out <UUID-dir>` | `protocol.json`. |
| Experiments | `experiment --events N --seed N --repetitions N --out <UUID-dir>` | `experiments.json`. |

Successful result files must contain finite JSON objects. `run.json` gets only
its top-level `run_id` normalized to the directory UUID; all other CLI fields
pass through. The checkpoint/journal identity is untouched. Cached results are
the newest completed job of the corresponding mode, including across restarts.
Experiment POSTs create fresh measurements; GET returns the cache.

## Local Security and Limits

Host must be exactly `127.0.0.1:PORT` or `localhost:PORT`. If `Origin` is supplied,
it must equal `http://` plus that exact Host, including the port. `null`, external
origins, duplicate Host/Origin values, and cross-site/same-site fetch metadata
are rejected before job execution. Headerless command-line clients are allowed
when Host is correct. There is no CORS allowlist, preflight support, or cookie
authentication; this protects a local app from browser-origin attacks, not from
programs already running as the same OS user. Use the returned loopback URL,
not a development server on another port, proxy, LAN hostname, or remote origin.

Normal request bodies are at most 64 KiB. Protocol JSON bodies are at most 6 MiB;
strict base64 must decode to 1 byte through 4 MiB. The supplied filename is only
a 1..255-character label, never a path. Uploaded bytes are saved verbatim under
a random name; the C++ parser validates the length-prefixed ITCH content, including
malformed input. Unknown protocol content is never executed.

There is one active compute job per server, at most 16 concurrent HTTP handlers,
and a 10-second socket read timeout. Overlapping compute requests return 429.
Result reads are bounded to 256 MiB for simulation `run.json`, 32 MiB for other
results, and 64 KiB for catalog metadata. The larger simulation limit accommodates
100-round audit traces; an oversized result returns 502 and is cataloged as a
failed job. HTTP JSON serialization is compact. Static serving resolves paths
under `ui/dist`, rejects traversal, Windows device/alternate-stream paths and
escaping symlinks, provides no directory listing, and never serves reports or
source files. Security headers restrict scripts and connections to this origin.

## Verification

```powershell
.venv/Scripts/python.exe -B -m unittest discover -s tests -p 'test_analytics.py' -v
.venv/Scripts/python.exe -B -m unittest discover -s tests -p 'test_server.py' -v
```

The default API suite uses an in-process fake CLI adapter and temporary files,
but sends real HTTP requests to an ephemeral loopback server. It covers origin,
Host, path traversal, framing, size limits, invalid JSON/config, persistence,
command arguments, hidden Windows processes, errors, contention, and caching.
Analytics tests cover analytical moments with Monte Carlo tolerance, exact
rank/tail conventions, deterministic seeds, signed positions, zero volatility,
zero horizon, histogram conservation, and finite boundary results.

After building release, enable the real CLI integration test:

```powershell
$env:QUANT_LAB_INTEGRATION = '1'
try { .venv/Scripts/python.exe -B -m unittest discover -s tests -p 'test_server.py' -v }
finally { Remove-Item Env:QUANT_LAB_INTEGRATION }
```

It exercises default and 100-round simulations, recovery, protocol demo/upload,
experiments, and analytics over HTTP, leaving only newly created UUID reports.
It does not build C++, modify prior user reports, or replace the UI's browser QA.
