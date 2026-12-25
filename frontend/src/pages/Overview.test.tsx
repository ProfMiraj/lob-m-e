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
const answer = (text: string, ok = true) => async () => ({ ok, json: async () => JSON.parse(text), text: async () => text });
// Never answers; like fetch, it rejects when its signal aborts.
const hang = (_url: string, { signal }: RequestInit) =>
  new Promise<never>((_, reject) => signal!.addEventListener('abort', () => reject(new Error('aborted'))));
const fetchMock = vi.fn(); // GET /api/health
const metricsMock = vi.fn(); // GET /api/metrics

// The part of the text of GET /metrics that the page reads, as the core writes it. Samples: count, p50, p99, p99.9, max.
type Samples = [number, ...string[]];
const START = 1798189353; // 2026-12-25T09:02:33Z
const NONE: Samples = [0, 'NaN', 'NaN', 'NaN', 'NaN'];
const COMMANDS: Samples = [1234567, '0.000038912', '0.000400042', '0.014085084', '1.046379542'];
const COMMITS: Samples = [98, '0.000030000', '0.000031000', '0.000032000', '0.000033001'];
const summary = (metric: string, [count, ...values]: Samples) => [
  `# TYPE ${metric} summary`,
  ...['0.5', '0.99', '0.999', '1'].map((q, i) => `${metric}{quantile="${q}"} ${values[i]}`),
  `${metric}_sum 1.000000000`, `${metric}_count ${count}`,
];
const metrics = ({ at = START + 60, start = START, commands = COMMANDS, commits = COMMITS } = {}) => [
  'lob_ring_depth 0', ...summary('lob_receipt_to_report_seconds', commands), ...summary('lob_log_commit_seconds', commits),
  `lob_start_timestamp_seconds ${start}`, `lob_metrics_timestamp_seconds ${at}`, '',
].join('\n');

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
  vi.stubGlobal('fetch', (url: string, init: RequestInit) => (url === '/api/metrics' ? metricsMock : fetchMock)(url, init));
  fetchMock.mockReset().mockImplementation(answer(HEALTH));
  metricsMock.mockReset().mockImplementation(answer(metrics()));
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

describe('Overview: live latency', () => {
  const COLS = ['Path', 'One sample per', 'p50 µs', 'p99 µs', 'p99.9 µs', 'Max µs', 'Samples'];
  const NUMBERS = [
    ['Receipt to report', 'Command', '39.0', '400.1', '14,085.1', '1,046,379.6', '1,234,567'], // rounded up
    ['Log commit', 'Batch', '30.0', '31.0', '32.0', '33.1', '98'],
  ];
  const NO_SAMPLES = [['Receipt to report', 'Command', 'NO SAMPLES YET'], ['Log commit', 'Batch', 'NO SAMPLES YET']];
  const NO_ANSWER = 'NO USABLE ANSWER FROM THE CORE';
  const next = (text: string) => { metricsMock.mockImplementation(answer(text)); return wait(POLL_MS); };
  const shown = () => rows('Latency').slice(0, -1); // the last row has the limits of the numbers
  const limits = () => rows('Latency').at(-1)![0]!;
  const tones = () => [...panel('Latency').querySelectorAll('tbody tr')].map((r) => r.className).slice(0, -1);

  it('shows the numbers of the core in µs with their count, since when, and their limits', async () => {
    expect(rows('Latency')).toEqual([['NO DATA · LOADING']]);
    await wait(0);
    expect(cols('Latency')).toEqual(COLS);
    expect(shown()).toEqual(NUMBERS);
    expect(tones()).toEqual(['', '']);
    expect(limits()).toMatch(/since the core started, 2026-12-25T09:02:33Z/);
    for (const limit of [/no recent window/, /without the network/, /at most 3\.2% \+ 0\.1 µs above/, /not a benchmark/])
      expect(limits()).toMatch(limit);
    expect(metricsMock.mock.calls[0]).toEqual(['/api/metrics', expect.objectContaining({ cache: 'no-store' })]);
    await wait(POLL_MS);
    expect(metricsMock).toHaveBeenCalledTimes(2);
  });

  it('without a sample it says so and shows no number', async () => {
    await wait(0);
    await next(metrics({ at: START + 70, commands: NONE, commits: NONE }));
    expect(shown()).toEqual(NO_SAMPLES);
  });

  const missing = (line: RegExp) => metrics().replace(line, '');
  const failures: [string, () => Promise<unknown>][] = [
    ['the request fails', async () => { throw new TypeError('Failed to fetch'); }],
    ['the status is an error', answer(metrics({ at: START + 70 }), false)],
    ['the text is of another program', answer('<!doctype html>')],
    ['a quantile is missing', answer(missing(/^lob_receipt.*"1"}.*$/m))],
    ['the count is missing', answer(missing(/^lob_log_commit_seconds_count.*$/m))],
    ['the start is missing', answer(missing(/^lob_start.*$/m))],
    ['the start is no time', answer(metrics({ start: 1e300 }))],
    ['a quantile of some samples is no number', answer(metrics({ commands: [5, 'NaN', 'NaN', 'NaN', 'NaN'] }))],
  ];
  it.each(failures)('no numbers when %s', async (_, failure) => {
    cleanup();
    metricsMock.mockImplementation(failure);
    render(<App />);
    await wait(0);
    expect(rows('Latency')).toEqual([[`NO DATA · ${NO_ANSWER}`]]);
  });

  it.each(failures)('the last known numbers stay, marked as not live, when %s', async (_, failure) => {
    await wait(0);
    metricsMock.mockImplementation(failure);
    await wait(POLL_MS);
    expect(shown()).toEqual([[`${NO_ANSWER} · LAST KNOWN DATA, NOT LIVE`], ...NUMBERS]);
    expect(tones()).toEqual(['', 'stale', 'stale']);
    expect(panel('Latency').querySelector('td.warn')?.textContent).toMatch(/NOT LIVE/);
    await next(metrics({ at: START + 80 }));
    expect(shown()).toEqual(NUMBERS);
    expect(tones()).toEqual(['', '']);
  });

  it('an answer that the page already had is not live', async () => {
    await wait(0);
    await next(metrics()); // a copy from somewhere between the core and the page
    expect(shown()).toEqual([['THE SAME ANSWER AGAIN · LAST KNOWN DATA, NOT LIVE'], ...NUMBERS]);
    expect(tones()).toEqual(['', 'stale', 'stale']);
  });

  it('a restart of the core is marked, also when the core was down for a time', async () => {
    await wait(0);
    metricsMock.mockImplementation(failures[0][1]);
    await wait(POLL_MS);
    await next(metrics({ at: START + 81, start: START + 75, commands: NONE, commits: NONE }));
    const restarted = ['THE CORE RESTARTED · THE NUMBERS BEGIN AGAIN'];
    expect(shown()).toEqual([restarted, ...NO_SAMPLES]);
    expect(limits()).toMatch(/since the core started, 2026-12-25T09:03:48Z/);
    await next(metrics({ at: START + 91, start: START + 75 }));
    expect(shown()).toEqual([restarted, ...NUMBERS]); // the mark stays while the page is open
  });
});
