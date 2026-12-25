import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { ALICE, DENIED, fakeBackend, me, panel, wait } from './fakes';

// A control that has the focus can leave the page after a step. The browser then gives the focus to the body: the
// keyboard starts again at the top of the page.
const ORDERS = 'GET /api/orders';
const order = (order_id: number) => ({ order_id, client_id: order_id, side: 'buy', price: '100.00', quantity: 3, remaining: 3 });
const accepted = { kind: 'accepted', order_id: 9, price: '100.00', quantity: 3, remaining: 3 };
const PROPOSAL = {
  id: 'P2', proposer: 'bob', title: 'T', summary: 'S', action: null, evidence: { citations: [], low_confidence: true, events: [] },
  state: 'drafted', approver: null, editors: [], result: null, digest: 'aa11',
};

let backend: ReturnType<typeof fakeBackend>;
const button = (name: string) => screen.getByRole('button', { name });
const type = (label: string, value: string) => fireEvent.change(screen.getByLabelText(label), { target: { value } });
const setOrders = (...ids: number[]) => { backend.routes[ORDERS] = [200, { orders: ids.map(order) }]; };
// As a key does it: the control has the focus when it is pressed.
const press = async (name: string) => {
  button(name).focus();
  fireEvent.click(button(name));
  await wait();
};
const digit = async (key: string) => {
  fireEvent.keyDown(document.activeElement!, { key });
  await wait();
};
const open = async (path: string) => {
  vi.resetModules();
  const { default: App } = await import('./App');
  vi.useFakeTimers();
  window.history.pushState(null, '', path);
  render(<App />);
  await wait();
};

beforeEach(() => { backend = fakeBackend({}); });
afterEach(() => {
  cleanup();
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

describe('/trade: the focus', () => {
  beforeEach(async () => {
    setOrders(1, 2);
    backend.routes['GET /ops-api/me'] = me;
    await open('/trade');
    type('Token', ALICE);
    await press('Use token');
  });

  it('goes to the page after a sign-in', () => {
    expect(document.activeElement).toBe(screen.getByRole('main'));
  });

  it('stays in the price when the login ends, so a digit opens no page', async () => {
    const price = screen.getByLabelText('Price') as HTMLInputElement;
    price.focus();
    type('Price', '10');
    backend.routes[ORDERS] = DENIED;
    await wait(2000);
    expect(screen.getByLabelText('Token')).toBeTruthy();
    expect(price.value).toBe('');
    expect(document.activeElement).toBe(price);
    await digit('2');
    expect(window.location.pathname).toBe('/trade');
  });

  it('stays on Send order', async () => {
    backend.routes['POST /api/orders'] = [200, { sequence: 4, reports: [accepted] }];
    type('Price', '100.00');
    type('Quantity', '3');
    await press('Send order');
    expect(document.activeElement).toBe(button('Send order'));
  });

  it('goes to the panel when the row of the cancelled order leaves', async () => {
    backend.routes['DELETE /api/orders/1?symbol=DEMO'] = () => {
      setOrders(2);
      return [200, { sequence: 5, reports: [{ ...accepted, kind: 'cancelled' }] }];
    };
    await press('Cancel order 1');
    expect(document.activeElement).toBe(panel('Working orders'));
    await digit('2'); // no field was lost, so the key opens a page as always
    expect(window.location.pathname).toBe('/book');
  });

  it('a price that is typed when its row leaves does not open another page', async () => {
    await press('Amend order 1');
    expect(document.activeElement).toBe(screen.getByLabelText('New price of order 1'));
    setOrders(2); // order 1 filled
    await wait(2000);
    expect(document.activeElement).toBe(panel('Working orders'));
    await digit('1');
    await digit('2');
    expect(window.location.pathname).toBe('/trade');
    button('Cancel order 2').focus(); // the user went on
    panel('Working orders').focus();
    await digit('2');
    expect(window.location.pathname).toBe('/book');
  });

  it('the digits open pages again 2 seconds after an amend was sent with Enter', async () => {
    backend.routes['PATCH /api/orders/1'] = [200, { sequence: 5, reports: [{ ...accepted, kind: 'amended' }] }];
    await press('Amend order 1');
    fireEvent.submit(document.getElementById('amend-1')!); // the focus is still in the field
    await wait();
    expect(document.activeElement).toBe(panel('Working orders'));
    await wait(1900);
    await digit('2');
    expect(window.location.pathname).toBe('/trade');
    await wait(100);
    await digit('2');
    expect(window.location.pathname).toBe('/book');
  });

  it('the digits open pages at once when the user leaves the panel', async () => {
    await press('Amend order 1');
    setOrders(2);
    await wait(2000);
    (document.activeElement as HTMLElement).blur(); // a click on an empty place
    await digit('2');
    expect(window.location.pathname).toBe('/book');
  });

  it('does not move while its control is still there, also after the user left it', async () => {
    screen.getByLabelText('Price').focus();
    (document.activeElement as HTMLElement).blur(); // a click on an empty place
    setOrders(2);
    await wait(2000); // the rows change
    expect(document.activeElement).toBe(document.body);
  });
});

it('/ops: the focus goes to the page after a sign-in, and stays at the proposal after a decision', async () => {
  let proposal: object = PROPOSAL;
  const list = () => [200, { actor: 'alice', proposals: [proposal] }] as [number, unknown];
  backend.routes['GET /ops-api/me'] = [401, { error: 'unauthorized', message: 'x' }];
  backend.routes['GET /ops-api/proposals'] = list;
  backend.routes['GET /ops-api/audit?limit=50'] = [200, { records: [] }];
  await open('/ops');
  backend.routes['GET /ops-api/me'] = [200, { actor: 'alice', account: null }];
  type('Token', 'alice-token');
  await press('Use token');
  expect(document.activeElement).toBe(screen.getByRole('main'));
  await press('P2');
  fireEvent.click(screen.getByLabelText('I have read this action and its digest'));
  backend.routes['POST /ops-api/proposals/P2/decision'] = () => {
    proposal = { ...PROPOSAL, state: 'approved' };
    return [200, proposal];
  };
  await press('Approve');
  expect(button('Execute action')).toBeTruthy();
  expect(document.activeElement).toBe(panel('Proposal P2')); // not on Execute: a second Enter must not run it
});
