import { useState, type FormEvent } from 'react';
import { ArrowUpRight, Download, FlaskConical, LoaderCircle, RefreshCw } from 'lucide-react';
import { availableStudySchema, studySchema, strategyLabels, type Run, type Study } from '../contract';
import { downloadJSON, errorText, format, money, request } from '../api';
import { useResource } from '../hooks';
import { Badge, Empty, ErrorNotice, IconButton, Notes, NumberField, RawData, Section } from '../components/Common';

const variantName = (key: string) => ({ ...strategyLabels, baseline: 'Baseline', feed_delay: 'Feed delay x100', report_delay: 'Report delay x100', fault_none: 'No injected fault', fault_gap: 'Sequence gap', fault_disconnect: 'Feed disconnect', fault_duplicate: 'Duplicate delivery' }[key] ?? key);
const units = (value: number | null) => value == null ? '-' : money(value);
export default function Studies({ run, onRun, initialSweep = 'strategy' }: { run?: Run; onRun: (id: string) => void; initialSweep?: 'strategy' | 'latency' | 'fault' }) {
  const resource = useResource(signal => request('/api/studies', availableStudySchema, undefined, signal));
  const [result, setResult] = useState<Study>();
  const sweep = initialSweep;
  const [seedCount, setSeedCount] = useState(3);
  const [rounds, setRounds] = useState(12);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const cached = resource.data?.available && resource.data.config.sweep === sweep ? resource.data : undefined;
  const data = result ?? cached;
  async function submit(event: FormEvent) {
    event.preventDefault(); setBusy(true); setError('');
    try { setResult(await request('/api/studies', studySchema, { config: { ...(run?.config ?? {}), rounds }, sweep, seed_count: seedCount })); }
    catch (cause) { setError(errorText(cause)); }
    finally { setBusy(false); }
  }
  const title = sweep === 'strategy' ? 'Strategy sweep' : sweep === 'latency' ? 'Delivery stress study' : 'Fault & recovery study';
  const studyLabel = sweep === 'strategy' ? 'Paired strategies' : sweep === 'latency' ? 'Latency scenarios' : 'Fault injection';
  return <><div className="page-heading"><div><h1>{title}</h1><div className="source-line"><Badge tone="blue">{studyLabel}</Badge><span>{run ? `Base run ${run.run_id.slice(0, 8)} · seed ${run.config.seed}` : 'Default seed 42'}</span><span>Paired seeds · currency units</span></div></div><div className="actions"><IconButton icon={Download} label="Export study JSON" disabled={!data} onClick={() => data && downloadJSON(data, 'scenario-study.json')} /><IconButton icon={RefreshCw} label="Refresh studies" disabled={busy || resource.loading} onClick={() => { setResult(undefined); void resource.reload(); }} /></div></div>
    <form className="parameter-form" onSubmit={submit}><fieldset disabled={busy}><NumberField label="Paired seeds" min={1} max={3} value={seedCount} onChange={setSeedCount} /><NumberField label="Rounds per run" min={2} max={24} value={rounds} onChange={setRounds} /><button className="primary" type="submit">{busy ? <LoaderCircle size={16} className="spin" /> : <FlaskConical size={16} />}{busy ? 'Running scenarios' : 'Run paired study'}</button></fieldset></form>
    <ErrorNotice message={error || resource.error} />{busy && <div className="busy-line" role="status"><LoaderCircle size={16} className="spin" />Running {seedCount * (sweep === 'fault' ? 4 : 3)} verified simulations</div>}
    {data ? <><Section title="Variant comparison" action={<Badge tone={data.summary.all_verified ? 'buy' : 'sell'}>{data.summary.runs} runs · {data.summary.all_verified ? 'Verified' : 'Review required'}</Badge>}><div className="table-scroll"><table><thead><tr><th>Variant</th><th>Runs</th><th>Median PnL</th><th>Min / Max PnL</th><th>Median drawdown</th><th>Max exposure</th></tr></thead><tbody>{data.aggregates.map(row => <tr key={row.variant}><td>{variantName(row.variant)}</td><td>{row.runs}</td><td>{units(row.median_pnl_ticks)}</td><td>{units(row.min_pnl_ticks)} / {units(row.max_pnl_ticks)}</td><td>{units(row.median_drawdown_ticks)}</td><td>{row.max_exposure}</td></tr>)}</tbody></table></div></Section>
    <Section title="Paired runs"><div className="table-scroll"><table><thead><tr><th>Variant</th><th>Seed</th><th>PnL</th><th>Delta vs baseline</th><th>Drawdown</th><th>Filled qty</th><th>Final inventory</th><th>Drawdown circuit</th><th>Replay</th></tr></thead><tbody>{data.rows.map(row => <tr key={row.run_id}><td>{variantName(row.variant)}</td><td>{row.seed}</td><td>{units(row.net_pnl_ticks)}</td><td>{units(row.paired_pnl_delta_ticks)}</td><td>{units(row.max_drawdown_ticks)}</td><td>{format(row.filled_quantity)}</td><td>{row.final_position}</td><td>{row.drawdown_triggered ? 'Triggered' : 'Not triggered'}</td><td><button className="table-link" aria-label={`Open run ${row.run_id}`} onClick={() => onRun(row.run_id)}>{row.run_id.slice(0, 8)}<ArrowUpRight size={13} /></button></td></tr>)}</tbody></table></div><RawData value={data.config} label="Study configuration" /></Section><Notes notes={data.notes} /></> : <Empty title={resource.loading ? 'Loading studies' : 'No scenario comparison yet'} loading={resource.loading} />}
  </>;
}
