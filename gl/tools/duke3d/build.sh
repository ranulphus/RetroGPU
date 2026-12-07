#!/usr/bin/env bash
# Build JFDuke3D for DOS on DOS-GL's SDL3 (build/sdl/dos) and DOS-GL (build/lib) with DJGPP.
#
#   build.sh [--work] [--host]
#
# Source: the head of branch DUKE_BRANCH (tools/duke3d/deps.mk) of the fork $DUKE_DIR (default
# ~/jfduke3d-dos; a local repository, not published), exported with git archive into build/duke3d/src (trunk:
# no pinned commit). --work builds the checkout's working tree as it is (tracked and new files) instead.
# dgk's log, test reporting and music come from the checkout beside this tree ($DGK, default ~/dgk), the music's
# FM driver and instruments from GLOS's ($GLOS, default ~/GLOS), the Loop A shim from this tree (tests/shim).
# --host also builds the game for Linux against build/sdl/host: build/duke3d/host/duke3d with the same renderers
# as the DOS build (the classic one and Polymost on GL 1.1: the reference the DOS runs' DUKE-HASH lines and frames
# are compared with) and build/duke3d/host-gl2/duke3d with upstream's GLSL Polymost (USE_OPENGL=1), the
# reference for the GL 1.1 back end's frames.
#
# DUKE_CFLAGS adds C flags to the DOS build. DUKE_ASM=0 builds the classic renderer's portable C loops instead of
# Ken's assembly (the Linux builds always use the C loops: the assembly is 32-bit x86). NASM: make setup-nasm.
#
# Output in build/duke3d:
#   DUKEDGL.EXE  the game (stripped): the classic renderer in 8-bit modes, Polymost on DOS-GL (OpenGL 1.1
#                fixed function, USE_OPENGL=11) in 16- and 32-bit ones     DUKEDGL.SYM  the same, with symbols
#   STAGED.TXT   the commit the build used
set -euo pipefail
unset MAKEFLAGS MFLAGS MAKELEVEL
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)          # gl/
top=$(cd "$root/.." && pwd)              # the repository: the HAL, the Loop A shim
D=${DJGPP_PREFIX:-$HOME/.local/opt/djgpp-gcc1220}
nasm=${NASM:-${NASM_PREFIX:-$HOME/.local/opt/nasm-2.16.03}/bin/nasm}   # (make setup-nasm)
work=0 host=0
for a in "$@"; do
  case $a in
    --work) work=1 ;;
    --host) host=1 ;;
    *) echo "usage: build.sh [--work] [--host]" >&2; exit 2 ;;
  esac
