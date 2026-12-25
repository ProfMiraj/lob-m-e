# Frontend

React + TypeScript + Vite finance-terminal shell (T22): seven locked routes, keys `1`-`7` to switch, panels that show `NO DATA` until T23/T24 wire the backend. Display only; backend owns truth. Design system: design doc 4.8.

`/book` (T23) shows the core's WebSocket feed (`src/feed.ts`, contract in `docs/api.md`). A sequence gap, a closed socket or an unanswered snapshot request marks the data `NOT LIVE` until the next snapshot. A dead link that does not close can show as live for up to about 30 seconds.

`/` (T23) shows the best bid and ask and the ten newest trades from the same feed, with the same stale marking, and the core's state and version from `GET /api/health`. It polls every 10 seconds while the page is open, with a 3 second timeout, so an `OK` is at most about 13 seconds old.

`npm install && npm run dev` · `npm test` (vitest, jsdom) · `npm run build`.
