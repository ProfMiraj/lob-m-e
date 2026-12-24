import { useEffect, useState } from 'react';
import Overview from './pages/Overview';
import Book from './pages/Book';
import Trade from './pages/Trade';
import Replay from './pages/Replay';
import Benchmarks from './pages/Benchmarks';
import Ops from './pages/Ops';
import Design from './pages/Design';
// Scaffold router (no router dependency yet, T22): pathname switch only.
// Finance-terminal rule D8: dense, dark, tabular numerals, colour-as-meaning.
export default function App() {
  const [path, setPath] = useState(window.location.pathname);
  useEffect(() => {
    const onPop = () => setPath(window.location.pathname);
    window.addEventListener('popstate', onPop);
    return () => window.removeEventListener('popstate', onPop);
  }, []);
  const page = (() => { switch (path) {
    case '/': return <Overview />;
    case '/book': return <Book />;
    case '/trade': return <Trade />;
    case '/replay': return <Replay />;
    case '/benchmarks': return <Benchmarks />;
    case '/ops': return <Ops />;
    case '/design': return <Design />;
    default: return <Overview />;
  } })();
  return (<div className="terminal"><header><strong>lob-m-e</strong><nav><a href="/">Overview</a> <a href="/book">Book</a> <a href="/trade">Trade</a> <a href="/replay">Replay</a> <a href="/benchmarks">Benchmarks</a> <a href="/ops">Ops</a> <a href="/design">Design</a></nav></header><main>{page}</main></div>);
}
