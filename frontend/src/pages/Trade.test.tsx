import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { ALICE, BOB, CAROL, DENIED, NEVER, fakeBackend, me, panel, rows, wait } from '../fakes';
import css from '../styles.css?raw';

// The examples of docs/api.md. alice has the account 7, bob the account 8, and carol none.
const ORDER = { order_id: 4, client_id: 3, side: 'buy', price: '100.00', quantity: 3, remaining: 3 };
const accepted = { kind: 'accepted', account: 7, client_id: 3, order_id: 4, price: '100.00', quantity: 3, remaining: 3 };
const ACCEPTED = [200, { sequence: 4, reports: [accepted] }] as [number, unknown];
const COLLAR = [422, {
  error: 'price_collar', message: 'rejected by the core; see reports', sequence: 5,
  reports: [{ kind: 'rejected', account: 7, client_id: 4, order_id: 5, quantity: 0, remaining: 0, reason: 'price_collar' }],
}] as [number, unknown];
const TICK = [400, { error: 'invalid_tick', message: 'rejected by the gateway; no sequence was used' }] as [number, unknown];
const OVERLOAD = [503, { error: 'overload', message: 'the ring is full' }] as [number, unknown];
const FULL = [503, { error: 'too_many_open_orders', message: 'the core holds 100000 open orders' }] as [number, unknown];
const LIMITED = [429, { error: 'rate_limited', message: 'too many order commands' }] as [number, unknown];
const TIMEOUT = [504, { error: 'report_timeout', message: 'no report within 2 seconds', sequence: 6 }] as [number, unknown];
const UNCLEAR = [504, { error: 'result_unknown', message: 'the command may have run' }] as [number, unknown];

const ME = 'GET /ops-api/me';
const NEW = 'POST /api/orders';
const ORDERS = 'GET /api/orders';
const CANCEL = 'DELETE /api/orders/4?symbol=DEMO';
const REJECTS = 'Rejects and unknown results';
const FILLS = "Fills of this page's commands";
const WORKING = 'Working orders';
let backend: ReturnType<typeof fakeBackend>;

const field = (name: string) => screen.getByLabelText(name) as HTMLInputElement;
const type = (name: string, value: string) => fireEvent.change(field(name), { target: { value } });
const press = async (name: string) => {
  fireEvent.click(screen.getByRole('button', { name }));
  await wait();
};
const last = () => screen.getByRole('status', { name: 'Last command' });
const signedIn = () => screen.getByRole('status', { name: 'Signed in' }).textContent;
const setOrders = (...orders: unknown[]) => { backend.routes[ORDERS] = [200, { orders }]; };
const sendOrder = async (price = '100.00', quantity = '3') => {
  type('Price', price);
  type('Quantity', quantity);
  await press('Send order');
};
const signIn = async (token = ALICE) => {
  type('Token', token);
  await press('Use token');
};
const useSymbol = async (symbol: string) => {
  type('Symbol', symbol);
  await press('Use symbol');
};
const visit = async (key: string) => {
  fireEvent.keyDown(document.body, { key });
  await wait();
};

// As a new tab, or a reload: the login and the state of the page live in modules, so each test needs new ones.
const openTab = async () => {
  vi.useRealTimers();
  vi.resetModules();
  const { default: App } = await import('../App');
  vi.useFakeTimers();
  window.history.pushState(null, '', '/trade');
  render(<App />);
  await wait();
};

beforeEach(async () => {
  backend = fakeBackend({ [ME]: me });
  setOrders();
  await openTab();
});
afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

describe('T24 clause 1: reject reasons word for word from the backend', () => {
  it.each([
    ['the core', COLLAR, 'price_collar', 'rejected by the core; see reports', '5'],
    ['the gateway', TICK, 'invalid_tick', 'rejected by the gateway; no sequence was used', ''],
    ['a later version, with a reason this page does not know', [422, { error: 'new_Reason-1', message: 'Some  text.', sequence: 8, reports: [] }] as [number, unknown], 'new_Reason-1', 'Some  text.', '8'],
  ])('from %s', async (_, reply, reason, message, sequence) => {
    await signIn();
    backend.routes[NEW] = reply;
    await sendOrder('20000.00', '1');
    expect(rows(REJECTS)).toHaveLength(1);
    expect(rows(REJECTS)[0].slice(1)).toEqual(['REJECTED', reason, message, sequence]);
    expect(last().textContent).toContain(`REJECTED · ${reason} · ${message}`);
    // The core used the client id of an order that it rejected. The gateway did not: it gave no sequence.
    const sent = String(JSON.parse(backend.sent('POST')[0].body!).client_id);
    expect(field('Client id').value === sent).toBe(sequence === '');
  });

  it('no style changes the case of these words, or hides the warning colour', async () => {
    const style = document.head.appendChild(document.createElement('style'));
    style.textContent = css;
    await signIn();
    backend.routes[NEW] = COLLAR;
    await sendOrder();
    const transform = (e: Element) => getComputedStyle(e).textTransform;
    expect(transform(panel(REJECTS).querySelector('h2')!)).toBe('uppercase'); // the stylesheet works in this test
    const words = [last(), ...panel(REJECTS).querySelectorAll('tbody, tbody tr, tbody td')];
    for (const e of words) expect(transform(e)).not.toBe('uppercase');
    expect(getComputedStyle(last()).color).toBe('var(--warn)'); // jsdom does not resolve a variable
    style.remove();
  });

  it('a button that does nothing now looks closed', async () => {
    const style = document.head.appendChild(document.createElement('style'));
    style.textContent = css;
    await signIn();
    const color = () => getComputedStyle(screen.getByRole('button', { name: 'New id' })).color;
    expect(color()).toBe('var(--info)');
    backend.routes[NEW] = NEVER;
    await sendOrder();
    expect(color()).toBe('var(--stale)');
    style.remove();
  });

  it('shows the reason of a cancel by self-trade prevention, which is not a reject', async () => {
    await signIn();
    backend.routes[NEW] = [200, { sequence: 9, reports: [
      accepted, { ...accepted, kind: 'cancelled', remaining: 0, reason: 'self_trade_prevention' }] }];
    await sendOrder();
    expect(rows(REJECTS)[0].slice(1)).toEqual(['cancelled', 'self_trade_prevention', '', '9']);
    expect(last().textContent).toContain('accepted, cancelled (self_trade_prevention)');
  });

  it('keeps earlier rejects, newest first', async () => {
    await signIn();
    backend.routes[NEW] = COLLAR;
    await sendOrder();
    backend.routes[NEW] = TICK;
    await sendOrder();
    expect(rows(REJECTS).map((r) => r[2])).toEqual(['invalid_tick', 'price_collar']);
  });
});

