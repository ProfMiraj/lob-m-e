# Ops service contract (T32, T36)

The HTTP interface of the ops service. It has three parts:

- **The login.** A token says who the person is, and which account belongs to this person.
- **The order routes** (section Order routes). A person with an account sends, reads, changes and
  cancels the orders of this account, and no other orders. Code: `ops/lob_ops/orders.py`.
- **The approval queue.** A person proposes an action, another person approves it, and the service sends
  it to the core as a normal client. Code: `ops/lob_ops/hitl.py`.

Only an order route and an approved action can change the book. Code of the routes:
`ops/lob_ops/service.py`.

**The page `/trade` uses the order routes, and `/ops` the approval queue** (T37). One login is good for both. The
core itself has no login: a client that reaches its port can still name every account
([api.md](api.md), Conventions), and there no person has a limit of their own.

**The examples are tests.** Each `request` block below runs in
`ops/tests/test_service.py::test_the_examples_of_the_contract`, in document order, against the real
service. "as alice" means that the request carries the token of alice. alice has account 2, bob has
account 9, and carol has no account. The core in that test is a stand-in that follows [api.md](api.md). In
it, order 1 of account 3 rests with 5 lots.

## Conventions

- **Paths.** The service listens on port 8000. Caddy sends `/ops-api/*`, `/api/orders`, `/api/orders/*` and
  `/api/position` to it without a change to the path. So the order routes start with `/api`, also at the
  service itself. The other paths under `/api/` are not for this service ([api.md](api.md), Conventions).
- **JSON.** Every answer is JSON, errors included. A request body is one JSON object of at most
  65536 bytes, and of at most 4096 bytes on an order route, as in the core. An unknown field, a missing field, a field that appears two times and a value of the
  wrong type are refused. So are `NaN`, `Infinity` and a number too large for a browser, such as `1e999`.
  `null` is a value only for `action`.
- **HTTP.** One request for each connection. A `POST` and a `PATCH` have a body, a `GET` and a `DELETE` have
  none. A `POST` and a `PATCH` need one `Content-Length`, also when the body is empty (`0`).
  `Transfer-Encoding` is refused. The service checks the token and the length before it
  reads the body.
- **Limits.** 10 seconds for the whole request to arrive, 128 KiB for request line, headers and body
  together, 32 open connections. Past the first two, the connection closes. On the order routes, 10 order
  commands in any second for each person (section Order routes).

## Who may do what

Every route but health needs `Authorization: Bearer <token>`. Each token belongs to one person, and
the name of the token is the actor in the audit log. No body field can name another actor. A token can have
one account. On the order routes, no field, parameter or header can name another account.

| Step | Who |
|---|---|
| Send an order. Read the open orders and the position of the own account. Change or cancel an own open order | every person with a token and an account |
| Propose, read, execute an approved proposal | every person with a token |
| Edit the action, reject | every person with a token |
| Approve | a person who did not propose it and did not edit it |

So an approval needs two people, and the queue needs at least two tokens. One token with an account is
enough to trade.

**An account belongs to one person for all time.** The core keeps the orders and the position of an account
over a restart ([api.md](api.md), After a restart). So a new owner of the number would get them. The service
refuses a setting where two people have one account. It cannot know who had a number before.

## Errors

```json
{"error": "<code>", "message": "<text>"}
```

| Status | `error` | When |
|---|---|---|
| 400 | `invalid_request` | The body, a field, a query parameter, the length or the HTTP itself is wrong. Nothing changed. |
| 400 | `unknown_field` | Order routes: the request names `account`, in the body or in the query. |
| 401 | `unauthorized` | No token, or a wrong one. |
| 403 | `no_account` | Order routes: the token is right, but this person has no account. |
| 404 | `unknown_order` | Order routes: this person has no open order with this id. |
| 404 | `unknown_proposal` | No proposal has this id. |
| 404 | `not_found` | No such route. |
| 405 | `method_not_allowed` | The route does not take this method. The `Allow` header lists the methods of the route. |
| 409 | `refused` | A rule of the queue. The message says which one. Nothing changed. |
| 409 | `owner_unknown` | Order routes: the account has more open orders than the core lists (1000), and the id is not in the list. So the owner check has no answer, and nothing was sent. |
| 413 | `body_too_large` | The body is over 65536 bytes, or over 4096 bytes on an order route. It was not read. |
| 429 | `rate_limited` | Order routes: this person sent more than 10 order commands in one second. The core got nothing for this one. Send it again a second later. The core has a 429 with the same code and another message: more than 50 order commands in this second, from all people and clients together. |
| 500 | `internal_error` | A fault, for example the audit log cannot be written. Before you repeat the step, read the proposal again. On an order route, read the open orders and the position, as after a 504. |
| 503 | `auth_not_configured` | No token is configured. Every route but health is closed. |
| 503 | `core_unavailable` | Queue: the events of the order could not be read from the core. Nothing was proposed. Without `order_id`, a proposal works while the core is down. Order routes: the service cannot connect to the core, or a read has no clear answer, also the read of the owner check. No command was sent. |
| 503 | `busy` | All 32 connections are in use. Nothing was sent. |
| 504 | `result_unknown` | Order routes: the command went out, but no clear answer of the core came back. It may have run, or it can still run. Before you repeat it, read the open orders and the position: an order that traded at once is not in the open orders. A new order with the same `client_id` never executes twice. |

