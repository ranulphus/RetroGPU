#!/usr/bin/env bash
# regress.sh - the regression of every part of RetroGPU: the platform and
# HAL, the Glide runtime (glide/) and DOS-GL (gl/), in three tiers (the
# owner's test tiers, 2026-11-06: the host on every change, a short Loop A
# smoke, everything before a merge; the P4 bench is the silicon tier).
#
#   tools/regress.sh host     builds and host tests of every part (minutes)
#   tools/regress.sh smoke    host, then a Loop A boot and a few conformance
#                             tests of each API on the G400 (about 10 minutes)
#   tools/regress.sh merge    host, then every Loop A suite on every card, the
#                             Glide game replays and the DOS-GL game ports:
#                             before a merge to main; run it alone on the host
#
# ONLY="PATTERN ..." runs only the steps whose names match (shell patterns:
# ONLY="replay-*" after a replay failed), with the tier's other steps skipped;
# a ViRGE step's name before the families' rename (virge-*, rgdev-virge*,
# glide-conform-virge: docs/families.md) matches too.
#
# Each step's log is out/regress/TIER-STAMP/STEP.log; the summary, with each
# step's time, is printed and kept there as summary.txt. Exit status 0 when
# every step passes. A step whose fixtures are missing (the replays' traces
# in ~/.cache/mga-glide) is SKIP, not PASS.
#
# REGRESS_JOBS=N runs the merge tier's Loop A steps N at a time (default 1:
# one after another), after its builds; LOOPA_MAX_VMS caps the emulators
# they start between them (tools/loopa/run.py), as Loop A's idle timeouts
# are wall-clock and an overloaded host reads as a hang. On a machine of
# its own: tools/regress-remote.sh.
set -u
tier=${1:-}
case "$tier" in host|smoke|merge) ;; *) sed -n '2,22p' "$0" >&2; exit 2 ;; esac
root=$(cd "$(dirname "$0")/.." && pwd -P)
cd "$root" || exit 1
box86_dir=${REGRESS_BOX86_DIR:-}
unset BOX86_DIR MGAHAL_DIR MGA_GLIDE
# (regress-remote.sh: the commit's series' emulator from a directory of its own there, never the shared link)
if [ -n "$box86_dir" ]; then export BOX86_DIR=$box86_dir; fi
cache=${MGA_CACHE:-$HOME/.cache/mga-glide}
out=$root/out/regress/$tier-$(date +%Y%m%d-%H%M%S)
mkdir -p "$out"
summary=$out/summary.txt
jobs_max=${REGRESS_JOBS:-1}
mkdir -p "$out/.res"
echo "regress $tier: $(git log -1 --format='%h %s' | cut -c1-70)$(git diff --quiet HEAD -- || echo ' (dirty)')" | tee "$summary"

# step NAME COMMAND...: run, time, log and record PASS/FAIL (unless ONLY leaves it out).
step() {
    local name=$1; shift
    if [ -n "${ONLY:-}" ]; then
        local p hit= old
        old=$(echo "$name" | sed -e 's/^s3-/virge-/' -e 's/^rgdev-s3-15/rgdev-virge15/' -e 's/^rgdev-s3/rgdev-virge/' \
              -e 's/^glide-conform-s3$/glide-conform-virge/')
        for p in $ONLY; do case $name in $p) hit=1;; esac; case $old in $p) hit=1;; esac; done
        [ -n "$hit" ] || return 0
    fi
    local s=$SECONDS rc
    "$@" > "$out/$name.log" 2>&1; rc=$?
    local t=$(( SECONDS - s )) res=PASS
    [ $rc -eq 0 ] || res="FAIL rc=$rc"
    echo "$res" > "$out/.res/$name"
    { printf '  %-28s %-10s %5ds\n' "$name" "$res" "$t"
      [ $rc -eq 0 ] || tail -3 "$out/$name.log" | sed 's/^/      /'; } | tee -a "$summary"
}
# pstep NAME COMMAND...: a step in a lane of its own, REGRESS_JOBS at a time.
pstep() {
    if [ "$jobs_max" -le 1 ]; then step "$@"; return; fi
    while [ "$(jobs -rp | wc -l)" -ge "$jobs_max" ]; do wait -n; done
    step "$@" &
}
# plane FUNCTION: a shell function's steps one after another, in a lane of their own (steps that write the same files:
# Glide's conformance runner writes out/conform/<test>/ whatever the card, so its Matrox and ViRGE suites side by side
# deleted each other's runs: SETUP-ERRORs, hangs and a missing frame in the stack's merge tier, 2026-11-24).
plane() {
    if [ "$jobs_max" -le 1 ]; then "$@"; return; fi
    while [ "$(jobs -rp | wc -l)" -ge "$jobs_max" ]; do wait -n; done
    "$@" &
}
skip() { printf '  %-28s %-10s %s\n' "$1" SKIP "$2" | tee -a "$summary"; }
pskip() { skip "$@"; }