describe('/trade: the login', () => {
  const PANELS = [WORKING, FILLS, REJECTS];
  const FILL = [200, { sequence: 2, reports: [
    { ...accepted, order_id: 2 }, { kind: 'fill', order_id: 2, price: '100.05', quantity: 2, remaining: 1 }] }] as [number, unknown];
  const orderCalls = () => backend.calls.filter((c) => c.route.includes('/api/orders'));
  const isDisabled = (name: string) => (screen.getByRole('button', { name }) as HTMLButtonElement).disabled;
  const isClosed = (name: string) => screen.getByRole('button', { name }).getAttribute('aria-disabled') === 'true';

  it('nobody is logged in: the form for the token, no data, no order request, and Send order is closed', async () => {
    expect(screen.getByRole('region', { name: 'Sign in' })).toBeTruthy();
    for (const name of PANELS) expect(rows(name)).toEqual([['NO DATA · ENTER YOUR TOKEN']]);
    expect(isDisabled('Send order')).toBe(true);
    expect(signedIn()).toBe('');
    expect(screen.queryByRole('button', { name: 'Log out' })).toBeNull();
    expect(document.body.textContent).not.toContain('ACCOUNT');
    await wait(10000);
    expect(orderCalls()).toEqual([]);
    expect(backend.sent(ME)).toHaveLength(1);
  });

  it('the service has no tokens: says that it is closed, and asks for no token', async () => {
    backend.routes[ME] = [503, { error: 'auth_not_configured', message: 'no token is configured, so the service is closed' }];
    cleanup();
    await openTab();
    for (const name of PANELS) {
      expect(rows(name)).toEqual([['NO DATA · auth_not_configured · no token is configured, so the service is closed']]);
    }
    expect(screen.queryByLabelText('Token')).toBeNull();
    expect(isDisabled('Send order')).toBe(true);
  });

  it('shows the name and the account, and the orders of this account', async () => {
    setOrders(ORDER);
    const line = screen.getByRole('status', { name: 'Signed in' });
    await signIn();
    expect(signedIn()).toBe('SIGNED IN AS alice · ACCOUNT 7');
    expect(line.isConnected).toBe(true); // the line is there before its text, so the change is announced
    expect(screen.queryByRole('region', { name: 'Sign in' })).toBeNull();
    expect(rows(WORKING)[0][0]).toBe('4');
    expect(isDisabled('Send order')).toBe(false);
  });

  it('a person without an account reads why they cannot trade, and the page sends no order request', async () => {
    await signIn(CAROL);
    expect(signedIn()).toBe('SIGNED IN AS carol · NO ACCOUNT');
    expect(rows(WORKING)).toEqual([['NO DATA · YOUR TOKEN HAS NO ACCOUNT, SO YOU CANNOT TRADE']]);
    expect(isDisabled('Send order')).toBe(true);
    type('Price', '100.00');
    type('Quantity', '3');
    fireEvent.submit(field('Price').form!);
    await useSymbol('OTHER');
    await wait(10000);
    expect(orderCalls()).toEqual([]);
  });

  it('one login is good for /trade and /ops, and Log out on one of them ends both', async () => {
    await signIn();
    await visit('6');
    expect(signedIn()).toBe('SIGNED IN AS alice · ACCOUNT 7');
    await press('Log out');
    await visit('3');
    expect(screen.getByRole('region', { name: 'Sign in' })).toBeTruthy();
    await visit('6');
    await signIn(BOB);
    await visit('3');
    expect(signedIn()).toBe('SIGNED IN AS bob · ACCOUNT 8');
    expect(rows(WORKING)).toEqual([['NO WORKING ORDERS']]);
    expect(orderCalls().at(-1)!.headers.Authorization).toBe(`Bearer ${BOB}`);
  });

  it('a reload ends the login', async () => {
    await signIn();
    cleanup();
    await openTab();
    expect(screen.getByRole('region', { name: 'Sign in' })).toBeTruthy();
    expect(backend.calls.at(-1)!.headers.Authorization).toBeUndefined();
  });

  it('the token goes only into the header, and only to /ops-api and /api/orders. No order request names an account', async () => {
    const store = vi.spyOn(Storage.prototype, 'setItem');
    const spies = (['log', 'info', 'warn', 'error', 'debug'] as const).map((m) => vi.spyOn(console, m));
    const sockets: string[] = [];
    vi.stubGlobal('WebSocket', class {
      constructor(url: string) { sockets.push(url); }
      send(text: string) { sockets.push(text); }
      close() {}
    });
    cleanup();
    await openTab();
    setOrders(ORDER);
    await signIn();
    backend.routes[NEW] = ACCEPTED;
    backend.routes[CANCEL] = ACCEPTED;
    backend.routes['PATCH /api/orders/4'] = ACCEPTED;
    await sendOrder();
    await press('Amend order 4');
    await press('Send amend of order 4');
    await press('Cancel order 4');
    const commands = orderCalls().filter((c) => !c.route.startsWith('GET'));
    expect(commands.map((c) => c.route)).toEqual([NEW, 'PATCH /api/orders/4', CANCEL]);
    expect(commands.map((c) => Object.keys(JSON.parse(c.body ?? '{}')))).toEqual(
      [['symbol', 'client_id', 'side', 'type', 'tif', 'price', 'quantity'], ['symbol', 'price', 'quantity'], []]);
    for (const c of orderCalls()) expect(c.headers.Authorization).toBe(`Bearer ${ALICE}`);
    const sent = backend.calls.map(({ route, body }) => [route, body]);
    expect(JSON.stringify(sent)).not.toContain('account');
    for (const key of ['1', '2', '4', '5', '6', '7', '3']) await visit(key);
    const others = backend.calls.filter((c) => !/^[A-Z]+ \/(ops-api\/|api\/orders)/.test(c.route));
    expect(others.length).toBeGreaterThan(3);
    expect(sockets.length).toBeGreaterThan(0);
    expect(JSON.stringify([others, sockets, backend.calls.map(({ route, body }) => [route, body])])).not.toContain(ALICE);
    expect(store).not.toHaveBeenCalled();
    expect(document.cookie + window.location.href + JSON.stringify(window.history.state)).not.toContain(ALICE);
    expect(document.documentElement.outerHTML).not.toContain(ALICE);
    for (const spy of spies) expect(JSON.stringify(spy.mock.calls)).not.toContain(ALICE);
  });

  it('a 401 to the read ends the login, shows the reason, and the page reads no more', async () => {
    await signIn();
    backend.routes[ORDERS] = DENIED;
    await wait(2000);
    expect(screen.getByRole('alert').textContent).toBe('unauthorized · a valid bearer token is required');
    expect(screen.getByRole('region', { name: 'Sign in' })).toBeTruthy();
    const count = orderCalls().length;
    await wait(60000);
    expect(orderCalls()).toHaveLength(count);
  });

  it.each([
    ['Log out', undefined], ['a 401', DENIED],
  ])('%s empties the page: the next person sees nothing of the last one', async (_, refusal) => {
    const empty = { Symbol: 'DEMO', Side: 'buy', Type: 'limit', 'Time in force': 'gtc', Price: '', Quantity: '' };
    const values = () => Object.fromEntries(Object.keys(empty).map((name) => [name, field(name).value]));
    expect(values()).toEqual(empty);
    setOrders(ORDER);
    await signIn();
    await useSymbol('OTHER');
    backend.routes[NEW] = COLLAR;
    await sendOrder('20000.00', '1');
    backend.routes[NEW] = FILL;
    await sendOrder('100.10', '9');
    await press('Amend order 4');
    type('Symbol', 'TYPED');
    type('Side', 'sell');
    type('Time in force', 'ioc');
    type('Price', '101.25');
    type('Type', 'market');
    type('Client id', '55');
    expect(rows(FILLS)[0][0]).toBe('2');
    if (refusal) {
      backend.routes[ORDERS] = refusal;
      await wait(2000);
    } else await press('Log out');
    const nothing = (line: string) => {
      expect(values()).toEqual(empty);
      expect(field('Price').disabled).toBe(false);
      expect(field('Client id').value).not.toBe('55');
      expect(last().textContent).toBe(line);
      expect(screen.queryByLabelText('New price of order 4')).toBeNull();
      expect(screen.getByRole('main').textContent).not.toMatch(/20000|100\.10|price_collar|account 7|ACCOUNT 7|OTHER/);
    };
    nothing('NOBODY IS LOGGED IN'); // and not that no command was sent: the result of one can be unknown
    for (const name of PANELS) expect(rows(name)).toEqual([['NO DATA · ENTER YOUR TOKEN']]);
    type('Price', '7'); // typed while nobody is logged in
    setOrders({ ...ORDER, order_id: 8 });
    await signIn(BOB);
    nothing('NO COMMAND SENT');
    expect(rows(WORKING).map((r) => r[0])).toEqual(['8']);
    expect(rows(FILLS)[0]).toEqual(['NO FILLS']);
    expect(rows(REJECTS)).toEqual([['NONE']]);
    await press('Log out');
    setOrders(ORDER);
    await signIn(ALICE);
    expect(rows(WORKING)[0][0]).toBe('4');
    expect(screen.queryByLabelText('New price of order 4')).toBeNull();
    expect(rows(REJECTS).map((r) => r[2])).toEqual(['price_collar']); // her results are not lost
    expect(rows(FILLS)[0][0]).toBe('2');
  });

  it('a login that ended on /ops: /trade never draws anything of the last person, also not for a moment', async () => {
    setOrders({ ...ORDER, price: '123.45' });
    await signIn();
    backend.routes[NEW] = COLLAR;
    await sendOrder('20000.00');
    await visit('6');
    await press('Log out');
    await signIn(BOB);
    backend.routes[ORDERS] = NEVER;
    const drawn: string[] = [];
    // Each button measures itself each time that React has changed the page (form.tsx), so this sees every picture of it.
    vi.spyOn(HTMLElement.prototype, 'getBoundingClientRect').mockImplementation(() => {
      drawn.push(document.body.textContent!);
      return { top: 0 } as DOMRect;
    });
    await visit('3');
    expect(drawn.join()).toContain('SIGNED IN AS bob');
    expect(drawn.join()).not.toMatch(/123\.45|20000|price_collar/);
    expect(rows(WORKING)).toEqual([['NO DATA · LOADING']]);
  });

  it('ends while a command is on its way: SENDING without its text, closed buttons, and the answer waits for its person', async () => {
    setOrders(ORDER);
    await signIn();
    let answer = (_: [number, unknown]) => {};
    backend.routes[NEW] = new Promise((resolve) => { answer = resolve; });
    const id = field('Client id').value;
    await sendOrder();
    expect(last().textContent).toMatch(/^SENDING · NEW buy 3/);
    await visit('6');
    await press('Log out');
    await visit('3');
    expect(last().textContent).toBe('SENDING');
    await signIn(BOB);
    expect(last().textContent).toBe('SENDING');
    for (const name of ['Send order', 'New id', 'Use symbol', 'Log out']) expect(isClosed(name)).toBe(true);
    await sendOrder('99.00', '1');
    expect(backend.sent('POST')).toHaveLength(1);
    const next = field('Client id').value;
    expect(next).not.toBe(id);
    answer(UNCLEAR);
    await wait();
    expect(last().textContent).toBe('NO COMMAND SENT');
    expect(rows(REJECTS)).toEqual([['NONE']]);
    expect(field('Client id').value).toBe(next);
    expect(field('Price').value).toBe('99.00'); // what bob typed
    expect(isClosed('Send order')).toBe(false);
    expect(rows(WORKING)[0][0]).toBe('4');
    await press('Log out');
    await signIn(ALICE);
    expect(last().textContent).toMatch(/^NEW buy 3 .* RESULT NOT KNOWN/);
    expect(field('Client id').value).toBe(id);
  });

  it('the service is down: the orders are not current, the login stays, and the book stays live', async () => {
    let socket!: LiveSocket;
    class LiveSocket {
      onmessage?: (e: { data: string }) => void;
      constructor() { socket = this; }
      send() {}
      close() {}
    }
    vi.stubGlobal('WebSocket', LiveSocket);
    cleanup();
    await openTab();
    setOrders(ORDER);
    await signIn();
    backend.routes[ORDERS] = [502, ''];
    await wait(2000);
    expect(screen.getByText('ACCOUNT 7 · LAST KNOWN ORDERS, NOT CURRENT · NO CONNECTION TO THE SERVER, HTTP 502')).toBeTruthy();
    expect(rows(WORKING)[0][0]).toBe('4');
    expect(signedIn()).toBe('SIGNED IN AS alice · ACCOUNT 7');
    await visit('2');
    socket.onmessage!({ data: JSON.stringify({
      type: 'snapshot', symbol: 'DEMO', sequence: 6, bids: [], asks: [{ price: '100.05', quantity: 2 }], trades: [] }) });
    await wait(200);
    expect(screen.getByRole('status').textContent).toBe('FEED LIVE');
    expect(rows(/^Depth ladder/)).toEqual([['', '', '100.05', '2']]);
  });
});

