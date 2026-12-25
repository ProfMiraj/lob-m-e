import { afterEach, beforeEach, expect, it, vi } from 'vitest';
import { fakeBackend, type Call } from './fakes';

const ALICE = 'alice-token-0123456789-0123456789';
const BOB = 'bob-token-0123456789-0123456789';
const ME = 'GET /ops-api/me';
const LIST = 'GET /ops-api/proposals';
type Reply = [number, unknown];
const DENIED: Reply = [401, { error: 'unauthorized', message: 'a valid bearer token is required' }];
const CLOSED: Reply = [503, { error: 'auth_not_configured', message: 'no token is configured, so the service is closed' }];
const DENIED_TEXT = 'unauthorized · a valid bearer token is required';
const PEOPLE: Record<string, object> = {
  [`Bearer ${ALICE}`]: { actor: 'alice', account: 2 }, [`Bearer ${BOB}`]: { actor: 'bob', account: null },
};
const me = (call: Call): Reply => {
  const person = PEOPLE[call.headers.Authorization];
  return person ? [200, person] : DENIED;
};

let backend: ReturnType<typeof fakeBackend>;
let session: typeof import('./session').session;
const actor = () => session.getView().person?.actor;
const sentTokens = () => backend.calls.map((c) => c.headers.Authorization);
// The route answers only when the test says so.
const hold = (route: string) => {
  const answers: ((reply: Reply) => void)[] = [];
  backend.routes[route] = () => new Promise<Reply>((resolve) => { answers.push(resolve); });
  return answers;
};
const settle = () => new Promise((resolve) => { setTimeout(resolve); });

beforeEach(async () => {
  vi.resetModules(); // the login lives in a module, so each test needs a new one
  ({ session } = await import('./session'));
  backend = fakeBackend({ [ME]: me });
});
afterEach(() => { vi.unstubAllGlobals(); });

it('a login asks who has the token, and gives the name and the account', async () => {
  await session.logIn(ALICE);
  expect(backend.calls.map((c) => c.route)).toEqual([ME]);
  expect(sentTokens()).toEqual([`Bearer ${ALICE}`]);
  expect(session.getView()).toEqual({ person: { actor: 'alice', account: 2 }, closed: false, cause: '', reason: '' });
  expect(JSON.stringify(session.getView())).not.toContain(ALICE); // the pages never get the token
});

it('a person can have no account', async () => {
  await session.logIn(BOB);
  expect(session.getView().person).toEqual({ actor: 'bob', account: null });
});

it.each([
  ['401', DENIED, DENIED_TEXT, 'ENTER YOUR TOKEN'],
  ['500', [500, { error: 'internal_error', message: 'x' }], 'internal_error · x', 'internal_error · x'],
  ['502 from the proxy', [502, ''], 'NO CONNECTION TO THE SERVER, HTTP 502', 'NO CONNECTION TO THE SERVER, HTTP 502'],
  ['no answer', undefined, 'NO ANSWER', 'NO ANSWER'],
  ['200 without a name', [200, { account: 2 }], 'UNREADABLE ANSWER, HTTP 200', 'UNREADABLE ANSWER, HTTP 200'],
  ['200 without an account', [200, { actor: 'alice' }], 'UNREADABLE ANSWER, HTTP 200', 'UNREADABLE ANSWER, HTTP 200'],
] as [string, Reply | undefined, string, string][])('%s: keeps no token, and says why', async (_, reply, reason, cause) => {
  if (reply) backend.routes[ME] = reply;
  else delete backend.routes[ME];
  await session.logIn(ALICE);
  expect(session.getView()).toEqual({ person: undefined, closed: false, cause, reason });
  backend.routes[LIST] = [200, {}];
  await session.request('GET', '/ops-api/proposals');
  expect(sentTokens()).toEqual([`Bearer ${ALICE}`, undefined]);
});

