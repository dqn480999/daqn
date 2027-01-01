#!/usr/bin/env bash
# Tests for the self-hosting/development tooling: `daqn test`, -g debug line info.
# Run directly:  bash tests/tools/run.sh [path/to/daqn]
# These fixtures live outside tests/pos so the regular suite never tries to run
# test_* files as standalone programs.
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DAQN="${1:-${DAQN:-$ROOT/build/daqn}}"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/daqn_tools_tests_XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
pass=0
fail=0

ok() {
    pass=$((pass + 1))
    printf '  ok   tools/%s\n' "$1"
}

bad() {
    fail=$((fail + 1))
    printf '  FAIL tools/%s: %s\n' "$1" "$2"
}

# ---- daqn test: synthesized runner for test_* functions -------------------
"$DAQN" test "$ROOT/tests/tools/test_pass.dqn" > "$TMP/pass.out" 2> "$TMP/pass.err"
rc=$?
printf 'ok test_alpha\nok test_beta\nok test_gamma\n3 passed, 0 failed\n' > "$TMP/pass.expected"
if [ $rc -ne 0 ]; then
    bad "test/pass" "exit code $rc: $(head -1 "$TMP/pass.err")"
elif ! diff -u "$TMP/pass.expected" "$TMP/pass.out" > "$TMP/pass.diff"; then
    bad "test/pass" "unexpected output: $(head -6 "$TMP/pass.diff" | tr '\n' ' ')"
else
    ok "test/pass"
fi

"$DAQN" test "$ROOT/tests/tools/test_pass.dqn" -- beta > "$TMP/filter.out" 2> "$TMP/filter.err"
rc=$?
printf 'ok test_beta\n1 passed, 0 failed\n' > "$TMP/filter.expected"
if [ $rc -ne 0 ]; then
    bad "test/filter" "exit code $rc: $(head -1 "$TMP/filter.err")"
elif ! diff -u "$TMP/filter.expected" "$TMP/filter.out" > "$TMP/filter.diff"; then
    bad "test/filter" "unexpected output: $(head -6 "$TMP/filter.diff" | tr '\n' ' ')"
else
    ok "test/filter"
fi

"$DAQN" test "$ROOT/tests/tools/test_pass.dqn" -- does_not_exist > "$TMP/filter_none.out" 2> "$TMP/filter_none.err"
rc=$?
if [ $rc -eq 0 ]; then
    bad "test/filter_none" "expected nonzero exit for a filter matching nothing"
elif ! grep -q "no test_.* match" "$TMP/filter_none.err"; then
    bad "test/filter_none" "missing diagnostic: $(head -1 "$TMP/filter_none.err")"
else
    ok "test/filter_none"
fi

"$DAQN" test "$ROOT/tests/tools/test_fail.dqn" > "$TMP/fail.out" 2> "$TMP/fail.err"
rc=$?
printf 'ok test_ok\nFAIL test_broken\n1 passed, 1 failed\n' > "$TMP/fail.expected"
if [ $rc -eq 0 ]; then
    bad "test/fail" "expected nonzero exit for a failing i32 test"
elif ! diff -u "$TMP/fail.expected" "$TMP/fail.out" > "$TMP/fail.diff"; then
    bad "test/fail" "unexpected output: $(head -6 "$TMP/fail.diff" | tr '\n' ' ')"
else
    ok "test/fail"
fi

"$DAQN" test "$ROOT/tests/tools/test_void_fail.dqn" -- test_assert_pass > "$TMP/void_pass.out" 2> "$TMP/void_pass.err"
rc=$?
if [ $rc -ne 0 ]; then
    bad "test/void_filtered_pass" "exit code $rc: $(head -1 "$TMP/void_pass.err")"
elif ! grep -q '^1 passed, 0 failed$' "$TMP/void_pass.out"; then
    bad "test/void_filtered_pass" "unexpected output"
else
    ok "test/void_filtered_pass"
fi

"$DAQN" test "$ROOT/tests/tools/test_void_fail.dqn" > "$TMP/void_fail.out" 2> "$TMP/void_fail.err"
rc=$?
if [ $rc -eq 0 ]; then
    bad "test/void_stdlib_fail" "expected nonzero exit when std/test records a failure"
elif ! grep -q '^2 passed, 1 failed$' "$TMP/void_fail.out"; then
    bad "test/void_stdlib_fail" "missing failure summary: $(tr '\n' ' ' < "$TMP/void_fail.out")"
else
    ok "test/void_stdlib_fail"
fi

"$DAQN" test "$ROOT/tests/tools/test_main.dqn" > "$TMP/main.out" 2> "$TMP/main.err"
rc=$?
if [ $rc -ne 0 ] || ! grep -q '^main fixture$' "$TMP/main.out"; then
    bad "test/main_pass" "rc=$rc out=$(tr '\n' ' ' < "$TMP/main.out") err=$(head -1 "$TMP/main.err")"
else
    ok "test/main_pass"
fi

"$DAQN" test "$ROOT/tests/tools/test_main_fail.dqn" > "$TMP/main_fail.out" 2> "$TMP/main_fail.err"
rc=$?
if [ $rc -ne 3 ]; then
    bad "test/main_fail" "expected the program's exit code 3, got $rc"
else
    ok "test/main_fail"
fi

