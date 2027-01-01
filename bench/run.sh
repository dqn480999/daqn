#!/usr/bin/env bash
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DAQN="${DAQN:-$ROOT/build/daqn}"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/daqn_bench_XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
ms_once() {
    local start end
    start=$(date +%s%N)
    "$@" > /dev/null
    end=$(date +%s%N)
    echo $(( (end - start) / 1000000 ))
}
ms_median() {
    local runs=$1
    shift
    local vals=""
    local i
    for ((i = 0; i < runs; i++)); do
        vals="$vals $(ms_once "$@")"
    done
    printf '%s\n' $vals | sort -n | sed -n "$(( runs / 2 + 1 ))p"
}
for name in fib sieve; do
    if [ "$name" = "fib" ]; then runs=5; else runs=9; fi
    "$DAQN" build "$ROOT/bench/$name.dqn" -o "$TMP/$name.dqn"
    cc -O2 -o "$TMP/$name.c_o2" "$ROOT/bench/$name.c"
    cc -O0 -o "$TMP/$name.c_o0" "$ROOT/bench/$name.c"
    g++ -O2 -o "$TMP/$name.cpp_o2" "$ROOT/bench/$name.cpp"
    printf '%-8s daqn=%sms  g++-O2=%sms  gcc-O2=%sms  gcc-O0=%sms\n' \
        "$name" "$(ms_median $runs "$TMP/$name.dqn")" "$(ms_median $runs "$TMP/$name.cpp_o2")" "$(ms_median $runs "$TMP/$name.c_o2")" "$(ms_median $runs "$TMP/$name.c_o0")"
done
