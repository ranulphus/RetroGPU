#!/usr/bin/env python3
"""check.py - the cold region's own check (make check-layout; gl/docs/layout.md, the host tier's gl-layout).

  check.py --prefix DJGPP_PREFIX --caps RO,DATA,BSS,LNKD --lib build/lib/libGL.a --out build/layout/run
           --progs build/layout/obj [--keep] OBJECT...

OBJECT... are libGL's objects but the pad (the Makefile's LIB_OBJS). The programs are those in --progs: NAME.objs, its
objects' paths in link order, linked as the Makefile links its programs (TEXCUBE and T01-T88, compiled once by the
Makefile), or NAME.link, a game's own link line (ports.py: DOS-Ports' QDOSDGL, Q2DGL, PRBOOMP and DUKEDGL from their
objects); each is linked against libGL (the base) and against a second libGL: the same objects, grow.o (N bytes of cold
code, M of cold BSS, K of cold .data.*, L of .gnu.linkonce.d) and the pad coldpad.py writes for the lot. For each
case it fails unless every program has the same sections (count, addresses, sizes), the same etext, edata and end,
and the same address for every symbol outside libGL's cold runs; grow.o in it (its anchor took); and libGL's part of
each run equal to its cap in both. The cases: N of 4, 1,000, 8,196, the headroom less 4 and the headroom exactly
(every run full), with M, K and L as far as each run's headroom goes; and grow.o's N, M, K or L one alignment step
over its run's headroom must make coldpad.py fail.
"""
import argparse, concurrent.futures, os, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import coldpad  # noqa: E402

RUN_OF = {" *(.ro*)": "ro", " *(.data.*)": "data", " *(.bss.*)": "bss", " *(.gnu.linkonce.d*)": "lnkd"}
GROW = "_dgl_layout_grow"


def sh(prefix, *args, check=True):
    env = dict(os.environ, LD_LIBRARY_PATH=os.path.join(prefix, "hostlib"))
    return subprocess.run(args, env=env, capture_output=True, text=True, check=check)


def cold_runs(mapfile, lib):
    """libGL's part of each cold run in a link map: {run: (start, end, bytes)} (its sections are contiguous)."""
    runs, stmt, pending = {}, None, None
    tag = os.path.basename(lib) + "("
    for line in open(mapfile, errors="replace"):
        line = line.rstrip("\n")
        if not line.startswith(" "):
            stmt = None                                     # (an output section, or the map's other parts)
            continue
        if line.startswith(" *("):
            stmt = RUN_OF.get(line.split(")")[0] + ")")
            continue
        p = line.split()
        if line.startswith(" .") and len(p) == 1:
            pending = p[0]                                  # (a long name: its address, size and file on the next line)
            continue
        if pending and len(p) == 3 and p[0].startswith("0x"):
            p, pending = [pending] + p, None
        if len(p) == 4 and p[1].startswith("0x") and p[2].startswith("0x") and stmt and tag in p[3]:
            start, size = int(p[1], 16), int(p[2], 16)
            s, e, n = runs.get(stmt, (start, start, 0))
            runs[stmt] = (min(s, start), max(e, start + size), n + size)
    return runs


def facts(prefix, exe, mapfile, lib):
    """What must not change: sections, etext/edata/end, the symbols outside libGL's cold runs; and those runs."""
    secs = []
    for line in sh(prefix, coldpad.tool(prefix, "objdump"), "-h", exe).stdout.splitlines():
        p = line.split()
        if len(p) == 7 and p[0].isdigit():
            secs.append((p[1], p[3], p[2]))
    runs = cold_runs(mapfile, lib)
    syms, marks, grow = [], {}, False
    for line in sh(prefix, coldpad.tool(prefix, "nm"), "-n", exe).stdout.splitlines():
        p = line.split()
        if len(p) != 3:
            continue
        a, name = int(p[0], 16), p[2]
        if name == GROW:
            grow = True
        if name in ("etext", "edata", "end", "_etext", "_edata", "_end"):
            marks[name] = a
        if name.startswith(".") or any(s <= a < e for s, e, _ in runs.values()):
            continue                                        # (section symbols: grow.o's own empty .text, .data, .bss)
        syms.append((name, a))
    return {"secs": secs, "marks": marks, "syms": syms, "runs": runs, "grow": grow}


