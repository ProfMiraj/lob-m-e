import { useEffect, useRef, useState, useSyncExternalStore, type FormEvent } from 'react';
import Boundary from '../Boundary';
import Panel from '../Panel';
import SignIn from '../SignIn';
import { cell, isObject, problem, refused, type Answer } from '../api';
import { Act, Choice, Field, INTEGER } from '../form';
import { session } from '../session';

// The approval queue of the ops service (T32). Contract: docs/ops-api.md.
// The token stays in the memory of this tab (session.ts), until Log out or a reload.
// The page reads the queue only when the user acts. So nothing replaces the action while somebody reads it, and
// a decision carries the digest that was next to the action on the screen.
type Action = { name: string; args: Record<string, number> } | null;
type Outcome = { status?: string; reason?: string; message?: string };
type Proposal = {
  id: string; proposer: string; title: string; summary: string; given?: { title: string; summary: string }; action: Action; state: string; digest: string;
  evidence: { citations: string[]; low_confidence: boolean; events: unknown[]; order_id?: number | null };
  approver: string | null; editors: string[]; result: Outcome | null;
};
type AuditRecord = {
  ts?: number; actor?: string; event?: string; tool?: string; proposal?: string; outcome?: string; error?: string;
  result?: Outcome; unreadable?: string;
};
type Send = (path: string, json?: unknown) => Promise<Answer>;

const POST_TIMEOUT_MS = 60000; // a new proposal can take 30 s when a model writes its text (docs/ops-api.md)
const QUEUE = ['Proposal', 'State', 'Result', 'Title', 'Proposed by'];
const LOG = ['Time', 'Actor', 'Step', 'Proposal', 'Outcome', 'Detail'];

const values = (e: FormEvent<HTMLFormElement>) => {
  e.preventDefault();
  return Object.fromEntries(new FormData(e.currentTarget)) as Record<string, string>;
};
const words = (r?: Outcome | null) => [r?.status, r?.reason, r?.message].filter(Boolean).map(cell).join(' · ');
// Did the step do what it should? A note has nothing to do.
const ran = (r: Outcome) => r.status === 'accepted' || r.status === 'noted';
const time = (ts: unknown) => {
  const date = new Date(typeof ts === 'number' ? ts * 1000 : NaN); // seconds
  return Number.isNaN(date.getTime()) ? cell(ts) : date.toISOString();
};

// cancel_order is the only action that the ops service allows today.
function ActionFields({ action }: { action?: Action }) {
  const [name, setName] = useState(action?.name ?? 'none');
  return (
    <>
      <Choice label="Action" name="action" options={['none', 'cancel_order']} value={name} onChange={(e) => setName(e.target.value)} />
      {name === 'cancel_order' && (
        <>
          <Field label="Order to cancel" name="cancel" defaultValue={action?.args.order_id} {...INTEGER} />
          <Field label="Account" name="account" defaultValue={action?.args.account} {...INTEGER} />
        </>
      )}
    </>
  );
}
const actionOf = (f: Record<string, string>): Action =>
  (f.action === 'none' ? null : { name: f.action, args: { order_id: Number(f.cancel), account: Number(f.account) } });

// A model or a template can change what the proposer wrote. If it did, the approver sees both texts.
function Text({ label, by, given, text }: { label: string; by: string; given?: string; text: string }) {
  if (given === undefined || given === text) return <tr><td>{label}</td><td className="text">{text}</td></tr>;
  return (
    <>
      <tr><td className="text">{label}, in the words of {by}</td><td className="text">{given}</td></tr>
      <tr><td className="text">{label}, changed by the service</td><td className="text">{text}</td></tr>
    </>
  );
}

