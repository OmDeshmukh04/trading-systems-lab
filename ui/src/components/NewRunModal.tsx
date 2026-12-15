import { useState, type FormEvent } from 'react';
import { FlaskConical, LoaderCircle } from 'lucide-react';
import { configSchema, runSchema, strategyLabels, type Run, type RunConfig } from '../contract';
import { errorText, parseContract, request } from '../api';
import { ErrorNotice, Modal, NumberField } from './Common';

const initial: RunConfig = { seed: 42, rounds: 24, order_latency_ns: 500, feed_latency_ns: 800, report_latency_ns: 700, fault: 'all', max_position: 20, quote_quantity: 5 };
export function NewRunModal({ onClose, onCreated }: { onClose: () => void; onCreated: (run: Run) => void }) {
  const [config, setConfig] = useState(initial);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const change = (key: keyof RunConfig, value: number | string) => setConfig(current => ({ ...current, [key]: value }));
  async function submit(event: FormEvent) {
    event.preventDefault();
    setBusy(true); setError('');
    try { onCreated(await request('/api/runs', runSchema, parseContract(configSchema, config, 'new run configuration'))); }
    catch (cause) { setError(errorText(cause)); }
    finally { setBusy(false); }
  }
  return <Modal title="New simulation run" onClose={onClose} busy={busy}><form onSubmit={submit}><fieldset disabled={busy}><div className="form-grid">
    <NumberField label="Seed" max={4294967295} value={config.seed} onChange={value => change('seed', value)} />
    <NumberField label="Rounds" min={2} max={100} value={config.rounds} onChange={value => change('rounds', value)} />
    <NumberField label="Order latency" unit="virtual ns" max={1000000} value={config.order_latency_ns} onChange={value => change('order_latency_ns', value)} />
    <NumberField label="Feed latency" unit="virtual ns" max={1000000} value={config.feed_latency_ns} onChange={value => change('feed_latency_ns', value)} />
    <NumberField label="Report latency" unit="virtual ns" max={1000000} value={config.report_latency_ns} onChange={value => change('report_latency_ns', value)} />
    <label className="field"><span>Fault injection</span><select value={config.fault} onChange={e => change('fault', e.target.value)}>{['all', 'none', 'gap', 'disconnect', 'duplicate'].map(fault => <option key={fault}>{fault}</option>)}</select></label>
    <NumberField label="Maximum position" min={1} max={1000} value={config.max_position} onChange={value => change('max_position', value)} />
    <NumberField label="Quote quantity" min={1} max={Number.isFinite(config.max_position) ? Math.min(100, config.max_position) : 100} value={config.quote_quantity} onChange={value => change('quote_quantity', value)} />
    <label className="field"><span>Quoting algorithm</span><select value={config.strategy ?? 'inventory_skew'} onChange={e => change('strategy', e.target.value)}>{Object.entries(strategyLabels).map(([key, label]) => <option key={key} value={key}>{label}</option>)}</select></label>
    <NumberField label="Half spread" unit="ticks" min={1} max={10} value={config.half_spread_ticks ?? 3} onChange={value => change('half_spread_ticks', value)} />
    <NumberField label="Drawdown limit" unit="ticks; 0 = off" min={0} max={1000000} value={config.drawdown_limit_ticks ?? 0} onChange={value => change('drawdown_limit_ticks', value)} />
  </div></fieldset><ErrorNotice message={error} /><div className="modal-footer">{busy && <span role="status">Simulation running</span>}<button type="button" onClick={onClose} disabled={busy}>Cancel</button><button className="primary" type="submit" disabled={busy}>{busy ? <LoaderCircle size={16} className="spin" /> : <FlaskConical size={16} />}Run simulation</button></div></form></Modal>;
}