A refusal by the core is not an error in the queue. It is the `result` of the execution, with status 200. On
an order route, it passes on with its own status and its own JSON, so there each error of
[api.md](api.md) is possible too.

## Routes

### GET /ops-api/health

Open. It says that the service answers, not that the core does.

```request
GET /ops-api/health
```

```response
200 OK
{"status": "ok"}
```

### GET /ops-api/me

The person of the token, and the account.

```request as alice
GET /ops-api/me
```

```response
200 OK
{"actor": "alice", "account": 2}
```

`account` is `null` for a person who has none:

```request as carol
GET /ops-api/me
```

```response
200 OK
{"actor": "carol", "account": null}
```

### POST /ops-api/proposals

| Field | Type | Values |
|---|---|---|
| `title` | string, required | 1 to 200 characters, not only white space |
| `summary` | string, required | 1 to 4000 characters, not only white space |
| `query` | string | 1 to 500 characters, not only white space. The service searches the documents with it, and cites up to 3 sections |
| `order_id` | integer | 0 to 9007199254740991. The service reads the newest 100 events of this order from the core. The core has only its last 10,000 records in memory, so an old order can show only its newest events, or none, and still rest |
| `action` | object or `null` | below. `null` or no field: an incident note, with nothing to send |

The one action is `cancel_order`, with exactly two integers: `order_id`, from 0 to 9007199254740991, and
`account`, from 0 to 9999, as in the core:

```request as alice
POST /ops-api/proposals
{"title": "Order 1 has no owner", "summary": "The client of account 3 is gone.", "order_id": 1,
 "action": {"name": "cancel_order", "args": {"order_id": 1, "account": 3}}}
```

```response
201 Created
{"id": "P1", "proposer": "alice", "title": "Order 1 has no owner",
 "summary": "The client of account 3 is gone. Evidence: 1 event(s) of order 1; docs: none. Retrieval below gate: verify by hand.",
 "given": {"title": "Order 1 has no owner", "summary": "The client of account 3 is gone."},
 "action": {"name": "cancel_order", "args": {"order_id": 1, "account": 3}},
 "evidence": {"citations": [], "low_confidence": true, "order_id": 1,
              "events": [{"record": 1, "sequence": 1, "type": "OrderAccepted", "order_id": 1, "account": 3,
                          "client_id": 1, "side": "buy", "order_type": "limit", "tif": "gtc", "price": "1.00", "quantity": 5}]},
 "state": "drafted", "approver": null, "editors": [], "result": null,
 "digest": "c52557e3a545da8a58b6a9e5e6dbeb7ae26918fe859bdc108ed1484e1c6780f8"}
```

The service adds the evidence line to the summary. If the model-backed drafter is on, a model writes
`title` and `summary` from the given ones and the evidence, and the summary says so. `given` always has the
`title` and the `summary` as the proposer wrote them, so show it when it differs. The answer can then
take about 25 seconds. `low_confidence` is true when the search did not find a good section, or when
there was no `query`: a person must then check the documents by hand. `digest` is the SHA-256 of the
action. It changes when the action changes.

`evidence.order_id` is the order that the events belong to, or `null` if no order was looked up. An edit
does not change the evidence. So compare it with `action.args.order_id`: if they differ, the evidence is
about another order than the action.

```request
POST /ops-api/proposals
{"title": "No token", "summary": "This is refused."}
```

```response
401 Unauthorized
{"error": "unauthorized", "message": "a valid bearer token is required"}
```

```request as alice
POST /ops-api/proposals
{"title": "Halt", "summary": "Not in the list.", "action": {"name": "halt", "args": {}}}
```

```response
400 Bad Request
{"error": "invalid_request", "message": "the action is not allowlisted; allowed: cancel_order"}
```

### POST /ops-api/proposals/{id}/decision

`approve` (boolean) and `digest` (string), both required. Send the `digest` of the proposal that the
person reads on the screen. If the action changed after that, the decision is refused. The proposer
cannot approve:

```request as alice
POST /ops-api/proposals/P1/decision
{"approve": true, "digest": "c52557e3a545da8a58b6a9e5e6dbeb7ae26918fe859bdc108ed1484e1c6780f8"}
```

```response
409 Conflict
{"error": "refused", "message": "approval needs a human who neither proposed nor edited it"}
```

And nothing runs before an approval:

```request as alice
POST /ops-api/proposals/P1/execute
```

```response
409 Conflict
{"error": "refused", "message": "only an approved proposal executes; this one is drafted"}
```

Another person approves:

