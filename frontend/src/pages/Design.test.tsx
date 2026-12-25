import { afterEach, describe, expect, it } from 'vitest';
import { cleanup, fireEvent, render, screen, within } from '@testing-library/react';
import Design from './Design';
import { DOCS, decisions, failureModes } from '../designDocs';

afterEach(cleanup);

describe('T24: /design renders the design docs', () => {
  it('lists every design-doc file and renders the selected one', () => {
    expect(DOCS.map((d) => d.id)).toEqual(
      expect.arrayContaining(['01-parts-and-inner-machinery', '02-architecture-and-wiring', '03-project-management']),
    );
    render(<Design />);
    for (const d of DOCS) {
      fireEvent.click(screen.getByRole('button', { name: d.id }));
      expect(screen.getByRole('button', { name: d.id }).getAttribute('aria-pressed')).toBe('true');
      const doc = screen.getByRole('region', { name: d.title });
      // the doc's first "## " section heading is rendered, one level under the panel title
      const first = d.text.match(/^## (.+)$/m)![1].replace(/[`*]/g, '');
      expect(within(doc).getByRole('heading', { level: 4, name: first })).toBeTruthy();
    }
  });

  it('keeps one page heading: doc headings start at h3', () => {
    render(<Design />);
    expect(screen.getAllByRole('heading', { level: 1 })).toHaveLength(1);
  });

  it('decision log comes from the locked-decisions table in design-doc/01', () => {
    const rows = decisions();
    expect(rows.length).toBeGreaterThanOrEqual(12);
    expect(rows[0][0]).toBe('D1');
    render(<Design />);
    const log = screen.getByRole('region', { name: 'Decision log' });
    expect(within(log).getAllByRole('row')).toHaveLength(rows.length + 1);
  });

  it('failure modes come from design-doc/01 section 9, word for word', () => {
    const modes = failureModes();
    expect(modes).toHaveLength(9);
    expect(modes[1]).toEqual(['Ring full', 'overload reject, metric and log line.']);
    expect(modes[4][0]).toBe('Python service down');
    const doc = DOCS.find((d) => d.id.startsWith('01-'))!.text;
    for (const [mode, response] of modes) expect(doc).toContain('- ' + mode + ': ' + response);
    render(<Design />);
    const panel = screen.getByRole('region', { name: 'Failure modes' });
    expect([...panel.querySelectorAll('tbody tr')].map((r) => [...r.children].map((c) => c.textContent))).toEqual(modes);
  });

  it('renders tables and code from markdown as elements, not HTML strings', () => {
    render(<Design />);
    fireEvent.click(screen.getByRole('button', { name: '02-architecture-and-wiring' }));
    const doc = document.querySelector('.doc')!;
    expect([...doc.querySelectorAll('pre')].some((p) => p.textContent!.includes('design-doc/'))).toBe(true);
    fireEvent.click(screen.getByRole('button', { name: '01-parts-and-inner-machinery' }));
    const d01 = document.querySelector('.doc')!;
    expect(d01.querySelector('table th')?.textContent).toBe('#');  // the locked-decisions table
    expect(d01.innerHTML).not.toContain('**');  // bold parsed, not left as markup
  });
});