describe('/trade: what a status of the service says about a command', () => {
  it.each([
    [404, 'unknown_order', 'REJECTED'], [409, 'owner_unknown', 'REJECTED'], [403, 'no_account', 'REJECTED'],
    [429, 'rate_limited', 'NOT TAKEN'], [503, 'core_unavailable', 'NOT TAKEN'], [503, 'busy', 'NOT TAKEN'],
    [504, 'result_unknown', 'RESULT NOT KNOWN'], [504, 'report_timeout', 'RESULT NOT KNOWN'], [502, 'x', 'RESULT NOT KNOWN'],
  ])('%s %s: %s', async (status, error, label) => {
    setOrders(ORDER);
    await signIn();
    backend.routes[CANCEL] = [status, { error, message: 'why' }];
    await press('Cancel order 4');
    expect(rows(REJECTS)[0]).toEqual(['CANCEL order 4', label, error, 'why', '']);
    expect(last().textContent).toContain(`${label} · ${error} · why`);
  });
});

describe('/trade: order entry', () => {
  it('sends the price as the text that was typed, and the quantity as an integer', async () => {
    await signIn();
    backend.routes[NEW] = ACCEPTED;
    const clientId = field('Client id').value;
    await sendOrder('100.100000000000000001', '5');
    expect(backend.sent('POST')).toHaveLength(1);
    expect(backend.sent('POST')[0].body).toBe(
      `{"symbol":"DEMO","client_id":${clientId},"side":"buy","type":"limit","tif":"gtc","price":"100.100000000000000001","quantity":5}`);
  });

  it('sends no price with a market order', async () => {
    await signIn();
    backend.routes[NEW] = ACCEPTED;
    type('Side', 'sell');
    type('Type', 'market');
    type('Time in force', 'ioc');
    expect(field('Price').disabled).toBe(true);
    type('Quantity', '1');
    await press('Send order');
    const body = JSON.parse(backend.sent('POST')[0].body!);
    expect(body).toMatchObject({ side: 'sell', type: 'market', tif: 'ioc', quantity: 1 });
    expect(body).not.toHaveProperty('price');
  });

  it('needs a login, a price and a whole number of lots before it sends', async () => {
    expect((screen.getByRole('button', { name: 'Send order' }) as HTMLButtonElement).disabled).toBe(true);
    await signIn();
    await sendOrder('', '3');
    await sendOrder('100.00', '1.5');
    await sendOrder('100.00', '');
    expect(backend.sent('POST')).toHaveLength(0);
  });

  it('takes a new client id after an answer, and sends one command at a time', async () => {
    await signIn();
    const first = field('Client id').value;
    let answer = (_: [number, unknown]) => {};
    backend.routes[NEW] = new Promise((resolve) => { answer = resolve; });
    await sendOrder();
    expect(last().textContent).toMatch(/^SENDING/);
    fireEvent.submit(field('Price').form!);
    await wait();
    expect(backend.sent('POST')).toHaveLength(1);
    answer(ACCEPTED);
    await wait();
    expect(last().textContent).toContain('accepted · ORDER 4 · SEQUENCE 4');
    expect(Number(field('Client id').value)).toBeGreaterThan(Number(first));
  });

  it('lists the fills as the core reports them', async () => {
    await signIn();
    expect(rows(FILLS)[0]).toEqual(['NO FILLS']);
    backend.routes[NEW] = [200, { sequence: 2, reports: [
      { ...accepted, order_id: 2 }, { kind: 'fill', account: 7, client_id: 1, order_id: 2, price: '100.05', quantity: 2, remaining: 1 }] }];
    await sendOrder('100.10', '3');
    expect(rows(FILLS)[0]).toEqual(['2', '2', '100.05', '2', '1']);
    expect(rows(FILLS).at(-1)![0]).toContain('A later order can fill a resting order. The core does not report that fill here yet');
  });
});

