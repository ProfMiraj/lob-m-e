import Panel from './Panel';
import { FEED_TEXT, type FeedView } from './feed';

// Market data parts that / and /book share, so both mark a feed that is not live the same way.
export function FeedLine({ view: { status, book } }: { view: FeedView }) {
  if (!book) return null;
  const live = status === 'live';
  return (
    <p className={live ? 'feed' : 'feed warn'}>
      {book.symbol} · SEQUENCE {book.sequence}
      {!live && ` · ${FEED_TEXT[status]} · LAST KNOWN DATA, NOT LIVE`}
    </p>
  );
}

// Newest first; all the trades that the feed keeps, or the newest `limit`.
export function TradesPanel({ title, view: { status, book }, limit }: { title: string; view: FeedView; limit?: number }) {
  const live = status === 'live';
  const trades = book && [...book.trades].reverse().slice(0, limit).map((t, i) => (
    <tr key={i} className={live ? undefined : 'stale'}>
      <td className={live ? (t.aggressor_side === 'buy' ? 'bid' : 'ask') : undefined}>{t.aggressor_side.toUpperCase()}</td>
      <td>{t.price}</td>
      <td>{t.quantity}</td>
    </tr>
  ));
  return (
    <Panel title={title} cols={['Side', 'Price', 'Qty']} pending={FEED_TEXT[status]}>
      {trades?.length === 0 ? <tr><td colSpan={3} className="stale">NO TRADES</td></tr> : trades}
    </Panel>
  );
}
