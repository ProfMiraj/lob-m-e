import { useState } from 'react';
import Panel from '../Panel';
import { problem, refused, request, useGet } from '../api';

const COLS = ['Run', 'Started', 'Records', 'Last sequence', 'Live hash', 'Replay hash', 'Result', 'Duration µs'];
const RUN_TIMEOUT_MS = 60000; // the core answers after it has replayed the whole log

type Run = {
  run: number; started_at: string; records: number; last_sequence: number;
  live_hash: string; replay_hash: string; match: boolean; duration_us: number;
};
// Both must agree, so a wrong flag or a wrong hash never shows as MATCH.
const result = (r: Run) => (r.match === true && r.live_hash === r.replay_hash ? 'MATCH' : 'MISMATCH');
const tone = (r: Run) => (result(r) === 'MATCH' ? '' : 'warn');

export default function Replay() {
  const [answer, load] = useGet('/api/replay');
  const [running, setRunning] = useState(false);
  const [note, setNote] = useState('');
  const runs = answer?.status === 200 && Array.isArray(answer.body?.runs) ? (answer.body.runs as Run[]) : undefined;
  const newest = runs?.[0];

  const run = async () => {
    setRunning(true);
    setNote('');
    const reply = await request('POST', '/api/replay', { timeout: RUN_TIMEOUT_MS });
    if (reply.status !== 200) {
      setNote(problem(reply) + (refused(reply) ? '' : ' · RESULT NOT KNOWN. THE REPLAY CAN STILL FINISH: RELOAD THE RUNS.'));
    }
    await load();
    setRunning(false);
  };

  return (
    <section>
      <h1>Replay</h1>
      <p className="bar">
        <button type="button" className="act" disabled={running} onClick={run}>Run replay</button>
        <button type="button" className="act" disabled={running} onClick={load}>Reload runs</button>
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
                <td>{r.run}</td><td>{r.started_at}</td><td>{r.records}</td><td>{r.last_sequence}</td>
                <td>{r.live_hash}</td><td>{r.replay_hash}</td><td>{result(r)}</td><td>{r.duration_us}</td>
              </tr>
            ))}
        </Panel>
      </div>
    </section>
  );
}
