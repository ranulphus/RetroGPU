#!/usr/bin/env python3
"""coldpad.py - libGL's cold region at a fixed size: rarely-run code grows without moving a program (gl/docs/layout.md).

  coldpad.py --prefix DJGPP_PREFIX --caps RO,DATA,BSS,LNKD --out build/gen/coldpad.s --report build/gen/coldpad.txt
             [--warn-only] OBJECT...

DJGPP's linker script (binutils 2.30's i386go32.x; no program passes -T) puts every object's sections of four names in
four runs, each after all the hot code or data of its kind, the objects in link order:

  .ro*                at .text's end, after every .text and .text.*: the cold code (MGA_COLD, DGL_COLD), its data
                      (MGA_COLD_DATA) and the apart code (DGL_APART's renamed .text); etext after it, .data at the
                      next 512-byte boundary
  .data.*             after every .data in .data (the apart objects' renamed .data)
  .bss.*              after it, still in .data (MGA_COLD_BSS, -fdata-sections' statics)
  .gnu.linkonce.d*    at .data's end, after the EH frame (softwhy.c's word, the window devices' pointers); edata,
                      then .bss and end at the next 512-byte boundary

Each of libGL's sections in a run has the run's alignment (4; 16 for linkonce.d, as BFD's COFF names give it) and a
size that is a multiple of it, so libGL's sections in a run take exactly the sum of their sizes, wherever they lie and
in whatever order they come. This writes one pad section per run, the run's cap less the sum of every OBJECT's
sections in it, so libGL's part of every run is its cap in every program that links the pad (glos.c's reference
links it wherever dglInit is linked): a change in libGL's cold code or data moves nothing after its run - no hot
code, no .data, no .bss, no stack or heap. The .ro* pad begins with the anchor table, one word for each object that
has a section in any run (a global it defines), so every program that links the pad links every such object and the
sum is the whole library's.

It fails on a section whose name no part of the script places as above (an orphan: .ctors, .eh_frame,
.gnu.linkonce.t ... would move hot code or data), on a section aligned otherwise than its run or of a size that is no
multiple of it, on a linkonce name twice (the linker keeps one), on an object with such sections but no global to
anchor, and on a run over its cap: the cold region is full, and raising a cap is a layout move that owes an A/B
round (the message names the cap to raise). Under a run's warning level of headroom (RUNS) it warns. --warn-only
(PROF, REGCRC, PROBE builds: never measured for layout) reports the same as warnings, the pads as small as they can
be. The report (--report) gives each run's cap, sum, pad and headroom, and every object's bytes in each.
"""
import argparse, fnmatch, os, subprocess, sys

# The runs, in the script's order: (key, title, patterns, alignment, warn under this much headroom)
# (linkonce.d has no headroom by design, the 2026-12-24 caps: its words are at .data's end, after every pad, so it never
# warns; one more word there fails, and the message says what to do)
RUNS = (
    ("ro", ".ro*", (".ro*",), 4, 8192),
    ("data", ".data.*", (".data.*",), 4, 512),
    ("bss", ".bss.*", (".bss.*",), 4, 512),
    ("lnkd", ".gnu.linkonce.d*", (".gnu.linkonce.d*",), 16, 0),
)
# Each run's cap in gl/Makefile, and what else a change over it can do
CAP = {"ro": ("DGL_COLD_RO", ""), "data": ("DGL_COLD_DATA", ""), "bss": ("DGL_COLD_BSS", ""),
       "lnkd": ("DGL_COLD_LNKD", "; or keep the state in MGA_COLD_BSS (.bss.*), whose run has headroom")}
