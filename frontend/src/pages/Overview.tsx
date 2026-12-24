import Panel from '../Panel';

export default function Overview() {
  return (
    <section>
      <h1>Overview</h1>
      <div className="grid">
        <Panel title="System status" cols={['Component', 'State', 'Since']} pending="T23 GET /health" />
        <Panel title="Latency" cols={['Path', 'p50 µs', 'p99 µs', 'Samples']} pending="T23 GET /metrics" />
        <Panel title="Top of book" cols={['Symbol', 'Bid', 'Ask', 'Mid', 'Spread']} pending="T23 market data" />
        <Panel title="Recent trades" cols={['Time', 'Symbol', 'Side', 'Price', 'Qty']} pending="T23 GET /trades" />
      </div>
    </section>
  );
}
