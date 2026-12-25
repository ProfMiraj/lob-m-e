import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { act, cleanup, render, screen, within } from '@testing-library/react';
import App from '../App';
import { feed } from '../feed';
import css from '../styles.css?raw';

// No server yet (T17 part 2): a fake socket plays the contract in docs/api.md.
class FakeSocket {
  static all: FakeSocket[] = [];
  onmessage: ((e: { data: string }) => void) | null = null;
  onclose: (() => void) | null = null;
  sent: unknown[] = [];
  closed = false;
  constructor(readonly url: string) { FakeSocket.all.push(this); }
  send(text: string) { this.sent.push(JSON.parse(text)); }
  close() { this.closed = true; }
}

// The contract's ws-snapshot and ws-diff examples; the diff's sequence and content vary per test.
const SNAPSHOT = {
  type: 'snapshot', symbol: 'DEMO', sequence: 6,
  bids: [],
  asks: [{ price: '100.05', quantity: 2 }],
  trades: [
    { price: '100.05', quantity: 2, aggressor_side: 'buy' },
    { price: '100.05', quantity: 1, aggressor_side: 'buy' },
  ],
};
const bid = (price: string, quantity: number) => ({ side: 'buy', price, quantity });
const ask = (price: string, quantity: number) => ({ side: 'sell', price, quantity });
const diff = (sequence: number, levels: unknown[] = [], trades: unknown[] = []) =>
  ({ type: 'diff', symbol: 'DEMO', sequence, levels, trades });
const RESNAPSHOT = { type: 'resnapshot' };

const socket = () => FakeSocket.all[FakeSocket.all.length - 1];
const receiveText = (data: string) => act(() => socket().onmessage?.({ data }));
const receive = (message: unknown) => receiveText(JSON.stringify(message));
const wait = (ms: number) => act(() => { vi.advanceTimersByTime(ms); });
const panel = (name: RegExp) => screen.getByRole('region', { name });
const rows = (name: RegExp) =>
  [...panel(name).querySelectorAll('tbody tr')].map((r) => [...r.querySelectorAll('td')].map((c) => c.textContent));
const LADDER = /^Depth ladder/;
const TRADES = /^Trades/;
const feedState = () => screen.getByRole('status').textContent;