it('sends a request with the token, the body and the time limit of the caller, until the log out', async () => {
  const seen: unknown[] = [];
  session.subscribe(() => seen.push(actor()));
  await session.logIn(ALICE);
  backend.routes['POST /ops-api/proposals'] = [201, { id: 'P1' }];
  expect(await session.request('POST', '/ops-api/proposals', { json: { title: 'T' } })).toEqual({ status: 201, body: { id: 'P1' } });
  expect(backend.calls.at(-1)).toMatchObject({ body: '{"title":"T"}', headers: { Authorization: `Bearer ${ALICE}` } });
  hold(LIST);
  expect(await session.request('GET', '/ops-api/proposals', { timeout: 5 })).toEqual({ status: 0, body: null });
  expect(actor()).toBe('alice'); // no answer is no refusal
  session.logOut();
  expect(session.getView()).toEqual({ person: undefined, closed: false, cause: 'ENTER YOUR TOKEN', reason: '' });
  expect(seen.at(-1)).toBeUndefined(); // the page was told
  await session.request('GET', '/ops-api/proposals', { timeout: 5 });
  expect(sentTokens().at(-1)).toBeUndefined();
});

it.each([
  ['401', DENIED, false, DENIED_TEXT, 'ENTER YOUR TOKEN'],
  ['503 auth_not_configured', CLOSED, true, 'auth_not_configured · no token is configured, so the service is closed',
    'auth_not_configured · no token is configured, so the service is closed'],
] as [string, Reply, boolean, string, string][])('%s to a request ends the login and says why', async (_, reply, closed, reason, cause) => {
  await session.logIn(ALICE);
  backend.routes[LIST] = reply;
  expect((await session.request('GET', '/ops-api/proposals')).status).toBe(reply[0]);
  expect(session.getView()).toEqual({ person: undefined, closed, cause, reason });
  await session.request('GET', '/ops-api/proposals');
  expect(sentTokens().at(-1)).toBeUndefined();
});

it.each([['401', DENIED], ['503 auth_not_configured', CLOSED]])('a late %s of an old token does not log out the next person', async (_, reply) => {
  await session.logIn(ALICE);
  const late = hold(LIST);
  const open = session.request('GET', '/ops-api/proposals');
  session.logOut();
  await session.logIn(BOB);
  const before = session.getView();
  late[0](reply);
  await open;
  expect(session.getView()).toBe(before);
  expect(before.person?.actor).toBe('bob');
});

it('a late answer to a login does not bring that person back', async () => {
  const late = hold(ME);
  session.logIn(ALICE);
  session.logIn(ALICE);
  backend.routes[ME] = me;
  await session.logIn(BOB);
  late[0]([200, { actor: 'alice', account: 2 }]);
  await settle();
  expect(actor()).toBe('bob');
  session.logOut();
  late[1]([200, { actor: 'alice', account: 2 }]);
  await settle();
  expect(actor()).toBeUndefined();
});

it('when a page opens and nobody is logged in, asks one time without a token if the service is open', async () => {
  const leave = session.subscribe(() => {});
  session.subscribe(() => {})();
  await settle();
  expect(backend.calls.map((c) => c.route)).toEqual([ME]);
  expect(sentTokens()).toEqual([undefined]);
  expect(session.getView()).toEqual({ person: undefined, closed: false, cause: 'ENTER YOUR TOKEN', reason: '' }); // nobody was refused
  leave();
  backend.routes[ME] = CLOSED;
  session.subscribe(() => {});
  await settle();
  expect(session.getView()).toMatchObject({ closed: true, reason: '' });
});

it('the login stays when the page changes, and the next page asks nothing', async () => {
  const leave = session.subscribe(() => {});
  await session.logIn(ALICE);
  leave();
  const calls = backend.calls.length;
  session.subscribe(() => {});
  await settle();
  expect(actor()).toBe('alice');
  expect(backend.calls).toHaveLength(calls);
});

it('a page that opens while a login is on its way does not stop the login', async () => {
  const leave = session.subscribe(() => {});
  await settle();
  const late = hold(ME);
  session.logIn(ALICE);
  leave();
  session.subscribe(() => {});
  late.forEach((answer) => answer([200, { actor: 'alice', account: 2 }]));
  await settle();
  expect(late).toHaveLength(1);
  expect(actor()).toBe('alice');
});

it('the question without a token, answered late, does not end a login', async () => {
  const late = hold(ME);
  session.subscribe(() => {});
  backend.routes[ME] = me;
  await session.logIn(ALICE);
  late[0](DENIED);
  await settle();
  expect(actor()).toBe('alice');
});
