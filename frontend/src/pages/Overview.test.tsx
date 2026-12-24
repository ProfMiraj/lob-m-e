import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import App from '../App';

// No server yet (T17 part 2): a fake socket and a fake fetch play the contract in docs/api.md.
class FakeSocket {
  static last: FakeSocket;
  onmessage: ((e: { data: string }) => void) | null = null;
  onclose: (() => void) | null = null;
  constructor() { FakeSocket.last = this; }
  send() {}
  close() {}
}

const SNAPSHOT = {
  type: 'snapshot', symbol: 'DEMO', sequence: 6,
  bids: [{ price: '100.00', quantity: 3 }, { price: '99.90', quantity: 7 }],
  asks: [{ price: '100.05', quantity: 2 }],
  trades: Array.from({ length: 12 }, (_, i) => ({ price: '100.05', quantity: i + 1, aggressor_side: 'buy' })),
};
const HEALTH = '{"status": "ok", "version": "0.1.0", "symbol": "DEMO"}';
const answer = (text: string, ok = true) => async () => ({ ok, json: async () => JSON.parse(text) });
// Never answers; like fetch, it rejects when its signal aborts.
const hang = (_url: string, { signal }: RequestInit) =>
  new Promise<never>((_, reject) => signal!.addEventListener('abort', () => reject(new Error('aborted'))));
const fetchMock = vi.fn();

const POLL_MS = 10000;
const TIMEOUT_MS = 3000;
const receive = (message: unknown) => act(() => FakeSocket.last.onmessage?.({ data: JSON.stringify(message) }));
const wait = (ms: number) => act(async () => { await vi.advanceTimersByTimeAsync(ms); });
const panel = (name: string) => screen.getByRole('region', { name });
const cells = (name: string, row: string, cell: string) =>
  [...panel(name).querySelectorAll(row)].map((r) => [...r.querySelectorAll(cell)].map((c) => c.textContent));
const cols = (name: string) => cells(name, 'thead tr', 'th')[0];
const rows = (name: string) => cells(name, 'tbody tr', 'td');
const core = () => rows('System status')[0];

beforeEach(() => {
  vi.useFakeTimers();
  vi.stubGlobal('WebSocket', FakeSocket);
  vi.stubGlobal('fetch', fetchMock);
  fetchMock.mockReset().mockImplementation(answer(HEALTH));
  window.history.pushState(null, '', '/');
  render(<App />);
});
afterEach(() => {
  cleanup();
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

describe('Overview: market data from the feed', () => {
  it('live: best bid and ask with their symbol, and the ten newest trades', async () => {
    receive(SNAPSHOT);
    await wait(100);
    expect(cols('Top of book')).toEqual(['Symbol', 'Bid', 'Ask']); // the server sends no mid and no spread
    expect(rows('Top of book')).toEqual([['DEMO', '100.00', '100.05']]);
    expect(cols('Recent trades')).toEqual(['Side', 'Price', 'Qty']);
    expect(rows('Recent trades')).toHaveLength(10);
    expect(rows('Recent trades')[0]).toEqual(['BUY', '100.05', '12']);
    expect(rows('Recent trades')[9]).toEqual(['BUY', '100.05', '3']);
    expect(rows('System status')[1]).toEqual(['Market data feed', 'FEED LIVE', '']);
    expect(screen.queryByText(/NOT LIVE/)).toBeNull();
  });

  it.each([
    ['a sequence gap', 'FEED STALE', () => receive({ type: 'diff', symbol: 'DEMO', sequence: 9, levels: [], trades: [] })],
    ['a closed socket', 'FEED NOT CONNECTED', () => act(() => FakeSocket.last.onclose?.())],
  ])('after %s: the last known data stays, marked as not live', async (_, state, lose) => {
    receive(SNAPSHOT);
    await wait(100);
    lose();
    expect(screen.getByText(/LAST KNOWN DATA, NOT LIVE/)).toBeTruthy();
    expect(rows('System status')[1]).toEqual(['Market data feed', state, '']);
    expect(rows('Top of book')).toEqual([['DEMO', '100.00', '100.05']]);
    for (const name of ['Top of book', 'Recent trades']) {
      expect(panel(name).querySelectorAll('tbody tr:not(.stale)')).toHaveLength(0);
      expect(panel(name).querySelector('td.bid, td.ask')).toBeNull();
    }
  });

  it('shows NO DATA before the first snapshot', () => {
    expect(rows('Top of book')).toEqual([['NO DATA · FEED NOT CONNECTED']]);
    expect(rows('Recent trades')).toEqual([['NO DATA · FEED NOT CONNECTED']]);
  });
});

describe('Overview: core health', () => {
  it('shows the state and the version that the core reports, and polls', async () => {
    expect(core()).toEqual(['Core', 'CHECKING', '']);
    await wait(0);
    expect(cols('System status')).toEqual(['Component', 'State', 'Version']);
    expect(core()).toEqual(['Core', 'OK', '0.1.0']);
    expect(fetchMock.mock.calls.map(([url]) => url)).toEqual(['/api/health']);
    await wait(POLL_MS);
    expect(fetchMock).toHaveBeenCalledTimes(2);
  });

  it.each([
    ['the request fails', async () => { throw new TypeError('Failed to fetch'); }],
    ['the status is an error', answer(HEALTH, false)],
    ['the body is not JSON', answer('<!doctype html>')],
    ['the body is null', answer('null')],
    ['the body has no version', answer('{"status": "ok"}')],
    ['the state is not text', answer('{"status": 1, "version": "0.1.0"}')],
  ])('unreachable at once after an ok when %s, and ok again later', async (_, failure) => {
    await wait(0);
    expect(core()).toEqual(['Core', 'OK', '0.1.0']);
    fetchMock.mockImplementation(failure);
    await wait(POLL_MS);
    expect(core()).toEqual(['Core', 'UNREACHABLE', '']);
    fetchMock.mockImplementation(answer(HEALTH));
    await wait(POLL_MS);
    expect(core()).toEqual(['Core', 'OK', '0.1.0']);
  });

  it('unreachable when a request times out', async () => {
    await wait(0);
    fetchMock.mockImplementation(hang);
    await wait(POLL_MS);
    await wait(TIMEOUT_MS);
    expect(core()).toEqual(['Core', 'UNREACHABLE', '']);
  });

  it('stops polling and drops the open request when the page closes', async () => {
    await wait(0);
    fetchMock.mockImplementation(hang);
    await wait(POLL_MS);
    const { signal } = fetchMock.mock.lastCall![1] as RequestInit;
    expect(signal!.aborted).toBe(false);
    fireEvent.keyDown(window, { key: '2' }); // to /book: the app stays open, this page does not
    expect(signal!.aborted).toBe(true);
    await wait(10 * POLL_MS);
    expect(fetchMock).toHaveBeenCalledTimes(2);
  });

  it('stops polling when the page closes between two requests', async () => {
    await wait(0);
    fireEvent.keyDown(window, { key: '2' });
    await wait(10 * POLL_MS);
    expect(fetchMock).toHaveBeenCalledTimes(1);
  });
});

it('Overview: the latency panel says why it has no data', () => {
  expect(rows('Latency')).toEqual([['NO DATA · NOT IN THE CORE API YET (T28)']]);
});
