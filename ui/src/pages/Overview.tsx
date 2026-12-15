import { Activity, ArrowRight, ArrowUpRight, BarChart3, BookOpen, Check, CircleDot, FlaskConical, Gauge, ListOrdered, Radio, ShieldCheck } from 'lucide-react';
import { strategyLabels, type Run, type RunEntry } from '../contract';
import { format, money } from '../api';
import { markedEquity } from '../model';
import { Badge, Empty, Section, Stat } from '../components/Common';
import { AccountChart } from './Replay';

type Page = 'replay' | 'orders' | 'simulations' | 'protocol' | 'experiments' | 'analytics';
type Props = {
  healthReady: boolean;
  apiVersion?: string;
  run?: Run;
  entries: RunEntry[];
  loading: boolean;
  onNavigate: (page: Page) => void;
  onSelectRun: (id: string) => void;
  onNewRun: () => void;
};

const workspaces = [
  { id: 'replay', title: 'Event replay', description: 'Book state, account path, and causally linked events.', icon: Activity },
  { id: 'orders', title: 'Order lifecycle', description: 'Working leaves, pending cancels, fills, and state transitions.', icon: ListOrdered },
  { id: 'simulations', title: 'Simulation studio', description: 'Monte Carlo risk, paired strategy sweeps, latency stress, and fault recovery.', icon: FlaskConical },
  { id: 'protocol', title: 'ITCH reconstruction', description: 'Rebuild a separate limit order book from binary messages.', icon: Radio },
  { id: 'experiments', title: 'Performance lab', description: 'Service tails, response latency, throughput, and backpressure.', icon: Gauge },
  { id: 'analytics', title: 'Risk analytics', description: 'Exposure limits, drawdown, stress marks, and GBM tails.', icon: BarChart3 },
] as const;

function timestamp(value: string) {
  const date = new Date(value);
  return Number.isNaN(date.getTime()) ? value : date.toLocaleString(undefined, { dateStyle: 'medium', timeStyle: 'short' });
}

