import { z } from 'zod';

const number = z.number().finite();
const count = number.int().nonnegative();
const id = z.union([z.string(), number]);
const metadata = z.record(z.string(), z.unknown());
export const levelSchema = z.object({ price_ticks: number, quantity: count }).passthrough();
const bookSchema = z.object({ bids: z.array(levelSchema), asks: z.array(levelSchema) }).passthrough();
export const orderStates = ['PendingNew', 'Live', 'PartiallyFilled', 'PendingCancel', 'Filled', 'Canceled', 'Rejected', 'Unknown'] as const;
export const orderSchema = z.object({
  id, side: z.enum(['buy', 'sell']), price_ticks: number, quantity: count,
  filled: count, leaves: count, state: z.enum(orderStates),
}).passthrough();
export const eventSchema = z.object({
  seq: count, time_ns: number.nonnegative(), kind: z.string(),
  order_id: id.nullable(), cause_seq: count.nullable(), detail: z.unknown(),
  health: z.enum(['live', 'stale', 'recovering', 'synchronizing']), connected: z.boolean(),
  position: number, cash_ticks: number, pnl_ticks: number,
  reserved_buys: count, reserved_sells: count,
  market: bookSchema, venue: bookSchema, orders: z.array(orderSchema),
}).passthrough();
export const configSchema = z.object({
  seed: count, rounds: count.positive(), order_latency_ns: count,
  feed_latency_ns: count, report_latency_ns: count,
  fault: z.enum(['all', 'none', 'gap', 'disconnect', 'duplicate']),
  max_position: count.positive(), quote_quantity: count.positive(),
  strategy: z.enum(['inventory_skew', 'midpoint', 'microprice']).optional(),
  half_spread_ticks: count.min(1).max(10).optional(),
  drawdown_limit_ticks: count.max(1000000).optional(),
}).passthrough();
export const summarySchema = z.object({
  event_count: count, position: number, cash_ticks: number, pnl_ticks: number,
  fills: count, rejected: count, blocked: count, duplicates: count,
  recovery_verified: z.boolean(), trace_verified: z.boolean(),
}).passthrough();
export const runSchema = z.object({
  schema_version: z.literal(1), run_id: z.string(), mode: z.literal('simulation'),
  config: configSchema, summary: summarySchema, events: z.array(eventSchema), verification: metadata,
}).passthrough().superRefine((run, ctx) => {
  if (run.summary.event_count !== run.events.length) {
    ctx.addIssue({ code: 'custom', path: ['summary', 'event_count'], message: 'Must match events.length' });
  }
  run.events.forEach((event, i) => {
    const previous = run.events[i - 1];
    if (previous && (event.seq <= previous.seq || event.time_ns < previous.time_ns)) {
      ctx.addIssue({ code: 'custom', path: ['events', i], message: 'Sequence must increase and virtual time must not decrease' });
    }
  });
});
export const runsSchema = z.object({ runs: z.array(z.object({
  id: z.string(), created_at: z.string(), mode: z.string(), seed: number,
  event_count: count, status: z.string(), summary: metadata,
}).passthrough()) });
export const healthSchema = z.object({ ready: z.boolean(), version: z.string() });
export const replaySchema = z.object({
  verified: z.boolean(), events: z.unknown(), snapshot_event: z.unknown(), detail: z.unknown(),
}).passthrough();
export const protocolSchema = z.object({
  schema_version: z.literal(1), mode: z.literal('historical_reconstruction'), source: z.string(),
  price_scale: z.literal(10000), supported_types: z.array(z.string()),
  events: z.array(z.object({
    seq: count, time_ns: number.nonnegative(), type: z.string(), description: z.string(),
    bids: z.array(levelSchema), asks: z.array(levelSchema), live_orders: count,
  }).passthrough()),
  summary: z.object({ messages: count, live_orders: count, executed_quantity: count, unsupported: count }).passthrough(),
}).passthrough();
export const experimentSchema = z.object({
  schema_version: z.literal(1), mode: z.literal('measured'), environment: metadata, config: metadata,
  comparisons: z.array(z.object({
    name: z.string(), boundary: z.string(), rows: z.array(z.object({
      variant: z.string(), repeat: count, events: count, service_p50_ns: number.nonnegative(),
      service_p99_ns: number.nonnegative(), response_p99_ns: number.nonnegative(), throughput: number.nonnegative(),
      allocations: number.nullable().optional(), backpressure: number.optional(), max_depth: number.optional(), state_equal: z.boolean(),
    }).passthrough()),
  }).passthrough()), notes: z.array(z.string()),
}).passthrough();
export const analyticsSchema = z.object({
  schema_version: z.literal(1), config: metadata,
  summary: z.object({
    var_loss: number, expected_shortfall: number, mean_terminal: number, analytic_mean: number,
    stdev_terminal: number, analytic_stdev: number, mean_pnl: number, loss_probability: number, paths: count,
  }).passthrough(),
  histogram: z.array(z.object({ loss: number, count })),
  convergence: z.array(z.object({ paths: count, mean_terminal: number, var_loss: number })),
  notes: z.array(z.string()),
}).passthrough();
export const availableExperimentsSchema = z.union([
  z.object({ available: z.literal(false) }), experimentSchema.extend({ available: z.literal(true) }),
]);
export const availableAnalyticsSchema = z.union([
  z.object({ available: z.literal(false) }), analyticsSchema,
]);
export type Level = z.infer<typeof levelSchema>;
export type Book = z.infer<typeof bookSchema>;
export type Order = z.infer<typeof orderSchema>;
export type RunEvent = z.infer<typeof eventSchema>;
export type RunConfig = z.infer<typeof configSchema>;
export type Run = z.infer<typeof runSchema>;
export type RunEntry = z.infer<typeof runsSchema>['runs'][number];
export type Protocol = z.infer<typeof protocolSchema>;
export type Experiment = z.infer<typeof experimentSchema>;
export type Analytics = z.infer<typeof analyticsSchema>;
export type ReplayResult = z.infer<typeof replaySchema>;

