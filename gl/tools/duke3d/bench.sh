#!/usr/bin/env bash
# Duke Nukem 3D's timedemos on a bench PC (Loop B: RetroGPU's tools/bench/run.py): the Atomic Edition's own demos.
#
#   bench.sh PC [DEMO...]      DEMO 1, 2 or 3 (default: all three), one job each
#
# The PC needs the Atomic Edition's DUKE3D.GRP in its games folder (tools/bench/bench.toml and bench.local.toml:
# `games`) under DUKE3D, put there once by hand (commercial data: never shipped by a job). Each job sends
# DUKEDGL.EXE and a DUKE3D.CFG to the PC's TEST folder and plays the demo from there (-j<games>\DUKE3D finds the
# GRP; the configuration, log and GRP cache stay in TEST) as a timedemo, one tic a frame.
# VIDMODE=gl: Polymost on DOS-GL in a BPP-bit mode (default 16); otherwise the classic renderer in 8 bits.
# WIDTH x HEIGHT (default 640x480). EXTRA: more DUKEDGL.EXE arguments; PRE: one more RUN.BAT line first.
# VSYNC=1 waits for the retrace in GL modes (default 0: the timedemo measures the drawing, not the refresh).
# DOSENV="VAR=VALUE ...": the job's environment (e.g. DGL_STATS=1 DGL_TNL=0).
# GLTEXMODE: Polymost's texture filter (GLTextureMode). LABEL: a variant's name in job names and summaries.
# Frames that EXTRA="-dkshot TIC:NAME" saves come back in files/.
#
# Checked: HX-DONE 0, the demo played to its end, its DUKE-HASH lines the same as the Linux build's playback
# (build/duke3d/host, headless) and the player's place every 120 tics the original v1.5 game's own
# (tools/duke3d/atomic-ref.json). Printed: DUKE-TIMED (frames, ms, fps). Results in RetroGPU's
# out/bench/PC/duke3d-demoN-MODE-*/ (serial.log, files/ = the PC's OUT folder) and out/duke3d-bench/PC.txt.
# Needs build/duke3d (build.sh --host) and, in a worktree, RetroGPU's tools/bench/bench.local.toml.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
hal=$(cd "$root/.." && pwd)
pc=${1:?usage: bench.sh PC [DEMO...]}; shift
demos=("$@"); [ ${#demos[@]} -gt 0 ] || demos=(1 2 3)
b=${DUKE_BUILD:-$root/build/duke3d}
[ -f "$b/DUKEDGL.EXE" ] && [ -x "$b/host/duke3d" ] || { echo "bench.sh: no $b (tools/duke3d/build.sh --host)" >&2; exit 2; }
cache=${MGA_CACHE:-$HOME/.cache/mga-glide}
data=$cache/fixtures/games/duke3d-atomic/DUKE3D
[ -f "$data/DUKE3D.GRP" ] || { echo "bench.sh: no $data (tools/duke3d/fixtures.py --atomic)" >&2; exit 2; }
games=$(python3 - "$hal/tools/bench" "$pc" <<'EOF'
import os, sys, tomllib
d, pc = sys.argv[1], sys.argv[2]
v = {}
for f in ("bench.toml", "bench.local.toml"):
    p = os.path.join(d, f)
    if os.path.exists(p):
        v.update(tomllib.load(open(p, "rb")).get("pc", {}).get(pc, {}))
if not v:
    sys.exit("bench.sh: no PC %s in tools/bench/bench.toml or bench.local.toml" % pc)
if not v.get("games"):
    sys.exit("bench.sh: PC %s has no games folder (bench.toml: games)" % pc)
print(v["games"].rstrip("\\"))
EOF
)
case ${VIDMODE:-classic} in gl) mode=gl bpp=${BPP:-16} ;; *) mode=classic bpp=8 ;; esac
w=${WIDTH:-640} h=${HEIGHT:-480}
tag=$mode; [ $mode = gl ] && tag=gl$bpp
[ -n "${LABEL:-}" ] && tag=$tag-$LABEL   # (LABEL: a variant's name in job names and summaries, e.g. asm)
work=$root/out/duke3d-bench/$pc
mkdir -p "$work"
cfg=$work/DUKE3D.CFG
# GLVsync 0: a timedemo measures throughput, not the refresh rate (DOS-GL's swap waits for the retrace otherwise)
printf '[Screen Setup]\r\nScreenWidth = %s\r\nScreenHeight = %s\r\nScreenMode = 1\r\nScreenBPP = %s\r\nGLVsync = %s\r\n' \
  "$w" "$h" "$bpp" "${VSYNC:-0}" > "$cfg"
