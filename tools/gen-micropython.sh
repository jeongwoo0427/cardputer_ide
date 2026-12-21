#!/usr/bin/env bash
# Regenerate firmware/components/pf_python/micropython_embed/ (MicroPython
# core as plain C, plus qstrs for our gpio/time/reg modules).
#   one-time: git clone --depth 1 https://github.com/micropython/micropython ~/micropython
#   usage:    tools/gen-micropython.sh     (MICROPYTHON=... to use another checkout)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MP="${MICROPYTHON:-$HOME/micropython}"
COMP="$ROOT/firmware/components/pf_python"
[[ -d "$MP/py" ]] || { echo "MicroPython not found at $MP" >&2; exit 1; }
cd "$COMP"
rm -rf build-embed
make -s -f embed.mk MICROPYTHON_TOP="$MP" PACKAGE_DIR=micropython_embed USER_C_MODULES="$COMP/usermod"
# framebuf, random: the embed package only carries py/; add the modules (and the font)
cp "$MP/extmod/modframebuf.c" "$MP/extmod/font_petme128_8x8.h" "$MP/extmod/modrandom.c" micropython_embed/extmod/
# files: os, VFS and the POSIX file system (open() on /sdcard)
cp "$MP"/extmod/{modjson.c,modos.c,vfs.c,vfs.h,vfs_posix.c,vfs_posix.h,vfs_posix_file.c,misc.h} micropython_embed/extmod/
rm -rf build-embed
echo "MicroPython $(git -C "$MP" describe --tags --always) -> ${COMP#$ROOT/}/micropython_embed"
