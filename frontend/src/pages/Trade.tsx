import { useLayoutEffect, useRef, useState, useSyncExternalStore, type FormEvent } from 'react';
import Panel from '../Panel';
import SignIn, { SignedIn } from '../SignIn';
import { cell, problem } from '../api';
import { Act, Choice, Field, INTEGER } from '../form';
import { session } from '../session';
import { DUPLICATE, desk, notKnown, type Order, type Result } from '../trade';

const LABEL = { done: '', rejected: 'REJECTED', retry: 'NOT TAKEN', unknown: 'RESULT NOT KNOWN' };
const kinds = (r: Result) => r.reports.map((p) => (p.reason ? `${p.kind} (${p.reason})` : p.kind)).join(', ');

const MAYBE = 'The command may have reached the core.';
// For a new order with an unknown result. The working orders alone do not show what happened to it.
const ORDER_FACTS = 'An order that traded at once is not in the working orders. '
  + 'If you still want the order, send it again with the same client id: the core never runs it two times.';

// What the user needs to know after the backend's own words. here: the page still has the symbol of this command. If
// not, it offers no "Send again", because that would act for a symbol that is not on the screen.
function advice({ outcome, answer, command, symbol }: Result, here: boolean, clientId: string): string {
  const which = `It was for symbol ${symbol}.`;
  if (outcome === 'retry') return ` · Nothing reached the core. ${here ? 'The same command is safe to send again.' : which}`;
  if (answer.body?.error === DUPLICATE) {
    return ' · The core already knows this client id, so this command made no order. For one more order, press New id first.';
  }
  if (outcome !== 'unknown') return '';
  const state = answer.status === 504 && answer.body?.error === 'report_timeout'
    ? 'The command is in the queue of the core, but its report did not arrive in time.' : MAYBE;
  const facts = command.clientId === undefined ? 'Read the working orders before you do anything else.' : ORDER_FACTS;
  const otherId = command.clientId === undefined || command.clientId === clientId ? ''
    : ' The form has another client id now, so Send order makes a new order.';
  return ` · ${state} ${here ? '' : `${which} `}${facts}${otherId}`;
}

// pending: the words for a command that is on its way. open: the client ids of other orders of this account whose result
// is not known.
type Last = { loggedIn: boolean; result?: Result; pending?: string; here: boolean; clientId: string; open: string[] };
function LastCommand({ loggedIn, result, pending, here, clientId, open }: Last) {
  let text = loggedIn ? 'NO COMMAND SENT' : 'NOBODY IS LOGGED IN';
  if (pending) text = pending;
  else if (result) {
    const { command, outcome, reports, answer } = result;
    text = `${command.text} · ` + (outcome === 'done'
      ? `${kinds(result)} · ORDER ${reports[0].order_id} · SEQUENCE ${answer.body?.sequence}`
      : `${LABEL[outcome]} · ${problem(answer)}${advice(result, here, clientId)}`);
  }
  const warn = !pending && result && result.outcome !== 'done';
  return (
    <p role="status" aria-label="Last command" className={warn ? 'warn' : pending || !result ? 'stale' : undefined}>
      {text}
      {open.length > 0 && (
        <span className="warn">
          {` · RESULT NOT KNOWN for client id ${open.join(', ')} of this account. ${MAYBE} ${ORDER_FACTS}`}
        </span>
      )}
    </p>
  );
}

// Command, result, reason, message, sequence. The reason and the message are the backend's, unchanged.
function rejectRows(r: Result): (string | number | undefined)[][] {
  const { error, message, sequence } = (r.answer.body ?? {}) as { error?: string; message?: string; sequence?: number };
  if (r.outcome !== 'done') return [[r.command.text, LABEL[r.outcome], error ?? problem(r.answer), message, sequence]];
  return r.reports.filter((p) => p.reason).map((p) => [r.command.text, p.kind, p.reason, '', sequence]);
}

