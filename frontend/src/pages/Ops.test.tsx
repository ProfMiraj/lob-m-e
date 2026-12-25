import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { cleanup, fireEvent, render, screen, within } from '@testing-library/react';
import App from '../App';
import { NEVER, fakeBackend, panel, rows, wait, type Call } from '../fakes';

const TOKEN = 'alice-token-0123456789-0123456789';
const cancel = (order_id: number) => ({ name: 'cancel_order', args: { order_id, account: 7 } });
const PROPOSAL = {
  id: 'P2', proposer: 'bob', title: 'Order 4 is far from the market', summary: 'Cancel it.', action: cancel(4),
  evidence: {
    citations: ['docs/runbooks/crash-recovery.md:1-9'], low_confidence: true,
    events: [{ record: 4, sequence: 4, type: 'OrderAccepted', order_id: 4, account: 7, client_id: 3 }],
  },
  state: 'drafted', approver: null, editors: [], result: null, digest: 'aa11',
};
const NOTE = { ...PROPOSAL, id: 'P1', title: 'Feed was slow', action: null, digest: 'cc33' };
const LIST = 'GET /ops-api/proposals';
const AUDIT = 'GET /ops-api/audit?limit=50';
const DECIDE = 'POST /ops-api/proposals/P2/decision';
const EXECUTE = 'POST /ops-api/proposals/P2/execute';
const CLOSED: [number, unknown] = [503, { error: 'auth_not_configured', message: 'no token is configured, so the service is closed' }];
const DENIED: [number, unknown] = [401, { error: 'unauthorized', message: 'a valid bearer token is required' }];

let backend: ReturnType<typeof fakeBackend>;
let proposals: unknown[];
const consoleSpies = ['log', 'info', 'warn', 'error', 'debug'] as const;
const button = (name: string) => screen.getByRole('button', { name }) as HTMLButtonElement;
const press = async (name: string) => {
  fireEvent.click(button(name));
  await wait();
};
const type = (label: string, value: string) => fireEvent.change(screen.getByLabelText(label), { target: { value } });
const status = (name: string) => screen.getByRole('status', { name });
const alert = () => screen.queryByRole('alert')?.textContent;
const detail = () => Object.fromEntries(rows('Proposal P2'));
const signIn = async (token = TOKEN) => {
  type('Token', token);
  await press('Use token');
};

beforeEach(async () => {
  vi.useFakeTimers();
  consoleSpies.forEach((m) => vi.spyOn(console, m));
  proposals = [PROPOSAL, NOTE];
  const guarded = (reply: () => [number, unknown]) => (call: Call) =>
    (call.headers.Authorization === `Bearer ${TOKEN}` ? reply() : DENIED);
  backend = fakeBackend({
    [LIST]: guarded(() => [200, { actor: 'alice', proposals }]),
    [AUDIT]: guarded(() => [200, { records: [] }]),
  });
  window.history.pushState(null, '', '/ops');
  render(<App />);
  await wait();
});
afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

