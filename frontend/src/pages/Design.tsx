import { useState } from 'react';
import Panel from '../Panel';
import { DOCS, decisions, failureModes } from '../designDocs';
import { Markdown } from '../markdown';

// Colour is reserved for meaning (D8); the legend is the design system, not data.
const MEANING = [
  ['bid', 'Bid · buy · up'],
  ['ask', 'Ask · sell · down'],
  ['warn', 'Warning · degraded'],
  ['stale', 'No data · stale'],
  ['info', 'Focus · selection · current route'],
];

export default function Design() {
  const [docId, setDocId] = useState(DOCS[0]?.id);
  const doc = DOCS.find((d) => d.id === docId);
  return (
    <section>
      <h1>Design</h1>
      <div className="grid">
        <Panel title="Colour = meaning" cols={['Token', 'Meaning']}>
          {MEANING.map(([token, meaning]) => (
            <tr key={token}><td className={token}>{token}</td><td>{meaning}</td></tr>
          ))}
        </Panel>
        <Panel title="Design documents" cols={['Doc', 'Title']}>
          {DOCS.map((d) => (
            <tr key={d.id}>
              <td>
                <button type="button" aria-pressed={d.id === docId} onClick={() => setDocId(d.id)}>
                  {d.id}
                </button>
              </td>
              <td>{d.title}</td>
            </tr>
          ))}
        </Panel>
        <Panel title="Decision log" cols={['Id', 'Decision', 'Locked']}>
          {decisions().map(([id, decision, locked]) => (
            <tr key={id}><td>{id}</td><td>{decision}</td><td>{locked}</td></tr>
          ))}
        </Panel>
        <Panel title="Failure modes" wide cols={['Failure', 'Response']}>
          {failureModes().map(([mode, response]) => (
            <tr key={mode}><td>{mode}</td><td className="text">{response}</td></tr>
          ))}
        </Panel>
        {doc && (
          <section className="panel wide" aria-label={doc.title}>
            <h2>{doc.id}</h2>
            <article className="doc"><Markdown text={doc.text} /></article>
          </section>
        )}
      </div>
    </section>
  );
}
