#!/usr/bin/env python3
"""Conformance suite (PRD §11.5, D16): each test's DOS build runs in 86Box
(Loop A) on the chosen card, its host build renders the reference with Mesa
OSMesa, and the frames are compared (RGB565 quantisation, edge masks,
per-test tolerances from tests/conform/manifest.json).

Runs inside the dev container (make conform CARD=g450 [TESTS="t01 t02"]
[PRE="SET DGL_GUARD_PX=800"], the last a RUN.BAT line before every test).
Results: out/conform/<card>/<test>/ (serial.log, frames, diffs, result.json)
and out/conform/summary-<card>.json, the references it drew for them in
out/conform/ref/<card>/<test>/ (each card's apart: runs on two cards at once
in one tree). Exit status 0 when every test passes.
--machine M (make conform MACHINE=M [MEM=MB]) runs Loop A's board M (run.py's
profiles: bf6, 486dx2, 486dx4) with MB of memory, its results apart:
out/conform/<card>-<M>/<test>/ and out/conform/summary-<card>-<M>.json (the
card's tolerances all the same); a 486's runs get longer time-outs.

The software renderer (make soft-conform [BPP=8|32]; docs/b2.md): --soft
runs each test's 32-bit Linux build (make rig, ct_rig.c) on the memory device
(DGL_DEVICE=mem) natively, no emulator, and compares its frames the same way,
at 16 bits, or with --bpp 8 or 32 (the manifest's "_default_soft8" and a
frame's "soft8" entries add to its settings there). Results:
out/conform/soft[8|32]/<test>/ and out/conform/summary-soft[8|32].json.

On a bench PC (make conform-bench PC=bench-g400): --refs makes the Mesa
references in the dev container, then --bench PC runs each test on the PC
through RetroGPU's tools/bench/run.py (this tree's parent) on the host, one job per test, and compares as above. Results:
out/conform/<pc>/<test>/ and out/conform/summary-<pc>.json.
"""
import argparse
import concurrent.futures as cf
import functools
import glob
import json
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
MGAHAL = os.path.dirname(ROOT)     # RetroGPU, this tree's parent: the harness and image tools
sys.path.insert(0, os.path.join(MGAHAL, "tools"))
sys.path.insert(0, os.path.join(MGAHAL, "tools", "loopa"))
import families  # noqa: E402
import imgcmp  # noqa: E402
import png  # noqa: E402

MANIFEST = json.load(open(os.path.join(ROOT, "tests", "conform", "manifest.json")))


def tests_available():
    return sorted(os.path.basename(p).split("_")[0] for p in glob.glob(os.path.join(ROOT, "tests/conform/t[0-9]*_*.c")))


PRE = []                                            # --pre: RUN.BAT lines for every test
SYSVM = False                                       # --sysvm: bench jobs in GLOS's system VM (glos run)
# --in-machine: each test started by COMMAND /C, so that GLOS runs the job in a machine of its own: a RUN.BAT that
# starts a DOS-GL program (its EXE's mark) beside it is the system VM's whole (GLOS's shsess.c, batch_runs_glos), so
# the tests ran there, without VDS, though started by their bare names (t42pro, 2026-12-17)
IN_MACHINE = False
MGA = MGAHAL
MACHINE = None                                      # --machine: Loop A's board (None: run.py's default, bf6)
MEM = None                                          # --mem: its memory in MB (None: run.py's default)
# (a board's time-outs against the P2 board's: the emulated 486s run the tests several times slower)
SLOW = {"486dx2": 6, "486dx4": 4}
# (a bench PC's against the others: bench C's 486DX4-100 uploads each test over its ISA NE2000 and fetches its frames
# back, besides drawing them a CPU's time slower)
BENCH_SLOW = {"486": 4, "bench-486": 4}


def label(card):
    """The results' name: the card's, and the board's with --machine (each board's runs and summary apart)."""
    return card + "-" + MACHINE if MACHINE else card


def run_dos(test, card, out):
    exe = os.path.join(ROOT, "build", "exe", "conform", test.upper() + ".EXE")
    k = SLOW.get(MACHINE, 1)
    cmd = [sys.executable, os.path.join(MGAHAL, "tools", "loopa", "run.py"), "--name", "%s-%s" % (label(card), test),
           "--exe", exe, "--card", families.loopa_card(card), "--out", out, "--timeout", str(240 * k), "--idle", str(90 * k)]
    if MACHINE:
        cmd += ["--machine", MACHINE]
    if MEM:
        cmd += ["--mem", str(MEM)]
    for line in PRE + MANIFEST.get(test, {}).get("pre", []):   # RUN.BAT lines (e.g. SET DGL_...)
        cmd += ["--pre", line]
    subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return json.load(open(os.path.join(out, "result.json")))


