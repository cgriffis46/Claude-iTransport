#!/bin/sh
# Compiles the test scripts with mpy-cross 1.24.1 (`pip install
# mpy-cross==1.24.1.post3`, or built from MicroPython v1.24.1's mpy-cross):
# each X.py into X.mpy (barcode_node's --script, the end-to-end test) and all
# of them into ../scripts_mpy.h (vision_script_test). Commit the results.
#   sh test/scripts/build.sh [mpy-cross]
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
MPY_CROSS=${1:-mpy-cross}
for f in "$HERE"/*.py; do
    stem=$(basename "$f" .py)
    "$MPY_CROSS" -s "$stem.py" -o "$HERE/$stem.mpy" "$f"
done
python3 "$HERE/../../../iMicroPython/tools/mpy_to_header.py" --mpy-cross "$MPY_CROSS" \
    -o "$HERE/../scripts_mpy.h" "$HERE"/*.py
