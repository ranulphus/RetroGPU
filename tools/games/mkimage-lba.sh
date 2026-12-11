#!/usr/bin/env bash
# mkimage-lba.sh KEY SRC_DIR DOS_DIR CYLINDERS -> path of a cached FAT16 hard-disk image holding SRC_DIR as
# D:\DOS_DIR, for a game whose data passes mkimage.sh's 1023-cylinder (CHS, ~504 MB) limit: 63 sectors by 255 heads
# by CYLINDERS (at most 261: 2 GB, FAT16's limit with 32 KB clusters), partition type 0Eh (FAT16 LBA: MS-DOS 7.1
# reads it through the BIOS's INT 13h extensions, which the bf6's Award BIOS has). tools/loopa/run.py calls it when a
# game's "cylinders" (16-head ones, as for mkimage.sh) pass 1023, with the same size in 255-head cylinders. Images
# up to 1023 cylinders stay mkimage.sh's, byte for byte (its cache key covers its own text: it is left as it is).
# Runs inside the dev container. Keyed by the file list, sizes and geometry; created sparse.
set -euo pipefail
key=$1 src=$2 dosdir=$3 cyl=$4
[ "$cyl" -ge 1 ] && [ "$cyl" -le 261 ] || { echo "mkimage-lba: cylinders $cyl out of 1..261 (255 heads: 2 GB)" >&2; exit 2; }
cache=${MGA_CACHE:-$HOME/.cache/mga-glide}/games
mkdir -p "$cache"
h=$( (cd "$src" && find . -type f -printf '%p %s\n' | sort; echo "lba cyl=$cyl"; cat "$0") | sha256sum | cut -c1-12)
img=$cache/$key-lba-$h.img
exec 9>"$cache/.$key.lock"
flock 9
if [ -s "$img" ]; then echo "$img"; exit 0; fi
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
rm -f "$img.part"
truncate -s $((63*255*cyl*512)) "$img.part"
printf 'drive d: file="%s" partition=1\nmtools_skip_check=1\n' "$img.part" > "$tmp/rc"
export MTOOLSRC=$tmp/rc
mpartition -I d: 2>/dev/null || true
mpartition -c -t "$cyl" -h 255 -s 63 -T 0x0e -a d:
mformat -t "$cyl" -h 255 -s 63 -c 64 -v GAMES d:
mmd "d:/$dosdir"
mcopy -s -Q "$src"/* "d:/$dosdir/"
mv "$img.part" "$img"
echo "$img"
