#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DAQN="${DAQN:-$ROOT/build/daqn}"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/daqn_tests_XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
pass=0
fail=0

ok() {
    pass=$((pass + 1))
    printf '  ok   %s\n' "$1"
}

bad() {
    fail=$((fail + 1))
    printf '  FAIL %s: %s\n' "$1" "$2"
}

for f in "$ROOT"/tests/pos/*.dqn; do
    name="$(basename "$f" .dqn)"
    expected="$ROOT/tests/pos/$name.out"
    if [ "$name" = "fs_file" ]; then
        "$DAQN" run "$f" -- "$TMP/fs_test.txt" > "$TMP/$name.out" 2> "$TMP/$name.err"
    else
        "$DAQN" run "$f" > "$TMP/$name.out" 2> "$TMP/$name.err"
    fi
    rc=$?
    if [ $rc -ne 0 ]; then
        bad "pos/$name" "exit code $rc: $(head -1 "$TMP/$name.err")"
    elif ! diff -u "$expected" "$TMP/$name.out" > "$TMP/$name.diff"; then
        bad "pos/$name" "output differs: $(head -8 "$TMP/$name.diff" | tr '\n' ' ')"
    else
        ok "pos/$name"
    fi
done

for f in "$ROOT"/tests/fs/*.dqn; do
    name="$(basename "$f" .dqn)"
    expected="$ROOT/tests/fs/$name.out"
    want_rc=0
    [ -f "$ROOT/tests/fs/$name.rc" ] && want_rc="$(cat "$ROOT/tests/fs/$name.rc")"
    "$DAQN" run "$f" --freestanding > "$TMP/fs_$name.out" 2> "$TMP/fs_$name.err"
    rc=$?
    if [ $rc -ne "$want_rc" ]; then
        bad "fs/$name" "exit code $rc, expected $want_rc: $(head -1 "$TMP/fs_$name.err")"
    elif ! diff -u "$expected" "$TMP/fs_$name.out" > "$TMP/fs_$name.diff"; then
        bad "fs/$name" "output differs"
    else
        ok "fs/$name"
    fi
done

for f in "$ROOT"/tests/err/*.dqn; do
    name="$(basename "$f" .dqn)"
    expected="$(cat "$ROOT/tests/err/$name.err")"
    "$DAQN" check "$f" > "$TMP/err_$name.out" 2> "$TMP/err_$name.err"
    rc=$?
    if [ $rc -eq 0 ]; then
        bad "err/$name" "compiled successfully, expected an error"
    elif ! grep -qF -- "$expected" "$TMP/err_$name.err"; then
        bad "err/$name" "missing diagnostic '$expected': $(head -1 "$TMP/err_$name.err")"
    else
        ok "err/$name"
    fi
done

mkdir -p "$TMP/lib"
cc -c "$ROOT/examples/c_math.c" -o "$TMP/lib/c_math.o" 2> "$TMP/lib.err"
ar rcs "$TMP/lib/libc_math.a" "$TMP/lib/c_math.o" 2>> "$TMP/lib.err"
"$DAQN" build "$ROOT/tests/c_interop.dqn" -L "$TMP/lib" -l c_math -o "$TMP/c_interop" 2> "$TMP/c_interop.err"
if [ $? -ne 0 ]; then
    bad "c_interop" "build with -L/-l failed: $(head -1 "$TMP/c_interop.err")"
elif ! "$TMP/c_interop" | diff -q - "$ROOT/tests/c_interop.out" > /dev/null; then
    bad "c_interop" "wrong output"
else
    ok "c_interop"
fi

"$DAQN" build "$ROOT/examples/c_calls_daqn.dqn" "$ROOT/examples/c_calls_daqn.c" -o "$TMP/c_calls" 2> "$TMP/c_calls.err"
if [ $? -ne 0 ]; then
    bad "c_calls_daqn" "build with C main failed: $(head -1 "$TMP/c_calls.err")"
elif [ "$("$TMP/c_calls")" != "55 42" ]; then
    bad "c_calls_daqn" "wrong output"
else
    ok "c_calls_daqn"
fi

"$DAQN" build "$ROOT/tests/c_float.dqn" "$ROOT/tests/c_float.c" -o "$TMP/c_float" 2> "$TMP/c_float.err"
if [ $? -ne 0 ]; then
    bad "c_float" "build with C float code failed: $(head -1 "$TMP/c_float.err")"
elif ! "$TMP/c_float" | diff -q - "$ROOT/tests/c_float.out" > /dev/null; then
    bad "c_float" "wrong output"
else
    ok "c_float"
fi

"$DAQN" build "$ROOT/tests/c_extern_data.dqn" "$ROOT/tests/c_globals.c" -o "$TMP/c_ext" 2> "$TMP/c_ext.err"
if [ $? -ne 0 ]; then
    bad "c_extern_data" "build with C globals failed: $(head -1 "$TMP/c_ext.err")"
elif ! "$TMP/c_ext" | diff -q - "$ROOT/tests/c_extern_data.out" > /dev/null; then
    bad "c_extern_data" "wrong output"
else
    ok "c_extern_data"
fi

"$DAQN" obj "$ROOT/tests/multi_a.dqn" -o "$TMP/multi_a.o" 2> "$TMP/multi.err"
"$DAQN" obj "$ROOT/tests/multi_b.dqn" -o "$TMP/multi_b.o" 2>> "$TMP/multi.err"
if [ $? -ne 0 ]; then
    bad "multi_tu" "daqn obj failed"
elif ! cc -o "$TMP/multi" "$TMP/multi_a.o" "$TMP/multi_b.o" 2>> "$TMP/multi.err"; then
    bad "multi_tu" "linking two daqn objects failed: $(head -1 "$TMP/multi.err")"
elif ! "$TMP/multi" | diff -q - "$ROOT/tests/multi.out" > /dev/null; then
    bad "multi_tu" "wrong output"
else
    ok "multi_tu"
fi

"$DAQN" build "$ROOT/tests/multi_src_main.dqn" "$ROOT/tests/multi_src_util.dqn" -o "$TMP/multi_src" 2> "$TMP/multi_src.err"
if [ $? -ne 0 ]; then
    bad "multi_src" "multi-file daqn build failed: $(head -1 "$TMP/multi_src.err")"
elif ! "$TMP/multi_src" | diff -q - "$ROOT/tests/multi_src.out" > /dev/null; then
    bad "multi_src" "wrong output"
else
    ok "multi_src"
fi

"$DAQN" obj "$ROOT/tests/multi_gen_a.dqn" -o "$TMP/mga.o" 2> "$TMP/mgen.err"
"$DAQN" obj "$ROOT/tests/multi_gen_b.dqn" -o "$TMP/mgb.o" 2>> "$TMP/mgen.err"
if [ $? -ne 0 ]; then
    bad "multi_gen" "daqn obj failed"
elif ! cc -o "$TMP/mgen" "$TMP/mga.o" "$TMP/mgb.o" 2>> "$TMP/mgen.err"; then
    bad "multi_gen" "linking two objects with generic instantiations failed: $(head -1 "$TMP/mgen.err")"
elif ! "$TMP/mgen" | diff -q - "$ROOT/tests/multi_gen.out" > /dev/null; then
    bad "multi_gen" "wrong output"
else
    ok "multi_gen"
fi

"$DAQN" build "$ROOT/tests/protect.dqn" --protect -o "$TMP/protect" > /dev/null 2> "$TMP/protect.err"
if [ $? -ne 0 ]; then
    bad "protect" "protected build failed: $(head -1 "$TMP/protect.err")"
elif ! "$TMP/protect" | diff -q - "$ROOT/tests/protect.out" > /dev/null; then
    bad "protect" "protected program produced wrong output"
elif grep -aq "INTERNAL_SECRET_MARKER_9371" "$TMP/protect" || grep -aq "GLOBAL_SECRET_STRING_5521" "$TMP/protect"; then
    bad "protect" "plaintext string literals found in protected binary"
elif grep -aq "hidden_mul\|hidden_text" "$TMP/protect"; then
    bad "protect" "function names found in protected binary"
else
    ok "protect"
fi

"$DAQN" obj "$ROOT/tests/pos/hello.dqn" -o "$TMP/hello.o" 2> "$TMP/obj.err"
if [ $? -ne 0 ]; then
    bad "obj/hello" "daqn obj failed"
elif ! cc -o "$TMP/hello_obj" "$TMP/hello.o" 2> "$TMP/obj_link.err"; then
    bad "obj/hello" "system linker rejected the object file"
elif ! "$TMP/hello_obj" | diff -q - "$ROOT/tests/pos/hello.out" > /dev/null; then
    bad "obj/hello" "program built from daqn object produced wrong output"
else
    ok "obj/hello"
fi

"$DAQN" build "$ROOT/tests/fs/bare.dqn" --freestanding -o "$TMP/bare_exe" > /dev/null 2> "$TMP/bare_build.err"
if [ $? -ne 0 ]; then
    bad "standalone/bare" "daqn build --freestanding failed"
else
    "$TMP/bare_exe" > "$TMP/bare_run.out"
    rc=$?
    if [ $rc -ne 7 ] || ! diff -q "$TMP/bare_run.out" "$ROOT/tests/fs/bare.out" > /dev/null; then
        bad "standalone/bare" "standalone executable produced wrong result"
    else
        ok "standalone/bare"
    fi
fi

"$DAQN" build "$ROOT/tests/fs/bare.dqn" --freestanding --base 0x200000 -o "$TMP/bare_base" > /dev/null 2> "$TMP/bare_base.err"
if [ $? -ne 0 ]; then
    bad "standalone/base" "daqn build --freestanding --base failed"
else
    "$TMP/bare_base" > "$TMP/bare_base.out"
    rc=$?
    if [ $rc -ne 7 ] || ! diff -q "$TMP/bare_base.out" "$ROOT/tests/fs/bare.out" > /dev/null; then
        bad "standalone/base" "executable loaded at custom base produced wrong result"
    else
        ok "standalone/base"
    fi
fi

"$DAQN" build "$ROOT/tests/boot/boot_sector.dqn" --freestanding --format bin --base 0x7c00 -o "$TMP/boot.bin" 2> "$TMP/boot.err"
boot_build_ok=0
if [ $? -ne 0 ]; then
    bad "boot/flat" "flat binary build failed: $(head -1 "$TMP/boot.err")"
else
    size=$(wc -c < "$TMP/boot.bin")
    sig=$(od -An -tx1 -j 510 -N 2 "$TMP/boot.bin" | tr -d ' \n')
    if [ "$size" -ne 512 ] || [ "$sig" != "55aa" ]; then
        bad "boot/flat" "wrong image size or boot signature (size=$size sig=$sig)"
    else
        ok "boot/flat"
        boot_build_ok=1
    fi
fi

"$DAQN" build "$ROOT/tests/boot/multiboot_kernel.dqn" --freestanding --multiboot1 --base 0x100000 -o "$TMP/mb.elf" 2> "$TMP/mb.err"
mb_build_ok=0
if [ $? -ne 0 ]; then
    bad "boot/multiboot" "multiboot ELF build failed: $(head -1 "$TMP/mb.err")"
else
    mb_magic=$(od -An -tx1 -j 512 -N 4 "$TMP/mb.elf" | tr -d ' \n')
    if [ "$mb_magic" != "02b0ad1b" ]; then
        bad "boot/multiboot" "multiboot header not found at file offset 0x200 (got $mb_magic)"
    else
        ok "boot/multiboot"
        mb_build_ok=1
    fi
fi

if command -v qemu-system-x86_64 > /dev/null 2>&1; then
    if [ $boot_build_ok -eq 1 ]; then
        rm -f "$TMP/serial_boot.txt"
        timeout 10 qemu-system-x86_64 -accel tcg -display none -monitor none -serial file:"$TMP/serial_boot.txt" -no-reboot -device isa-debug-exit,iobase=0x501,iosize=0x04 -drive format=raw,file="$TMP/boot.bin" > /dev/null 2> "$TMP/qemu_boot.err"
        rc=$?
        if [ $rc -ne 75 ]; then
            bad "boot/qemu_sector" "QEMU exited with $rc, expected 75: $(head -1 "$TMP/qemu_boot.err")"
        elif ! diff -q "$TMP/serial_boot.txt" "$ROOT/tests/boot/boot_sector.out" > /dev/null; then
            bad "boot/qemu_sector" "unexpected serial output"
        else
            ok "boot/qemu_sector"
        fi
    fi
    if [ $mb_build_ok -eq 1 ]; then
        rm -f "$TMP/serial_mb.txt"
        timeout 10 qemu-system-x86_64 -accel tcg -display none -monitor none -serial file:"$TMP/serial_mb.txt" -no-reboot -device isa-debug-exit,iobase=0x501,iosize=0x04 -kernel "$TMP/mb.elf" > /dev/null 2> "$TMP/qemu_mb.err"
        rc=$?
        if [ $rc -ne 75 ]; then
            bad "boot/qemu_kernel" "QEMU exited with $rc, expected 75: $(head -1 "$TMP/qemu_mb.err")"
        elif ! diff -q "$TMP/serial_mb.txt" "$ROOT/tests/boot/multiboot_kernel.out" > /dev/null; then
            bad "boot/qemu_kernel" "unexpected serial output"
        else
            ok "boot/qemu_kernel"
        fi
    fi
else
    printf '  skip boot/qemu (qemu-system-x86_64 not found)\n'
fi

printf '\n%d passed, %d failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
