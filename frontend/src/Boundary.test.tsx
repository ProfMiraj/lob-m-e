import { afterEach, beforeEach, expect, it, vi } from 'vitest';
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import App from './App';
import { fakeBackend, panel, wait } from './fakes';

// A run without its figures: the page needs them, so it cannot draw this answer.
const BAD = { report: { file: 'r.md', text: 'Words.' }, runs: [{ file: 'a.json', method: { mix: 'balanced' } }] };

let backend: ReturnType<typeof fakeBackend>;
beforeEach(() => {
  vi.useFakeTimers();
  vi.spyOn(console, 'error').mockImplementation(() => {}); // React reports each error that a boundary takes
  backend = fakeBackend({ 'GET /api/benchmarks': [200, BAD] });
  window.history.pushState(null, '', '/benchmarks');
});
afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

it('an answer that a page cannot draw does not blank the terminal: it says so, and there is a way back', async () => {
  render(<App />);
  await wait();
  expect(screen.getByRole('alert').textContent).toBe(
    'BENCHMARKS CANNOT SHOW AN ANSWER OF THE BACKEND. A COMMAND THAT YOU SENT CAN STILL HAVE RUN.');
  expect(screen.getAllByRole('link')).toHaveLength(7);
  fireEvent.click(screen.getByRole('button', { name: 'Open it again' }));
  await wait();
  expect(screen.getByRole('alert')).toBeTruthy(); // the answer is still bad
  backend.routes['GET /api/benchmarks'] = [404, { error: 'no_benchmarks', message: 'no summary file' }];
  fireEvent.click(screen.getByRole('button', { name: 'Open it again' }));
  await wait();
  expect(screen.queryByRole('alert')).toBeNull();
  expect(panel('Results').textContent).toContain('no_benchmarks');
});

it('the other pages work after a page failed', async () => {
  render(<App />);
  await wait();
  fireEvent.keyDown(window, { key: '7' });
  expect(screen.getByRole('heading', { level: 1 }).textContent).toBe('Design');
  expect(screen.queryByRole('alert')).toBeNull();
});