beforeEach(() => {
  vi.useFakeTimers();
  vi.stubGlobal('WebSocket', FakeSocket);
  FakeSocket.all = [];
  window.history.pushState(null, '', '/book');
  render(<App />);
});
afterEach(() => {
  cleanup();
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

describe('T23 clause 1: a sequence gap triggers a resnapshot and the stale state', () => {
  it('shows no data before the first snapshot, and drops a diff that comes first', () => {
    receive(diff(1, [bid('100.00', 3)]));
    wait(200);
    expect(feedState()).toBe('FEED NOT CONNECTED');
    expect(rows(LADDER)).toEqual([['NO DATA · FEED NOT CONNECTED']]);
  });

  it('applies the next diff and drops one that is already in the state', () => {
    receive(SNAPSHOT);
    receive(diff(6, [ask('100.05', 99)]));
    receive(diff(7, [bid('100.00', 3), ask('100.05', 0)], [{ price: '100.05', quantity: 2, aggressor_side: 'sell' }]));
    wait(200);
    expect(feedState()).toBe('FEED LIVE');
    expect(rows(LADDER)).toEqual([['3', '100.00', '', '']]);
    expect(rows(TRADES)[0]).toEqual(['SELL', '100.05', '2']); // newest first
    expect(socket().sent).toEqual([]);
  });

  it('on a gap: stale at once, one resnapshot request, diffs dropped until the snapshot', () => {
    receive(SNAPSHOT);
    wait(200);
    receive(diff(8, [bid('99.00', 1)]));
    // No wait here: the stale state does not go through the render throttle.
    expect(feedState()).toBe('FEED STALE');
    expect(screen.getByText(/LAST KNOWN DATA, NOT LIVE/)).toBeTruthy();
    expect(panel(LADDER).querySelector('tbody tr')?.className).toBe('stale');
    expect(panel(LADDER).querySelector('td.bid, td.ask')).toBeNull();
    receive(diff(7, [bid('98.00', 1)]));
    receive(diff(9, [bid('97.00', 1)]));
    wait(200);
    expect(feedState()).toBe('FEED STALE');
    expect(rows(LADDER)).toEqual([['', '', '100.05', '2']]);
    expect(socket().sent).toEqual([RESNAPSHOT]);

    receive({ ...SNAPSHOT, sequence: 9, bids: [{ price: '97.00', quantity: 1 }] });
    receive(diff(10, [bid('97.00', 4)]));
    wait(200);
    expect(feedState()).toBe('FEED LIVE');
    expect(screen.queryByText(/NOT LIVE/)).toBeNull();
    expect(rows(LADDER)).toEqual([['4', '97.00', '100.05', '2']]);
  });

  it('treats a message it cannot read as a gap', () => {
    receive(SNAPSHOT);
    receiveText('{"type": "diff", ');
    expect(feedState()).toBe('FEED STALE');
    expect(socket().sent).toEqual([RESNAPSHOT]);
  });

  it('marks the data stale when the socket closes, then reconnects', () => {
    receive(SNAPSHOT);
    wait(200);
    act(() => socket().onclose?.());
    expect(feedState()).toBe('FEED NOT CONNECTED');
    expect(screen.getByText(/LAST KNOWN DATA, NOT LIVE/)).toBeTruthy();
    wait(2000);
    expect(FakeSocket.all).toHaveLength(2);
    expect(feedState()).toBe('FEED NOT CONNECTED');
    receive(SNAPSHOT);
    wait(200);
    expect(feedState()).toBe('FEED LIVE');
  });

  it('asks a silent link for a snapshot, and drops the link if no answer comes', () => {
    receive(SNAPSHOT);
    wait(14999);
    expect(socket().sent).toEqual([]);
    wait(1);
    expect(socket().sent).toEqual([RESNAPSHOT]);
    receive(SNAPSHOT); // quiet market: the link is good
    wait(15000);
    expect(feedState()).toBe('FEED LIVE');
    wait(15000); // the second request got no answer
    expect(feedState()).toBe('FEED NOT CONNECTED');
    expect(socket().closed).toBe(true);
  });
});

describe('T23 clause 2: numerals do not jitter', () => {
  const rule = (selector: string) => css.split(`\n${selector} {`)[1]?.split('}')[0] ?? '';

  it('tabular figures, fixed column widths, right-aligned numbers', () => {
    expect(css.match(/font-variant-numeric:[^;]*/g)).toEqual(['font-variant-numeric: tabular-nums']);
    expect(rule('body')).toContain('font-variant-numeric: tabular-nums');
    expect(rule('.book table')).toContain('table-layout: fixed');
    expect(rule('.book th, .book td')).toContain('text-align: right');
    expect(panel(LADDER).closest('.book')).toBeTruthy();
    expect(panel(TRADES).closest('.book')).toBeTruthy();
  });

  it('keeps the decimals the server sent', () => {
    receive({ ...SNAPSHOT, bids: [{ price: '100.00', quantity: 10 }, { price: '99.90', quantity: 5 }] });
    wait(200);
    expect(rows(LADDER).map((r) => r[1])).toEqual(['100.00', '99.90']);
  });
});

describe('T23 clause 3: no matching or P&L maths in the frontend', () => {
  it('shows level totals as sent: a trade changes no level and a crossed book stays crossed', () => {
    receive(SNAPSHOT);
    receive(diff(7, [bid('100.10', 5)], [{ price: '100.05', quantity: 1, aggressor_side: 'buy' }]));
    wait(200);
    expect(rows(LADDER)).toEqual([['5', '100.10', '100.05', '2']]);
    receive(diff(8, [bid('100.10', 4)])); // a new total, not a change of 4
    wait(200);
    expect(rows(LADDER)).toEqual([['4', '100.10', '100.05', '2']]);
  });

  it('puts new levels in price order, best first, by value and not by text', () => {
    receive({ ...SNAPSHOT, asks: [] });
    receive(diff(7, [bid('9.99', 1), bid('100.00', 1), bid('10.00', 1), ask('1000.00', 1), ask('200.00', 1)]));
    wait(200);
    expect(rows(LADDER).map((r) => r[1])).toEqual(['100.00', '10.00', '9.99']);
    expect(rows(LADDER).map((r) => r[2])).toEqual(['200.00', '1000.00', '']);
  });

  it('bounds the ladder at 20 levels and the tape at 100 trades', () => {
    receive(SNAPSHOT);
    const levels = Array.from({ length: 30 }, (_, i) => bid(`${10 + i}.00`, 1));
    const trades = Array.from({ length: 150 }, (_, i) => ({ price: '100.05', quantity: i + 1, aggressor_side: 'buy' }));
    receive(diff(7, levels, trades));
    wait(200);
    expect(rows(LADDER)).toHaveLength(20);
    expect(rows(TRADES)).toHaveLength(100);
    expect(rows(TRADES)[0][2]).toBe('150');
  });
});

describe('T23: rendering is throttled', () => {
  it('fifty diffs in one interval give one render with the last state', () => {
    receive(SNAPSHOT);
    wait(200);
    const renders = vi.fn();
    const stop = feed.subscribe(renders);
    for (let i = 1; i <= 50; i++) receive(diff(6 + i, [ask('100.05', i)]));
    expect(renders).not.toHaveBeenCalled();
    wait(100);
    expect(renders).toHaveBeenCalledTimes(1);
    expect(rows(LADDER)).toEqual([['', '', '100.05', '50']]);
    stop();
  });
});

it('T23: connects to the same origin under /ws/ and says that a queue view has no source', () => {
  expect(FakeSocket.all).toHaveLength(1);
  expect(socket().url).toBe(`ws://${window.location.host}/ws/`);
  expect(within(panel(/^Queue at level/)).getByText(/NOT SERVED BY THE CORE API/)).toBeTruthy();
});
