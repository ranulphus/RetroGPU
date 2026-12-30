#!/usr/bin/env python3
"""Host tests of tools/bench/run.py (make bench-check): no bench PC, no network.

RUN.BAT as build_job writes it (a job over ssh, through the poller, on a PC
whose drive is D:, with and without --direct), the verdict of a job's lines,
a direct-mode job's log files and where they go in serial.log, and whole jobs
through main() against a fake GLOS (glosssh.Glos): its live lines are RUN.BAT's
SERSAY lines, and C:\\OUT comes back with the log files a direct-mode program
would have written.

  python3 tools/bench/test_run.py [-v]
"""
import argparse
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
import warnings
from contextlib import redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run  # noqa: E402

PC_C = {"card": "g400", "ssh": "pc.test:22", "serial": "/dev/null", "ftp_port": 2121}
PC_D = dict(PC_C, drive="D")
PC_BASE = dict(PC_C, base="BENCH")


def args(**kw):
    a = dict(exe=None, args="", ovl=None, file=[], set=[], replay=None, frames="", game=None, cmd=[], direct=False,
             timeout=900, pickup=300, idle=None, capwait=4, transport="auto", extender=None)
    a.update(kw)
    return argparse.Namespace(**a)


class Tree(unittest.TestCase):
    """A scratch tree: run.py's ROOT, its DOS extenders and a program to ship."""

    def setUp(self):
        warnings.simplefilter("ignore", ResourceWarning)    # (run.py's one-line writes leave their files to the GC)
        self.tmp = tempfile.mkdtemp(prefix="bench-test-")
        self.saved = run.ROOT, run.EXTENDERS
        run.ROOT = self.tmp
        for name in ("DOS4GW.EXE", "CWSDPMI.EXE", "PROG.EXE"):
            with open(os.path.join(self.tmp, name), "wb") as f:
                f.write(b"MZ" + b"\0" * 64)
        run.EXTENDERS = {"dos4gw": (os.path.join(self.tmp, "DOS4GW.EXE"), "DOS4GW.EXE"),
                         "cwsdpmi": (os.path.join(self.tmp, "CWSDPMI.EXE"), "CWSDPMI.EXE")}
        self.exe = os.path.join(self.tmp, "PROG.EXE")

    def tearDown(self):
        run.ROOT, run.EXTENDERS = self.saved
        shutil.rmtree(self.tmp, ignore_errors=True)

    def runbat(self, pc, a, upload=False):
        jd = os.path.join(self.tmp, "job")
        names = run.build_job(a, pc, {"host": {"address": "10.0.0.1"}}, "prog-1", "tok", jd, upload=upload)
        with open(os.path.join(jd, "RUN.BAT"), "rb") as f:
            return names, f.read().decode("ascii").split("\r\n")[:-1]