function Detail({ p, busy, act }: { p: Proposal; busy: boolean; act: Send }) {
  // The tick and the edit form belong to one version of the proposal, so one that changed starts again as not read.
  const version = `${p.state} ${p.digest}`;
  const [readVersion, setRead] = useState('');
  const [editVersion, setEdit] = useState('');
  const read = readVersion === version;
  const editing = editVersion === version;
  const path = `/proposals/${encodeURIComponent(p.id)}`;
  const { citations, low_confidence, events, order_id } = p.evidence;
  // An edit changes the action and not the evidence.
  const target = p.action?.args?.order_id;
  const otherOrder = target !== undefined && typeof order_id === 'number' && order_id !== target;
  const decide = (approve: boolean) => act(`${path}/decision`, { approve, digest: p.digest });
  return (
    <>
      <Panel title={`Proposal ${p.id}`} wide cols={['Item', 'Value']}>
        <tr><td>State</td><td>{p.state}</td></tr>
        <Text label="Title" by={p.proposer} given={p.given?.title} text={p.title} />
        <Text label="Summary" by={p.proposer} given={p.given?.summary} text={p.summary} />
        <tr><td>Proposed by</td><td>{p.proposer}</td></tr>
        <tr><td>Edited by</td><td>{p.editors.join(', ')}</td></tr>
        <tr><td>Decided by</td><td>{p.approver}</td></tr>
        <tr>
          <td>Documents</td>
          <td className="text">
            {citations.length === 0 ? 'NONE' : citations.map((c) => <div key={c}>{c}</div>)}
            {citations.length > 0 && low_confidence && <div className="warn">LOW CONFIDENCE: CHECK THEM BY HAND</div>}
          </td>
        </tr>
        <tr>
          <td>Events</td>
          <td className="text">
            {events.length === 0 && (typeof order_id === 'number' ? "NONE IN THE CORE'S MEMORY (AT MOST THE NEWEST 100)" : 'NONE')}
            {events.map((e, i) => <div key={i}>{JSON.stringify(e)}</div>)}
            {otherOrder && <div className="warn">{`THESE EVENTS ARE OF ORDER ${order_id}. THE ACTION IS ON ORDER ${target}.`}</div>}
          </td>
        </tr>
        <tr><td>Action</td><td>{p.action ? <pre>{JSON.stringify(p.action, null, 2)}</pre> : 'NONE: A NOTE, NOTHING TO RUN'}</td></tr>
        <tr><td>Digest</td><td className="text">{p.digest}</td></tr>
        {p.result && (
          <tr className={ran(p.result) ? undefined : 'warn'}><td>Result</td><td className="text">{words(p.result)}<pre>{JSON.stringify(p.result, null, 2)}</pre></td></tr>
        )}
        {p.state === 'drafted' && (
          <tr>
            <td>Decision</td>
            <td className="acts wrap">
              <label><input type="checkbox" checked={read} onChange={(e) => setRead(e.target.checked ? version : '')} />I have read this action and its digest</label>
              <Act busy={busy || !read} onClick={() => decide(true)}>Approve</Act>
              <Act busy={busy} onClick={() => decide(false)}>Reject</Act>
              <Act aria-expanded={editing} onClick={() => setEdit(editing ? '' : version)}>Edit action</Act>
            </td>
          </tr>
        )}
        {p.state === 'approved' && (
          <tr>
            <td>Execution</td>
            <td><Act busy={busy} onClick={() => act(`${path}/execute`)}>Execute action</Act></td>
          </tr>
        )}
      </Panel>
      {editing && (
        <form onSubmit={async (e) => {
          const answer = await act(`${path}/edit`, { action: actionOf(values(e)) });
          if (answer.status === 200) setEdit('');
        }}>
          <Panel title={`Action of ${p.id}`} cols={['Field', 'Value']}>
            <ActionFields action={p.action} />
            <tr><td /><td><Act type="submit" busy={busy}>Save action</Act></td></tr>
          </Panel>
        </form>
      )}
    </>
  );
}

