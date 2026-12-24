#pragma once
// Fixture for determinism_audit.sh (never compiled). The audit must flag lines 4 to 13, one per
// kind (clock, random, environment, file I/O, build time), and nothing else in this file.
#include <chrono>
#include <random>
#include <fstream>
inline long a() { return std::chrono::steady_clock::now().time_since_epoch().count(); }
inline int b() { return rand(); }
inline long c() { return time(nullptr); }
inline const char* d() { return getenv("HOME"); }
inline unsigned e() { std::random_device r; return r(); }
inline void f() { FILE* x = fopen("f", "r"); (void)x; }
inline const char* g() { return __TIME__; }
// Not flagged: names that only contain a banned word, and banned words in comments or strings,
// such as std::chrono::system_clock::now(), rand(), time(nullptr), getenv("X") and fopen.
inline int runtime(int operand) { return operand; }
inline int random_access(int brand) { return brand; }
inline const char* s() { return "std::chrono rand() time(0) getenv fopen <fstream> __TIME__"; }
inline long timestamp_ns(long time_since) { return time_since; }