def link(prefix, prog, lib, exe):
    """A program from its objects (a list: linked as gl's Makefile links them), or by its own recipe (ports.py's:
    (directory, command), libGL's directory @LIBDIR@, the program @OUT@), against lib."""
    exe = os.path.abspath(exe)                              # (a recipe runs in its own directory: paths absolute)
    mapfile = exe[:-4] + ".map"
    if isinstance(prog, tuple):
        libdir = os.path.join(os.path.dirname(exe), "lib")
        os.makedirs(libdir, exist_ok=True)
        try:
            os.symlink(os.path.abspath(lib), os.path.join(libdir, "libGL.a"))
        except FileExistsError:                             # (another program's link, in its thread)
            pass
        cmd = prog[1].replace("@LIBDIR@", libdir).replace("@OUT@", "-o %s -Wl,-Map=%s" % (exe, mapfile))
        env = dict(os.environ, LD_LIBRARY_PATH=os.path.join(prefix, "hostlib"), PATH=os.pathsep.join(
            (os.path.join(prefix, "bin"), os.path.join(prefix, "i586-pc-msdosdjgpp", "bin"), os.environ["PATH"])))
        r = subprocess.run(["bash", "-c", cmd], cwd=prog[0], env=env, capture_output=True, text=True)
    else:
        r = sh(prefix, coldpad.tool(prefix, "gcc"), "-o", exe, *prog, lib, "-lc", "-lm", "-Wl,-Map=" + mapfile,
               check=False)
    if r.returncode:
        raise RuntimeError("link %s: %s" % (exe, r.stderr.strip()[-400:]))
    twin = exe[:-4] + ".exe"                                # (DJGPP's driver writes NAME.exe beside NAME.EXE)
    if os.path.exists(twin) and not os.path.samefile(twin, exe):
        os.remove(twin)
    return mapfile


def grow_obj(prefix, d, n, m, k, l):
    s = ['\t.section .rodata.dgl_cold,"x"', "\t.globl %s" % GROW, "%s:" % GROW, "\t.space %d" % n]
    if m:
        s += ['\t.section .bss.dgl_cold,"wb"', "\t.space %d" % m]
    if k:
        s += ['\t.section .data.dgl_layout_grow,"w"', "\t.space %d" % k]
    if l:
        s += ['\t.section .gnu.linkonce.d.dgl_layout_grow,"w"', "\t.space %d" % l]
    src, obj = os.path.join(d, "grow.s"), os.path.join(d, "grow.o")
    with open(src, "w") as f:
        f.write("\n".join(s) + "\n")
    sh(prefix, coldpad.tool(prefix, "gcc"), "-c", "-o", obj, src)
    return obj


