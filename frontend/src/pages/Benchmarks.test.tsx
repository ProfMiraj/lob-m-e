import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { cleanup, render, screen, within } from '@testing-library/react';
import App from '../App';
import { fakeBackend, panel, rows, wait } from '../fakes';
import type { Summary } from './Benchmarks';

// The committed file itself, so the test uses the shape and the values that the core serves. A glob, not an
// import: the Docker build type-checks this file without docs/.
const summary = Object.values(import.meta.glob<Summary>('../../../docs/benchmarks/summary.json', {
  eager: true, import: 'default',
}))[0];

let backend: ReturnType<typeof fakeBackend>;
const open = async (body: unknown) => {
  backend.routes['GET /api/benchmarks'] = [200, body];
  render(<App />);
  await wait();
};
const number = (n: number) => n.toLocaleString('en-GB');
const cols = (name: string) => [...panel(name).querySelectorAll('th')].map((c) => c.textContent);
const method = () => Object.fromEntries(rows('Hardware, compiler and method'));

beforeEach(() => {
  vi.useFakeTimers();
  backend = fakeBackend({});
  window.history.pushState(null, '', '/benchmarks');
});
afterEach(() => {
  cleanup();
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

describe('T24 clause 3: the benchmark page labels hardware and method', () => {
  it('names the hardware, compiler, commit and method of the runs', async () => {
    await open(summary);
    const m = summary.runs[0].method;
    expect(method()).toMatchObject({
      CPU: m.cpu, Cores: String(m.cores), OS: m.os, Compiler: m.compiler, Build: m.build_type, Flags: m.flags,
      Commit: m.git_sha, Clock: m.clock, 'Clock step ns': String(m.clock_resolution_ns), Percentiles: m.percentiles,
      'Commands per repetition': number(m.commands), 'Warmup repetitions': '2', 'Measured repetitions': '10',
      Seed: '1', Threads: m.pinning, 'Log commit': m.log_fsync,
    });
    expect(method()['Core path']).toContain('no ring, no log');
    expect(method()['End to end']).toContain('includes time queued in the ring');
  });

  it('puts the machine, compiler and commit in each table of numbers', async () => {
    await open(summary);
    for (const mix of ['balanced', 'aggressive', 'cancel-heavy']) {
      for (const path of ['core path', 'end to end']) {
        const label = rows(`${mix} · ${path}`)[0][0];
        expect(label).toContain('Apple M2');
        expect(label).toContain('AppleClang 17.0.0.17000013');
        expect(label).toContain('-O3 -DNDEBUG');
        expect(label).toContain('ac105756e9b6');
      }
    }
  });

  it('shows both values when the runs do not agree on a method item', async () => {
    const [first, ...rest] = summary.runs;
    await open({ ...summary, runs: [{ ...first, method: { ...first.method, cpu: 'Another CPU' } }, ...rest] });
    expect(method().CPU).toBe('Another CPU | Apple M2');
  });
});

describe('/benchmarks: the runs as the files hold them', () => {
  it('shows each run of both books, with no average', async () => {
    await open(summary);
    for (const mix of ['balanced', 'aggressive', 'cancel-heavy']) {
      for (const [path, key] of [['core path', 'core'], ['end to end', 'end_to_end']] as const) {
        const name = `${mix} · ${path}`;
        expect(cols(name)).toEqual(
          ['Result file', 'Book', 'p50 ns', 'p90 ns', 'p99 ns', 'p99.9 ns', 'Max ns', 'Commands/s']);
        const runs = summary.runs.filter((r) => r.method.mix === mix);
        expect(runs).toHaveLength(8);
        expect(rows(name).slice(1)).toEqual(runs.map((r) => [
          r.file, r.method.book, number(r[key].p50_ns), number(r[key].p90_ns), number(r[key].p99_ns),
          number(r[key].p99_9_ns), number(r[key].max_ns), number(r[key].throughput_cmds_per_s),
        ]));
      }
    }
  });

  it('gives the conclusion, the rule and the limits in the words of the report, before the numbers', async () => {
    await open(summary);
    const report = panel('Conclusion of the report');
    expect(report.textContent).toContain('no gain shows in any mix');
    expect(report.textContent).toContain('this report does not show that Book B makes the system faster');
    expect(report.textContent).toContain('docs/benchmarks/2026-12-24-book-a-vs-book-b.md');
    const verdicts = [...report.querySelectorAll('table')[0].querySelectorAll('tbody tr')]
      .map((r) => [r.children[1].textContent, r.lastElementChild!.textContent]);
    expect(verdicts).toEqual([
      ...Array(3).fill(['core', 'B faster']), ...Array(3).fill(['end to end', 'no difference shown']),
    ]);
    expect(report.textContent).toContain('This Mac was not idle.');
    expect(report.textContent).toContain('This report did not measure the engine after that change.');
    for (const name of ['Decision rule', 'Method', 'Percentiles, not judged', 'Machine state', 'Limits']) expect(within(report).getByRole('heading', { name })).toBeTruthy();
    expect(screen.getAllByRole('region')[0]).toBe(report);
  });
});

it.each([
  ['the core has no summary file', [404, { error: 'no_benchmarks', message: 'no summary file' }], 'no_benchmarks · no summary file'],
  ['the core does not answer', undefined, 'NO ANSWER'],
  ['the answer has no runs', [200, { report: summary.report }], 'UNREADABLE ANSWER, HTTP 200'],
  ['the answer has no report', [200, { runs: summary.runs }], 'UNREADABLE ANSWER, HTTP 200'],
] as const)('/benchmarks shows no numbers and the cause when %s', async (_, reply, cause) => {
  if (reply) backend.routes['GET /api/benchmarks'] = [...reply];
  const { container } = render(<App />);
  expect(rows('Results')).toEqual([['NO DATA · LOADING']]);
  await wait();
  expect(rows('Results')).toEqual([[`NO DATA · ${cause}`]]);
  expect(container.querySelectorAll('.panel')).toHaveLength(1);
});
