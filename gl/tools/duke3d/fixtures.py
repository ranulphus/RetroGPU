#!/usr/bin/env python3
"""The shareware Duke Nukem 3D data for Loop A runs (a fetched fixture, never committed).

  fixtures.py            fetch dn3dsw13.zip (once), check it and install the files the port reads
  fixtures.py --list     what goes where
  fixtures.py --atomic [--from DIR]
                         the Atomic Edition's DUKE3D.GRP (private: its own demos DEMO1-3.DMO), copied from the
                         owner's copy (default ~/duke3d) into $MGA_CACHE/fixtures/games/duke3d-atomic/DUKE3D

Source: 3D Realms' shareware episode one (1.3D), freely distributable unmodified; JonoF publishes the release
unmodified as dn3dsw13.zip (tools/duke3d/fixtures.json: its URL, size and sha256). The archive is kept in
$MGA_CACHE/downloads; DUKE3D.GRP, DUKE.RTS and LICENSE.TXT go into the platform's fixture cache, which the dev
container mounts, as $MGA_CACHE/fixtures/games/duke3d/DUKE3D; Loop A puts it on D: as D:\\DUKE3D (games.json).
Every file is checked against fixtures.json (the Atomic Edition: its "atomic" entry, sizes and sha256 only: the data
is commercial, never fetched and never committed). Standard library only.
"""
import argparse
import hashlib
import json
import os
import shutil
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
MANIFEST = os.path.join(HERE, "fixtures.json")
CACHE = os.environ.get("MGA_CACHE", os.path.expanduser("~/.cache/mga-glide"))
DEST = os.path.join(CACHE, "fixtures", "games", "duke3d", "DUKE3D")
DOWNLOADS = os.path.join(CACHE, "downloads")
CYLINDER = 63 * 16 * 512               # bytes per cylinder of Loop A's disk geometry


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def archive(m):
    a = m["archive"]
    path = os.path.join(DOWNLOADS, os.path.basename(a["url"]))
    if os.path.isfile(path):
        data = open(path, "rb").read()
        if len(data) == a["size"] and sha256(data) == a["sha256"]:
            return data
    os.makedirs(DOWNLOADS, exist_ok=True)
    print("fixtures: fetching %s" % a["url"])
    req = urllib.request.Request(a["url"], headers={"User-Agent": "fixtures.py"})
    data = urllib.request.urlopen(req, timeout=120).read()
    if len(data) != a["size"] or sha256(data) != a["sha256"]:
        raise SystemExit("fixtures: %s: %d bytes, sha256 %s: not the archive fixtures.json names"
                         % (a["url"], len(data), sha256(data)))
    with open(path + ".part", "wb") as f:
        f.write(data)
    os.replace(path + ".part", path)
    return data


def install(m):
    data = archive(m)
    tmp = DEST + ".part"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    import io
    z = zipfile.ZipFile(io.BytesIO(data))
    names = {n.upper(): n for n in z.namelist()}
    for name, w in sorted(m["files"].items()):
        if name not in names:
            raise SystemExit("fixtures: %s is not in the archive" % name)
        b = z.read(names[name])
        if len(b) != w["size"] or sha256(b) != w["sha256"]:
            raise SystemExit("fixtures: %s differs from fixtures.json" % name)
        with open(os.path.join(tmp, name), "wb") as f:
            f.write(b)
    shutil.rmtree(DEST, ignore_errors=True)
    os.replace(tmp, DEST)
    total = sum(w["size"] for w in m["files"].values())
    print("fixtures: duke3d -> %s (%s; %.1f MB, D: needs about %d cylinders for the data)"
          % (DEST, ", ".join(sorted(m["files"])), total / 1e6, total // CYLINDER + 1))


def install_atomic(m, src):
    a = m["atomic"]
    dest = os.path.join(CACHE, "fixtures", "games", a["dest"], "DUKE3D")
    names = {n.upper(): n for n in os.listdir(src)} if os.path.isdir(src) else {}
    tmp = dest + ".part"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    for name, w in sorted(a["files"].items()):
        if name not in names:
            raise SystemExit("fixtures: no %s in %s (the Atomic Edition's data: --from DIR)" % (name, src))
        b = open(os.path.join(src, names[name]), "rb").read()
        if len(b) != w["size"] or sha256(b) != w["sha256"]:
            raise SystemExit("fixtures: %s: %d bytes, sha256 %s: not the file fixtures.json names (%s)"
                             % (os.path.join(src, names[name]), len(b), sha256(b), w["what"]))
        with open(os.path.join(tmp, name), "wb") as f:
            f.write(b)
    shutil.rmtree(dest, ignore_errors=True)
    os.replace(tmp, dest)
    total = sum(w["size"] for w in a["files"].values())
    print("fixtures: duke3d-atomic -> %s (%s; %.1f MB, D: needs about %d cylinders for the data)"
          % (dest, ", ".join(sorted(a["files"])), total / 1e6, total // CYLINDER + 1))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--atomic", action="store_true", help="the Atomic Edition's data from --from (private)")
    ap.add_argument("--from", dest="src", default=os.path.expanduser("~/duke3d"),
                    help="where the Atomic Edition's DUKE3D.GRP is (default ~/duke3d)")
    a = ap.parse_args()
    m = json.load(open(MANIFEST))
    if a.list:
        print("duke3d %s -> %s (%s)" % (m["archive"]["url"], DEST, ", ".join(sorted(m["files"]))))
        print("duke3d-atomic (--atomic, private) %s -> %s (%s)" % (a.src, os.path.join(CACHE, "fixtures", "games",
              m["atomic"]["dest"], "DUKE3D"), ", ".join(sorted(m["atomic"]["files"]))))
        return 0
    if a.atomic:
        install_atomic(m, a.src)
        return 0
    install(m)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