done
dep() { sed -n "s/^$1 *:= *//p" "$here/deps.mk"; }
out=$root/build/duke3d
src=$out/src
fork=${DUKE_DIR:-$(dep DUKE_DIR)}
fork=${fork/#\~/$HOME}
branch=${DUKE_BRANCH:-$(dep DUKE_BRANCH)}
dgk=${DGK:-$HOME/dgk}
glos=${GLOS:-$HOME/GLOS}          # GLOS's FM driver and instruments for dgk/midi.h (dgk's libs.mk)
[ -d "$fork/.git" ] || { echo "duke3d: no fork checkout at $fork (DUKE_DIR)" >&2; exit 1; }
[ -f "$dgk/src/log.c" ] || { echo "duke3d: no dgk checkout at $dgk (DGK)" >&2; exit 1; }
[ -f "$glos/kernel/drv/fm.c" ] || { echo "duke3d: no GLOS checkout at $glos (GLOS)" >&2; exit 1; }
[ -x "$nasm" ] || { echo "duke3d: no NASM at $nasm (make setup-nasm)" >&2; exit 1; }
for f in "$root/build/sdl/dos/lib/libSDL3.a" "$root/build/lib/libGL.a"; do
  [ -f "$f" ] || { echo "duke3d: no $f (make lib sdl)" >&2; exit 1; }
done
mkdir -p "$out"
rm -rf "$src"; mkdir -p "$src"
if [ $work = 1 ]; then
  (cd "$fork" && git ls-files -z -co --exclude-standard | tar --null -T - -cf -) | tar -x -C "$src"
  commit=$(git -C "$fork" rev-parse --short=8 HEAD)
  git -C "$fork" diff --quiet HEAD || commit=$commit-dirty
  echo "work $commit" > "$out/STAGED.TXT"
  echo "duke3d: working tree of $fork ($commit)"
else
  c=$(git -C "$fork" rev-parse --verify "$branch^{commit}")
  git -C "$fork" archive "$c" | tar -x -C "$src"
  commit=${c:0:8}
  echo "fork $c ($branch)" > "$out/STAGED.TXT"
  echo "duke3d: fork $branch at $commit"
fi
# The makefiles stamp the version with git describe, which an export cannot: BUILD_VERSION, the commit staged.
log=$out/build.log
: > "$log"
run() { "$@" >> "$log" 2>&1 || { grep -E "error|Error|undefined" "$log" | tail -20; echo "duke3d: failed: $*" >&2; exit 1; }; }

# builds DIR with make VARS: the engine and audio libraries first (the game's makefile does not see their sources)
mk() {
  local dir=$1; shift
  set -- BUILD_VERSION="$commit" "$@"
  run make -C "$dir/jfbuild" -j"$(nproc)" "$@" enginelib
  run make -C "$dir/jfaudiolib" -j"$(nproc)" "$@" libjfaudiolib.a
  run make -C "$dir" -j"$(nproc)" "$@" "duke3d$exe"
}

if [ $host = 1 ]; then
  [ -f "$root/build/sdl/host/lib/libSDL3.a" ] || { echo "duke3d: no build/sdl/host (make sdl-host)" >&2; exit 1; }
  pc="$root/build/sdl/host/lib/pkgconfig"
  exe=
  for v in host:11 host-gl2:1; do
    d=$out/${v%:*}
    rm -rf "$d"; cp -a "$src" "$d"
    mk "$d" SDLVERSION=3 WITHOUT_GTK=1 USE_ASM=0 USE_POLYMOST=1 USE_OPENGL=${v#*:} DGK="$dgk" GLOS="$glos" \
      "SDLCONFIG_CFLAGS=$(PKG_CONFIG_PATH=$pc pkg-config --cflags sdl3)" \
      "SDLCONFIG_LIBS=$(PKG_CONFIG_PATH=$pc pkg-config --static --libs sdl3)"
    echo "duke3d: build/duke3d/${v%:*}/duke3d (Linux, USE_OPENGL=${v#*:})"
  done
fi

# DOS: DJGPP with SDL3 and DOS-GL from this tree; the classic renderer (Ken Silverman's assembly loops, JFBuild's
# a.nasm through NASM: USE_ASM=1) and Polymost on GL 1.1.
export PATH=$D/bin:$PATH LD_LIBRARY_PATH=$D/hostlib
p=i586-pc-msdosdjgpp
exe=.exe
mk "$src" CC=$p-gcc CXX=$p-g++ AR=$p-ar RANLIB=$p-ranlib HOSTCC=gcc HOSTCXX=g++ HOSTCXXFLAGS=-O2 \
  USE_POLYMOST=1 USE_OPENGL=11 USE_ASM=${DUKE_ASM:-1} NASM="$nasm" RETROGPU="$top" DGK="$dgk" GLOS="$glos" \
  "SDLCONFIG_CFLAGS=-I$root/build/sdl/dos/include -I$root/include" \
  "SDLCONFIG_LIBS=-L$root/build/sdl/dos/lib -L$root/build/lib -lSDL3 -lGL -lm" \
  "CFLAGS=-O2 -march=pentium -fomit-frame-pointer ${DUKE_CFLAGS:-}" "CXXFLAGS=-O2 -march=pentium -fomit-frame-pointer"
cp "$src/duke3d.exe" "$out/DUKEDGL.SYM"
"$D/bin/$p-strip" -o "$out/DUKEDGL.EXE" "$out/DUKEDGL.SYM"
(cd "$out" && ls -l DUKEDGL.EXE) | awk '{print "duke3d: build/duke3d/" $NF " " $5 " bytes"}'