def pad(prefix, caps, d, objs):
    """coldpad.py on the objects: the pad's object, or None when it fails (its message)."""
    out = os.path.join(d, "coldpad.s")
    r = subprocess.run([sys.executable, os.path.join(os.path.dirname(HERE), "coldpad.py"), "--prefix", prefix,
                        "--caps", caps, "--out", out, "--report", os.path.join(d, "coldpad.txt")] + list(objs),
                       capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr.strip()
    obj = os.path.join(d, "coldpad.o")
    sh(prefix, coldpad.tool(prefix, "gcc"), "-c", "-o", obj, out)
    return obj, r.stderr.strip()


def headroom(prefix, caps, objs):
    """Each run's headroom for a new object's bytes (its anchor word already taken from the .ro* run's)."""
    per, problems, bearing = coldpad.measure(prefix, objs)
    if problems:
        sys.exit("check-layout: coldpad.py's own checks fail: " + "; ".join(problems))
    c = dict(zip([r[0] for r in coldpad.RUNS], [int(x) for x in caps.split(",")]))
    room = {}
    for k, *_ in coldpad.RUNS:
        total = sum(s for secs in per[k].values() for _, s in secs)
        room[k] = c[k] - total - (4 * (len(bearing) + 1) if k == "ro" else 0)
    return room, c


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--prefix", required=True)
    ap.add_argument("--caps", required=True)
    ap.add_argument("--lib", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--progs", required=True)
    ap.add_argument("--keep", action="store_true", help="keep every case's programs and maps")
    ap.add_argument("objects", nargs="+")
    a = ap.parse_args()
    prefix, objs = a.prefix, [os.path.abspath(o) for o in a.objects]
    progs = {}
    for f in sorted(os.listdir(a.progs)):
        if f.endswith(".objs"):
            progs[f[:-5]] = open(os.path.join(a.progs, f)).read().split()
        elif f.endswith(".link"):
            d, cmd = open(os.path.join(a.progs, f)).read().split("\n", 1)
            progs[f[:-5]] = (d, cmd.strip())
    if not progs:
        sys.exit("check-layout: no programs in %s" % a.progs)
    room, caps = headroom(prefix, a.caps, objs)
    al = {k: x for k, _, _, x, _ in coldpad.RUNS}
    if room["ro"] < 4:
        sys.exit("check-layout: no headroom in the cold code's run (%d): nothing to grow" % room["ro"])
    fit = lambda k, want: min(want, max(room[k], 0) // al[k] * al[k])
    cases = []
    for n, m, k, l in ((4, 4, 4, 0), (1000, 64, 16, 16), (8196, 4, 0, 0), (room["ro"] - 4, 64, 4, 16),
                       (room["ro"], room["bss"], room["data"], room["lnkd"])):
        if n <= room["ro"]:
            cases.append((n, fit("bss", m), fit("data", k), fit("lnkd", l)))
    over = [(room["ro"] + 4, 0, 0, 0), (4, room["bss"] + 4, 0, 0), (4, 0, room["data"] + 4, 0),
            (4, 0, 0, room["lnkd"] + 16)]
    if os.path.isdir(a.out):
        shutil.rmtree(a.out)
    os.makedirs(a.out)
    jobs = os.cpu_count() or 4
    fails = []
    print("check-layout: %d programs; headroom .ro* %d, .data.* %d, .bss.* %d, .gnu.linkonce.d* %d (caps %s)"
          % (len(progs), room["ro"], room["data"], room["bss"], room["lnkd"], a.caps))

    def link_all(lib, d):
        os.makedirs(d, exist_ok=True)
        with concurrent.futures.ThreadPoolExecutor(jobs) as ex:
            fut = {name: ex.submit(lambda n=name: facts(prefix, os.path.join(d, n + ".EXE"),
                                                         link(prefix, progs[n], lib, os.path.join(d, n + ".EXE")),
                                                         lib)) for name in progs}
            return {n: f.result() for n, f in fut.items()}

    base = link_all(os.path.abspath(a.lib), os.path.join(a.out, "base"))
    for name, f in sorted(base.items()):
        for k, *_ in coldpad.RUNS:
            got = f["runs"].get(k, (0, 0, 0))[2]
            if got != caps[k]:
                fails.append("base %s: libGL's %s run %d bytes, its cap %d" % (name, k, got, caps[k]))
    for i, (n, m, k, l) in enumerate(cases):
        d = os.path.join(a.out, "case%d" % (i + 1))
        os.makedirs(d)
        g = grow_obj(prefix, d, n, m, k, l)
        p, msg = pad(prefix, a.caps, d, objs + [g])
        what = "N=%d M=%d K=%d L=%d" % (n, m, k, l)
        if not p:
            fails.append("%s: coldpad.py failed within the headroom: %s" % (what, msg))
            print("  %-34s FAIL (coldpad.py)" % what)
            continue
        lib = os.path.join(d, "libGL.a")
        sh(prefix, coldpad.tool(prefix, "ar"), "rcs", lib, *(objs + [g, p]))
        new = link_all(lib, d)
        bad = []
        for name in sorted(progs):
            b, x = base[name], new[name]
            why = []
            if b["secs"] != x["secs"]:
                why.append("sections %s -> %s" % (b["secs"], x["secs"]))
            if b["marks"] != x["marks"]:
                why.append("marks %s -> %s" % (b["marks"], x["marks"]))
            if b["syms"] != x["syms"]:
                moved = [(s, aa, bb) for (s, aa), (t, bb) in zip(b["syms"], x["syms"]) if s != t or aa != bb]
                why.append("%d symbols outside the cold runs differ (%s)" % (
                    max(len(moved), abs(len(b["syms"]) - len(x["syms"]))),
                    ", ".join("%s %#x -> %#x" % mm for mm in moved[:3])))
            if not x["grow"]:
                why.append("grow.o not linked (its anchor did not take)")
            for kk, *_ in coldpad.RUNS:
                got = x["runs"].get(kk, (0, 0, 0))[2]
                if got != caps[kk]:
                    why.append("libGL's %s run %d bytes, its cap %d" % (kk, got, caps[kk]))
            if why:
                bad.append(name)
                fails.append("%s: %s: %s" % (what, name, "; ".join(why)))
        print("  %-34s %s" % (what, "%d of %d programs the same outside libGL's cold runs" % (len(progs), len(progs))
                                 if not bad else "FAIL: " + " ".join(bad[:10])))
        if not bad and not a.keep:
            shutil.rmtree(d)
    for n, m, k, l in over:
        d = os.path.join(a.out, "over")
        os.makedirs(d, exist_ok=True)
        what = "N=%d M=%d K=%d L=%d" % (n, m, k, l)
        p, msg = pad(prefix, a.caps, d, objs + [grow_obj(prefix, d, n, m, k, l)])
        if p:
            fails.append("%s: over the headroom, but coldpad.py passed" % what)
        print("  %-34s %s" % (what, "coldpad.py fails, as it must" if not p else "FAIL: coldpad.py passed"))
    if not a.keep:
        shutil.rmtree(os.path.join(a.out, "over"), ignore_errors=True)
        for f in os.listdir(os.path.join(a.out, "base")):
            if f.endswith(".map") or f.endswith(".EXE"):
                os.remove(os.path.join(a.out, "base", f))
    with open(os.path.join(a.out, "result.txt"), "w") as f:
        f.write("\n".join(fails) + "\n" if fails else "PASS\n")
    if fails:
        for x in fails[:40]:
            print("check-layout: " + x, file=sys.stderr)
        sys.exit("check-layout: FAIL (%d)" % len(fails))
    print("check-layout: PASS")


if __name__ == "__main__":
    main()
