import { isObject, problem, refused, type Answer } from './api';
import { session } from './session';

// State of the /trade page (T24). Contract: docs/ops-api.md, Order routes. It lives outside the page, like the feed, so the
// answer to a command is not lost when the user leaves the page, or when the login ends, before it comes (T37).
export type Order = {
  order_id: number; client_id: number; side: 'buy' | 'sell'; price: string; quantity: number; remaining: number;
};
type Report = { kind: string; order_id: number; price?: string; quantity: number; remaining: number; reason?: string };
// clientId: of a new order. The gateway knows the order by its account and this id.
export type Command = { text: string; method: 'POST' | 'PATCH' | 'DELETE'; path: string; json?: unknown; clientId?: string };
// retry: nothing reached the core, so the same command can go again. unknown: the core may run it, now or later.
type Outcome = 'done' | 'rejected' | 'retry' | 'unknown';
export type Result = { n: number; command: Command; symbol: string; account: number; outcome: Outcome; answer: Answer; reports: Report[] };
export const DUPLICATE = 'duplicate_client_order_id';

type View = {
  symbol: string;
  clientId: string; // of the next new order
  orders?: Order[];
  more: boolean; // the account has more orders than the core puts in one answer
  current: boolean; // false: the orders can have changed since they were read
  cause: string; // why there are no current orders
  // Of each person who used this tab, with the account that sent it. The page shows a person only their own.
  pending?: { text: string; account: number };
  results: Result[]; // newest first
};

const READ_MS = 2000;
const READ_TIMEOUT_MS = 3000;
const KEPT = 100; // results, and each older one that is not known
const NEW_FORM = { symbol: 'DEMO', more: false, current: false, cause: problem() };

function outcome(answer: Answer, reports: Report[]): Outcome {
  if (answer.status === 200 && reports.length > 0) return 'done';
  if (!refused(answer)) return 'unknown';
  return answer.status === 503 || answer.body?.error === 'rate_limited' ? 'retry' : 'rejected';
}

// The core has the client id of this order now. It keeps the id of an order that it rejects too. A refusal by the
// gateway has no sequence, and it uses no id.
const usedId = ({ outcome, answer }: Result) =>
  outcome === 'done' || (outcome === 'rejected' && typeof answer.body?.sequence === 'number');

// The results that are still not known. For an order: no later answer shows that the core has its client id.
export const notKnown = (results: Result[]) => results.filter((r, i) => r.outcome === 'unknown' && !results.slice(0, i).some((later) => (
  later.command.clientId !== undefined && later.command.clientId === r.command.clientId && later.account === r.account
  && (usedId(later) || later.answer.body?.error === DUPLICATE))));

class Desk {
  private listeners = new Set<() => void>();
  private leave = () => {}; // stops the calls from the login store
  private reads = 0;
  private timer?: ReturnType<typeof setTimeout>;
  private lastId = Date.now(); // not read from the form, where any text can stand
  private person = session.getView().person; // the login that the view is for
  private view: View = { ...NEW_FORM, clientId: String(this.lastId), results: [] };

  // For useSyncExternalStore: the orders are read while the page is open, from each login on.
  subscribe = (listener: () => void) => {
    this.listeners.add(listener);
    if (this.listeners.size === 1) {
      this.leave = session.subscribe(this.read);
      this.read();
    }
    return () => {
      this.listeners.delete(listener);
      if (this.listeners.size > 0) return;
      this.leave();
      this.stop();
      this.set({ current: false });
    };
  };

  // Each login, and each end of one, starts with a new form and no orders. A login can end while /trade is closed, so
  // this looks when somebody asks for the view: the page never draws the view of the last person.
  getView = () => {
    const { person } = session.getView();
    if (person !== this.person) {
      this.person = person;
      const { pending, results } = this.view;
      this.view = { ...NEW_FORM, clientId: this.unknownId() ?? this.nextId(), pending, results };
    }
    return this.view;
  };

  use(symbol: string) {
    const { clientId } = this.getView();
    this.set({ symbol, clientId: this.unknownId() ?? clientId, orders: undefined, current: false, cause: problem() });
    this.read();
  }

  setClientId = (clientId: string) => this.set({ clientId });
  newClientId = () => this.setClientId(this.nextId());

  // The account comes from the token (docs/ops-api.md), so no request names it.
  async send(command: Command) {
    const { pending, symbol } = this.getView();
    const { person } = this;
    if (pending || typeof person?.account !== 'number') return;
    const { account } = person;
    this.stop();
    this.set({ pending: { text: command.text, account }, current: false, cause: problem() });
    const answer = await session.request(command.method, command.path, { json: command.json });
    const reports = Array.isArray(answer.body?.reports) ? (answer.body.reports.filter(isObject) as Report[]) : [];
    const { results } = this.getView(); // the login can be another one now
    const result = { n: (results[0]?.n ?? 0) + 1, command, symbol, account, outcome: outcome(answer, reports), answer, reports };
    const all = [result, ...results];
    const open = notKnown(all);
    this.set({ pending: undefined, results: all.filter((r, i) => i < KEPT || open.includes(r)) });
    if (this.person !== person) {
      // The answer changes nothing in the form of the next person. If it is the same person again, an unknown order
      // still brings its client id back.
      if (this.person?.account === account) this.setClientId(this.unknownId() ?? this.view.clientId);
    } else if (command.clientId !== undefined) {
      // Else the id that was sent is the next one, also if the form got another id meanwhile: a second send is then
      // refused as a duplicate, never a second order.
      if (usedId(result)) this.newClientId();
      else this.setClientId(command.clientId);
    }
    this.read();
  }

  private nextId() {
    this.lastId = Math.max(Date.now(), this.lastId + 1);
    return String(this.lastId);
  }

  // An order of this person with an unknown result gives its client id back to the form, so a second send is refused.
  private unknownId = () => notKnown(this.view.results)
    .find((r) => r.account === this.person?.account && r.command.clientId !== undefined)?.command.clientId;

  // Drops the read that is open, so an answer from before a command never passes for the state after it.
  private stop() {
    clearTimeout(this.timer);
    this.reads++;
  }

  // The end of a login calls this too. So an answer that ends the login, or comes after it, starts no new timer.
  private read = async () => {
    this.stop();
    const n = this.reads;
    if (this.getView().pending || typeof this.person?.account !== 'number' || this.listeners.size === 0) return;
    const answer = await session.request('GET', '/api/orders', { timeout: READ_TIMEOUT_MS });
    if (n !== this.reads) return;
    const orders = answer.status === 200 ? answer.body?.orders : undefined;
    this.set(Array.isArray(orders) && orders.every(isObject)
      ? { orders: orders as Order[], more: answer.body?.more === true, current: true }
      : { current: false, cause: problem(answer) });
    this.timer = setTimeout(this.read, READ_MS);
  };

  private set(change: Partial<View>) {
    this.view = { ...this.getView(), ...change };
    this.listeners.forEach((listener) => listener());
  }
}

export const desk = new Desk();