describe('/ops: the token', () => {
  it('asks for a token, then shows who the service says you are', async () => {
    expect(rows('Approval queue')).toEqual([['NO DATA · ENTER YOUR TOKEN']]);
    expect(alert()).toBeUndefined(); // no token was refused yet
    expect((screen.getByLabelText('Token') as HTMLInputElement).type).toBe('password');
    expect((screen.getByLabelText('Token') as HTMLInputElement).name).toBe(''); // a field with a name can go into a URL
    await signIn();
    expect(screen.getByText('SIGNED IN AS alice')).toBeTruthy();
    expect(screen.queryByLabelText('Token')).toBeNull();
    expect(rows('Approval queue')).toEqual([
      ['P2', 'drafted', '', 'Order 4 is far from the market', 'bob'], ['P1', 'drafted', '', 'Feed was slow', 'bob'],
    ]);
  });

  it('says who signed in, for a screen reader too', async () => {
    expect(status('Signed in').textContent).toBe(''); // the line is there before its text, so the change is announced
    await signIn();
    expect(status('Signed in').textContent).toBe('SIGNED IN AS alice');
  });

  it('is not sent, and not lost without a word, when it has a character that no header can carry', async () => {
    const calls = backend.calls.length;
    await signIn(`${TOKEN}…`);
    const field = screen.getByLabelText('Token') as HTMLInputElement;
    expect(field.validity.patternMismatch).toBe(true); // the browser shows the title of the field
    expect(field.title).toBe('Only letters, digits and . _ ~ + / = -');
    expect(backend.calls).toHaveLength(calls);
    await signIn(` ${TOKEN} `); // spaces from a copy do no harm
    expect(status('Signed in').textContent).toBe('SIGNED IN AS alice');
  });

  it('goes out in the Authorization header only: not in storage, a URL, a cookie, the page or a log line', async () => {
    const store = vi.spyOn(Storage.prototype, 'setItem');
    await signIn();
    backend.routes[DECIDE] = [409, { error: 'refused', message: 'no' }];
    await press('P2');
    await press('Reject');
    const withToken = backend.calls.filter((c) => c.headers.Authorization === `Bearer ${TOKEN}`);
    expect(withToken.length).toBeGreaterThan(3);
    expect(JSON.stringify(backend.calls.map(({ route, body }) => [route, body]))).not.toContain(TOKEN);
    expect(store).not.toHaveBeenCalled();
    expect(document.cookie).toBe('');
    expect(window.location.href + JSON.stringify(window.history.state)).not.toContain(TOKEN);
    expect(document.documentElement.outerHTML).not.toContain(TOKEN);
    for (const m of consoleSpies) expect(JSON.stringify(vi.mocked(console[m]).mock.calls)).not.toContain(TOKEN);
  });

  it('is forgotten on request and when the user leaves the page', async () => {
    await signIn();
    await press('P2');
    await press('Forget token');
    expect(rows('Approval queue')).toEqual([['NO DATA · ENTER YOUR TOKEN']]);
    expect(screen.queryByRole('region', { name: 'Proposal P2' })).toBeNull();
    await signIn();
    fireEvent.keyDown(window, { key: '2' });
    fireEvent.keyDown(window, { key: '6' });
    await wait();
    expect(screen.getByLabelText('Token')).toBeTruthy();
    expect(backend.calls.at(-1)!.headers.Authorization).toBeUndefined();
  });

  it('does not come back with an answer that arrives after Forget token', async () => {
    await signIn();
    const held: (() => void)[] = [];
    const list = backend.routes[LIST] as (call: Call) => [number, unknown];
    backend.routes[LIST] = (call) => (call.headers.Authorization
      ? new Promise((resolve) => { held.push(() => resolve(list(call))); }) : list(call));
    await press('Reload');
    await press('Forget token');
    held.forEach((answer) => answer());
    await wait();
    expect(held).toHaveLength(1);
    expect(rows('Approval queue')).toEqual([['NO DATA · ENTER YOUR TOKEN']]);
    expect(status('Signed in').textContent).toBe('');
  });

  it('shows a refused token in the words of the service, and does not keep it', async () => {
    await signIn('wrong');
    expect(alert()).toBe('unauthorized · a valid bearer token is required');
    expect((screen.getByLabelText('Token') as HTMLInputElement).value).toBe('');
    await press('Reload');
    expect(backend.calls.at(-1)!.headers.Authorization).toBeUndefined();
  });
});

describe('/ops: the evidence', () => {
  it('does not say that an order without events in the memory of the core has none', async () => {
    const looked = (order_id: number | null) => ({ ...PROPOSAL, evidence: { ...PROPOSAL.evidence, events: [], order_id } });
    proposals = [looked(4)];
    await signIn();
    await press('P2');
    expect(detail().Events).toBe("NONE IN THE CORE'S MEMORY (AT MOST THE NEWEST 100)");
    proposals = [looked(null)];
    await press('Reload');
    expect(detail().Events).toBe('NONE');
  });
});

