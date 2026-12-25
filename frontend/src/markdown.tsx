import type { ReactNode } from 'react';

// Minimal Markdown for the repo's own design docs (T24): headings, paragraphs, lists,
// tables, fenced code, inline code, bold and links. It builds React elements, never an
// HTML string. Headings start at h3, because the page owns h1 and panels own h2.

export const cells = (row: string) =>
  row.trim().replace(/^\||\|$/g, '').split('|').map((c) => c.trim());

const INLINE = /`([^`]+)`|\*\*([^*]+)\*\*|\[([^\]]+)\]\(([^)\s]+)\)/g;

function inline(text: string): ReactNode[] {
  const out: ReactNode[] = [];
  let last = 0;
  for (const m of text.matchAll(INLINE)) {
    if (m.index > last) out.push(text.slice(last, m.index));
    const k = out.length;
    if (m[1] !== undefined) out.push(<code key={k}>{m[1]}</code>);
    else if (m[2] !== undefined) out.push(<strong key={k}>{inline(m[2])}</strong>);
    else out.push(/^https?:\/\//.test(m[4]) ? <a key={k} href={m[4]}>{m[3]}</a> : m[3]);
    last = m.index + m[0].length;
  }
  if (last < text.length) out.push(text.slice(last));
  return out;
}

const FENCE = /^```/;
const HEADING = /^(#{1,6}) (.*)$/;
const ITEM = /^\s*(?:[-*]|\d+\.) (.*)$/;
const indent = (l: string) => l.length - l.trimStart().length;
const isRow = (l = '') => l.trim().startsWith('|');
const isRule = (l = '') => /^\s*\|[\s:|-]+\|\s*$/.test(l);
const startsBlock = (l: string, next?: string) =>
  FENCE.test(l) || HEADING.test(l) || ITEM.test(l) || (isRow(l) && isRule(next));

const dedent = (ls: string[]) => {
  const n = Math.min(...ls.map(indent));
  return ls.map((l) => l.slice(n)).join('\n');
};

export function Markdown({ text }: { text: string }) {
  const lines = text.split('\n');
  const blocks: ReactNode[] = [];
  let i = 0;
  while (i < lines.length) {
    const line = lines[i];
    const key = blocks.length;
    let m: RegExpMatchArray | null;
    if (FENCE.test(line)) {
      const body: string[] = [];
      for (i++; i < lines.length && !FENCE.test(lines[i]); i++) body.push(lines[i]);
      i++;
      blocks.push(<pre key={key}>{body.join('\n')}</pre>);
    } else if ((m = line.match(HEADING))) {
      const H = `h${Math.min(m[1].length + 2, 6)}` as 'h3';
      blocks.push(<H key={key}>{inline(m[2])}</H>);
      i++;
    } else if (isRow(line) && isRule(lines[i + 1])) {
      const head = cells(line);
      const rows: string[][] = [];
      for (i += 2; i < lines.length && isRow(lines[i]); i++) rows.push(cells(lines[i]));
      blocks.push(
        <table key={key}>
          <thead><tr>{head.map((c, j) => <th key={j} scope="col">{inline(c)}</th>)}</tr></thead>
          <tbody>{rows.map((r, j) => <tr key={j}>{r.map((c, n) => <td key={n}>{inline(c)}</td>)}</tr>)}</tbody>
        </table>,
      );
    } else if (ITEM.test(line)) {
      const ordered = /^\s*\d+\./.test(line);
      const base = indent(line);
      // Deeper-indented items, and the lines that follow them, nest under the item above.
      const items: { text: string; sub: string[] }[] = [];
      for (; i < lines.length && lines[i].trim(); i++) {
        const l = lines[i];
        const it = l.match(ITEM);
        const last = items[items.length - 1];
        if (it && indent(l) <= base) items.push({ text: it[1], sub: [] });
        else if (indent(l) > base && (it || last.sub.length)) last.sub.push(l);
        else if (startsBlock(l, lines[i + 1])) break;
        else last.text += ' ' + l.trim();
      }
      const L = ordered ? 'ol' : 'ul';
      blocks.push(
        <L key={key}>
          {items.map((t, j) => (
            <li key={j}>
              {inline(t.text)}
              {t.sub.length > 0 && <Markdown text={dedent(t.sub)} />}
            </li>
          ))}
        </L>,
      );
    } else if (!line.trim()) {
      i++;
    } else {
      const para: string[] = [];
      for (; i < lines.length && lines[i].trim() && !startsBlock(lines[i], lines[i + 1]); i++) para.push(lines[i]);
      blocks.push(<p key={key}>{inline(para.join(' '))}</p>);
    }
  }
  return <>{blocks}</>;
}
