# Core (C++20)

Core value types and instrument config (`include/lob/types.hpp`, T01), edge-only decimal <-> tick conversion (`src/gateway/price_convert.*`), gateway validation, duplicate check, sequencing and ring push (`src/gateway/gateway.*`, T14), append-only event log (`src/log/event_log.*`, T09; format and ack policy in design-doc/02 6.1), the matching thread with execution reports and drain-on-stop (`src/engine/engine.*`, T15; design-doc/02 6.2), snapshot, restore and replay from events (`src/log/snapshot.*`, T10; design-doc/02 6.3), market data snapshot + sequenced diffs with gap detection (`include/lob/market_data.hpp`, T16; not yet wired to the engine or an edge), the `lob_core` binary (runs one instrument until SIGINT or SIGTERM), the benchmark harness `lob_bench` (`bench/`, T18; how to run it: `bench/README.md`), tests. `tests/no_float_audit.sh` keeps floating point out of `include/` (design D1). Matching/book/gateway land via tickets T02-T17 in `design-doc/03-project-management.md`.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build && ctest --test-dir build --output-on-failure
# Property test (T07) at another size or seed, e.g. to replay a failure it printed:
build/test_property <commands> <seed>...
# Differential test (T08, core vs reference matcher), the same way:
build/test_differential <commands> <seed>...
# ThreadSanitizer (ring tests):
cmake -S . -B build-tsan -DLOB_SANITIZE=thread -DCMAKE_BUILD_TYPE=RelWithDebInfo && cmake --build build-tsan && ctest --test-dir build-tsan -R spsc_ring --output-on-failure
```
