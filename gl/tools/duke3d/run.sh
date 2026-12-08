#!/usr/bin/env bash
# Run JFDuke3D on DOS-GL in Loop A (86Box, RetroGPU's runner), with the shareware data.
#
#   run.sh MODE [CARD] [-- DUKEDGL ARGS...]
#
#   MODE   hash   E1L1 (skill 2) for TICS game tics (default 300), a DUKE-HASH line every 30 and the frame at
#                 tic SHOT (default 150) saved: first on Linux (build/duke3d/host, headless: the reference), then
#                 in Loop A; the hash lines must be the same, the run must end HX-DONE 0 with the frame saved.
#                 INPUT=FILE (tools/duke3d/input/FILE.txt) drives the player by script on both. VIDMODE=gl: Polymost
#                 (DOS-GL; Linux: GL 1.1 on Mesa) in a BPP-bit mode (default 16) instead of the classic renderer, the
#                 frames compared within a tolerance: at most DIFFMAX (default 5) per cent of the pixels more than
#                 DIFFTOL (default 64) levels apart in a channel (a 16-bit card, its filtering and its alpha-tested
#                 edges against Mesa's; a missing texture, a black frame or wrong fog is far beyond it). The classic
#                 frame: at most CLASSICMAX (default 3) per cent of the pixels differ (DOS draws with Ken's assembly
#                 loops, Linux with JFBuild's C ones: slopes and the parallax sky round differently).
#          sound  E1L1 for TICS tics (default 600) with sound and music (SOUND defaults to sb16 here): the music on
#                 the card's FM chip through dgk/midi.h, SDL's Sound Blaster underruns counted (UNDERRUNS, the most
#                 that may, default 10%), HX-DONE 0. Sound is off in the hash runs: a CON script may ask whether a
#                 sound still plays, which depends on the clock.
#          play   the menus by keys (tools/duke3d/keys/PLAY.keys, default play: New Game, E1L1, save, load,
#                 quit), with sound and music (SOUND defaults to sb16 here), then VECCHK, SBCHK and KEYWAIT; checked
#                 from the log. KEYS replaces the script.
#          demo   the Atomic Edition's own demo DEMO (1, 2 or 3; default 1: DEMO1-3.DMO in its GRP, v1.5, the private
#                 fixture: fixtures.py --atomic) as a timedemo, one tic a frame: a DUKE-HASH line every 120 tics (the
#                 state hash and the player's place) and at the demo's end, first on Linux (the reference), then in
#                 Loop A; the lines must be the same, and the player's place every 120 tics as the original v1.5
#                 game's own playback of the demo (tools/duke3d/atomic-ref.json); the run must end HX-DONE 0;
#                 DUKE-TIMED gives the frame rate (86Box's: never a performance figure). VIDMODE=gl: Polymost on
#                 DOS-GL, as for hash.
#          cmd    DUKEDGL.EXE with ARGS (default -nosetup)
#   CARD   g450 (default), g400 or g200
# The program's output is in out/NAME/files (C:\OUT: its log and frames) and on the serial log (DUKE- lines
# between HX-START and HX-DONE under -dktest). Environment: MEM (the PC's RAM in MB, default 64), SOUND (86Box
# sound card, default none; sb16 also sets BLASTER), MOUSE (none by default), PRE (one more RUN.BAT line), NAME
# (result directory out/NAME, default duke3d-MODE-CARD), NORUN=1 (check out/NAME from an earlier run),
# DUKE_BUILD (another build directory holding DUKEDGL.EXE). DJGPP's long file names are off (LFN=n).
# Needs build/duke3d (tools/duke3d/build.sh [--host]) and the fixture (tools/duke3d/fixtures.py).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
mode=${1:?usage: run.sh MODE [CARD] [-- ARGS...]}; shift
card=g450
if [ $# -gt 0 ] && [ "$1" != "--" ]; then card=$1; shift; fi
[ "${1:-}" = "--" ] && shift
hal=$(cd "$root/.." && pwd)   # the HAL and harness: RetroGPU, this tree's parent
[ -f "$hal/build/ow/dos/UTEXIT.COM" ] || make -C "$root" -s dostools
b=${DUKE_BUILD:-$root/build/duke3d}
[ -f "$b/DUKEDGL.EXE" ] || { echo "run.sh: no $b/DUKEDGL.EXE (tools/duke3d/build.sh)" >&2; exit 2; }
cache=${MGA_CACHE:-$HOME/.cache/mga-glide}
game=duke3d; fix=tools/duke3d/fixtures.py
[ "$mode" = demo ] && game=duke3d-atomic fix="tools/duke3d/fixtures.py --atomic"
data=$cache/fixtures/games/$game/DUKE3D
[ -f "$data/DUKE3D.GRP" ] || { echo "run.sh: no $data ($fix)" >&2; exit 2; }
tag=$mode; [ "$mode" = demo ] && tag=demo${DEMO:-1}
name=${NAME:-duke3d-$tag-$card}
out=$root/out/$name
common=(--games-file "$here/games.json" --game "$game" --card "$card" --out "$out"
        --pre "SET DGK_SERIAL=1" --pre "SET LFN=n"
        --file "$b/DUKEDGL.EXE=D:/DUKE3D/DUKEDGL.EXE"
        --mem "${MEM:-64}" --timeout "${TIMEOUT:-2400}" --idle 300)
case $mode in sound|play) SOUND=${SOUND:-sb16} ;; esac
if [ "${SOUND:-none}" != none ]; then
  common+=(--sound "$SOUND" --pre "SET BLASTER=A220 I5 D1 H5 T6")
