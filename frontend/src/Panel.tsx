import type { ReactNode } from 'react';

type Props = { title: string; cols: string[]; pending?: string; wide?: boolean; children?: ReactNode };

// Dense terminal panel: title rule + table. With no rows it shows an explicit
// NO DATA line naming the task that wires it, never sample values.
export default function Panel({ title, cols, pending, wide, children }: Props) {
  return (
    <section className={wide ? 'panel wide' : 'panel'} aria-label={title}>
      <h2>{title}</h2>
      <table>
        <thead>
          <tr>{cols.map((c) => <th key={c} scope="col">{c}</th>)}</tr>
        </thead>
        <tbody>
          {children ?? (
            <tr><td colSpan={cols.length} className="stale">NO DATA · {pending}</td></tr>
          )}
        </tbody>
      </table>
    </section>
  );
}
