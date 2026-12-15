import { useEffect, useMemo, useState } from 'react';
import { ArrowUpRight, Search, Wifi, WifiOff } from 'lucide-react';
import { CartesianGrid, ComposedChart, Line, ReferenceLine, ResponsiveContainer, Tooltip, XAxis, YAxis } from 'recharts';
import type { Run, RunEvent } from '../contract';
import { describe, format, money, orderKey } from '../api';
import { filterEvents, markedEquity } from '../model';
import { Badge, Empty, Facts, Pager, RawData, Section, Stat } from '../components/Common';
import { BookView } from '../components/BookView';

export function SnapshotStats({ run, event }: { run: Run; event?: RunEvent }) {
  return <div className="stats-row"><Stat label="Position" value={event ? format(event.position) : '-'} sub={`Limit ${run.config.max_position}`} /><Stat label="Cash" value={event ? money(event.cash_ticks) : '-'} sub="Currency units" /><Stat label="PnL" value={event ? money(event.pnl_ticks) : '-'} tone={event && event.pnl_ticks < 0 ? 'sell' : 'buy'} sub="Reported by engine" /><Stat label="Reserved buys / sells" value={event ? `${format(event.reserved_buys)} / ${format(event.reserved_sells)}` : '-'} /><Stat label="Feed health" value={event ? <Badge tone={event.health === 'live' ? 'buy' : 'warning'}>{event.health}</Badge> : '-'} sub={event ? <span className="connection">{event.connected ? <Wifi size={12} /> : <WifiOff size={12} />}{event.connected ? 'Connected' : 'Disconnected'}</span> : undefined} /></div>;
}
export function AccountChart({ run, index }: { run: Run; index: number }) {
  const [visible, setVisible] = useState({ equity: true, cash: false, position: true, pnl: false });
  const data = useMemo(() => run.events.map(event => ({ seq: event.seq, position: event.position, cash: event.cash_ticks / 100, pnl: event.pnl_ticks / 100, equity: markedEquity(event) })), [run]);
  const colors = { equity: '#2573c8', cash: '#787f88', position: '#07865e', pnl: '#b56622' };
  const labels = { equity: 'Equity (venue mid)', cash: 'Cash', position: 'Inventory', pnl: 'PnL (engine)' };
  return <Section title="Account trajectory" action={<Badge>Virtual event sequence</Badge>}><div className="chart-toggles">{(Object.keys(visible) as (keyof typeof visible)[]).map(key => <label key={key}><input type="checkbox" checked={visible[key]} onChange={e => setVisible(current => ({ ...current, [key]: e.target.checked }))} /><i className="legend-dot" style={{ background: colors[key] }} />{labels[key]}</label>)}</div><div className="chart account-chart" role="img" aria-label="Account cash, inventory and venue-mid marked equity by event sequence"><ResponsiveContainer width="100%" height="100%" minWidth={0}><ComposedChart data={data} margin={{ left: 0, right: 0, top: 15, bottom: 0 }}><CartesianGrid vertical={false} stroke="#e6e8e9" strokeDasharray="3 3" /><XAxis dataKey="seq" type="number" domain={['dataMin', 'dataMax']} tick={{ fontSize: 10 }} /><YAxis yAxisId="cash" width={64} tick={{ fontSize: 10 }} tickFormatter={value => format(value, 2)} /><YAxis yAxisId="position" orientation="right" width={38} tick={{ fontSize: 10 }} /><Tooltip labelFormatter={value => `Sequence ${value}`} />{(Object.keys(visible) as (keyof typeof visible)[]).map(key => visible[key] && <Line key={key} dataKey={key} name={labels[key]} yAxisId={key === 'position' ? 'position' : 'cash'} type="stepAfter" stroke={colors[key]} strokeWidth={1.7} dot={false} isAnimationActive={false} />)}{run.events[index] && <ReferenceLine x={run.events[index].seq} yAxisId="cash" stroke="#252a30" strokeDasharray="4 3" />}</ComposedChart></ResponsiveContainer></div></Section>;
}
export function EventTimeline({ run, index, onSelect }: { run: Run; index: number; onSelect: (index: number) => void }) {
  const [kind, setKind] = useState('');
  const [health, setHealth] = useState('');
  const [search, setSearch] = useState('');
  const [page, setPage] = useState(0);
  const kinds = useMemo(() => [...new Set(run.events.map(event => event.kind))], [run]);
  const filtered = useMemo(() => filterEvents(run.events, kind, health, search), [run, kind, health, search]);
  useEffect(() => { setPage(0); }, [kind, health, search, run.run_id]);
  useEffect(() => { const position = filtered.findIndex(row => row.index === index); if (position >= 0) setPage(Math.floor(position / 50)); }, [index, filtered]);
  const safePage = Math.min(page, Math.max(0, Math.ceil(filtered.length / 50) - 1));
  return <Section title="Event timeline" action={<span className="muted">{format(filtered.length)} events</span>}><div className="filter-bar"><div className="search-box"><Search size={15} /><input aria-label="Search events or order ID" placeholder="Order ID, event, sequence" value={search} onChange={e => setSearch(e.target.value)} /></div><select aria-label="Filter event kind" value={kind} onChange={e => setKind(e.target.value)}><option value="">All events</option>{kinds.map(kind => <option key={kind}>{kind}</option>)}</select><select aria-label="Filter feed health" value={health} onChange={e => setHealth(e.target.value)}><option value="">All health states</option>{['live', 'stale', 'recovering', 'synchronizing'].map(value => <option key={value}>{value}</option>)}</select></div>
    {filtered.length ? <div className="table-scroll event-table"><table><thead><tr><th>Seq</th><th>Virtual ns</th><th>Event</th><th>Order</th><th>Health</th><th>Detail</th></tr></thead><tbody>{filtered.slice(safePage * 50, (safePage + 1) * 50).map(({ event, index: rowIndex }) => <tr key={event.seq} className={rowIndex === index ? 'selected-row' : ''} aria-selected={rowIndex === index}><td><button className="table-link" onClick={() => onSelect(rowIndex)} aria-label={`Inspect event ${event.seq}`}>{event.seq}<ArrowUpRight size={12} /></button></td><td className="mono">{format(event.time_ns)}</td><td>{event.kind}</td><td className="mono">{orderKey(event.order_id) || '-'}</td><td><Badge tone={event.health === 'live' ? 'buy' : 'warning'}>{event.health}</Badge></td><td className="detail-cell" title={describe(event.detail)}>{describe(event.detail)}</td></tr>)}</tbody></table></div> : <Empty title="No matching events" />}
    <Pager page={safePage} total={filtered.length} size={50} setPage={setPage} />
  </Section>;
}
export function EventInspector({ run, event, onSelect, onOrder }: { run: Run; event?: RunEvent; onSelect: (index: number) => void; onOrder: (id: string) => void }) {
  const orderId = orderKey(event?.order_id);
  const hasCause = event?.cause_seq != null && event.cause_seq > 0;
  const cause = hasCause ? run.events.findIndex(item => item.seq === event.cause_seq) : -1;
  return <Section title="Event inspector" action={event && <Badge>#{event.seq}</Badge>} className="inspector">{event ? <><div className="inspector-title"><strong>{event.kind}</strong><Badge tone={event.health === 'live' ? 'buy' : 'warning'}>{event.health}</Badge></div><p className="event-detail">{describe(event.detail)}</p><Facts values={{ virtual_time_ns: event.time_ns, position: event.position, reserved_buys: event.reserved_buys, reserved_sells: event.reserved_sells, connected: event.connected }} /><div className="inspector-links">{orderId !== '' && orderId !== '0' && <button onClick={() => onOrder(orderId)}>Order {event.order_id}<ArrowUpRight size={14} /></button>}{hasCause && <button disabled={cause < 0} onClick={() => onSelect(cause)}>Cause #{event.cause_seq}<ArrowUpRight size={14} /></button>}</div><RawData value={event} /></> : <Empty title="No event selected" />}</Section>;
}
export default function Replay({ run, index, onSelect, onOrder }: { run: Run; index: number; onSelect: (index: number) => void; onOrder: (id: string) => void }) {
  const [bookSource, setBookSource] = useState<'market' | 'venue'>('market');
  const event = run.events[index];
  return <><SnapshotStats run={run} event={event} /><div className="replay-upper"><Section title="Order book" action={<div className="segmented" aria-label="Book source">{(['market', 'venue'] as const).map(source => <button key={source} aria-pressed={bookSource === source} onClick={() => setBookSource(source)}>{source === 'market' ? 'Observed feed' : 'Venue'}</button>)}</div>}><div className="section-caption"><span>{bookSource === 'market' ? 'Local market view' : 'Venue snapshot'}</span><span>Price scale 100</span></div><BookView book={event?.[bookSource]} /></Section><AccountChart run={run} index={index} /></div><div className="replay-lower"><EventTimeline run={run} index={index} onSelect={onSelect} /><EventInspector run={run} event={event} onSelect={onSelect} onOrder={onOrder} /></div></>;
}
