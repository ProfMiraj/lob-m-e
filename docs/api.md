# Core API contract (T17)

The HTTP and WebSocket edge of the matching core (design-doc/02 section 7). It is the edge, not
the hot path: every order command goes through the gateway (validation, tick conversion,
sequencing, overload reject) and the ring, like any other client's.

**Status.** `lob_core` serves this contract over HTTP and WebSocket: the handlers are in
`core/src/api/`, the server is in `core/src/server/`.

**The examples are tests.** Every `request`, `response*` and `ws-*` block in this file runs in
`core/tests/test_api.cpp`, in document order, against a fresh engine with the `DEMO` instrument
(tick 0.01, price band 0.01 to 10000.00). The test sends each request as written and compares the
status and the body (JSON whitespace ignored) with the block that follows. If the code or this
file changes and they no longer agree, `ctest` fails. `{version}` stands for the build's version
string. The body of `GET /metrics` changes with time, so its block is a `response-lines` block: the
status, the `Content-Type`, then some of the body's lines. The test looks for each line as written,
in this order, and checks that the whole body is valid Prometheus text. In the answers of `/replay`,
`{time}`, `{hash}` and `{number}` stand for a time, a hash of 16 hex digits and a number of
microseconds, which are different in each run.

## Conventions

- **Paths.** The paths below are the ones core serves. Caddy passes on only `/health`, `/book/{symbol}`,
  `/trades`, `/metrics`, `/benchmarks` and `/replay`. Through Caddy they have the prefix `/api` (for example
  `https://host/api/book/DEMO`), which Caddy takes away before the core. `/api/orders`,
  `/api/orders/{id}` and `/api/position` are routes of the ops service, with a login
  (`docs/ops-api.md`). Each other path under `/api/` is 404 in Caddy. The WebSocket path is `/ws/` on
  both sides.
- **JSON.** Every response is JSON (`Content-Type: application/json`), compact, with no
  trailing newline. The one exception is the text of `GET /metrics`.
- **Request bodies.** One flat JSON object of at most 4096 bytes. A field is a string or an
  integer. Strings are printable ASCII without escapes. Integers are whole numbers from
  -9007199254740991 to 9007199254740991 (2^53 - 1, exact in a JavaScript number); a fraction or
  an exponent is refused, even `1.0`. Unknown, duplicate and missing fields are refused, and so
  are `true`, `false`, `null`, objects and arrays. `GET` and `DELETE` take no body.
- **Query strings.** Only the parameters a route lists, each at most once. Values are not
  percent-decoded.
- **Prices** are decimal strings (`"100.05"`). The gateway converts them to integer ticks with
  the instrument's tick size. An off-tick price is refused, never rounded. A response shows a
  price the same way, as a decimal string.
- **Quantities** are integer lots.
- **Ids.** The engine assigns order ids: 1, 2, 3 and so on, one per new order, rejected ones
  included. A restart goes on from the last id. The client chooses `client_id`; the pair
  (`account`, `client_id`) must be unique.
- **Accounts.** The request names its account, 0 to 9999: each account that trades costs memory in
  the core, and any client can choose the number. A cancel or an amend must name the account of the
  order. With another account it gets `unknown_order`, and the order does not change (section Amend and
  cancel). But the core has no login: it cannot tell if the client is the owner of the account that it
  names. The ops service in front of the core has a login, on order routes of its own
  (`docs/ops-api.md`): there, the token gives the account. The orders of the pages take these routes (T37).
- **Limit on order commands.** The core takes at most 50 order commands a second (`POST /orders`,
  `PATCH` and `DELETE /orders/{id}`), all clients together, because each one adds to the event log.
  A command over the limit gets 429 `rate_limited`. The limit acts before the gateway: no sequence is
  used, nothing reaches the core, and the same `client_id` can go again a second later. Reads have no
  such limit. The order routes of the ops service have one more limit before this one: 10 order
  commands in any second for each person (`docs/ops-api.md`). Its 429 has the same code and another
  message. The orders of the pages have both limits.
- **Limit on open orders.** The whole core holds at most 100,000 open orders, because each one stays in
  memory. Over the limit, a new `gtc` limit order gets 503 `too_many_open_orders`, also one that could
  fill at once. The limit acts before the gateway: no sequence is used, nothing reaches the core, and
  the same `client_id` can go again later. Cancels, amends, `market` orders and `ioc` orders always
  pass. The orders on their way at the same moment can go over the limit: one from each connection.
  After a 504 a connection can send another order while its first one still waits, so then it can be
  more than one.
- **One client can use up the limits.** The limits on order commands, on open orders and on connections
  (section Server) are for all clients together, because the core has no login that tells the clients
  apart. So a client that reaches the port of the core can take them from all others: the open orders in
  about 33 minutes, for example. Through Caddy, each order comes from the ops service, where one person
  sends at most 10 order commands in any second. So there, it takes five people at full speed to use up the
  50, and one person needs about 2.8 hours to fill the list of open orders. The connections have no such
  protection: `/ws/` needs no login. This demo accepts that.
- **Not in core.** `/ops-api/*` belongs to the ops service (`docs/ops-api.md`).

## Server

`lob_core` listens on `LOB_LISTEN`, an `<IPv4 address>:<port>`. The default is `127.0.0.1:8080`.
It speaks a strict subset of HTTP/1.1, because Caddy and the core must agree on where each request
ends. A connection can carry many requests, also several in one write. The answers come in the same
order. The tests are `core/tests/test_http.cpp` and `core/tests/test_server.cpp`.

