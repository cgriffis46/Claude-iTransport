#!/bin/sh
# Compares the decode bench under QEMU's Cortex-M7 (the Coral board's build of
# ZXing: Arm GCC 9.3.1, newlib-nano, exceptions only in ZXing) with the PC's
# decode_bench_host, line for line, times left out. Exit 0 when they match.
#
#   run_qemu_check.sh <decode_bench_host> <bench_qemu> <iVision/test/images>
#
# Needs qemu-system-arm (8.2 here) with the mps2-an500 machine.
set -eu
host=$1
elf=$2
images=$3
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Times and the header lines differ by design; everything else must match.
strip() {
    sed -E -e 's/ med [0-9.]+ ms  min [0-9.]+  max [0-9.]+//' \
           -e 's/  median sum [0-9.]+ ms  worst [0-9.]+ ms//' \
           -e '/^decode bench/d'
}

{
    echo "exception checks passed: 2 of 2"
    echo "== tryHarder"
    "$host" --images "$images" --repeats 1 || true
    echo "exceptions escaping ZXing: 0"
    echo "== fast"
    "$host" --images "$images" --repeats 1 --fast || true
    echo "exceptions escaping ZXing: 0"
} | strip > "$tmp/pc.txt"

# The program reads the images through semihosting, from the path it was
# built with.
status=0
timeout 600 qemu-system-arm -M mps2-an500 -nographic -monitor none -serial none \
    -semihosting-config enable=on,target=native -kernel "$elf" > "$tmp/qemu.raw" 2>&1 || status=$?
strip < "$tmp/qemu.raw" > "$tmp/qemu.txt"

if [ "$status" -ne 0 ]; then
    echo "QEMU run ended with status $status:"
    tail -20 "$tmp/qemu.raw"
    exit 1
fi
if diff -u "$tmp/pc.txt" "$tmp/qemu.txt"; then
    echo "Cortex-M7 (QEMU) and PC agree: $(grep -c '' "$tmp/qemu.txt") lines, $(grep '^cases' "$tmp/qemu.txt" | head -1)"
    exit 0
fi
echo "Cortex-M7 (QEMU) and PC differ (above)"
exit 1
