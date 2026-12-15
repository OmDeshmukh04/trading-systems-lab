# Deterministic Simulation and Recovery

## Two Different Clocks

The trading simulator uses virtual nanoseconds. `order_latency_ns`, `feed_latency_ns`, and `report_latency_ns` are configurable delivery assumptions, not measured exchange latencies. The experiment harness separately uses the host monotonic clock and records measured nanoseconds. Never combine these values in a performance claim.

The simulation has a venue book and a distinct local market view. Feed messages capture venue state at publication and arrive later; strategy decisions only read delivered local state. External order flow is seeded and scheduled before execution. No future random number generation is needed after startup, so the initial serialized event queue contains the complete external input plan.

Equal-time events are ordered by a monotonically increasing acceptance serial. An event contains its delivery time, serial, kind, data and causal audit sequence. Pending events are data, not opaque callbacks, and therefore survive checkpoints.

## Order Lifecycle

The engine records PendingNew, Live, PartiallyFilled, PendingCancel, Filled, Canceled, Rejected and Unknown states. An approved intent reserves quantity before an order is scheduled for delivery to the venue. Venue acknowledgements and executions use the separately configured report delay. A fill arriving before the new acknowledgement is valid and does not get overwritten by that acknowledgement.

Cancellation retains exposure until the cancel acknowledgement or an execution resolves it. A disconnection marks unresolved orders Unknown without releasing their reservations. Reconnection obtains the simulated venue's execution ledger and live orders, applies missing fills idempotently, checks remaining quantity, and resolves orders absent at the reconciliation boundary.

All strategy IDs are unique within the one local session. Execution IDs are monotonic within that session and duplicate payloads have no repeated cash/position effect. Conflicting reuse is an error. This is not a multi-session exchange gateway.

The quote policy uses midpoint and a bounded linear inventory skew. A simple tick collar, size/notional limits, separate worst-case buy/sell reservations, feed health and a latched kill switch gate admission. P&L is cash plus inventory marked at the delivered local midpoint; costs are zero and inventory need not be liquidated at shutdown.

## Fault Scenarios

| Scenario | Behavior |
| --- | --- |
| Feed gap | Drop one published update; the next discontinuity blocks new approvals and requests cancellation/recovery |
| Duplicate feed | Ignore sequences below the installed boundary |
| Duplicate fill | Validate the execution identity and payload, then skip its financial effect |
| Disconnect | Lose delivery of reports, retain venue state and conservative client exposure |
| Reconnect | Reconcile venue executions and outstanding orders before resuming |
| Kill switch | Latch new-order blocking and wait for cancellation acknowledgements |
| Restart | Load a checksummed checkpoint, replay the committed suffix, and resume serialized pending events |
| Corrupted journal | Reject a broken checksum, chain, sequence or schema rather than skip the record |

`fault` accepts `none`, `gap`, `disconnect`, `duplicate` or `all`. Initial external liquidity and flow are synthetic; this is a controlled failure laboratory, not a calibrated financial market simulator.

## Write-Ahead Contract

`initial.json` stores a versioned initial engine state. Each scheduled event is appended to `journal.jsonl` and committed before its application. The append flushes the C library buffer, then requests `_commit` on Windows or `fsync` on POSIX. This relies on the host filesystem/device honoring those calls; it is not proof of power-loss durability on every storage stack.

`checkpoint.json` records the number and chained checksum of events already applied, plus complete venue state, the local market view, OMS, risk reservations, cash/position, execution deduplication ledger, pending messages, counters and audit prefix. JSON snapshots use a committed temporary file followed by replacement. POSIX also synchronizes the parent directory; Windows requests write-through replacement.

Records use a stable FNV-1a 64-bit checksum chain. This detects accidental corruption and changed boundaries. It is not a cryptographic signature, authentication, or defense against someone rewriting both content and checksums.

The run has a single writer. Recovery validates the schema, run identity and journal boundary, applies recorded events against the expected queue, then resumes pending events. Complete restored state and audit are compared with a fresh deterministic reference run. A pre-existing `final.json`, when present, is also compared in full. Without a final file, recovery writes the resumed result and appends new committed events.

There are no external exchange side effects. A real network implementation must reconcile uncertain sends with its venue and cannot infer exactly-once order submission from this local write-ahead scheme.

## Reproduce a Restart

Use a fresh output directory for each run:

```powershell
.\build\release\trading_lab.exe simulate --out reports/restart-example --stop-after 7
.\build\release\trading_lab.exe recover --input reports/restart-example
```

The first process exits at a committed event boundary with messages still pending. The second process has no in-memory state from the first. It loads the checkpoint and journal and writes `run.json`, `recovery.json`, and `final.json` after verification. This is an orderly process-boundary restart test, not an uncontrolled power-loss test.

For a complete scenario and subsequent verification:

```powershell
.\build\release\trading_lab.exe simulate --out reports/scenario-example
.\build\release\trading_lab.exe recover --input reports/scenario-example
```

Simulation refuses to overwrite a directory that already contains `initial.json`. The legacy `demo` command still generates the smaller M1 example; use `simulate` for the complete delayed loop.

## Torn Tails and Limits

The strict CLI rejects an unterminated last journal record. The library can inspect a valid prefix with `readJournal(path, true)` and explicitly reports a truncated tail; it never silently ignores a corrupt committed line. Durable continuation of a torn journal requires explicit repair of the tail, and is not automatically performed by the UI.

This release bounds file reads, event count, simulation parameters and order arrays. It has no schema migration, distributed consensus, live venue reconciliation, multi-instrument portfolio netting or real-time operating-system guarantees. Those are deployment extensions, not hidden assumptions behind the local recovery tests.
