import Panel from '../Panel';

export default function Trade() {
  return (
    <section>
      <h1>Trade</h1>
      <div className="grid">
        <Panel title="Order entry" cols={['Field', 'Value']} pending="T24 order-entry simulator" />
        <Panel title="Working orders" cols={['Order', 'Side', 'Price', 'Qty', 'Filled', 'State']} pending="T24" />
        <Panel title="Fills" cols={['Time', 'Order', 'Price', 'Qty']} pending="T24" />
        <Panel title="Rejects" cols={['Time', 'Order', 'Reason']} pending="T24" />
      </div>
    </section>
  );
}