SOFT_BPP = 16                                   # (--soft --bpp; and --bpp on the cards below)
SOFT_DOS = ("vbe",)                             # cards DOS-GL draws on with the software renderer (B3; the ViRGE
                                                # too until V4): judged as "soft" (soft8, soft32 with --bpp)


def run_soft(test, out):
    """The test's Linux build drawing in memory (the software renderer); its frames as PNGs in `out`."""
    exe = os.path.join(ROOT, "build", "rig", "conform", test)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    env = dict(os.environ, CT_OUT=out, DGL_DEVICE="mem", CT_BPP=str(SOFT_BPP))
    for line in MANIFEST.get(test, {}).get("pre", []):      # (SET DGL_... lines: the same as environment here)
        if line.upper().startswith("SET ") and "=" in line:
            k, v = line[4:].split("=", 1)
            env[k.strip()] = v.strip()
    try:
        p = subprocess.run([exe], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=120)
        log, rc = p.stdout, p.returncode
    except subprocess.TimeoutExpired:
        log, rc = "timeout\n", -1
    open(os.path.join(out, "serial.log"), "w").write(log)
    for f in glob.glob(os.path.join(out, "*.ppm")):
        w, h, rgb = png.read_ppm(f)
        png.write_png(f[:-4] + ".png", w, h, rgb)
    status = "PASS" if rc == 0 and "HX-TEST" in log and " FAIL " not in log else "FAIL"
    return {"status": status}