describe('/ops: the service is closed or away', () => {
  const reload = async (reply?: [number, unknown]) => {
    if (reply) backend.routes[LIST] = reply;
    else delete backend.routes[LIST];
    await press('Reload');
  };

  it('503 auth_not_configured: says so and asks for no token, also after a token was accepted', async () => {
    await reload(CLOSED);
    const text = 'NO DATA · auth_not_configured · no token is configured, so the service is closed';
    expect(rows('Approval queue')).toEqual([[text]]);
    expect(screen.queryByLabelText('Token')).toBeNull();
    expect(screen.queryByRole('region', { name: 'New proposal' })).toBeNull();
    await reload(DENIED);
    expect(rows('Approval queue')).toEqual([['NO DATA · ENTER YOUR TOKEN']]);
    backend.routes[LIST] = [200, { actor: 'alice', proposals }];
    await signIn();
    expect(screen.getByText('SIGNED IN AS alice')).toBeTruthy();
    await reload(CLOSED);
    expect(screen.queryByText(/SIGNED IN/)).toBeNull();
    expect(rows('Approval queue')).toEqual([[text]]);
  });

  it('no answer: shows no old proposal as current', async () => {
    await signIn();
    await press('P2');
    await reload();
    expect(rows('Approval queue')).toEqual([['NO DATA · NO ANSWER']]);
    expect(screen.queryByRole('region', { name: 'Proposal P2' })).toBeNull();
  });
});