| Limit | Value | A client over it |
|---|---|---|
| Request line and headers | 8192 bytes with the empty line after them, 64 headers | 431 `headers_too_large` |
| Body | 4096 bytes, and only with a `Content-Length` | 413 `body_too_large`, 411 `length_required` |
| From the first byte of a request to its last one | 10 seconds | 408 `request_timeout` |
| From the connection to the first byte | 10 seconds | The connection closes without an answer. |
| Between two requests | 60 seconds | The connection closes without an answer. |
| To read one answer | 10 seconds | The connection closes. |
| Connections | 128 | 503 `too_many_connections` |
| WebSockets | 64 of the 128 | 503 `too_many_connections` |

- **The places are not kept free for anybody.** The limit on WebSockets keeps them from taking every
  place. But one client can also fill the other 64 with requests whose bodies never arrive, about 7
  new ones a second, because each one may wait 10 seconds. Then all others get 503
  `too_many_connections`. The Caddyfile has a setting that keeps such requests under `/api/` in Caddy,
  but those to `/ws/*` still reach the core (design-doc/02, section 7.1).
- **Each answer** has the header `X-Content-Type-Options: nosniff`.
- **What the server refuses** with 400 `bad_request`: a line that does not end with CR LF, another
  control character (only a tab in the value of a header passes), a method that is not only upper-case
  letters, a target that is not a path of printable ASCII, a header that is not `Name: value`, a folded
  header, a space before the colon, a request without exactly one `Host`, two `Transfer-Encoding` or
  two `Expect` headers, and a `Content-Length` that is not one plain number.
- **Web pages of other sites** get 403 `forbidden_origin`, on each route and on `/ws/`, and nothing
  happens: no order, no WebSocket, no use of a limit. A browser lets a page of any site send orders
  here from its visitor's machine, and names that site in the `Origin` header. So a request with an
  `Origin` passes only if it is `http://` or `https://` with the host `localhost`, `127.0.0.1` or
  the value of `LOB_DOMAIN`, on any port. The number of the port can be over 65535: no browser sends
  that, and the host decides. `null`, an empty value, two `Origin` headers and any other
  text are refused. A request without `Origin` passes: it comes from a program, for example `curl` or
  the ops service. The server never compares `Origin` with `Host`, because after DNS rebinding both
  have the name of the other site (`pages_of_other_sites_are_refused`).
- **The orders of our own pages** come from the ops service, so they have no `Origin` here (T37). The token
  of the person protects them from other sites (`docs/ops-api.md`, section Decisions). For the pages, this
  check of `Origin` still protects `/ws/` and the start of a replay.
- **`LOB_DOMAIN`** is one host name, for example `lob.example.org`, in any case. With a character other
  than a letter, a digit, `-` and `.`, or with a dot at the end, `lob_core` does not start and says why.
  A value with a scheme, a port, a list or a `*` equals the host of no page, so each page of the site
  would get 403. Empty is the same as not set.
- **What stays open there.** After DNS rebinding, a page of another site can still read the routes of
  `GET`, for example `GET /book`, `GET /position`, `GET /orders` and `GET /events`, because a browser
  sends no `Origin` with them. For that, the browser must reach the port of the core itself, as on a
  machine that runs the core without the containers. A page from any other program on `localhost`
  passes. This check is no login: any program can send any `Origin`, or none.
- **After a request that it cannot read,** the server answers once with `Connection: close` and
  closes the connection: it does not know where the next request starts. These are the statuses 400
  `bad_request`, 408, 411, 413, 417, 431 and 505. The 503 for connection 129 closes it too. No other
  answer closes the connection, unless the request has `Connection: close`. So the 400 `bad_request`
  for a wrong WebSocket handshake on `/ws/` does not close it, and the 503 for WebSocket 65 does not:
  the server read these requests.
- **A stop** (`SIGINT` or `SIGTERM`): the server takes no new request, answers the requests that it
  has started, and closes each connection. A request that it did not start gets no answer, also if it
  arrived whole, and nothing happened to it. Every order command that got through has its report in
  the log and its answer (`stop_answers_what_it_took`), also if the client sent more requests behind it
  (`stop_keeps_the_answers_on_their_way`). At a stop, the server waits at most one second for a client
  that does not read its answers, and at most one second more for a client that still sends or keeps
  its connection open.
- **The status line has no reason phrase:** `HTTP/1.1 200 `. The examples below show one for the
  reader.
- **The health check of the container** is `lob_core --probe http://127.0.0.1:8080/health`. It exits
  with 0 if the answer is 200, else with 1.

## Errors

Every error response has this body:

```json
{"error": "<code>", "message": "<text>"}
```

A rejected order command adds `sequence` and `reports` (see the order routes).

**What a status means for an order command:**

- 200: the core did it. The reports show what happened.
- 4xx or 503 with an `error`: refused. The command changed nothing, and it will not do so later.
- 500, 502, 504 or no answer: the result is not known. Read `GET /orders` or `GET /position`, or send a
  new order again with the same `client_id`: it never executes twice. The core never sends 502. A page
  can get one from Caddy, without the body above, when the ops service gives Caddy no answer: it is down,
  or it ended after it took the command. When the core gives the ops service no answer, the page gets
  503 `core_unavailable` or 504 `result_unknown` (`docs/ops-api.md`).

