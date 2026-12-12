#!/bin/sh
# Regenerates third_party/micropython_embed from a MicroPython checkout with
# our configuration (port/mpconfigport.h) and the plc module
# (modules/plc), whose qstrs and registration go into the generated headers.
#
#   git clone --depth 1 --branch v1.24.1 https://github.com/micropython/micropython
#   sh tools/gen_embed.sh /path/to/micropython
#
# Run it after changing mpconfigport.h or a module's qstrs, and commit the
# result. Needs make, a C compiler and Python 3.
set -eu
MPY=$(cd "$1" && pwd)
HERE=$(cd "$(dirname "$0")/.." && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

cp "$HERE/port/mpconfigport.h" "$WORK/"
cat > "$WORK/Makefile" <<EOF
MICROPYTHON_TOP = $MPY
USER_C_MODULES = $HERE/modules
PACKAGE_DIR = $WORK/micropython_embed
include \$(MICROPYTHON_TOP)/ports/embed/embed.mk
EOF
make -C "$WORK" -s

OUT="$HERE/third_party/micropython_embed"
rm -rf "$OUT"
cp -r "$WORK/micropython_embed" "$OUT"
cp "$MPY/LICENSE" "$OUT/LICENSE"
( cd "$MPY" && echo "MicroPython $(git describe --tags 2>/dev/null || echo unknown) ($(git rev-parse --short HEAD 2>/dev/null || echo unknown))" ) > "$OUT/SOURCE.txt"
echo "generated $OUT"