else
  # no card and no BLASTER: SDL finds no audio device and the game goes on silent (SDL's dummy driver, set by
  # SDL_AUDIO_DRIVER=dummy, hung the game once its audio stream opened: 2026-12-04, play mode)
  common+=(--sound "")
fi
common+=(--mouse "${MOUSE:-none}")
[ -n "${PRE:-}" ] && common+=(--pre "$PRE")
start=(--cmd "D:" --cmd "CD \\DUKE3D")
# The display settings the game reads (duke3d.cfg's [Screen Setup]; everything else at its default)
cfg=$out.cfg
mkdir -p "$(dirname "$cfg")"
if [ "${VIDMODE:-}" = gl ]; then bpp=${BPP:-16}; else bpp=8; fi
printf '[Screen Setup]\r\nScreenWidth = %s\r\nScreenHeight = %s\r\nScreenMode = 1\r\nScreenBPP = %s\r\n' \
  "${WIDTH:-640}" "${HEIGHT:-480}" "$bpp" > "$cfg"
# VSYNC=0 or 1: the game's GLVsync (unset: the game's default); 0 lets DOS-GL's swaps run without the retrace (and,
# where the device can, without waiting for the card)
[ -n "${VSYNC:-}" ] && printf 'GLVsync = %s\r\n' "$VSYNC" >> "$cfg"
snd=0; case $mode in sound|play) snd=1 ;; esac
printf '[Sound Setup]\r\nFXDevice = 0\r\nMusicDevice = 0\r\nSoundToggle = %s\r\nMusicToggle = %s\r\n' "$snd" "$snd" >> "$cfg"
common+=(--file "$cfg=D:/DUKE3D/DUKE3D.CFG")
case $mode in
  hash)
    tics=${TICS:-300} shot=${SHOT:-150}
    # -dkfixed: one tic a frame, so the frames do not depend on the clock (without it the captured frame interpolates
    # moving things by the real time since the last tic, and two runs differed in about 100 pixels)
    args=(-nosetup -ns -nm -v1 -l1 -s2 -dktest DUKEHASH -dknoexit -dkfixed -dktics "$tics" -dkshot "$shot:HASH")
    if [ -n "${INPUT:-}" ]; then
      f=$here/input/$INPUT.txt
      [ -f "$f" ] || { echo "run.sh: no $f" >&2; exit 2; }
      common+=(--file "$f=D:/DUKE3D/INPUT.TXT")
      args+=(-dkinput INPUT.TXT)
    fi
    set -- "${common[@]}" "${start[@]}" --cmd "DUKEDGL.EXE ${args[*]} $* > C:\\OUT\\DUKE.LOG" \
      --cmd "COPY HASH*.* C:\\OUT > NUL" --cmd "COPY DUKE3D.LOG C:\\OUT > NUL" ;;
  demo)
    demo=${DEMO:-1}
    case $demo in 1|2|3) ;; *) echo "run.sh: DEMO=$demo: the Atomic Edition has demos 1, 2 and 3" >&2; exit 2 ;; esac
    args=(-nosetup -ns -nm -ddemo$demo -dktest DUKEDEMO -dknoexit -dktimedemo -dkhash 120)
    set -- "${common[@]}" "${start[@]}" --cmd "DUKEDGL.EXE ${args[*]} $* > C:\\OUT\\DUKE.LOG" \
      --cmd "COPY DUKE3D.LOG C:\\OUT > NUL" ;;
  sound)
    args=(-nosetup -v1 -l1 -s2 -dktest DUKESND -dknoexit -dktics "${TICS:-600}")
    set -- "${common[@]}" "${start[@]}" --cmd "DUKEDGL.EXE ${args[*]} $* > C:\\OUT\\DUKE.LOG" \
      --cmd "SBCHK" --cmd "COPY DUKE3D.LOG C:\\OUT > NUL" ;;
  play)
    KEYS=${KEYS:-$(sed 's/#.*//; s/^[[:space:]]*//; s/[[:space:]]*$//' "$here/keys/${PLAY:-play}.keys" | grep -v '^$' | paste -sd, -)}
    set -- "${common[@]}" --keys "$KEYS" ${SHOTS:+--shots "$SHOTS"} "${start[@]}" --cmd "VECCHK save" \
      --cmd "DUKEDGL.EXE -nosetup -dktest DUKEPLAY -dknoexit $* > C:\\OUT\\DUKE.LOG" --cmd "VECCHK check" \
      --cmd "SBCHK" --cmd "KEYWAIT 20" --cmd "COPY DUKE3D.LOG C:\\OUT > NUL" --cmd "COPY DUKE3D.CFG C:\\OUT > NUL" \
      --cmd "COPY GAME0.SAV C:\\OUT > NUL" ;;
  cmd)
    args=${*:-"-nosetup"}
    set -- "${common[@]}" "${start[@]}" --cmd "DUKEDGL.EXE $args > C:\\OUT\\DUKE.LOG" \
      --cmd "COPY DUKE3D.LOG C:\\OUT > NUL" --cmd "COPY DUKE3D.CFG C:\\OUT > NUL" ;;
  *) echo "run.sh: unknown mode $mode" >&2; exit 2 ;;