# replays NAME TRACE OVL FRAMES: one game's trace on the G200, G400 and G450
# at once (each card's VM and its Voodoo reference run side by side; the
# cards do not slow each other on this host), each card's result in the log.
replays() {
    local name=$1 trace=$2 ovl=$3 frames=$4 card pids=() rc=0
    for card in g200 g400 g450; do
        MGA_CARD=$card timeout 3000 tools/dev python3 tools/games/replay.py "$trace" --ovl-ref "$ovl" \
            --frames "$frames" --name "regress-$name-$card" > "$out/replay-$name-$card.log" 2>&1 &
        pids+=($!)
    done
    for card in g200 g400 g450; do
        wait "${pids[0]}" || rc=1
        pids=("${pids[@]:1}")
        echo "$card: $(tail -1 "$out/replay-$name-$card.log")"
    done
    return $rc
}

# Loop A's status file for a run.py --name: PASS wanted.
loopa_pass() {
    local name=$1; shift
    tools/dev python3 tools/loopa/run.py --name "$name" "$@" || true
    [ "$(cat "out/$name/status" 2>/dev/null)" = PASS ]
}

# ---- host: builds and host tests of every part -----------------------------
step build-platform-glide tools/dev make -s runtime runtime-prof gltrace dostests hal-ow hal-djgpp hal-host \
                               smoke-djgpp dostests-djgpp hreplay rig v86test build/djgpp/WARPTRI.EXE build/djgpp/CLOCKMON.EXE \
                               build/djgpp/VPROBE.EXE build/djgpp/VTWOD.EXE build/djgpp/VTRI.EXE build/djgpp/VMODE24.EXE build/djgpp/VATTACH.EXE \
                               build/djgpp/PATTACH.EXE build/djgpp/DTWOD.EXE build/djgpp/RATTACH.EXE build/djgpp/SISTWOD.EXE \
                               build/djgpp/SATTACH.EXE
step build-rg             make -s build/djgpp/RGDEV.EXE      # (on the host, as gl-build: GLOS's headers)
step glide-checks          tools/dev make -s check-header check-exports check-clib
step no-3dfx               python3 tools/ci/no_3dfx.py
step loopa-cfgcheck        make -s loopa-cfgcheck
step bench-check           make -s bench-check
glos_inc=${GLOS:-$HOME/GLOS}; [ -d "$glos_inc/include/glos" ] || glos_inc=   # (test_glwin: GLOS's header, mounted)
step tests-host            env ${glos_inc:+MGA_EXTRA_DIR=$glos_inc} tools/dev make -s tests-host ${glos_inc:+GLOS=$glos_inc}
step hal-kernel-check      tools/dev make -s hal-kernel-check  # (the files GLOS's kernel builds, with its flags)
# (GLOS's loadable s3, 3dlabs, radeon and sis modules' objects, built against GLOS's kernel headers with its flags:
# docs/s3.md, docs/3dlabs.md, docs/radeon.md and docs/sis.md, "The attach")
if [ -d "${GLOS:-$HOME/GLOS}/kernel/include" ]; then
    step kmod-s3           env MGA_EXTRA_DIR="${GLOS:-$HOME/GLOS}" tools/dev make -s kmod-s3 GLOS="${GLOS:-$HOME/GLOS}"
    step kmod-3dlabs       env MGA_EXTRA_DIR="${GLOS:-$HOME/GLOS}" tools/dev make -s kmod-3dlabs kmod-3dlabs-modes \
                               GLOS="${GLOS:-$HOME/GLOS}"
    step kmod-radeon       env MGA_EXTRA_DIR="${GLOS:-$HOME/GLOS}" tools/dev make -s kmod-radeon GLOS="${GLOS:-$HOME/GLOS}"
    step kmod-sis          env MGA_EXTRA_DIR="${GLOS:-$HOME/GLOS}" tools/dev make -s kmod-sis GLOS="${GLOS:-$HOME/GLOS}"
else skip kmod-s3 "no GLOS checkout at ${GLOS:-$HOME/GLOS} (GLOS)"; skip kmod-3dlabs "no GLOS checkout"
     skip kmod-radeon "no GLOS checkout"; skip kmod-sis "no GLOS checkout"; fi
