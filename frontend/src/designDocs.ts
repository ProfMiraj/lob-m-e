import { cells } from './markdown';

// The design record shown on /design (T24), imported raw at build time from the repo's
// design-doc/. The Docker build gets that folder as the `design-doc` build context
// (frontend/Dockerfile), so the image never needs the rest of the repo.
const files = import.meta.glob('../../design-doc/*.md', {
  query: '?raw',
  import: 'default',
  eager: true,
}) as Record<string, string>;

export type Doc = { id: string; title: string; text: string };

export const DOCS: Doc[] = Object.entries(files)
  .sort(([a], [b]) => a.localeCompare(b))
  .map(([path, text]) => ({
    id: path.split('/').pop()!.replace(/\.md$/, ''),
    title: text.match(/^# (.+)$/m)?.[1] ?? path,
    text,
  }));

// The lines of one "## " section of design-doc/01: the doc is the source.
function section(title: string, docs: Doc[]): string[] {
  const text = docs.find((d) => d.id.startsWith('01-'))?.text ?? '';
  return (text.split(/^## /m).find((s) => s.startsWith(title)) ?? '').split('\n');
}

// Locked decisions (section 3) as [id, decision, locked date] rows.
export const decisions = (docs: Doc[] = DOCS): string[][] =>
  section('3. Locked decisions', docs)
    .filter((l) => /^\|\s*D\d+\s*\|/.test(l))
    .map((l) => cells(l).slice(0, 3));

// Failure modes (section 9), written there as "- mode: response", as [mode, response] rows.
export const failureModes = (docs: Doc[] = DOCS): string[][] =>
  section('9. Failure modes', docs).flatMap((l) => {
    const m = l.match(/^- (.+?): (.+)$/);
    return m ? [[m[1], m[2]]] : [];
  });
