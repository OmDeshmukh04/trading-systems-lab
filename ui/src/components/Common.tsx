import { useEffect, useRef, useState, type ReactNode, type ButtonHTMLAttributes } from 'react';
import { AlertCircle, ChevronLeft, ChevronRight, Database, LoaderCircle, Pause, Play, RefreshCw, SkipBack, SkipForward, StepBack, StepForward, X, type LucideIcon } from 'lucide-react';
import { describe, format } from '../api';
import type { Playback } from '../hooks';

export function IconButton({ icon: Icon, label, className = '', ...props }: ButtonHTMLAttributes<HTMLButtonElement> & { icon: LucideIcon; label: string }) {
  return <button type="button" {...props} className={`icon-button ${className}`} title={label} aria-label={label}><Icon size={17} aria-hidden="true" /></button>;
}
export function Badge({ children, tone = 'neutral' }: { children: ReactNode; tone?: string }) {
  return <span className={`badge badge-${tone}`}>{children}</span>;
}
export function ErrorNotice({ message, retry }: { message?: string; retry?: () => void }) {
  if (!message) return null;
  return <div role="alert" className="notice error"><AlertCircle size={18} /><span>{message}</span>{retry && <IconButton icon={RefreshCw} label="Retry" onClick={retry} />}</div>;
}
export function Empty({ title, detail, loading = false }: { title: string; detail?: string; loading?: boolean }) {
  const Icon = loading ? LoaderCircle : Database;
  return <div className="empty-state" role={loading ? 'status' : undefined}><Icon size={26} className={loading ? 'spin' : ''} /><strong>{title}</strong>{detail && <span>{detail}</span>}</div>;
}
export function Section({ title, children, action, className = '' }: { title: string; children: ReactNode; action?: ReactNode; className?: string }) {
  return <section className={`section ${className}`}><div className="section-heading"><h2>{title}</h2>{action}</div>{children}</section>;
}
export function Stat({ label, value, sub, tone }: { label: string; value: ReactNode; sub?: ReactNode; tone?: string }) {
  return <div className="stat"><span>{label}</span><strong className={tone}>{value}</strong>{sub && <small>{sub}</small>}</div>;
}
export function Facts({ values }: { values: Record<string, unknown> }) {
  return <dl className="facts">{Object.entries(values).map(([key, value]) => <div key={key}><dt>{key.replaceAll('_', ' ')}</dt><dd>{describe(value)}</dd></div>)}</dl>;
}
export function RawData({ value, label = 'Raw payload' }: { value: unknown; label?: string }) {
  return <details className="raw-data"><summary>{label}</summary><pre>{JSON.stringify(value, null, 2)}</pre></details>;
}
export function Notes({ notes }: { notes: string[] }) {
  return notes.length > 0 && <div className="notes">{notes.map((note, i) => <p key={i}>{note}</p>)}</div>;
}
export function NumberField({ label, value, onChange, min = 0, max, step = 1, unit, disabled }: {
  label: string; value: number; onChange: (value: number) => void; min?: number; max?: number; step?: number | 'any'; unit?: string; disabled?: boolean;
}) {
  return <label className="field"><span>{label}{unit && <small>{unit}</small>}</span><input type="number" required min={min} max={max} step={step} value={Number.isNaN(value) ? '' : value} disabled={disabled} onChange={event => onChange(event.target.value === '' ? NaN : event.target.valueAsNumber)} /></label>;
}
export function Modal({ title, children, onClose, busy }: { title: string; children: ReactNode; onClose: () => void; busy?: boolean }) {
  const ref = useRef<HTMLDialogElement>(null);
  useEffect(() => {
    const previous = document.activeElement as HTMLElement | null;
    ref.current?.showModal();
    return () => { previous?.focus(); };
  }, []);
  return <dialog ref={ref} className="modal" aria-label={title} onCancel={event => { event.preventDefault(); if (!busy) onClose(); }}><div className="modal-heading"><h2>{title}</h2><IconButton icon={X} label="Close dialog" disabled={busy} onClick={onClose} /></div>{children}</dialog>;
}
export function Pager({ page, total, size, setPage }: { page: number; total: number; size: number; setPage: (page: number) => void }) {
  const pages = Math.max(1, Math.ceil(total / size));
  return <div className="pager"><span>{total ? `${format(page * size + 1)}-${format(Math.min(total, (page + 1) * size))}` : '0'} of {format(total)}</span><IconButton icon={ChevronLeft} label="Previous page" disabled={page === 0} onClick={() => setPage(page - 1)} /><span>{page + 1} / {pages}</span><IconButton icon={ChevronRight} label="Next page" disabled={page >= pages - 1} onClick={() => setPage(page + 1)} /></div>;
}
export function ReplayTransport({ playback, events, label = 'Virtual time' }: { playback: Playback; events: { seq: number; time_ns: number }[]; label?: string }) {
  const { index, playing, speed, setSpeed, jump, toggle } = playback;
  const [sequence, setSequence] = useState('');
  const [jumpError, setJumpError] = useState('');
  const event = events[index];
  useEffect(() => { setSequence(String(event?.seq ?? '')); setJumpError(''); }, [event?.seq]);
  return <div className="transport-wrap"><div className="transport">
    <div className="transport-buttons"><IconButton icon={SkipBack} label="First event" disabled={!events.length || index === 0} onClick={() => jump(0)} /><IconButton icon={StepBack} label="Previous event" disabled={!events.length || index === 0} onClick={() => jump(index - 1)} /><IconButton icon={playing ? Pause : Play} label={playing ? 'Pause replay' : 'Play replay'} className="play-button" disabled={events.length < 2} onClick={toggle} /><IconButton icon={StepForward} label="Next event" disabled={!events.length || index === events.length - 1} onClick={() => jump(index + 1)} /><IconButton icon={SkipForward} label="Last event" disabled={!events.length || index === events.length - 1} onClick={() => jump(events.length - 1)} /></div>
    <div className="transport-time"><span>{label}</span><strong>{event ? `${format(event.time_ns)} ns` : '-'}</strong></div>
    <input className="scrubber" aria-label="Replay position" type="range" min={0} max={Math.max(0, events.length - 1)} value={index} disabled={!events.length} onChange={e => jump(Number(e.target.value))} />
    <form className="jump-form" onSubmit={e => { e.preventDefault(); const target = events.findIndex(item => item.seq === Number(sequence)); if (sequence !== '' && target >= 0) { jump(target); setJumpError(''); } else setJumpError('Sequence not found'); }}><label>Seq<input aria-label="Jump to sequence" type="number" min={0} value={sequence} disabled={!events.length} onChange={e => setSequence(e.target.value)} /></label><button type="submit" className="icon-button" title="Jump to sequence" aria-label="Jump" disabled={!events.length}><ChevronRight size={17} /></button></form>
    <label className="speed-label"><span className="sr-only">Playback speed</span><select aria-label="Playback speed" value={speed} onChange={e => setSpeed(Number(e.target.value))}>{[0.25, 0.5, 1, 2, 4, 8].map(value => <option key={value} value={value}>{value}x</option>)}</select></label>
  </div>{jumpError && <div role="alert" className="inline-error">{jumpError}</div>}</div>;
}
