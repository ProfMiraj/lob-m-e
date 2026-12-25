import { useSyncExternalStore } from 'react';
import Panel from '../Panel';
import { usePoll } from '../api';
import { FEED_TEXT, feed } from '../feed';
import LatencyPanel from '../latency';
import { FeedLine, TradesPanel } from '../market';

type Health = { status: string; version: string };

const readHealth = async (res: Response): Promise<Health> => {
  const body = await res.json();
  if (!res.ok || typeof body.status !== 'string' || typeof body.version !== 'string') throw new Error('no health');
  return body;
};
const newest = (_: Health | null | undefined, answer?: Health) => answer ?? null; // so an old "ok" goes away

export default function Overview() {
  const view = useSyncExternalStore(feed.subscribe, feed.getView);
  const health = usePoll('/api/health', readHealth, newest); // undefined: no answer yet. null: no usable one
  const { status, book } = view;
  const live = status === 'live';
  return (
    <section>
      <h1>Overview</h1>
      <FeedLine view={view} />
      <div className="grid">
        <Panel title="System status" cols={['Component', 'State', 'Version']}>
          <tr>
            <td>Core</td>
            <td className={health === undefined ? 'stale' : health?.status === 'ok' ? undefined : 'warn'}>
              {health === undefined ? 'CHECKING' : health?.status.toUpperCase() ?? 'UNREACHABLE'}
            </td>
            <td>{health?.version}</td>
          </tr>
          <tr>
            <td>Market data feed</td>
            <td className={live ? undefined : 'stale'}>{FEED_TEXT[status]}</td>
            <td />
          </tr>
        </Panel>
        <div className="book">
          <Panel title="Top of book" cols={['Symbol', 'Bid', 'Ask']} pending={FEED_TEXT[status]}>
            {book && (
              <tr className={live ? undefined : 'stale'}>
                <td>{book.symbol}</td>
                <td className={live ? 'bid' : undefined}>{book.bids[0]?.price}</td>
                <td className={live ? 'ask' : undefined}>{book.asks[0]?.price}</td>
              </tr>
            )}
          </Panel>
          <TradesPanel title="Recent trades" view={view} limit={10} />
        </div>
        <LatencyPanel />
      </div>
    </section>
  );
}
