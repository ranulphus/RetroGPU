#!/usr/bin/env bash
# Build the pinned NASM into $NASM_PREFIX from its release source (the Build engine's assembly, JFBuild's a.nasm,
# for gl/tools/duke3d's DJGPP build). Needs the host's C compiler and make; about 20 s.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${NASM_PREFIX:?}" "${NASM_URL:?}" "${NASM_SHA256:?}"
if [ -x "$NASM_PREFIX/bin/nasm" ]; then echo "setup-nasm: $NASM_PREFIX already installed"; exit 0; fi
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
"$here/fetch.sh" "$NASM_URL" "$NASM_SHA256" "$tmp/nasm.tar.xz"
tar -xJf "$tmp/nasm.tar.xz" -C "$tmp"
src=$(find "$tmp" -maxdepth 1 -type d -name 'nasm-*' | head -1)
(cd "$src" && ./configure --prefix="$NASM_PREFIX.part" > "$tmp/configure.log" 2>&1 && make -j"$(nproc)" nasm ndisasm > "$tmp/make.log" 2>&1) \
  || { tail -20 "$tmp/configure.log" "$tmp/make.log" >&2; echo "setup-nasm: build failed" >&2; exit 1; }
rm -rf "$NASM_PREFIX.part"; mkdir -p "$NASM_PREFIX.part/bin"
cp "$src/nasm" "$src/ndisasm" "$NASM_PREFIX.part/bin/"
rm -rf "$NASM_PREFIX"; mv "$NASM_PREFIX.part" "$NASM_PREFIX"
echo "setup-nasm: $("$NASM_PREFIX/bin/nasm" -v) installed into $NASM_PREFIX"
