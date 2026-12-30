#!/usr/bin/env python3
"""A bench PC reached through GLOS's agent (GLOS PRD §7): Loop B's SSH
transport, used by tools/bench/run.py when the PC answers on its SSH port.

GLOS runs on the PC instead of the BENCH.BAT poller and owns the network
card. A job's files go to C:\\TEST by SFTP, RUN.BAT runs as an agent job,
the PC's COM1 lines come back through `glos log --follow` (so no serial
cable is needed), and C:\\OUT is fetched by SFTP. Every command of a job
shares one connection (OpenSSH's ControlMaster).

  glosssh.py HOST[:PORT] KEY up            exit 0 if GLOS answers there
  glosssh.py HOST[:PORT] KEY COMMAND...    run a command, show what it says
"""
import os
import re
import queue
import shutil
import subprocess
import time
import sys
import tempfile
import threading


def safe_name(n):
    """A plain DOS file name (no path, no wildcard): the only kind the manifest may make run.py remove."""
    return bool(re.fullmatch(r"[A-Za-z0-9_$~!#%&'()@^{}-]{1,8}(\.[A-Za-z0-9_$~!#%&'()@^{}-]{1,3})?", n))


class Glos:
    def __init__(self, target, key):
        host, _, port = target.partition(":")
        self.host, self.port = host, int(port or 22)
        self.tmp = tempfile.mkdtemp(prefix="glosssh-")
        # ssh wants a private key no one else can read; a checked-out test key may be 0644.
        self.key = os.path.join(self.tmp, "key")
        shutil.copyfile(os.path.expanduser(key), self.key)
        os.chmod(self.key, 0o600)
        self.opts = ["-o", "IdentitiesOnly=yes", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=no",
                     "-o", "UserKnownHostsFile=/dev/null", "-o", "LogLevel=ERROR", "-o", "ConnectTimeout=8",
                     # (an open session to a PC that went down ends within ~15 s, not at the TCP stack's time-out:
                     # the job's session and the master connection held run.py for 7.5 minutes, Echoes 2026-11-25)
                     "-o", "ServerAliveInterval=5", "-o", "ServerAliveCountMax=3",
                     "-o", "ControlMaster=auto", "-o", "ControlPath=" + os.path.join(self.tmp, "cm"),
                     "-o", "ControlPersist=3600", "-i", self.key]
        self.dest = "glos@" + self.host
        self.follower = None

    def ssh(self, command, timeout=60):
        """(exit code, stdout, stderr); the code is 255 when ssh itself failed, -1 on a timeout."""
        try:
            p = subprocess.run(["ssh", "-p", str(self.port)] + self.opts + [self.dest, command],
                               capture_output=True, timeout=timeout, stdin=subprocess.DEVNULL)
            return p.returncode, p.stdout.decode("latin-1"), p.stderr.decode("latin-1")
        except subprocess.TimeoutExpired:
            return -1, "", "timeout"

    def up(self):
        rc, out, _ = self.ssh("glos ver", timeout=20)
        return rc == 0 and out.startswith("GLOS")

    def start(self, command):
        """An agent job, not waited for: its Popen (stdout and stderr together, bytes)."""
        return subprocess.Popen(["ssh", "-p", str(self.port)] + self.opts + [self.dest, command],
                                stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    def sftp(self, lines, timeout=1800):
        """A batch of sftp commands; a line starting with - may fail. (exit code, what it said)."""
        batch = os.path.join(self.tmp, "batch")
        with open(batch, "w") as f:
            f.write("\n".join(lines) + "\n")
        try:
            p = subprocess.run(["sftp", "-P", str(self.port)] + self.opts + ["-b", batch, self.dest],
                               capture_output=True, timeout=timeout)
            return p.returncode, (p.stdout + p.stderr).decode("latin-1")
        except subprocess.TimeoutExpired:
            return -1, "timeout"

    MANIFEST = "RUNPY.LST"

    def put(self, files, remote="/C/TEST"):
        """Local files into a directory on the PC. files: (local path, DOS name).

        Only run.py's own files there are removed first: the names it put last time (RUNPY.LST, which it leaves
        beside them) and the names it puts now. Others' files in the same directory stay: bench A's C:\\TEST holds
        DOS-Ports' loose files beside our jobs, and the old "-rm C:/TEST/*" removed all of them before every job
        (2026-12-30)."""
        prev = os.path.join(self.tmp, "prev.lst")
        if os.path.exists(prev):
            os.remove(prev)
        self.sftp(["-get %s/%s %s" % (remote, self.MANIFEST, prev)], timeout=300)
        old = []
        if os.path.exists(prev):
            with open(prev, "rb") as f:
                old = [n for n in f.read().decode("latin-1").split() if safe_name(n)]
        names = [name for _, name in files]
        lst = os.path.join(self.tmp, self.MANIFEST)
        with open(lst, "wb") as f:
            f.write("".join(n + "\r\n" for n in names).encode("latin-1"))
        gone = sorted(set(n.upper() for n in old) | set(n.upper() for n in names))
        lines = ["-mkdir " + remote] + ["-rm %s/%s" % (remote, n) for n in gone]
        lines += ["put %s %s/%s" % (src, remote, name) for src, name in files]
        lines += ["put %s %s/%s" % (lst, remote, self.MANIFEST)]
        return self.sftp(lines)

    def empty(self, remote):
        """Every file of a directory on the PC removed (made first if missing): OUT, which is ours on every bench."""
        return self.sftp(["-mkdir " + remote, "-rm %s/*" % remote], timeout=300)

    def get_dir(self, remote, local, timeout=300):
        """Every file of a directory on the PC; the names fetched."""
        os.makedirs(local, exist_ok=True)
        rc, said = self.sftp(["-get %s/* %s/" % (remote, local)], timeout=timeout)
        return sorted(os.listdir(local))

    def follow(self):
        """The PC's log from now on, as COM1 would give it: lines through poll()."""
        self.lines = queue.Queue()
        # --follow starts with the last 16 KB; what was there before this job is not its own.
        mark = "HX-FOLLOW %d" % os.getpid()
        self.ssh("glos echo " + mark)
        self.follower = subprocess.Popen(["ssh", "-p", str(self.port)] + self.opts + [self.dest, "glos log --follow"],
                                         stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

        def reader():
            seen = False
            for raw in iter(self.follower.stdout.readline, b""):
                line = raw.decode("latin-1").rstrip("\r\n")
                if seen:
                    self.lines.put(line)
                elif mark in line:              # (GLOS logs each command: "GLOS-SSH exec=...")
                    seen = True
        threading.Thread(target=reader, daemon=True).start()
        return self

    def poll(self):
        got = []
        while True:
            try:
                got.append(self.lines.get_nowait())
            except queue.Empty:
                return got

    def close(self):
        if self.follower:
            # (the follow channel closed and the client gone before the master exits: GLOS's sshd kept a slot for
            # good when a connection was reset with log bytes still queued for it, four such on bench C 2026-11-27
            # left it refusing every connection; ROSS sent GLOS the fix)
            self.follower.terminate()
            try:
                self.follower.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.follower.kill()
            self.follower = None
            time.sleep(1.0)
        try:
            subprocess.run(["ssh", "-p", str(self.port)] + self.opts + ["-O", "exit", self.dest],
                           capture_output=True, timeout=30)
        except subprocess.TimeoutExpired:       # (a PC gone down: nothing left to close politely)
            pass
        shutil.rmtree(self.tmp, ignore_errors=True)


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    g = Glos(sys.argv[1], sys.argv[2])
    try:
        if sys.argv[3] == "up":
            return 0 if g.up() else 1
        rc, out, err = g.ssh(" ".join(sys.argv[3:]))
        sys.stdout.write(out)
        sys.stderr.write(err)
        return rc
    finally:
        g.close()


if __name__ == "__main__":
    sys.exit(main())
