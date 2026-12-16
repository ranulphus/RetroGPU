#!/usr/bin/env python3
"""Loop A self-tests for the harness's machine options (make loopa-selftest-ext).

Each check runs one short job through run.py and looks at its result:

  486     HELLO (DOS/4GW) and STACKPG (DJGPP) on the 486dx2 and 486dx4 profiles
  vbe     VBEINFO on the S3 Trio64V2/DX: VBE 2.0 with linear 640x480x16
  net     --net ne2k: mTCP listens on the guest's port 22; the host connects
          through SLiRP's port forwarding and its text arrives
  com2    --com2: COM2ECHO reads a line sent to the bridge's TCP port and
          echoes it back
  himemx  --boot-cfg himemx: XMS 3.0 with DOS in the HMA (XMSINFO), then
          HELLO (DOS/4GW) and STACKPG (DJGPP) on top of it
  cpu     V86TEST on all three profiles: every case passes or is a known
          86Box deviation (tests/cpu/known-86box.txt), and CR4 has the bits
          the profile's CPU has
  pci     the HAL's PROBE on the 486dx2 with each PCI Matrox card (local
          patch 0116): the card found, mapped, put in a VBE mode, and the
          engine filling
  rtc     RTCSET on bf6 and the 486dx2: a change of the RTC's century
          through the BIOS leaves registers A and B as they were and the
          year as set (the bf6's BIOS traps port 71h; local patch 0118)
  hazards 86Box's silicon checks on the G400 (local patches 0124, 0125):
          WARPTRI's own runs report none; WARPTRI hazards reports each
          kind as many times as it commits it; WARPTRI by AGP from cached
          conventional memory reports agp-cached, at 2x as on bench-g400;
          PROBE sees revision 05
  umbpci  --boot-cfg umbpci on the bf6 (a 440BX): UMBINFO finds free upper
          memory blocks (and none on the default boot), and HELLO runs
  clock   CLOCKMON: a minute of uclock() alone, then a minute of the DJGPP
          port's sys_time_us() and sys_time_ns() alone: neither goes back,
          though uclock() steps back a tick (54.9 ms) 3 to 5 times a minute,
          when the PIT has wrapped and IRQ 0 hasn't yet counted it (the
          HAL's waits took that for a timeout); the clock is the TSC (its
          rate measured against the PIT: hal/include/mga/tscclock.h) and
          keeps the BIOS tick's time to 0.2%
  owclock OWCLOCK: the Open Watcom port's clock (Glide's OVL) on the 486dx4
          (no TSC) and the bf6's Pentium II, read back to back for 2 s
          before sys_clock_start (the PC's timer, read back: the BIOS's mode
          3) and after it (the 486's timer again, the Pentium II's TSC):
          never back, the BIOS tick's time to 0.2%, steps of microseconds
          where the BIOS tick's were 54.9 ms; sys_delay_us's 1, 10 and 50 ms;
          the catch RDTSC is tried under at ring 3, on UD2

  es1371  ESDAC with --sound es1371 (local patch 0142): each DAC's first
          interrupt after a start, and after a stop and a start again, comes
          a whole period (200 ms) after it, as the next one does; without
          0142 the first came one sample after the start and the restart's
          where the count stood at the stop
  wc      write-combining by the MTRRs (docs/write-combining.md) on the bf6's
          Pentium II with a G400: WCSET sets, finds and takes away its range;
          the HAL's mapping sets one under CWSDPR0 (PROBE) and gives it back
          at exit, none under CWSDPMI; Glide's runtime under DOS/4GW the same
          (CONFORM t01). The emulator keeps the MTRRs but not their effect.

Runs inside the dev container (tools/dev). Arguments pick checks; the
default is all of them. Exit status 1 if any check fails.
"""
import json
import re
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(ROOT, "out")


