import { isObject, problem, refused, request, type Answer } from './api';

// State of the /trade page (T24). Contract: docs/api.md. It lives outside the page, like the feed, so the answer
// to a command is not lost when the user leaves the page before it comes.
export type Order = {
  order_id: number; client_id: number; side: 'buy' | 'sell'; price: string; quantity: number; remaining: number;
};
type Report = { kind: string; order_id: number; price?: string; quantity: number; remaining: number; reason?: string };
// clientId: of a new order. The gateway knows the order by its account and this id.
export type Command = { text: string; method: 'POST' | 'PATCH' | 'DELETE'; path: string; json?: unknown; clientId?: string };
// retry: nothing reached the core, so the same command can go again. unknown: the core may run it, now or later.
type Outcome = 'done' | 'rejected' | 'retry' | 'unknown';
export type Result = { n: number; command: Command; symbol: string; account?: number; outcome: Outcome; answer: Answer; reports: Report[] };
export const DUPLICATE = 'duplicate_client_order_id';

type View = {
  symbol: string;
  account?: number;
  clientId: string; // of the next new order
  orders?: Order[];
  more: boolean; // the account has more orders than the core puts in one answer
  current: boolean; // false: the orders can have changed since they were read
  cause: string; // why there are no current orders
  pending?: Command;
  results: Result[]; // newest first
};

const READ_MS = 2000;
const READ_TIMEOUT_MS = 3000;
const KEPT = 100; // results, and each older one that is not known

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
  private reads = 0;
  private timer?: ReturnType<typeof setTimeout>;
  private lastId = Date.now(); // not read from the form, where any text can stand
  private view: View = {
    symbol: 'DEMO', clientId: String(this.lastId), more: false, current: false, cause: 'SET AN ACCOUNT', results: [],
  };

  // For useSyncExternalStore: the orders are read while the page is open.
  subscribe = (listener: () => void) => {
    this.listeners.add(listener);
    if (this.listeners.size === 1) this.read();
    return () => {
      this.listeners.delete(listener);
      if (this.listeners.size > 0) return;
      this.stop();
      this.set({ current: false });
    };
  };
  getView = () => this.view;

  use(symbol: string, account: number) {
    // An order of this account with an unknown result gets its client id back, so a second send is refused.
    const order = notKnown(this.view.results).find((r) => r.account === account && r.command.clientId !== undefined);
    const clientId = order?.command.clientId ?? this.view.clientId;
    this.set({ symbol, account, clientId, orders: undefined, current: false, cause: problem() });
    this.read();
  }

  setClientId = (clientId: string) => this.set({ clientId });
  newClientId = () => {
    this.lastId = Math.max(Date.now(), this.lastId + 1);
    this.setClientId(String(this.lastId));
  };

  async send(command: Command) {
    if (this.view.pending) return;
    this.stop();
    this.set({ pending: command, current: false, cause: problem() });
    const answer = await request(command.method, command.path, { json: command.json });
    const reports = Array.isArray(answer.body?.reports) ? (answer.body.reports.filter(isObject) as Report[]) : [];
    const { symbol, account, results } = this.view; // "Use account" is closed while a command is open
    const result = { n: (results[0]?.n ?? 0) + 1, command, symbol, account, outcome: outcome(answer, reports), answer, reports };
    const all = [result, ...results];
    const open = notKnown(all);
    this.set({ pending: undefined, results: all.filter((r, i) => i < KEPT || open.includes(r)) });
    if (command.clientId !== undefined) {
      // Else the id that was sent is the next one, also if the form got another id meanwhile: a second send is then
      // refused as a duplicate, never a second order.
      if (usedId(result)) this.newClientId();
      else this.setClientId(command.clientId);
    }
    this.read();
  }

  // Drops the read that is open, so an answer from before a command never passes for the state after it.
  private stop() {
    clearTimeout(this.timer);
    this.reads++;
  }

  private async read() {
    this.stop();
    const n = this.reads;
    if (this.view.account === undefined || this.view.pending || this.listeners.size === 0) return;
    const answer = await request('GET', `/api/orders?account=${this.view.account}`, { timeout: READ_TIMEOUT_MS });
    if (n !== this.reads) return;
    const orders = answer.status === 200 ? answer.body?.orders : undefined;
    this.set(Array.isArray(orders) && orders.every(isObject)
      ? { orders: orders as Order[], more: answer.body?.more === true, current: true }
      : { current: false, cause: problem(answer) });
    this.timer = setTimeout(() => this.read(), READ_MS);
  }

  private set(change: Partial<View>) {
    this.view = { ...this.view, ...change };
    this.listeners.forEach((listener) => listener());
  }
}

export const desk = new Desk();
