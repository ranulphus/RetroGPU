#!/usr/bin/env python3
"""codesame.py DELTAS BASE_DIR NEW_DIR [EXE...] - the code of linked DJGPP programs, base against new, byte for byte
(gl/docs/layout.md): .text from its start to libGL's cold run (NAME.map beside each program: -Wl,-Map=), where every
byte that differs must lie in a 4-byte field whose value moved by one of DELTAS (comma-separated, as the layout's
moves give them: the addresses an instruction holds of the data or cold code that moved). Prints, per program, the
bytes compared and the fields that differ by each delta; fails on any other difference. DJGPP_PREFIX as gl's."""
import collections, os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from check import cold_runs  # noqa: E402

D = os.environ.get("DJGPP_PREFIX", os.path.expanduser("~/.local/opt/djgpp-gcc1220"))
ENV = dict(os.environ, LD_LIBRARY_PATH=D + "/hostlib")
B = D + "/bin/i586-pc-msdosdjgpp-"


def text(exe):
    vma = [int(p[3], 16) for p in (l.split() for l in subprocess.run(
        [B + "objdump", "-h", exe], env=ENV, capture_output=True, text=True, check=True).stdout.splitlines())
           if len(p) > 4 and p[0].isdigit() and p[1] == ".text"][0]
    with tempfile.NamedTemporaryFile() as t:
        subprocess.run([B + "objcopy", "-O", "binary", "--only-section=.text", exe, t.name], env=ENV, check=True)
        return vma, open(t.name, "rb").read()


def compare(a, b, deltas):
    """The fields that explain every differing byte: {delta: count}, and the offsets left unexplained."""
    got, bad, i, n = collections.Counter(), [], 0, min(len(a), len(b))
    while i < n:
        if a[i] == b[i]:
            i += 1
            continue
        for s in range(max(0, i - 3), i + 1):           # (the field holding byte i: its first byte at i-3 .. i)
            if s + 4 > n:
                continue
            d = (int.from_bytes(b[s:s + 4], "little") - int.from_bytes(a[s:s + 4], "little")) & 0xFFFFFFFF
            if d in deltas and all(a[j] == b[j] for j in range(s, i)):
                got[d] += 1
                i = s + 4
                break
        else:
            bad.append(i)
            i += 1
    return got, bad


def main():
    deltas = {int(x, 0) & 0xFFFFFFFF for x in sys.argv[1].split(",")}
    base, new = sys.argv[2], sys.argv[3]
    names = sys.argv[4:] or sorted(f for f in os.listdir(base) if f.endswith(".EXE"))
    fails = 0
    for n in names:
        fb, fn = os.path.join(base, n), os.path.join(new, n)
        if not os.path.exists(fn):
            continue
        runs = cold_runs(os.path.splitext(fb)[0] + ".map", "libGL.a")
        (va, ta), (vb, tb) = text(fb), text(fn)
        end = runs["ro"][0] - va if "ro" in runs else len(ta)
        if va != vb:
            print("== %s: .text at %#x -> %#x: not comparable" % (n, va, vb))
            fails += 1
            continue
        got, bad = compare(ta[:end], tb[:end], deltas)
        fails += bool(bad)
        print("== %s: %d bytes of code to libGL's cold run: %s; %s" % (
            n, end, ", ".join("%d fields %+#x" % (c, d) for d, c in sorted(got.items())) or "byte for byte",
            "every difference such a field" if not bad else "%d bytes otherwise (first at %s)"
            % (len(bad), ", ".join("%#x" % (va + x) for x in bad[:4]))))
    print("TOTAL %d programs, %d with other differences" % (len(names), fails))
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