describe('/ops: a decision is for the action and the digest on the screen', () => {
  beforeEach(async () => {
    await signIn();
    await press('P2');
  });

  it('shows the action, its digest and the evidence, and approves only after they are read', async () => {
    expect(JSON.parse(detail().Action!)).toEqual(PROPOSAL.action);
    expect(detail()).toMatchObject({ State: 'drafted', Digest: 'aa11', 'Proposed by': 'bob', Summary: 'Cancel it.' });
    expect(detail().Documents).toBe('docs/runbooks/crash-recovery.md:1-9LOW CONFIDENCE: CHECK THEM BY HAND');
    expect(JSON.parse(detail().Events!)).toEqual(PROPOSAL.evidence.events[0]);
    expect(button('Approve').getAttribute('aria-disabled')).toBe('true');
    expect(button('Approve').disabled).toBe(false); // it can hold the focus
    await press('Approve');
    expect(backend.sent('POST')).toHaveLength(0);
    backend.routes[DECIDE] = () => {
      proposals = [{ ...PROPOSAL, state: 'approved', approver: 'alice' }, NOTE];
      return [200, proposals[0]];
    };
    fireEvent.click(screen.getByLabelText('I have read this action and its digest'));
    await press('Approve');
    expect(backend.sent(DECIDE).map((c) => c.body)).toEqual(['{"approve":true,"digest":"aa11"}']);
    expect(detail()).toMatchObject({ State: 'approved', 'Decided by': 'alice' });
    expect(status('Last step').textContent).toBe('P2 · approved');
    expect(screen.queryByRole('button', { name: 'Approve' })).toBeNull();
  });

  it('shows the words of the proposer next to the text of the service when they differ', async () => {
    proposals = [
      { ...PROPOSAL, summary: 'Cancel it. Evidence: 1 event(s).', given: { title: PROPOSAL.title, summary: 'Cancel it.' } }, NOTE,
    ];
    await press('Reload');
    expect(detail()).toMatchObject({
      Title: PROPOSAL.title, 'Summary, in the words of bob': 'Cancel it.', 'Summary, changed by the service': 'Cancel it. Evidence: 1 event(s).',
    });
    expect(detail()).not.toHaveProperty('Summary');
    proposals = [{ ...PROPOSAL, title: 'Rewritten', given: { title: 'Mine', summary: PROPOSAL.summary } }, NOTE];
    await press('Reload');
    expect(detail()).toMatchObject({ 'Title, in the words of bob': 'Mine', 'Title, changed by the service': 'Rewritten', Summary: 'Cancel it.' });
  });

  it.each([[4, 4, false], [4, 5, true], [null, 5, false]])('events of order %s, action on order %s: warns %s', async (events, order, warns) => {
    proposals = [{ ...PROPOSAL, action: cancel(order), evidence: { ...PROPOSAL.evidence, order_id: events } }, NOTE];
    await press('Reload');
    const warning = 'THESE EVENTS ARE OF ORDER 4. THE ACTION IS ON ORDER 5.';
    expect(detail().Events!.includes(warning)).toBe(warns);
  });

  it('one double click on Approve does not also execute', async () => {
    const click = async (name: string, detail: number) => {
      fireEvent.click(button(name), { detail, clientX: 100, clientY: 100 });
      await wait(120);
    };
    backend.routes[DECIDE] = () => {
      proposals = [{ ...PROPOSAL, state: 'approved', approver: 'alice' }, NOTE];
      return [200, proposals[0]];
    };
    fireEvent.click(screen.getByLabelText('I have read this action and its digest'));
    await wait(500); // the tick opens Approve
    await click('Approve', 1);
    await click('Execute action', 2); // it is in the place of Approve on a narrow screen
    await click('Execute action', 1);
    expect(backend.sent('POST').map((c) => c.route)).toEqual([DECIDE]);
  });

  it.each([100, 300, 700])('Approve, answer after %s ms: a second click soon after it does not execute, a later one does', async (delay) => {
    const place = { clientX: 1000 + delay, clientY: 100 }; // no other test clicked there
    const click = (name: string) => fireEvent.click(button(name), { detail: 1, ...place });
    backend.routes[DECIDE] = async () => {
      await new Promise((resolve) => { setTimeout(resolve, delay); });
      proposals = [{ ...PROPOSAL, state: 'approved', approver: 'alice' }, NOTE];
      return [200, proposals[0]];
    };
    fireEvent.click(screen.getByLabelText('I have read this action and its digest'));
    await wait(500);
    click('Approve');
    await wait(delay);
    await wait(); // the queue was read again: now the page changes
    await wait(450);
    click('Execute action');
    expect(backend.sent('POST').map((c) => c.route)).toEqual([DECIDE]);
    await wait(50);
    click('Execute action');
    expect(backend.sent('POST').map((c) => c.route)).toEqual([DECIDE, EXECUTE]);
  });

  it('takes no other step while a decision is on its way', async () => {
    fireEvent.click(screen.getByLabelText('I have read this action and its digest'));
    backend.routes[DECIDE] = NEVER;
    await press('Reject');
    for (const name of ['Approve', 'Reject', 'Propose', 'Reload', 'Forget token']) {
      expect(button(name).getAttribute('aria-disabled')).toBe('true');
      await press(name);
    }
    expect(backend.sent('POST')).toHaveLength(1);
    expect(screen.getByText('SIGNED IN AS alice')).toBeTruthy();
  });

  it('409 after a change: shows it, loads the new action and digest, and needs a new reading', async () => {
    fireEvent.click(screen.getByLabelText('I have read this action and its digest'));
    backend.routes[DECIDE] = () => {
      proposals = [{ ...PROPOSAL, action: cancel(5), digest: 'bb22', editors: ['carol'] }, NOTE];
      return [409, { error: 'refused', message: 'the proposal changed since it was read; read it again' }];
    };
    await press('Approve');
    expect(alert()).toBe('refused · the proposal changed since it was read; read it again');
    expect(JSON.parse(detail().Action!)).toEqual(cancel(5));
    expect(detail()).toMatchObject({ State: 'drafted', Digest: 'bb22', 'Edited by': 'carol' });
    expect(button('Approve').getAttribute('aria-disabled')).toBe('true');
    expect(button('Approve').disabled).toBe(false); // it can hold the focus
    fireEvent.click(screen.getByLabelText('I have read this action and its digest'));
    await press('Approve');
    expect(backend.sent(DECIDE).map((c) => JSON.parse(c.body!).digest)).toEqual(['aa11', 'bb22']);
  });

  it.each([
    ['500 internal_error', [500, { error: 'internal_error', message: 'the audit log cannot be written' }], true],
    ['503 from the proxy', [503, ''], true],
    ['503 busy', [503, { error: 'busy', message: 'try again' }], false],
    ['409 refused', [409, { error: 'refused', message: 'no' }], false],
  ] as [string, [number, unknown], boolean][])('%s: says if the step may have run', async (_, reply, unknown) => {
    backend.routes[DECIDE] = reply;
    await press('Reject');
    expect(alert()!.includes('RESULT NOT KNOWN')).toBe(unknown);
  });

  it('sends the digest on the screen when the proposal changed behind it', async () => {
    proposals = [{ ...PROPOSAL, action: cancel(5), digest: 'bb22' }, NOTE];
    await wait(60000);
    expect(detail().Digest).toBe('aa11'); // nothing replaces what the approver reads
    backend.routes[DECIDE] = [409, { error: 'refused', message: 'changed' }];
    await press('Reject');
    expect(backend.sent(DECIDE).map((c) => c.body)).toEqual(['{"approve":false,"digest":"aa11"}']);
  });

  it('says that a note has nothing to run', async () => {
    await press('P1');
    expect(Object.fromEntries(rows('Proposal P1')).Action).toBe('NONE: A NOTE, NOTHING TO RUN');
  });

  it('edits the action, or removes it', async () => {
    backend.routes['POST /ops-api/proposals/P2/edit'] = [200, PROPOSAL];
    await press('Edit action');
    expect((screen.getByLabelText('Order to cancel') as HTMLInputElement).value).toBe('4');
    type('Order to cancel', '5');
    await press('Save action');
    await press('Edit action');
    fireEvent.change(within(panel('Action of P2')).getByLabelText('Action'), { target: { value: 'none' } });
    await press('Save action');
    expect(backend.sent('POST').map((c) => c.body)).toEqual([JSON.stringify({ action: cancel(5) }), '{"action":null}']);
  });
});