describe('/trade: working orders are what GET /orders says', () => {
  it('reads them after each command, and never adds an order by itself', async () => {
    await signIn();
    expect(rows(WORKING)).toEqual([['NO WORKING ORDERS']]);
    backend.routes[NEW] = ACCEPTED;
    await sendOrder(); // accepted, but the core lists no order: another order took it at once
    expect(rows(WORKING)).toEqual([['NO WORKING ORDERS']]);
    setOrders({ ...ORDER, remaining: 1 });
    await sendOrder();
    expect(rows(WORKING)[0].slice(0, 6)).toEqual(['4', '3', 'BUY', '100.00', '3', '1']);
  });

  it('reads them every 2 seconds, and stops when the page closes', async () => {
    await signIn();
    setOrders(ORDER);
    await wait(2000);
    expect(rows(WORKING)[0][0]).toBe('4');
    const count = backend.sent(ORDERS).length;
    fireEvent.keyDown(window, { key: '2' });
    await wait(20000);
    expect(backend.sent(ORDERS)).toHaveLength(count);
  });

  it('marks the last known orders as not current when a read fails', async () => {
    setOrders(ORDER);
    await signIn();
    expect(screen.queryByText(/NOT CURRENT/)).toBeNull();
    delete backend.routes[ORDERS];
    await wait(2000);
    expect(screen.getByText('ACCOUNT 7 · LAST KNOWN ORDERS, NOT CURRENT · NO ANSWER')).toBeTruthy();
    expect(panel(WORKING).querySelector('tbody tr')!.className).toBe('stale');
    setOrders();
    await wait(2000);
    expect(screen.queryByText(/NOT CURRENT/)).toBeNull();
    expect(rows(WORKING)).toEqual([['NO WORKING ORDERS']]);
  });

  it.each([[true, true], [false, false], [undefined, false]])('more: %s in the answer: says that the list is not complete: %s', async (more, says) => {
    const NOTE = 'THIS LIST IS NOT COMPLETE. IT HAS ONLY THE NEWEST 2 ORDERS OF THE ACCOUNT.';
    backend.routes[ORDERS] = [200, { orders: [ORDER, { ...ORDER, order_id: 5 }], more }];
    await signIn();
    expect(rows(WORKING).map((r) => r[0])).toEqual([...(says ? [NOTE] : []), '4', '5']);
    setOrders(ORDER); // the next answer has them all
    await wait(2000);
    expect(rows(WORKING).map((r) => r[0])).toEqual(['4']);
  });

  it('drops an answer that was asked for before a command', async () => {
    await signIn();
    let late = (_: [number, unknown]) => {};
    backend.routes[ORDERS] = new Promise((resolve) => { late = resolve; });
    await wait(2000); // this read hangs
    setOrders();
    backend.routes[CANCEL] = ACCEPTED;
    backend.routes[NEW] = ACCEPTED;
    await sendOrder();
    late([200, { orders: [ORDER] }]);
    await wait();
    expect(rows(WORKING)).toEqual([['NO WORKING ORDERS']]);
  });

  it('does not show orders as current while a command is on its way, also when an older read answers then', async () => {
    await signIn();
    let late = (_: [number, unknown]) => {};
    backend.routes[ORDERS] = new Promise((resolve) => { late = resolve; });
    await wait(2000); // this read hangs
    backend.routes[NEW] = NEVER;
    await sendOrder();
    late([200, { orders: [ORDER] }]);
    await wait();
    expect(rows(WORKING)).toEqual([['NO WORKING ORDERS']]);
    expect(screen.getByText(/NOT CURRENT · LOADING/)).toBeTruthy();
  });

  it('does not show orders as current when a read takes more than 3 seconds, or when the page opens again', async () => {
    setOrders(ORDER);
    await signIn();
    fireEvent.keyDown(window, { key: '2' });
    backend.routes[ORDERS] = NEVER;
    fireEvent.keyDown(window, { key: '3' });
    await wait();
    expect(screen.getByText(/ACCOUNT 7 · LAST KNOWN ORDERS, NOT CURRENT/)).toBeTruthy();
    setOrders(ORDER);
    await press('Use symbol');
    expect(screen.getByText(/ORDERS CURRENT/)).toBeTruthy();
    backend.routes[ORDERS] = NEVER;
    await wait(2000 + 3000);
    expect(screen.getByText(/NOT CURRENT · NO ANSWER/)).toBeTruthy();
  });

  it('forgets the orders of the person before', async () => {
    setOrders(ORDER);
    await signIn();
    await press('Log out');
    backend.routes[ORDERS] = NEVER;
    await signIn(BOB);
    expect(rows(WORKING)).toEqual([['NO DATA · LOADING']]);
  });
});

