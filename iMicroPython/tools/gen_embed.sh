#!/bin/sh
# Regenerates third_party/micropython_embed from a MicroPython checkout with
# our configuration (port/mpconfigport.h) and our modules (modules/plc,
# modules/barcode), whose qstrs and registration go into the generated
# headers. The embed port copies py/ only, so re's two files are added here:
# extmod/modre.c (scanned for its qstrs too) and lib/re1.5, then our two
# patches: modre-imicropython.patch (the {m,n} rewrite and the match's step
# budget, src/upy_re*.c) and re1.5-wide-jumps.patch (16-bit jump offsets, so
# a pattern's code may pass 127 bytes; lib/re1.5/dumpcode.c, which still
# reads 8-bit ones, isn't copied: MICROPY_PY_RE_DEBUG must stay 0).
#
#   git clone --depth 1 --branch v1.24.1 https://github.com/micropython/micropython
#   sh tools/gen_embed.sh /path/to/micropython
#
# Run it after changing mpconfigport.h or a module's qstrs, and commit the
# result. Needs make, a C compiler, patch and Python 3.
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
# Before embed.mk: its qstr rule takes SRC_QSTR when it is read.
SRC_QSTR += \$(MICROPYTHON_TOP)/extmod/modre.c
include \$(MICROPYTHON_TOP)/ports/embed/embed.mk
EOF
make -C "$WORK" -s

OUT="$HERE/third_party/micropython_embed"
rm -rf "$OUT"
cp -r "$WORK/micropython_embed" "$OUT"
mkdir -p "$OUT/extmod" "$OUT/lib/re1.5"
cp "$MPY/extmod/modre.c" "$OUT/extmod/"
cp "$MPY/lib/re1.5/re1.5.h" "$MPY/lib/re1.5/compilecode.c" "$MPY/lib/re1.5/recursiveloop.c" \
   "$MPY/lib/re1.5/charclass.c" "$OUT/lib/re1.5/"
patch -s -d "$OUT" -p1 < "$HERE/patches/modre-imicropython.patch"
patch -s -d "$OUT" -p1 < "$HERE/patches/re1.5-wide-jumps.patch"
cp "$MPY/LICENSE" "$OUT/LICENSE"
( cd "$MPY" && echo "MicroPython $(git describe --tags 2>/dev/null || echo unknown) ($(git rev-parse --short HEAD 2>/dev/null || echo unknown))" ) > "$OUT/SOURCE.txt"
echo "generated $OUT"
