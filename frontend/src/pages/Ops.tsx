import Panel from '../Panel';

export default function Ops() {
  return (
    <section>
      <h1>Ops</h1>
      <div className="grid">
        <Panel title="Incidents" cols={['Opened', 'Summary', 'Severity', 'State']} pending="T32" />
        <Panel title="Approval queue" cols={['Action', 'Requested by', 'Evidence', 'Decision']} pending="T32 HITL" />
        <Panel title="Audit" cols={['Time', 'Actor', 'Action']} pending="T32" />
      </div>
    </section>
  );
}
