import { useState, type FormEvent } from 'react';
import { Download, FlaskConical, LoaderCircle, RefreshCw } from 'lucide-react';
import { Bar, BarChart, CartesianGrid, ResponsiveContainer, Tooltip, XAxis, YAxis } from 'recharts';
import { availableExperimentsSchema, experimentSchema, type Experiment } from '../contract';
import { downloadJSON, errorText, format, request } from '../api';
import { useResource } from '../hooks';
import { Badge, Empty, ErrorNotice, Facts, IconButton, Notes, NumberField, Pager, RawData, Section } from '../components/Common';

const metrics = { service_p50_ns: 'Service p50 (ns)', service_p99_ns: 'Service p99 (ns)', response_p99_ns: 'Response p99 (ns)', throughput: 'Throughput (events/s)' };
type Metric = keyof typeof metrics;
function Comparison({ comparison }: { comparison: Experiment['comparisons'][number] }) {
  const [metric, setMetric] = useState<Metric>('response_p99_ns');
  const [page, setPage] = useState(0);
  const pageSize = 20;
  const safePage = Math.min(page, Math.max(0, Math.ceil(comparison.rows.length / pageSize) - 1));
  const rows = comparison.rows.slice(safePage * pageSize, (safePage + 1) * pageSize);
  const chartRows = rows.map(row => ({ ...row, label: `${row.variant} / ${row.repeat}` }));
  return <Section title={comparison.name} action={<select aria-label={`${comparison.name} chart metric`} value={metric} onChange={e => setMetric(e.target.value as Metric)}>{Object.entries(metrics).map(([key, value]) => <option key={key} value={key}>{value}</option>)}</select>}><div className="section-caption"><span>Boundary: {comparison.boundary}</span><Badge>Measured · individual repetitions</Badge></div>{rows.length ? <><div className="chart experiment-chart" role="img" aria-label={`${comparison.name}: ${metrics[metric]} by variant and repetition`} style={{ height: Math.max(210, rows.length * 32 + 40) }}><ResponsiveContainer width="100%" height="100%" minWidth={0}><BarChart data={chartRows} layout="vertical" margin={{ top: 10, right: 25, left: 0, bottom: 0 }}><CartesianGrid horizontal={false} stroke="#e6e8e9" /><XAxis type="number" tickFormatter={value => format(value)} tick={{ fontSize: 10 }} /><YAxis dataKey="label" type="category" width={130} tick={{ fontSize: 10 }} /><Tooltip /><Bar dataKey={metric} name={metrics[metric]} fill="#4b779d" maxBarSize={16} isAnimationActive={false} /></BarChart></ResponsiveContainer></div><div className="table-scroll"><table><thead><tr><th>Variant</th><th>Repeat</th><th>Events</th><th>Service p50 ns</th><th>Service p99 ns</th><th>Response p99 ns</th><th>Events/s</th><th>Allocations</th><th>Backpressure</th><th>Max depth</th><th>State equal</th></tr></thead><tbody>{rows.map((row, i) => <tr key={`${row.variant}-${row.repeat}-${i}`}><td>{row.variant}</td><td>{row.repeat}</td><td>{format(row.events)}</td><td>{format(row.service_p50_ns, 2)}</td><td>{format(row.service_p99_ns, 2)}</td><td>{format(row.response_p99_ns, 2)}</td><td>{format(row.throughput, 2)}</td><td>{row.allocations == null ? '-' : format(row.allocations)}</td><td>{row.backpressure == null ? '-' : format(row.backpressure)}</td><td>{row.max_depth == null ? '-' : format(row.max_depth)}</td><td><Badge tone={row.state_equal ? 'buy' : 'sell'}>{row.state_equal ? 'Verified' : 'Mismatch'}</Badge></td></tr>)}</tbody></table></div><Pager page={safePage} total={comparison.rows.length} size={pageSize} setPage={setPage} /></> : <Empty title="No measurement rows" />}</Section>;
}
export default function Experiments() {
  const resource = useResource(signal => request('/api/experiments', availableExperimentsSchema, undefined, signal));
  const [result, setResult] = useState<Experiment>();
  const [config, setConfig] = useState({ events: 20000, seed: 42, repetitions: 5 });
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const data = result ?? (resource.data?.available ? resource.data : undefined);
  async function submit(event: FormEvent) {
    event.preventDefault(); setBusy(true); setError('');
    try { setResult(await request('/api/experiments', experimentSchema, config)); }
    catch (cause) { setError(errorText(cause)); }
    finally { setBusy(false); }
  }
  function reload() { setResult(undefined); setError(''); void resource.reload(); }
  return <><div className="page-heading"><div><h1>Experiments</h1><div className="source-line"><Badge tone="blue">Measured</Badge><span>Local benchmark API</span></div></div><div className="actions"><IconButton icon={Download} label="Export experiment JSON" disabled={!data} onClick={() => data && downloadJSON(data, 'experiments.json')} /><IconButton icon={RefreshCw} label="Refresh experiments" disabled={busy || resource.loading} onClick={reload} /></div></div><form className="parameter-form" onSubmit={submit}><fieldset disabled={busy || resource.loading}><NumberField label="Events" min={1} max={2000000} value={config.events} onChange={events => setConfig(current => ({ ...current, events }))} /><NumberField label="Seed" max={4294967295} value={config.seed} onChange={seed => setConfig(current => ({ ...current, seed }))} /><NumberField label="Repetitions" min={5} max={20} value={config.repetitions} onChange={repetitions => setConfig(current => ({ ...current, repetitions }))} /><button type="submit" className="primary">{busy ? <LoaderCircle size={16} className="spin" /> : <FlaskConical size={16} />}{busy ? 'Measuring' : 'Run experiments'}</button></fieldset></form><ErrorNotice message={error || resource.error} retry={reload} />{busy && <div role="status" className="busy-line"><LoaderCircle size={16} className="spin" />Benchmark request in progress</div>}
    {resource.loading && !data ? <Empty title="Loading experiments" loading /> : data ? <><Section title="Measurement environment"><Facts values={data.environment} /><RawData value={data.config} label="Executed configuration" /></Section>{data.comparisons.length ? data.comparisons.map((comparison, index) => <Comparison key={`${comparison.name}-${index}`} comparison={comparison} />) : <Empty title="No comparisons returned" />}<Notes notes={data.notes} /></> : !resource.error && <Empty title="No measured experiments" />}
  </>;
}
