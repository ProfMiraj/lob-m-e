#!/bin/sh
# Fails if any file under DIR uses floating point (design D1). Usage: no_float_audit.sh DIR
# Strips "string literals" and // comments, then looks for float types and float literals.
# A /* block comment */ that mentions one is flagged too: a false alarm, never a miss.
set -u
dir=${1:?usage: no_float_audit.sh DIR}
[ -d "$dir" ] || { echo "no such directory: $dir" >&2; exit 2; }
types='\b(float|double|_Float[0-9]+x?|__fp16|bfloat16_t|float[0-9]+_t|float_t|double_t)\b'
literals='\b[0-9][0-9'\'']*\.|(^|[^[:alnum:]_])\.[0-9]|\b[0-9]+[eE][-+]?[0-9]'
files=$(find "$dir" -type f | wc -l | tr -d ' ')
hits=$(find "$dir" -type f | sort | while IFS= read -r f; do
  sed -E -e 's/"([^"\\]|\\.)*"/""/g' -e 's://.*$::' "$f" | grep -nE "$types|$literals" |
    while IFS= read -r line; do printf '%s:%s\n' "$f" "$line"; done
done)
if [ -n "$hits" ]; then
  echo "floating point found ($(printf '%s\n' "$hits" | wc -l | tr -d ' ') lines) in $dir:"
  printf '%s\n' "$hits"
  exit 1
fi
echo "no floating point in $files file(s) under $dir"
