# Deploy

Docker Compose + Caddy (T25). The Oracle Always Free VM, backups, restore and VM-loss recovery: [ORACLE.md](ORACLE.md) (T26). £0 guardrails: self-hosted only, capped resources, VM disposable, backups off-box.

| Service | What runs today | Health check |
|---|---|---|
| `caddy` | HTTPS reverse proxy: `/api/orders`, `/api/orders/*`, `/api/position` and `/ops-api/*` to ops:8000. `/ws/*` to core:8080, always as `/ws/`, and `/api/health`, `/api/book/*`, `/api/trades`, `/api/metrics`, `/api/benchmarks` and `/api/replay` too, without `/api`. All other paths under `/api/` are 404, also `/api/events`: it names the accounts of all clients. The rest to frontend:80. Each answer has `Content-Security-Policy`, `Referrer-Policy` and `X-Content-Type-Options` | Caddy admin API answers inside the container. In CI: the core and the ops service answer through Caddy, one order with a token goes through and rests in the book, an order without a token gets 401, other spellings of the order routes do not reach the core, and a page has the three headers (`docker-compose.ci.yml`) |
| `frontend` | nginx serving the Vite build of `frontend/` (multi-stage `frontend/Dockerfile`). It reaches no other container but Caddy, and not the internet. It writes no access line | `GET /` on port 80. In CI also: it does not reach the core |
| `core` | `lob_core` on port 8080 (T17), built in `core/Dockerfile`; event log and snapshots on volumes | `GET /health`, asked by `lob_core --probe` |
| `ops` | the orders of the pages (T36, T37) and the approval queue (T32) on port 8000; closed until it has tokens; queue and audit log on a volume | `GET /ops-api/health` |
| `kafka` | off; profile `kafka` only (T29) | none yet |

## Run locally

Needs Docker with Compose 2.17 or later: an older one refuses the file with `additional_contexts is not allowed` (`docker compose version` prints yours). Ports 80 and 443 must be free. Only this machine can reach them, see "Real domain".

```bash
cd deploy
docker compose config --quiet
docker compose --profile kafka config --format json | python3 check_caps.py
docker compose up -d --build --wait
docker compose ps
```

`--wait` returns only when every service is healthy. `check_caps.py` fails if the caps of all services, Kafka included, exceed 2 OCPU / 12 GiB, if a service has no cap, or if the log of a service has no size limit.

Caddy serves `https://localhost` with a certificate from its own local CA. To make curl trust it:

```bash
docker compose cp caddy:/data/caddy/pki/authorities/local/root.crt /tmp/caddy-root.crt
curl --cacert /tmp/caddy-root.crt https://localhost/
curl --cacert /tmp/caddy-root.crt https://localhost/api/health   # the core: {"status":"ok",...}
```

The CI workflow `.github/workflows/compose.yml` runs these same steps on every PR and every push to `main`.

## Real domain

1. Point the domain's DNS A record at the VM. Open ports 80 and 443.
2. `cp .env.example .env`. `.env` is git-ignored. It can hold secrets (below), so give it mode 600. The template never holds one. Set two variables in it:
   - `LOB_DOMAIN`: the domain, as one plain host name, for example `lob.example.org`. No `https://`, no port, no list and no dot at the end: the core does not start with such a value, and `docker compose logs core` says so. Caddy serves this name. The core gives live data and a replay only to the pages of this name and of `localhost`.
   - `LOB_PUBLISH_ADDRESS=0.0.0.0`: the address of the VM where Caddy listens. Without it, Caddy listens on `127.0.0.1` only, and no other machine reaches the stack.
3. `docker compose up -d --build --wait`. Caddy gets a Let's Encrypt certificate for the domain. It also tells browsers to use only HTTPS for this name for one year (`Strict-Transport-Security`). It never does that for `localhost`.

