import { useState, useSyncExternalStore, type FormEvent } from 'react';
import Panel from '../Panel';
import { cell, problem } from '../api';
import { Act, Choice, Field, INTEGER } from '../form';
import { DUPLICATE, desk, notKnown, type Order, type Result } from '../trade';

const LABEL = { done: '', rejected: 'REJECTED', retry: 'NOT TAKEN', unknown: 'RESULT NOT KNOWN' };
const kinds = (r: Result) => r.reports.map((p) => (p.reason ? `${p.kind} (${p.reason})` : p.kind)).join(', ');

// What the user needs to know after the backend's own words. here: the page still has the account and the symbol of
// this command. If not, it offers no "Send again", because that would act for an account that is not on the screen.
function advice({ outcome, answer, command, symbol, account }: Result, here: boolean, clientId: string): string {
  const whose = `It was for account ${account}, symbol ${symbol}.`;
  if (outcome === 'retry') return ` · Nothing reached the core. ${here ? 'The same command is safe to send again.' : whose}`;
  if (answer.body?.error === DUPLICATE) {
    return ' · The core already knows this client id, so this command made no order. For one more order, press New id first.';
  }
  if (outcome !== 'unknown') return '';
  const state = answer.status === 504 && answer.body?.error === 'report_timeout'
    ? 'The command is in the queue of the core, but its report did not arrive in time.' : 'The command may have reached the core.';
  const id = here && command.clientId === clientId ? ' The client id stays, so the core refuses a second copy of this order.'
    : ' The form has another client id or account now, so Send order makes a new order.';
  const read = here ? 'Read the working orders' : `${whose} Read the working orders of that account`;
  return ` · ${state} ${read} before you do anything else.${command.clientId === undefined ? '' : id}`;
}

// open: the client ids of other orders of this account whose result is not known.
type Last = { result?: Result; pending?: string; here: boolean; clientId: string; open: string[] };
function LastCommand({ result, pending, here, clientId, open }: Last) {
  let text = 'NO COMMAND SENT';
  if (pending) text = `SENDING · ${pending}`;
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
          {` · RESULT NOT KNOWN for client id ${open.join(', ')} of this account. Read the working orders before you send a new order.`}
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
  const { symbol, account, clientId, orders, more, current, cause, pending, results } = useSyncExternalStore(desk.subscribe, desk.getView);
  const [type, setType] = useState('limit');
  const [amending, setAmending] = useState<number>();
  const busy = pending !== undefined;
  const newest = results[0] as Result | undefined;
  const here = newest?.account === account && newest?.symbol === symbol;
  const retry = newest?.outcome === 'retry' && here ? newest.command : undefined;
  // The text of the newest command says it for that command, but not while another one is on its way.
  const open = notKnown(results).filter((r) => r.account === account && (busy || r !== newest)).flatMap((r) => r.command.clientId ?? []);

  const use = (e: FormEvent<HTMLFormElement>) => {
    e.preventDefault();
    const form = new FormData(e.currentTarget);
    desk.use(String(form.get('symbol')), Number(form.get('account')));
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
      json: { symbol, account, client_id: Number(clientId), side, type, tif, ...(type === 'limit' && { price }), quantity: Number(quantity) },
    });
  };

  const cancel = (id: number) => desk.send({
    text: `CANCEL order ${id}`,
    method: 'DELETE',
    path: `/api/orders/${id}?symbol=${encodeURIComponent(symbol)}&account=${account}`,
  });

  const amend = (e: FormEvent<HTMLFormElement>, id: number) => {
    e.preventDefault();
    const { price, quantity } = Object.fromEntries(new FormData(e.currentTarget)) as Record<string, string>;
    setAmending(undefined);
    desk.send({
      text: `AMEND order ${id} to ${quantity} at ${price}`,
      method: 'PATCH',
      path: `/api/orders/${id}`,
      json: { symbol, account, price, quantity: Number(quantity) },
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
    <section>
      <h1>Trade</h1>
      <div className="bar">
        <LastCommand result={newest} pending={pending?.text} here={here} clientId={clientId} open={open} />
        {retry && !pending && <Act onClick={() => desk.send(retry)}>Send again</Act>}
      </div>
      {orders && (
        <p className={current ? 'feed' : 'feed warn'}>
          ACCOUNT {account} · {current ? 'ORDERS CURRENT, READ EVERY 2 SECONDS' : `LAST KNOWN ORDERS, NOT CURRENT · ${cause}`}
        </p>
      )}
      <div className="grid">
        <form onSubmit={use}>
          <Panel title="Who trades" cols={['Field', 'Value']}>
            <Field label="Symbol" name="symbol" defaultValue={symbol} />
            <Field label="Account" name="account" defaultValue={account} {...INTEGER} />
            <tr><td /><td><Act type="submit" busy={busy}>Use account</Act></td></tr>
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
        <Panel title="Fills of this page's commands" wide cols={['Sequence', 'Order', 'Price', 'Qty', 'Remaining']}>
          {fills.length > 0 ? fills : <tr><td colSpan={5} className="stale">NO FILLS</td></tr>}
          <tr>
            <td colSpan={5} className="text stale">
              A later order can fill a resting order. The core does not report that fill here yet: read Remaining in the working orders.
            </td>
          </tr>
        </Panel>
        <Panel title="Rejects and unknown results" wide cols={['Command', 'Result', 'Reason', 'Message', 'Sequence']}>
          {rejects.length > 0 ? rejects : <tr><td colSpan={5} className="stale">NONE</td></tr>}
        </Panel>
      </div>
    </section>
  );
}
