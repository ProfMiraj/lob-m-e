import { afterEach, beforeEach, expect, it, vi } from 'vitest';
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { fakeBackend, panel, wait, type Call } from './fakes';

const TOKEN = 'alice-token-0123456789-0123456789';
const ME = 'GET /ops-api/me';
const DENIED: [number, unknown] = [401, { error: 'unauthorized', message: 'a valid bearer token is required' }];
let backend: ReturnType<typeof fakeBackend>;
const field = () => screen.getByLabelText('Token') as HTMLInputElement;
const alert = () => screen.queryByRole('alert')?.textContent;
const signIn = async (token = TOKEN) => {
  fireEvent.change(field(), { target: { value: token } });
  fireEvent.click(screen.getByRole('button', { name: 'Use token' }));
  const left = field().value; // before any answer
  await wait();
  return left;
};

beforeEach(async () => {
  vi.resetModules(); // the login lives in a module, so each test needs a new one
  const { default: SignIn } = await import('./SignIn');
  vi.useFakeTimers();
  backend = fakeBackend({
    [ME]: (call: Call) => (call.headers.Authorization === `Bearer ${TOKEN}` ? [200, { actor: 'alice', account: 2 }] : DENIED),
  });
  render(<SignIn />);
  await wait();
});
afterEach(() => {
  cleanup();
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

it('asks for a token, in a field that never goes into a URL, and says how long the token stays', () => {
  expect(alert()).toBeUndefined(); // no token was refused yet
  expect(field().type).toBe('password');
  expect(field().name).toBe('');
  expect(panel('Sign in').textContent).toContain('The token stays in the memory of this tab. It is gone after Log out, after the service refuses it, and after a reload.');
});

it('leaves when somebody is logged in', async () => {
  expect(await signIn()).toBe('');
  expect(screen.queryByRole('region', { name: 'Sign in' })).toBeNull();
});

it('does not send a token with a character that no header can carry, and takes one with spaces around it', async () => {
  const calls = backend.calls.length;
  expect(await signIn(`${TOKEN}…`)).toBe(`${TOKEN}…`); // not lost without a word
  expect(field().validity.patternMismatch).toBe(true); // the browser shows the title of the field
  expect(field().title).toBe('Only letters, digits and . _ ~ + / = -');
  expect(backend.calls).toHaveLength(calls);
  await signIn(` ${TOKEN} `);
  expect(backend.calls.at(-1)!.headers.Authorization).toBe(`Bearer ${TOKEN}`);
});

it.each([
  ['401', DENIED, 'unauthorized · a valid bearer token is required'],
  ['500', [500, { error: 'internal_error', message: 'x' }], 'internal_error · x'],
  ['502 from the proxy', [502, ''], 'NO CONNECTION TO THE SERVER, HTTP 502'],
  ['no answer', undefined, 'NO ANSWER'],
] as [string, [number, unknown] | undefined, string][])('%s: the form stays with an empty field and the reason, until the next try', async (_, reply, reason) => {
  const reachable = backend.routes[ME];
  if (reply) backend.routes[ME] = reply;
  else delete backend.routes[ME];
  expect(await signIn()).toBe('');
  expect(field().value).toBe('');
  expect(alert()).toBe(reason);
  backend.routes[ME] = () => new Promise(() => {});
  await signIn();
  expect(alert()).toBeUndefined();
  await wait(10000);
  backend.routes[ME] = reachable;
  await signIn();
  expect(screen.queryByRole('region', { name: 'Sign in' })).toBeNull();
});

it('503 auth_not_configured: asks for no token', async () => {
  backend.routes[ME] = [503, { error: 'auth_not_configured', message: 'no token is configured, so the service is closed' }];
  await signIn();
  expect(screen.queryByLabelText('Token')).toBeNull();
});
