#!/usr/bin/env bash
set -eu
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DAQN="${DAQN:-$ROOT/build/daqn}"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/daqn_bootstrap_XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
"$DAQN" build "$ROOT/selfhost/selfhost_main.dqn" -o "$TMP/daqn_stage1" >/dev/null
"$TMP/daqn_stage1" version >/dev/null
"$TMP/daqn_stage1" obj "$ROOT/selfhost/selfhost_main.dqn" -o "$TMP/selfhost_main1.o" >/dev/null
"$TMP/daqn_stage1" build "$ROOT/selfhost/selfhost_main.dqn" -o "$TMP/daqn_stage2" >/dev/null
"$TMP/daqn_stage2" version >/dev/null
"$TMP/daqn_stage2" build "$ROOT/selfhost/e2e_test.dqn" -o "$TMP/e2e" >/dev/null
set +e
"$TMP/e2e"
rc=$?
set -e
if [ "$rc" -ne 42 ]; then echo "bootstrap: e2e expected 42, got $rc"; exit 1; fi
"$TMP/daqn_stage2" obj "$ROOT/selfhost/selfhost_main.dqn" -o "$TMP/selfhost_main2.o" >/dev/null
if ! cmp -s "$TMP/selfhost_main1.o" "$TMP/selfhost_main2.o"; then echo "bootstrap: objects differ"; exit 1; fi
sha=$(sha256sum "$TMP/selfhost_main1.o" | cut -d' ' -f1)
size=$(wc -c < "$TMP/selfhost_main1.o")
echo "bootstrap ok size=$size sha256=$sha"
