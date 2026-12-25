import { useState } from 'react';
import Panel from '../Panel';
import { problem, refused, request, useGet } from '../api';
import { Act } from '../form';

const COLS = ['Run', 'Result', 'Live hash', 'Replay hash', 'Records', 'Last sequence', 'Started', 'Duration µs'];
const RUN_TIMEOUT_MS = 60000; // the core answers after it has replayed the whole log

type Run = {
  run: number; started_at: string; records: number; last_sequence: number;
  live_hash: string; replay_hash: string; match: boolean; duration_us: number;
};
// The flag and the two hashes must agree, so a wrong flag or a wrong hash never shows as MATCH.
const hash = (h: unknown) => typeof h === 'string' && h !== '';
const result = (r: Run) => {
  if (!hash(r.live_hash) || !hash(r.replay_hash)) return 'NO HASHES TO COMPARE';
  return r.match === true && r.live_hash === r.replay_hash ? 'MATCH' : 'MISMATCH';
};
const tone = (r: Run) => (result(r) === 'MATCH' ? '' : 'warn');

export default function Replay() {
  const [answer, load] = useGet('/api/replay');
  const [running, setRunning] = useState(false);
  const [note, setNote] = useState('');
  const [made, setMade] = useState<Run>(); // the answer to the last Run replay
  const runs = answer?.status === 200 && Array.isArray(answer.body?.runs) ? (answer.body.runs as Run[]) : undefined;
  const newest = runs ? runs[0] : made; // so a result stays when the next read fails, and never longer

  const run = async () => {
    setRunning(true);
    setNote('');
    setMade(undefined);
    const reply = await request('POST', '/api/replay', { timeout: RUN_TIMEOUT_MS });
    if (reply.status === 200 && typeof reply.body?.run === 'number') setMade(reply.body as Run);
    else {
      setNote(problem(reply) + (refused(reply) ? '' : ' · RESULT NOT KNOWN. THE REPLAY CAN STILL FINISH: RELOAD THE RUNS.'));
    }
    await load();
    setRunning(false);
  };

  return (
    <section>
      <h1>Replay</h1>
      <p className="bar">
        <Act busy={running} onClick={run}>Run replay</Act>
        <Act busy={running} onClick={load}>Reload runs</Act>
        {running && <span className="stale">REPLAY RUNNING</span>}
        {note && <span role="alert" className="warn">{note}</span>}
      </p>
      {newest && (
        <p role="status" aria-label="Newest replay" className={`verdict ${tone(newest)}`}>
          RUN {newest.run} · {result(newest)}
        </p>
      )}
      <div className="grid">
        <Panel title="Runs" wide cols={COLS} pending={problem(answer)}>
          {runs?.length === 0
            ? <tr><td colSpan={COLS.length} className="stale">NO RUNS SINCE THE CORE STARTED</td></tr>
            : runs?.map((r) => (
              <tr key={r.run} className={tone(r)}>
                <td>{r.run}</td><td>{result(r)}</td><td>{r.live_hash}</td><td>{r.replay_hash}</td>
                <td>{r.records}</td><td>{r.last_sequence}</td><td>{r.started_at}</td><td>{r.duration_us}</td>
              </tr>
            ))}
        </Panel>
      </div>
    </section>
  );
}