# GLTEXMODE: Polymost's texture filter (gltexfiltermode: 5 trilinear, the default; 4 GL_LINEAR_MIPMAP_NEAREST)
[ -n "${GLTEXMODE:-}" ] && printf 'GLTextureMode = %s\r\n' "$GLTEXMODE" >> "$cfg"
# no sound device at all (-1), as the original's timings had none: an open stream mixes silence through GLOS
printf '[Sound Setup]\r\nFXDevice = -1\r\nMusicDevice = -1\r\nSoundToggle = 0\r\nMusicToggle = 0\r\n' >> "$cfg"
summary=$work/summary-$tag-${w}x$h.txt
: > "$summary"
rc=0
for demo in "${demos[@]}"; do
  case $demo in 1|2|3) ;; *) echo "bench.sh: DEMO $demo: the Atomic Edition has demos 1, 2 and 3" >&2; exit 2 ;; esac
  args=(-nosetup -ns -nm -ddemo$demo -dktest DUKEDEMO -dknoexit -dktimedemo -dkhash 120)
  # the reference: the same playback on Linux, headless (the game state does not depend on the renderer)
  ref=$work/demo$demo.ref
  if [ ! -s "$ref/host.log" ] || [ "$b/host/duke3d" -nt "$ref/host.log" ]; then
    rm -rf "$ref"; mkdir -p "$ref"
    cp "$data"/* "$ref/"; touch "$ref/user_profiles_disabled"; cp "$cfg" "$ref/duke3d.cfg"
    (cd "$ref" && BUILD_NOGL=1 SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy timeout -s KILL 300 \
       "$b/host/duke3d" "${args[@]}" > host.log 2>&1) || { echo "bench.sh: the Linux playback failed ($ref/host.log)" >&2; exit 1; }
  fi
  name=duke3d-demo$demo-$tag
  # (ssh only: GLOS runs the job; a PC that stopped answering fails the job instead of falling back to the poller)
  job=(--pc "$pc" --name "$name" --transport ssh --file "$b/DUKEDGL.EXE" --file "$cfg" --timeout 900 --idle 240
       --cmd "SET DGK_SERIAL=1" --cmd "SET LFN=n")
  [ -n "${PRE:-}" ] && job+=(--cmd "$PRE")
  for v in ${DOSENV:-}; do job+=(--set "$v"); done
  job+=(--cmd "DUKEDGL.EXE ${args[*]} -j$games\\DUKE3D ${EXTRA:-}" --cmd "COPY DUKE3D.LOG C:\\OUT > NUL"
       --cmd "IF EXIST *.PNG COPY *.PNG C:\\OUT > NUL")   # (frames from EXTRA=-dkshot TIC:NAME)
  echo "bench.sh: $pc DEMO$demo $tag ${w}x$h"
  (cd "$hal" && python3 tools/bench/run.py "${job[@]}") || true
  jd=$(ls -td "$hal/out/bench/$pc/$name"-* 2>/dev/null | head -1)
  python3 - "$jd" "$ref/host.log" "$here/atomic-ref.json" "$demo" "$pc" "$tag" "${w}x$h" "$summary" <<'PYEOF' || rc=1
import json, os, re, sys
jd, host, atomicref, demo, pc, tag, res, summary = sys.argv[1:9]
serial = open(os.path.join(jd, "serial.log"), "rb").read().decode("latin-1").replace("\r", "") if jd and os.path.exists(os.path.join(jd, "serial.log")) else ""
ok = True
def check(what, good, detail=""):
    global ok
    ok &= good
    print("bench: %-4s %s%s" % ("ok" if good else "FAIL", what, "  " + detail if detail else ""))
check("the job's serial log (%s)" % (jd or "no job"), bool(serial))
m = re.search(r"^HX-DONE (-?\d+)", serial, re.M)
check("HX-DONE %s" % (m.group(1) if m else "missing"), bool(m) and m.group(1) == "0")
check("the demo played to its end", bool(re.search(r"^DUKE-HASH tic=\d+ h=[0-9a-f]+ demo-end", serial, re.M)))
hashes = lambda t: re.findall(r"^DUKE-HASH tic=(\d+) h=([0-9a-f]+)", t, re.M)
want, got = hashes(open(host, errors="replace").read()), hashes(serial)
first = next((i for i, (x, y) in enumerate(zip(want, got)) if x != y), None)
check("%d hash lines, the same as Linux's %d" % (len(got), len(want)), want == got and len(want) > 0,
      "" if first is None else "first difference at tic %s" % got[first][0])
orig = json.load(open(atomicref))["DEMO" + demo]["places"]
places = {t: [int(v) for v in r] for t, *r in re.findall(
    r"^DUKE-HASH tic=(\d+) h=[0-9a-f]+ x=(-?\d+) y=(-?\d+) z=(-?\d+) a=(-?\d+) s=(-?\d+) hp=(-?\d+)", serial, re.M)}
bad = [t for t in sorted(orig, key=int) if places.get(t) != orig[t]]
check("the player's place at %d points as Duke Nukem 3D v1.5's own playback" % len(orig), not bad,
      "" if not bad else "first difference at tic %s" % bad[0])
m = re.search(r"^DUKE-TIMED (.*)", serial, re.M)
timed = m.group(1).strip() if m else "no DUKE-TIMED line"
print("bench: %s DEMO%s %s %s: %s" % (pc, demo, tag, res, timed))
with open(summary, "a") as f:
    f.write("%s DEMO%s %s %s %s %s\n" % (pc, demo, tag, res, "PASS" if ok else "FAIL", timed))
sys.exit(0 if ok else 1)
PYEOF
done
echo "bench.sh: summary in $summary"
cat "$summary"
exit $rc
