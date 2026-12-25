# Ops service contract (T32)

The HTTP interface of the approval queue: a person proposes an action, another person approves it,
and the service sends it to the core as a normal client. Code: `ops/lob_ops/service.py`. Nothing
here can change the book in another way.

**The examples are tests.** Each `request` block below runs in
`ops/tests/test_service.py::test_the_examples_of_the_contract`, in document order, against the real
service. "as alice" means that the request carries the token of alice. The core in that test is a
stand-in that follows [api.md](api.md). In it, order 1 of account 3 rests with 5 lots.

## Conventions

- **Paths.** The service listens on port 8000. Caddy sends `/ops-api/*` to it without a change to
  the path.
- **JSON.** Every answer is JSON, errors included. A request body is one JSON object of at most
  65536 bytes. An unknown field, a missing field, a field that appears two times and a value of the
  wrong type are refused. So are `NaN`, `Infinity` and a number too large for a browser, such as `1e999`.
  `null` is a value only for `action`.
- **HTTP.** One request for each connection. A POST needs one `Content-Length`, also when it has no
  body (`0`). `Transfer-Encoding` is refused. The service checks the token and the length before it
  reads the body.
- **Limits.** 10 seconds for the whole request to arrive, 128 KiB for request line, headers and body
  together, 32 open connections. Past the first two, the connection closes.

## Who may do what

Every route but health needs `Authorization: Bearer <token>`. Each token belongs to one person, and
the name of the token is the actor in the audit log. No body field can name another actor.

| Step | Who |
|---|---|
| Propose, read, execute an approved proposal | every person with a token |
| Edit the action, reject | every person with a token |
| Approve | a person who did not propose it and did not edit it |

So an approval needs two people, and the service needs at least two tokens to be useful.

## Errors

```json
{"error": "<code>", "message": "<text>"}
```

| Status | `error` | When |
|---|---|---|
| 400 | `invalid_request` | The body, a field, a query parameter, the length or the HTTP itself is wrong. Nothing changed. |
| 401 | `unauthorized` | No token, or a wrong one. |
| 404 | `unknown_proposal` | No proposal has this id. |
| 404 | `not_found` | No such route. |
| 405 | `method_not_allowed` | The route does not take this method. The `Allow` header lists the methods of the route. |
| 409 | `refused` | A rule of the queue. The message says which one. Nothing changed. |
| 413 | `body_too_large` | The body is over 65536 bytes. It was not read. |
| 500 | `internal_error` | A fault, for example the audit log cannot be written. Read the proposal again before you repeat the step. |
| 503 | `auth_not_configured` | No token is configured. Every route but health is closed. |
| 503 | `core_unavailable` | The events of the order could not be read from the core. Nothing was proposed. Without `order_id`, a proposal works while the core is down. |
| 503 | `busy` | All 32 connections are in use. |

A refusal by the core is not an error here. It is the `result` of the execution, with status 200.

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
| `rejected` | The core, or its gateway, refused the command. Nothing changed. | `reason` (a code of [api.md](api.md)), `message`, and `sequence`, `reports` if the core logged it |
| `unknown` | No clear answer: no connection to the core, a timeout, a broken connection, a stop of the service, an answer that is not in the form of [api.md](api.md), or a refusal with a report that shows the cancel. The action may have run. Also: the order belongs to another `account` than the action says. The core has no owner check yet, so it cancels the order, and its answer (`http_200`) has no report. | `reason`, `message`, sometimes `sequence` |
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

## Settings

| Variable | Meaning |
|---|---|
| `LOB_OPS_TOKENS` | `name:token,name:token`. A name is 1 to 32 of `a-z 0-9 . _ -`, and the first one is a letter or a digit. `llm`, `drafter`, `system`, `mcp-client` and `unknown` are reserved. A token has at least 32 characters of `A-Z a-z 0-9 . _ ~ + / = -`. Empty: the service is closed. A mistake stops the start with the number of the bad entry. A token must be random: make it with `openssl rand -hex 32`. |
| `LOB_OPS_DB` | The file of the queue. Required. |
| `LOB_OPS_AUDIT_LOG` | The audit log, default `ops-audit.log`. It must be another file than the queue. |
| `LOB_OPS_LISTEN` | `host:port`, default `127.0.0.1:8000`. The host is required: `:8000` stops the start. For every IPv4 address, write `0.0.0.0:8000`. |
| `LOB_CORE_URL` | The core, default `http://core:8080`. White space or a control character in it stops the start. A line end after it does not. |
| `ANTHROPIC_API_KEY`, `LOB_OPS_LLM_DAILY_CALLS` | Optional: a model writes title and summary. Off without the key. At most 20 calls for each UTC day, or the number that you set, up to 9999. See [ops/README.md](../ops/README.md). |
| `LOB_OPS_SYMBOL` | The instrument of every cancel, default `DEMO`. The core has one instrument for each process, and an action names only the order id. An empty value, or one of only white space, stops the start. But the start does not ask the core: with an instrument that the core does not have, the service starts, and each approved cancel is `rejected` with `invalid_instrument`. |

A wrong setting stops the start, except an instrument that the core does not have. The error says what is wrong and never shows the value.

Only the user that runs the service can read the queue and the audit log. The service sets this for the files
that it makes, not for files that are already there.

## Decisions

- **SQLite for the queue.** It is in the Python standard library, a commit is atomic and on disk when it
  returns, and it locks the file, so a second service cannot start on the same queue. A JSON file would
  need our own temporary file, rename, fsync and lock.
- **`http.server` of the standard library, with our own limits.** Two or three people use this service
  behind Caddy. A web framework would be the first dependency of the ops layer.
- **The audit log stays a separate file that only grows.** The MCP read tools write to it too. It is
  written before the queue, so it can hold a step that a crash then stopped, but no change happens without
  its line.
- **Tokens from the environment.** The service keeps only their SHA-256. To remove a person, change the
  setting and restart.

## Limits

- An approval gives no right that a client does not have, and there is no override. It also adds no check:
  for a cancel, the core checks only that the order exists and still rests. So the two people are the check
  that the cancel is a good one.
- A reject by the core uses up the approval, also when the core was only busy: `rate_limited` (over 50 order
  commands a second from all clients together), `overload` and `too_many_connections`. Nothing happened. To try
  again, propose the action again and get a new approval.
- To remove the token of a person does not take back what they approved. Such an approval stays good for the
  rest of its 15 minutes. To stop it earlier, stop the service for that time.
- The tests in `ops/` use a stand-in core. `test_stack.py`, which `ctest` runs, sends one approved cancel to a real
  `lob_core`. The end-to-end test also runs against a real `lob_core` when
  `LOB_TEST_CORE_URL` names one, and then compares the answers of the two. Two of its tests need a fault in
  the core, so they run with the stand-in only.
- A token must be random: make it with `openssl rand -hex 32`, never from a word, a name or a date. The
  service can check only its length and its characters. There is no login page, no expiry and no lock after
  wrong tokens, so a token that a person can guess is a token that a program can try.
- Wrong tokens and broken connections give one log line a minute with their counts, without an address. An
  open route must not let a stranger fill the disk. A wrong token is not in the audit log.
- A restored backup brings back an older queue. An approval in it is still good until 15 minutes after it
  was given, also if its action was sent after the backup.
- After a restart, only the clock of the machine tells the age of an approval. If it was set back in the
  meantime, the approval is good for that much longer. If the approval is then in the future, it is refused.
- No test cuts the power of a disk. The tests stop and kill the process.
- One person with two tokens can approve their own proposal. The person who hands out the tokens must
  prevent that.
