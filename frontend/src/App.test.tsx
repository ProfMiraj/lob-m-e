import { afterEach, beforeEach, describe, expect, it } from 'vitest';
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import App from './App';
import css from './styles.css?raw';

// [path, page heading, shortcut key] — D12 routes, keys per design doc 4.8.
const ROUTES = [
  ['/', 'Overview', '1'],
  ['/book', 'Book', '2'],
  ['/trade', 'Trade', '3'],
  ['/replay', 'Replay', '4'],
  ['/benchmarks', 'Benchmarks', '5'],
  ['/ops', 'Ops', '6'],
  ['/design', 'Design', '7'],
] as const;

const at = (path: string) => {
  window.history.pushState(null, '', path);
  return render(<App />);
};
const heading = () => screen.getByRole('heading', { level: 1 }).textContent;

beforeEach(() => window.history.pushState(null, '', '/'));
afterEach(cleanup);

describe('T22 clause 1: all seven routes render', () => {
  it.each(ROUTES)('%s renders the %s page and marks its nav link current', (path, name) => {
    at(path);
    expect(heading()).toBe(name);
    expect(screen.getByRole('link', { current: 'page' }).getAttribute('href')).toBe(path);
  });
});

describe('T22 clause 2: dense terminal, no consumer cards or hero', () => {
  it('stylesheet: no card/hero, no rounded or shadowed boxes, small base font, tabular numerals', () => {
    expect(css).not.toMatch(/\.(card|hero)\b|border-radius|box-shadow/);
    const body = css.match(/body\s*\{([^}]*)\}/)?.[1] ?? '';
    expect(body).toMatch(/font-variant-numeric:\s*tabular-nums/);
    expect(Number(body.match(/font(?:-size)?:\s*(\d+)px/)?.[1])).toBeLessThanOrEqual(13);
  });

  it('stylesheet: 4px between two panels, and 1px above and below the text of a table cell', () => {
    expect(css).toMatch(/^\.grid \{[^}]*\bgap: 4px;/m);
    expect(css).toMatch(/^\.panel th, \.panel td \{[^}]*\bpadding: 1px 6px;/m);
  });

  it('stylesheet: the border of a field has a contrast of 3:1 with both sides of it (WCAG 1.4.11)', () => {
    const colour = (name: string) => css.match(new RegExp(`--${name}: (#[0-9a-f]{6});`))![1];
    const luminance = (hex: string) => {
      const [r, g, b] = [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16) / 255)
        .map((c) => (c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4));
      return 0.2126 * r + 0.7152 * g + 0.0722 * b;
    };
    const border = luminance(colour(css.match(/\.panel input, \.panel select \{[^}]*border: 1px solid var\(--(\w+)\)/)![1]));
    for (const side of ['panel', 'bg']) expect((border + 0.05) / (luminance(colour(side)) + 0.05)).toBeGreaterThan(3);
  });

  it.each(ROUTES)('%s uses panels, no card/hero markup, and shows no sample numbers', (path) => {
    const { container } = at(path);
    expect(container.querySelectorAll('.panel').length).toBeGreaterThan(0);
    expect(container.querySelector('[class*=card], [class*=hero], img')).toBeNull();
    // Shell only: no prices or quantities until the backend feed (T23/T24) supplies them.
    // /design's record panels show the design record (doc ids, dates, budgets), not market
    // data, so only their cells are exempt; every other cell is still checked.
    const record = '.doc td, [aria-label="Design documents"] td, [aria-label="Decision log"] td, [aria-label="Failure modes"] td';
    for (const td of container.querySelectorAll('.panel td')) {
      if (td.matches(record)) continue;
      expect(td.textContent).not.toMatch(/\d+\.\d+|\b\d{2,}\b/);
    }
  });
});

describe('T22 clause 3: keyboard navigation to routes', () => {
  it('keys 1-7 open each route', () => {
    at('/');
    for (const [path, name, key] of ROUTES) {
      fireEvent.keyDown(window, { key });
      expect(window.location.pathname).toBe(path);
      expect(heading()).toBe(name);
    }
  });

  it('ignores a key pressed with a modifier or typed into a field', () => {
    at('/');
    fireEvent.keyDown(window, { key: '2', ctrlKey: true });
    const input = document.body.appendChild(document.createElement('input'));
    fireEvent.keyDown(input, { key: '2' });
    input.remove();
    expect(window.location.pathname).toBe('/');
    expect(heading()).toBe('Overview');
  });

  it('nav links announce their key and route in place', () => {
    at('/');
    for (const [path, name, key] of ROUTES) {
      const link = screen.getByRole('link', { name });
      expect(link.getAttribute('aria-keyshortcuts')).toBe(key);
      fireEvent.click(link);
      expect(window.location.pathname).toBe(path);
      expect(heading()).toBe(name);
    }
  });
});