def job(name, *args):
    """Run one Loop A job; returns (status, serial text)."""
    subprocess.run([sys.executable, os.path.join(HERE, "run.py"), "--name", name, "--idle", "40",
                    "--boot-grace", "60", "--timeout", "240"] + list(args),
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=ROOT)
    d = os.path.join(OUT, name)
    status = open(os.path.join(d, "status")).read().strip() if os.path.exists(os.path.join(d, "status")) else "?"
    serial = open(os.path.join(d, "serial.log"), "rb").read().decode("latin-1").replace("\r", "") \
        if os.path.exists(os.path.join(d, "serial.log")) else ""
    return status, serial


def report(name, ok, detail):
    print("  selftest %s: %s%s" % (name, detail, " (ok)" if ok else " (FAILED)"), flush=True)
    return ok


def check_486():
    ok = True
    for m in ("486dx2", "486dx4"):
        st, _ = job("selftest-%s-hello" % m, "--machine", m, "--exe", "build/ow/dos/HELLO.EXE")
        ok &= report("%s-hello" % m, st == "PASS", "HELLO (DOS/4GW) %s" % st)
        st, _ = job("selftest-%s-stackpg" % m, "--machine", m, "--exe", "build/djgpp/STACKPG.EXE")
        ok &= report("%s-stackpg" % m, st == "PASS", "STACKPG (DJGPP, CWSDPMI) %s" % st)
    return ok


def check_vbe():
    ok = True
    for m in ("bf6", "486dx2"):
        st, serial = job("selftest-vbe-%s" % m, "--machine", m, "--card", "vbe", "--voodoo", "0",
                         "--file", "build/ow/dos/VBEINFO.COM=/HX/VBEINFO.COM",
                         "--cmd", "SERSAY HX-START vbe", "--cmd", "VBEINFO", "--cmd", "SERSAY HX-DONE 0")
        line = next((l for l in serial.split("\n") if l.startswith("HX-VBE ")), "no HX-VBE line")
        good = st == "PASS" and "ver=0200" in line and "m640x480x16=none" not in line and " lfb=0" not in line
        ok &= report("vbe-%s" % m, good, "%s: %s" % (st, line))
    return ok


def check_net():
    st, serial = job("selftest-net", "--net", "ne2k", "--net-dos", "--cmd", "NE2000 0x60 10 0x300",
                     "--cmd", "DHCP", "--cmd", "SERSAY HX-START net", "--cmd", "SERSAY HX-NET listening",
                     "--cmd", "NC -LISTEN 22 > C:\\OUT\\NETRX.TXT", "--cmd", "SERSAY HX-DONE 0",
                     "--tcp-send", "HX-NET listening|net:22|GLOS-NET-PROBE")
    rx = os.path.join(OUT, "selftest-net", "files", "NETRX.TXT")
    got = open(rx, "rb").read().decode("latin-1") if os.path.exists(rx) else ""
    return report("net", st == "PASS" and "GLOS-NET-PROBE" in got,
                  "%s, guest received %r" % (st, got.strip()[:40]))


def check_com2():
    st, serial = job("selftest-com2", "--com2", "--file", "build/ow/dos/COM2ECHO.COM=/HX/COM2ECHO.COM",
                     "--cmd", "SERSAY HX-START com2", "--cmd", "COM2ECHO", "--cmd", "SERSAY HX-DONE 0",
                     "--tcp-send", "HX-COM2 ready|com2|GLOS-COM2-PROBE")
    back = os.path.join(OUT, "selftest-com2", "tcp-0.txt")
    echo = open(back, "rb").read().decode("latin-1") if os.path.exists(back) else ""
    return report("com2", st == "PASS" and "HX-COM2 got=GLOS-COM2-PROBE" in serial and
                  "ECHO:GLOS-COM2-PROBE" in echo, "%s, host got %r" % (st, echo.strip()[:40]))