```request as bob
POST /ops-api/proposals/P1/decision
{"approve": true, "digest": "c52557e3a545da8a58b6a9e5e6dbeb7ae26918fe859bdc108ed1484e1c6780f8"}
```

```response
200 OK
{"id": "P1", "proposer": "alice", "title": "Order 1 has no owner",
 "summary": "The client of account 3 is gone. Evidence: 1 event(s) of order 1; docs: none. Retrieval below gate: verify by hand.",
 "given": {"title": "Order 1 has no owner", "summary": "The client of account 3 is gone."},
 "action": {"name": "cancel_order", "args": {"order_id": 1, "account": 3}},
 "evidence": {"citations": [], "low_confidence": true, "order_id": 1,
              "events": [{"record": 1, "sequence": 1, "type": "OrderAccepted", "order_id": 1, "account": 3,
                          "client_id": 1, "side": "buy", "order_type": "limit", "tif": "gtc", "price": "1.00", "quantity": 5}]},
 "state": "approved", "approver": "bob", "editors": [], "result": null,
 "digest": "c52557e3a545da8a58b6a9e5e6dbeb7ae26918fe859bdc108ed1484e1c6780f8"}
```

### POST /ops-api/proposals/{id}/execute

No body, or `{}`. It sends an approved action to the core, one time. An approval is good for 15
minutes, also if the clock of the machine is set back. After that, execute is refused and the proposal
becomes `void`. The same happens at once if the clock is set back to a time before the approval.

```request as alice
POST /ops-api/proposals/P1/execute
```

```response
200 OK
{"proposal": {
  "id": "P1", "proposer": "alice", "title": "Order 1 has no owner",
  "summary": "The client of account 3 is gone. Evidence: 1 event(s) of order 1; docs: none. Retrieval below gate: verify by hand.",
  "given": {"title": "Order 1 has no owner", "summary": "The client of account 3 is gone."},
  "action": {"name": "cancel_order", "args": {"order_id": 1, "account": 3}},
  "evidence": {"citations": [], "low_confidence": true, "order_id": 1,
               "events": [{"record": 1, "sequence": 1, "type": "OrderAccepted", "order_id": 1, "account": 3,
                           "client_id": 1, "side": "buy", "order_type": "limit", "tif": "gtc", "price": "1.00", "quantity": 5}]},
  "state": "executed", "approver": "bob", "editors": [],
  "result": {"status": "accepted", "sequence": 2, "reports": [
    {"kind": "cancelled", "account": 3, "client_id": 1, "order_id": 1, "quantity": 5, "remaining": 0}]},
  "digest": "c52557e3a545da8a58b6a9e5e6dbeb7ae26918fe859bdc108ed1484e1c6780f8"},
 "result": {"status": "accepted", "sequence": 2, "reports": [
   {"kind": "cancelled", "account": 3, "client_id": 1, "order_id": 1, "quantity": 5, "remaining": 0}]}}
```

`result.status` is one of these. Only `accepted` means that the action happened.