describe('/trade: cancel and amend', () => {
  beforeEach(async () => {
    setOrders(ORDER);
    await signIn();
  });

  it('cancels the order of the row', async () => {
    backend.routes[CANCEL] = [200, { sequence: 7, reports: [{ ...accepted, kind: 'cancelled', remaining: 0 }] }];
    setOrders();
    await press('Cancel order 4');
    expect(backend.sent('DELETE')).toHaveLength(1);
    expect(backend.sent('DELETE')[0].body).toBeUndefined();
    expect(last().textContent).toContain('cancelled · ORDER 4 · SEQUENCE 7');
    expect(rows(WORKING)).toEqual([['NO WORKING ORDERS']]);
  });

  it('amends the price, as text, and the total quantity', async () => {
    backend.routes['PATCH /api/orders/4'] = [200, { sequence: 6, reports: [{ ...accepted, kind: 'amended' }] }];
    await press('Amend order 4');
    expect(field('New price of order 4').value).toBe('100.00');
    expect(field('New total quantity of order 4').value).toBe('3');
    type('New price of order 4', '100.010');
    await press('Send amend of order 4');
    expect(backend.sent('PATCH')[0].body).toBe('{"symbol":"DEMO","price":"100.010","quantity":3}');
    expect(screen.queryByLabelText('New price of order 4')).toBeNull();
  });

  it('shows why a cancel was refused, word for word', async () => {
    backend.routes[CANCEL] = [422, { error: 'already_terminal', message: 'rejected by the core; see reports', sequence: 8, reports: [] }];
    await press('Cancel order 4');
    expect(rows(REJECTS)[0]).toEqual(['CANCEL order 4', 'REJECTED', 'already_terminal', 'rejected by the core; see reports', '8']);
  });
});

