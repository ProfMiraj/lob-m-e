import Panel from '../Panel';

// Colour is reserved for meaning (D8); the legend is the design system, not data.
const MEANING = [
  ['bid', 'Bid · buy · up'],
  ['ask', 'Ask · sell · down'],
  ['warn', 'Warning · degraded'],
  ['stale', 'No data · stale'],
  ['info', 'Focus · selection · current route'],
];

export default function Design() {
  return (
    <section>
      <h1>Design</h1>
      <div className="grid">
        <Panel title="Colour = meaning" cols={['Token', 'Meaning']}>
          {MEANING.map(([token, meaning]) => (
            <tr key={token}><td className={token}>{token}</td><td>{meaning}</td></tr>
          ))}
        </Panel>
        <Panel title="Architecture" cols={['Module', 'Owns']} pending="T24" />
        <Panel title="Decision log" cols={['Id', 'Decision', 'Date']} pending="T24" />
        <Panel title="Failure modes" cols={['Failure', 'Detection', 'Response']} pending="T24" />
      </div>
    </section>
  );
}