| Status | `error` | When |
|---|---|---|
| 400 | `bad_request` | The server cannot read the request (section Server), or the request to `/ws/` is not a WebSocket handshake of version 13. |
| 400 | `invalid_json` | The body is not one flat JSON object as above: a syntax error, an escape or a non-ASCII byte in a string, a duplicate field, text after the object, or a body on `GET` or `DELETE`. |
| 400 | `unknown_field` | A body field or a query parameter that the route does not accept. The message lists the accepted names. |
| 400 | `missing_field` | A required field or query parameter is missing. |
| 400 | `wrong_type` | A string where an integer belongs, or the reverse, or `true`, `false`, `null`, an object or an array. |
| 400 | `invalid_number` | A number with a fraction or an exponent, or outside +-(2^53 - 1). |
| 400 | `invalid_value` | A value of the right type that is not allowed: an unknown side, type or time in force, an account outside 0 to 9999, a negative client id, a price on a market order, a depth outside 1 to 1000, a non-integer order id in the path. |
| 400 | `invalid_tick`, `invalid_quantity`, `invalid_instrument`, `duplicate_client_order_id` | The gateway refused the command. Nothing reached the core and no sequence was used. |
| 403 | `forbidden_origin` | The request comes from a web page of another site (section Server). Nothing happened. |
| 404 | `not_found` | No such route. |
| 404 | `unknown_symbol` | No such instrument. |
| 404 | `no_benchmarks` | The core has no benchmark summary (section Benchmarks). |
| 404 | `unknown_order` | The core rejected a cancel or an amend: the order id was never issued, or the order rests and is of another account than the one in the request. The command was sequenced and logged. |
| 405 | `method_not_allowed` | The route exists but not with this method. The `Allow` header lists the methods. |
| 408 | `request_timeout` | The request did not arrive whole within 10 seconds. |
| 409 | `replay_running` | A replay runs already (section Replay). |
| 411 | `length_required` | The request has a `Transfer-Encoding`. A body needs a `Content-Length`. |
| 413 | `body_too_large` | The body is over 4096 bytes, or its `Content-Length` has more than 16 digits, also with zeros in front. The answer does not wait for the body. |
| 417 | `expectation_failed` | The request has an `Expect` header. |
| 422 | the core's reason | The core rejected the command: `risk_limit`, `price_collar`, `already_terminal`, `market_halted`, `unsupported_time_in_force`, `invalid_quantity`, `invalid_state`. The command was sequenced and logged. |
| 429 | `rate_limited` | More than 50 order commands in this second, all clients together. Nothing reached the gateway or the core. Send the same command again a second later. On the order routes of the ops service, the same code also comes for more than 10 in one second from one person (`docs/ops-api.md`). |
| 429 | `rate_limited` | On `POST /replay`: the last replay ended too short a time ago. The message says how many seconds are left. |
| 431 | `headers_too_large` | The request line, the headers and the empty line after them are over 8192 bytes together, or there are more than 64 headers. |
| 500 | `internal_error` | A fault in the API. The message is fixed. |
| 500 | `replay_failed` | `POST /replay` has no result. The message says why (section Replay). |
| 503 | `overload` | The ring is full. Nothing reached the core. Retry with the same `client_id`. |
| 503 | `too_many_open_orders` | The core holds 100,000 open orders, and this order could rest. Nothing reached the gateway or the core. Cancel an order, or send this one again later with the same `client_id`. |
| 503 | `too_many_connections` | 128 connections or 64 WebSockets are open. Nothing happened. |
| 503 | `stopping` | The core stops, so `POST /replay` has no result. |
| 504 | `report_timeout` | The command is in the ring, but its report did not arrive within 2 seconds. The result is not known: the core can still process the command, or it can stop first. The body has the command's `sequence`. To send a new order again with the same `client_id` is safe: it never executes twice. `duplicate_client_order_id` means that the core has taken the first one. This answer does not wait for the log, so if the core is killed at that moment, the first order can be lost. After a restart, read `GET /orders`, or send the same order again with the same `client_id`. |
| 505 | `version_not_supported` | The request is not HTTP/1.1. |

