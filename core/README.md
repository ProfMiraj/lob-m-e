# Core (C++20)

Scaffold only: `types.hpp`, version binary, smoke test. Matching/book/gateway/event-log land via tickets T01-T17 in `design-doc/03-project-management.md`.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build && ctest --test-dir build --output-on-failure
```
