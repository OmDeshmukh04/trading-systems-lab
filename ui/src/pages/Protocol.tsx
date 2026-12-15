import { useEffect, useRef, useState, type ChangeEvent } from 'react';
import { ArrowUpRight, Download, FileUp, LoaderCircle, RefreshCw, Search } from 'lucide-react';
import { protocolSchema, type Protocol as ProtocolData } from '../contract';
import { downloadJSON, errorText, fileBase64, format, request } from '../api';
import { usePlayback, useResource } from '../hooks';
import { Badge, Empty, ErrorNotice, Facts, IconButton, Pager, RawData, ReplayTransport, Section, Stat } from '../components/Common';
import { BookView } from '../components/BookView';

export default function Protocol({ active }: { active: boolean }) {
  const resource = useResource(signal => request('/api/protocol', protocolSchema, undefined, signal));
  const [uploaded, setUploaded] = useState<ProtocolData>();
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const [revision, setRevision] = useState(0);
  const [type, setType] = useState('');
  const [search, setSearch] = useState('');
  const [page, setPage] = useState(0);
  const fileRef = useRef<HTMLInputElement>(null);
  const data = uploaded ?? resource.data;
  const playback = usePlayback(data?.events.length ?? 0, `${data?.source ?? ''}:${revision}`);
  const event = data?.events[playback.index];
  useEffect(() => { if (!active && playback.playing) playback.jump(playback.index); }, [active, playback]);
  const filtered = (data?.events ?? []).map((event, index) => ({ event, index })).filter(({ event }) => (!type || event.type === type) && (!search || `${event.seq} ${event.description}`.toLowerCase().includes(search.toLowerCase())));
  useEffect(() => { setPage(0); }, [type, search, revision]);
  useEffect(() => {
    const target = filtered.findIndex(row => row.index === playback.index);
    if (target >= 0) setPage(Math.floor(target / 50));
  // Filtering resets pagination separately; replay changes follow the cursor.
  // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [playback.index]);
  const safePage = Math.min(page, Math.max(0, Math.ceil(filtered.length / 50) - 1));
  async function upload(event: ChangeEvent<HTMLInputElement>) {
    const file = event.target.files?.[0];
    event.target.value = '';
    if (!file) return;
    setBusy(true); setError(''); playback.jump(playback.index);
    try {
      if (file.size > 4 * 1024 * 1024) throw new Error('ITCH files must not exceed 4 MiB');
      const result = await request('/api/protocol', protocolSchema, { filename: file.name, base64: await fileBase64(file) });
      setUploaded(result); setType(''); setSearch(''); setRevision(value => value + 1);
    } catch (cause) { setError(errorText(cause)); }
    finally { setBusy(false); }
  }
  async function reload() {
    setUploaded(undefined); setError(''); setRevision(value => value + 1);
    await resource.reload();
  }
  return <><div className="page-heading"><div><h1>Protocol reconstruction</h1><div className="source-line"><Badge>Historical reconstruction</Badge><span>{data?.source ?? 'Local API'}</span></div></div><div className="actions"><input type="file" className="sr-only" ref={fileRef} aria-label="ITCH file" onChange={upload} /><IconButton icon={Download} label="Export protocol JSON" disabled={!data || busy} onClick={() => data && downloadJSON(data, 'protocol-reconstruction.json')} /><IconButton icon={RefreshCw} label="Refresh protocol data" disabled={busy || resource.loading} onClick={() => void reload()} /><button onClick={() => fileRef.current?.click()} disabled={busy || resource.loading}>{busy ? <LoaderCircle size={16} className="spin" /> : <FileUp size={16} />}Import ITCH</button></div></div>
    <ErrorNotice message={error || (!uploaded ? resource.error : '')} retry={() => void reload()} />
    {(resource.loading && !data) || busy ? <Empty title={busy ? 'Reconstructing ITCH stream' : 'Loading protocol data'} loading /> : null}
    {data && <><div className="stats-row"><Stat label="Messages" value={format(data.summary.messages)} /><Stat label="Live orders" value={event ? format(event.live_orders) : '-'} sub="At replay cursor" /><Stat label="Executed quantity" value={format(data.summary.executed_quantity)} sub="Entire source" /><Stat label="Unsupported" value={format(data.summary.unsupported)} /><Stat label="Price scale" value="10,000" /></div><ReplayTransport playback={playback} events={data.events} label="Source timestamp" /><div className="protocol-upper"><Section title="Reconstructed book" action={<Badge>{event ? `#${event.seq}` : 'Empty'}</Badge>}><BookView book={event ? { bids: event.bids, asks: event.asks } : undefined} scale={data.price_scale} /></Section><Section title="Message inspector" className="inspector">{event ? <><div className="inspector-title"><Badge tone="blue">Type {event.type}</Badge><strong>Sequence {event.seq}</strong></div><p className="event-detail">{event.description}</p><Facts values={{ source_timestamp_ns: event.time_ns, live_orders: event.live_orders, price_scale: data.price_scale }} /><RawData value={event} label="Message payload" /></> : <Empty title="No protocol messages" />}<div className="supported-types"><span>Supported types</span><div>{data.supported_types.map(value => <Badge key={value}>{value}</Badge>)}</div></div></Section></div><Section title="Message stream" action={<span className="muted">{format(filtered.length)} messages</span>}><div className="filter-bar"><div className="search-box"><Search size={15} /><input aria-label="Search protocol messages" placeholder="Sequence or description" value={search} onChange={e => setSearch(e.target.value)} /></div><select aria-label="Message type" value={type} onChange={e => setType(e.target.value)}><option value="">All types</option>{[...new Set(data.events.map(event => event.type))].map(value => <option key={value}>{value}</option>)}</select></div>{filtered.length ? <div className="table-scroll"><table><thead><tr><th>Sequence</th><th>Timestamp ns</th><th>Type</th><th>Description</th><th>Live orders</th></tr></thead><tbody>{filtered.slice(safePage * 50, (safePage + 1) * 50).map(({ event, index }) => <tr key={event.seq} className={index === playback.index ? 'selected-row' : ''}><td><button className="table-link" onClick={() => playback.jump(index)}>{event.seq}<ArrowUpRight size={12} /></button></td><td className="mono">{format(event.time_ns)}</td><td><Badge>{event.type}</Badge></td><td>{event.description}</td><td>{format(event.live_orders)}</td></tr>)}</tbody></table></div> : <Empty title="No matching messages" />}<Pager page={safePage} total={filtered.length} size={50} setPage={setPage} /></Section></>}
    {!data && !resource.loading && !resource.error && <Empty title="No protocol data available" />}
  </>;
}
