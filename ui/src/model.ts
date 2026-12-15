import { orderKey } from './api';
import type { Order, RunEvent } from './contract';

export function markedEquity(event: RunEvent): number | null {
  if (event.position === 0) return event.cash_ticks / 100;
  if (!event.venue.bids.length || !event.venue.asks.length) return null;
  const bid = Math.max(...event.venue.bids.map(level => level.price_ticks));
  const ask = Math.min(...event.venue.asks.map(level => level.price_ticks));
  return (event.cash_ticks + event.position * (bid + ask) / 2) / 100;
}
export function lifecycle(events: RunEvent[], id: string, through: number) {
  let previous: Order | undefined;
  return events.slice(0, through + 1).flatMap((event, index) => {
    const order = event.orders.find(order => orderKey(order.id) === id);
    const changed = order && (!previous || order.state !== previous.state || order.filled !== previous.filled || order.leaves !== previous.leaves);
    previous = order;
    return changed || orderKey(event.order_id) === id ? [{ event, index, order }] : [];
  });
}
export function filterEvents(events: RunEvent[], kind: string, health: string, search: string) {
  const query = search.trim().toLowerCase();
  return events.map((event, index) => ({ event, index })).filter(({ event }) =>
    (!kind || event.kind === kind) && (!health || event.health === health) &&
    (!query || orderKey(event.order_id).toLowerCase().includes(query) || event.kind.toLowerCase().includes(query) || String(event.seq) === query));
}
