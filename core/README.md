# Core (C++20)

Core value types and instrument config (`include/lob/types.hpp`, T01), edge-only decimal <-> tick conversion (`src/gateway/price_convert.*`), version binary, tests. `tests/no_float_audit.sh` keeps floating point out of `include/` (design D1). Matching/book/gateway/event-log land via tickets T02-T17 in `design-doc/03-project-management.md`.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build && ctest --test-dir build --output-on-failure
```