class BuildJob(Tree):
    def test_ssh_job_unchanged(self):
        """A job over ssh without --direct: RUN.BAT as before --direct's log files (no HX_LOGFILE, no DGL_LOG)."""
        names, lines = self.runbat(PC_C, args(exe=self.exe, args="t04"))
        self.assertEqual(lines, ["@ECHO OFF", "C:", "CD C:\\TEST", "IF NOT EXIST C:\\OUT\\NUL MD C:\\OUT",
                                 "ECHO Y| DEL C:\\OUT\\*.* > NUL", "SET HX_CAPWAIT=4", "SERSAY HX-JOB prog-1",
                                 "PROG.EXE t04", "SERSAY HX-EXIT", "SERSAY HX-JOB-END"])
        self.assertEqual(names, ["DOS4GW.EXE", "PROG.EXE", "RUN.BAT"])

    def test_poller_job_unchanged(self):
        """The poller's RUN.BAT ignores --direct (it is an ssh option)."""
        for direct in (False, True):
            _, lines = self.runbat(PC_C, args(exe=self.exe, direct=direct), upload=True)
            self.assertNotIn("HX_LOGFILE", "\n".join(lines))
            self.assertEqual(lines[6:8], ["SERSAY HX-JOB prog-1", "PROG.EXE "])
            self.assertIn("SERSAY HX-UPLOAD-END", lines)

    def test_direct_sets_logs(self):
        _, lines = self.runbat(PC_C, args(exe=self.exe, direct=True))
        at = lines.index("SET HX_CAPWAIT=4")
        self.assertEqual(lines[at + 1:at + 3], ["SET HX_LOGFILE=C:\\OUT\\HX.LOG", "SET DGL_LOG=C:\\OUT\\DGL.LOG"])
        self.assertLess(lines.index("ECHO Y| DEL C:\\OUT\\*.* > NUL"), at)     # (last job's logs gone first)
        self.assertLess(at, lines.index("SERSAY HX-JOB prog-1"))

    def test_direct_follows_drive_and_base(self):
        _, lines = self.runbat(PC_D, args(exe=self.exe, direct=True))
        self.assertIn("SET HX_LOGFILE=D:\\OUT\\HX.LOG", lines)
        self.assertIn("SET DGL_LOG=D:\\OUT\\DGL.LOG", lines)
        _, lines = self.runbat(PC_BASE, args(exe=self.exe, direct=True))
        self.assertIn("SET HX_LOGFILE=C:\\BENCH\\OUT\\HX.LOG", lines)
        self.assertIn("SET DGL_LOG=C:\\BENCH\\OUT\\DGL.LOG", lines)

    def test_snapdir_follows_drive_and_base(self):
        """DOS-GL's frame captures go to the PC's own OUT: its default, the root's C:\\OUT, was outside p4cuda's
        C:\\BENCH (2026-12-18); a PC whose OUT is C:\\OUT needs no line."""
        _, lines = self.runbat(PC_D, args(exe=self.exe))
        self.assertIn("SET DGL_SNAPDIR=D:\\OUT", lines)
        _, lines = self.runbat(PC_BASE, args(exe=self.exe))
        self.assertIn("SET DGL_SNAPDIR=C:\\BENCH\\OUT", lines)
        _, lines = self.runbat(PC_C, args(exe=self.exe))
        self.assertFalse([l for l in lines if l.startswith("SET DGL_SNAPDIR")])
        _, lines = self.runbat(PC_BASE, args(exe=self.exe, set=["DGL_SNAPDIR=C:\\BENCH\\OUT\\SNAPS"]))
        self.assertLess(lines.index("SET DGL_SNAPDIR=C:\\BENCH\\OUT"),
                        lines.index("SET DGL_SNAPDIR=C:\\BENCH\\OUT\\SNAPS"))     # (the caller's wins)

    def test_callers_set_after_ours(self):
        """A caller's --set comes after the job's own, so it can point a log elsewhere."""
        _, lines = self.runbat(PC_C, args(exe=self.exe, direct=True, set=["RTCW_LOG=C:\\OUT\\RTCW.LOG"]))
        self.assertLess(lines.index("SET DGL_LOG=C:\\OUT\\DGL.LOG"), lines.index("SET RTCW_LOG=C:\\OUT\\RTCW.LOG"))