export const strategyLabels = { inventory_skew: 'Inventory skew', midpoint: 'Midpoint', microprice: 'Microprice + skew' };
export const riskSummarySchema = z.object({
  gross_pnl_ticks: number.nullable(), net_pnl_ticks: number.nullable(), cost_ticks: number,
  filled_quantity: count, max_drawdown_ticks: number.nonnegative(), max_abs_inventory: count,
  max_worst_case_exposure: count, max_pending_cancel_quantity: count, position_limit: count,
  exposure_violations: count, final_position: number, duration_ns: count, unhealthy_ns: count,
  disconnected_ns: count, time_weighted_abs_inventory: number, drawdown_triggered: z.boolean(),
  trace_verified: z.boolean(), recovery_verified: z.boolean(),
});
export const runRiskSchema = z.object({
  schema_version: z.literal(1), mode: z.literal('run_risk'), run_id: z.string(), price_scale: z.literal(100),
  config: z.object({ fee_ticks: number, slippage_ticks: number }), strategy: z.string(), summary: riskSummarySchema,
  trace: z.array(z.object({ seq: count, time_ns: count, position: number, equity_ticks: number.nullable(),
    drawdown_ticks: number.nullable(), potential_long: number, potential_short: number, filled_quantity: count, health: z.string() })),
  shocks: z.array(z.object({ shock_bps: number, pnl_change_ticks: number, stressed_equity_ticks: number })),
  notes: z.array(z.string()),
});
export const studySchema = z.object({
  schema_version: z.literal(1), mode: z.literal('scenario_study'), study_id: z.string(), config: metadata,
  summary: z.object({ runs: count, all_verified: z.boolean() }),
  rows: z.array(riskSummarySchema.extend({ variant: z.string(), seed: count, run_id: z.string(), config: configSchema,
    paired_pnl_delta_ticks: number.nullable() })),
  aggregates: z.array(z.object({ variant: z.string(), runs: count, median_pnl_ticks: number.nullable(),
    min_pnl_ticks: number.nullable(), max_pnl_ticks: number.nullable(), median_drawdown_ticks: number, max_exposure: count })),
  notes: z.array(z.string()),
});
export const availableStudySchema = z.union([z.object({ available: z.literal(false) }), studySchema.extend({ available: z.literal(true) })]);
export type RunRisk = z.infer<typeof runRiskSchema>;
export type Study = z.infer<typeof studySchema>;
