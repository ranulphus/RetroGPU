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
#                 edges against Mesa's; a missing texture, a black frame or wrong fog is far beyond it).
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
data=$cache/fixtures/games/duke3d/DUKE3D
[ -f "$data/DUKE3D.GRP" ] || { echo "run.sh: no $data (tools/duke3d/fixtures.py)" >&2; exit 2; }
name=${NAME:-duke3d-$mode-$card}
out=$root/out/$name
common=(--games-file "$here/games.json" --game duke3d --card "$card" --out "$out"
        --pre "SET DGK_SERIAL=1" --pre "SET LFN=n"
        --file "$b/DUKEDGL.EXE=D:/DUKE3D/DUKEDGL.EXE"
        --mem "${MEM:-64}" --timeout 2400 --idle 300)
if [ "${SOUND:-none}" != none ]; then
  common+=(--sound "$SOUND" --pre "SET BLASTER=A220 I5 D1 H5 T6")
else
  common+=(--sound "" --pre "SET SDL_AUDIO_DRIVER=dummy")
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
common+=(--file "$cfg=D:/DUKE3D/DUKE3D.CFG")
case $mode in
  hash)
    tics=${TICS:-300} shot=${SHOT:-150}
    args=(-nosetup -ns -nm -v1 -l1 -s2 -dktest DUKEHASH -dknoexit -dktics "$tics" -dkshot "$shot:HASH")
    if [ -n "${INPUT:-}" ]; then
      f=$here/input/$INPUT.txt
      [ -f "$f" ] || { echo "run.sh: no $f" >&2; exit 2; }
      common+=(--file "$f=D:/DUKE3D/INPUT.TXT")
      args+=(-dkinput INPUT.TXT)
    fi
    set -- "${common[@]}" "${start[@]}" --cmd "DUKEDGL.EXE ${args[*]} $* > C:\\OUT\\DUKE.LOG" \
      --cmd "COPY HASH*.* C:\\OUT > NUL" --cmd "COPY DUKE3D.LOG C:\\OUT > NUL" ;;
  cmd)
    args=${*:-"-nosetup"}
    set -- "${common[@]}" "${start[@]}" --cmd "DUKEDGL.EXE $args > C:\\OUT\\DUKE.LOG" \
      --cmd "COPY DUKE3D.LOG C:\\OUT > NUL" --cmd "COPY DUKE3D.CFG C:\\OUT > NUL" ;;
  *) echo "run.sh: unknown mode $mode" >&2; exit 2 ;;
esac
cd "$root"
rc=0
if [ "$mode" = hash ] && [ -z "${NORUN:-}" ]; then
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
if [ "$mode" = hash ]; then
  python3 - "$out" "$out.ref" "${VIDMODE:-}" "${DIFFMAX:-5}" "$here/pngdiff.py" "${DIFFTOL:-64}" <<'PYEOF' || rc=1
import os, re, subprocess, sys
out, ref, vidmode, diffmax, pngdiff, difftol = sys.argv[1:7]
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
        check("frame the same as Linux's: %s" % r.stdout.strip(), m is not None and share == 0.0)
sys.exit(0 if ok else 1)
PYEOF
fi
exit $rc
