import Panel from '../Panel';
import { problem, useGet } from '../api';
import { Markdown } from '../markdown';

// GET /benchmarks gives docs/benchmarks/summary.json, which research/benchmark_summary.py copies from the
// result files and their report. The page shows every run and the report's own words: no average, no verdict here.
type Path = {
  definition: string; p50_ns: number; p90_ns: number; p99_ns: number; p99_9_ns: number; max_ns: number;
  throughput_cmds_per_s: number;
};
type Run = {
  file: string;
  method: Record<'book' | 'mix' | 'cpu' | 'os' | 'compiler' | 'build_type' | 'flags' | 'git_sha' | 'clock' | 'percentiles'
    | 'log_fsync' | 'pinning', string>
    & Record<'cores' | 'commands' | 'warmup' | 'reps' | 'rate_cmds_per_s' | 'seed' | 'clock_resolution_ns', number>;
  core: Path;
  end_to_end: Path;
};
export type Summary = { report: { file: string; text: string }; runs: Run[] };

const number = (n: number) => n.toLocaleString('en-GB');
const FIGURES = ['p50_ns', 'p90_ns', 'p99_ns', 'p99_9_ns', 'max_ns', 'throughput_cmds_per_s'] as const;
const COLS = ['Result file', 'Book', 'p50 ns', 'p90 ns', 'p99 ns', 'p99.9 ns', 'Max ns', 'Commands/s'];
const PATHS = [['core path', 'core'], ['end to end', 'end_to_end']] as const;
const METHOD: [string, (r: Run) => string | number][] = [
  ['CPU', (r) => r.method.cpu],
  ['Cores', (r) => r.method.cores],
  ['OS', (r) => r.method.os],
  ['Compiler', (r) => r.method.compiler],
  ['Build', (r) => r.method.build_type],
  ['Flags', (r) => r.method.flags],
  ['Commit', (r) => r.method.git_sha],
  ['Threads', (r) => r.method.pinning],
  ['Seed', (r) => r.method.seed],
  ['Commands per repetition', (r) => number(r.method.commands)],
  ['Warmup repetitions', (r) => r.method.warmup],
  ['Measured repetitions', (r) => r.method.reps],
  ['Set rate, commands/s', (r) => (r.method.rate_cmds_per_s === 0 ? '0: as fast as the ring accepts' : number(r.method.rate_cmds_per_s))],
  ['Clock', (r) => r.method.clock],
  ['Clock step ns', (r) => r.method.clock_resolution_ns],
  ['Percentiles', (r) => r.method.percentiles],
  ['Log commit', (r) => r.method.log_fsync],
  ['Core path', (r) => r.core.definition],
  ['End to end', (r) => r.end_to_end.definition],
];
// One value if all the runs agree. If not, every value: a difference between runs is never hidden.
const all = (runs: Run[], get: (r: Run) => string | number) => [...new Set(runs.map(get))].join(' | ');

export default function Benchmarks() {
  const [answer] = useGet('/api/benchmarks');
  const body = answer?.body as Partial<Summary> | null | undefined;
  const { report, runs } = body ?? {};
  if (answer?.status !== 200 || !Array.isArray(runs) || typeof report?.text !== 'string') {
    return (
      <section>
        <h1>Benchmarks</h1>
        <div className="grid"><Panel title="Results" wide cols={COLS} pending={problem(answer)} /></div>
      </section>
    );
  }
  return (
    <section>
      <h1>Benchmarks</h1>
      <div className="grid">
        <section className="panel wide" aria-label="Conclusion of the report">
          <h2>Conclusion of the report</h2>
          <article className="doc">
            <p>Source: docs/benchmarks/{report.file}</p>
            <Markdown text={report.text} />
          </article>
        </section>
        <Panel title="Hardware, compiler and method" wide cols={['Item', 'Value']}>
          {METHOD.map(([item, get]) => (
            <tr key={item}><td>{item}</td><td className="text">{all(runs, get)}</td></tr>
          ))}
        </Panel>
        {[...new Set(runs.map((r) => r.method.mix))].flatMap((mix) => PATHS.map(([name, path]) => {
          const shown = runs.filter((r) => r.method.mix === mix);
          return (
            <div key={mix + path} className="figures">
              <Panel title={`${mix} · ${name}`} cols={COLS}>
                <tr>
                  <td colSpan={COLS.length} className="text stale">
                    {all(shown, (r) => [
                      r.method.cpu, r.method.compiler, `${r.method.build_type} ${r.method.flags}`, `commit ${r.method.git_sha.slice(0, 12)}`,
                    ].join(' · '))}
                  </td>
                </tr>
                {shown.map((r) => (
                  <tr key={r.file}>
                    <td>{r.file}</td>
                    <td>{r.method.book}</td>
                    {FIGURES.map((f) => <td key={f}>{number(r[path][f])}</td>)}
                  </tr>
                ))}
              </Panel>
            </div>
          );
        }))}
      </div>
    </section>
  );
}