class Judging(unittest.TestCase):
    def verdict(self, lines, game=None):
        v = run.Verdict()
        for l in lines:
            v.line(l)
        return v.status(game)

    def test_verdicts(self):
        self.assertEqual(self.verdict(["HX-START x", "HX-DONE 0"]), "PASS")
        self.assertEqual(self.verdict(["HX-DONE 0", "HX-DONE 1", "HX-DONE 0"]), "FAIL")
        self.assertEqual(self.verdict(["HX-START x", "DGL-ERROR y"]), "CRASH")
        self.assertEqual(self.verdict(["HX-STAT bench T status=ok", "HX-STAT bench T status=skip"]), "PASS")
        self.assertEqual(self.verdict(["HX-STAT bench T status=ok", "HX-STAT bench T status=fault"]), "FAIL")
        self.assertEqual(self.verdict(["HX-STAT bench T status=fault", "HX-DONE 0"]), "PASS")   # (HX-DONE first)
        self.assertEqual(self.verdict(["MGL-EXIT frames=400"], game="sr"), "PASS")
        self.assertEqual(self.verdict(["HX-DONE 0"], game="sr"), "CRASH")

    def test_direct_logs(self):
        d = tempfile.mkdtemp(prefix="bench-test-")
        try:
            for name, text in (("DGL.LOG", b"DGL-DEVICE g400\r\n\r\n"), ("HX.LOG", b"HX-START p\r\nHX-DONE 0\r\n"),
                               ("rtcw.log", b"RTCW-LOG hi\nHX-DONE 0"), ("A.LOG", b""), ("SHOT.PPM", b"P6"),
                               ("NOTES.TXT", b"HX-DONE 1\r\n")):
                with open(os.path.join(d, name), "wb") as f:
                    f.write(text)
            got = run.direct_logs(d)
            self.assertEqual(got, [("HX.LOG", ["HX-START p", "HX-DONE 0"]), ("DGL.LOG", ["DGL-DEVICE g400"]),
                                   ("A.LOG", []), ("RTCW.LOG", ["RTCW-LOG hi", "HX-DONE 0"])])
        finally:
            shutil.rmtree(d)
        self.assertEqual(run.direct_logs(os.path.join(d, "gone")), [])

    def test_with_logs(self):
        seen = ["SERSAY x", "HX-EXIT", "HX-JOB-END"]
        logs = [("HX.LOG", ["HX-DONE 0"]), ("DGL.LOG", ["DGL-STAT a"])]
        self.assertEqual(run.with_logs(seen, logs), ["SERSAY x", "HX-LOGFILE HX.LOG lines=1", "HX-DONE 0",
                                                     "HX-LOGFILE DGL.LOG lines=1", "DGL-STAT a", "HX-EXIT",
                                                     "HX-JOB-END"])
        self.assertEqual(run.with_logs(["GLOS-X"], logs)[:2], ["GLOS-X", "HX-LOGFILE HX.LOG lines=1"])  # (no HX-EXIT)
        self.assertEqual(run.with_logs(seen, []), seen)


class FakeProc:
    def __init__(self, ends, code=0):
        self.ends, self.returncode = ends, code

    def poll(self):
        return 0 if self.ends else None

    def communicate(self, timeout=None):
        return b"", None

    def kill(self):
        pass


class FakeGlos:
    """GLOS's agent as run.py sees it: put() keeps RUN.BAT, start() 'runs' it, follow()'s lines are its SERSAY
    lines (and, without direct mode, the program's), get_dir() gives back the C:\\OUT files a test chose."""
    program = []                # the program's lines (on COM1: live without --direct, else in HX.LOG)
    dgl = []                    # DOS-GL's (DGL.LOG with --direct)
    extra = {}                  # other files in OUT
    started = []
    emptied = []

    def __init__(self, target, key):
        self.runbat, self.queue, self.direct = [], [], False

    def up(self):
        return True

    def close(self):
        pass

    def ssh(self, command, timeout=60):
        return 0, ""

    def put(self, files, remote="/C/TEST"):
        for src, name in files:
            if name == "RUN.BAT":
                with open(src, "rb") as f:
                    self.runbat = f.read().decode("ascii").split("\r\n")
        return 0, ""

    def empty(self, remote):
        FakeGlos.emptied.append(remote)
        return 0, ""

    def follow(self):
        return self

    code = 0                    # an --app job's exit code (glos run's)

    def start(self, command):
        FakeGlos.started.append(command)
        if command.startswith("glos run --cwd "):  # (no RUN.BAT: the --env values as its SETs; lines in OUT's logs)
            self.direct = True
            self.runbat = ["SET " + w for i, w in enumerate(command.split()) if command.split()[i - 1] == "--env"]
            return FakeProc(ends=True, code=FakeGlos.code)
        self.direct = "--direct" in command
        for l in self.runbat:
            if l.startswith("SERSAY "):
                self.queue.append(l[len("SERSAY "):])
            elif l.startswith("PROG.EXE"):
                if not self.direct:             # (a direct-mode program's COM1 lines go past GLOS's log)
                    self.queue += self.program + self.dgl
        return FakeProc(ends=not self.direct)

    def poll(self):
        got, self.queue = self.queue, []
        return got

    def get_dir(self, remote, local, timeout=300):
        os.makedirs(local, exist_ok=True)
        files = dict(self.extra)
        if self.direct:
            for var, name in run.DIRECT_LOGS:
                lines = self.program if var == "HX_LOGFILE" else self.dgl
                if lines and any(l == "SET %s=C:\\OUT\\%s" % (var, name) for l in self.runbat):
                    files[name] = "".join(l + "\r\n" for l in lines).encode()
        for name, data in files.items():
            with open(os.path.join(local, name), "wb") as f:
                f.write(data)
        return sorted(os.listdir(local))


