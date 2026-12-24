// Live market data from the core's WebSocket (T23). Contract: docs/api.md, "WebSocket market data".
// It applies the server's snapshots and diffs and orders levels for display. No matching, no P&L.
export type Level = { price: string; quantity: number }; // decimal string as sent; integer lots
export type Trade = Level & { aggressor_side: 'buy' | 'sell' };
type Snapshot = {
  type: 'snapshot'; symbol: string; sequence: number; bids: Level[]; asks: Level[]; trades: Trade[];
};
type Diff = {
  type: 'diff'; symbol: string; sequence: number; levels: (Level & { side: 'buy' | 'sell' })[]; trades: Trade[];
};

// Only 'live' data is current. In the other states `book` is the last known one, if there is one.
type Status = 'offline' | 'stale' | 'live';
export type FeedView = {
  status: Status;
  book?: { symbol: string; sequence: number; bids: Level[]; asks: Level[]; trades: Trade[] };
};
export const FEED_TEXT: Record<Status, string> = {
  offline: 'FEED NOT CONNECTED', stale: 'FEED STALE', live: 'FEED LIVE',
};

export const DEPTH = 20; // levels shown per side
const TAPE = 100; // trades kept, the server's bound
const WS_PATH = '/ws/'; // Caddy sends /ws/* to core
const RENDER_MS = 100;
const RETRY_MS = 2000;
const SILENCE_MS = 15000; // a dead link shows as live for up to twice this

type Timer = ReturnType<typeof setTimeout>;
const totals = (levels: Level[]) => new Map(levels.map((l) => [l.price, l.quantity]));
// shortcut: sorts the whole side at each render, keep a sorted array if a deep book makes this slow.
const best = (side: Map<string, number>, sign: 1 | -1): Level[] =>
  [...side].sort(([a], [b]) => sign * (Number(a) - Number(b))).slice(0, DEPTH)
    .map(([price, quantity]) => ({ price, quantity }));

class Feed {
  private listeners = new Set<() => void>();
  private socket?: WebSocket;
  private link?: Timer; // the pending retry or silence check
  private render?: Timer;
  private status: Status = 'offline';
  private book?: {
    symbol: string; sequence: number; buy: Map<string, number>; sell: Map<string, number>; trades: Trade[];
  };
  private view: FeedView = { status: 'offline' };

  // For useSyncExternalStore: connected while something on the page subscribes.
  subscribe = (listener: () => void) => {
    this.listeners.add(listener);
    if (this.listeners.size === 1) this.connect();
    return () => {
      this.listeners.delete(listener);
      if (this.listeners.size > 0) return;
      this.disconnect();
      this.book = undefined;
      this.publish();
    };
  };
  getView = () => this.view;

  private connect() {
    this.socket = new WebSocket(window.location.origin.replace(/^http/, 'ws') + WS_PATH);
    this.socket.onmessage = (e) => this.receive(e.data);
    this.socket.onclose = () => this.drop();
    this.after(SILENCE_MS, () => this.drop());
  }

  private disconnect() {
    clearTimeout(this.link);
    this.status = 'offline';
    if (!this.socket) return;
    this.socket.onmessage = this.socket.onclose = null; // no late event may reach the next connection
    this.socket.close();
    this.socket = undefined;
  }

  private drop() {
    this.disconnect();
    this.publish();
    this.after(RETRY_MS, () => this.connect());
  }

  private after(ms: number, then: () => void) {
    clearTimeout(this.link);
    this.link = setTimeout(then, ms);
  }

  private receive(data: string) {
    // The contract has no heartbeat, so a quiet market looks like a dead link. Ask for a snapshot:
    // no answer means that the link is dead.
    this.after(SILENCE_MS, () => {
      this.resnapshot();
      this.after(SILENCE_MS, () => this.drop());
    });
    try {
      const m: Snapshot | Diff = JSON.parse(data);
      if (m.type === 'snapshot') {
        this.book = {
          symbol: m.symbol, sequence: m.sequence, buy: totals(m.bids), sell: totals(m.asks), trades: [...m.trades],
        };
        this.status = 'live';
      } else if (m.type === 'diff' && this.status === 'live' && this.book && m.sequence > this.book.sequence) {
        if (m.sequence !== this.book.sequence + 1) return this.gap();
        for (const { side, price, quantity } of m.levels) {
          if (quantity === 0) this.book[side].delete(price);
          else this.book[side].set(price, quantity);
        }
        this.book.trades = [...this.book.trades, ...m.trades].slice(-TAPE);
        this.book.sequence = m.sequence;
      } else return; // stale, or already in the state: dropped
      this.render ??= setTimeout(() => this.publish(), RENDER_MS);
    } catch {
      this.gap(); // unreadable: a change may be lost
    }
  }

  private gap() {
    if (this.status === 'stale') return; // one request per gap
    this.status = 'stale';
    this.resnapshot();
    this.publish(); // not throttled: old data must not look live
  }

  private resnapshot() {
    this.socket?.send(JSON.stringify({ type: 'resnapshot' }));
  }

  private publish() {
    clearTimeout(this.render);
    this.render = undefined;
    const b = this.book;
    this.view = {
      status: this.status,
      book: b && {
        symbol: b.symbol, sequence: b.sequence, bids: best(b.buy, -1), asks: best(b.sell, 1), trades: b.trades,
      },
    };
    this.listeners.forEach((listener) => listener());
  }
}

export const feed = new Feed();