step gl-build              make -s -C gl lib examples conform-dos
step gl-layout             make -s -C gl check-layout      # (libGL's cold region at its caps: gl/docs/layout.md)
step gl-tests-host         make -s -C gl tests-host
step gl-layers             sh gl/tools/layers.sh
step gl-conform-host       tools/dev make -s -C gl conform-host
step gl-soft-conform       make -s -C gl soft-conform              # (the software renderer against OSMesa: gl/docs/b2.md)
step gl-soft-conform-32    make -s -C gl soft-conform BPP=32
step gl-soft-conform-8     make -s -C gl soft-conform BPP=8
step gl-soft-tilecheck     make -s -C gl soft-tilecheck            # (its tiles = drawing at once, byte for byte)

# ---- smoke: a short Loop A run of each part ---------------------------------
if [ "$tier" = smoke ]; then
    step loopa-hello       loopa_pass smoke-hello --exe build/ow/dos/HELLO.EXE --idle 25 --boot-grace 20
    step glide-conform-g400 env MGA_CARD=g400 tools/dev python3 glide/tools/conform/run.py check t01 t13 t27
    step gl-conform-g400   make -s -C gl conform CARD=g400 TESTS="t01 t16 t32"
    step s3-vtwod          loopa_pass smoke-vtwod --machine 486dx4 --card virge --exe build/djgpp/VTWOD.EXE --idle 120 --timeout 900
    step s3-vtri           loopa_pass smoke-vtri --machine bf6 --card virge --exe build/djgpp/VTRI.EXE --idle 180 --timeout 900
    step rgdev-s3          loopa_pass smoke-rgdev --machine bf6 --card virge --exe build/djgpp/RGDEV.EXE --idle 200 --timeout 900
fi

