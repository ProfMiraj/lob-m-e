import Panel from '../Panel';

export default function Book() {
  return (
    <section>
      <h1>Book</h1>
      <div className="grid">
        <Panel title="Depth ladder" wide cols={['Bid orders', 'Bid qty', 'Bid', 'Ask', 'Ask qty', 'Ask orders']}
          pending="T23 snapshot + diffs" />
        <Panel title="Queue at level" cols={['Priority', 'Order', 'Qty', 'Entered']} pending="T23 market data" />
        <Panel title="Trades" cols={['Time', 'Side', 'Price', 'Qty']} pending="T23 GET /trades" />
      </div>
    </section>
  );
}