// The page moves after a command, so the second click of a double click can land on another button.
describe('/trade: one gesture sends at most one command, also when the core answers at once', () => {
  const at = { clientX: 100, clientY: 100 };
  const click = async (name: string, detail: number, place = at) => {
    fireEvent.click(screen.getByRole('button', { name }), { detail, ...place });
    await wait(120);
  };

  it.each([['a double click', 2], ['a double tap, which some browsers count as 1 and 1', 1]])('Send order: %s', async (_, second) => {
    await signIn();
    backend.routes[NEW] = ACCEPTED;
    type('Price', '100.00');
    type('Quantity', '3');
    await wait(500); // the page has just opened
    await click('Send order', 1);
    await click('Send order', second);
    expect(backend.sent('POST')).toHaveLength(1);
    await wait(500);
    await click('Send order', 1); // a new gesture
    expect(backend.sent('POST')).toHaveLength(2);
  });

  it('New id: a double tap counts as one, also when the button did not change', async () => {
    await wait(500);
    await click('New id', 1);
    const first = field('Client id').value;
    await click('New id', 1);
    expect(field('Client id').value).toBe(first);
    await wait(500);
    await click('New id', 1);
    expect(field('Client id').value).not.toBe(first);
  });

  it.each([5, 300, 700])('Cancel, answer after %s ms: a click soon after the page changed does not cancel the next order', async (delay) => {
    setOrders(ORDER, { ...ORDER, order_id: 5 });
    await signIn();
    await wait(500);
    backend.routes[CANCEL] = async () => {
      await new Promise((resolve) => { setTimeout(resolve, delay); });
      setOrders({ ...ORDER, order_id: 5 });
      return [200, { sequence: 7, reports: [{ ...accepted, kind: 'cancelled', remaining: 0 }] }];
    };
    fireEvent.click(screen.getByRole('button', { name: 'Cancel order 4' }), { detail: 1, ...at });
    await wait(delay); // now the page changes
    await wait(370);
    await click('Cancel order 5', 1);
    await click('Cancel order 5', 1, { clientX: 100, clientY: 160 }); // another place: the button refuses this too
    expect(backend.sent('DELETE')).toHaveLength(1);
    await click('Cancel order 5', 1);
    expect(backend.sent('DELETE')).toHaveLength(2);
  });

  it('a key works at once, also on a button that has just come', async () => {
    setOrders(ORDER);
    await signIn();
    await click('Cancel order 4', 0); // a key gives a click with detail 0
    expect(backend.sent('DELETE')).toHaveLength(1);
  });

  it('Cancel: a row that a read moves under the pointer refuses a click for a moment, a scroll changes nothing', async () => {
    let scrolled = 0;
    const place = vi.spyOn(HTMLElement.prototype, 'getBoundingClientRect').mockImplementation(function (this: HTMLElement) {
      return { top: (this.closest('tr')?.rowIndex ?? 0) * 22 - scrolled } as DOMRect;
    });
    vi.stubGlobal('scrollY', 0);
    setOrders(ORDER, { ...ORDER, order_id: 5 });
    await signIn();
    await wait(1700);
    setOrders({ ...ORDER, order_id: 5 }); // order 4 filled
    await wait(300);
    await click('Cancel order 5', 1);
    expect(backend.sent('DELETE')).toHaveLength(0);
    vi.stubGlobal('scrollY', scrolled = 100);
    await wait(1880); // the next read finds the row at the same place of the page
    await click('Cancel order 5', 1);
    expect(backend.sent('DELETE')).toHaveLength(1);
    place.mockRestore();
  });

  it('Enter held down: the key repeats, the order does not', () => {
    // fireEvent gives false if the page stopped the key, so the browser does not submit the form.
    expect(fireEvent.keyDown(field('Quantity'), { key: 'Enter' })).toBe(true);
    expect(fireEvent.keyDown(field('Quantity'), { key: 'Enter', repeat: true })).toBe(false);
    expect(fireEvent.keyDown(field('Quantity'), { key: '1', repeat: true })).toBe(true);
  });

  it('takes no other command while one is on its way', async () => {
    setOrders(ORDER);
    await signIn();
    backend.routes[NEW] = NEVER;
    await sendOrder();
    for (const name of ['Send order', 'New id', 'Use symbol', 'Log out', 'Amend order 4', 'Cancel order 4']) {
      expect(screen.getByRole('button', { name }).getAttribute('aria-disabled')).toBe('true');
      await press(name);
    }
    expect(backend.calls.filter((c) => !c.route.startsWith('GET'))).toHaveLength(1);
    expect(screen.queryByLabelText('New price of order 4')).toBeNull();
    expect(signedIn()).toBe('SIGNED IN AS alice · ACCOUNT 7');
  });
});

describe('/trade: a command that the core did not take can be sent again', () => {
  it.each([
    ['overload', OVERLOAD], ['rate_limited', LIMITED], ['too_many_open_orders', FULL],
    ['a_new_code', [503, { error: 'a_new_code', message: 'later' }] as [number, unknown]],
  ])('%s: the same command with the same client id', async (reason, reply) => {
    await signIn();
    backend.routes[NEW] = reply;
    const clientId = field('Client id').value;
    await sendOrder();
    expect(rows(REJECTS)[0].slice(1, 3)).toEqual(['NOT TAKEN', reason]);
    expect(field('Client id').value).toBe(clientId);
    backend.routes[NEW] = ACCEPTED;
    await press('Send again');
    const [first, second] = backend.sent('POST').map((c) => c.body);
    expect(second).toBe(first);
    expect(screen.queryByRole('button', { name: 'Send again' })).toBeNull();
  });
});

it('/trade shows the limit for each person in the words of the ops service, and offers Send again', async () => {
  const message = 'more than 10 order commands in one second; nothing was sent; send it again a second later';
  await signIn();
  backend.routes[NEW] = [429, { error: 'rate_limited', message }];
  await sendOrder();
  expect(rows(REJECTS)[0].slice(1, 4)).toEqual(['NOT TAKEN', 'rate_limited', message]);
  expect(last().textContent).toContain(`NOT TAKEN · rate_limited · ${message}`);
  expect(screen.getByRole('button', { name: 'Send again' }).getAttribute('aria-disabled')).not.toBe('true');
});

it('/trade offers no Send again for another 429', async () => {
  await signIn();
  backend.routes[NEW] = [429, { error: 'maintenance', message: 'later' }];
  await sendOrder();
  expect(rows(REJECTS)[0].slice(1, 3)).toEqual(['REJECTED', 'maintenance']);
  expect(screen.queryByRole('button', { name: 'Send again' })).toBeNull();
});

describe('/trade: Send again', () => {
  it('is only offered for the symbol of the command', async () => {
    await signIn();
    backend.routes[NEW] = OVERLOAD;
    await sendOrder();
    expect(last().textContent).toContain('The same command is safe to send again.');
    await useSymbol('OTHER');
    expect(screen.queryByRole('button', { name: 'Send again' })).toBeNull();
    expect(last().textContent).toContain('Nothing reached the core. It was for symbol DEMO.');
    expect(rows(REJECTS)[0][1]).toBe('NOT TAKEN');
    await useSymbol('DEMO');
    expect(screen.getByRole('button', { name: 'Send again' })).toBeTruthy();
  });

  it('never sends a command of another person', async () => {
    await signIn();
    backend.routes[NEW] = OVERLOAD;
    await sendOrder();
    await press('Log out');
    expect(screen.queryByRole('button', { name: 'Send again' })).toBeNull();
    await signIn(BOB);
    expect(screen.queryByRole('button', { name: 'Send again' })).toBeNull();
    expect(last().textContent).toBe('NO COMMAND SENT');
    await press('Log out');
    await signIn(ALICE); // it is still there for the person who sent it
    backend.routes[NEW] = ACCEPTED;
    await press('Send again');
    const [first, second] = backend.sent('POST');
    expect([second.body, second.headers]).toEqual([first.body, first.headers]);
  });
});

