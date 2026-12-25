# Core (C++20)

Core value types and instrument config (`include/lob/types.hpp`, T01), edge-only decimal <-> tick conversion (`src/gateway/price_convert.*`), gateway validation, duplicate check, sequencing and ring push (`src/gateway/gateway.*`, T14), append-only event log (`src/log/event_log.*`, T09; format and ack policy in design-doc/02 6.1), the matching thread with execution reports and drain-on-stop (`src/engine/engine.*`, T15; design-doc/02 6.2), market data snapshot + sequenced diffs with gap detection (`include/lob/market_data.hpp`, T16), the API edge (`src/api/`, T17: the handler of each route, JSON, and the read model that the engine's events feed; contract in `docs/api.md`), the HTTP and WebSocket server around it (`src/server/`, T17; design-doc/02 7.1), snapshot, restore and replay from events (`src/log/snapshot.*`, T10; design-doc/02 6.3), replay with a deterministic state hash and the `lob_replay` report CLI (`src/log/replay.*`, `include/lob/state_hash.hpp`, `src/replay_main.cpp`, T11), crash recovery (`src/log/recovery.*`, T12; design-doc/02 6.4, drill in `docs/runbooks/crash-recovery.md`), the `lob_core` binary (recovers, then runs one instrument and serves it on `LOB_LISTEN`, 127.0.0.1:8080 by default, until SIGINT or SIGTERM), the benchmark harness `lob_bench` (`bench/`, T18; how to run it: `bench/README.md`), tests. `tests/no_float_audit.sh` keeps floating point out of `include/` (design D1); `tests/determinism_audit.sh` keeps clocks, random sources, the environment and file I/O out of it (T11; the I/O edges it skips are listed in the script). The two books behind one interface (`include/lob/book.hpp`, T03; `include/lob/array_book.hpp`, T20), matching, cancel and amend (`include/lob/matching.hpp`, T04, T05) and the risk checks (`include/lob/risk.hpp`, T06) are in design-doc/01 6 and 7; `lob_core` and `lob_bench` run Book A, and `lob_bench_b` runs Book B. Not built: `POST /replay`, `GET /benchmarks` and the container of `lob_core` (T17).

Metrics text, latency histogram and JSON log lines (T28): `src/metrics/`. What each metric means: design-doc/02 section 10.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build && ctest --test-dir build --output-on-failure
# Property test (T07) at another size or seed, e.g. to replay a failure it printed:
build/test_property <commands> <seed>...
# Differential test (T08, core vs reference matcher), the same way:
build/test_differential <commands> <seed>...
# ThreadSanitizer (ring tests):
cmake -S . -B build-tsan -DLOB_SANITIZE=thread -DCMAKE_BUILD_TYPE=RelWithDebInfo && cmake --build build-tsan && ctest --test-dir build-tsan -R spsc_ring --output-on-failure
# Replay report (T11): replay a book's event log, from record 1 or a snapshot, and compare the
# state hash with the live one. Exit 0 match, 1 mismatch, 2 error. ctest writes one for a seeded
# run to build/replay-report.json.
build/lob_replay <log file> [--snapshot <file>] [--live-hash <16 hex digits>] [--report out.json]
```