def check_himemx():
    st, serial = job("selftest-himemx-hello", "--boot-cfg", "himemx",
                     "--file", "build/ow/dos/XMSINFO.COM=/HX/XMSINFO.COM", "--exe", "build/ow/dos/HELLO.EXE",
                     "--pre", "XMSINFO")
    line = next((l for l in serial.split("\n") if l.startswith("HX-XMS")), "no HX-XMS line")
    ok = report("himemx-hello", st == "PASS" and "ver=0300" in line and "doshigh=1" in line,
                "HELLO %s; %s" % (st, line))
    st, _ = job("selftest-himemx-stackpg", "--boot-cfg", "himemx", "--exe", "build/djgpp/STACKPG.EXE")
    return report("himemx-stackpg", st == "PASS", "STACKPG %s" % st) and ok


# CR4 as V86TEST's case A reports it, per profile.
CPU_CR4 = {"bf6": "bits=vme,pvi,tsd,de,pse,mce,pge,pce,osfxsr,", "486dx4": "bits=vme,pvi,", "486dx2": "cr4=absent"}


def known_86box():
    known = {}
    for line in open(os.path.join(ROOT, "tests/cpu/known-86box.txt")):
        if line.strip() and not line.startswith("#"):
            name, patch = line.split()[:2]
            known[name] = patch
    return known


def check_cpu():
    ok = True
    known = known_86box()
    for m in ("bf6", "486dx2", "486dx4"):
        st, serial = job("selftest-cpu-%s" % m, "--machine", m, "--exe", "build/ow/dos/V86TEST.EXE",
                         "--file", "build/cpu/V86PM.BIN=/HX/V86PM.BIN")
        tests = {}
        for l in serial.split("\n"):
            if l.startswith("HX-TEST cpu-"):
                parts = l.split(" ", 3)
                tests[parts[1][4:]] = (parts[2], parts[3] if len(parts) > 3 else "")
        failed = sorted(n for n, (r, _) in tests.items() if r == "FAIL")
        unknown = [n for n in failed if n not in known]
        fixed = sorted(n for n in known if n in tests and tests[n][0] == "PASS")
        cr4 = tests.get("A-features", ("?", ""))[1]
        good = "HX-DONE" in serial and "monitor" in tests and not unknown and CPU_CR4[m] in cr4
        detail = "%d cases, %d known 86Box deviations" % (len(tests), len(failed) - len(unknown))
        if unknown:
            detail += ", unexpected failures: " + " ".join(unknown)
        if fixed:
            detail += ", listed but now passing: " + " ".join(fixed)
        if CPU_CR4[m] not in cr4:
            detail += ", CR4 %r (want %r)" % (cr4, CPU_CR4[m])
        ok &= report("cpu-%s" % m, good, detail)
    return ok


# The chip each PCI card is, as PROBE's pci case names it.
PCI_CHIP = {"g200pci": "MGA-G200 (PCI) id=0520", "g400pci": "MGA-G400/G450 id=0525 rev=05", "g450pci": "MGA-G450 id=0525 rev=85"}


def check_pci():
    ok = True
    for c, chip in sorted(PCI_CHIP.items()):
        st, serial = job("selftest-pci-%s" % c, "--machine", "486dx2", "--card", c, "--exe", "build/djgpp/PROBE.EXE")
        cases = [l.split(" ", 3)[1:] for l in serial.split("\n") if l.startswith("HX-TEST ")]
        failed = [n for n, r, *_ in cases if r != "PASS"]
        pci = next((l for l in serial.split("\n") if l.startswith("HX-TEST pci ")), "no pci case")
        good = st == "PASS" and chip in pci and len(cases) >= 7 and not failed
        ok &= report("pci-%s" % c, good, "PROBE %s, %d cases%s; %s" % (st, len(cases), ", failed: " + " ".join(failed)
                                                                      if failed else "", pci[len("HX-TEST pci "):]))
    return ok


