import { useSyncExternalStore } from 'react';
import Panel from '../Panel';
import { DEPTH, FEED_TEXT, feed } from '../feed';
import { FeedLine, TradesPanel } from '../market';

const LADDER = ['Bid qty', 'Bid', 'Ask', 'Ask qty'];

export default function Book() {
  const view = useSyncExternalStore(feed.subscribe, feed.getView);
  const { status, book } = view;
  const live = status === 'live';
  // Side colours mean a current price, so stale rows lose them.
  const tone = (side: 'bid' | 'ask') => (live ? side : undefined);
  const ladder = book && Array.from({ length: Math.max(book.bids.length, book.asks.length) }, (_, i) => (
    <tr key={i} className={live ? undefined : 'stale'}>
      <td>{book.bids[i]?.quantity}</td>
      <td className={tone('bid')}>{book.bids[i]?.price}</td>
      <td className={tone('ask')}>{book.asks[i]?.price}</td>
      <td>{book.asks[i]?.quantity}</td>
    </tr>
  ));
  return (
    <section>
      <h1>Book</h1>
      <FeedLine view={view} />
      <div className="grid book">
        <Panel title={`Depth ladder · best ${DEPTH}`} wide cols={LADDER} pending={FEED_TEXT[status]}>
          {ladder?.length === 0
            ? <tr><td colSpan={LADDER.length} className="stale">NO RESTING ORDERS</td></tr> : ladder}
        </Panel>
        <Panel title="Queue at level" cols={['Priority', 'Order', 'Qty', 'Entered']} pending="NOT SERVED BY THE CORE API" />
        <TradesPanel title="Trades" view={view} />
      </div>
    </section>
  );
}