describe('/trade: a result that is not known', () => {
  it('stays in the list, however many commands follow', async () => {
    await signIn();
    backend.routes[NEW] = TIMEOUT;
    await sendOrder();
    await press('New id');
    backend.routes[NEW] = TICK;
    for (let i = 0; i < 101; i++) await press('Send order');
    const results = rows(REJECTS).map((r) => r[1]);
    expect(results).toHaveLength(101); // the newest 100, and the unknown one
    expect(results.at(-1)).toBe('RESULT NOT KNOWN');
  });

  it.each([
    ['504 report_timeout', TIMEOUT, 'report_timeout'],
    ['504 result_unknown', UNCLEAR, 'result_unknown'],
    ['500 internal_error', [500, { error: 'internal_error', message: 'internal error' }] as [number, unknown], 'internal_error'],
    ['502 from the proxy', [502, 'bad gateway'] as [number, unknown], 'NO CONNECTION TO THE SERVER, HTTP 502'],
    ['503 from the proxy', [503, 'unavailable'] as [number, unknown], 'NO CONNECTION TO THE SERVER, HTTP 503'],
    ['503 without an error code', [503, { message: 'x' }] as [number, unknown], 'UNREADABLE ANSWER, HTTP 503'],
    ['200 without reports', [200, '<!doctype html>'] as [number, unknown], 'UNREADABLE ANSWER, HTTP 200'],
    ['no answer', NEVER, 'NO ANSWER'],
  ])('%s: says so, offers no retry, keeps the client id and reads the orders', async (_, reply, reason) => {
    await signIn();
    backend.routes[NEW] = reply;
    const clientId = field('Client id').value;
    setOrders(ORDER);
    await sendOrder();
    await wait(10000);
    expect(last().textContent).toContain('RESULT NOT KNOWN');
    expect(last().className).toMatch(/warn/);
    expect(rows(REJECTS)[0].slice(1, 3)).toEqual(['RESULT NOT KNOWN', reason]);
    expect(screen.queryByRole('button', { name: 'Send again' })).toBeNull();
    expect(field('Client id').value).toBe(clientId); // so a second send cannot make a second order
    expect(rows(WORKING)[0][0]).toBe('4');
  });

  // A gateway that remembers the ids: docs/api.md, "Ids". The first reply is planned, the later ones follow the rule.
  const gateway = (...planned: [number, unknown][]) => {
    const orders: string[] = [];
    backend.routes[NEW] = (call) => {
      const { account } = me(call)[1] as { account: number };
      const id = `${account}/${JSON.parse(call.body!).client_id}`;
      const reply = planned.shift() ?? ACCEPTED;
      if (reply === OVERLOAD || reply === TICK) return reply;
      if (orders.includes(id)) return [400, { error: 'duplicate_client_order_id', message: 'rejected by the gateway; no sequence was used' }];
      orders.push(id);
      return reply;
    };
    return orders;
  };
  // What the page says after an unknown new order: the working orders alone do not show what happened to it.
  const FACTS = 'An order that traded at once is not in the working orders. '
    + 'If you still want the order, send it again with the same client id: the core never runs it two times.';
  const OTHER_ID = 'The form has another client id now, so Send order makes a new order.';

  it.each([
    ['504 report_timeout', TIMEOUT, 'The command is in the queue of the core, but its report did not arrive in time.'],
    ['504 result_unknown', UNCLEAR, 'The command may have reached the core.'],
    ['502 from the proxy', [502, ''] as [number, unknown], 'The command may have reached the core.'],
  ])('%s to a new order: the three facts, and not only the working orders', async (_, reply, state) => {
    await signIn();
    backend.routes[NEW] = reply;
    await sendOrder();
    expect(last().textContent!.endsWith(` · ${state} ${FACTS}`)).toBe(true);
    expect(last().textContent).not.toContain('Read the working orders');
  });

  it('a second send is refused as a duplicate, keeps the client id, and says that no second order was made', async () => {
    await signIn();
    const orders = gateway(TIMEOUT);
    await sendOrder();
    expect(last().textContent).toContain(FACTS);
    await press('Send order');
    await press('Send order');
    expect(orders).toEqual([`7/${field('Client id').value}`]);
    expect(last().textContent).toContain('REJECTED · duplicate_client_order_id · rejected by the gateway; no sequence was used · '
      + 'The core already knows this client id, so this command made no order. For one more order, press New id first.');
    expect(last().textContent).not.toContain('RESULT NOT KNOWN');
  });

  it('keeps the client id also when the next send is refused for its price', async () => {
    await signIn();
    const orders = gateway(TIMEOUT, TICK);
    await sendOrder();
    await sendOrder('100.001');
    expect(last().textContent).toMatch(/invalid_tick.*RESULT NOT KNOWN for client id/); // that answer says nothing about the first send
    await sendOrder();
    expect(orders).toHaveLength(1);
  });

  it('stays as a warning after a later order of the same person', async () => {
    await signIn();
    gateway(TIMEOUT);
    const id = field('Client id').value;
    await sendOrder();
    const warning = `RESULT NOT KNOWN for client id ${id} of this account. The command may have reached the core. ${FACTS}`;
    expect(last().textContent).not.toContain(warning); // the text of the newest command says it
    await press('New id');
    await press('Send order');
    expect(last().textContent).toContain('accepted');
    expect(last().querySelector('.warn')!.textContent).toContain(warning);
    expect(field('Client id').value).not.toBe(id); // New id was pressed on purpose
    await press('Use symbol');
    expect(field('Client id').value).toBe(id);
    backend.routes[NEW] = NEVER;
    await press('Send order');
    expect(last().textContent).toMatch(/^SENDING/);
    expect(last().textContent).toContain(warning);
  });

  it('comes back with its client id when the first person logs in again, and the next person sees nothing of it', async () => {
    await signIn();
    const orders = gateway(TIMEOUT);
    const id = field('Client id').value;
    await sendOrder();
    const text = last().textContent;
    await press('Log out');
    await signIn(BOB);
    expect(last().textContent).toBe('NO COMMAND SENT');
    expect(field('Client id').value).not.toBe(id);
    await sendOrder();
    expect(last().textContent).toMatch(/account 8.*accepted/);
    expect(last().textContent).not.toContain('RESULT NOT KNOWN');
    await press('Log out');
    await signIn(ALICE);
    expect(last().textContent).toBe(text);
    expect(rows(REJECTS).map((r) => r[1])).toEqual(['RESULT NOT KNOWN']);
    expect(field('Client id').value).toBe(id);
    await sendOrder(); // the same order again: the core knows its id
    expect(last().textContent).toContain('duplicate_client_order_id');
    expect(orders).toHaveLength(2);
    expect(orders[0]).toBe(`7/${id}`);
    expect(orders[1]).toMatch(/^8/);
  });

  it('is known when a later send shows that the core has the client id', async () => {
    await signIn();
    gateway(TIMEOUT);
    await sendOrder();
    await press('Send order'); // a duplicate
    await press('New id');
    await press('Send order');
    expect(last().textContent).toContain('accepted');
    expect(last().textContent).not.toContain('RESULT NOT KNOWN');
    const next = field('Client id').value;
    await press('Use symbol');
    expect(field('Client id').value).toBe(next);
  });

  it('is known when the core takes a later send with the same client id', async () => {
    await signIn();
    backend.routes[NEW] = [500, { error: 'internal_error', message: 'x' }];
    await sendOrder();
    let answer = (_: [number, unknown]) => {};
    backend.routes[NEW] = new Promise((resolve) => { answer = resolve; });
    await press('Send order');
    expect(last().textContent).toMatch(/^SENDING.*RESULT NOT KNOWN for client id/); // until the answer comes
    answer(ACCEPTED);
    await wait();
    expect(last().textContent).toContain('accepted');
    expect(last().textContent).not.toContain('RESULT NOT KNOWN');
  });

  it.each([
    ['Cancel order 4', CANCEL, async () => { await press('Cancel order 4'); }],
    ['Amend order 4', 'PATCH /api/orders/4', async () => {
      await press('Amend order 4');
      await press('Send amend of order 4');
    }],
  ])('%s: read the working orders first. Names the symbol of the command when the form has another one', async (_, route, send) => {
    setOrders(ORDER);
    await signIn();
    backend.routes[route] = UNCLEAR;
    await send();
    expect(last().textContent).toMatch(/The command may have reached the core\. Read the working orders before you do anything else\.$/);
    await useSymbol('OTHER');
    expect(last().textContent).toMatch(/It was for symbol DEMO\. Read the working orders before you do anything else\.$/);
  });

  it('puts the id that was sent back into the form: after New id and Send again, and after a change on the way', async () => {
    await signIn();
    const orders = gateway(OVERLOAD, TIMEOUT);
    await sendOrder();
    await press('New id');
    await press('Send again');
    await press('Send order');
    expect(orders).toHaveLength(1);
    await press('New id');
    let answer = (_: [number, unknown]) => {};
    backend.routes[NEW] = new Promise((resolve) => { answer = resolve; });
    const sent = field('Client id').value;
    await press('Send order');
    type('Client id', '55');
    answer(TIMEOUT);
    await wait();
    expect(field('Client id').value).toBe(sent);
    expect(last().textContent).not.toContain(OTHER_ID);
  });

  it('warns when the form has another client id', async () => {
    await signIn();
    gateway(TIMEOUT);
    await sendOrder();
    expect(last().textContent).not.toContain(OTHER_ID);
    await press('New id');
    expect(last().textContent).toContain(`${FACTS} ${OTHER_ID}`);
    type('Client id', String(JSON.parse(backend.sent('POST')[0].body!).client_id));
    expect(last().textContent).not.toContain(OTHER_ID);
  });

  it('has a button for a new client id, for an order that is new on purpose, also after a text that is no number', async () => {
    await signIn();
    backend.routes[NEW] = TIMEOUT;
    const clientId = field('Client id').value;
    await sendOrder();
    await press('New id');
    expect(Number(field('Client id').value)).toBeGreaterThan(Number(clientId));
    type('Client id', 'abc');
    await press('New id');
    expect(Number(field('Client id').value)).toBeGreaterThan(Number(clientId));
  });

  it('is still there after the user leaves the page, also when the answer comes in between', async () => {
    await signIn();
    let answer = (_: [number, unknown]) => {};
    backend.routes[NEW] = new Promise((resolve) => { answer = resolve; });
    await sendOrder();
    fireEvent.keyDown(window, { key: '2' });
    answer(TIMEOUT);
    await wait();
    setOrders(ORDER);
    fireEvent.keyDown(window, { key: '3' });
    await wait();
    expect(last().textContent).toContain('RESULT NOT KNOWN');
    expect(signedIn()).toBe('SIGNED IN AS alice · ACCOUNT 7');
    expect(rows(WORKING)[0][0]).toBe('4');
  });
});

