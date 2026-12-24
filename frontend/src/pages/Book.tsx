import { useSyncExternalStore } from 'react';
import Panel from '../Panel';
import { DEPTH, FEED_TEXT, feed } from '../feed';

const LADDER = ['Bid qty', 'Bid', 'Ask', 'Ask qty'];
const TRADES = ['Side', 'Price', 'Qty'];
const none = (cols: string[], text: string) => <tr><td colSpan={cols.length} className="stale">{text}</td></tr>;

export default function Book() {
  const { status, book } = useSyncExternalStore(feed.subscribe, feed.getView);
  const live = status === 'live';
  const row = live ? undefined : 'stale';
  // Side colours mean a current price, so stale rows lose them.
  const tone = (side: 'bid' | 'ask') => (live ? side : undefined);
  const ladder = book && Array.from({ length: Math.max(book.bids.length, book.asks.length) }, (_, i) => (
    <tr key={i} className={row}>
      <td>{book.bids[i]?.quantity}</td>
      <td className={tone('bid')}>{book.bids[i]?.price}</td>
      <td className={tone('ask')}>{book.asks[i]?.price}</td>
      <td>{book.asks[i]?.quantity}</td>
    </tr>
  ));
  const trades = book && [...book.trades].reverse().map((t, i) => (
    <tr key={i} className={row}>
      <td className={tone(t.aggressor_side === 'buy' ? 'bid' : 'ask')}>{t.aggressor_side.toUpperCase()}</td>
      <td>{t.price}</td>
      <td>{t.quantity}</td>
    </tr>
  ));
  return (
    <section>
      <h1>Book</h1>
      {book && (
        <p className={live ? 'feed' : 'feed warn'}>
          {book.symbol} · SEQUENCE {book.sequence}
          {!live && ` · ${FEED_TEXT[status]} · LAST KNOWN DATA, NOT LIVE`}
        </p>
      )}
      <div className="grid book">
        <Panel title={`Depth ladder · best ${DEPTH}`} wide cols={LADDER} pending={FEED_TEXT[status]}>
          {ladder?.length === 0 ? none(LADDER, 'NO RESTING ORDERS') : ladder}
        </Panel>
        <Panel title="Queue at level" cols={['Priority', 'Order', 'Qty', 'Entered']} pending="NOT SERVED BY THE CORE API" />
        <Panel title="Trades" cols={TRADES} pending={FEED_TEXT[status]}>
          {trades?.length === 0 ? none(TRADES, 'NO TRADES') : trades}
        </Panel>
      </div>
    </section>
  );
}
