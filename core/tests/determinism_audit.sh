#!/bin/sh
# Fails if any file under DIR reads a clock, a random source, the environment or a file, or the
# build time (T11: replay equals live only if the core's output depends on its input alone).
# Usage: determinism_audit.sh DIR. Same stripping as no_float_audit.sh: "string literals" and //
# comments are removed first; a /* block comment */ that names one is flagged too (a false alarm,
# never a miss).
# CTest runs it on core/include: the value types, model, book, matching, risk and state hash.
# Deliberately not audited, as each is an I/O edge around the core: core/src/gateway (stamps the
# ingress time from the system clock), core/src/log (event log, snapshot and replay files;
# $LOB_LOG_DIR, $LOB_SNAPSHOT_DIR), core/src/engine (T15: thread, ring, log), core/src/api and
# core/src/server (T17: threads, timeouts, sockets), core/src/metrics (T28: the clock of the log
# lines), core/src/main.cpp and core/src/replay_main.cpp (CLIs: files, a duration clock),
# core/tests, core/bench.
set -u
dir=${1:?usage: determinism_audit.sh DIR}
[ -d "$dir" ] || { echo "no such directory: $dir" >&2; exit 2; }
clock='<chrono>|std::chrono|<ctime>|<time\.h>|'\
'\b(time|clock|clock_gettime|gettimeofday|localtime|gmtime|mktime)[[:space:]]*\('
random='<random>|random_device|\bmt19937|\b(s?rand|rand_r|s?random|[dlm]rand48|arc4random)[[:space:]]*\('
env='\b(getenv|secure_getenv|setenv|putenv|environ)\b'
files='<fstream>|<cstdio>|<stdio\.h>|<filesystem>|<fcntl\.h>|<unistd\.h>|<iostream>|std::filesystem|'\
'\b(fopen|fread|fwrite|fsync|fdatasync|pread|pwrite)\b|::(open|read|write|close)[[:space:]]*\('
build='__DATE__|__TIME__|__TIMESTAMP__'
files_n=$(find "$dir" -type f | wc -l | tr -d ' ')
hits=$(find "$dir" -type f | sort | while IFS= read -r f; do
  sed -E -e 's/"([^"\\]|\\.)*"/""/g' -e 's://.*$::' "$f" |
    grep -nE "$clock|$random|$env|$files|$build" |
    while IFS= read -r line; do printf '%s:%s\n' "$f" "$line"; done
done)
if [ -n "$hits" ]; then
  echo "nondeterminism found ($(printf '%s\n' "$hits" | wc -l | tr -d ' ') lines) in $dir:"
  printf '%s\n' "$hits"
  exit 1
fi
echo "no clock, random source, environment, file I/O or build time in $files_n file(s) under $dir"
