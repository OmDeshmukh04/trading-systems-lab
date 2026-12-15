import { lazy, Suspense, useState } from 'react';
import { Activity, BarChart3, Radio, ShieldAlert } from 'lucide-react';
import type { Run } from '../contract';
import { Badge, Empty } from '../components/Common';

const MonteCarlo = lazy(() => import('./Analytics'));
const Study = lazy(() => import('./Studies'));

const modes = [
  { id: 'monte-carlo', label: 'Monte Carlo', eyebrow: 'PRICE RISK', description: 'Seeded GBM terminal-price distribution, VaR / expected shortfall, convergence, and analytical moment checks.', icon: BarChart3 },
  { id: 'strategy', label: 'Strategy sweep', eyebrow: 'POLICY COMPARISON', description: 'Compare inventory-skew, midpoint, and microprice policies on paired seeds and a shared external order stream.', icon: Activity },
  { id: 'latency', label: 'Delivery stress', eyebrow: 'LATENCY SCENARIOS', description: 'Stress feed and report delivery delays while retaining the same simulation seed for each paired comparison.', icon: Radio },
  { id: 'fault', label: 'Fault & recovery', eyebrow: 'FEED INTEGRITY', description: 'Compare clean delivery, sequence gaps, feed disconnects, and duplicate messages through replay and recovery gates.', icon: ShieldAlert },
] as const;
type Mode = typeof modes[number]['id'];
type Sweep = Exclude<Mode, 'monte-carlo'>;

export default function Simulations({ run, onRun }: { run?: Run; onRun: (id: string) => void }) {
  const [mode, setMode] = useState<Mode>('monte-carlo');
  const active = modes.find(item => item.id === mode)!;
  return <div className="simulation-studio">
    <div className="page-heading simulation-heading"><div><div className="eyebrow"><span className="eyebrow-mark" />MODEL & SCENARIO WORKBENCH</div><h1>Simulation studio</h1><div className="source-line"><Badge tone="blue">4 SIMULATION MODES</Badge><span>Deterministic seeds · local compute · replayable outputs</span></div></div></div>
    <div className="simulation-mode-tabs" role="tablist" aria-label="Simulation mode">
      {modes.map((item, index) => { const Icon = item.icon; return <button key={item.id} id={`simulation-tab-${item.id}`} className="simulation-mode-tab" role="tab" aria-selected={mode === item.id} aria-controls="simulation-mode-panel" tabIndex={mode === item.id ? 0 : -1} onClick={() => setMode(item.id)}><span className="simulation-tab-index">0{index + 1}</span><Icon size={16} /><span className="simulation-tab-copy"><strong>{item.label}</strong><small>{item.eyebrow}</small></span></button>; })}
    </div>
    <div className="simulation-mode-summary"><div><span className="mode-summary-label">ACTIVE MODEL</span><strong>{active.label}</strong><p>{active.description}</p></div><Badge tone={mode === 'monte-carlo' ? 'blue' : 'buy'}>{mode === 'monte-carlo' ? 'SEEDED PRICE MODEL' : 'C++ EVENT ENGINE'}</Badge></div>
    <div className="simulation-mode-panel" id="simulation-mode-panel" role="tabpanel" aria-labelledby={`simulation-tab-${mode}`}>
      <Suspense fallback={<Empty title="Loading simulation module" loading />}>
        {mode === 'monte-carlo' ? <MonteCarlo /> : <Study key={mode} run={run} onRun={onRun} initialSweep={mode as Sweep} />}
      </Suspense>
    </div>
    <p className="simulation-footnote">Monte Carlo models terminal price risk with GBM; scenario sweeps run the local event simulator. These models do not use live market feeds or claim trading profitability.</p>
  </div>;
}