def check_rtc():
    ok = True
    for m in ("bf6", "486dx2"):
        st, serial = job("selftest-rtc-%s" % m, "--machine", m, "--file", "build/ow/dos/RTCSET.COM=/HX/RTCSET.COM",
                         "--cmd", "SERSAY HX-START rtc", "--cmd", "RTCSET", "--cmd", "SERSAY HX-DONE 0")
        got = dict((l.split()[1], dict(f.split("=") for f in l.split()[2:]))
                   for l in serial.split("\n") if l.startswith("HX-RTC "))
        b, a = got.get("before", {}), got.get("after", {})
        good = st == "PASS" and b and a and a["a"] == b["a"] and a["b"] == b["b"] and a["year"] == a["set"]
        ok &= report("rtc-%s" % m, good, "%s: A %s->%s, B %s->%s, year %s->%s (set %s), century %s->%s" % (
            st, b.get("a"), a.get("a"), b.get("b"), a.get("b"), b.get("year"), a.get("year"), a.get("set"),
            b.get("cent"), a.get("cent")))
    return ok


def hazards_of(name):
    try:
        return json.load(open(os.path.join(OUT, name, "result.json"))).get("mga_hazards", {})
    except (OSError, ValueError):
        return None


def check_hazards():
    ok = True
    exe = ("--card", "g400", "--exe", "build/djgpp/WARPTRI.EXE")
    st, serial = job("selftest-hazards-none", *exe)
    hz = hazards_of("selftest-hazards-none")
    ok &= report("hazards-none", st == "PASS" and hz == {}, "WARPTRI %s, hazards %s" % (st, hz))
    st, serial = job("selftest-hazards", *exe, "--args", "hazards")
    hz = hazards_of("selftest-hazards") or {}
    got = dict((k, v["count"]) for k, v in hz.items())
    want = {"warp-inflight": 2, "warp-opmode": 1, "rfw": 1, "tlut": 1}
    ok &= report("hazards", st == "PASS" and got == want, "WARPTRI hazards %s, %s (want %s)" % (st, got, want))
    st, serial = job("selftest-hazards-agp", *exe, "--args", "agp=2 agpdraw cached")   # (AGP from cached rings: the hazard)
    hz = hazards_of("selftest-hazards-agp") or {}
    on = next((l for l in serial.split("\n") if l.startswith("HX-STAT agp on:")), "")
    good = st == "PASS" and set(hz) == {"agp-cached"} and on.endswith("card cmd=1f000302")
    ok &= report("hazards-agp", good, "WARPTRI agp=2 cached %s, %s; %s" % (st, sorted(hz), on[len("HX-STAT "):] or "AGP not on"))
    st, serial = job("selftest-hazards-probe", "--card", "g400", "--exe", "build/djgpp/PROBE.EXE")
    pci = next((l for l in serial.split("\n") if l.startswith("HX-TEST pci ")), "no pci case")
    ok &= report("hazards-probe", st == "PASS" and " rev=05 " in pci, "PROBE %s: %s" % (st, pci[len("HX-TEST pci "):]))
    return ok


def check_umbpci():
    umb = ("--file", "build/ow/dos/UMBINFO.COM=/HX/UMBINFO.COM", "--exe", "build/ow/dos/HELLO.EXE", "--pre", "UMBINFO")
    out = {}
    for cfg in ("default", "umbpci"):
        st, serial = job("selftest-umbpci-" + cfg, "--boot-cfg", cfg, *umb)
        line = next((l for l in serial.split("\n") if l.startswith("HX-UMB")), "")
        f = dict(kv.split("=") for kv in line.split()[1:]) if line else {}
        out[cfg] = (st, line, int(f.get("free", "-1")))
    good = out["default"][0] == "PASS" and out["default"][2] == 0 and out["umbpci"][0] == "PASS" and \
        out["umbpci"][2] > 32768
    return report("umbpci", good, "default %s %s; umbpci %s %s" % (out["default"][0], out["default"][1] or "no HX-UMB",
                                                                    out["umbpci"][0], out["umbpci"][1] or "no HX-UMB"))


