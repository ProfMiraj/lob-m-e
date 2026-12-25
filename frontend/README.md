# Frontend

React + TypeScript + Vite finance terminal (T22): seven locked routes, keys `1`-`7` to switch. The backend owns the truth: a panel without backend data shows `NO DATA` and the reason, never a sample value. Design system: design doc 4.8. The tests use a stand-in server: they need faults that a real one does not give.

Rules for all pages:

- **One gesture sends at most one command.** The buttons use `Act` (`src/form.tsx`): it refuses the second click of a double click, and a second tap in the same place within 0.5 seconds. It also refuses a click in the first 0.5 seconds after the button appeared, moved up or down on the page, or was free again, because that click was meant for what stood there before. Keys work at once, and a held `Enter` counts one time. Limits: the button does not see a move that comes from scrolling, for example when the page gets shorter while you are at its end. And two separate clicks count as two gestures when the button has stood there for 0.5 seconds: if the answers are fast, a second click 0.7 seconds after `Approve` can press `Execute action`.
- **The keyboard focus stays.** When the control that has the focus leaves the page, the focus goes to the panel around it (`src/focus.ts`), and for 2 seconds a digit that was meant for a lost field does not open another page.
- **A bad answer closes only its own box** (`src/Boundary.tsx`). The page then says so and has a button to open it again.
- **A refusal did nothing.** A 4xx or a 503 with an error code is a refusal, for each code (`refused` in `src/api.ts`). A 503 without an error code comes from the proxy, so the result is not known.

`/book` (T23) shows the core's WebSocket feed (`src/feed.ts`, contract in `docs/api.md`). A sequence gap, a closed socket or an unanswered snapshot request marks the data `NOT LIVE` until the next snapshot. A dead link that does not close can show as live for up to about 30 seconds.

`/` (T23) shows the best bid and ask and the ten newest trades from the same feed, with the same stale marking, and the core's state and version from `GET /api/health`. It polls every 10 seconds while the page is open, with a 3 second timeout, so an `OK` is at most about 13 seconds old.

Its Latency panel (T28, `src/latency.tsx`) shows p50, p99, p99.9, the maximum and the count of the two latencies in `GET /api/metrics`, with the same poll. The numbers are in µs, rounded up to 0.1, and cover all samples since the core started. The panel names that time and the limits of the numbers (design-doc/02 section 10). These cases never look like a live number:

- No usable answer yet: `NO DATA` and the reason.
- No samples: `NO SAMPLES YET`.
- The last request failed, or the answer is the one that the page already had: the last known numbers stay in the stale colour, marked `LAST KNOWN DATA, NOT LIVE`.
- The start time changed: `THE CORE RESTARTED · THE NUMBERS BEGIN AGAIN`, for as long as the page is open.

`/trade` (T24, T37) sends new orders, amends and cancels (`src/trade.ts`, contract in `docs/ops-api.md`, section Order routes). It needs the login and a person with an account. The account comes from the token, so no request names one.

- The working orders come from `GET /api/orders`, after each command and every 2 seconds, never from a guess. If a read fails, the last known orders stay, marked `NOT CURRENT`. The core gives at most the newest 1000 orders of an account. If there are `more`, the list says that it is not complete.
- The reason and the message of a reject are the words of the backend. A price goes out as the text that was typed.
- After a 503 with an error code, for example `overload`, or 429 `rate_limited`, nothing reached the core. `Send again` sends the same command with the same client id. It is only there for the person who sent that command, and while the page has the symbol of it.
- After a 504, or without a readable answer, the page says `RESULT NOT KNOWN` and offers no `Send again`. For a new order the working orders are not enough to find out, because an order that traded at once is not there. The client id that was sent stays in the form, so you can send the order again: the core never runs it two times. If you log out and come back, the warning and the client id come back too, until a later answer shows that the core has this id.
- The form gets a new client id only after the core used the old one: the order was accepted, or a reject has a `sequence`. A refusal by the gateway, for example `invalid_tick` or `duplicate_client_order_id`, keeps the id. `New id` gives another one, for an order that is new on purpose.
- The results live in the memory of the tab, each with its account. A change of page and a log out keep them, but only the person who sent a command sees its result. A reload loses them, and the client ids too. So find out what happened to an unknown order before you reload the page.
- Each login starts with an empty form. If a login ends while a command is on its way, the next person sees `SENDING` without the text of the command, and can send nothing until its answer comes. The answer goes to the results of the person who sent it.

`/replay` (T24) starts a replay and lists the runs since the core started. `MATCH` needs the flag of the core and two equal hashes. Without both hashes the page says `NO HASHES TO COMPARE`. A replay that failed, for example because the event log is damaged, shows `REPLAY FAILED` and the message of the core.

`/benchmarks` (T24) shows `docs/benchmarks/summary.json` through `GET /api/benchmarks`: each run of Book A and Book B, and the report in its own words, with its method, the state of the machine and its limits. It computes no average. `research/benchmark_summary.py` writes that file.

The login (T37, `src/session.ts` and `src/SignIn.tsx`, contract in `docs/ops-api.md`) is outside the pages, so one login is good for `/trade` and `/ops`, and it stays when the page changes.

- The token is in the memory of the tab only, and it goes out only in the header `Authorization`. It is gone after `Log out`, after a 401 and after a reload.
- The service says who has the token and which account this person has (`GET /ops-api/me`). The page keeps the token only after a 200.
- A 401, or a 503 `auth_not_configured`, ends the login and empties the page, as `Log out` does. The reads of `/trade` stop too. A late answer to a request with an old token changes nothing for the next person.
- When the service has no tokens, the page says so and asks for none.

`/ops` (T24, T32) is the approval queue of the ops service. It needs the login. The page reads the queue only when you act, so the action on the screen does not change while you read it. While a step runs the page says `STEP RUNNING`, because one step can take 60 seconds. A decision carries the digest on the screen. If the service changed the title or the summary, the page shows the words of the proposer too. It warns when the events are of another order than the action.

`npm ci && npm run dev` · `npm test` (vitest, jsdom) · `npm run build`.

`npm run dev` needs no Docker. It sends each route to the part that answers it (`vite.config.ts`). `LOB_LISTEN` and `LOB_OPS_LISTEN` give other addresses than these:

- To an ops service on `127.0.0.1:8000`, with the path unchanged: `/ops-api`, `/api/orders`, `/api/orders/{id}` and `/api/position`.
- To a core on `127.0.0.1:8080`, without `/api`: `/api/health`, `/api/book/{symbol}`, `/api/trades`, `/api/metrics`, `/api/benchmarks` and `/api/replay`. `/ws` goes there too.
- To a GET of each other path under `/api/`, for example `/api/events`, Vite answers with `index.html`, and to another method with 404. The core has no login, so it gets only this list.

While one of them does not run, the pages say `NO CONNECTION TO THE SERVER` or `FEED NOT CONNECTED`, and the terminal shows `proxy error` lines. `run.py` in the root starts all parts, with `vite preview` on the production build.
