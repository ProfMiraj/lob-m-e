import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import App from '../App';
import { NEVER, fakeBackend, panel, rows, wait } from '../fakes';

const RUN = {
  run: 1, symbol: 'DEMO', started_at: '2026-12-25T09:00:00Z', records: 12, last_sequence: 9,
  live_hash: '00000000000000ab', replay_hash: '00000000000000ab', match: true, duration_us: 345,
};
const DIVERGED = { ...RUN, run: 2, replay_hash: '00000000000000cd', match: false };
// The example of docs/api.md: no records, no sequence and no hashes.
const FAILED = {
  run: 2, symbol: 'DEMO', started_at: '2026-12-25T09:30:00.000Z', match: false,
  error: 'replay_failed', message: 'the event log is damaged after record 7', duration_us: 412,
};

let backend: ReturnType<typeof fakeBackend>;
const verdict = () => screen.getByRole('status', { name: 'Newest replay' });
const button = (name: string) => screen.getByRole('button', { name }) as HTMLButtonElement;

const open = async (runs: unknown[]) => {
  backend.routes['GET /api/replay'] = [200, { runs }];
  render(<App />);
  await wait();
};

beforeEach(() => {
  vi.useFakeTimers();
  backend = fakeBackend({});
  window.history.pushState(null, '', '/replay');
});
afterEach(() => {
  cleanup();
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

describe('T24 clause 2: a replay hash match or mismatch is clear', () => {
  it('match: says MATCH and shows the live hash next to the replay hash', async () => {
    await open([RUN]);
    expect(verdict().textContent).toBe('RUN 1 · MATCH');
    expect(verdict().className).not.toMatch(/warn/);
    expect(rows('Runs')).toEqual([
      ['1', 'MATCH', '00000000000000ab', '00000000000000ab', '12', '9', '2026-12-25T09:00:00Z', '345'],
    ]);
  });

  it('mismatch: says MISMATCH in the warning colour, for the newest run and in its row', async () => {
    await open([DIVERGED, RUN]);
    expect(verdict().textContent).toBe('RUN 2 · MISMATCH');
    expect(verdict().className).toMatch(/warn/);
    expect(rows('Runs').map((r) => r[1])).toEqual(['MISMATCH', 'MATCH']);
    expect([...panel('Runs').querySelectorAll('tbody tr')].map((r) => r.className)).toEqual(['warn', '']);
  });

  it.each([
    ['the hashes differ but the flag says match', { ...DIVERGED, match: true }],
    ['the hashes are equal but the flag says mismatch', { ...RUN, match: false }],
  ])('never says MATCH when %s', async (_, run) => {
    await open([run]);
    expect(verdict().textContent).toMatch(/MISMATCH$/);
  });

  it.each([
    ['absent', { live_hash: undefined, replay_hash: undefined }], ['null', { live_hash: null, replay_hash: null }],
    ['empty', { live_hash: '', replay_hash: '' }], ['half there', { replay_hash: undefined }], ['no text', { live_hash: 5, replay_hash: 5 }],
  ])('says that there is no proof when the hashes are %s, also with the flag for a match', async (_, hashes) => {
    await open([{ ...RUN, ...hashes }]);
    expect(verdict().textContent).toBe('RUN 1 · NO HASHES TO COMPARE');
    expect(verdict().className).toMatch(/warn/);
    expect(rows('Runs')[0][1]).toBe('NO HASHES TO COMPARE');
  });

  it('a replay that failed: says so and why, for the newest run and in its row', async () => {
    await open([FAILED, RUN]);
    expect(verdict().textContent).toBe('RUN 2 · REPLAY FAILED · the event log is damaged after record 7');
    expect(verdict().className).toMatch(/warn/);
    expect(rows('Runs')).toEqual([
      ['2', 'REPLAY FAILED', 'the event log is damaged after record 7', '2026-12-25T09:30:00.000Z', '412'],
      ['1', 'MATCH', '00000000000000ab', '00000000000000ab', '12', '9', '2026-12-25T09:00:00Z', '345'],
    ]);
    expect([...panel('Runs').querySelectorAll('tbody tr')].map((r) => r.className)).toEqual(['warn', '']);
  });

  it('a replay that failed is never a MATCH, also with equal hashes and the flag for a match', async () => {
    await open([{ ...RUN, error: 'replay_failed', message: 'x' }]);
    expect(verdict().textContent).toBe('RUN 1 · REPLAY FAILED · x');
    expect(rows('Runs')[0][1]).toBe('REPLAY FAILED');
  });

  it.each([
    ['missing', undefined, 'replay_failed'], ['empty', '', 'replay_failed'], ['null', null, 'replay_failed'], ['an object', { a: 1 }, '{"a":1}'], ['a number', 7, '7'],
  ])('a replay that failed with a message that is %s: the row still shows', async (_, message, text) => {
    await open([{ ...FAILED, message }, RUN]);
    expect(rows('Runs').map((r) => r.slice(0, 3))).toEqual([['2', 'REPLAY FAILED', text], ['1', 'MATCH', '00000000000000ab']]);
    expect(verdict().textContent).toBe(`RUN 2 · REPLAY FAILED · ${text}`);
  });
});

describe('/replay: running', () => {
  it('sends one POST with no body, blocks the button while it runs, then reads the runs again', async () => {
    await open([]);
    expect(rows('Runs')).toEqual([['NO RUNS SINCE THE CORE STARTED']]);
    let finish = (_: [number, unknown]) => {};
    backend.routes['POST /api/replay'] = new Promise((resolve) => { finish = resolve; });
    fireEvent.click(button('Run replay'));
    await wait();
    expect(button('Run replay').getAttribute('aria-disabled')).toBe('true');
    fireEvent.click(button('Run replay'));
    expect(screen.getByText(/REPLAY RUNNING/)).toBeTruthy();
    backend.routes['GET /api/replay'] = [200, { runs: [RUN] }];
    finish([200, RUN]);
    await wait();
    expect(backend.sent('POST')).toEqual([{ route: 'POST /api/replay', body: undefined, headers: {}, cache: 'no-store' }]);
    expect(backend.calls.filter((c) => c.route === 'GET /api/replay').map((c) => c.cache)).toEqual(['no-store', 'no-store']);
    expect(verdict().textContent).toBe('RUN 1 · MATCH');
    expect(button('Run replay').getAttribute('aria-disabled')).toBe('false');
  });

  it('an old answer never replaces a newer one', async () => {
    await open([RUN]);
    let late = (_: [number, unknown]) => {};
    backend.routes['GET /api/replay'] = new Promise((resolve) => { late = resolve; });
    fireEvent.click(button('Reload runs'));
    backend.routes['GET /api/replay'] = [200, { runs: [DIVERGED, RUN] }];
    fireEvent.click(button('Reload runs'));
    await wait();
    late([200, { runs: [RUN] }]);
    await wait();
    expect(verdict().textContent).toBe('RUN 2 · MISMATCH');
  });

  it('keeps the result of a replay on the screen when the next read of the runs fails', async () => {
    await open([RUN]);
    backend.routes['POST /api/replay'] = () => {
      delete backend.routes['GET /api/replay'];
      return [200, DIVERGED];
    };
    fireEvent.click(button('Run replay'));
    await wait();
    expect(verdict().textContent).toBe('RUN 2 · MISMATCH');
    expect(verdict().className).toMatch(/warn/);
    expect(rows('Runs')).toEqual([['NO DATA · NO ANSWER']]);
  });

  describe('the result of an earlier replay does not stay as the newest one', () => {
    beforeEach(async () => {
      await open([]);
      backend.routes['POST /api/replay'] = [200, RUN];
      backend.routes['GET /api/replay'] = [200, { runs: [RUN] }];
      fireEvent.click(button('Run replay'));
      await wait();
      expect(verdict().textContent).toBe('RUN 1 · MATCH');
    });

    it('when the list has a newer run', async () => {
      backend.routes['GET /api/replay'] = [200, { runs: [DIVERGED, RUN] }];
      fireEvent.click(button('Reload runs'));
      await wait();
      expect(verdict().textContent).toBe('RUN 2 · MISMATCH');
    });

    it('when the core started again and has no runs', async () => {
      backend.routes['GET /api/replay'] = [200, { runs: [] }];
      fireEvent.click(button('Reload runs'));
      await wait();
      expect(rows('Runs')).toEqual([['NO RUNS SINCE THE CORE STARTED']]);
      expect(screen.queryByRole('status', { name: 'Newest replay' })).toBeNull();
    });

    it('when a later replay gets no answer, and the list neither', async () => {
      delete backend.routes['POST /api/replay'];
      delete backend.routes['GET /api/replay'];
      fireEvent.click(button('Run replay'));
      await wait();
      expect(screen.getByRole('alert').textContent).toContain('RESULT NOT KNOWN');
      expect(screen.queryByRole('status', { name: 'Newest replay' })).toBeNull();
    });
  });

  it('says that the result is not known when the answer holds no run, next to an older MATCH', async () => {
    await open([RUN]);
    backend.routes['POST /api/replay'] = [200, '<!doctype html>'];
    fireEvent.click(button('Run replay'));
    await wait();
    expect(screen.getByRole('alert').textContent).toContain('UNREADABLE ANSWER, HTTP 200 · RESULT NOT KNOWN');
    expect(verdict().textContent).toBe('RUN 1 · MATCH');
  });

  it.each([
    [409, 'replay_running', 'one replay runs at a time'], [503, 'stopping', 'the core stops'],
  ])('shows a refusal in the words of the core: %s %s', async (status, error, message) => {
    await open([RUN]);
    backend.routes['POST /api/replay'] = [status, { error, message }];
    fireEvent.click(button('Run replay'));
    await wait();
    expect(screen.getByRole('alert').textContent).toBe(`${error} · ${message}`);
  });

  it('a replay that fails: shows the words of the core, and does not say that the result is not known', async () => {
    await open([RUN]);
    backend.routes['POST /api/replay'] = [500, { error: FAILED.error, message: FAILED.message }];
    backend.routes['GET /api/replay'] = [200, { runs: [FAILED, RUN] }];
    fireEvent.click(button('Run replay'));
    await wait();
    expect(screen.getByRole('alert').textContent).toBe('replay_failed · the event log is damaged after record 7');
    expect(verdict().textContent).toBe('RUN 2 · REPLAY FAILED · the event log is damaged after record 7');
  });

  it.each([
    ['500 with another code', [500, { error: 'internal_error', message: 'internal error' }]],
    ['502 with the code of a failed replay', [502, { error: 'replay_failed', message: 'x' }]],
    ['502 from the proxy', [502, '']], ['503 from the proxy', [503, '']], ['504', [504, { error: 'report_timeout', message: 'x' }]],
  ] as [string, [number, unknown]][])('%s: the result is not known', async (_, reply) => {
    await open([RUN]);
    backend.routes['POST /api/replay'] = reply;
    fireEvent.click(button('Run replay'));
    await wait();
    expect(screen.getByRole('alert').textContent).toMatch(/ · RESULT NOT KNOWN\. THE REPLAY CAN STILL FINISH: RELOAD THE RUNS\.$/);
  });

  it('says that the result is not known when no answer comes, and can read the runs again', async () => {
    await open([RUN]);
    backend.routes['POST /api/replay'] = NEVER;
    fireEvent.click(button('Run replay'));
    await wait(60000);
    expect(screen.getByRole('alert').textContent).toBe('NO ANSWER · RESULT NOT KNOWN. THE REPLAY CAN STILL FINISH: RELOAD THE RUNS.');
    backend.routes['GET /api/replay'] = [200, { runs: [{ ...RUN, run: 2 }, RUN] }];
    fireEvent.click(button('Reload runs'));
    await wait();
    expect(rows('Runs')).toHaveLength(2);
  });
});

it.each([
  ['the core does not answer', undefined, 'NO DATA · NO ANSWER'],
  ['the answer is not JSON', [200, '<!doctype html>'], 'NO DATA · UNREADABLE ANSWER, HTTP 200'],
  ['the proxy in front does not reach the core', [502, ''], 'NO DATA · NO CONNECTION TO THE SERVER, HTTP 502'],
  ['the answer has no runs', [200, {}], 'NO DATA · UNREADABLE ANSWER, HTTP 200'],
  ['the core gives an error', [500, { error: 'internal_error', message: 'internal error' }], 'NO DATA · internal_error · internal error'],
] as const)('/replay shows no runs and the cause when %s', async (_, reply, text) => {
  if (reply) backend.routes['GET /api/replay'] = [...reply];
  render(<App />);
  expect(rows('Runs')).toEqual([['NO DATA · LOADING']]);
  await wait();
  expect(rows('Runs')).toEqual([[text]]);
  expect(screen.queryByRole('status', { name: 'Newest replay' })).toBeNull();
});