def check_wc():
    r0 = os.path.join(os.environ.get("DJGPP_PREFIX", os.path.expanduser("~/.local/opt/djgpp-gcc1220")), "dos",
                      "CWSDPR0.EXE")
    if not os.path.exists(r0):
        return report("wc", True, "skipped: no %s (make setup-djgpp)" % r0)
    base = ("--machine", "bf6", "--card", "g400", "--file", "build/ow/dos/WCSET.COM=/HX/WCSET.COM")

    def text(name, fn):
        p = os.path.join(OUT, name, "files", fn)
        return open(p, "rb").read().decode("latin-1") if os.path.exists(p) else ""
    st1, _ = job("selftest-wc-wcset", *base, "--exe", "build/ow/dos/HELLO.EXE",
                 "--pre", "WCSET > C:\\OUT\\W1.TXT", "--pre", "WCSET > C:\\OUT\\W2.TXT",
                 "--pre", "WCSET /OFF > C:\\OUT\\W3.TXT", "--pre", "WCSET /LIST > C:\\OUT\\W4.TXT")
    w = [text("selftest-wc-wcset", "W%d.TXT" % i) for i in (1, 2, 3, 4)]
    good1 = st1 == "PASS" and "made so" in w[0] and "already" in w[1] and "spare again" in w[2] and \
        " type 1" not in w[3]
    after = ("--cmd", "WCSET /LIST > C:\\OUT\\A.TXT", "--cmd", "UTEXIT 0")
    st2, s2 = job("selftest-wc-ring0", *base, "--file", r0 + "=/TEST/CWSDPMI.EXE",
                  "--file", "build/djgpp/PROBE.EXE=/TEST/PROBE.EXE", "--cmd", "PROBE.EXE --noexit", *after)
    good2 = st2 == "PASS" and "HX-STAT wc state=0 base=" in s2 and " type 1" not in text("selftest-wc-ring0", "A.TXT")
    st3, s3 = job("selftest-wc-ring3", *base, "--exe", "build/djgpp/PROBE.EXE")
    good3 = st3 == "PASS" and "HX-STAT wc state=-10 " in s3
    st4, s4 = job("selftest-wc-glide", *base, "--file", "build/ow/dos/CONFORM.EXE=/TEST/CONFORM.EXE",
                  "--file", "build/ow/GLIDE2X.OVL=/TEST/GLIDE2X.OVL", "--cmd", "CONFORM.EXE t01 --noexit", *after)
    good4 = st4 == "PASS" and "MGL-WC on " in s4 and " type 1" not in text("selftest-wc-glide", "A.TXT")
    return report("wc", good1 and good2 and good3 and good4,
                  "WCSET %s (%s); CWSDPR0 %s %s; CWSDPMI %s %s; Glide %s %s" % (
                      st1, "ok" if good1 else "|".join(x.strip()[:40] for x in w),
                      st2, "ok" if good2 else (re.search(r"HX-STAT wc [^\n]*", s2) or ["no wc line"])[0],
                      st3, "ok" if good3 else (re.search(r"HX-STAT wc [^\n]*", s3) or ["no wc line"])[0],
                      st4, "ok" if good4 else (re.search(r"MGL-WC [^\n]*", s4) or ["no MGL-WC line"])[0]))


def check_clock():
    st, serial = job("selftest-clock", "--exe", "build/djgpp/CLOCKMON.EXE", "--args", "60")
    stat = next((l for l in serial.split("\n") if l.startswith("HX-STAT clock ")), "")
    f = dict(kv.split("=") for kv in stat.split()[2:])
    good = st == "PASS" and f.get("backs") == "0" and f.get("ns_backs") == "0" and f.get("source") == "tsc"
    return report("clock", good, "CLOCKMON %s: %s" % (st, stat[len("HX-STAT clock "):] or "no clock line"))


