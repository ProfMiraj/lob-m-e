import { useEffect, useState, useSyncExternalStore } from 'react';
import Panel from '../Panel';
import { FEED_TEXT, feed } from '../feed';
import { FeedLine, TradesPanel } from '../market';

const POLL_MS = 10000;
const TIMEOUT_MS = 3000;

type Health = { status: string; version: string };

// GET /health while the page is open. undefined: no answer yet. null: the last request got no usable answer.
function useCoreHealth() {
  const [health, setHealth] = useState<Health | null>();
  useEffect(() => {
    let open = true;
    let timer: ReturnType<typeof setTimeout>;
    let request: AbortController;
    const poll = async () => {
      request = new AbortController();
      timer = setTimeout(() => request.abort(), TIMEOUT_MS);
      let next: Health | null = null;
      try {
        const res = await fetch('/api/health', { signal: request.signal, cache: 'no-store' });
        const body = await res.json();
        if (res.ok && typeof body.status === 'string' && typeof body.version === 'string') next = body;
      } catch {
        // Failed, timed out or unreadable: next stays null, so an old "ok" goes away.
      }
      if (!open) return;
      clearTimeout(timer);
      setHealth(next);
      timer = setTimeout(poll, POLL_MS);
    };
    poll();
    return () => {
      open = false;
      clearTimeout(timer);
      request.abort();
    };
  }, []);
  return health;
}

export default function Overview() {
  const view = useSyncExternalStore(feed.subscribe, feed.getView);
  const health = useCoreHealth();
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
        <Panel title="Latency" cols={['Path', 'p50 µs', 'p99 µs', 'Samples']}
          pending="NOT IN THE CORE API YET (T28)" />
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
      </div>
    </section>
  );
}
