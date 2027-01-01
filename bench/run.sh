#!/usr/bin/env bash
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DAQN="${DAQN:-$ROOT/build/daqn}"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/daqn_bench_XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
ms() {
    local start end
    start=$(date +%s%N)
    "$@" > /dev/null
    end=$(date +%s%N)
    echo $(( (end - start) / 1000000 ))
}
for name in fib sieve; do
    "$DAQN" build "$ROOT/bench/$name.dqn" -o "$TMP/$name.dqn"
    cc -O2 -o "$TMP/$name.o2" "$ROOT/bench/$name.c"
    cc -O0 -o "$TMP/$name.o0" "$ROOT/bench/$name.c"
    printf '%-8s daqn=%sms  gcc-O2=%sms  gcc-O0=%sms\n' "$name" "$(ms "$TMP/$name.dqn")" "$(ms "$TMP/$name.o2")" "$(ms "$TMP/$name.o0")"
done
