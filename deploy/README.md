# Deploy

Docker Compose + Caddy (T25). Oracle VM, backups and restore come with T26. £0 guardrails: self-hosted only, capped resources, VM disposable, backups off-box.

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

## Kafka (off by default)

`docker compose --profile kafka up -d`. Downstream only (T29).
