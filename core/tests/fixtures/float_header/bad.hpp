// Audit fixture, never compiled: lines marked HIT must be flagged, the rest must not.
#pragma once
#include <cstdint>
namespace fixture {
inline double a = 0;                     // HIT keyword
inline float b = 0;                      // HIT keyword
inline long double c = 0;                // HIT keyword
inline auto d = 0.75;                    // HIT literal
inline auto e = 1e3;                     // HIT exponent literal
inline auto f = .5;                      // HIT literal without a leading digit
inline const char* g = "v0.1.0 double";  // clean: inside a string
inline int h = 0x1e5;                    // clean: hex integer
inline std::int64_t i = 35'506;          // clean: a double in a comment is fine
struct V {
  int size() const { return 0; }
} v1;
inline int j = v1.size();  // clean: member access after a digit
}  // namespace fixture
