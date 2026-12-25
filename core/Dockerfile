# lob_core (T17), with lob_replay for the runbook (docs/runbooks/crash-recovery.md).
FROM debian:trixie-20261218-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979 AS base

FROM base AS build
RUN apt-get update && apt-get install -y --no-install-recommends cmake g++ make
WORKDIR /src
COPY . .
RUN cmake -S . -B /build && cmake --build /build --parallel 2 --target lob_core lob_replay

# docs/benchmarks/ comes from the `benchmarks` build context (compose additional_contexts), which takes
# the place of this empty stage. In an image that is built without it, GET /benchmarks answers 404.
FROM scratch AS benchmarks

# The base has the C++ library that the build linked, and sh and tar, which deploy/backup.sh needs.
FROM base
COPY --from=build /build/lob_core /build/lob_replay /usr/local/bin/
COPY --from=benchmarks . /usr/local/share/lob-m-e/benchmarks
# New volumes on these two folders take this owner. The user is set in docker-compose.yml.
RUN mkdir -p /data/event-log /data/snapshots && chown -R 10001:10001 /data
CMD ["lob_core"]
