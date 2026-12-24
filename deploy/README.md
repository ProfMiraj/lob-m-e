# Deploy

Docker Compose + Caddy (T25). The Oracle Always Free VM, backups, restore and VM-loss recovery: [ORACLE.md](ORACLE.md) (T26). £0 guardrails: self-hosted only, capped resources, VM disposable, backups off-box.

| Service | What runs today | Health check |
|---|---|---|
| `caddy` | HTTPS reverse proxy: `/api/*` and `/ws/*` to core:8080, `/ops-api/*` to ops:8000, the rest to frontend:80 | Caddy admin API answers inside the container |
| `frontend` | nginx serving the Vite build of `frontend/` (multi-stage `frontend/Dockerfile`) | `GET /` on port 80 |
| `core` | placeholder until T15/T17; event log and snapshot volumes mounted | volumes writable (T17: `GET /health`) |
| `ops` | placeholder until T30; audit log volume mounted | `lob_ops` imports (T30: own health route) |
| `kafka` | off; profile `kafka` only (T29) | none yet |

## Run locally

Needs Docker with Compose v2. Ports 80 and 443 must be free.

```bash
cd deploy
docker compose config --quiet
docker compose --profile kafka config --format json | python3 check_caps.py
docker compose up -d --build --wait
docker compose ps
```

`--wait` returns only when every service is healthy. `check_caps.py` fails if the caps of all services, Kafka included, exceed 2 OCPU / 12 GiB, or if a service has no cap.

Caddy serves `https://localhost` with a certificate from its own local CA. To make curl trust it:

```bash
docker compose cp caddy:/data/caddy/pki/authorities/local/root.crt /tmp/caddy-root.crt
curl --cacert /tmp/caddy-root.crt https://localhost/
```

The CI workflow `.github/workflows/compose.yml` runs these same steps on every PR and every push to `main`.

## Real domain

1. Point the domain's DNS A record at the VM. Open ports 80 and 443.
2. `cp .env.example .env` and set `LOB_DOMAIN` in `.env` to the domain. `.env` is git-ignored; no secret belongs in it or in the template.
3. `docker compose up -d --build --wait`. Caddy gets a Let's Encrypt certificate for the domain.

## Stop

`docker compose down` stops the stack and keeps the volumes. `docker compose down -v` also deletes the volumes: the event log, the snapshots and the ops audit log are lost.

## Back up and restore

```bash
./backup.sh /path/outside/the/project      # writes a new set <dir>/<UTC stamp>/
docker compose down -v                     # only on purpose: deletes the volumes
./restore.sh /path/outside/the/project/<UTC stamp>
docker compose up -d --wait
```

`restore.sh` refuses a set with a bad checksum, a stack that still has containers, and volumes that hold data. The off-box target, the schedule and the drill: [ORACLE.md](ORACLE.md), section 7. CI runs the whole drill on arm64 (`restore-drill` in `.github/workflows/compose.yml`), with Caddy on 8080/8443 through `docker-compose.ci.yml`.

## Kafka (off by default)

`docker compose --profile kafka up -d` starts two extra services (T29):

- `kafka`: one KRaft broker. 512 MiB heap, 0.4 CPU / 1 GiB cap, one partition, retention 24 h or 1 GiB per partition, whichever comes first.
- `kafka-publisher`: `python -m lob_ops.kafka_publisher`. It reads the event log volume **read-only**, publishes each record to topic `lob.events` (key = symbol, value = the raw log payload, headers `record`, `type`, `sequence`) and moves its checkpoint (`kafka-publisher-state` volume) only after Kafka acknowledges a batch. 0.1 CPU / 128 MiB cap.

Kafka is downstream only. The core never connects to it, so Kafka down or absent cannot affect matching. While Kafka is down, the publisher's lag grows; when it returns, the publisher catches up from the log. Delivery is at least once, so consumers dedupe on (symbol, record). Lag and state are on the publisher's `:9101/metrics` (inside the compose network only):

```bash
docker compose exec kafka-publisher python -c "import urllib.request; print(urllib.request.urlopen('http://127.0.0.1:9101/metrics').read().decode())"
```

`lob_kafka_publisher_lag_records` is records in the log not yet acknowledged by Kafka; `lob_kafka_publisher_kafka_up` is 0 after a failed publish. The CI job `kafka profile, outage and catch-up` in `.github/workflows/compose.yml` runs this drill: publish, stop Kafka, append, restart, catch up, check topic offsets.

£0 guardrails: self-hosted, off by default, capped CPU/memory/heap, and retention bounded by time and size. Turn the profile off (`docker compose --profile kafka stop kafka kafka-publisher`) before cutting core resources if the VM is tight.
