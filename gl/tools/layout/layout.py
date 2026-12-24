#!/usr/bin/env python3
"""layout.py BASE_DIR NEW_DIR [EXE...] - linked DJGPP programs, base against new (gl/docs/layout.md): each one's
sections, etext, edata and end, and every symbol whose address moved (matched in address order by name, so static
names that repeat across objects pair up; section symbols and CSWTCH tables left out), by where it lies - code
(below etext) or data, inside libGL's cold runs or outside them - and how far it moved. libGL's cold runs come from
the link map beside each program (NAME.map: -Wl,-Map=); without one every symbol counts as outside.
SHOW=N lists the first N moved symbols outside the cold runs (default 0). DJGPP_PREFIX as gl's config.mk."""
import collections, difflib, os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from check import cold_runs  # noqa: E402

D = os.environ.get("DJGPP_PREFIX", os.path.expanduser("~/.local/opt/djgpp-gcc1220"))
ENV = dict(os.environ, LD_LIBRARY_PATH=D + "/hostlib")
B = D + "/bin/i586-pc-msdosdjgpp-"


def run(*a):
    return subprocess.run(a, env=ENV, capture_output=True, text=True, check=True).stdout


def sections(f):
    out = {}
    for line in run(B + "objdump", "-h", f).splitlines():
        p = line.split()
        if len(p) > 4 and p[0].isdigit() and p[1] in (".text", ".data", ".bss"):
            out[p[1]] = (int(p[3], 16), int(p[2], 16))
    return out


def syms(f):
    return [(p[2], int(p[0], 16), p[1]) for p in (l.split() for l in run(B + "nm", "-n", f).splitlines()) if len(p) == 3]


def dist(c):
    return ", ".join("%+#x %d" % (d, n) for d, n in sorted(c.items(), key=lambda x: -x[1])[:6]) or "-"


def main():
    base, new = sys.argv[1], sys.argv[2]
    names = sys.argv[3:] or sorted(os.path.relpath(os.path.join(r, f), base) for r, _, fs in os.walk(base) for f in fs
                                   if f.endswith(".EXE"))
    show = int(os.environ.get("SHOW", "0"))
    total = collections.Counter()
    for n in names:
        fb, fn = os.path.join(base, n), os.path.join(new, n)
        if not os.path.exists(fn):
            continue
        sb, sn = sections(fb), sections(fn)
        yb, yn = syms(fb), syms(fn)
        mb = os.path.splitext(fb)[0] + ".map"
        runs = cold_runs(mb, "libGL.a") if os.path.exists(mb) else {}
        mnew = os.path.splitext(fn)[0] + ".map"
        runs_n = cold_runs(mnew, "libGL.a") if os.path.exists(mnew) else {}
        mark = lambda y, s: ([a for x, a, t in y if x == s] or [None])[0]
        sm = difflib.SequenceMatcher(None, [s for s, a, t in yb], [s for s, a, t in yn], autojunk=False)
        cls = {k: collections.Counter() for k in ("code", "data", "cold code", "cold data")}
        listed = []
        etext = mark(yb, "etext")
        for op, i1, i2, j1, j2 in sm.get_opcodes():
            if op != "equal":
                continue
            for k in range(i2 - i1):
                (s, a, t), a2 = yb[i1 + k], yn[j1 + k][1]
                if a == a2 or s.lstrip("_").startswith(("CSWTCH", ".")):
                    continue
                cold = any(x <= a < e for x, e, _ in runs.values())
                c = ("cold " if cold else "") + ("code" if etext is None or a < etext else "data")
                cls[c][a2 - a] += 1
                if not cold and len(listed) < show:
                    listed.append("   moved %s %s %#x -> %#x (%+d)" % (t, s, a, a2, a2 - a))
        secs = "; ".join("%s %s" % (k, "same" if sb.get(k) == sn.get(k) else "%#x+%#x -> %#x+%#x" % (sb[k] + sn[k]))
                         for k in (".text", ".data", ".bss") if k in sb and k in sn)
        marks = ", ".join("%s %+d" % (m, mark(yn, m) - mark(yb, m)) for m in ("etext", "edata", "end")
                          if None not in (mark(yb, m), mark(yn, m)))
        slack = lambda y: (-mark(y, "etext")) % 512
        print("== %s: %s; %s (text slack %d -> %d)" % (n, secs, marks, slack(yb), slack(yn)))
        print("   outside libGL's cold runs: code %d moved (%s); data %d moved (%s)"
              % (sum(cls["code"].values()), dist(cls["code"]), sum(cls["data"].values()), dist(cls["data"])))
        if runs:
            print("   libGL's cold runs %s: code %d moved (%s); data %d moved (%s)" % (
                " ".join("%s %d->%d" % (k, runs.get(k, (0, 0, 0))[2], runs_n.get(k, (0, 0, 0))[2])
                         for k in ("ro", "data", "bss", "lnkd")),
                sum(cls["cold code"].values()), dist(cls["cold code"]), sum(cls["cold data"].values()),
                dist(cls["cold data"])))
        for x in listed:
            print(x)
        for k in cls:
            total[k] += sum(cls[k].values())
        total["programs"] += 1
        total["programs with code moved outside the cold runs"] += bool(cls["code"])
    print("TOTAL %s" % ", ".join("%s %d" % kv for kv in total.items()))


if __name__ == "__main__":
    main()