def check_owclock():
    ok = True
    for m, want in (("486dx4", "pit_(no_TSC),_read-back,_mode_3"), ("bf6", "tsc")):
        st, serial = job("selftest-owclock-%s" % m, "--machine", m, "--exe", "build/ow/dos/OWCLOCK.EXE", "--args", "2")
        f = [dict(kv.split("=", 1) for kv in l.split()[2:]) for l in serial.split("\n") if l.startswith("HX-STAT clock ")]
        failed = [l.split()[1] for l in serial.split("\n") if l.startswith("HX-TEST ") and " FAIL" in l]
        good = st == "PASS" and len(f) == 2 and f[1].get("source") == want and not failed and \
            all(x.get("back") == "0" for x in f)
        ok &= report("owclock-%s" % m, good, "OWCLOCK %s%s: %s" % (
            st, ", failed: " + " ".join(failed) if failed else "",
            "; ".join("%s %s-%s us, %s ppm" % (x.get("source"), x.get("min_step_us"), x.get("max_step_us"),
                                                x.get("rate_ppm")) for x in f) or "no clock lines"))
    return ok


def check_g450mem():
    """Local patch 0129: an emulated G450's VRAM after a soft reset, as bench F's card (RetroGPU
    docs/g450-memory.md). With the HAL's memory set-up nothing changes and no hazard is reported; with it skipped
    (MODETEST noreinit) VRAM decays and g450-memory is reported. Needs bench F's BIOS in the local ROM set (its PInS
    v5 block carries the set-up's values): skipped without it."""
    rom = os.path.join(os.environ.get("BOX86_DIR", os.path.join(os.environ.get("MGA_CACHE",
                       os.path.expanduser("~/.cache/mga-glide")), "86box")), "roms/video/matrox/mgaglide/g450-benchf.bin")
    if not os.path.exists(rom):
        return report("g450-memory", True, "skipped: no %s (bench F's BIOS, local only)" % rom)
    exe = ("--card", "g450", "--exe", "build/djgpp/MODETEST.EXE")
    out = {}
    for name, args in (("fixed", "hold=1 resets=2 decay=3"), ("broken", "hold=1 resets=1 noreinit decay=3")):
        st, serial = job("selftest-g450mem-" + name, *exe, "--args", args)
        last = [l for l in serial.split("\n") if l.startswith("HX-STAT modetest decay t=3s")]
        changed = int(last[-1].split("changed=")[1].split()[0]) if last else -1
        hz = hazards_of("selftest-g450mem-" + name) or {}
        out[name] = (st, changed, sorted(hz))
    good = out["fixed"][0] == "PASS" and out["fixed"][1] == 0 and out["fixed"][2] == [] and \
        out["broken"][0] == "PASS" and out["broken"][1] > 100000 and out["broken"][2] == ["g450-memory"]
    return report("g450-memory", good, "with the set-up %s, %d changed, hazards %s; without %s, %d changed, hazards %s" % (
        out["fixed"] + out["broken"]))


def check_g100vram():
    """Local patch 0130: an emulated G100 with less memory than its 16 MB aperture, as bench-g400's real one (4 MB,
    2026-11-18). Past its memory a write is lost and a read gives the last value written (VRAMBUS: as the real card
    read back), and the HAL's VRAM probe still finds 4 MB (it once read back its own write there and found 16)."""
    st, serial = job("selftest-g100vram", "--card", "g100", "--g100-mb", "4", "--exe", "build/djgpp/VRAMBUS.EXE",
                     "--args", "6")
    probe = re.search(r"vrambus card=.* probe=(\d+)", serial)
    rows = re.findall(r"vrambus off=([0-9a-f]+) wrote=([0-9a-f]+) now=([0-9a-f]+) drained=[0-9a-f]+ after-other=([0-9a-f]+) "
                      r"unwritten=([0-9a-f]+) fb0=([0-9a-f]+)", serial)
    past = [r for r in rows if int(r[0], 16) >= 4 << 20]
    good = st == "PASS" and probe is not None and int(probe.group(1)) == 4 << 20 and len(past) >= 2 and \
        all(r[2] == r[1] and r[3] == "5a5a5a5a" and r[4] == "5a5a5a5a" and r[5] == "11111111" for r in past)
    return report("g100-vram", good, "probe %s; past 4 MB: %s" % (
        probe.group(1) if probe else "?", "; ".join("%s now=%s after=%s" % (r[0], r[2], r[3]) for r in past) or "no rows"))


