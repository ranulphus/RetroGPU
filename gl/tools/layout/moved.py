#!/usr/bin/env python3
"""moved.py BASE NEW: for each program, the moved symbols split into code (below etext) and data; the lowest code
address that moved and the symbol there, and the data symbols that moved (names). A branch's hot-layout check
(gl/docs/layout.md): a change to hot code or data is still a layout move, which the cold region does not absorb.
DJGPP_PREFIX as gl's config.mk."""
import os, subprocess, sys, difflib
D = os.environ.get("DJGPP_PREFIX", os.path.expanduser("~/.local/opt/djgpp-gcc1220"))
ENV = dict(os.environ, LD_LIBRARY_PATH=D + "/hostlib")
def syms(f):
    out = []
    for line in subprocess.run([D + "/bin/i586-pc-msdosdjgpp-nm", "-n", f], env=ENV, capture_output=True, text=True).stdout.splitlines():
        p = line.split()
        if len(p) == 3 and not p[2].startswith("."):
            out.append((p[2], int(p[0], 16), p[1]))
    return out
base, new = sys.argv[1], sys.argv[2]
names = sorted(os.path.relpath(os.path.join(r, f), base) for r, _, fs in os.walk(base, followlinks=True) for f in fs if f.endswith(".EXE"))
datas = {}
for n in names:
    yb, yn = syms(os.path.join(base, n)), syms(os.path.join(new, n))
    etext = [a for s, a, t in yb if s == "etext"][0]
    sm = difflib.SequenceMatcher(None, [s for s, a, t in yb], [s for s, a, t in yn], autojunk=False)
    code, data = [], []
    for op, i1, i2, j1, j2 in sm.get_opcodes():
        if op == "equal":
            for k in range(i2 - i1):
                (s, a, t), a2 = yb[i1 + k], yn[j1 + k][1]
                if a != a2:
                    (code if a < etext else data).append((a, s, a2))
    # the cold code's start: agp's first symbol in base (the first apart/cold object whose code moved)
    low = min(code) if code else None
    print("%-22s code moved: %4d, lowest %s; data moved: %d %s" % (n, len(code),
          "%#x %s (etext %#x, %d below it)" % (low[0], low[1], etext, etext - low[0]) if low else "-",
          len(data), " ".join("%s%+d" % (s, a2 - a) for a, s, a2 in sorted(data))[:400]))