# ---- merge: everything ------------------------------------------------------
# DOS-GL's own builds and the game ports' (DOS-Ports, the checkout beside this one: DOSPORTS, default ~/DOS-Ports,
# built against this tree, its builds and runs kept in this tree's build/ and out/ so tiers in several worktrees never
# share them) first; then every Loop A step, in REGRESS_JOBS lanes.
dosports=${DOSPORTS:-$HOME/DOS-Ports}
dp() { make -s -C "$dosports" RETROGPU="$root" DOSPORTS_BUILD="$root/build/dos-ports" DOSPORTS_OUT="$out/dos-ports" "$@"; }
if [ "$tier" = merge ]; then
    step gl-build            make -s -C gl rig sdl sdl-examples sdl-host
    if [ -f "$dosports/Makefile" ]; then step gl-build-ports dp quake halflife doom classicube
        # (the cold region's check on four games from their own objects: QDOSDGL, Q2DGL, PRBOOMP and DUKEDGL, Duke3D's
        # DOS build alone for it; gl/docs/layout.md)
        step gl-build-duke   env RETROGPU="$root" DOSPORTS_BUILD="$root/build/dos-ports" "$dosports/tools/duke3d/build.sh"
        step gl-layout-ports make -s -C gl check-layout-ports DOSPORTS_BUILD="$root/build/dos-ports"
    else skip gl-build-ports "no DOS-Ports checkout at $dosports (DOSPORTS)"; skip gl-layout-ports "no DOS-Ports checkout"; fi
    pstep loopa-selftest     tools/dev make -s loopa-selftest
    pstep loopa-selftest-ext tools/dev make -s loopa-selftest-ext
    pstep loopa-twodtest     tools/dev make -s loopa-twodtest
    # The S3 ViRGE/DX's layer (docs/s3.md): its probe, and its 2D, cursor and display start on both boards.
    pstep s3-vprobe          loopa_pass regress-vprobe --machine 486dx4 --card virge --exe build/djgpp/VPROBE.EXE --idle 90 --timeout 400
    pstep s3-vtwod-486       loopa_pass regress-vtwod-486 --machine 486dx4 --card virge --exe build/djgpp/VTWOD.EXE --idle 120 --timeout 900
    pstep s3-vtwod-p2        loopa_pass regress-vtwod-p2 --machine bf6 --card virge --exe build/djgpp/VTWOD.EXE --idle 120 --timeout 900
    # (the attach GLOS's s3 module makes: VTWOD's cases through its device, at 8, 15, 16 and 24 bits)
    pstep s3-vattach-486     loopa_pass regress-vattach-486 --machine 486dx4 --card virge --exe build/djgpp/VATTACH.EXE --idle 120 --timeout 1500
    pstep s3-vattach-p2      loopa_pass regress-vattach-p2 --machine bf6 --card virge --exe build/djgpp/VATTACH.EXE --idle 120 --timeout 900
    pstep s3-vtri-486        loopa_pass regress-vtri-486 --machine 486dx4 --card virge --exe build/djgpp/VTRI.EXE --idle 400 --timeout 1500
    pstep s3-vtri-p2         loopa_pass regress-vtri-p2 --machine bf6 --card virge --exe build/djgpp/VTRI.EXE --idle 180 --timeout 900
    # GLOS's own 24-bit packed mode (virge_mode_set24): over the BIOS's 32-bit modes on the 486, its 16-bit ones on the P2.
    pstep s3-vmode24-486     loopa_pass regress-vmode24-486 --machine 486dx4 --card virge --exe build/djgpp/VMODE24.EXE --idle 120 --timeout 900
    pstep s3-vmode24-16-p2   loopa_pass regress-vmode24-16-p2 --machine bf6 --card virge --exe build/djgpp/VMODE24.EXE --args base=16 --idle 120 --timeout 900
    pstep rgdev-s3-486       loopa_pass regress-rgdev-486 --machine 486dx4 --card virge --exe build/djgpp/RGDEV.EXE --idle 300 --timeout 1200
    pstep rgdev-s3-15-p2     loopa_pass regress-rgdev15-p2 --machine bf6 --card virge --exe build/djgpp/RGDEV.EXE --args bpp=15 --idle 200 --timeout 900
    pstep rgdev-g400         loopa_pass regress-rgdev-g400 --card g400 --exe build/djgpp/RGDEV.EXE --idle 200 --timeout 900
    pstep rgdev-g200         loopa_pass regress-rgdev-g200 --card g200 --exe build/djgpp/RGDEV.EXE --idle 200 --timeout 900
    pstep hreplay-check      tools/dev make -s hreplay-check
    glide_conform() { step glide-conform-ci tools/dev make -s conform-ci; step glide-conform-s3 tools/dev make -s conform-s3; }
    plane glide_conform
    # The acceptance games' traces through Glide, three cards at once. Screamer
    # Rally's 389 frames stop at 240 (the owner's choice, 2026-11-09): loading
    # screens to frame 95, the race from 96; every call pattern of the trace has
    # appeared by frame 99, and its first textures written over older ones (the
    # runtime must see the change) are at frames 197-234. Frames 241-389 repeat
    # those with more track at about 3 s a frame in 86Box's Matrox model.
    if [ -f "$cache/traces/gta-voodoo-300.bin" ] && [ -f "$cache/fixtures/ovl/gta.ovl" ]; then
        pstep replay-gta replays gta "$cache/traces/gta-voodoo-300.bin" "$cache/fixtures/ovl/gta.ovl" 60,150,240,295
    else pskip replay-gta "no GTA trace or OVL in $cache"; fi
    if [ -f "$cache/traces/sr-389.bin" ] && [ -f "$cache/fixtures/ovl/sr.ovl" ]; then
        pstep replay-sr replays sr "$cache/traces/sr-389.bin" "$cache/fixtures/ovl/sr.ovl" 60,150,200,240
    else pskip replay-sr "no Screamer Rally trace or OVL in $cache"; fi
    for card in g450 g400 g200; do
        pstep gl-conform-$card make -s -C gl conform CARD=$card
    done
    pstep gl-g4exp           python3 gl/tools/silicon/g4exp.py loopa --card g450,g400,g200
    pstep gl-sdl-g400        make -s -C gl loopa-sdl CARD=g400
    if [ -f "$dosports/Makefile" ]; then
        # (-o: gl-build-ports built the ports; two lanes rebuilding them at once raced in one tree, 2026-12-03)
        pstep gl-classicube-g400 dp -o classicube loopa-classicube CARD=g400
        pstep gl-quake-g400      dp -o quake loopa-quake GAME=quake CARD=g400
        pstep gl-quake2-g400     dp -o quake loopa-quake GAME=quake2 CARD=g400
    else for c in gl-classicube-g400 gl-quake-g400 gl-quake2-g400; do pskip $c "no DOS-Ports checkout at $dosports"; done; fi
fi
wait

fails=$(grep -l "^FAIL" "$out"/.res/* 2>/dev/null | wc -l)
echo "regress $tier: $([ $fails -eq 0 ] && echo PASS || echo "$fails FAILED"), $((SECONDS / 60)) min (logs: $out)" | tee -a "$summary"
[ $fails -eq 0 ]