class Jobs(Tree):
    """Whole jobs through run.main() against FakeGlos."""

    def setUp(self):
        super().setUp()
        self.saved_main = run.load_config, run.glosssh.Glos, sys.argv
        run.load_config = lambda: {"host": {"address": "10.0.0.1", "http_port": 8000}, "pc": {"tpc": dict(PC_C)}}
        run.glosssh.Glos = FakeGlos
        FakeGlos.program, FakeGlos.dgl, FakeGlos.extra, FakeGlos.started = [], [], {}, []
        FakeGlos.code, FakeGlos.emptied = 0, []

    def tearDown(self):
        run.load_config, run.glosssh.Glos, sys.argv = self.saved_main
        super().tearDown()

    def job(self, *extra):
        sys.argv = ["run.py", "--pc", "tpc", "--exe", self.exe, "--transport", "ssh", "--extender", "dos4gw"] + list(extra)
        with redirect_stdout(io.StringIO()):
            rc = run.main()
        base = os.path.join(self.tmp, "out", "bench", "tpc")
        jobdir = os.path.join(base, sorted(os.listdir(base))[-1])
        with open(os.path.join(jobdir, "result.json")) as f:
            result = json.load(f)
        with open(os.path.join(jobdir, "serial.log")) as f:
            serial = f.read().split("\n")[:-1]
        shutil.rmtree(base)
        return rc, result, serial

    def test_live_job(self):
        FakeGlos.program, FakeGlos.dgl = ["HX-START prog", "HX-TEST a PASS", "HX-DONE 0"], ["DGL-DEVICE g400"]
        rc, result, serial = self.job()
        self.assertEqual((rc, result["status"], result["direct"], result["logs"]), (0, "PASS", False, {}))
        self.assertEqual(serial, ["HX-START prog", "HX-TEST a PASS", "HX-DONE 0", "DGL-DEVICE g400", "HX-EXIT",
                                  "HX-JOB-END"])
        self.assertFalse(FakeGlos.started[0].startswith("glos run --direct"))

    def test_direct_job_passes(self):
        FakeGlos.program = ["HX-START prog", "HX-TEST a PASS", "HX-DONE 0"]
        FakeGlos.dgl = ["DGL-DEVICE g400", "DGL-STAT frames=60"]
        rc, result, serial = self.job("--direct")
        self.assertTrue(FakeGlos.started[0].startswith("glos run --direct C:\\TEST\\RUN.BAT"))
        self.assertEqual((rc, result["status"], result["logs"]), (0, "PASS", {"HX.LOG": 3, "DGL.LOG": 2}))
        self.assertEqual(serial, ["HX-LOGFILE HX.LOG lines=3", "HX-START prog", "HX-TEST a PASS", "HX-DONE 0",
                                  "HX-LOGFILE DGL.LOG lines=2", "DGL-DEVICE g400", "DGL-STAT frames=60",
                                  "HX-EXIT", "HX-JOB-END"])

    def test_direct_job_fails(self):
        FakeGlos.program = ["HX-START prog", "HX-TEST a FAIL", "HX-DONE 1"]
        rc, result, _ = self.job("--direct")
        self.assertEqual((rc, result["status"]), (1, "FAIL"))

    def test_direct_job_without_logs_crashes(self):
        """Nothing in OUT: as a job whose program never said HX-DONE."""
        rc, result, serial = self.job("--direct")
        self.assertEqual((rc, result["status"], result["logs"]), (1, "CRASH", {}))
        self.assertEqual(serial, ["HX-EXIT", "HX-JOB-END"])

    def test_direct_game_log(self):
        """A game's own log in OUT (RTCW_LOG) judges too: its HX-DONE."""
        FakeGlos.extra = {"RTCW.LOG": b"RTCW-LOG start\r\nHX-DONE 0\r\n"}
        rc, result, _ = self.job("--direct", "--set", "RTCW_LOG=C:\\OUT\\RTCW.LOG")
        self.assertEqual((rc, result["status"], result["logs"]), (0, "PASS", {"RTCW.LOG": 2}))

    def test_direct_idle_is_timeout(self):
        """A direct job's program is silent on the live log: --idle defaults to --timeout."""
        seen = {}
        real = run.argparse.ArgumentParser.parse_args

        def spy(parser, *a, **kw):
            ns = real(parser, *a, **kw)
            seen["ns"] = ns
            return ns
        run.argparse.ArgumentParser.parse_args = spy
        try:
            self.job("--direct", "--timeout", "1234")
            self.assertEqual(seen["ns"].idle, 1234)
            self.job()
            self.assertEqual(seen["ns"].idle, 180)
        finally:
            run.argparse.ArgumentParser.parse_args = real


    def test_app_job(self):
        """--app: one glos run of the program, its variables as --env, its lines from OUT's logs."""
        FakeGlos.program = ["HX-START prog", "HX-TEST a PASS", "HX-DONE 0"]
        FakeGlos.dgl = ["DGL-DEVICE g400"]
        rc, result, serial = self.job("--app", "--set", "FW_X=1", "--args", "-dbtest FW1")
        cmd = FakeGlos.started[0]
        self.assertTrue(cmd.startswith("glos run --cwd C:\\TEST --env HX_CAPWAIT=4 --env HX_OUT=C:\\OUT "), cmd)
        self.assertIn(" --env HX_LOGFILE=C:\\OUT\\HX.LOG --env DGL_LOG=C:\\OUT\\DGL.LOG --env FW_X=1 ", cmd)
        self.assertTrue(cmd.endswith(" C:\\TEST\\PROG.EXE -dbtest FW1"), cmd)
        self.assertEqual((rc, result["status"], result["app"], result["app_code"]), (0, "PASS", True, 0))
        self.assertEqual(FakeGlos.emptied, ["/C/OUT"])
        self.assertEqual(serial, ["HX-LOGFILE HX.LOG lines=3", "HX-START prog", "HX-TEST a PASS", "HX-DONE 0",
                                  "HX-LOGFILE DGL.LOG lines=1", "DGL-DEVICE g400"])

    def test_app_cwd_and_not_run(self):
        """--cwd is the app's folder; glos run's 126 (couldn't run it) is NOT-RUN."""
        FakeGlos.code = 126
        rc, result, _ = self.job("--app", "--cwd", "C:\\GAMES\\FW")
        self.assertIn("glos run --cwd C:\\GAMES\\FW ", FakeGlos.started[0])
        self.assertEqual((rc, result["status"], result["app_code"]), (1, "NOT-RUN", 126))

    def test_app_bench_records_and_exit_code(self):
        """An app's RESULTS.TXT T lines judge it (dgk's records); with no verdict line, its exit code does."""
        FakeGlos.extra = {"RESULTS.TXT": b"H run=1 prog=FW\r\nT run=1 prog=FW test=FW1 status=ok fps=31.7\r\n"}
        self.assertEqual(self.job("--app")[1]["status"], "PASS")
        FakeGlos.extra = {"RESULTS.TXT": b"T run=1 prog=FW test=FW1 status=fail\r\n"}
        self.assertEqual(self.job("--app")[1]["status"], "FAIL")
        FakeGlos.extra = {}
        self.assertEqual(self.job("--app")[1]["status"], "PASS")
        FakeGlos.code = 3
        self.assertEqual(self.job("--app")[1]["status"], "FAIL")

    def test_app_refuses_spaces_and_mixes(self):
        for extra in (["--app", "--set", "A=b c"], ["--cwd", "C:\\X"], ["--app", "--direct"]):
            with self.assertRaises(SystemExit, msg=extra), redirect_stdout(io.StringIO()), \
                    warnings.catch_warnings():
                warnings.simplefilter("ignore")
                saved = sys.stderr
                sys.stderr = io.StringIO()
                try:
                    self.job(*extra)
                finally:
                    sys.stderr = saved


