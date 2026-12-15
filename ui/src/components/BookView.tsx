import { useMemo } from 'react';
import { Area, AreaChart, CartesianGrid, ResponsiveContainer, Tooltip, XAxis, YAxis } from 'recharts';
import type { Book } from '../contract';
import { format, money } from '../api';
import { Empty } from './Common';

export function depthPoints(book: Book, scale: number) {
  let buys = 0;
  let sells = 0;
  const bids = [...book.bids].sort((a, b) => b.price_ticks - a.price_ticks).map(level => ({ price: level.price_ticks / scale, bids: buys += level.quantity }));
  const asks = [...book.asks].sort((a, b) => a.price_ticks - b.price_ticks).map(level => ({ price: level.price_ticks / scale, asks: sells += level.quantity }));
  return [...bids.reverse(), ...asks].sort((a, b) => a.price - b.price);
}

export function BookView({ book, scale = 100 }: { book?: Book; scale?: number }) {
  const depth = useMemo(() => book ? depthPoints(book, scale) : [], [book, scale]);
  if (!book || (!book.bids.length && !book.asks.length)) return <Empty title="No resting liquidity" />;
  const bids = [...book.bids].sort((a, b) => b.price_ticks - a.price_ticks);
  const asks = [...book.asks].sort((a, b) => a.price_ticks - b.price_ticks);
  const rows = Math.max(bids.length, asks.length);
  const max = Math.max(1, ...book.bids.map(row => row.quantity), ...book.asks.map(row => row.quantity));
  return <div className="book-view"><div className="book-meta"><span><i className="legend-dot buy-dot" />Bid {format(bids.reduce((n, level) => n + level.quantity, 0))}</span><span className="mono">Spread {bids[0] && asks[0] ? money(asks[0].price_ticks - bids[0].price_ticks, scale) : '-'}</span><span><i className="legend-dot sell-dot" />Ask {format(asks.reduce((n, level) => n + level.quantity, 0))}</span></div>
    <div className="chart depth-chart" role="img" aria-label="Cumulative book depth by price"><ResponsiveContainer width="100%" height="100%" minWidth={0}><AreaChart data={depth} margin={{ top: 10, right: 14, bottom: 0, left: -15 }}><CartesianGrid strokeDasharray="3 3" vertical={false} stroke="#e6e8e9" /><XAxis dataKey="price" type="number" domain={['dataMin', 'dataMax']} tickFormatter={value => format(value, Math.log10(scale))} tick={{ fontSize: 10 }} /><YAxis tick={{ fontSize: 10 }} /><Tooltip labelFormatter={value => `Price ${format(Number(value), Math.log10(scale))}`} /><Area type="stepAfter" dataKey="bids" name="Bid quantity" stroke="#07865e" fill="#d2eee3" isAnimationActive={false} /><Area type="stepAfter" dataKey="asks" name="Ask quantity" stroke="#d74751" fill="#f9dce0" isAnimationActive={false} /></AreaChart></ResponsiveContainer></div>
    <div className="table-scroll ladder-scroll"><table className="ladder"><thead><tr><th>Bid qty</th><th>Bid price</th><th>Ask price</th><th>Ask qty</th></tr></thead><tbody>{Array.from({ length: rows }, (_, index) => <tr key={index}><td className="buy depth-cell">{bids[index] && <><span className="depth-fill bid-fill" style={{ width: `${100 * bids[index].quantity / max}%` }} /><span>{format(bids[index].quantity)}</span></>}</td><td className="buy">{bids[index] ? money(bids[index].price_ticks, scale) : '-'}</td><td className="sell">{asks[index] ? money(asks[index].price_ticks, scale) : '-'}</td><td className="sell depth-cell">{asks[index] && <><span className="depth-fill ask-fill" style={{ width: `${100 * asks[index].quantity / max}%` }} /><span>{format(asks[index].quantity)}</span></>}</td></tr>)}</tbody></table></div>
  </div>;
}
