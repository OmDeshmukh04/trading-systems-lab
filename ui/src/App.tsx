import { Component, lazy, Suspense, useEffect, useRef, useState, type ChangeEvent, type ErrorInfo, type ReactNode } from 'react';
import { Activity, BarChart3, CheckCheck, Circle, Download, FileUp, FlaskConical, LayoutDashboard, ListOrdered, LoaderCircle, Plus, Radio, RefreshCw, X } from 'lucide-react';
import { healthSchema, replaySchema, runSchema, runsSchema, strategyLabels, type ReplayResult, type Run } from './contract';
import { describe, downloadJSON, errorText, format, parseContract, request } from './api';
import { usePlayback, useResource } from './hooks';
import { Badge, Empty, ErrorNotice, Facts, IconButton, RawData, ReplayTransport } from './components/Common';
import { NewRunModal } from './components/NewRunModal';

const Replay = lazy(() => import('./pages/Replay'));
const Orders = lazy(() => import('./pages/Orders'));
const Protocol = lazy(() => import('./pages/Protocol'));
const Experiments = lazy(() => import('./pages/Experiments'));
const Analytics = lazy(() => import('./pages/Risk'));
const Simulations = lazy(() => import('./pages/Simulations'));
const Overview = lazy(() => import('./pages/Overview'));
const tabs = [
  { id: 'overview', label: 'Overview', icon: LayoutDashboard },
  { id: 'replay', label: 'Replay', icon: Activity },
  { id: 'orders', label: 'Orders', icon: ListOrdered },
  { id: 'simulations', label: 'Simulations', icon: FlaskConical },
  { id: 'protocol', label: 'Protocol', icon: Radio },
  { id: 'experiments', label: 'Experiments', icon: FlaskConical },
  { id: 'analytics', label: 'Risk', icon: BarChart3 },
] as const;
type Tab = typeof tabs[number]['id'];
const tabFromHash = (): Tab => window.location.hash === '#studies' ? 'simulations' : tabs.find(tab => `#${tab.id}` === window.location.hash)?.id ?? 'overview';

