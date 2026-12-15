import { useEffect, useState, type FormEvent } from 'react';
import { Calculator, Download, LoaderCircle, ShieldCheck } from 'lucide-react';
import { CartesianGrid, Line, LineChart, ReferenceLine, ResponsiveContainer, Tooltip, XAxis, YAxis } from 'recharts';
import { runRiskSchema, strategyLabels, type Run, type RunEntry, type RunRisk } from '../contract';
import { downloadJSON, errorText, format, money, request } from '../api';
import { Badge, Empty, ErrorNotice, Facts, IconButton, Notes, NumberField, Section, Stat } from '../components/Common';
import Analytics from './Analytics';

const units = (value: number | null) => value == null ? '-' : money(value);
export default function Risk({ run, entries, selection, onSelect, loading, runError }: {
  run?: Run; entries: RunEntry[]; selection: string; onSelect: (key: string) => void; loading: boolean; runError: string;
}) {
  const [view, setView] = useState('run');
  const [costs, setCosts] = useState({ fee_ticks: 0, slippage_ticks: 0 });
  const [data, setData] = useState<RunRisk>();
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const [revision, setRevision] = useState(0);
  useEffect(() => {
    setData(undefined); setError('');
    if (!run || !selection.startsWith('api:')) { setBusy(false); return; }
    const controller = new AbortController(); setBusy(true);
    request(`/api/runs/${encodeURIComponent(run.run_id)}/risk`, runRiskSchema, costs, controller.signal)
      .then(value => { if (!controller.signal.aborted) setData(value); })
      .catch(cause => { if (!controller.signal.aborted) setError(errorText(cause)); })
      .finally(() => { if (!controller.signal.aborted) setBusy(false); });
    return () => controller.abort();
    // Editing costs does not submit until Apply is pressed.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [run, selection, revision]);
  function submit(event: FormEvent) { event.preventDefault(); setRevision(value => value + 1); }
  const chart = data?.trace.map(row => ({ ...row, equity: row.equity_ticks == null ? null : row.equity_ticks / 100, drawdown: row.drawdown_ticks == null ? null : row.drawdown_ticks / 100 }));
  return <><div className="analysis-tabs" role="group" aria-label="Risk analysis mode"><button aria-pressed={view === 'run'} onClick={() => setView('run')}><ShieldCheck size={16} />Run risk</button><button aria-pressed={view === 'model'} onClick={() => setView('model')}><Calculator size={16} />GBM model</button></div>
    {view === 'model' ? <Analytics /> : <><div className="page-heading"><div><h1>Run risk</h1><div className="source-line"><Badge tone="blue">Account path</Badge><span>{run ? strategyLabels[run.config.strategy ?? 'inventory_skew'] : 'No run selected'}</span><span>Complete run · currency units</span></div></div><IconButton icon={Download} label="Export run risk JSON" disabled={!data} onClick={() => data && downloadJSON(data, 'run-risk.json')} /></div>
    <div className="run-toolbar"><label className="run-picker"><span>Run</span><select aria-label="Risk run" value={selection} onChange={e => onSelect(e.target.value)}><option value="">Select a run</option>{entries.map(entry => <option key={entry.id} value={`api:${entry.id}`}>{entry.id.slice(0, 8)} · seed {entry.seed}</option>)}{selection.startsWith('import:') && <option value={selection}>Imported trace</option>}</select></label>{run && <span className="run-meta">{format(run.events.length)} events · seed {run.config.seed}</span>}</div>
    <form className="parameter-form" onSubmit={submit}><fieldset disabled={busy || !run || !selection.startsWith('api:')}><NumberField label="Fee per filled unit" unit="ticks" step="any" max={100} value={costs.fee_ticks} onChange={fee_ticks => setCosts(current => ({ ...current, fee_ticks }))} /><NumberField label="Slippage per filled unit" unit="ticks" step="any" max={100} value={costs.slippage_ticks} onChange={slippage_ticks => setCosts(current => ({ ...current, slippage_ticks }))} /><button type="submit" className="primary">{busy ? <LoaderCircle size={16} className="spin" /> : <Calculator size={16} />}Apply sensitivity</button></fieldset></form>
    <ErrorNotice message={error || runError} retry={() => setRevision(value => value + 1)} />
    {busy || loading ? <Empty title="Analyzing account path" loading /> : data ? <>
      <div className="stats-row"><Stat label="Net marked PnL" value={units(data.summary.net_pnl_ticks)} sub={`Gross ${units(data.summary.gross_pnl_ticks)}`} tone={(data.summary.net_pnl_ticks ?? 0) < 0 ? 'sell' : 'buy'} /><Stat label="Maximum drawdown" value={units(data.summary.max_drawdown_ticks)} /><Stat label="Worst-case exposure" value={`${data.summary.max_worst_case_exposure} / ${data.summary.position_limit}`} /><Stat label="Exposure violations" value={data.summary.exposure_violations} tone={data.summary.exposure_violations ? 'sell' : 'buy'} /><Stat label="Drawdown circuit" value={data.summary.drawdown_triggered ? 'Triggered' : (run?.config.drawdown_limit_ticks ? 'Armed' : 'Off')} sub={run?.config.drawdown_limit_ticks ? `Limit ${money(run.config.drawdown_limit_ticks)}` : undefined} /></div>
      <div className="analytics-charts"><Section title="Marked equity and drawdown"><div className="chart risk-chart" role="img" aria-label="Run equity and drawdown"><ResponsiveContainer width="100%" height="100%" minWidth={0}><LineChart data={chart} margin={{ left: 0, right: 20, top: 15 }}><CartesianGrid stroke="#e6e8e9" vertical={false} /><XAxis dataKey="seq" type="number" tick={{ fontSize: 10 }} /><YAxis tick={{ fontSize: 10 }} /><Tooltip /><Line name="Net marked PnL" dataKey="equity" stroke="#07865e" dot={false} isAnimationActive={false} /><Line name="Drawdown" dataKey="drawdown" stroke="#c93e4d" dot={false} isAnimationActive={false} /></LineChart></ResponsiveContainer></div></Section>
      <Section title="Inventory and reserved exposure"><div className="chart risk-chart" role="img" aria-label="Run worst-case position limits"><ResponsiveContainer width="100%" height="100%" minWidth={0}><LineChart data={chart} margin={{ left: 0, right: 20, top: 15 }}><CartesianGrid stroke="#e6e8e9" vertical={false} /><XAxis dataKey="seq" type="number" tick={{ fontSize: 10 }} /><YAxis domain={[-data.summary.position_limit, data.summary.position_limit]} tick={{ fontSize: 10 }} /><Tooltip /><Line type="stepAfter" name="Position" dataKey="position" stroke="#2569a8" dot={false} isAnimationActive={false} /><Line type="stepAfter" name="Potential long" dataKey="potential_long" stroke="#07865e" dot={false} isAnimationActive={false} /><Line type="stepAfter" name="Potential short" dataKey="potential_short" stroke="#c93e4d" dot={false} isAnimationActive={false} /><ReferenceLine y={data.summary.position_limit} stroke="#66717a" strokeDasharray="4 3" /><ReferenceLine y={-data.summary.position_limit} stroke="#66717a" strokeDasharray="4 3" /></LineChart></ResponsiveContainer></div></Section></div>
      <Section title="Fixed-inventory mark shocks" action={<Badge>Final position {data.summary.final_position}</Badge>}><div className="table-scroll"><table><thead><tr><th>Mark shock</th><th>Change in PnL</th><th>Stressed net PnL</th></tr></thead><tbody>{data.shocks.map(row => <tr key={row.shock_bps}><td>{row.shock_bps / 100}%</td><td>{units(row.pnl_change_ticks)}</td><td>{units(row.stressed_equity_ticks)}</td></tr>)}</tbody></table></div>{!data.shocks.length && <Empty title="No valid final mark" />}</Section>
      <Section title="Operational risk"><Facts values={{ filled_quantity: data.summary.filled_quantity, estimated_cost: units(data.summary.cost_ticks), time_weighted_absolute_inventory: format(data.summary.time_weighted_abs_inventory, 3), maximum_pending_cancel_quantity: data.summary.max_pending_cancel_quantity, unhealthy_virtual_ns: data.summary.unhealthy_ns, disconnected_virtual_ns: data.summary.disconnected_ns, duration_virtual_ns: data.summary.duration_ns, replay_verified: data.summary.trace_verified && data.summary.recovery_verified }} /></Section><Notes notes={data.notes} />
    </> : !error && !runError && <Empty title={selection.startsWith('import:') ? 'Risk analysis requires a persisted server run' : 'No simulation selected'} />}</>}
  </>;
}
