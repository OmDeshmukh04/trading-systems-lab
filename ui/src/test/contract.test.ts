import { describe, expect, it } from 'vitest';
import { analyticsSchema, availableAnalyticsSchema, availableExperimentsSchema, configSchema, experimentSchema, orderSchema, protocolSchema, runSchema } from '../contract';
import { parseContract } from '../api';
import { makeEvent, makeOrder, makeRun } from './fixtures';

describe('simulation contract', () => {
  it('accepts sentinel IDs, equal virtual timestamps and extension metadata', () => {
    const run = makeRun([makeEvent(1), makeEvent(2, { time_ns: 100, order_id: '101', cause_seq: 1 })]);
    const result = runSchema.parse({ ...run, price_scale: 100 });
    expect(result.events[0].order_id).toBe(0);
    expect(result.events[1].order_id).toBe('101');
    expect(result.price_scale).toBe(100);
  });

  it('rejects a summary count that disagrees with the event array', () => {
    const run = makeRun();
    run.summary.event_count++;
    expect(() => parseContract(runSchema, run, '/api/runs/test')).toThrow(/summary.event_count: Must match events.length/);
  });

  it.each([
    ['duplicate sequence', makeEvent(1)],
    ['decreasing sequence', makeEvent(0, { time_ns: 200 })],
    ['decreasing virtual time', makeEvent(2, { time_ns: 99 })],
  ])('rejects %s', (_name, event) => {
    expect(runSchema.safeParse(makeRun([makeEvent(1), event])).success).toBe(false);
  });

  it.each([
    ['nonfinite PnL', { pnl_ticks: Infinity }],
    ['NaN cash', { cash_ticks: NaN }],
    ['negative reservation', { reserved_buys: -1 }],
    ['fractional sequence', { seq: 1.5 }],
    ['invalid feed health', { health: 'healthy' }],
    ['numeric connected flag', { connected: 1 }],
    ['negative depth quantity', { market: { bids: [{ price_ticks: 1, quantity: -1 }], asks: [] } }],
  ])('rejects %s', (_name, invalid) => {
    const run = makeRun();
    expect(runSchema.safeParse({ ...run, events: [{ ...run.events[0], ...invalid }, run.events[1]] }).success).toBe(false);
  });

  it.each([{ schema_version: 2 }, { mode: 'historical_reconstruction' }])('rejects incompatible envelope %j', invalid => {
    expect(runSchema.safeParse({ ...makeRun(), ...invalid }).success).toBe(false);
  });

  it('accepts nullable references without converting them to IDs', () => {
    expect(runSchema.parse(makeRun([makeEvent(1, { order_id: null, cause_seq: null })])).events[0].order_id).toBeNull();
  });

  it.each([{ state: 'CanceledPending' }, { side: 'bid' }, { leaves: -1 }, { quantity: 1.5 }])('rejects invalid order %j', invalid => {
    expect(orderSchema.safeParse({ ...makeOrder(), ...invalid }).success).toBe(false);
  });

  it.each([{ seed: -1 }, { rounds: 0 }, { quote_quantity: 0 }, { fault: 'random' }, { feed_latency_ns: NaN }])('rejects invalid configuration %j', invalid => {
    expect(configSchema.safeParse({ ...makeRun().config, ...invalid }).success).toBe(false);
  });
});

describe('other API contracts', () => {
  const protocol = {
    schema_version: 1, mode: 'historical_reconstruction', source: 'synthetic-test', price_scale: 10000,
    supported_types: ['A'], events: [{ seq: 1, time_ns: 10, type: 'A', description: 'Fixture add', bids: [{ price_ticks: 1000000, quantity: 3 }], asks: [], live_orders: 1 }],
    summary: { messages: 1, live_orders: 1, executed_quantity: 0, unsupported: 0 },
  };
  const experiment = {
    schema_version: 1, mode: 'measured', environment: { fixture: true }, config: {},
    comparisons: [{ name: 'synthetic', boundary: 'test only', rows: [{ variant: 'baseline', repeat: 0, events: 3, service_p50_ns: 1, service_p99_ns: 2, response_p99_ns: 3, throughput: 4, allocations: null, state_equal: true }] }], notes: [],
  };
  const analytics = {
    schema_version: 1, config: { fixture: true },
    summary: { var_loss: -1, expected_shortfall: 2, mean_terminal: 100, analytic_mean: 100, stdev_terminal: 1, analytic_stdev: 1, mean_pnl: 0, loss_probability: 0.5, paths: 10 },
    histogram: [{ loss: -1, count: 10 }], convergence: [{ paths: 10, mean_terminal: 100, var_loss: -1 }], notes: [],
  };

  it('requires the ITCH price scale instead of accepting the simulation scale', () => {
    expect(protocolSchema.safeParse(protocol).success).toBe(true);
    expect(protocolSchema.safeParse({ ...protocol, price_scale: 100 }).success).toBe(false);
  });

  it('keeps unavailable allocation counts null instead of presenting zero', () => {
    expect(experimentSchema.parse(experiment).comparisons[0].rows[0].allocations).toBeNull();
    expect(availableExperimentsSchema.safeParse({ ...experiment, available: true }).success).toBe(true);
  });

  it('accepts unavailable results but rejects malformed available experiments', () => {
    expect(availableExperimentsSchema.parse({ available: false })).toEqual({ available: false });
    expect(availableExperimentsSchema.safeParse({ available: true }).success).toBe(false);
    expect(availableAnalyticsSchema.parse({ available: false })).toEqual({ available: false });
  });

  it('preserves signed analytic losses and rejects nonfinite estimates', () => {
    expect(analyticsSchema.parse(analytics).summary.var_loss).toBe(-1);
    expect(analyticsSchema.safeParse({ ...analytics, summary: { ...analytics.summary, expected_shortfall: Infinity } }).success).toBe(false);
  });
});
