import { describe, expect, it } from 'vitest';
import { depthPoints } from '../components/BookView';
import { filterEvents, lifecycle, markedEquity } from '../model';
import { makeEvent, makeOrder } from './fixtures';

describe('marked equity', () => {
  it('uses the best venue quotes rather than the delayed market view or first unsorted level', () => {
    const event = makeEvent(1, {
      position: 2, cash_ticks: -10000,
      venue: { bids: [{ price_ticks: 9800, quantity: 1 }, { price_ticks: 9900, quantity: 1 }], asks: [{ price_ticks: 10300, quantity: 1 }, { price_ticks: 10100, quantity: 1 }] },
    });
    expect(markedEquity(event)).toBe(100);
  });

  it('marks a short position with its signed exposure', () => {
    expect(markedEquity(makeEvent(1, { position: -2, cash_ticks: 20500 }))).toBe(5);
  });

  it('can value a flat account without quotes', () => {
    expect(markedEquity(makeEvent(1, { cash_ticks: 123, venue: { bids: [], asks: [] } }))).toBe(1.23);
  });

  it.each(['bids', 'asks'] as const)('does not invent an equity mark when %s are unavailable', missing => {
    const event = makeEvent(1, { position: 1 });
    event.venue[missing] = [];
    expect(markedEquity(event)).toBeNull();
  });
});

describe('cumulative depth', () => {
  it('accumulates outward from each best quote, sorts prices and leaves input untouched', () => {
    const book = { bids: [{ price_ticks: 9800, quantity: 7 }, { price_ticks: 9900, quantity: 3 }], asks: [{ price_ticks: 10200, quantity: 5 }, { price_ticks: 10100, quantity: 2 }] };
    const original = structuredClone(book);
    expect(depthPoints(book, 100)).toEqual([{ price: 98, bids: 10 }, { price: 99, bids: 3 }, { price: 101, asks: 2 }, { price: 102, asks: 7 }]);
    expect(book).toEqual(original);
  });

  it('uses the ITCH price scale when requested and supports one-sided books', () => {
    expect(depthPoints({ bids: [], asks: [{ price_ticks: 1234567, quantity: 4 }] }, 10000)).toEqual([{ price: 123.4567, asks: 4 }]);
    expect(depthPoints({ bids: [], asks: [] }, 100)).toEqual([]);
  });
});

describe('event filtering and order lifecycle', () => {
  const events = [
    makeEvent(11, { kind: 'new_ack', order_id: 101, orders: [makeOrder()] }),
    makeEvent(12, { orders: [makeOrder()] }),
    makeEvent(13, { kind: 'fill_report', health: 'stale', order_id: '101', orders: [makeOrder({ state: 'PartiallyFilled', filled: 2, leaves: 3 })] }),
    makeEvent(14, { kind: 'cancel_intent', order_id: 101, orders: [makeOrder({ state: 'PendingCancel', filled: 2, leaves: 3 })] }),
    makeEvent(15, { kind: 'cancel_ack', order_id: 101, orders: [makeOrder({ state: 'Canceled', filled: 2, leaves: 0 })] }),
  ];

  it('combines filters and returns original replay indices', () => {
    expect(filterEvents(events, 'fill_report', 'stale', ' 101 ')).toEqual([{ event: events[2], index: 2 }]);
    expect(filterEvents(events, 'fill_report', 'live', '101')).toEqual([]);
  });

  it('matches event text case-insensitively and sequence numbers exactly', () => {
    expect(filterEvents(events, '', '', ' CANCEL_ ').map(row => row.index)).toEqual([3, 4]);
    expect(filterEvents(events, '', '', '13').map(row => row.index)).toEqual([2]);
    expect(filterEvents(events, '', '', '999')).toEqual([]);
  });

  it('omits unchanged snapshots and never leaks future order states past the cursor', () => {
    expect(lifecycle(events, '101', 2).map(row => [row.index, row.order?.state])).toEqual([[0, 'Live'], [2, 'PartiallyFilled']]);
    expect(lifecycle(events, '101', 4).map(row => row.index)).toEqual([0, 2, 3, 4]);
  });

  it('retains targeted events even when the state did not change or no order snapshot exists', () => {
    const trace = [events[0], makeEvent(12, { kind: 'duplicate_report', order_id: '101', orders: [makeOrder()] }), makeEvent(13, { kind: 'rejected_intent', order_id: 101 })];
    expect(lifecycle(trace, '101', 2).map(row => row.index)).toEqual([0, 1, 2]);
    expect(lifecycle(trace, '404', 2)).toEqual([]);
  });
});