# Every other section name i386go32.x places, in its order (the first pattern that matches takes a section, as the
# linker's): those that are hot or not loaded are fine in libGL; the rest would move hot code or data, so they fail.
SCRIPT = (
    (".text", "hot"), (".text.*", "hot"), (".gnu.linkonce.t*", "bad"), (".const*", "bad"), (".ro*", "ro"),
    (".gnu.linkonce.r*", "bad"),
    (".ctors.*", "bad"), (".ctor", "bad"), (".ctors", "bad"), (".dtors.*", "bad"), (".dtor", "bad"), (".dtors", "bad"),
    (".data", "hot"), (".data.*", "data"), (".bss.*", "bss"), (".gcc_exc*", "bad"), (".eh_fram*", "bad"),
    (".gnu.linkonce.d*", "lnkd"),
    (".bss", "hot"), (".gnu.linkonce.b.*", "bad"),
    (".comment", "off"), (".stab", "off"), (".stabstr", "off"), (".debug*", "off"), ("gnu.lto_*", "off"),
)
PAD = "dgl_cold_pad"
# The pad's directive for each run (gas, coff-go32): its section, flags as GCC gives such sections
DIRECTIVE = {"ro": '.section .rodata.%s,"dr"' % PAD, "data": '.section .data.%s,"w"' % PAD,
             "bss": '.section .bss.%s,"wb"' % PAD, "lnkd": '.section .gnu.linkonce.d.%s,"w"' % PAD}
FULL = ("cold region full: raise %s in gl/Makefile, a layout move that owes an A/B round (gl/docs/layout.md)%s")


def kind_of(name):
    for pat, kind in SCRIPT:
        if fnmatch.fnmatchcase(name, pat):
            return kind
    return "orphan"


def tool(prefix, name):
    return os.path.join(prefix, "bin", "i586-pc-msdosdjgpp-" + name)


def run(prefix, *args):
    env = dict(os.environ, LD_LIBRARY_PATH=os.path.join(prefix, "hostlib"))
    return subprocess.run(args, env=env, capture_output=True, text=True, check=True).stdout


def sections(prefix, obj):
    """[(name, size, alignment)] of one COFF object (objdump -h)."""
    out = []
    for line in run(prefix, tool(prefix, "objdump"), "-h", obj).splitlines():
        p = line.split()
        if len(p) == 7 and p[0].isdigit() and p[6].startswith("2**"):
            out.append((p[1], int(p[2], 16), 1 << int(p[6][3:])))
    return out


def globals_of(prefix, objs):
    """{object: [global symbols it defines]} (nm -g --defined-only), and how many objects define each name."""
    defs, count = {}, {}
    for obj in objs:
        names = []
        for line in run(prefix, tool(prefix, "nm"), "-g", "--defined-only", obj).splitlines():
            p = line.split()
            if len(p) == 3 and p[1] in "TDRB":
                names.append(p[2])
        defs[obj] = names
        for n in names:
            count[n] = count.get(n, 0) + 1
    return defs, count