def check_g100stall():
    """Local patches 0132, 0133: a real G100's engine stalls on a textured trapezoid with a row whose span is empty and
    left of the clip (bench-g400's PC, 2026-11-19: exactly the 16 of DOS-GL's t10 and t13 triangles with one), and the
    CPU's next writes then hang the PC. 86Box's G100 reports it as the textrap-empty hazard. FOGPROBE draws two of t10's
    triangles: the fifth (nothing on the screen, its rows below its tip empty there) and the eighth (pixels on the
    screen, its tip below and left of it). With the HAL's trimming (mga.textrap_empty_stall) no hazard, the eighth's
    rows that draw still sent; with nocull the hazard for both."""
    tip8 = "tri -244 453.3125 15.8125 360.5 1.5 360.5"
    out = {}
    for name, args in (("t5", "t10only5"), ("t5-nocull", "t10only5 nocull"), ("t8", tip8), ("t8-nocull", tip8 + " nocull")):
        st, serial = job("selftest-g100stall-" + name, "--card", "g100", "--exe", "build/djgpp/FOGPROBE.EXE",
                         "--args", args)
        m = re.search(r"fogprobe step=\S+ status=.* traps=(\d+) culled=(\d+) drawn=(\d+)", serial)
        out[name] = (st, m.groups() if m else ("?", "?", "?"), sorted(hazards_of("selftest-g100stall-" + name) or {}))
    good = out["t5"][0] == "PASS" and out["t5"][1][0] == "0" and out["t5"][2] == [] and \
        out["t5-nocull"][0] == "PASS" and out["t5-nocull"][2] == ["textrap-empty"] and \
        out["t8"][0] == "PASS" and out["t8"][1][0] == "1" and out["t8"][2] == [] and \
        out["t8-nocull"][0] == "PASS" and out["t8-nocull"][2] == ["textrap-empty"] and \
        out["t8"][1][2] == out["t8-nocull"][1][2] and out["t8"][1][2] != "0"
    return report("g100-stall", good, "; ".join("%s: %s traps=%s culled=%s drawn=%s hazards %s" % (
        (k, v[0]) + tuple(v[1]) + (v[2],)) for k, v in out.items()))


def check_es1371():
    st, serial = job("selftest-es1371", "--sound", "es1371", "--exe", "build/djgpp/ESDAC.EXE")
    stats = [l[len("HX-STAT esdac "):] for l in serial.split("\n") if l.startswith("HX-STAT esdac ")]
    failed = [l.split()[1] for l in serial.split("\n") if l.startswith("HX-TEST ") and " FAIL " in l]
    good = st == "PASS" and len(stats) == 2
    return report("es1371", good, "ESDAC %s%s; %s%s" % (
        st, ", failed: " + " ".join(failed) if failed else "", "; ".join(stats) or "no esdac lines",
        "" if good else " (an 86Box without local patch 0142?)"))


CHECKS = {"486": check_486, "vbe": check_vbe, "net": check_net, "com2": check_com2, "himemx": check_himemx,
          "cpu": check_cpu, "pci": check_pci, "rtc": check_rtc, "hazards": check_hazards, "clock": check_clock, "wc": check_wc,
          "umbpci": check_umbpci, "g450mem": check_g450mem, "g100vram": check_g100vram, "g100stall": check_g100stall,
          "es1371": check_es1371, "owclock": check_owclock}


def main():
    names = sys.argv[1:] or list(CHECKS)
    bad = [n for n in names if not CHECKS[n]()]
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