describe('/ops: execution', () => {
  const execute = async (result: unknown, reply?: Promise<[number, unknown]>) => {
    proposals = [{ ...PROPOSAL, state: 'approved', approver: 'carol' }];
    await signIn();
    await press('P2');
    backend.routes[EXECUTE] = reply ?? (() => {
      proposals = [{ ...PROPOSAL, state: 'executed', approver: 'carol', result }];
      return [200, { proposal: proposals[0], result }];
    });
    await press('Execute action');
  };
  const resultRow = () => [...panel('Proposal P2').querySelectorAll('tbody tr')].find((r) => r.firstElementChild!.textContent === 'Result')!;

  it('sends no body, and shows what the core accepted', async () => {
    await execute({ status: 'accepted', sequence: 9 });
    expect(backend.sent(EXECUTE)).toHaveLength(1);
    expect(backend.sent(EXECUTE)[0].body).toBeUndefined();
    expect(rows('Approval queue')[0].slice(0, 3)).toEqual(['P2', 'executed', 'accepted']);
    expect(resultRow().className).toBe('');
    expect(status('Last step').textContent).toBe('P2 · executed · accepted');
    expect(status('Last step').className).toBe('');
    expect(screen.queryByRole('button', { name: 'Execute action' })).toBeNull();
  });

  it.each([
    ['rejected', { status: 'rejected', reason: 'already_terminal', message: 'rejected by the core; see reports' }],
    ['unknown', { status: 'unknown', reason: 'TimeoutError', message: 'The core gave no clear answer.' }],
  ])('never shows a result that is %s as a success', async (state, result) => {
    await execute(result);
    expect(rows('Approval queue')[0].slice(0, 3)).toEqual(['P2', 'executed', state]);
    expect(resultRow().className).toBe('warn');
    expect(resultRow().textContent).toContain(`${state} · ${result.reason} · ${result.message}`);
    expect(status('Last step').textContent).toBe(`P2 · executed · ${state} · ${result.reason} · ${result.message}`);
    expect(status('Last step').className).toBe('warn');
  });

  it('keeps the result on the screen when the next read fails, until the next step', async () => {
    proposals = [{ ...PROPOSAL, state: 'approved' }];
    await signIn();
    await press('P2');
    const list = backend.routes[LIST];
    const result = { status: 'unknown', reason: 'TimeoutError', message: 'The core gave no clear answer.' };
    backend.routes[EXECUTE] = () => {
      delete backend.routes[LIST];
      return [200, { proposal: { ...PROPOSAL, state: 'executed', result }, result }];
    };
    await press('Execute action');
    expect(rows('Approval queue')).toEqual([['NO DATA · NO ANSWER']]);
    const text = 'P2 · executed · unknown · TimeoutError · The core gave no clear answer.';
    expect(status('Last step').textContent).toBe(text);
    backend.routes[LIST] = list;
    await press('Reload');
    expect(status('Last step').textContent).toBe(text);
    backend.routes['POST /ops-api/proposals'] = NEVER;
    type('Title', 'T');
    type('Summary', 'S');
    await press('Propose');
    expect(status('Last step').textContent).toBe('STEP RUNNING. THIS CAN TAKE 60 SECONDS.');
  });

  it('says that the result is not known when no answer comes, and reads the proposal again', async () => {
    await execute(undefined, NEVER);
    expect(button('Execute action').getAttribute('aria-disabled')).toBe('true');
    expect(status('Last step').textContent).toBe('STEP RUNNING. THIS CAN TAKE 60 SECONDS.');
    await press('Execute action');
    expect(backend.sent(EXECUTE)).toHaveLength(1);
    await wait(60000);
    expect(alert()).toBe('NO ANSWER · RESULT NOT KNOWN. THE STEP MAY HAVE RUN: READ THE PROPOSAL AND THE AUDIT LOG BEFORE YOU REPEAT IT.');
    expect(status('Last step').textContent).toBe('');
    expect(detail().State).toBe('approved');
  });
});

