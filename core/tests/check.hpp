#pragma once
// CHECK stays on in Release builds; plain assert is compiled out by NDEBUG.
#include <cstdio>
#include <cstdlib>
#define CHECK(cond)                                                                   \
  do {                                                                                \
    if (!(cond)) {                                                                    \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
      std::exit(1);                                                                   \
    }                                                                                 \
  } while (0)