// The results outlive the page, so one that cannot be drawn would close /trade until a reload of the tab.
describe('/trade: an answer that does not have the form of the contract', () => {
  const ODD = { a: 1 };

  it.each([
    ['a report', [200, { sequence: ODD, reports: [null, { kind: 'fill', order_id: ODD, price: ODD, quantity: ODD, remaining: ODD, reason: ODD }] }], 'NEW'],
    ['a refusal', [422, { error: 'price_collar', message: ODD, sequence: ODD, reports: [null] }], 'REJECTED'],
    ['only empty reports', [200, { sequence: 1, reports: [null] }], 'RESULT NOT KNOWN'],
  ] as [string, [number, unknown], string][])('%s: the page still works', async (_, reply, text) => {
    await signIn();
    backend.routes[NEW] = reply;
    await sendOrder();
    expect(last().textContent).toContain(text);
    expect(screen.queryByRole('alert')).toBeNull();
  });

  it('orders: shows each cell that it can, and says that a list it cannot read is not current', async () => {
    setOrders({ ...ORDER, price: ODD, side: undefined, remaining: null });
    await signIn();
    expect(rows(WORKING)[0].slice(0, 6)).toEqual(['4', '3', '', '{"a":1}', '3', '']);
    setOrders(null);
    await wait(2000);
    expect(screen.getByText(/NOT CURRENT · UNREADABLE ANSWER, HTTP 200/)).toBeTruthy();
  });
});