describe('/ops: new proposals', () => {
  const draft = async () => {
    type('Title', 'T');
    type('Summary', 'S');
    await press('Propose');
    return JSON.parse(backend.sent('POST /ops-api/proposals')[0].body!);
  };

  it('sends only the fields that are filled in, and opens the new proposal', async () => {
    await signIn();
    const made = { ...NOTE, id: 'P3', title: 'T' };
    backend.routes['POST /ops-api/proposals'] = () => {
      proposals = [made, ...proposals];
      return [201, made];
    };
    expect(await draft()).toEqual({ title: 'T', summary: 'S' });
    expect(panel('Proposal P3')).toBeTruthy();
    expect((screen.getByLabelText('Title') as HTMLInputElement).value).toBe('');
  });

  it('waits for a slow model: an answer after 31 seconds is not an unknown result', async () => {
    await signIn();
    backend.routes['POST /ops-api/proposals'] = () => new Promise((resolve) => {
      setTimeout(() => {
        proposals = [{ ...NOTE, id: 'P3' }, ...proposals];
        resolve([201, proposals[0]]);
      }, 31000);
    });
    await draft();
    await wait(31000);
    expect(alert()).toBeUndefined();
    expect(status('Last step').textContent).toBe('P3 · drafted');
    expect(panel('Proposal P3')).toBeTruthy();
  });

  it('sends the query, the order and the action', async () => {
    await signIn();
    backend.routes['POST /ops-api/proposals'] = [201, PROPOSAL];
    type('Document query', 'ring full');
    type('Events of order', '4');
    type('Action', 'cancel_order');
    type('Order to cancel', '4');
    type('Account', '7');
    expect(await draft()).toEqual({ title: 'T', summary: 'S', query: 'ring full', order_id: 4, action: cancel(4) });
  });

  it('keeps the text when the service refuses it, and shows why', async () => {
    await signIn();
    backend.routes['POST /ops-api/proposals'] = [503, { error: 'core_unavailable', message: 'the events could not be read, so nothing was proposed' }];
    await draft();
    expect(alert()).toBe('core_unavailable · the events could not be read, so nothing was proposed');
    expect((screen.getByLabelText('Title') as HTMLInputElement).value).toBe('T');
  });
});

