import type { Order, Run, RunEvent } from '../contract';

// Deliberately small synthetic fixtures, not benchmark or engine output.
export function makeOrder(overrides: Partial<Order> = {}): Order {
  return { id: 101, side: 'buy', price_ticks: 9995, quantity: 5, filled: 0, leaves: 5, state: 'Live', ...overrides };
}

export function makeEvent(seq: number, overrides: Partial<RunEvent> = {}): RunEvent {
  return {
    seq, time_ns: seq * 100, kind: 'feed_snapshot', order_id: 0, cause_seq: 0,
    detail: 'Synthetic test event', health: 'live', connected: true,
    position: 0, cash_ticks: 0, pnl_ticks: 0, reserved_buys: 0, reserved_sells: 0,
    market: { bids: [{ price_ticks: 9990, quantity: 10 }], asks: [{ price_ticks: 10010, quantity: 20 }] },
    venue: { bids: [{ price_ticks: 9995, quantity: 5 }], asks: [{ price_ticks: 10005, quantity: 5 }] },
    orders: [], ...overrides,
  };
}

export function makeRun(events: RunEvent[] = [makeEvent(1), makeEvent(2)]): Run {
  return {
    schema_version: 1, run_id: 'synthetic-test-run', mode: 'simulation',
    config: { seed: 42, rounds: 24, order_latency_ns: 500, feed_latency_ns: 800, report_latency_ns: 700, fault: 'all', max_position: 20, quote_quantity: 5 },
    summary: { event_count: events.length, position: 0, cash_ticks: 0, pnl_ticks: 0, fills: 0, rejected: 0, blocked: 0, duplicates: 0, recovery_verified: true, trace_verified: true },
    events, verification: { fixture: true },
  };
}

export function jsonResponse(value: unknown, status = 200): Response {
  return new Response(JSON.stringify(value), { status, headers: { 'Content-Type': 'application/json' } });
}

export function deferred<T>() {
  let resolve!: (value: T) => void;
  let reject!: (reason: unknown) => void;
  const promise = new Promise<T>((resolvePromise, rejectPromise) => { resolve = resolvePromise; reject = rejectPromise; });
  return { promise, resolve, reject };
}