class ErrorBoundary extends Component<{ children: ReactNode }, { message: string }> {
  state = { message: '' };
  static getDerivedStateFromError(error: Error) { return { message: error.message }; }
  componentDidCatch(error: Error, info: ErrorInfo) { console.error('Trading Systems Lab render error', error, info.componentStack); }
  render() {
    return this.state.message ? <main className="fatal-error"><h1>Trading Systems Lab</h1><ErrorNotice message={this.state.message} /><button onClick={() => window.location.reload()}><RefreshCw size={16} />Reload application</button></main> : this.props.children;
  }
}
function Lab() {
  const [tab, setTab] = useState<Tab>(tabFromHash);
  const [visited, setVisited] = useState<Set<Tab>>(() => new Set([tabFromHash()]));
  const health = useResource(signal => request('/api/health', healthSchema, undefined, signal));
  const runs = useResource(signal => request('/api/runs', runsSchema, undefined, signal));
  const [selection, setSelection] = useState('');
  const [run, setRun] = useState<Run>();
  const [imports, setImports] = useState<{ key: string; name: string; run: Run }[]>([]);
  const [source, setSource] = useState('Local API');
  const [runLoading, setRunLoading] = useState(false);
  const [runError, setRunError] = useState('');
  const [showNew, setShowNew] = useState(false);
  const [showConfig, setShowConfig] = useState(false);
  const [selectedOrder, setSelectedOrder] = useState('');
  const [verification, setVerification] = useState<ReplayResult>();
  const [verifying, setVerifying] = useState(false);
  const [verifyError, setVerifyError] = useState('');
  const [revision, setRevision] = useState(0);
  const inputRef = useRef<HTMLInputElement>(null);
  const requestRef = useRef<AbortController | null>(null);
  const selectionRef = useRef('');
  const playback = usePlayback(run?.events.length ?? 0, `${selection}:${revision}`);
  const hasRunView = tab === 'replay' || tab === 'orders';
  useEffect(() => {
    const onHash = () => { const next = tabFromHash(); setTab(next); setVisited(current => new Set(current).add(next)); };
    window.addEventListener('hashchange', onHash);
    return () => { window.removeEventListener('hashchange', onHash); requestRef.current?.abort(); };
  }, []);
  useEffect(() => { if (!hasRunView && playback.playing) playback.jump(playback.index); }, [hasRunView, playback]);

  async function selectRun(key: string) {
    requestRef.current?.abort();
    const controller = new AbortController();
    requestRef.current = controller;
    selectionRef.current = key;
    setSelection(key); setRun(undefined); setRunError(''); setSelectedOrder(''); setVerification(undefined); setVerifyError('');
    playback.jump(0);
    const local = imports.find(item => item.key === key);
    if (local) { setRun(local.run); setSource(`Imported JSON: ${local.name}`); setRunLoading(false); return; }
    if (!key) { setRunLoading(false); return; }
    setRunLoading(true); setSource('Local API');
    try {
      const data = await request(`/api/runs/${encodeURIComponent(key.slice(4))}`, runSchema, undefined, controller.signal);
      if (!controller.signal.aborted) setRun(data);
    } catch (cause) { if (!controller.signal.aborted) setRunError(errorText(cause)); }
    finally { if (!controller.signal.aborted) setRunLoading(false); }
  }
  useEffect(() => {
    const firstRun = runs.data?.runs.find(entry => entry.mode === 'simulation' && entry.status === 'completed');
    if (!selectionRef.current && firstRun) void selectRun(`api:${firstRun.id}`);
  // The initial selection is made only when the first run list arrives.
  // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [runs.data]);

  function navigate(next: Tab) {
    setTab(next); setVisited(current => new Set(current).add(next)); window.location.hash = next;
  }
  function acceptRun(data: Run) {
    requestRef.current?.abort();
    selectionRef.current = `api:${data.run_id}`;
    setSelection(selectionRef.current); setRun(data); setSource('Local API'); setRunLoading(false); setRunError('');
    setSelectedOrder(''); setVerification(undefined); setVerifyError(''); setRevision(value => value + 1);
    setShowNew(false); navigate('replay'); void runs.reload(); void health.reload();
  }
  async function importRun(event: ChangeEvent<HTMLInputElement>) {
    const file = event.target.files?.[0]; event.target.value = '';
    if (!file) return;
    setRunError('');
    try {
      if (file.size > 256 * 1024 * 1024) throw new Error('Run JSON files must not exceed 256 MiB');
      const data = parseContract(runSchema, JSON.parse(await file.text()), file.name);
      requestRef.current?.abort();
      const key = `import:${crypto.randomUUID()}`;
      setImports(current => [...current, { key, name: file.name, run: data }]);
      selectionRef.current = key; setSelection(key); setRun(data); setSource(`Imported JSON: ${file.name}`);
      setRunLoading(false); setSelectedOrder(''); setVerification(undefined); setVerifyError('');
      setRevision(value => value + 1); navigate('replay');
    } catch (cause) { setRunError(errorText(cause)); }
  }
  async function verifyRun() {
    if (!run || !selection.startsWith('api:')) return;
    const key = selection;
    setVerifying(true); setVerifyError('');
    try {
      const result = await request(`/api/runs/${encodeURIComponent(run.run_id)}/replay`, replaySchema, {});
      if (selectionRef.current === key) setVerification(result);
    } catch (cause) { if (selectionRef.current === key) setVerifyError(errorText(cause)); }
    finally { setVerifying(false); }
  }
  const runEntries = runs.data?.runs.filter(entry => entry.mode === 'simulation' && entry.status === 'completed') ?? [];
  return <div className="app-shell terminal-shell"><aside className="terminal-sidebar">
    <a className="terminal-brand" href="#overview" onClick={event => { event.preventDefault(); navigate('overview'); }}><span className="terminal-brand-mark"><Activity size={20} /></span><span><strong>QUANT</strong><small>TRADING SYSTEMS LAB</small></span></a>
    <div className="environment-tag"><span className="environment-dot" />SIMULATION ENVIRONMENT</div>
    <nav className="side-nav" aria-label="Research workspaces">
      <span className="nav-label">TRADING DESK</span>
      {tabs.filter(({ id }) => ['overview', 'replay', 'orders'].includes(id)).map(({ id, label, icon: Icon }) => <a className="side-nav-link" title={label} href={`#${id}`} key={id} aria-current={tab === id ? 'page' : undefined} onClick={event => { event.preventDefault(); navigate(id); }}><Icon size={17} /><span className="nav-text">{label}</span></a>)}
      <span className="nav-label research-nav-label">RESEARCH & RISK</span>
      {tabs.filter(({ id }) => ['simulations', 'protocol', 'experiments', 'analytics'].includes(id)).map(({ id, label, icon: Icon }) => <a className="side-nav-link" title={label} href={`#${id}`} key={id} aria-current={tab === id ? 'page' : undefined} onClick={event => { event.preventDefault(); navigate(id); }}><Icon size={17} /><span className="nav-text">{label}</span></a>)}
    </nav>
    <div className="sidebar-session"><span className="sidebar-label">ACTIVE SIMULATION</span><strong className="mono">{run?.run_id.slice(0, 8) ?? 'NO RUN LOADED'}</strong>{run ? <><span className="sidebar-session-detail">Seed {run.config.seed} · {format(run.events.length)} events</span><Badge tone={run.summary.trace_verified && run.summary.recovery_verified ? 'buy' : 'warning'}>{run.summary.trace_verified && run.summary.recovery_verified ? 'TRACE VERIFIED' : 'CHECK TRACE'}</Badge></> : <button className="sidebar-new-run" onClick={() => setShowNew(true)}><Plus size={14} />Create simulation</button>}</div>
    <div className="sidebar-connection"><span className={`connection-light ${health.data?.ready && !health.error ? 'connected' : ''}`} /><span>{health.loading ? 'Connecting to engine' : health.error ? 'Engine unavailable' : health.data?.ready ? 'Local engine ready' : 'Engine initializing'}</span><IconButton icon={RefreshCw} label="Refresh API status" disabled={health.loading} onClick={() => void health.reload()} /></div>
  </aside><div className="terminal-main"><header className="terminal-topbar"><div className="topbar-location"><span>RESEARCH TERMINAL</span><b>/</b><strong>{tabs.find(item => item.id === tab)?.label ?? 'Overview'}</strong></div><label className="topbar-run"><span>ACTIVE RUN</span><select aria-label="Active simulation run" value={selection} onChange={event => void selectRun(event.target.value)}><option value="" disabled>{runs.loading ? 'Loading runs…' : 'Select a simulation'}</option>{runEntries.map(entry => <option value={`api:${entry.id}`} key={entry.id}>{entry.id.slice(0, 8)} · seed {entry.seed}</option>)}{run && selection.startsWith('api:') && !runEntries.some(entry => entry.id === run.run_id) && <option value={selection}>{run.run_id.slice(0, 8)}</option>}{imports.map(entry => <option value={entry.key} key={entry.key}>{entry.run.run_id.slice(0, 8)} · imported</option>)}</select></label><div className="topbar-state"><span className="simulation-pill"><span />SIMULATION ONLY</span>{health.data && <span className="engine-version">ENGINE v{health.data.version}</span>}<span className="local-indicator"><Circle size={7} fill="currentColor" className={health.data?.ready && !health.error ? 'buy' : 'status-offline'} />LOCAL</span></div></header>
    <main className="workspace"><ErrorNotice message={health.error} retry={() => void health.reload()} />
      <div hidden={!hasRunView}><div className="page-heading"><div><h1>{tab === 'orders' ? 'Order management' : 'Simulation replay'}</h1><div className="source-line"><Badge tone="blue">{run?.mode ?? 'Simulation'}</Badge><span>{source}</span><span>Virtual time · price scale 100</span></div></div><div className="actions"><input className="sr-only" type="file" accept=".json,application/json" ref={inputRef} aria-label="Import run JSON file" onChange={importRun} /><IconButton icon={FileUp} label="Import run JSON" onClick={() => inputRef.current?.click()} /><IconButton icon={Download} label="Export run JSON" disabled={!run} onClick={() => run && downloadJSON(run, `${run.run_id}.json`)} /><button className="primary" onClick={() => setShowNew(true)}><Plus size={16} />New run</button></div></div>
      <div className="run-toolbar"><label className="run-picker"><span>Run</span><select aria-label="Select run" value={selection} onChange={e => void selectRun(e.target.value)}><option value="" disabled>{runs.loading ? 'Loading runs...' : 'Select a run'}</option>{runEntries.map(entry => <option value={`api:${entry.id}`} key={entry.id}>{entry.id.slice(0, 8)} · seed {entry.seed} · {format(entry.event_count)} events</option>)}{run && selection.startsWith('api:') && !runEntries.some(entry => entry.id === run.run_id) && <option value={selection}>{run.run_id}</option>}{imports.map(entry => <option value={entry.key} key={entry.key}>{entry.run.run_id} · imported {entry.name}</option>)}</select></label><IconButton icon={RefreshCw} label="Refresh run list" disabled={runs.loading} onClick={() => void runs.reload()} />{run && <><span className="run-meta">Seed <b>{run.config.seed}</b></span><span className="run-meta">{strategyLabels[run.config.strategy ?? 'inventory_skew']}</span><span className="run-meta"><b>{format(run.events.length)}</b> events</span><span className="run-meta">Fault <b>{run.config.fault}</b></span><button className="quiet" onClick={() => setShowConfig(value => !value)} aria-expanded={showConfig}>Configuration</button><button className="verify-button" onClick={() => void verifyRun()} disabled={verifying || !selection.startsWith('api:')} title={selection.startsWith('import:') ? 'Verification requires a server run' : 'Verify persisted replay'}>{verifying ? <LoaderCircle size={15} className="spin" /> : <CheckCheck size={15} />}{verifying ? 'Verifying' : 'Verify replay'}</button></>}</div>
      {showConfig && run && <div className="run-configuration"><div className="section-heading"><h2>Run configuration</h2><IconButton icon={X} label="Close configuration" onClick={() => setShowConfig(false)} /></div><Facts values={run.config} /><RawData value={{ summary: run.summary, verification: run.verification }} label="Run summary and verification" /></div>}
      <ErrorNotice message={runs.error} retry={() => void runs.reload()} /><ErrorNotice message={runError} retry={selection ? () => void selectRun(selection) : undefined} /><ErrorNotice message={verifyError} retry={() => void verifyRun()} />
      {verification && <div className={`verification-result ${verification.verified ? 'verified' : 'failed'}`}><Badge tone={verification.verified ? 'buy' : 'sell'}>{verification.verified ? 'Replay verified' : 'Replay mismatch'}</Badge><span>{describe(verification.detail)}</span><RawData value={verification} label="Verification result" /></div>}
      {runLoading || (runs.loading && !run) ? <Empty title="Loading run data" loading /> : run ? <><ReplayTransport playback={playback} events={run.events} />{run.events.length === 0 ? <Empty title="This run contains no events" /> : <Suspense fallback={<Empty title="Loading workspace" loading />}>{tab === 'orders' ? <Orders key={selection} run={run} index={playback.index} selectedId={selectedOrder} setSelectedId={setSelectedOrder} onEvent={index => { playback.jump(index); navigate('replay'); }} /> : <Replay key={selection} run={run} index={playback.index} onSelect={playback.jump} onOrder={id => { setSelectedOrder(id); navigate('orders'); }} />}</Suspense>}</> : !runError && !runs.error && <Empty title="No simulation run selected" detail={runEntries.length ? undefined : 'No runs available'} />}
      </div>
      <Suspense fallback={<Empty title="Loading workspace" loading />}>{visited.has('overview') && <div hidden={tab !== 'overview'}><Overview healthReady={Boolean(health.data?.ready && !health.error)} apiVersion={health.data?.version} run={run} entries={runEntries} loading={runs.loading} onNavigate={navigate} onSelectRun={id => void selectRun(`api:${id}`)} onNewRun={() => setShowNew(true)} /></div>}{visited.has('simulations') && <div hidden={tab !== 'simulations'}><Simulations run={run} onRun={id => { navigate('replay'); void selectRun(`api:${id}`); void runs.reload(); }} /></div>}{visited.has('protocol') && <div hidden={tab !== 'protocol'}><Protocol active={tab === 'protocol'} /></div>}{visited.has('experiments') && <div hidden={tab !== 'experiments'}><Experiments /></div>}{tab === 'analytics' && <Analytics run={run} entries={runEntries} selection={selection} onSelect={key => void selectRun(key)} loading={runLoading} runError={runError} />}</Suspense>
    </main><footer className="app-footer"><span>QUANT TRADING SYSTEMS LAB</span><span>SIMULATION MODE · EVENT SOURCES ARE SYNTHETIC OR USER SUPPLIED</span></footer></div>{showNew && <NewRunModal onClose={() => setShowNew(false)} onCreated={acceptRun} />}</div>;
}
export default function App() { return <ErrorBoundary><Lab /></ErrorBoundary>; }