it('/ops: the audit log, newest first, with a line that cannot be read', async () => {
  backend.routes[AUDIT] = [200, { records: [
    { ts: 1798189200.5, kind: 'hitl', event: 'approved', actor: 'alice', proposal: 'P2', outcome: 'denied', error: 'the proposal changed' },
    { ts: 1798189100, actor: 'bob', tool: 'search_events', args: {}, outcome: 'ok' },
    { unreadable: '{"ts": 17' },
  ] }];
  await signIn();
  expect(rows('Audit log')).toEqual([
    ['2026-12-25T09:00:00.500Z', 'alice', 'approved', 'P2', 'denied', 'the proposal changed'],
    ['2026-12-25T08:58:20.000Z', 'bob', 'search_events', '', 'ok', ''],
    ['', '', '', '', '', 'UNREADABLE LINE: {"ts": 17'],
  ]);
});

describe('/ops: a record that does not have the form of the contract', () => {
  const ODD = { head: 'xxx', length: 20002 }; // what the service writes for a field that is too large
  const CELL = JSON.stringify(ODD);

  it('audit log: shows what it can of each record, and the queue stays open', async () => {
    backend.routes[AUDIT] = [200, { records: [
      { ts: 1798189200, actor: 'mcp-client', tool: ODD, args: {}, outcome: 'denied', error: ODD },
      { ts: 'yesterday', actor: ODD, event: true, proposal: ODD, outcome: ODD, result: { status: ODD } },
      { ts: 1e300, unreadable: ODD }, null, 7,
    ] }];
    await signIn();
    expect(rows('Audit log')).toEqual([
      ['2026-12-25T09:00:00.000Z', 'mcp-client', CELL, '', 'denied', CELL],
      ['yesterday', CELL, 'true', CELL, CELL, CELL],
      ['1e+300', '', '', '', '', `UNREADABLE LINE: ${CELL}`],
      ['', '', '', '', '', 'UNREADABLE RECORD: null'],
      ['', '', '', '', '', 'UNREADABLE RECORD: 7'],
    ]);
    expect(rows('Approval queue')).toHaveLength(2);
  });

  it('approval queue: a proposal that cannot be shown does not close the other ones', async () => {
    vi.mocked(console.error).mockImplementation(() => {});
    proposals = [
      { ...PROPOSAL, title: ODD, state: ODD, proposer: ODD, result: { status: ODD } }, null, { id: ODD },
      { ...NOTE, id: 'P9', evidence: null }, NOTE,
    ];
    await signIn();
    expect(rows('Approval queue')).toEqual([
      ['P2', CELL, CELL, CELL, CELL], ['UNREADABLE PROPOSAL: null'], [`UNREADABLE PROPOSAL: ${JSON.stringify({ id: ODD })}`],
      ['P9', 'drafted', '', 'Feed was slow', 'bob'], ['P1', 'drafted', '', 'Feed was slow', 'bob'],
    ]);
    await press('P9');
    expect(alert()).toContain('PROPOSAL P9 CANNOT SHOW AN ANSWER OF THE BACKEND');
    expect(screen.queryByRole('button', { name: 'Approve' })).toBeNull();
    await press('P1');
    expect(alert()).toBeUndefined();
    expect(button('Approve')).toBeTruthy();
  });
});
