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

// Locked decisions (design-doc/01 §3) as [id, decision, locked date] rows: the doc is the source.
export function decisions(docs: Doc[] = DOCS): string[][] {
  const text = docs.find((d) => d.id.startsWith('01-'))?.text ?? '';
  const section = text.split(/^## /m).find((s) => s.startsWith('3. Locked decisions')) ?? '';
  return section
    .split('\n')
    .filter((l) => /^\|\s*D\d+\s*\|/.test(l))
    .map((l) => cells(l).slice(0, 3));
}