Everybody who reaches the site can read the market data and start a replay. To trade, a person needs a token with an account ([below](#people-who-use-the-approval-queue)). The limits and their effect are in design-doc/02, section 7.2.

## The core container

- **User.** `lob_core` runs as the user 10001, without capabilities. The log, its lock file and the snapshots have the mode 0600, so only this user and root read them. `backup.sh` and `restore.sh` run in the image of the core as the same user. `kafka-publisher` runs as root and mounts the log read-only. If the core does not start and its log says `Permission denied` or `cannot open event log`, the volumes belong to another user, for example from an older image that ran as root. [crash-recovery.md](../docs/runbooks/crash-recovery.md), section "In the compose project", has the repair, which nobody ran yet.
- **Address.** It listens on 8080 inside the compose network. No port of it is published.
- **Benchmarks.** The image has the folder `docs/benchmarks/`, and `GET /benchmarks` gives its `summary.json`. A new file needs a new image.
- **Stop.** `docker compose stop core` ends the running requests, writes the log and takes at most about 4 seconds. Docker kills the core after 30 seconds. That can happen while it reads a long log at its start, and it loses nothing.
- **Start.** The core reads the whole log before it answers: about 2 seconds for each million orders. If it refuses to start, Docker starts it again and again. `docker compose logs core` has the reason, and [crash-recovery.md](../docs/runbooks/crash-recovery.md) says what to do.
- **Check of the log.** `docker compose exec core lob_replay /data/event-log/DEMO.log` replays it from the first record and prints the state hash.

## People who use the approval queue

The ops service is closed until `LOB_OPS_TOKENS` is set in `.env`. While it is empty, **nobody can trade on the pages** and nobody can approve, but the pages still show the market data. This setting has the people who trade and the people who approve. An approval needs two people, so it needs two tokens or more:

1. Make one token for each person: `openssl rand -hex 32`.
2. Set `LOB_OPS_TOKENS=alice:<token>:2,bob:<token>` in `.env`. The name goes into the audit log. The number is the account of a person who trades, from 0 to 9999, and no two people can have the same one. A person without a number can use the approval queue, but cannot trade.
3. `docker compose up -d ops`. A mistake in the setting stops the service: `docker compose logs ops` shows the number of the bad entry, never the token.
4. Give each person their own token. The person enters it on `/trade` or on `/ops`, one time for both, and again after a reload of the page.

**To give an account to a person who has none,** add `:` and the number after the token of this person, and do step 3 again. The token stays the same. A person who is logged in at that moment logs out and in again.

**An account belongs to one person for all time.** The core keeps its orders and its position over a restart, so do not give the number to another person later.

**The way back to an older version.** An ops service from before the order routes (T36) does not start with an account in the setting. Take the accounts out of the line first.

To remove a person or to change a token, change the line and do step 3 again. What a removed person approved less than 15 minutes ago can still run. The open orders of an account without a person stay in the book and can still trade. They stay until two people cancel them in the approval queue, one order at a time. `docker compose config` prints the tokens, so do not share its output. The model-backed drafter is off until `ANTHROPIC_API_KEY` is set, and it costs money. The contract is in [docs/ops-api.md](../docs/ops-api.md).

## Stop

`docker compose down` stops the stack and keeps the volumes. `docker compose down -v` also deletes the volumes: the event log, the snapshots, the approval queue and the ops audit log are lost.

## Back up and restore

```bash
./backup.sh /path/outside/the/project      # writes a new set <dir>/<UTC stamp>/
docker compose down -v                     # only on purpose: deletes the volumes
./restore.sh /path/outside/the/project/<UTC stamp>
docker compose up -d --wait
```

`backup.sh` pauses the core and the ops service, copies their volumes and lets them go on. So the event log and the snapshots are from one moment, although the core writes all the time. A request that arrives in this pause waits. Every order that a client had an answer for before the pause is in the set. The lock file of the log is not in it.

`restore.sh` refuses a set with a bad checksum, a stack that still has containers, and volumes that hold data. The off-box target, the schedule and the drill: [ORACLE.md](ORACLE.md), section 7. CI runs the whole drill on arm64 (`restore-drill` in `.github/workflows/compose.yml`), with Caddy on 8080/8443 through `docker-compose.ci.yml`.

## Kafka (off by default)

`docker compose --profile kafka up -d` starts two extra services (T29):

- `kafka`: one KRaft broker. 512 MiB heap, 0.4 CPU / 1 GiB cap, one partition, retention 24 h or 1 GiB per partition, whichever comes first.
- `kafka-publisher`: `python -m lob_ops.kafka_publisher`. It reads the event log volume **read-only**, publishes each record to topic `lob.events` (key = symbol, value = the raw log payload, headers `record`, `type`, `sequence`) and moves its checkpoint (`kafka-publisher-state` volume) only after Kafka acknowledges a batch. 0.1 CPU / 128 MiB cap.

Kafka is downstream only. The core never connects to it, so Kafka down or absent cannot affect matching. Kafka and the publisher sit on their own `internal` network (`kafka`): no other service reaches the broker and neither has a route out. While Kafka is down, the publisher's lag grows; when it returns, the publisher catches up from the log. Delivery is at least once: one failed publish can land up to one batch (100 records) twice, and a retry can land after later records. Consumers dedupe on (symbol, record) and order by the `record` header, not by topic offset.

The publisher applies the core's own reading rules (T09): a frame must pass its CRC, carry format version 1 and event schema 2, and follow the previous record (record number + 1; sequence equal or + 1, starting at 1). A torn frame at the end of the file is waited on. A corrupt frame stops the file. An out-of-order record, or a file that no longer holds the last published frame where the checkpoint says it ends (truncated, rewritten or replaced), marks the file `out_of_order` or `diverged` in the checkpoint, and the publisher skips it from then on, even after a restart, so it never skips or misorders records silently. To reset a file after checking it, stop the publisher, delete that file's entry from `/state/checkpoint.json` in the `kafka-publisher-state` volume and start it: the file is republished from record 1.

The publisher reads what is in the file, so it can publish a frame before the core's group commit has fsynced it. After a host crash the core may restart without those frames, and the file then reads `diverged`. A durable watermark from the core (publish only up to the last fsynced byte) is a follow-up for the core's writer (T12/T15). Lag and state are on the publisher's `:9101/metrics` (inside the compose network only):

```bash
docker compose exec kafka-publisher python -c "import urllib.request; print(urllib.request.urlopen('http://127.0.0.1:9101/metrics').read().decode())"
```

`lob_kafka_publisher_lag_bytes` is bytes of the log not yet acknowledged by Kafka; the `status` label is `clean`, `partial`, `corrupt`, `out_of_order`, `diverged` or `not_a_log`; `lob_kafka_publisher_kafka_up` is 0 after a failed publish. The publisher reads the log in 1 MiB windows from its checkpoint, so its memory does not grow with the log. The CI job `kafka profile, outage and catch-up` in `.github/workflows/compose.yml` runs this drill: publish, stop Kafka, append, restart, catch up, check topic offsets.

£0 guardrails: self-hosted, off by default, capped CPU/memory/heap, and retention bounded by time and size. Turn the profile off (`docker compose --profile kafka stop kafka kafka-publisher`) before cutting core resources if the VM is tight.
