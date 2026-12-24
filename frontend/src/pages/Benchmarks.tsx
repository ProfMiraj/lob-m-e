import Panel from '../Panel';

export default function Benchmarks() {
  return (
    <section>
      <h1>Benchmarks</h1>
      <div className="grid">
        <Panel title="Latency" cols={['Book', 'p50 µs', 'p99 µs', 'p99.9 µs']} pending="T24 GET /benchmarks" />
        <Panel title="Throughput" cols={['Book', 'Orders/s', 'Hardware']} pending="T24 GET /benchmarks" />
        <Panel title="Method" cols={['Item', 'Value']} pending="T24" />
      </div>
    </section>
  );
}