esac
cd "$root"
rc=0
if { [ "$mode" = hash ] || [ "$mode" = demo ]; } && [ -z "${NORUN:-}" ]; then
  # the reference: the same run on Linux, headless, the classic renderer, no sound
  h=$b/host/duke3d
  [ -x "$h" ] || { echo "run.sh: no $h (tools/duke3d/build.sh --host)" >&2; exit 2; }
  ref=$out.ref
  rm -rf "$ref"; mkdir -p "$ref"
  cp "$data"/* "$ref/"; touch "$ref/user_profiles_disabled"
  [ -n "${INPUT:-}" ] && cp "$here/input/$INPUT.txt" "$ref/INPUT.TXT"
  cp "$cfg" "$ref/duke3d.cfg"
  nogl=1; [ "${VIDMODE:-}" = gl ] && nogl=
  (cd "$ref" && BUILD_NOGL=$nogl SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy timeout -s KILL 300 \
     "$h" "${args[@]}" > host.log 2>&1) || { echo "run.sh: the Linux reference run failed (see $ref/host.log)" >&2; exit 1; }
fi
[ -n "${NORUN:-}" ] || "$hal/tools/dev" python3 "$hal/tools/loopa/run.py" --name "$name" "$@" || rc=$?
if [ "$mode" = play ]; then
  python3 - "$out" <<'PYEOF' || rc=1
import os, re, sys
out = sys.argv[1]
serial = open(os.path.join(out, "serial.log"), "rb").read().decode("latin-1").replace("\r", "")
ok = True
def check(what, good):
    global ok
    ok &= good
    print("play: %-4s %s" % ("ok" if good else "FAIL", what))
check("E1L1 started from the menus", "DUKE-LEVEL v=1 l=1" in serial)
check("saved in slot 1", "DUKE-SAVE slot=0" in serial)
check("loaded slot 1", "DUKE-LOAD slot=0" in serial)
check("quit to DOS through the menus: HX-DONE 0", "DUKE-EXIT" in serial and bool(re.search(r"^HX-DONE 0", serial, re.M)))
check("interrupt vectors as before (VECCHK)", "HX-VECCHK ok" in serial)
check("a key through the BIOS afterwards (KEYWAIT)", bool(re.search(r"^HX-KEY scan=", serial, re.M)))
check("the Sound Blaster stopped (SBCHK)", bool(re.search(r"^HX-SBCHK .*stopped", serial, re.M)))
check("text mode again (VMODE)", bool(re.search(r"^HX-VMODE bios=03", serial, re.M)) or "HX-VMODE" not in serial)
sys.exit(0 if ok else 1)
PYEOF
fi
if [ "$mode" = sound ]; then
  python3 - "$out" "${UNDERRUNS:-10}" <<'PYEOF' || rc=1
import os, re, sys
out, most = sys.argv[1], float(sys.argv[2])
serial = open(os.path.join(out, "serial.log"), "rb").read().decode("latin-1").replace("\r", "")
ok = True
def check(what, good, detail=""):
    global ok
    ok &= good
    print("sound: %-4s %s%s" % ("ok" if good else "FAIL", what, "  " + detail if detail else ""))
m = re.search(r"DGKMIDIDrv: music on (.*)", serial)
check("music on %s" % (m.group(1).strip() if m else "nothing"), bool(m))
m = re.search(r"^DUKE-MIDI messages=(\d+)", serial, re.M)
check("%s MIDI messages" % (m.group(1) if m else "no"), bool(m) and int(m.group(1)) > 0)
m = re.search(r"(\d+) of (\d+) chunks underran", serial)
if m:
    u, n = int(m.group(1)), int(m.group(2))
    check("%d of %d chunks underran (at most %g%%)" % (u, n, most), n > 0 and 100.0 * u / n <= most)
else:
    check("the Sound Blaster's underrun count", False, "no SDL line")
m = re.search(r"^HX-DONE (-?\d+)", serial, re.M)
check("HX-DONE %s" % (m.group(1) if m else "missing"), bool(m) and m.group(1) == "0")
sys.exit(0 if ok else 1)
PYEOF
fi
if [ "$mode" = hash ] || [ "$mode" = demo ]; then
  python3 - "$out" "$out.ref" "${VIDMODE:-}" "${DIFFMAX:-5}" "$here/pngdiff.py" "${DIFFTOL:-64}" "$mode" "$here/atomic-ref.json" "${DEMO:-1}" <<'PYEOF' || rc=1
import json, os, re, subprocess, sys
out, ref, vidmode, diffmax, pngdiff, difftol, mode, atomicref, demo = sys.argv[1:10]
serial = open(os.path.join(out, "serial.log"), "rb").read().decode("latin-1").replace("\r", "")
host = open(os.path.join(ref, "host.log"), "rb").read().decode("latin-1")
hashes = lambda t: re.findall(r"^DUKE-HASH tic=(\d+) h=([0-9a-f]+)", t, re.M)
want, got = hashes(host), hashes(serial)
ok = True
def check(what, good, detail=""):
    global ok
    ok &= good
    print("hash: %-4s %s%s" % ("ok" if good else "FAIL", what, "  " + detail if detail else ""))
first = next((i for i, (a, b) in enumerate(zip(want, got)) if a != b), None)
check("%d hash lines, the same as Linux's %d" % (len(got), len(want)), want == got and len(want) > 0,
      "" if first is None else "first difference at tic %s: %s, Linux %s" % (got[first][0], got[first][1], want[first][1]))
m = re.search(r"^HX-DONE (-?\d+)", serial, re.M)
check("HX-DONE %s" % (m.group(1) if m else "missing"), bool(m) and m.group(1) == "0")
if mode == "demo":
    check("the demo played to its end", bool(re.search(r"^DUKE-HASH tic=\d+ h=[0-9a-f]+ demo-end", serial, re.M)))
    # the original game's own playback (tools/duke3d/atomic-ref.json): the player's place every 120 tics
    orig = json.load(open(atomicref))["DEMO" + demo]["places"]
    places = {t: [int(v) for v in r] for t, *r in re.findall(
        r"^DUKE-HASH tic=(\d+) h=[0-9a-f]+ x=(-?\d+) y=(-?\d+) z=(-?\d+) a=(-?\d+) s=(-?\d+) hp=(-?\d+)", serial, re.M)}
    bad = [t for t in sorted(orig, key=int) if places.get(t) != orig[t]]
    check("the player's place at %d points as Duke Nukem 3D v1.5's own playback" % len(orig), not bad,
          "" if not bad else "first difference at tic %s: %s, v1.5 %s" % (bad[0], places.get(bad[0]), orig[bad[0]]))
    m = re.search(r"^DUKE-TIMED (.*)", serial, re.M)
    print("demo: %s (86Box: not a performance figure)" % (m.group(1).strip() if m else "no DUKE-TIMED line"))
    sys.exit(0 if ok else 1)
paths = {f.upper(): os.path.join(dp, f) for dp, _, fs in os.walk(os.path.join(out, "files")) for f in fs}
shots = sorted(f for f in paths if f.startswith("HASH"))
check("frame saved (%s)" % ", ".join(shots), bool(shots))
refs = sorted(f for f in os.listdir(ref) if f.upper().startswith("HASH"))
if shots and refs:
    r = subprocess.run([sys.executable, "-I", pngdiff, paths[shots[0]], os.path.join(ref, refs[0]),
                        difftol if vidmode == "gl" else "0"], capture_output=True, text=True)
    m = re.search(r"\(([\d.]+)%\)", r.stdout)
    share = float(m.group(1)) if m else 100.0
    if vidmode == "gl":
        check("frame within %s%% of Linux's (GL 1.1 on Mesa): %s" % (diffmax, r.stdout.strip()), share <= float(diffmax))
    else:
        # Linux draws with the C loops, DOS with Ken's assembly: slopes and the parallax sky round differently (E1L1's
        # frame: 1.44% of the pixels); a missing texture, a black frame or a wrong palette is far beyond CLASSICMAX
        classicmax = float(os.environ.get("CLASSICMAX", "3"))
        check("frame within %g%% of Linux's (its C loops; Ken's assembly here): %s" % (classicmax, r.stdout.strip()),
              m is not None and share <= classicmax)
if vidmode == "gl":
    bad = sorted(set(re.findall(r"^(DGL-(?:STUB|GLERR)[^\n]*)", serial, re.M)))
    check("no GL call DOS-GL refuses or only stubs (DGL-STUB, DGL-GLERR)", not bad, "; ".join(bad[:5]))
sys.exit(0 if ok else 1)
PYEOF
fi
exit $rc