Rules for every client, the ops service included (from the security review of T32, #52):

1. **No admin or override path.** The ops HITL executor submits approved actions as a normal
   client, through these routes and the same gateway and core checks. The order routes of the ops
   service do the same. They add a login and a limit for each person, which the core does not have,
   and an owner check of their own before the one of the core. No route, field or header skips a check.
2. **Unknown command keys are refused.** Every order command (`POST /orders`,
   `PATCH /orders/{id}`, `DELETE /orders/{id}`) refuses a field or a query parameter it does not
   list, with `unknown_field`.
3. **Error text carries no token or secret.** A `message` is fixed text from the code, with only
   the field and parameter names of this contract in it. It never echoes the request's bytes or
   an exception's text, so ops may write it to its audit log.

## Health

`GET /health` answers while the API is up. No query parameters.

```request
GET /health
```

```response
200 OK
{"status": "ok", "version": "{version}", "symbol": "DEMO"}
```

## Orders

### Execution reports

An order command answers only after its batch is in the event log on disk (group commit,
design-doc/02 section 6.1). So a report is never sent for a command that a crash could lose.

The response holds the reports of the requesting account only. When an order trades with a
resting order, the resting order's owner gets a report too, but not in this response: a private
report channel for that owner is not built yet.

| Field | Meaning |
|---|---|
| `kind` | `accepted`, `rejected`, `fill`, `cancelled`, `amended` or `expired` |
| `account`, `client_id`, `order_id` | the order. In a `rejected`, `account` is the account that asked. `client_id` is 0 when a cancel or an amend gets `unknown_order` or `already_terminal` |
| `price` | `fill`: the trade price. `accepted`, `amended`: the order's limit price. Absent otherwise, and for a market order |
| `quantity` | `fill`: lots traded. `accepted`, `amended`: the order's total. `cancelled`, `expired`: lots taken off the book. `rejected`: 0 |
| `remaining` | lots the order still has open after the event |
| `reason` | for `rejected`, and for a `cancelled` by self-trade prevention (`self_trade_prevention`). Absent otherwise |

Status: 200 unless the core rejected the command. If it did: 404 for `unknown_order`, 422 for
any other reason. A 404 or 422 body has `error` (the reason), `message`, `sequence` and
`reports`. The report of a reject goes to the account that asked, so it is always in `reports`.

### POST /orders

A new order. Fields, all required except `price`:

| Field | Type | Values |
|---|---|---|
| `symbol` | string | `DEMO` |
| `account` | integer | 0 to 9999 |
| `client_id` | integer | 0 or more, unique per account |
| `side` | string | `buy`, `sell` |
| `type` | string | `limit`, `market` |
| `tif` | string | `gtc`, `ioc`, `fok` (`fok` is not built: the core rejects it) |
| `price` | string | decimal; required for `limit`, refused for `market` |
| `quantity` | integer | lots, more than 0 |

A resting sell:

```request
POST /orders
{"symbol": "DEMO", "account": 2, "client_id": 1, "side": "sell", "type": "limit", "tif": "gtc",
 "price": "100.05", "quantity": 5}
```

```response
200 OK
{"sequence": 1, "reports": [
  {"kind": "accepted", "account": 2, "client_id": 1, "order_id": 1, "price": "100.05",
   "quantity": 5, "remaining": 5}]}
```

A buy that crosses and fills at the resting price:

```request
POST /orders
{"symbol": "DEMO", "account": 7, "client_id": 1, "side": "buy", "type": "limit", "tif": "gtc",
 "price": "100.10", "quantity": 2}
```

```response
200 OK
{"sequence": 2, "reports": [
  {"kind": "accepted", "account": 7, "client_id": 1, "order_id": 2, "price": "100.10",
   "quantity": 2, "remaining": 2},
  {"kind": "fill", "account": 7, "client_id": 1, "order_id": 2, "price": "100.05",
   "quantity": 2, "remaining": 0}]}
```

A market order takes no price:

```request
POST /orders
{"symbol": "DEMO", "account": 7, "client_id": 2, "side": "buy", "type": "market", "tif": "ioc",
 "quantity": 1}
```

```response
200 OK
{"sequence": 3, "reports": [
  {"kind": "accepted", "account": 7, "client_id": 2, "order_id": 3, "quantity": 1,
   "remaining": 1},
  {"kind": "fill", "account": 7, "client_id": 2, "order_id": 3, "price": "100.05",
   "quantity": 1, "remaining": 0}]}
```

A resting buy, amended and cancelled further down:

```request
POST /orders
{"symbol": "DEMO", "account": 7, "client_id": 3, "side": "buy", "type": "limit", "tif": "gtc",
 "price": "100.00", "quantity": 3}
```

```response
200 OK
{"sequence": 4, "reports": [
  {"kind": "accepted", "account": 7, "client_id": 3, "order_id": 4, "price": "100.00",
   "quantity": 3, "remaining": 3}]}
```

Errors. Malformed JSON:

```request
POST /orders
{"symbol": "DEMO", "account": 7,
```

```response
400 Bad Request
{"error": "invalid_json", "message": "expected a string"}
```

A field the route does not accept:

```request
POST /orders
{"symbol": "DEMO", "account": 7, "client_id": 9, "side": "buy", "type": "limit", "tif": "gtc",
 "price": "100.00", "quantity": 1, "colour": "red"}
```

```response
400 Bad Request
{"error": "unknown_field",
 "message": "accepted fields: symbol, account, client_id, side, type, tif, price, quantity"}
```

A missing field:

```request
POST /orders
{"symbol": "DEMO", "account": 7, "client_id": 9, "side": "buy", "type": "limit",
 "price": "100.00", "quantity": 1}
```

```response
400 Bad Request
{"error": "missing_field", "message": "missing field: tif"}
```

A string where an integer belongs:

```request
POST /orders
{"symbol": "DEMO", "account": 7, "client_id": 9, "side": "buy", "type": "limit", "tif": "gtc",
 "price": "100.00", "quantity": "1"}
```

```response
400 Bad Request
{"error": "wrong_type", "message": "quantity must be an integer"}
```

A number that is not an integer:

```request
POST /orders
{"symbol": "DEMO", "account": 7, "client_id": 9, "side": "buy", "type": "limit", "tif": "gtc",
 "price": "100.00", "quantity": 1.5}
```

```response
400 Bad Request
{"error": "invalid_number",
 "message": "numbers must be integers from -9007199254740991 to 9007199254740991"}
```

An unknown side:

```request
POST /orders
{"symbol": "DEMO", "account": 7, "client_id": 9, "side": "short", "type": "limit",
 "tif": "gtc", "price": "100.00", "quantity": 1}
```

```response
400 Bad Request
{"error": "invalid_value", "message": "side must be one of: buy, sell"}
```

An off-tick price (the tick is 0.01). The gateway refuses it and uses no sequence:

```request
POST /orders
{"symbol": "DEMO", "account": 7, "client_id": 9, "side": "buy", "type": "limit", "tif": "gtc",
 "price": "100.003", "quantity": 1}
```

```response
400 Bad Request
{"error": "invalid_tick", "message": "rejected by the gateway; no sequence was used"}
```

A `client_id` the account used before:

```request
POST /orders
{"symbol": "DEMO", "account": 7, "client_id": 1, "side": "buy", "type": "limit", "tif": "gtc",
 "price": "100.00", "quantity": 1}
```

```response
400 Bad Request
{"error": "duplicate_client_order_id", "message": "rejected by the gateway; no sequence was used"}
```

A price outside the instrument's band. The core rejects it: the command has a sequence and an
order id, and is in the event log:

```request
POST /orders
{"symbol": "DEMO", "account": 7, "client_id": 4, "side": "buy", "type": "limit", "tif": "gtc",
 "price": "20000.00", "quantity": 1}
```

```response
422 Unprocessable Content
{"error": "price_collar", "message": "rejected by the core; see reports", "sequence": 5,
 "reports": [
  {"kind": "rejected", "account": 7, "client_id": 4, "order_id": 5, "quantity": 0,
   "remaining": 0, "reason": "price_collar"}]}
```

## Book, trades, position and open orders

These routes read a copy of the market state that takes up each batch after it is in the log. They
never touch the engine's book, and the matching thread never waits for them. A read shows the effect
of every command that was answered before it. `sequence` is the market data sequence of the
WebSocket messages below, so a reader can match a `GET` with the stream.

### GET /book/{symbol}?depth=

The best `depth` price levels of each side (default 10, 1 to 1000), best first: bids from the
highest price down, asks from the lowest up. `quantity` is the level's total lots.

This read is after the orders above (the amend and cancel come later):

```request
GET /book/DEMO?depth=5
```

```response
200 OK
{"symbol": "DEMO", "sequence": 4,
 "bids": [{"price": "100.00", "quantity": 3}],
 "asks": [{"price": "100.05", "quantity": 2}]}
```

```request
GET /book/NOPE
```

```response
404 Not Found
{"error": "unknown_symbol", "message": "no such symbol"}
```

```request
GET /book/DEMO?depth=0
```

```response
400 Bad Request
{"error": "invalid_value", "message": "depth must be from 1 to 1000"}
```

### GET /trades

The last trades of the instrument (at most 100), oldest first. No query parameters.

```request
GET /trades
```

```response
200 OK
{"symbol": "DEMO", "sequence": 4, "trades": [
  {"price": "100.05", "quantity": 2, "aggressor_side": "buy"},
  {"price": "100.05", "quantity": 1, "aggressor_side": "buy"}]}
```

### GET /position?account=

The account's net position in lots, from its trades: plus for long, minus for short (the same
sign as the core's risk state). Query parameter `account`, required.

```request
GET /position?account=7
```

```response
200 OK
{"account": 7, "position": 3}
```

```request
GET /position?account=2
```

```response
200 OK
{"account": 2, "position": -3}
```

### GET /orders?account=

The open orders of an account, in the order of their ids. Query parameter `account`, required. Read
directly after the answer to an order command, it shows what that command did. `quantity` is the
order's total, filled lots included, and `remaining` is what is still open. The answer has at most
1000 orders. If the account has more, it has the newest 1000, and `more` is `true`.

```request
GET /orders?account=7
```

```response
200 OK
{"account": 7, "orders": [
  {"order_id": 4, "client_id": 3, "side": "buy", "price": "100.00", "quantity": 3,
   "remaining": 3}], "more": false}
```

## Amend and cancel

### PATCH /orders/{id}

Amends a resting order's price and total quantity (filled lots included). Fields, all required:
`symbol` (string), `account` (integer), `price` (decimal string), `quantity` (integer). A lower
total at the same price keeps the order's place in the queue; any other change moves it to the
back (design-doc/01 section 6). A new price that crosses trades at once. `account` must be the account of
the order.

```request
PATCH /orders/4
{"symbol": "DEMO", "account": 7, "price": "100.01", "quantity": 4}
```

```response
200 OK
{"sequence": 6, "reports": [
  {"kind": "amended", "account": 7, "client_id": 3, "order_id": 4, "price": "100.01",
   "quantity": 4, "remaining": 4}]}
```

### DELETE /orders/{id}

Cancels a resting order. Query parameters, both required: `symbol`, `account`, which must be the account of
the order. No body.

```request
DELETE /orders/4?symbol=DEMO&account=7
```

```response
200 OK
{"sequence": 7, "reports": [
  {"kind": "cancelled", "account": 7, "client_id": 3, "order_id": 4, "quantity": 4,
   "remaining": 0}]}
```

An order id that was never issued:

```request
DELETE /orders/99?symbol=DEMO&account=7
```

```response
404 Not Found
{"error": "unknown_order", "message": "rejected by the core; see reports", "sequence": 8,
 "reports": [
  {"kind": "rejected", "account": 7, "client_id": 0, "order_id": 99, "quantity": 0,
   "remaining": 0, "reason": "unknown_order"}]}
```

An order of another account. Order 1 rests and is of account 2, so account 7 gets the same answer as for an id
that was never issued:

```request
DELETE /orders/1?symbol=DEMO&account=7
```

```response
404 Not Found
{"error": "unknown_order", "message": "rejected by the core; see reports", "sequence": 9,
 "reports": [
  {"kind": "rejected", "account": 7, "client_id": 0, "order_id": 1, "quantity": 0,
   "remaining": 0, "reason": "unknown_order"}]}
```

An amend gets it too. The owner check comes before the risk checks, so a price outside the band of the
instrument does not change the answer:

```request
PATCH /orders/1
{"symbol": "DEMO", "account": 7, "price": "20000.00", "quantity": 4}
```

```response
404 Not Found
{"error": "unknown_order", "message": "rejected by the core; see reports", "sequence": 10,
 "reports": [
  {"kind": "rejected", "account": 7, "client_id": 0, "order_id": 1, "quantity": 0,
   "remaining": 0, "reason": "unknown_order"}]}
```

An id the engine issued that is no longer resting gets 422 `already_terminal`, from every account.

**What these answers tell.** Order ids have no gaps, and the core keeps no list of finished orders. So a client that
gets `unknown_order` for an id that was issued knows that this order rests. The answer shows nothing else of the
order. This is a limit and not a protection: the core has no login, so a client that reaches its port can also read
the open orders of every account with `GET /orders`. The order routes of the ops service do not have this limit. They
give one answer for an order of another person, for a finished order and for an id that was never issued
(`docs/ops-api.md`).

## Events

### GET /events?order_id=&account=&type=&from_seq=&to_seq=&limit=

The records of the event log, for the ops service. It names the accounts of all clients, so Caddy
answers 404 for `/api/events`. So no browser reaches this route through Caddy. A program or a page that
reaches the port of the core itself can read it (section Server).

The answer has the records that match every parameter given, **oldest first**. With more matches than
`limit`, it has the **newest** ones, still oldest first, and `more` is `true`. So the last item is
always the newest match. All parameters are optional:

| Parameter | Matches |
|---|---|
| `order_id` | records of this order; a `Trade` is of both of its orders |
| `account` | records of this account's orders; a `Trade` is of both accounts |
| `type` | `OrderAccepted`, `OrderRejected`, `Trade`, `OrderCancelled`, `OrderAmended` or `OrderExpired` |
| `from_seq`, `to_seq` | command sequences from and to these two, both included |
| `limit` | at most this number of records: 1 to 1000, default 100 |

**The core keeps the last 10,000 records in memory,** and a request looks through these only. It never
reads the log file, and the matching thread never waits for it. `oldest_record` is the number of the
first record in memory: 1 means that the answer is about the whole log, 0 that the log is empty. No
route gives older records; they are in the log file. After a restart the core has the last 10,000
again. A client that has the answer to its command finds the records of the command here.

Why order 5 was rejected:

```request
GET /events?type=OrderRejected&order_id=5&limit=10
```

```response
200 OK
{"events": [
  {"record": 7, "sequence": 5, "type": "OrderRejected", "order_id": 5, "account": 7,
   "client_id": 4, "reason": "price_collar"}], "more": false, "oldest_record": 1}
```

The last two records of account 2, whose resting order traded two times:

```request
GET /events?account=2&limit=2
```

```response
200 OK
{"events": [
  {"record": 3, "sequence": 2, "type": "Trade", "order_id": 2, "account": 7, "client_id": 1,
   "side": "buy", "price": "100.05", "quantity": 2, "remaining": 0, "resting_order_id": 1,
   "resting_account": 2, "resting_remaining": 3},
  {"record": 5, "sequence": 3, "type": "Trade", "order_id": 3, "account": 7, "client_id": 2,
   "side": "buy", "price": "100.05", "quantity": 1, "remaining": 0, "resting_order_id": 1,
   "resting_account": 2, "resting_remaining": 2}], "more": true, "oldest_record": 1}
```

The life of order 4:

```request
GET /events?order_id=4
```

```response
200 OK
{"events": [
  {"record": 6, "sequence": 4, "type": "OrderAccepted", "order_id": 4, "account": 7,
   "client_id": 3, "side": "buy", "order_type": "limit", "tif": "gtc", "price": "100.00",
   "quantity": 3},
  {"record": 8, "sequence": 6, "type": "OrderAmended", "order_id": 4, "account": 7,
   "client_id": 3, "price": "100.01", "quantity": 4, "remaining": 4},
  {"record": 9, "sequence": 7, "type": "OrderCancelled", "order_id": 4, "account": 7,
   "client_id": 3, "quantity": 4}], "more": false, "oldest_record": 1}
```

Each record has `record` (its number in the log), `sequence` (of its command, the same number as in
the answer to the command), `type`, `order_id`, `account` and `client_id`. The rest depends on the
type. In a `Trade`, `order_id`, `account`, `client_id`, `side` and `remaining` are those of the order
that came in. In an `OrderCancelled` or `OrderExpired`, `quantity` is what was taken off the book. An
`OrderCancelled` by self-trade prevention has the `reason` `self_trade_prevention`. In an `OrderRejected`,
`account` is the account that asked, so it can be another one than the owner of the order with this `order_id`.

```request
GET /events?type=Fill
```

```response
400 Bad Request
{"error": "invalid_value",
 "message": "type must be one of: OrderAccepted, OrderRejected, Trade, OrderCancelled, OrderAmended, OrderExpired"}
```

## Metrics

`GET /metrics` gives the core's metrics as Prometheus text (format 0.0.4). No query parameters. The
`# HELP` line of each metric says what it is. The definitions and their limits, the latencies
included, are in design-doc/02 section 10.

An order command that the gateway refuses counts in `lob_rejects_total` with `source="gateway"`.
These are the 400 answers with a gateway reason and the 503 `overload` (see Errors). A command over
the limit of each second (429) counts in `lob_rate_limited_total`. Any other request that the API
refuses before the gateway, for example malformed JSON or an unknown route, is not counted. The
metrics name a reason as the core does (`InvalidTick`), not as the `error` code does
(`invalid_tick`). A client that has the answer to its command finds the command in the metrics.

Each of the two latency summaries has the quantiles 0.5, 0.99, 0.999 and 1, which is the maximum.
`lob_start_timestamp_seconds` is the time when the process began to count. Another value than before
means a restart: the counters and the summaries began again at zero.

After the orders, the amends and the cancels above:

```request
GET /metrics
```

```response-lines
200 OK
Content-Type: text/plain; version=0.0.4; charset=utf-8
# TYPE lob_reports_total counter
lob_reports_total{kind="accepted"} 4
lob_reports_total{kind="rejected"} 4
lob_trades_total 2
lob_rejects_total{source="core",reason="UnknownOrder"} 3
lob_rejects_total{source="core",reason="PriceCollar"} 1
lob_rejects_total{source="gateway",reason="InvalidTick"} 1
lob_rejects_total{source="gateway",reason="DuplicateClientOrderId"} 1
lob_rejects_total{source="gateway",reason="Overload"} 0
lob_rate_limited_total 0
lob_ring_depth 0
lob_receipt_to_report_seconds_count 10
lob_last_sequence 10
lob_resting_orders 1
# TYPE lob_start_timestamp_seconds gauge
```

## Benchmarks

`GET /benchmarks` gives the summary of the benchmark runs: the bytes of one JSON file, unchanged. No
query parameters. The core reads the file once, at its start, from the path in
`LOB_BENCHMARKS_FILE`, or from `docs/benchmarks/summary.json` without it. It does not look at the
content, and a new file needs a restart.

The file must have 1 byte to 250,000 bytes. If it is missing or not usable, the core starts all the
same, writes the reason into its log (`no_benchmarks`), and the route answers 404 `no_benchmarks`.

The core of these examples has a small file in place of the real one:

```request
GET /benchmarks
```

```response
200 OK
{"schema": "lob-bench-summary/1"}
```

`GET /benchmarks` gives no numbers of the running core. For those, see `GET /metrics`.

## Replay

A replay proves that the event log gives the state of the running core again. The core reads its own
log from record 1, puts each record through the matching code of an empty core, and compares the hash
of the result with the hash of the live one. Orders go on meanwhile.

### POST /replay

No body and no query parameters. The answer comes when the replay has ended.

```request
POST /replay
```

```response
200 OK
{"run": 1, "symbol": "DEMO", "started_at": "{time}", "records": 12, "last_sequence": 10,
 "live_hash": "{hash}", "replay_hash": "{hash}", "match": true, "pause_us": {number},
 "duration_us": {number}}
```

| Field | Meaning |
|---|---|
| `run` | 1, 2, 3 and so on since the core started |
| `started_at` | UTC, for example `2026-12-25T09:30:00.000Z` |
| `records`, `last_sequence` | where the live core stood when it made its hash: the number of its last log record, and the command sequence of that record. Both hashes are of this state. |
| `live_hash`, `replay_hash` | 16 hex digits: the book, the risk state and the last order id |
| `match` | `true` only if the two hashes are equal |
| `pause_us` | for how long the matching thread did nothing but make its hash |
| `duration_us` | the whole replay |

- **A difference** is an answer with 200, `"match": false` and the two hashes. The core also writes it
  into its log (`replay_mismatch`).
- **The hashes hold no trades.** Each trade is checked against the matching code when its record is
  read. So these hashes are not those of `lob_replay` and of the log line `recovered`, which hold the
  trades too.
- **One replay at a time.** A second one gets 409 `replay_running`.
- **A rest between two replays.** The next one can start 1 second after the end of the last one, or 20
  times as long after it as it took, if that is longer. Before that the answer is 429 `rate_limited`,
  and its message says how many seconds are left. Each replay stops the matching thread for
  `pause_us`, so without this rule a client could slow down the orders of all others.
- **A replay that fails** gets 500 `replay_failed`. The message says why: the log cannot be read, or is
  damaged after a record, or a record does not agree with the matching code, or the matching thread
  gave no hash within 2 seconds. It has no hash and never `"match": true`.
- **When the core stops,** the replay ends early with 503 `stopping`.
- **The time grows with the log.** A client that stops waiting, for example after 60 seconds, does not
  end the replay. `GET /replay` shows the result later.

Each status other than 200 means that there is no result. No replay changes the book, the log or a
position.

### GET /replay

The replays that ended since the core started, newest first, at most 20. No query parameters. A replay
that failed is in the list with `"match": false`, `error` and `message`, and without hashes. One that
still runs is not in the list.

```request
GET /replay
```

```response
200 OK
{"runs": [
  {"run": 1, "symbol": "DEMO", "started_at": "{time}", "records": 12, "last_sequence": 10,
   "live_hash": "{hash}", "replay_hash": "{hash}", "match": true, "pause_us": {number},
   "duration_us": {number}}]}
```

A failed one looks like this:

```json
{"run": 2, "symbol": "DEMO", "started_at": "2026-12-25T09:30:00.000Z", "match": false,
 "error": "replay_failed", "message": "the event log is damaged after record 7", "duration_us": 412}
```

## After a restart

`lob_core` recovers from its event log before it answers a request (design-doc/02 section 6.4). The
routes then show the state after the last command in the log. `restart_keeps_the_market` and
`restart_after_any_command` in `core/tests/test_api.cpp` prove this section.

- **Orders.** An order that rested before the restart keeps its `order_id` and its place in the
  queue. It fills, and a client can amend or cancel it, like any other order.
- **`GET /book`, `GET /position`, `GET /orders` and `GET /events`** give the same answers as
  without the restart.
- **`GET /trades`** gives the last trades in the event log (at most 100), so also trades from before
  the restart. The snapshot file holds no trades. Recovery reads the whole log in any case, so the
  trades cost no extra read, and it keeps only these 100.
- **The market data `sequence`** starts at the sequence of the last command in the log. The log does
  not hold the market data sequence. One diff covers one command or more, so this start is never
  below a number that a client received before the restart. After a restart the number can go up by
  more than 1. It never goes down: a client that kept a higher number would drop new diffs as old.
- **Diffs** from before the restart are gone, so each client starts again with a `snapshot`.
- **`GET /metrics`** takes `lob_last_sequence` and `lob_resting_orders` from the log. Its counters and
  its latency summaries start at zero.
- **`GET /replay`** starts with an empty list.
- A command can be in the log although its client got no answer (for example 504, or a lost
  connection). The routes show its effect.
- **Order commands** go on with the log's last sequence + 1. The `client_id` of each new order in the
  log stays used, also of an order that the core rejected (`orders_go_on_after_a_restart`). An order
  that a crash lost before it was in the log leaves its `client_id` free.

## Routing errors

```request
GET /orders/4
```

```response
405 Method Not Allowed
Allow: PATCH, DELETE
{"error": "method_not_allowed", "message": "the route does not take this method; see the Allow header"}
```

```request
GET /nope
```

```response
404 Not Found
{"error": "not_found", "message": "no such route"}
```

## WebSocket market data

The path is `/ws/`, with a WebSocket handshake of version 13 and no query parameters. Each message
is one JSON text frame. Prices are decimal strings, quantities lots. Market data is public, so there
is no login. But a page of another site gets no WebSocket (403 `forbidden_origin`, section Server):
one such page in a visitor's browser could take all 64 places.

**Server to client.** On connect, the server sends a `snapshot`: the whole book, best first on
each side, and the trade tape, as of market data sequence `sequence`. Then it sends one `diff`
per batch that changed the book or traded, with `sequence` one more than the message before.
In a diff, `levels` gives each changed level's new total (0 removes the level), and `trades` the
batch's trades in order. The server coalesces: a level changed several times in a batch appears
once. It sends the diffs of the last 50 milliseconds together, each one in its own frame. The server
keeps the last 256 diffs; a client further behind gets a new `snapshot` in place of the diffs it
missed. A client gets at most one `snapshot` a second. While it waits for one, it gets no diffs.

A snapshot, at this point of the examples (after the cancel):

```ws-snapshot
{"type": "snapshot", "symbol": "DEMO", "sequence": 6,
 "bids": [],
 "asks": [{"price": "100.05", "quantity": 2}],
 "trades": [
  {"price": "100.05", "quantity": 2, "aggressor_side": "buy"},
  {"price": "100.05", "quantity": 1, "aggressor_side": "buy"}]}
```

The last diff, from the cancel of order 4:

```ws-diff
{"type": "diff", "symbol": "DEMO", "sequence": 6,
 "levels": [{"side": "buy", "price": "100.01", "quantity": 0}],
 "trades": []}
```

**Client to server.** The only message is a resnapshot request. The server answers it with a
new `snapshot`. Any other message is refused.

```ws-request
{"type": "resnapshot"}
```

A client frame is a whole text message of at most 125 bytes, a ping, a pong or a close. A browser
sends nothing else for this contract.

**How a connection ends.** The server closes the WebSocket with one of these codes:

| Code | When |
|---|---|
| the client's code | the answer to a close from the client; 1000 if it gave none |
| 1001 | the core stops |
| 1002 | a frame that breaks the protocol, for example without a mask |
| 1003 | a binary frame |
| 1008 | a text that is no resnapshot request, or a message in parts |
| 1009 | a text frame over 125 bytes |

It closes without a code when the client does not read, so that one write cannot end within 10
seconds. It also closes without a code when the client sends nothing. The server sends a ping every
20 seconds, and each browser answers it without help from the page. After two pings without a sign of
the client, it closes instead of the third one: after 40 to 60 seconds of silence. After any end,
connect again: the first message is a `snapshot`.

**Stale.** The client (`lob::md::Client`, T16) is stale until its first snapshot. It applies a
diff only if its `sequence` is the client's sequence + 1. A diff at or below the client's
sequence is already in its state and is dropped. A diff above sequence + 1 is a gap: the client
marks itself stale, drops every diff, sends `{"type": "resnapshot"}` and shows the stale
indicator until the next snapshot, which replaces its state and clears stale.

## Paths other components use

The ops service talks to the core directly, so its paths have no `/api`:

| Part of the ops service | Routes of the core |
|---|---|
| The read tools (`ops/lob_ops/tools.py`) | `GET /book/{symbol}`, `GET /events`, `GET /replay`, `GET /benchmarks` |
| The run of an approved cancel (`ops/lob_ops/gateway.py`) | `DELETE /orders/{id}` |
| The orders of a person with a token (`ops/lob_ops/orders.py`) | `POST /orders`, `GET /orders`, `PATCH /orders/{id}`, `DELETE /orders/{id}`, `GET /position` |

The web pages use `/ws/`, and through Caddy, with `/api` in front, `GET /health`, `GET /metrics`, `GET /benchmarks`,
`GET /replay` and `POST /replay`. They send and read their orders only through the ops service (T37), and they never
use `/api/events`. Caddy passes `/api/metrics` on, because that text names no account and no order.
