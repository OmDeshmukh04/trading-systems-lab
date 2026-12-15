# Strategy and Risk Contracts

## Algorithms

All policies consume the delayed local book, use integer ticks, share the same OMS and risk gates, and quote only when no unresolved risk reservations remain. A timer cancels existing quotes before the next quote cycle. These are explicit teaching policies, not calibrated alpha models.

- `midpoint`: floor midpoint of best delivered bid/ask, plus or minus configured half spread.
- `inventory_skew`: midpoint minus clamp(position / 4, -5, 5), using C++ integer division toward zero. This preserves the original default algorithm.
- `microprice`: top-level weighted price (ask * bid quantity + bid * ask quantity) / total quantity, converted to a midpoint-relative tick offset truncated toward zero and bounded to [-10, 10], then the same inventory skew. This simple top-of-book estimator does not implement an empirically estimated multi-step microprice model.

`half_spread_ticks` is an integer in [1, 10], default 3. Existing price collars still apply; a computed quote can be rejected. The strategies include their own displayed quotes in the delivered book. The simulation has one instrument and synthetic external flow, not a historical backtest.

## Drawdown Circuit

`drawdown_limit_ticks` is an integer in [0, 1000000], default 0 (disabled). For enabled runs, each applied event updates the peak of cash + position * delivered midpoint, starting at zero. The circuit latches when peak minus current equity reaches the limit. It blocks future approvals and requests cancels without releasing pending exposure early. Already in-flight orders/fills can still arrive. It does not liquidate inventory or guarantee a maximum realized loss.

An open position with no valid midpoint is not marked at zero for this check. A stale delivered mark can delay detection. The peak and latch survive snapshots and recovery. Default-valued new configuration fields remain omitted in serialized state so existing default version-1 runs can still replay exactly.

## Account Risk Analysis

`POST /api/runs/:id/risk` accepts `fee_ticks` and `slippage_ticks`, finite values in [0, 100], default zero, per filled unit. It reads the server-owned completed simulation and does not mutate it.

Metrics cover the complete trace, not the current UI cursor:

- Gross marked PnL and cost-adjusted PnL, event-sampled maximum drawdown from a zero initial peak.
- Maximum absolute inventory, maximum of the absolute worst-case long/short exposures, and violating event count.
- Maximum quantity in PendingCancel states and time-weighted absolute inventory.
- Virtual duration with non-live feed health or a disconnected session. Each event's post-state applies until the next event; equal-time events add no duration.
- Cumulative executed quantity from the OMS's monotonic filled counters. Duplicate reports do not add quantity twice.

Costs are post-hoc sensitivity deductions, not simulated commissions or changed fills. They do not feed back into the drawdown circuit. Unavailable open-position marks stay null. No annualized Sharpe, event-return VaR or inferred confidence interval is calculated from irregular virtual events.

Final-mark shocks from -5% to +5% hold final inventory fixed. Change in PnL equals position * final delivered midpoint * shock. They exclude liquidity and liquidation costs. The separate NumPy GBM module remains a model experiment, not a forecast derived from this account trace.

## Paired Scenario Studies

`POST /api/studies` accepts `config` (simulation configuration), `sweep` (`strategy` or `latency`), and `seed_count` (1 to 3, default 3). Studies cap each run at 24 rounds. Consecutive seeds wrap at uint32 maximum. The strategy sweep runs all three policies for each seed. Delivery stress runs a baseline plus feed-delay and report-delay scenarios, multiplying the selected delay by 100 with a 1 ns floor and a 1,000,000 ns ceiling.

Seeds share the same preplanned random external order sequence. Latency changes can also stretch the simulator round duration; delivery stress is therefore a scenario comparison, not a controlled isolated latency experiment. Quotes and endogenous venue outcomes can differ. Every child must pass trace/recovery equality and exposure checks before the study reports success. A failed study retains its completed child runs for inspection.

The study stores rows, per-variant median/range summaries, and each seed's PnL delta from the first variant. All PnL is zero-fee, delivered-mark PnL. Small samples do not establish profitable alpha or significance. `GET /api/studies` retrieves the latest successful study; every child has a persistent replay link in Strategy Lab.
