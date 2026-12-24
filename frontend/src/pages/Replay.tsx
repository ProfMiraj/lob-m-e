import Panel from '../Panel';

export default function Replay() {
  return (
    <section>
      <h1>Replay</h1>
      <div className="grid">
        <Panel title="Runs" cols={['Run', 'Events', 'Started', 'Status']} pending="T24 POST /replay" />
        <Panel title="Hash comparison" cols={['Run', 'Live hash', 'Replay hash', 'Match']} pending="T24" />
      </div>
    </section>
  );
}