def run_bench(test, pc, out):
    """The test as one job on bench PC `pc`; its directory's frames and logs copied to `out`."""
    exe = os.path.join(ROOT, "build", "exe", "conform", test.upper() + ".EXE")
    k = BENCH_SLOW.get(pc, 1)
    cmd = [sys.executable, os.path.join(MGA, "tools", "bench", "run.py"), "--pc", pc, "--name", "conform-" + test,
           "--file", exe, "--timeout", str(240 * k), "--idle", str(90 * k)] + (["--sysvm"] if SYSVM else [])
    for line in PRE + MANIFEST.get(test, {}).get("pre", []) + [("COMMAND /C " if IN_MACHINE else "") +
                                                                  os.path.basename(exe)]:
        cmd += ["--cmd", line]
    log = subprocess.run(cmd, cwd=MGA, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout
    jobs = sorted(glob.glob(os.path.join(MGA, "out", "bench", pc, "conform-%s-*" % test)), key=os.path.getmtime)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    open(os.path.join(out, "bench.log"), "w").write(log)
    if not jobs or not os.path.exists(os.path.join(jobs[-1], "result.json")):
        return {"status": "NO-JOB"}
    for f in os.listdir(jobs[-1]):
        if f.endswith((".png", ".log", ".json", ".txt")):
            shutil.copyfile(os.path.join(jobs[-1], f), os.path.join(out, f))
    return json.load(open(os.path.join(out, "result.json")))


def run_ref(test, out):
    # (cleared first, as the card's and Loop A's runs are: a test that renames its frames must not leave the old names
    # behind to be reported missing, t86 12-17; the PPMs dropped once converted: nothing reads them, and each card's
    # run keeps references of its own, below)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    exe = os.path.join(ROOT, "build", "host", "conform", test)
    subprocess.run([exe], env=dict(os.environ, CT_OUT=out), check=True, stdout=subprocess.DEVNULL)
    for p in glob.glob(os.path.join(out, "*.ppm")):
        w, h, rgb = png.read_ppm(p)
        png.write_png(p[:-4] + ".png", w, h, rgb)
        os.remove(p)


def own_ref(test, card):
    """The references a Loop A or software run renders for itself: out/conform/ref/<card>/<test> (with --machine the
    board's too), never the shared out/conform/ref/<test> that --refs makes for the bench. Two cards' runs in one tree
    at once (the merge tier's gl-conform-g200, -g400 and -g450, REGRESS_JOBS=4) each cleared and drew that one
    directory, so one could find another's references gone mid-check: t86 on the g450, 2026-12-29, four frames
    "unreadable: No such file" while the g400's t86 began, its own frames all within tolerance."""
    return os.path.join(ROOT, "out", "conform", "ref", label(card), test)


def skipped(out):
    """The test's CT-SKIP line, if it skipped itself (a feature the renderer doesn't advertise) and saved no frames."""
    if glob.glob(os.path.join(out, "*.png")):
        return None
    for f in glob.glob(os.path.join(out, "*.log")):
        for line in open(f, errors="replace"):
            if "CT-SKIP" in line:
                return line.strip()
    return None


def frames_skipped(out):
    """The frames the test said it couldn't draw here (CT-SKIP-FRAME name why: an extension one frame needs)."""
    names = {}
    for f in glob.glob(os.path.join(out, "*.log")):
        for line in open(f, errors="replace"):
            i = line.find("CT-SKIP-FRAME ")
            if i >= 0:
                w = line[i + len("CT-SKIP-FRAME "):].split(None, 1)
                if w:
                    names[w[0]] = line[i:].strip()
    return names


def failed_checks(out):
    """The test's own checks that failed (HX-TEST name FAIL), and whether those were all its run's failures (HX-DONE's
    count: the program ended, and nothing else failed)."""
    names, done = [], None
    for f in glob.glob(os.path.join(out, "*.log")):
        for line in open(f, errors="replace"):
            i = line.find("HX-TEST ")
            if i >= 0:
                w = line[i + len("HX-TEST "):].split()
                if len(w) >= 2 and w[1] == "FAIL":
                    names.append(w[0])
            i = line.find("HX-DONE ")
            if i >= 0:
                w = line[i + len("HX-DONE "):].split()
                done = int(w[0]) if w and w[0].isdigit() else None
    return names, done is not None and done == len(names)


def check(test, card, pc=None):
    out = os.path.join(ROOT, "out", "conform", pc or label(card), test)
    ref = os.path.join(ROOT, "out", "conform", "ref", test)
    only = MANIFEST.get(test, {}).get("only")
    cls = families.card_class(card)             # (the manifest's class: Loop A's ViRGE/DX, "virge", is "s3")
    rend = cls                                  # (whose tolerances: the software renderer's on SOFT_DOS cards,
    if card in SOFT_DOS:                        # in Loop A and on a bench PC: CARD=vbe for the P3's TNT2)
        rend = "soft" if SOFT_BPP == 16 else "soft%d" % SOFT_BPP
    who = "soft" if card.startswith("soft") or card in SOFT_DOS else (pc or cls)  # (soft8, soft32 too)
    if only and who not in only and cls not in only:    # (a test for some renderers only: t33's stencil; a bench
                                                        # PC by its name or its card's, --card)
        return {"test": test, "card": pc or card, "run": "SKIPPED", "frames": {}, "ok": True}
    if card.startswith("soft") and not pc:
        ref = own_ref(test, card)
        run_ref(test, ref)
        res = run_soft(test, out)
    elif pc:
        if not glob.glob(os.path.join(ref, "*.png")):
            sys.exit("conform: no references in %s (make them first: --refs, in the dev container)" % ref)
        res = run_bench(test, pc, out)
    else:
        ref = own_ref(test, card)
        run_ref(test, ref)
        res = run_dos(test, card, out)
    report = {"test": test, "card": res.get("card", card) if pc else label(card), "run": res["status"], "frames": {}}
    ok = res["status"] == "PASS"
    # A renderer's class may excuse some of the test's own checks (the manifest's entry under the test's name, each
    # with its _why): "excuse" everywhere (an approximation of the chip's, listed: the ViRGE's dither on t76's alpha0,
    # the same on bench C's card as in 86Box), "excuse_loopa" in Loop A only (an emulator's gap, re-judged on the
    # card). The run passes when those were its only failures.
    entry = MANIFEST.get(test, {}).get(rend, {})
    excuse = entry.get("excuse", []) + (entry.get("excuse_loopa", []) if not pc else [])
    if not ok and excuse and res["status"] == "FAIL":
        failed, only = failed_checks(out)
        if failed and only and all(n in excuse for n in failed):
            ok = True
            report.update(run="PASS", excused=failed)
    if ok and skipped(out):                     # (a feature this card doesn't advertise: ct_has, CT-SKIP)
        report.update(run="SKIPPED", ok=True, why=skipped(out))
        json.dump(report, open(os.path.join(out, "check.json"), "w"), indent=1)
        return report
    for rp in sorted(glob.glob(os.path.join(ref, "*.png"))):
        name = os.path.basename(rp)[:-4]
        got = os.path.join(out, name + ".png")
        # The defaults, a card's or depth's ("_default_soft8"), the frame's own, and the frame's for that card ("soft8").
        m = dict(MANIFEST.get("_default", {}))
        m.update(MANIFEST.get("_default_" + rend, {}))
        m.update({k: v for k, v in MANIFEST.get(name, {}).items() if not isinstance(v, dict)})
        m.update(MANIFEST.get(name, {}).get(rend, {}))
        if not os.path.exists(got):
            why = frames_skipped(out).get(name)
            report["frames"][name] = {"ok": True, "reason": why} if why else {"ok": False, "reason": "missing"}
            ok = ok and bool(why)
            continue
        try:
            c = imgcmp.compare(rp, got, m.get("tol", 24), m.get("frac", 0.005), m.get("edge", True),
                               m.get("box", False), os.path.join(out, name + ".diff.png"), m.get("ignore", ()))
        except (AssertionError, IndexError, ValueError, OSError) as e:
            # (a frame that can't be read, a fetch cut short on a slow PC: that test fails, the suite goes on)
            c = {"ok": False, "reason": "unreadable: %s" % (e or type(e).__name__)}
        report["frames"][name] = c
        ok = ok and c["ok"]
    report["ok"] = ok
    json.dump(report, open(os.path.join(out, "check.json"), "w"), indent=1)
    return report


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("tests", nargs="*")
    ap.add_argument("--card", default=os.environ.get("CARD"))
    ap.add_argument("--jobs", type=int, default=int(os.environ.get("LOOPA_JOBS", "4")))
    ap.add_argument("--pre", action="append", default=[], help="RUN.BAT line before every test (SET DGL_...)")
    ap.add_argument("--sysvm", action="store_true", help="with --bench: each job in GLOS's system VM (run.py --sysvm)")
    ap.add_argument("--in-machine", action="store_true",
                    help="with --bench: each test in a GLOS machine (started by COMMAND /C: GLOS keeps a batch that "
                         "starts a DOS-GL program in its system VM)")
    ap.add_argument("--bench", metavar="PC", help="run on this bench PC (on the host; references from --refs)")
    ap.add_argument("--refs", action="store_true", help="only make the Mesa references (in the dev container)")
    ap.add_argument("--soft", action="store_true", help="the software renderer natively (the Linux builds, in memory)")
    ap.add_argument("--bpp", type=int, default=16, choices=(8, 16, 32),
                    help="--soft, or a card of SOFT_DOS: the colour depth (results as soft, soft8, soft32)")
    ap.add_argument("--machine", help="Loop A's board (tools/loopa/run.py's profiles: bf6, 486dx2, 486dx4); results "
                    "in out/conform/<card>-<machine>/ and summary-<card>-<machine>.json")
    ap.add_argument("--mem", type=int, help="with Loop A: the PC's memory in MB (bench C's 486: 32)")
    a = ap.parse_args()
    if (a.machine or a.mem) and (a.soft or a.bench or a.refs):
        ap.error("--machine and --mem are Loop A's (not with --soft, --bench or --refs)")
    global MACHINE, MEM
    MACHINE, MEM = a.machine, a.mem
    if a.card is None:
        # (a bench PC's own card, as Glide's runner takes it: its tolerances and excuses are the manifest's for that
        # card; t38's Radeon excuse was missed on the P3 when g450's were used, 2026-12-01)
        a.card = "g450"
        if a.bench:
            import tomllib
            cfg = tomllib.load(open(os.path.join(MGAHAL, "tools", "bench", "bench.toml"), "rb"))
            local = os.path.join(MGAHAL, "tools", "bench", "bench.local.toml")
            if os.path.exists(local):
                for pc, v in tomllib.load(open(local, "rb")).get("pc", {}).items():
                    cfg["pc"].setdefault(pc, {}).update(v)
            a.card = families.renamed(cfg["pc"].get(a.bench, {}).get("card", a.card),
                                      "bench.local.toml's card for " + a.bench)
    elif a.bench:                               # (an old class name: its name now, as Loop A's cards keep theirs)
        a.card = families.renamed(a.card, "--card")
    if a.card in SOFT_DOS and a.bpp != 16 and not a.soft:
        global SOFT_BPP
        SOFT_BPP = a.bpp
        PRE.append("SET CT_BPP=%d" % a.bpp)     # (ct_dos.c: the context's depth)
    if a.soft:
        SOFT_BPP = a.bpp
        a.card = "soft" if a.bpp == 16 else "soft%d" % a.bpp
    PRE.extend(a.pre)
    global SYSVM, IN_MACHINE
    SYSVM = a.sysvm
    IN_MACHINE = a.in_machine
    tests = a.tests or tests_available()
    if a.refs:
        for t in tests:
            run_ref(t, os.path.join(ROOT, "out", "conform", "ref", t))
        return 0
    # One PC: one job at a time. The software renderer's runs are all CPU here, the comparisons in Python too:
    # processes, not threads (which take turns on the interpreter's lock).
    pool = cf.ProcessPoolExecutor if a.soft else cf.ThreadPoolExecutor
    with pool(1 if a.bench else a.jobs) as ex:
        reports = list(ex.map(functools.partial(check, card=a.card, pc=a.bench), tests))
    for r in reports:
        worst = max([f.get("frac", 1.0) or 0 for f in r["frames"].values()] or [1.0])
        print("conform %-4s %-5s %s run=%-9s frames=%d worst-frac=%.4f" % (
            r["test"], r["card"], "PASS" if r["ok"] else "FAIL", r["run"], len(r["frames"]), worst), flush=True)
    json.dump(reports, open(os.path.join(ROOT, "out", "conform", "summary-%s.json" % (a.bench or label(a.card))), "w"),
              indent=1)
    return 0 if all(r["ok"] for r in reports) else 1


if __name__ == "__main__":
    sys.exit(main())