export default function Ops() {
  const { person, cause } = useSyncExternalStore(session.subscribe, session.getView);
  const [answers, setAnswers] = useState<{ list?: Answer; audit?: Answer }>({});
  const [shown, setShown] = useState<unknown>();
  const [note, setNote] = useState('');
  const [step, setStep] = useState({ text: '', ok: true }); // from the answer itself, so it stays if the next read fails
  const [busy, setBusy] = useState(false);
  const [drafts, setDrafts] = useState(0);
  const loads = useRef(0);
  const { list, audit } = answers;
  // The login that sent a request has ended before the answer came. That answer is not for the next person.
  const late = () => session.getView().person !== person;

  const load = async () => {
    const n = ++loads.current;
    const get = (path: string) => session.request('GET', `/ops-api${path}`);
    const [nextList, nextAudit] = await Promise.all([get('/proposals'), get('/audit?limit=50')]);
    if (n !== loads.current || late()) return; // an old answer never replaces a newer one
    setAnswers({ list: nextList, audit: nextAudit });
  };
  // Each login, and each end of one, starts with an empty page.
  useEffect(() => {
    setShown(undefined);
    setNote('');
    setStep({ text: '', ok: true });
    setAnswers({});
    setBusy(false);
    if (person) load();
  }, [person]);

  const act: Send = async (path, json) => {
    setBusy(true);
    setNote('');
    setStep({ text: 'STEP RUNNING. THIS CAN TAKE 60 SECONDS.', ok: true });
    const answer = await session.request('POST', `/ops-api${path}`, { json, timeout: POST_TIMEOUT_MS });
    if (late()) return answer;
    const done = (answer.status === 200 || answer.status === 201) && answer.body !== null;
    if (done) {
      const { proposal, result } = answer.body as { proposal?: Proposal; result?: Outcome | null }; // proposal: of execute
      const { id, state } = proposal ?? (answer.body as Proposal);
      setStep({ text: [id, state, words(result)].filter(Boolean).map(cell).join(' · '), ok: !result || ran(result) });
    } else {
      setStep({ text: '', ok: true });
      setNote(problem(answer) + (refused(answer) ? ''
        : ' · RESULT NOT KNOWN. THE STEP MAY HAVE RUN: READ THE PROPOSAL AND THE AUDIT LOG BEFORE YOU REPEAT IT.'));
    }
    await load();
    if (!late()) setBusy(false);
    return answer;
  };

  const propose = async (e: FormEvent<HTMLFormElement>) => {
    const f = values(e);
    const answer = await act('/proposals', {
      title: f.title, summary: f.summary, ...(f.query && { query: f.query }),
      ...(f.events && { order_id: Number(f.events) }), ...(f.action !== 'none' && { action: actionOf(f) }),
    });
    if (answer.status !== 201 || late()) return;
    setShown(answer.body?.id);
    setDrafts(drafts + 1); // a new key empties the form
  };

  const proposals = person && list?.status === 200 && Array.isArray(list.body?.proposals)
    ? (list.body.proposals as Proposal[]) : undefined;
  const records = person && audit?.status === 200 && Array.isArray(audit.body?.records)
    ? (audit.body.records as AuditRecord[]) : undefined;
  const readable = (p: unknown): p is Proposal => isObject(p) && 'id' in p && typeof p.id === 'string';
  const open = proposals?.find((p) => readable(p) && p.id === shown);
  const why = (answer?: Answer) => (person ? problem(answer) : cause);

  return (
    <section>
      <h1>Ops</h1>
      <div className="bar">
        <span role="status" aria-label="Signed in">
          {person && `SIGNED IN AS ${person.actor} · ${person.account === null ? 'NO ACCOUNT' : `ACCOUNT ${person.account}`}`}
        </span>
        <Act busy={busy} onClick={() => { setNote(''); if (person) load(); else session.logIn(); }}>Reload</Act>
        {person && <Act busy={busy} onClick={session.logOut}>Log out</Act>}
        <span role="status" aria-label="Last step" className={step.ok ? '' : 'warn'}>{step.text}</span>
        {note && <span role="alert" className="warn">{note}</span>}
      </div>
      <div className="grid">
        <SignIn />
        <Panel title="Approval queue" wide cols={QUEUE} pending={why(list)}>
          {proposals?.length === 0 ? <tr><td colSpan={QUEUE.length} className="stale">NO PROPOSALS</td></tr>
            : proposals?.map((p, i) => (readable(p) ? (
              <tr key={p.id}>
                <td><button type="button" aria-pressed={p.id === shown} onClick={() => setShown(p.id)}>{p.id}</button></td>
                <td>{cell(p.state)}</td><td>{cell(p.result?.status)}</td><td className="text">{cell(p.title)}</td><td>{cell(p.proposer)}</td>
              </tr>
            ) : <tr key={i} className="warn"><td colSpan={QUEUE.length}>UNREADABLE PROPOSAL: {JSON.stringify(p)}</td></tr>))}
        </Panel>
        {open && (
          <Boundary key={open.id} name={`Proposal ${open.id}`}>
            <Detail p={open} busy={busy} act={act} />
          </Boundary>
        )}
        {proposals && (
          <form key={drafts} onSubmit={propose}>
            <Panel title="New proposal" cols={['Field', 'Value']}>
              <Field label="Title" name="title" />
              <Field label="Summary" name="summary" />
              <Field label="Document query" name="query" required={false} placeholder="optional" />
              <Field label="Events of order" name="events" required={false} placeholder="optional" {...INTEGER} />
              <ActionFields />
              <tr><td /><td><Act type="submit" busy={busy}>Propose</Act></td></tr>
            </Panel>
          </form>
        )}
        <Panel title="Audit log" wide cols={LOG} pending={why(audit)}>
          {records?.length === 0 ? <tr><td colSpan={LOG.length} className="stale">NO RECORDS</td></tr>
            : records?.map((record, i) => {
              const r = isObject(record) ? record : {};
              let detail = cell(r.error ?? words(r.result));
              if (r !== record) detail = `UNREADABLE RECORD: ${JSON.stringify(record)}`;
              else if (r.unreadable !== undefined) detail = `UNREADABLE LINE: ${cell(r.unreadable)}`;
              return (
                <tr key={i}>
                  <td>{time(r.ts)}</td><td>{cell(r.actor)}</td><td>{cell(r.event ?? r.tool)}</td>
                  <td>{cell(r.proposal)}</td><td>{cell(r.outcome)}</td><td className="text">{detail}</td>
                </tr>
              );
            })}
        </Panel>
      </div>
    </section>
  );
}