export default function Trade() {
  const { person, cause: loggedOut } = useSyncExternalStore(session.subscribe, session.getView);
  const view = useSyncExternalStore(desk.subscribe, desk.getView);
  const { symbol, clientId, orders, more, current, pending } = view;
  const [type, setType] = useState('limit');
  const [amending, setAmending] = useState<number>();
  const page = useRef<HTMLElement>(null);
  const account = person?.account ?? undefined;
  // Another person can have used this tab before. Nobody sees or repeats a command of somebody else.
  const results = view.results.filter((r) => r.account === account);
  const sending = pending && (pending.account === account ? `SENDING · ${pending.text}` : 'SENDING');
  let { cause } = view;
  if (!person) cause = loggedOut;
  else if (account === undefined) cause = 'YOUR TOKEN HAS NO ACCOUNT, SO YOU CANNOT TRADE';
  const busy = pending !== undefined;
  const newest = results[0] as Result | undefined;
  const here = newest?.symbol === symbol;
  const retry = newest?.outcome === 'retry' && here ? newest.command : undefined;
  // The text of the newest command says it for that command, but not while another one is on its way.
  const open = notKnown(results).filter((r) => busy || r !== newest).flatMap((r) => r.command.clientId ?? []);

  // Each login, and each end of one, starts with empty forms. The fields stay, and so does the keyboard focus.
  useLayoutEffect(() => {
    setType('limit');
    setAmending(undefined);
    page.current!.querySelectorAll('form').forEach((form) => form.reset());
  }, [person]);

  const use = (e: FormEvent<HTMLFormElement>) => {
    e.preventDefault();
    desk.use(String(new FormData(e.currentTarget).get('symbol')));
  };

  const order = (e: FormEvent<HTMLFormElement>) => {
    e.preventDefault();
    const { side, tif, price, quantity } = Object.fromEntries(new FormData(e.currentTarget)) as Record<string, string>;
    desk.send({
      text: `NEW ${side} ${quantity} ${type}${type === 'limit' ? ` ${price}` : ''}, account ${account}, client id ${clientId}`,
      method: 'POST',
      path: '/api/orders',
      clientId,
      // The price goes out as the text that was typed: a number could change it.
      json: { symbol, client_id: Number(clientId), side, type, tif, ...(type === 'limit' && { price }), quantity: Number(quantity) },
    });
  };

  const cancel = (id: number) => desk.send({
    text: `CANCEL order ${id}`,
    method: 'DELETE',
    path: `/api/orders/${id}?symbol=${encodeURIComponent(symbol)}`,
  });

  const amend = (e: FormEvent<HTMLFormElement>, id: number) => {
    e.preventDefault();
    const { price, quantity } = Object.fromEntries(new FormData(e.currentTarget)) as Record<string, string>;
    setAmending(undefined);
    desk.send({
      text: `AMEND order ${id} to ${quantity} at ${price}`,
      method: 'PATCH',
      path: `/api/orders/${id}`,
      json: { symbol, price, quantity: Number(quantity) },
    });
  };

  const working = (o: Order) => {
    const id = o.order_id;
    const form = `amend-${id}`;
    const open = amending === id;
    return (
      <tr key={id} className={current ? undefined : 'stale'}>
        <td>{cell(id)}</td>
        <td>{cell(o.client_id)}</td>
        <td className={current ? (o.side === 'buy' ? 'bid' : 'ask') : undefined}>{String(cell(o.side)).toUpperCase()}</td>
        <td>{open ? <input form={form} name="price" aria-label={`New price of order ${id}`} defaultValue={o.price} required autoFocus inputMode="decimal" size={10} /> : cell(o.price)}</td>
        <td>{open ? <input form={form} name="quantity" aria-label={`New total quantity of order ${id}`} defaultValue={o.quantity} required {...INTEGER} size={8} /> : cell(o.quantity)}</td>
        <td>{cell(o.remaining)}</td>
        <td className="acts">
          {open && (
            <form id={form} onSubmit={(e) => amend(e, id)}>
              <Act type="submit" busy={busy} aria-label={`Send amend of order ${id}`}>Send</Act>
            </form>
          )}
          <Act busy={busy} onClick={() => setAmending(open ? undefined : id)}
            aria-label={open ? `Close amend of order ${id}` : `Amend order ${id}`}>{open ? 'Close' : 'Amend'}</Act>
          <Act busy={busy} onClick={() => cancel(id)} aria-label={`Cancel order ${id}`}>Cancel</Act>
        </td>
      </tr>
    );
  };

  const fills = results.flatMap((r) => r.reports.filter((p) => p.kind === 'fill').map((p, i) => (
    <tr key={`${r.n}-${i}`}>
      <td>{cell(r.answer.body?.sequence)}</td><td>{cell(p.order_id)}</td><td>{cell(p.price)}</td><td>{cell(p.quantity)}</td><td>{cell(p.remaining)}</td>
    </tr>
  )));
  const rejects = results.flatMap((r) => rejectRows(r).map((cells, i) => (
    <tr key={`${r.n}-${i}`} className={r.outcome === 'unknown' ? 'warn' : undefined}>
      {cells.map((c, j) => <td key={j} className={j === 0 || j === 3 ? 'text' : undefined}>{cell(c)}</td>)}
    </tr>
  )));

  return (
    <section ref={page}>
      <h1>Trade</h1>
      <div className="bar">
        <SignedIn />
        {person && <Act busy={busy} onClick={session.logOut}>Log out</Act>}
        <LastCommand loggedIn={person !== undefined} result={newest} pending={sending} here={here} clientId={clientId} open={open} />
        {retry && !pending && <Act onClick={() => desk.send(retry)}>Send again</Act>}
      </div>
      {orders && (
        <p className={current ? 'feed' : 'feed warn'}>
          ACCOUNT {account} · {current ? 'ORDERS CURRENT, READ EVERY 2 SECONDS' : `LAST KNOWN ORDERS, NOT CURRENT · ${cause}`}
        </p>
      )}
      <div className="grid">
        <SignIn />
        <form onSubmit={use}>
          <Panel title="Market" cols={['Field', 'Value']}>
            <Field label="Symbol" name="symbol" defaultValue={symbol} />
            <tr><td /><td><Act type="submit" busy={busy}>Use symbol</Act></td></tr>
          </Panel>
        </form>
        <form onSubmit={order}>
          <Panel title="Order entry" cols={['Field', 'Value']}>
            <Choice label="Side" name="side" options={['buy', 'sell']} />
            <Choice label="Type" options={['limit', 'market']} value={type} onChange={(e) => setType(e.target.value)} />
            <Choice label="Time in force" name="tif" options={['gtc', 'ioc', 'fok']} />
            <Field label="Price" name="price" inputMode="decimal" disabled={type === 'market'} />
            <Field label="Quantity" name="quantity" {...INTEGER} />
            <Field label="Client id" value={clientId} onChange={(e) => desk.setClientId(e.target.value)} {...INTEGER} />
            <tr>
              <td />
              <td className="acts">
                <Act type="submit" busy={busy} disabled={account === undefined}>Send order</Act>
                <Act busy={busy} onClick={desk.newClientId}>New id</Act>
              </td>
            </tr>
          </Panel>
        </form>
        <Panel title="Working orders" wide cols={['Order', 'Client id', 'Side', 'Price', 'Total qty', 'Remaining', 'Actions']} pending={cause}>
          {orders && (
            <>
              {more && (
                <tr><td colSpan={7} className="text warn">{`THIS LIST IS NOT COMPLETE. IT HAS ONLY THE NEWEST ${orders.length} ORDERS OF THE ACCOUNT.`}</td></tr>
              )}
              {orders.length === 0 ? <tr><td colSpan={7} className="stale">NO WORKING ORDERS</td></tr> : orders.map(working)}
            </>
          )}
        </Panel>
        <Panel title="Fills of this page's commands" wide cols={['Sequence', 'Order', 'Price', 'Qty', 'Remaining']} pending={cause}>
          {person && (
            <>
              {fills.length > 0 ? fills : <tr><td colSpan={5} className="stale">NO FILLS</td></tr>}
              <tr>
                <td colSpan={5} className="text stale">
                  A later order can fill a resting order. The core does not report that fill here yet: read Remaining in the working orders.
                </td>
              </tr>
            </>
          )}
        </Panel>
        <Panel title="Rejects and unknown results" wide cols={['Command', 'Result', 'Reason', 'Message', 'Sequence']} pending={cause}>
          {person && (rejects.length > 0 ? rejects : <tr><td colSpan={5} className="stale">NONE</td></tr>)}
        </Panel>
      </div>
    </section>
  );
}
