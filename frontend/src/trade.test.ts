import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { ALICE, BOB, CAROL, DENIED, NEVER, fakeBackend, me } from './fakes';

// The store of /trade without the page: what the end of a login does to a read and to a command that are on their way.
type Reply = [number, unknown];
const NEW = 'POST /api/orders';
const ORDERS = 'GET /api/orders';
const order = (order_id: number) => ({ order_id, client_id: 3, side: 'buy', price: '100.00', quantity: 3, remaining: 3 });
const ACCEPTED: Reply = [200, { sequence: 4, reports: [{ kind: 'accepted', order_id: 4, quantity: 3, remaining: 3 }] }];
const TIMEOUT: Reply = [504, { error: 'result_unknown', message: 'the command may have run' }];
const OVERLOAD: Reply = [503, { error: 'overload', message: 'the ring is full' }];
const TICK: Reply = [400, { error: 'invalid_tick', message: 'x' }];

let backend: ReturnType<typeof fakeBackend>;
let session: typeof import('./session').session;
let desk: typeof import('./trade').desk;
const wait = (ms = 0) => vi.advanceTimersByTimeAsync(ms);
// The route answers only when the test says so: the oldest call first.
const hold = (route: string) => {
  const open: ((reply: Reply) => void)[] = [];
  backend.routes[route] = () => new Promise<Reply>((resolve) => { open.push(resolve); });
  return async (reply: Reply) => {
    open.shift()!(reply);
    await wait();
  };
};
const logIn = async (token: string) => {
  session.logOut();
  await session.logIn(token);
  await wait();
};
const send = (clientId = desk.getView().clientId) => {
  desk.send({ text: `NEW ${clientId}`, method: 'POST', path: '/api/orders', clientId, json: {} });
  return clientId;
};
const results = () => desk.getView().results.map((r) => [r.account, r.symbol, r.outcome, r.command.clientId]);

