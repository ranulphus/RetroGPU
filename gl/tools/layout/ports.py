#!/usr/bin/env python3
"""ports.py DOSPORTS_BUILD OUTDIR [--rebase OLD=NEW]... - check.py's recipes for DOS-Ports' games (gl/docs/layout.md;
the merge tier's gl-layout-ports): QDOSDGL and Q2DGL from quake/build.log's link lines, DUKEDGL from
duke3d/build.log's, PRBOOMP from CMake's doom/dos/src/CMakeFiles/prboom-plus.dir/link.txt, each written as
OUTDIR/NAME.link: the directory its link ran in, then its command with libGL's directory as @LIBDIR@ and the
program as @OUT@, so check.py relinks the game from its own objects against each library. --rebase rewrites a path
in both (a copy of the build tree, another SDL3). It fails when a game's link line is not found."""
import os, re, shlex, sys

GAMES = (  # (name, log relative to the build tree, how its link line ends, or None: CMake's link.txt in that dir)
    ("QDOSDGL", "quake/build.log", "-o qdosdgl.exe"),
    ("Q2DGL", "quake/build.log", "-o q2dgl.exe"),
    ("DUKEDGL", "duke3d/build.log", "-o duke3d.exe"),
    ("PRBOOMP", "doom/dos/src/CMakeFiles/prboom-plus.dir/link.txt", None),
)


def from_log(path, tail):
    """The link line that writes `tail`'s program and the directory make was in (its Entering/Leaving lines)."""
    stack = []
    for line in open(path, errors="replace"):
        m = re.match(r"make(\[\d+\])?: (Entering|Leaving) directory '(.*)'", line)
        if m:
            if m.group(2) == "Entering":
                stack.append(m.group(3))
            elif stack:
                stack.pop()
            continue
        words = line.split()
        if "-lGL" in words and tail.split()[1] in words and words[words.index(tail.split()[1]) - 1] == "-o":
            return (stack[-1] if stack else None), line.strip()
    return None, None


def recipe(cmd):
    """The command with libGL's -L directory as @LIBDIR@ and its -o program as @OUT@."""
    w = shlex.split(cmd)
    out = []
    i = 0
    while i < len(w):
        a = w[i]
        if a == "-o":
            out += ["@OUT@"]
            i += 2
            continue
        if re.match(r"-L.*/gl/build/lib/?$", a):
            a = "-L@LIBDIR@"
        out.append(a)
        i += 1
    if "-L@LIBDIR@" not in out:
        raise ValueError("no -L.../gl/build/lib in the link line")
    return " ".join(x if x.startswith("@") else shlex.quote(x) for x in out)


def main():
    args = sys.argv[1:]
    rebase = []
    while "--rebase" in args:
        i = args.index("--rebase")
        rebase.append(args[i + 1].split("=", 1))
        del args[i:i + 2]
    build, outdir = args
    os.makedirs(outdir, exist_ok=True)
    fails = 0
    for name, rel, tail in GAMES:
        path = os.path.join(build, rel)
        if not os.path.exists(path):
            print("ports: %s: no %s" % (name, path), file=sys.stderr)
            fails += 1
            continue
        if tail:
            d, cmd = from_log(path, tail)
        else:
            d, cmd = os.path.dirname(os.path.dirname(os.path.dirname(path))), open(path).read().strip()
        if not cmd or not d:
            print("ports: %s: no link line in %s" % (name, path), file=sys.stderr)
            fails += 1
            continue
        r = recipe(cmd)
        for old, new in rebase:
            d, r = d.replace(old, new), r.replace(old, new)
        with open(os.path.join(outdir, name + ".link"), "w") as f:
            f.write(d + "\n" + r + "\n")
        print("ports: %s: linked in %s" % (name, d))
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