# ---- -g / --debug: DWARF .debug_line in objects and executables -----------
for flag in -g --debug; do
    if [ "$flag" = "-g" ]; then tag="g"; else tag="debug"; fi
    "$DAQN" build "$ROOT/tests/tools/debug_sample.dqn" "$flag" -o "$TMP/dbg_$tag" > "$TMP/build_$tag.out" 2> "$TMP/build_$tag.err"
    rc=$?
    if [ $rc -ne 0 ]; then
        bad "debug/build_$tag" "build failed: $(head -1 "$TMP/build_$tag.err")"
        continue
    fi
    if ! "$TMP/dbg_$tag" | grep -q '^debug ok$'; then
        bad "debug/build_$tag" "debug executable produced wrong output"
    elif ! command -v readelf > /dev/null 2>&1; then
        bad "debug/build_$tag" "readelf not available to verify .debug_line"
    elif ! readelf -S "$TMP/dbg_$tag" | grep -q '\.debug_line'; then
        bad "debug/build_$tag" "no .debug_line section in executable"
    elif ! readelf --debug-dump=decodedline "$TMP/dbg_$tag" > "$TMP/decoded_$tag.txt" 2> "$TMP/decoded_$tag.err"; then
        bad "debug/build_$tag" "readelf failed to decode .debug_line: $(head -1 "$TMP/decoded_$tag.err")"
    elif ! grep -Eq 'debug_sample\.dqn[[:space:]]+5[[:space:]]+0x[0-9a-f]+' "$TMP/decoded_$tag.txt"; then
        bad "debug/build_$tag" "decoded line table lacks debug_sample.dqn:5 with a nonzero address"
    else
        ok "debug/build_$tag"
    fi
done

"$DAQN" build "$ROOT/tests/tools/debug_sample.dqn" -o "$TMP/nodbg" > /dev/null 2> "$TMP/nodbg.err"
if [ $? -ne 0 ]; then
    bad "debug/off_by_default" "plain build failed"
elif command -v readelf > /dev/null 2>&1 && readelf -S "$TMP/nodbg" | grep -q '\.debug_line'; then
    bad "debug/off_by_default" "unexpected .debug_line without -g"
else
    ok "debug/off_by_default"
fi

"$DAQN" obj "$ROOT/tests/tools/debug_sample.dqn" -g -o "$TMP/dbg.o" > "$TMP/obj.out" 2> "$TMP/obj.err"
rc=$?
if [ $rc -ne 0 ]; then
    bad "debug/obj" "daqn obj -g failed: $(head -1 "$TMP/obj.err")"
elif ! readelf -S "$TMP/dbg.o" | grep -q '\.debug_line'; then
    bad "debug/obj" "object has no .debug_line section"
elif ! readelf --debug-dump=decodedline "$TMP/dbg.o" > "$TMP/obj_decoded.txt" 2> "$TMP/obj_decoded.err"; then
    bad "debug/obj" "readelf failed on object: $(head -1 "$TMP/obj_decoded.err")"
elif ! grep -Eq 'debug_sample\.dqn[[:space:]]+5[[:space:]]' "$TMP/obj_decoded.txt"; then
    bad "debug/obj" "object line table lacks debug_sample.dqn:5"
elif ! cc -o "$TMP/dbg_from_o" "$TMP/dbg.o" 2> "$TMP/obj_link.err"; then
    bad "debug/obj" "system linker rejected debug object: $(head -1 "$TMP/obj_link.err")"
elif ! "$TMP/dbg_from_o" | grep -q '^debug ok$'; then
    bad "debug/obj" "linked debug object produced wrong output"
elif command -v readelf > /dev/null 2>&1 && ! readelf --debug-dump=decodedline "$TMP/dbg_from_o" | grep -Eq 'debug_sample\.dqn[[:space:]]+5[[:space:]]+0x[0-9a-f]+'; then
    bad "debug/obj" "linked object lost the debug line table"
else
    ok "debug/obj"
fi

"$DAQN" listing "$ROOT/tests/tools/debug_sample.dqn" -g -o "$TMP/dbg.lst" > /dev/null 2> "$TMP/list.err"
if [ $? -ne 0 ]; then
    bad "debug/listing" "daqn listing -g failed: $(head -1 "$TMP/list.err")"
elif ! grep -q '^\.loc 0 5 # .*debug_sample\.dqn:5$' "$TMP/dbg.lst"; then
    bad "debug/listing" "listing lacks source .loc annotation"
else
    ok "debug/listing"
fi

"$DAQN" check "$ROOT/tests/tools/debug_sample.dqn" -g > /dev/null 2> "$TMP/check.err"
if [ $? -ne 0 ]; then
    bad "debug/check" "daqn check -g failed: $(head -1 "$TMP/check.err")"
else
    ok "debug/check"
fi

"$DAQN" run "$ROOT/tests/tools/debug_sample.dqn" -g > "$TMP/run_g.out" 2> "$TMP/run_g.err"
if [ $? -ne 0 ] || ! grep -q '^debug ok$' "$TMP/run_g.out"; then
    bad "debug/run" "daqn run -g failed: $(head -1 "$TMP/run_g.err")"
else
    ok "debug/run"
fi

if "$ROOT/tests/tools/bootstrap.sh" > "$TMP/bootstrap.out" 2> "$TMP/bootstrap.err"; then
    ok "bootstrap/selfhost"
else
    bad "bootstrap/selfhost" "selfhost bootstrap failed: $(head -1 "$TMP/bootstrap.err")"
fi

printf '\n%s passed, %s failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