beforeEach(async () => {
  vi.resetModules(); // both stores live in modules, so each test needs new ones
  ({ session } = await import('./session'));
  ({ desk } = await import('./trade'));
  vi.useFakeTimers();
  backend = fakeBackend({ 'GET /ops-api/me': me, [ORDERS]: [200, { orders: [order(4)] }] });
});
afterEach(() => {
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

describe('the read every 2 seconds', () => {
  it('starts with a login and has its token', async () => {
    desk.subscribe(() => {});
    await wait(5000);
    expect(backend.sent(ORDERS)).toHaveLength(0);
    await logIn(ALICE);
    await wait(4000);
    expect(backend.sent(ORDERS).map((c) => c.headers.Authorization)).toEqual(Array(3).fill(`Bearer ${ALICE}`));
    expect(desk.getView()).toMatchObject({ orders: [order(4)], current: true });
  });

  it.each([
    ['a 401 to the read', async () => { backend.routes[ORDERS] = DENIED; }],
    ['a 503 auth_not_configured to the read', async () => { backend.routes[ORDERS] = [503, { error: 'auth_not_configured', message: 'x' }]; }],
    ['a log out', async () => { session.logOut(); }],
    ['a log out while a read is on its way', async () => {
      const answer = hold(ORDERS);
      await wait(2000);
      session.logOut();
      await answer([200, { orders: [order(5)] }]);
    }],
  ])('%s stops it, takes the orders away, and the next login starts it again', async (_, end) => {
    desk.subscribe(() => {});
    await logIn(ALICE);
    await end();
    await wait(2000);
    expect(session.getView().person).toBeUndefined();
    expect(desk.getView().orders).toBeUndefined();
    const count = backend.sent(ORDERS).length;
    await wait(60000);
    expect(backend.sent(ORDERS)).toHaveLength(count);
    backend.routes[ORDERS] = [200, { orders: [] }];
    await logIn(BOB);
    await wait(2000);
    expect(backend.sent(ORDERS)).toHaveLength(count + 2);
    expect(desk.getView()).toMatchObject({ orders: [], current: true });
  });

  it('the orders of the last person never come to the next one', async () => {
    desk.subscribe(() => {});
    await logIn(ALICE);
    const answer = hold(ORDERS);
    await wait(2000); // the read of alice hangs
    await logIn(BOB);
    await answer([200, { orders: [order(4)] }]);
    expect([desk.getView().orders, desk.getView().current]).toEqual([undefined, false]);
    await answer([200, { orders: [order(8)] }]);
    expect(desk.getView()).toMatchObject({ orders: [order(8)], current: true });
  });
});

it.each([['nobody is logged in', undefined], ['the person has no account', CAROL]])('sends nothing when %s', async (_, token) => {
  desk.subscribe(() => {});
  if (token) await logIn(token);
  backend.routes[NEW] = ACCEPTED;
  send();
  desk.use('OTHER');
  await wait(10000);
  expect(backend.calls.filter((c) => c.route.includes('/api/orders'))).toEqual([]);
  expect([desk.getView().pending, desk.getView().results]).toEqual([undefined, []]);
});

it('each login, and each end of one, gives a new symbol and a new client id', async () => {
  const ids = [desk.getView().clientId];
  for (const token of [ALICE, BOB, ALICE]) {
    await logIn(token);
    ids.push(desk.getView().clientId);
    expect(desk.getView().symbol).toBe('DEMO');
    desk.use('OTHER');
    desk.setClientId('55');
  }
  session.logOut();
  ids.push(desk.getView().clientId);
  expect(new Set(ids).size).toBe(5);
  expect(ids).not.toContain('55');
  expect(desk.getView()).toBe(desk.getView()); // the same object until something changes
});

describe('a command that is on its way when the login ends', () => {
  it.each([
    ['accepted', ACCEPTED, 'done'], ['a 504', TIMEOUT, 'unknown'], ['overload', OVERLOAD, 'retry'], ['a refusal', TICK, 'rejected'],
  ])('%s: the answer goes to the person who sent it, and changes nothing for the next one', async (_, reply, outcome) => {
    desk.subscribe(() => {});
    await logIn(ALICE);
    desk.use('OTHER');
    const answer = hold(NEW);
    const id = send();
    await logIn(BOB);
    expect(desk.getView().pending).toMatchObject({ account: 7 });
    desk.setClientId('55'); // bob types
    await answer(reply);
    expect(results()).toEqual([[7, 'OTHER', outcome, id]]);
    expect(desk.getView()).toMatchObject({ clientId: '55', symbol: 'DEMO', pending: undefined, current: true });
  });

  it('a 401 to the command itself goes to the person who sent it too', async () => {
    await logIn(ALICE);
    backend.routes[NEW] = DENIED;
    const id = send();
    await wait();
    expect(session.getView().person).toBeUndefined();
    expect(results()).toEqual([[7, 'DEMO', 'rejected', id]]);
    expect(desk.getView().clientId).not.toBe(id);
  });

  it('the next person sends nothing until the answer comes', async () => {
    await logIn(ALICE);
    const answer = hold(NEW);
    send();
    await logIn(BOB);
    send();
    await wait();
    expect(backend.sent('POST')).toHaveLength(1);
    await answer(ACCEPTED);
    send();
    expect(backend.sent('POST').map((c) => c.headers.Authorization)).toEqual([`Bearer ${ALICE}`, `Bearer ${BOB}`]);
  });
});

describe('the first person logs in again', () => {
  it('the client id of an order that is not known comes back, and only to this person', async () => {
    await logIn(ALICE);
    backend.routes[NEW] = TIMEOUT;
    const id = send();
    await wait();
    await logIn(BOB);
    expect(desk.getView().clientId).not.toBe(id);
    await logIn(ALICE);
    expect(desk.getView().clientId).toBe(id);
  });

  it.each([
    ['a 504 puts its id into the form', TIMEOUT, true],
    ['an accepted order leaves the new form as it is', ACCEPTED, false],
    ['a refusal leaves the new form as it is', TICK, false],
  ])('before the answer comes: %s', async (_, reply, back) => {
    await logIn(ALICE);
    const answer = hold(NEW);
    const id = send();
    await logIn(ALICE);
    const next = desk.getView().clientId;
    expect(next).not.toBe(id);
    await answer(reply);
    expect(desk.getView().clientId).toBe(back ? id : next);
  });

  it('a late answer to another order does not take the id of the unknown order out of the form', async () => {
    await logIn(ALICE);
    backend.routes[NEW] = TIMEOUT;
    const unknown = send();
    await wait();
    desk.newClientId();
    const answer = hold(NEW);
    send();
    await logIn(ALICE);
    await answer(ACCEPTED);
    expect(desk.getView().clientId).toBe(unknown);
  });
});

it('a page that is closed reads nothing, and the answer to its command is not lost', async () => {
  const leave = desk.subscribe(() => {});
  await logIn(ALICE);
  backend.routes[NEW] = NEVER;
  send();
  leave();
  const count = backend.sent(ORDERS).length;
  await wait(10000); // the time limit of the command
  expect(results().map((r) => r[2])).toEqual(['unknown']);
  await logIn(BOB);
  await wait(10000);
  expect(backend.sent(ORDERS)).toHaveLength(count);
});