| `status` | Meaning | Other fields |
|---|---|---|
| `accepted` | The core's report shows the cancel. | `sequence`, `reports` |
| `rejected` | The core, or its gateway, refused the command. Nothing changed. For example `unknown_order`: the order rests, but it is of another `account` than the action says ([example](#an-approved-cancel-with-a-wrong-account)). | `reason` (a code of [api.md](api.md)), `message`, and `sequence`, `reports` if the core logged it |
| `unknown` | No clear answer: no connection to the core, a timeout, a broken connection, a stop of the service, an answer that is not in the form of [api.md](api.md), or a refusal with a report that shows the cancel. The action may have run. | `reason`, `message`, sometimes `sequence` |
| `noted` | The proposal has no action. Nothing was sent. | |

### POST /ops-api/proposals/{id}/edit

`action` (object or `null`), required. Only a `drafted` proposal can change. The editor is added to
`editors` and cannot approve the proposal. A note that bob changes to a cancel:

```request as alice
POST /ops-api/proposals
{"title": "Order 1 again", "summary": "Check it."}
```

```response
201 Created
{"id": "P2", "proposer": "alice", "title": "Order 1 again",
 "summary": "Check it. Evidence: no order was looked up; docs: none. Retrieval below gate: verify by hand.",
 "given": {"title": "Order 1 again", "summary": "Check it."},
 "action": null, "evidence": {"citations": [], "low_confidence": true, "order_id": null, "events": []},
 "state": "drafted", "approver": null, "editors": [], "result": null,
 "digest": "74234e98afe7498fb5daf1f36ac2d78acc339464f950703b8c019892f982b90b"}
```

```request as bob
POST /ops-api/proposals/P2/edit
{"action": {"name": "cancel_order", "args": {"order_id": 1, "account": 3}}}
```

```response
200 OK
{"id": "P2", "proposer": "alice", "title": "Order 1 again",
 "summary": "Check it. Evidence: no order was looked up; docs: none. Retrieval below gate: verify by hand.",
 "given": {"title": "Order 1 again", "summary": "Check it."},
 "action": {"name": "cancel_order", "args": {"order_id": 1, "account": 3}},
 "evidence": {"citations": [], "low_confidence": true, "order_id": null, "events": []},
 "state": "drafted", "approver": null, "editors": ["bob"], "result": null,
 "digest": "c52557e3a545da8a58b6a9e5e6dbeb7ae26918fe859bdc108ed1484e1c6780f8"}
```

A decision with the digest from before the edit is refused:

```request as carol
POST /ops-api/proposals/P2/decision
{"approve": true, "digest": "74234e98afe7498fb5daf1f36ac2d78acc339464f950703b8c019892f982b90b"}
```

```response
409 Conflict
{"error": "refused", "message": "the proposal changed since it was read; read it again"}
```

### GET /ops-api/proposals

`actor` is the name of the caller's token. The list has the newest 200 proposals, newest first.

```request as carol
GET /ops-api/proposals
```

```response
200 OK
{"actor": "carol", "proposals": [
 {"id": "P2", "proposer": "alice", "title": "Order 1 again",
  "summary": "Check it. Evidence: no order was looked up; docs: none. Retrieval below gate: verify by hand.",
  "given": {"title": "Order 1 again", "summary": "Check it."},
  "action": {"name": "cancel_order", "args": {"order_id": 1, "account": 3}},
  "evidence": {"citations": [], "low_confidence": true, "order_id": null, "events": []},
  "state": "drafted", "approver": null, "editors": ["bob"], "result": null,
  "digest": "c52557e3a545da8a58b6a9e5e6dbeb7ae26918fe859bdc108ed1484e1c6780f8"},
 {"id": "P1", "proposer": "alice", "title": "Order 1 has no owner",
  "summary": "The client of account 3 is gone. Evidence: 1 event(s) of order 1; docs: none. Retrieval below gate: verify by hand.",
  "given": {"title": "Order 1 has no owner", "summary": "The client of account 3 is gone."},
  "action": {"name": "cancel_order", "args": {"order_id": 1, "account": 3}},
  "evidence": {"citations": [], "low_confidence": true, "order_id": 1,
               "events": [{"record": 1, "sequence": 1, "type": "OrderAccepted", "order_id": 1, "account": 3,
                           "client_id": 1, "side": "buy", "order_type": "limit", "tif": "gtc", "price": "1.00", "quantity": 5}]},
  "state": "executed", "approver": "bob", "editors": [],
  "result": {"status": "accepted", "sequence": 2, "reports": [
    {"kind": "cancelled", "account": 3, "client_id": 1, "order_id": 1, "quantity": 5, "remaining": 0}]},
  "digest": "c52557e3a545da8a58b6a9e5e6dbeb7ae26918fe859bdc108ed1484e1c6780f8"}]}
```

### GET /ops-api/audit?limit=

The last audit records, newest first. `limit` is 1 to 200, and 50 without it.

```request as carol
GET /ops-api/audit?limit=0
```

```response
400 Bad Request
{"error": "invalid_request", "message": "the only query parameter is limit, from 1 to 200"}
```

A record of the queue has `kind` = `hitl`, `ts`, `event`, `actor`, `proposal`, `action`, `approver`,
`state` and `outcome`, and fields that depend on the event. A call of a read tool has `ts`, `actor`,
`tool`, `args` and `outcome`, and `kind` and `event` are not there. A line that a crash cut shows as
`{"unreadable": "<its start>"}`.

| `event` | Written | `outcome` |
|---|---|---|
| `drafted`, `edited`, `approved`, `rejected` | before the change is kept | `ok`, `denied` with `error`, or `failed` if the change could not be recorded |
| `executing` | before the action is sent | `ok` or `failed` |
| `executed` | after the answer, with `result` | `ok`, `unknown`, or `denied` if nothing was sent |

The queue writes a record for every step that it refuses, such as an action that is not in the list. A request
that does not get to the queue has no record: a wrong token, or a body that is not in the form of the contract.
An order route has no record here too. The event log of the core is the record of an order, with the account but
without the name of the person.
An action with thousands of nested lists is a border case: how deep a body the service can read, and so record,
depends on the Python version. The answer is 400 in both cases.

A step that failed did not happen. Its `failed` line shows the `state`, `action` and `approver` that the step
tried to set, not the ones that the proposal has. It can follow an `ok` line of the same step. If the service
stops between the two, or the log takes no more lines, the `ok` line stands alone. So the queue tells the
state of a proposal, and the log tells who tried what. No action is sent without a line that the disk
confirmed.

**Each field has one type in every record**, also when somebody sent a value of another type:

| Field | Type |
|---|---|
| `ts` | number: seconds since 1970, UTC |
| `kind`, `event`, `actor`, `outcome`, `error`, `digest`, `seen` | string |
| `tool` | string, or `null` for a call that names no tool |
| `proposal`, `approver`, `state` | string or `null`. An unknown id in `proposal` is cut to 64 characters |
| `action` | object or `null`: the action of the proposal, as in the proposal |
| `attempted` | object or `null`: an action that was refused |
| `args`, `given`, `text`, `result` | object |
| `citations` | list of strings |
| `result_bytes` | integer |
| `unreadable` | string, alone in its record |

A line has at most 16 KiB. In a longer one, each field over 1 KiB shows only its start. A string then ends
with `... (<n> characters)`. An object is then `{"head": "<start of its JSON text>", "length": <n>}`. The
same object stands for a refused value that is not an object, with an empty `head` if the value has no
JSON text at all.

## States of a proposal

```text
drafted --approve--> approved --execute--> executed   (with a result)
   |                     |
   +--reject--> rejected +--expired or changed--> void
```

`rejected`, `executed` and `void` are final. To try again, a person makes a new proposal, and it needs
a new approval.

**An action is sent at most one time.** Execute does these steps in this order:

1. Write the audit line `executing`. If that fails, stop: nothing is sent.
2. Store the proposal as `executed`, with the result `unknown` and the reason `interrupted`. If that
   fails, stop: nothing is sent.
3. Send the command to the core, one time, and wait at most 5 seconds for the whole answer.
4. Store the real result, then write the audit line `executed`.

Two requests at the same time: the first one takes the approval in step 2, the second one gets 409.

If the service stops, the state after the next start depends on the step:

| Stop | State after the start | Was it sent? |
|---|---|---|
| before the end of step 2 | `approved`; it can still execute | no |
| after step 2, before step 4 stored the result | `executed`, result `unknown`, reason `interrupted` | maybe |
| after step 4 stored the result | `executed`, with the result | yes |

In the last two cases, the start writes the audit line `executed` if the queue does not know that it is
there. So a stop at the end of step 4 can leave the line two times, but never zero times. The service
never sends the action again by itself. A person looks at the order in the core and decides.

If the audit log fails after the send, the caller still gets the result, and the line is written at
the next execute or start. Until the log works again, no other action runs.

## Order routes

They need a token with an account. The service adds this account to the request, and the core decides the
rest: the fields, the price, the risk limits and the trades. So the fields and the answers are those of
[api.md](api.md), section Orders. Only `account` is not in the request.

| Request | What the service sends to the core, for alice |
|---|---|
| `GET /api/orders` | `GET /orders?account=2` |
| `GET /api/position` | `GET /position?account=2` |
| `POST /api/orders` | `POST /orders` with the same fields and `"account": 2` |
| `PATCH /api/orders/{id}` | the owner check, then `PATCH /orders/{id}` with the same fields and `"account": 2` |
| `DELETE /api/orders/{id}?symbol=` | the owner check, then `DELETE /orders/{id}?symbol=&account=2` |

The core gets a new request that the service builds from these parts. No header of the client goes to the
core, and no token.

**The owner check.** Before a cancel and an amend, the service reads the open orders of the account and looks for the
id. It sends the command only if the id is in this list, with the number from the list. An order can fill between the
check and the command. Then the refusal of the core passes on (422 `already_terminal`). An id never goes to another
account, so the check cannot let a command through for an order of another person. The core checks the account of the
order as well (T40). The service keeps its own check, because the core gives a stranger two answers: `unknown_order`
for an order that rests, and `already_terminal` for a finished one ([api.md](api.md), section Amend and cancel). Here
the answer is the same for both.

**The limit for each person.** A person can send at most 10 order commands in any second: `POST /api/orders`,
`PATCH` and `DELETE /api/orders/{id}`, all together. The next one gets 429 `rate_limited`, and the core gets nothing
for it, also not the read of the owner check. One second after the first of the ten, the next command passes. Two
people do not count for each other.

- Each command that passes the limit counts, whatever its answer is, for example 404 `unknown_order`. It counts
  before the core answers, so a slow core does not open the limit.
- These do not count: a read, each route under `/ops-api` (also an approved cancel), a request that the service refuses
  before it needs the core (400, 401, 403, 404 `not_found`, 405, 413), and a command that this limit refuses.
- A 429 can also come from the core, for more than 50 order commands in one second from all people and clients
  together. It passes on unchanged. The message tells which limit it was. Nothing happened in both cases.
- The number is a constant in the code (`MAX_COMMANDS`). The service keeps the times of the last 10 commands of each
  person in memory, so a restart starts at zero.

**What a status says about a command.**

| Status | Meaning |
|---|---|
| 200 | The core took the command. The body has the `sequence` and the `reports`. |
| 4xx, or 503 with an `error` | The command did nothing, and it will do nothing later. |
| 500, 504 or no answer | The result is not known. There is no answer when, for example, the service is killed after the send (`test_failures.py`). Before you repeat the command, read the open orders and the position: an order that traded at once is not in the open orders. A new order with the same `client_id` never executes twice. If the core has the first one, the second one gets 400 `duplicate_client_order_id`. The 504 `report_timeout` comes from the core, and `result_unknown` from the service. |

The page `/trade` keeps the client ids that it sent only until a reload. So find out what happened to an unknown order
before you reload the page. After a reload the form has a new client id, and to send the order again then makes a
second order.

A command goes to the core one time. The service never repeats it. If the core sends an answer that is not in the
form of [api.md](api.md), or a status that is not there, the answer to a command is a 504.

**Time.** The service waits 1 second for a connection to the core and 1 second for the answer to a read, and 3
seconds for each of the two for a command. So a read ends in about 2 seconds, a new order in about 6, and an amend or a
cancel in about 8, also when the core never answers.

### POST /api/orders

The fields of `POST /orders` in [api.md](api.md), without `account`:

```request as alice
POST /api/orders
{"symbol": "DEMO", "client_id": 1, "side": "buy", "type": "limit", "tif": "gtc", "price": "1.00", "quantity": 5}
```

```response
200 OK
{"sequence": 3, "reports": [
  {"kind": "accepted", "account": 2, "client_id": 1, "order_id": 2, "price": "1.00", "quantity": 5, "remaining": 5}]}
```

The account comes only from the token. A request that names one is refused, also with the own number:

```request as alice
POST /api/orders
{"symbol": "DEMO", "account": 2, "client_id": 2, "side": "buy", "type": "limit", "tif": "gtc", "price": "1.00",
 "quantity": 5}
```

```response
400 Bad Request
{"error": "unknown_field", "message": "the account comes from the token, so a request must not name one"}
```

carol has a token but no account:

```request as carol
POST /api/orders
{"symbol": "DEMO", "client_id": 1, "side": "buy", "type": "limit", "tif": "gtc", "price": "1.00", "quantity": 5}
```

```response
403 Forbidden
{"error": "no_account", "message": "this person has no account, so no orders and no position"}
```

### GET /api/orders

The open orders of the person, in the order of their ids: at most the newest 1000. `more` is true when there are
more. No query parameter.

```request as alice
GET /api/orders
```

```response
200 OK
{"account": 2, "orders": [
  {"order_id": 2, "client_id": 1, "side": "buy", "price": "1.00", "quantity": 5, "remaining": 5}], "more": false}
```

### GET /api/position

The position of the person in lots, from the trades: plus for long, minus for short. No query parameter.

```request as alice
GET /api/position
```

```response
200 OK
{"account": 2, "position": 0}
```

### PATCH /api/orders/{id}

The fields of `PATCH /orders/{id}` in [api.md](api.md), without `account`. `{id}` has 1 to 20 digits, `0` to `9`,
and nothing else. Order 2 is of alice, so bob cannot change it:

```request as bob
PATCH /api/orders/2
{"symbol": "DEMO", "price": "1.01", "quantity": 4}
```

```response
404 Not Found
{"error": "unknown_order", "message": "you have no open order with this id"}
```

This answer is the same for an order of another person, for a finished order and for an id that never existed.
So nobody can find out here which orders other people have. alice can change it:

```request as alice
PATCH /api/orders/2
{"symbol": "DEMO", "price": "1.01", "quantity": 4}
```

```response
200 OK
{"sequence": 4, "reports": [
  {"kind": "amended", "account": 2, "client_id": 1, "order_id": 2, "price": "1.01", "quantity": 4, "remaining": 4}]}
```

### An approved cancel with a wrong account

A cancel from the approval queue does not take the order routes, so only the core checks its account. Here order 2 is
of account 2, and carol proposes to cancel it for account 3:

```request as carol
POST /ops-api/proposals
{"title": "Stop order 2", "summary": "Account 3 asked for it.",
 "action": {"name": "cancel_order", "args": {"order_id": 2, "account": 3}}}
```

```response
201 Created
{"id": "P3", "proposer": "carol", "title": "Stop order 2",
 "summary": "Account 3 asked for it. Evidence: no order was looked up; docs: none. Retrieval below gate: verify by hand.",
 "given": {"title": "Stop order 2", "summary": "Account 3 asked for it."},
 "action": {"name": "cancel_order", "args": {"order_id": 2, "account": 3}},
 "evidence": {"citations": [], "low_confidence": true, "order_id": null, "events": []},
 "state": "drafted", "approver": null, "editors": [], "result": null,
 "digest": "5b448f83594dcddb58c0eb324bde8e3215326dc4db67a2043a7f1bc4f6fda2f2"}
```

```request as bob
POST /ops-api/proposals/P3/decision
{"approve": true, "digest": "5b448f83594dcddb58c0eb324bde8e3215326dc4db67a2043a7f1bc4f6fda2f2"}
```

```response
200 OK
{"id": "P3", "proposer": "carol", "title": "Stop order 2",
 "summary": "Account 3 asked for it. Evidence: no order was looked up; docs: none. Retrieval below gate: verify by hand.",
 "given": {"title": "Stop order 2", "summary": "Account 3 asked for it."},
 "action": {"name": "cancel_order", "args": {"order_id": 2, "account": 3}},
 "evidence": {"citations": [], "low_confidence": true, "order_id": null, "events": []},
 "state": "approved", "approver": "bob", "editors": [], "result": null,
 "digest": "5b448f83594dcddb58c0eb324bde8e3215326dc4db67a2043a7f1bc4f6fda2f2"}
```

The core refuses it. The report shows nothing of the order, and the order of alice still rests:

```request as bob
POST /ops-api/proposals/P3/execute
```

```response
200 OK
{"proposal": {
 "id": "P3", "proposer": "carol", "title": "Stop order 2",
  "summary": "Account 3 asked for it. Evidence: no order was looked up; docs: none. Retrieval below gate: verify by hand.",
  "given": {"title": "Stop order 2", "summary": "Account 3 asked for it."},
  "action": {"name": "cancel_order", "args": {"order_id": 2, "account": 3}},
  "evidence": {"citations": [], "low_confidence": true, "order_id": null, "events": []},
  "state": "executed", "approver": "bob", "editors": [],
  "result": {"status": "rejected", "reason": "unknown_order", "message": "rejected by the core; see reports", "sequence": 5,
             "reports": [{"kind": "rejected", "account": 3, "client_id": 0, "order_id": 2, "quantity": 0, "remaining": 0,
                          "reason": "unknown_order"}]},
  "digest": "5b448f83594dcddb58c0eb324bde8e3215326dc4db67a2043a7f1bc4f6fda2f2"},
 "result": {"status": "rejected", "reason": "unknown_order", "message": "rejected by the core; see reports", "sequence": 5,
            "reports": [{"kind": "rejected", "account": 3, "client_id": 0, "order_id": 2, "quantity": 0, "remaining": 0,
                         "reason": "unknown_order"}]}}
```

### DELETE /api/orders/{id}?symbol=

`symbol` is required, one time and with at most 64 characters. Another query parameter is refused.

```request as alice
DELETE /api/orders/2?symbol=DEMO
```

```response
200 OK
{"sequence": 6, "reports": [
  {"kind": "cancelled", "account": 2, "client_id": 1, "order_id": 2, "quantity": 4, "remaining": 0}]}
```

The order is finished now, so a second cancel finds no open order:

```request as alice
DELETE /api/orders/2?symbol=DEMO
```

```response
404 Not Found
{"error": "unknown_order", "message": "you have no open order with this id"}
```

## Settings

| Variable | Meaning |
|---|---|
| `LOB_OPS_TOKENS` | One entry for each person, with a comma between two: `name:token`, or `name:token:account` for a person who trades. A name is 1 to 32 of `a-z 0-9 . _ -`, and the first one is a letter or a digit. `llm`, `drafter`, `system`, `mcp-client` and `unknown` are reserved. A token has at least 32 characters of `A-Z a-z 0-9 . _ ~ + / = -`. An account is a whole number from 0 to 9999, and it belongs to one person (`7` and `07` are the same account). Empty: the service is closed. A mistake stops the start with the number of the bad entry. A token must be random: make it with `openssl rand -hex 32`. |
| `LOB_OPS_DB` | The file of the queue. Required. |
| `LOB_OPS_AUDIT_LOG` | The audit log, default `ops-audit.log`. It must be another file than the queue. |
| `LOB_OPS_LISTEN` | `host:port`, default `127.0.0.1:8000`. The host is required: `:8000` stops the start. For every IPv4 address, write `0.0.0.0:8000`. |
| `LOB_CORE_URL` | The core, default `http://core:8080`. White space, a control character or a host name in a wrong form (`a..b`, or a part of more than 63 characters) stops the start. A line end after the URL does not. |
| `ANTHROPIC_API_KEY`, `LOB_OPS_LLM_DAILY_CALLS` | Optional: a model writes title and summary. Off without the key. At most 20 calls for each UTC day, or the number that you set, up to 9999. See [ops/README.md](../ops/README.md). |
| `LOB_OPS_SYMBOL` | The instrument of every approved cancel, default `DEMO`. The order routes do not use it: there, the request names the instrument. The core has one instrument for each process, and an action names only the order id. An empty value, or one of only white space, stops the start. But the start does not ask the core: with an instrument that the core does not have, the service starts, and each approved cancel is `rejected` with `invalid_instrument`. |

A setting in a wrong form stops the start. The start does not ask the core, so a wrong address or an instrument that
the core does not have does not stop it. The error says what is wrong and never shows the value.

Only the user that runs the service can read the queue and the audit log. The service sets this for the files
that it makes, not for files that are already there.

## Decisions

- **SQLite for the queue.** It is in the Python standard library, a commit is atomic and on disk when it
  returns, and it locks the file, so a second service cannot start on the same queue. A JSON file would
  need our own temporary file, rename, fsync and lock.
- **`http.server` of the standard library, with our own limits.** A web framework would be the first
  dependency of the ops layer. The price is one thread for each connection, and 32 connections for all people
  together, the ones who trade and the ones who approve. The [report](benchmarks/2026-12-25-order-path.md)
  has the cost of this way for one command, and one load in the containers: 20 people with an open trade page and one
  person with 10 orders a second. The highest number of orders a second is not measured.
- **The audit log stays a separate file that only grows.** The MCP read tools write to it too. It is
  written before the queue, so it can hold a step that a crash then stopped, but no change happens without
  its line.
- **Tokens from the environment.** The service keeps only their SHA-256. To remove a person, change the
  setting and restart. The open orders of this person stay in the core until somebody cancels them, for example
  with an approved cancel. Do not give the account to another person.
- **The page holds the token, in the memory of the tab** (T37). It sends the token in the header `Authorization`, which a
  browser never adds by itself. So a page of another site cannot send an order for the visitor, although this service
  does not look at `Origin`. A cookie does not protect in this way: never replace the token with a cookie without a
  protection against CSRF. The stronger form of this pattern keeps the token out of the browser (RFC 10017, section
  6.1). Our page does not have that protection: a script that gets into the page can use the token.
- **Order routes in a file of their own.** They use neither the queue nor its audit log. So an order goes through
  while a step of the queue is stuck, and while the audit log cannot be written.

## Limits

- **Who holds a token can trade for its account.** The tokens are in a setting of the service. There is no sign-up
  page, no password and no expiry, and a change needs a restart.
- **Each token also opens the approval queue,** also the token of a person without an account. With a proposal that
  has an `order_id`, a person can read the newest events of every order: the account, the side, the price and the
  quantity, also for an order of another person. So only the order routes keep the orders of other people closed.
- **The login protects only the routes of this service.** The core has no login. A program that reaches the port of the
  core can still send, change and cancel orders for every account. In the containers, no port of the core is published,
  and Caddy passes no order route to the core. Without the containers, each program on the same machine can do it.
- When this service is down, nobody can trade on the pages. Matching and market data go on.
- **Only the order commands have a limit for each person.** So these stay open:
  - Five people at full speed use up the 50 order commands a second of the core. Then each other person gets the 429 of
    the core.
  - One person can still fill the list of open orders of the core (100,000 for all together), only more slowly: in
    about 2.8 hours at 10 a second, and not in 33 minutes at 50. Then nobody else can rest an order.
  - One person can hold all 32 connections of this service, with large answers that this person does not read: each one
    keeps its place for 10 seconds. A client without a token can do it too, with requests that do not arrive whole. Caddy
    has a setting to collect a body first (`request_buffers`, 4 KiB on the order routes and 64 KiB on `/ops-api/*`, as
    the largest body here). By its documentation and its source, such a request then waits in Caddy, so through Caddy
    this needs a token, and the operator gives each token by hand. No test shows the effect. Without Caddy, each program
    on the same machine can do it. A limit on connections for each person would not stop a client without a token, so
    there is none (decided in #85).
- The core tells the owner of a resting order nothing when it trades. `GET /api/orders` and `GET /api/position` show it.
- The times of the order routes do not include the search for the address of the core by its name. If the name has more
  than one address, the time for a connection counts for each one.
- An approved cancel can name an order of every account. No person can do that on the order routes. For the core it
  is a normal command, and there is no override. The approval also adds no check: for a cancel, the core checks only
  that the order still rests and is of the account in the action. So the two people are the check that the cancel is a
  good one.
- A reject by the core uses up the approval, also when the core was only busy: `rate_limited` (over 50 order
  commands a second from all clients together), `overload` and `too_many_connections`. Nothing happened. To try
  again, propose the action again and get a new approval. An approved cancel does not count in the 10 of any person,
  but it counts in the 50 of the core.
- To remove the token of a person does not take back what they approved. Such an approval stays good for the
  rest of its 15 minutes. To stop it earlier, stop the service for that time.
- The tests in `ops/` use a stand-in core. Three tests, which `ctest` runs, use a real `lob_core`. In `test_stack.py`, a person
  sends, amends and cancels an order, another person can neither see nor change it, and one approved cancel runs.
  `test_attacks.py` attacks the order routes, and after each attack the core has no new command. `test_failures.py` kills this
  service and the core while orders flow, and then compares each answer with the event log. The
  end-to-end test also runs against a real `lob_core` when `LOB_TEST_CORE_URL` names one, and then compares the answers
  of the two. Two of its tests need a fault in the core, so they run with the stand-in only.
- A token must be random: make it with `openssl rand -hex 32`, never from a word, a name or a date. The
  service can check only its length and its characters. There is no expiry and no lock after wrong tokens, so a token
  that a person can guess is a token that a program can try. With a guessed token, a program can trade for the account of
  this person, and it can read and use the approval queue.
- Wrong tokens and broken connections give one log line a minute with their counts, without an address. An
  open route must not let a stranger fill the disk. A wrong token is not in the audit log.
- A restored backup brings back an older queue. An approval in it is still good until 15 minutes after it
  was given, also if its action was sent after the backup.
- After a restart, only the clock of the machine tells the age of an approval. If it was set back in the
  meantime, the approval is good for that much longer. If the approval is then in the future, it is refused.
- No test cuts the power of a disk. The tests stop and kill the process.
- One person with two tokens can approve their own proposal. The person who hands out the tokens must
  prevent that.