export default function Overview({ healthReady, apiVersion, run, entries, loading, onNavigate, onSelectRun, onNewRun }: Props) {
  const event = run?.events[run.events.length - 1];
  const bids = event?.venue.bids ?? [];
  const asks = event?.venue.asks ?? [];
  const bestBid = bids.length ? Math.max(...bids.map(level => level.price_ticks)) : undefined;
  const bestAsk = asks.length ? Math.min(...asks.map(level => level.price_ticks)) : undefined;
  const mark = event ? markedEquity(event) : null;
  const potentialLong = event ? event.position + event.reserved_buys : 0;
  const potentialShort = event ? event.position - event.reserved_sells : 0;
  const worstCase = Math.max(Math.abs(potentialLong), Math.abs(potentialShort));
  const limit = run?.config.max_position ?? 0;
  const utilization = limit ? Math.min(100, worstCase / limit * 100) : 0;
  const verified = Boolean(run?.summary.trace_verified && run.summary.recovery_verified);
  const virtualTime = event ? `${format(event.time_ns)} ns` : '—';

  return <div className="overview-page">
    <div className="page-heading desk-heading"><div><div className="eyebrow"><span className="eyebrow-mark" />SIMULATION CONTROL ROOM</div><h1>Trading overview</h1><div className="source-line"><Badge tone="blue">LOCAL RESEARCH</Badge><span>Deterministic event simulation</span><span>Exchange connectivity disabled</span></div></div><div className="actions"><button className="primary" onClick={onNewRun}><CircleDot size={15} />New simulation</button></div></div>

    <section className="market-strip" aria-label="Selected simulation market state">
      <div className="market-instrument"><span className="market-kicker">SIMULATED VENUE</span><strong>LOCAL / REPLAY</strong><small>{run ? run.run_id.slice(0, 13) : 'Select a completed run'}</small></div>
      <div className="market-quote"><span>BEST BID</span><strong className="buy">{bestBid == null ? '—' : money(bestBid)}</strong><small>{bestBid == null ? 'No bid' : `${format(bids.find(level => level.price_ticks === bestBid)?.quantity ?? 0)} units at touch`}</small></div>
      <div className="market-quote"><span>BEST ASK</span><strong className="sell">{bestAsk == null ? '—' : money(bestAsk)}</strong><small>{bestAsk == null ? 'No offer' : `${format(asks.find(level => level.price_ticks === bestAsk)?.quantity ?? 0)} units at touch`}</small></div>
      <div className="market-quote"><span>TOUCH SPREAD</span><strong>{bestBid != null && bestAsk != null ? money(bestAsk - bestBid) : '—'}</strong><small>Price scale · 100 ticks / unit</small></div>
      <div className="market-health"><span className={`health-light ${event?.health === 'live' ? 'healthy' : event ? 'degraded' : ''}`} /><div><span>FEED STATE</span><strong>{event?.health?.toUpperCase() ?? 'NO FEED'}</strong><small>{event?.connected ? 'Connected' : event ? 'Disconnected' : 'Awaiting run'}</small></div></div>
      <div className="market-clock"><span>VIRTUAL EXCHANGE TIME</span><strong>{virtualTime}</strong><small>{event ? `EVENT ${format(event.seq)}` : 'NO EVENT'}</small></div>
    </section>

    <div className="stats-row overview-metric-row">
      <Stat label="ENGINE-REPORTED P&L" value={run ? money(run.summary.pnl_ticks) : '—'} sub="Final event · currency units" tone={run && run.summary.pnl_ticks < 0 ? 'sell' : 'buy'} />
      <Stat label="MARKED ACCOUNT EQUITY" value={mark == null ? '—' : mark.toLocaleString(undefined, { minimumFractionDigits: 2, maximumFractionDigits: 2 })} sub="Cash + inventory × venue midpoint" />
      <Stat label="FINAL INVENTORY" value={event ? format(event.position) : '—'} sub={run ? `Risk limit ±${format(run.config.max_position)}` : 'No run loaded'} tone={event && Math.abs(event.position) >= run!.config.max_position ? 'warning-text' : undefined} />
      <Stat label="EXECUTIONS" value={run ? format(run.summary.fills) : '—'} sub={run ? `${format(run.summary.rejected)} rejected · ${format(run.summary.blocked)} risk-blocked` : 'No run loaded'} />
      <Stat label="TRACE INTEGRITY" value={run ? <span className={`integrity-value ${verified ? 'verified' : 'unverified'}`}>{verified ? <Check size={15} /> : <CircleDot size={14} />}{verified ? 'VERIFIED' : 'REVIEW'}</span> : '—'} sub={run ? `${format(run.events.length)} sequenced events` : 'Replay + recovery checks'} />
    </div>

    <div className="desk-grid">
      <div className="desk-primary-column">
        {run ? <AccountChart run={run} index={run.events.length - 1} /> : <Section title="Account trajectory"><Empty title={loading ? 'Loading saved simulations' : 'No simulation selected'} detail={loading ? undefined : 'Create a run to populate the account and market panels.'} loading={loading} /></Section>}
        <Section title="Research workspaces" action={<span className="muted">ENGINEERING MODULES</span>}>
          <div className="research-module-grid">{workspaces.map(({ id, title, description, icon: Icon }) => <button className="research-module" key={id} onClick={() => onNavigate(id)}><span className="module-icon"><Icon size={16} /></span><span className="module-copy"><strong>{title}</strong><small>{description}</small></span><ArrowRight size={14} className="module-arrow" /></button>)}</div>
        </Section>
      </div>

      <div className="desk-secondary-column">
        <Section title="Pre-trade exposure" action={<Badge tone={event && worstCase > limit ? 'sell' : 'buy'}>{run ? `${format(worstCase)} / ${format(limit)}` : 'NO RUN'}</Badge>}>
          {run ? <div className="exposure-panel"><div className="exposure-caption"><span>WORST-CASE POSITION</span><strong>{format(worstCase)} <small>units</small></strong></div><div className="exposure-track"><span style={{ width: `${utilization}%` }} /></div><div className="exposure-ends"><span>Long {format(potentialLong)}</span><span>{utilization.toFixed(0)}% utilized</span><span>Short {format(potentialShort)}</span></div><div className="guardrail-rows"><div><span>Pending buy leaves</span><strong className="buy">{format(event?.reserved_buys ?? 0)}</strong></div><div><span>Pending sell leaves</span><strong className="sell">{format(event?.reserved_sells ?? 0)}</strong></div><div><span>Drawdown circuit</span><strong>{run.config.drawdown_limit_ticks ? money(run.config.drawdown_limit_ticks) : 'DISABLED'}</strong></div><div><span>Recovery check</span><strong className={run.summary.recovery_verified ? 'buy' : 'warning-text'}>{run.summary.recovery_verified ? 'PASS' : 'REVIEW'}</strong></div></div></div> : <Empty title="Risk state requires a run" />}
        </Section>

        <Section title="Simulation parameters" action={run && <Badge tone="blue">SEED {run.config.seed}</Badge>}>
          {run ? <div className="session-parameters"><div><span>Quoting policy</span><strong>{strategyLabels[run.config.strategy ?? 'inventory_skew']}</strong></div><div><span>Order / feed / report latency</span><strong>{format(run.config.order_latency_ns)} / {format(run.config.feed_latency_ns)} / {format(run.config.report_latency_ns)} <small>ns</small></strong></div><div><span>Fault injection</span><strong>{run.config.fault.toUpperCase()}</strong></div><div><span>Round count</span><strong>{format(run.config.rounds)}</strong></div></div> : <Empty title="No active parameters" />}
        </Section>

        <Section title="Recent simulation runs" action={<Badge>{format(entries.length)} SAVED</Badge>}>
          {entries.length ? <div className="recent-runs">{entries.slice(0, 6).map(entry => <button className={`recent-run${run?.run_id === entry.id ? ' is-current' : ''}`} key={entry.id} onClick={() => onSelectRun(entry.id)}><span className="recent-run-icon"><BookOpen size={14} /></span><span className="recent-run-main"><strong className="mono">{entry.id.slice(0, 12)}</strong><small>Seed {entry.seed} · {format(entry.event_count)} events</small></span><span className="recent-run-date">{timestamp(entry.created_at)}</span><ArrowUpRight className="recent-run-arrow" size={13} /></button>)}</div> : <Empty title={loading ? 'Loading simulation catalog' : 'No completed simulations'} loading={loading} />}
        </Section>
      </div>
    </div>
    <div className="desk-disclaimer"><ShieldCheck size={14} /><span>LOCAL SIMULATION · SYNTHETIC OR USER-SUPPLIED DATA · NO LIVE ORDERS ROUTED</span><span className="desk-build">API {apiVersion ?? '—'} · {healthReady ? 'ENGINE AVAILABLE' : 'ENGINE OFFLINE'}</span></div>
  </div>;
}
