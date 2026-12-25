import { useEffect, useRef, useState, useSyncExternalStore, type MouseEvent } from 'react';
import Boundary from './Boundary';
import { FEED_TEXT, feed } from './feed';
import { keepFocus } from './focus';
import Overview from './pages/Overview';
import Book from './pages/Book';
import Trade from './pages/Trade';
import Replay from './pages/Replay';
import Benchmarks from './pages/Benchmarks';
import Ops from './pages/Ops';
import Design from './pages/Design';

// D12 routes; `key` is the keyboard shortcut (design doc 4.8). No router dependency: pathname switch.
const ROUTES = [
  { path: '/', key: '1', label: 'Overview', Page: Overview },
  { path: '/book', key: '2', label: 'Book', Page: Book },
  { path: '/trade', key: '3', label: 'Trade', Page: Trade },
  { path: '/replay', key: '4', label: 'Replay', Page: Replay },
  { path: '/benchmarks', key: '5', label: 'Benchmarks', Page: Benchmarks },
  { path: '/ops', key: '6', label: 'Ops', Page: Ops },
  { path: '/design', key: '7', label: 'Design', Page: Design },
];

// One history entry per move; the popstate listener re-renders, so Back/Forward work too.
function go(path: string) {
  if (path !== window.location.pathname) window.history.pushState(null, '', path);
  window.dispatchEvent(new PopStateEvent('popstate'));
}

function onNavClick(e: MouseEvent, path: string) {
  if (e.button !== 0 || e.metaKey || e.ctrlKey || e.shiftKey || e.altKey) return; // new tab/window: browser default
  e.preventDefault();
  go(path);
}

// Its own component, so a price update does not re-render the current page.
function FeedStatus() {
  const status = useSyncExternalStore(feed.subscribe, () => feed.getView().status);
  return <span role="status" className={status === 'live' ? undefined : 'stale'}>{FEED_TEXT[status]}</span>;
}

export default function App() {
  const [path, setPath] = useState(window.location.pathname);
  const main = useRef<HTMLElement>(null);
  useEffect(() => {
    const focus = keepFocus(main.current!);
    const onPop = () => setPath(window.location.pathname);
    const onKey = (e: KeyboardEvent) => {
      if (e.key === 'Enter' && e.repeat) return e.preventDefault(); // a held key sends a form or presses a button once
      const route = ROUTES.find((r) => r.key === e.key);
      if (!route || e.altKey || e.ctrlKey || e.metaKey || focus.typing(e.target)) return;
      e.preventDefault();
      go(route.path);
    };
    window.addEventListener('popstate', onPop);
    window.addEventListener('keydown', onKey);
    return () => {
      focus.stop();
      window.removeEventListener('popstate', onPop);
      window.removeEventListener('keydown', onKey);
    };
  }, []);
  const current = ROUTES.find((r) => r.path === path) ?? ROUTES[0];
  return (
    <div className="terminal">
      <header className="topbar">
        <strong>LOB-M-E</strong>
        <nav aria-label="Routes">
          {ROUTES.map((r) => (
            <a key={r.path} href={r.path} aria-current={r === current ? 'page' : undefined}
              aria-keyshortcuts={r.key} onClick={(e) => onNavClick(e, r.path)}>
              <kbd aria-hidden="true">{r.key}</kbd>{r.label}
            </a>
          ))}
        </nav>
        <FeedStatus />
      </header>
      <main ref={main}><Boundary key={current.path} name={current.label}><current.Page /></Boundary></main>
      <footer className="statusbar">
        <span>KEYS 1-7 ROUTE · TAB MOVES FOCUS</span>
        <span>BACKEND OWNS TRUTH</span>
      </footer>
    </div>
  );
}
