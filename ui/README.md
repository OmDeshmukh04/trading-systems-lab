# Trading Systems Lab UI

React/TypeScript visual debugger for the local trading-engine research project.
The UI reads validated API results; it is not a live exchange connection, an
execution gateway, or evidence of production trading performance.

## Run

The Node dependencies in `package-lock.json` must be installed. From this `ui`
directory, the normal commands are:

```powershell
npm ci
npm test
npm run build
```

`npm ci` requires registry access when dependencies are not already cached.
The tests and build themselves do not require network access.

The Python API serves the production bundle in `ui/dist`. After building the
release C++ executable and installing the project's Python requirements, launch
the service from the project root:

```powershell
.\scripts\start_lab.ps1
```

Use the URL returned by the launcher. It tries loopback ports 8765 through 8785
and leaves an existing server alone. See the root README and `docs/API.md` for
engine and Python setup.

For UI development, run `npm run dev` from this directory alongside the API.
Vite's `/api` proxy currently targets `http://127.0.0.1:8765`; when the launcher
chooses another port, align the proxy target before using the development server.
The production bundle served by Python needs no separate proxy.

## Views and Data Boundaries

- **Replay:** observed-feed and venue books, virtual-time cursor, account
  trajectory, event filtering, and order/cause navigation.
- **Orders:** the ledger and lifecycle up to the replay cursor. Pending cancel
  is still open exposure until the relevant acknowledgment.
- **Protocol:** historical ITCH-subset reconstruction, separate from simulated
  matching. Protocol prices use a scale of 10000; simulation prices use 100.
- **Experiments:** measured backend results, including separate service and
  response latency. An unavailable allocation count stays unavailable, not zero.
- **Risk Analytics:** backend model outputs and model assumptions, separate from
  the simulation's actual account trace.

The run picker includes only completed simulation catalog entries. Imported run
JSON is schema-checked in the browser and does not become a persisted server run;
server replay verification is consequently disabled for imported data.
Engine sentinel order ID 0 and cause sequence 0 do not create navigation links.

## Source Map

| File | Responsibility |
| --- | --- |
| `src/contract.ts` | Zod schemas, finite numeric validation, event count and ordering checks |
| `src/api.ts` | Validated HTTP requests, errors, file conversion and export |
| `src/hooks.ts` | Cancelable resource loading and replay state/timers |
| `src/model.ts` | Cursor-bounded order lifecycle, filtering and venue-mid equity |
| `src/App.tsx` | Catalog selection, imports, navigation and replay verification |
| `src/pages/` | Replay, order, protocol, experiment and analytic views |
| `src/components/` | Book display, reusable controls and simulation form |

## Automated Tests

```powershell
npm test
npm run test:watch
npm test -- src/test/app.test.tsx
npm run build
```

Vitest uses jsdom and Testing Library. The existing Vite test configuration loads
`src/test/setup.ts`; that setup cleans up each render and replaces `fetch` with a
rejecting mock so unexpected requests cannot access the network. Tests needing
an API response install explicit per-test mocks.

The suite covers:

- Simulation, protocol, experiment and analytics payload validation, with
  malformed-data and nonfinite-number cases.
- Cumulative depth, venue-mid equity, signed positions, combined event filters,
  and order lifecycle boundaries without future-state leakage.
- HTTP success/error parsing, cancellation propagation, binary file encoding,
  export filename sanitization and temporary URL cleanup.
- Playback speed, pause, end/restart behavior, clamped jumps, run switching and
  timer cleanup; resource retries and stale-response suppression.
- Inspector links, timeline pagination, original-index navigation, transport
  controls, sequence-jump errors and empty traces.
- Simulation-form submission, busy controls, validation errors, bounds and
  cancellation.
- App auto-selection from mixed-mode catalogs, absence of eligible runs,
  refresh preservation of manual selection, and failed-load retry.

Fixtures in `src/test/fixtures.ts` are deliberately synthetic and small. Their
values and verification flags are test inputs, not engine measurements or
claims that an experiment was run. The App selection tests replace the replay
page with a small test component to isolate catalog behavior. Native dialog
opening has a minimal jsdom shim.

These unit/component tests do not establish browser layout, chart rendering,
native focus behavior, real server integration, or engine correctness. Those
require separate browser/API checks and the Python/C++ suites. `npm run build`
also type-checks the test sources before producing the deployable UI bundle.