def measure(prefix, objs):
    """Each run's sections per object, the problems found, and the objects to anchor."""
    per = {k: {} for k, *_ in RUNS}
    problems, lnk_names = [], {}
    align = {k: a for k, _, _, a, _ in RUNS}
    for obj in objs:
        for name, size, al in sections(prefix, obj):
            kind = kind_of(name)
            if kind in ("hot", "off"):
                continue
            if kind in ("orphan", "bad"):
                problems.append("%s: section %s %s" % (obj, name, "is placed by no part of the linker script that "
                                "libGL may use" if kind == "orphan" else "would move hot code or data"))
                continue
            if al != align[kind] or size % align[kind]:
                problems.append("%s: %s aligned %d, %d bytes: its run (%s) needs alignment %d and a multiple of it"
                                % (obj, name, al, size, kind, align[kind]))
            if kind == "lnkd":
                if name in lnk_names:
                    problems.append("%s: %s also in %s (the linker keeps one)" % (obj, name, lnk_names[name]))
                lnk_names[name] = obj
            per[kind].setdefault(obj, []).append((name, size))
    bearing = [o for o in objs if any(o in per[k] for k in per)]
    return per, problems, bearing


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--prefix", required=True, help="DJGPP's prefix (DJGPP_PREFIX)")
    ap.add_argument("--caps", required=True, help="the four runs' caps: RO,DATA,BSS,LNKD (bytes)")
    ap.add_argument("--out", required=True, help="the pad's assembly (build/gen/coldpad.s)")
    ap.add_argument("--report", help="the report (build/gen/coldpad.txt)")
    ap.add_argument("--warn-only", action="store_true", help="a PROF, REGCRC or PROBE build: warn, never fail")
    ap.add_argument("objects", nargs="+")
    a = ap.parse_args()
    caps = [int(c) for c in a.caps.split(",")]
    if len(caps) != len(RUNS):
        sys.exit("coldpad: --caps wants %d numbers" % len(RUNS))
    caps = dict(zip([k for k, *_ in RUNS], caps))
    objs = list(a.objects)
    per, problems, bearing = measure(a.prefix, objs)
    defs, count = globals_of(a.prefix, bearing)
    anchors = []
    for obj in bearing:
        mine = [n for n in defs[obj] if count[n] == 1 and n != "_" + PAD]
        if not mine:
            problems.append("%s: cold sections but no global of its own to anchor it" % obj)
        else:
            anchors.append((obj, mine[0]))

    errors, warnings = list(problems), []
    pads, rooms, lines = {}, {}, []
    for k, title, _, al, warn_at in RUNS:
        total = sum(s for secs in per[k].values() for _, s in secs)
        own = 4 * len(anchors) if k == "ro" else 0          # (the anchor table, the .ro* pad's first bytes)
        cap = caps[k]
        if cap % al:
            errors.append("the %s cap %d is no multiple of its alignment %d" % (title, cap, al))
        room = rooms[k] = cap - total - own
        if room < 0:
            errors.append("%s: libGL's %d bytes%s are %d over its cap of %d: %s"
                          % (title, total, " and the anchor table's %d" % own if own else "", -room, cap, FULL % CAP[k]))
            pads[k] = own
        else:
            pads[k] = cap - total
            if room < warn_at:
                warnings.append("%s: %d bytes of headroom left (cap %d)" % (title, room, cap))
        lines.append("%-17s cap %7d  libGL %7d  pad %7d  headroom %7d%s"
                     % (title, cap, total, pads[k], room, "  (anchors %d)" % own if own else ""))
    if a.warn_only:
        warnings, errors = warnings + errors, []

    if not errors:
        os.makedirs(os.path.dirname(a.out) or ".", exist_ok=True)
        s = ["/* %s: generated by tools/coldpad.py, libGL's cold region at its caps (gl/docs/layout.md) */"
             % os.path.basename(a.out)]
        for k, *_ in RUNS:
            s.append("\t" + DIRECTIVE[k])
            if k == "ro":
                s.append("\t.globl _%s\n_%s:" % (PAD, PAD))
                s += ["\t.long %s\t/* %s */" % (sym, obj) for obj, sym in anchors]
                fill = pads[k] - 4 * len(anchors)
            else:
                fill = pads[k]
            if fill > 0:
                s.append("\t.space %d" % fill)
        with open(a.out + ".tmp", "w") as f:
            f.write("\n".join(s) + "\n")
        os.replace(a.out + ".tmp", a.out)
    elif os.path.exists(a.out):
        os.remove(a.out)                                    # (no pad from an earlier build is ever linked)
    if a.report:
        os.makedirs(os.path.dirname(a.report) or ".", exist_ok=True)
        with open(a.report, "w") as f:
            f.write("libGL's cold region (tools/coldpad.py, gl/docs/layout.md)%s\n\n"
                    % (" - warn-only build" if a.warn_only else ""))
            f.write("\n".join(lines) + "\n\n")
            for k, title, *_ in RUNS:
                f.write("%s:\n" % title)
                for obj in objs:
                    for name, size in per[k].get(obj, []):
                        f.write("  %7d  %s %s\n" % (size, obj, name))
            f.write("\nanchors (%d):\n" % len(anchors))
            for obj, sym in anchors:
                f.write("  %s %s\n" % (sym, obj))
            for w in warnings:
                f.write("WARNING %s\n" % w)
            for e in errors:
                f.write("ERROR %s\n" % e)
    for w in warnings:
        print("coldpad: warning: " + w, file=sys.stderr)
    for e in errors:
        print("coldpad: " + e, file=sys.stderr)
    if errors:
        sys.exit(1)
    print("coldpad: " + "; ".join("%s pad %d, headroom %d" % (t, pads[k], rooms[k]) for k, t, *_ in RUNS))


if __name__ == "__main__":
    main()