class Upload(unittest.TestCase):
    """glosssh.Glos.put against a fake SFTP directory: run.py's own files replaced, others' left (bench A's C:\\TEST
    holds DOS-Ports' loose files beside our jobs; 2026-12-30)."""

    def setUp(self):
        self.g = run.glosssh.Glos.__new__(run.glosssh.Glos)
        self.g.tmp = tempfile.mkdtemp()
        self.remote = {"README.TXT": b"theirs", "CANDD.CFG": b"theirs too"}    # the PC's C:\\TEST
        self.g.sftp = self.sftp

    def tearDown(self):
        shutil.rmtree(self.g.tmp)

    def sftp(self, lines, timeout=1800):
        for l in lines:
            words = l.lstrip("-").split()
            name = lambda p: p.rsplit("/", 1)[1].upper()
            if words[0] == "get":
                if name(words[1]) in self.remote:
                    with open(words[2], "wb") as f:
                        f.write(self.remote[name(words[1])])
            elif words[0] == "rm":
                assert "*" not in words[1] and "?" not in words[1], l
                self.remote.pop(name(words[1]), None)
            elif words[0] == "put":
                with open(words[1], "rb") as f:
                    self.remote[name(words[2])] = f.read()
        return 0, ""

    def put(self, *names):
        files = []
        for n in names:
            src = os.path.join(self.g.tmp, "src-" + n)
            with open(src, "wb") as f:
                f.write(n.encode())
            files.append((src, n))
        return self.g.put(files)

    def test_others_files_stay(self):
        self.assertEqual(self.put("RUN.BAT", "PROG.EXE")[0], 0)
        self.assertEqual(self.remote["README.TXT"], b"theirs")
        self.assertEqual(self.remote["CANDD.CFG"], b"theirs too")
        self.assertEqual(self.remote["PROG.EXE"], b"PROG.EXE")
        self.assertEqual(self.remote["RUNPY.LST"], b"RUN.BAT\r\nPROG.EXE\r\n")

    def test_own_leftovers_go(self):
        self.put("RUN.BAT", "OLD.EXE", "OLD.DAT")
        self.put("RUN.BAT", "NEW.EXE")
        self.assertNotIn("OLD.EXE", self.remote)
        self.assertNotIn("OLD.DAT", self.remote)
        self.assertEqual(sorted(self.remote), ["CANDD.CFG", "NEW.EXE", "README.TXT", "RUN.BAT", "RUNPY.LST"])

    def test_manifest_cant_name_others_by_pattern(self):
        self.remote["RUNPY.LST"] = b"*.*\r\n..\\X\r\nC:\\TEST\\README.TXT\r\nOK.EXE\r\n"
        self.remote["OK.EXE"] = b"ours"
        self.put("RUN.BAT")
        self.assertIn("README.TXT", self.remote)
        self.assertNotIn("OK.EXE", self.remote)


if __name__ == "__main__":
    unittest.main()
