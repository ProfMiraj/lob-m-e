import Panel from './Panel';
import { usePoll } from './api';

// The live latencies of the core on / (T28): two summaries of GET /metrics. What they measure, and how exact they
// are: design-doc/02 section 10.
const PATHS = [
  ['Receipt to report', 'Command', 'lob_receipt_to_report_seconds'],
  ['Log commit', 'Batch', 'lob_log_commit_seconds'],
];
const QUANTILES = ['0.5', '0.99', '0.999', '1'];
const COLS = ['Path', 'One sample per', 'p50 µs', 'p99 µs', 'p99.9 µs', 'Max µs', 'Samples'];
const NO_ANSWER = 'NO USABLE ANSWER FROM THE CORE';

type Live = { at: number; since: string; paths: { samples: number; seconds: number[] }[] };

// Throws if a value that the panel shows is missing or no number: an error, another program's text or an older core.
async function read(res: Response): Promise<Live> {
  const values = new Map<string, number>();
  for (const line of (await res.text()).split('\n')) {
    const end = line.lastIndexOf(' ');
    values.set(line.slice(0, end), Number(line.slice(end + 1)));
  }
  const value = (name: string) => {
    const v = values.get(name);
    if (!res.ok || !Number.isFinite(v)) throw new Error(name);
    return v!;
  };
  return {
    at: value('lob_metrics_timestamp_seconds'),
    since: new Date(value('lob_start_timestamp_seconds') * 1000).toISOString().replace('.000Z', 'Z'),
    paths: PATHS.map(([, , metric]) => {
      const samples = value(`${metric}_count`);
      return { samples, seconds: samples ? QUANTILES.map((q) => value(`${metric}{quantile="${q}"}`)) : [] };
    }),
  };
}

// old: why the numbers are not from now. restarted: the core did, while this page was open.
type Seen = { live?: Live; old?: string; restarted?: boolean };
const follow = (known: Seen = {}, live?: Live): Seen => ({
  live: live ?? known.live,
  old: !live ? NO_ANSWER : live.at === known.live?.at ? 'THE SAME ANSWER AGAIN' : undefined,
  restarted: known.restarted || (live && known.live && live.since !== known.live.since),
});

// The core gives whole nanoseconds. Rounded up, so that no number is below the one of the core.
const micros = (seconds: number) =>
  (Math.ceil(Math.round(seconds * 1e9) / 100) / 10).toLocaleString('en-GB', { minimumFractionDigits: 1 });

export default function LatencyPanel() {
  const seen = usePoll('/api/metrics', read, follow);
  const { live, old, restarted } = seen ?? {};
  const line = (className: string, text: string) => <tr><td colSpan={COLS.length} className={className}>{text}</td></tr>;
  return (
    <div className="figures">
      <Panel title="Latency" cols={COLS} pending={seen ? NO_ANSWER : 'LOADING'}>
        {live && (
          <>
            {old && line('warn', `${old} · LAST KNOWN DATA, NOT LIVE`)}
            {restarted && line('warn', 'THE CORE RESTARTED · THE NUMBERS BEGIN AGAIN')}
            {PATHS.map(([name, unit], i) => {
              const { samples, seconds } = live.paths[i];
              return (
                <tr key={name} className={old && 'stale'}>
                  <td>{name}</td><td>{unit}</td>
                  {samples === 0 ? <td colSpan={5} className="stale">NO SAMPLES YET</td> : (
                    <>{seconds.map((s, q) => <td key={q}>{micros(s)}</td>)}<td>{samples.toLocaleString('en-GB')}</td></>
                  )}
                </tr>
              );
            })}
            {line('stale', `All samples since the core started, ${live.since}: no recent window. Receipt to report: from the `
              + 'moment a command reaches the gateway to the end of its log commit, without the network and the parsing. '
              + 'A number is never below the exact one, and at most 3.2% + 0.1 µs above it. Live values of one process on '
              + 'a shared machine, not a benchmark.')}
          </>
        )}
      </Panel>
    </div>
  );
}
