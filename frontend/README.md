# Frontend

React + TypeScript + Vite finance terminal (T22): seven locked routes, keys `1`-`7` to switch. The backend owns the truth: a panel without backend data shows `NO DATA` and the reason, never a sample value. Design system: design doc 4.8. The tests use a stand-in server; no page has run against the real core or ops service yet.

`/book` (T23) shows the core's WebSocket feed (`src/feed.ts`, contract in `docs/api.md`). A sequence gap, a closed socket or an unanswered snapshot request marks the data `NOT LIVE` until the next snapshot. A dead link that does not close can show as live for up to about 30 seconds.

`/` (T23) shows the best bid and ask and the ten newest trades from the same feed, with the same stale marking, and the core's state and version from `GET /api/health`. It polls every 10 seconds while the page is open, with a 3 second timeout, so an `OK` is at most about 13 seconds old.

`/trade` (T24) sends new orders, amends and cancels (`src/trade.ts`, contract in `docs/api.md`).

- The working orders come from `GET /api/orders`, after each command and every 2 seconds, never from a guess. If a read fails, the last known orders stay, marked `NOT CURRENT`.
- The reason and the message of a reject are the words of the backend. A price goes out as the text that was typed.
- After 503 `overload` or 429 `rate_limited`, `Send again` sends the same command with the same client id.
- After 504 `report_timeout`, or without a readable answer, the page says `RESULT NOT KNOWN` and offers no retry. The client id stays in the form, so the core refuses a second copy of the order.
- The results live in the memory of the tab: a change of page keeps them, a reload loses them.

`/replay` (T24) starts a replay and lists the runs since the core started. `MATCH` needs the flag of the core and two equal hashes.

`/benchmarks` (T24) shows `docs/benchmarks/summary.json` through `GET /api/benchmarks`: each run of Book A and Book B, and parts of their report in its own words. It computes no average. `research/benchmark_summary.py` writes that file.

`/ops` (T24, T32) is the approval queue of the ops service. The token is in the memory of the page only, and it is gone when you leave the page. The page reads the queue only when you act, so the action on the screen does not change while you read it. A decision carries the digest on the screen.

`npm install && npm run dev` · `npm test` (vitest, jsdom) · `npm run build`.
