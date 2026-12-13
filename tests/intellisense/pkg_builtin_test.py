#!/usr/bin/env python3
"""End-to-end checks for the pkg builtin, run against the built shell.

Nothing here touches the real package manager.  Every tool pkg can
call (apt-get, apt-cache, dpkg-query, snap, sudo, wget, dpkg) is
replaced by a stand-in on PATH that records its arguments in a log and
answers the way the test needs.  PATH holds only the stand-ins plus
links to the few real tools the probes pipe through (grep, sed), so
the backend detected is apt on any host, whatever its distribution.

What is checked is the behaviour around the commands, which the unit
test of the command builder cannot see: a dry run runs nothing at all,
the probes neither end a set -e script nor fire its ERR trap (and both
are back in force afterwards), a non-interactive shell does not act
without -y, -y reaches the package manager, and what runs is what was
shown: the caller's aliases and functions do not reach it.

Usage:  python3 pkg_builtin_test.py path/to/bash
"""

import os
import shutil
import subprocess
import sys
import tempfile

BASH = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "./bash")

PASS = 0
FAIL = 0


def check(name, ok, detail=""):
    global PASS, FAIL
    if ok:
        PASS += 1
        print("PASS  %s" % name)
    else:
        FAIL += 1
        print("FAIL  %s" % name)
        if detail:
            for line in detail.rstrip("\n").split("\n"):
                print("      %s" % line)


# Each stand-in logs "name args..." and exits with the status given.
# snap list and dpkg-query report "not installed"; apt-cache show
# reports "available"; everything else succeeds.
STANDINS = {
    "apt-get": 'exit 0',
    "apt-cache": 'case "$1" in policy) echo "  Installed: (none)";; esac\n'
                 'exit 0',
    "dpkg-query": 'exit 1',
    "dpkg": 'echo amd64; exit 0',
    "snap": 'case "$1" in list) exit 1;; esac\nexit 0',
    "wget": 'exit 0',
    # Only used when the suite runs as a normal user.
    "sudo": 'exec "$@"',
}

REAL_TOOLS = ("grep", "sed")


class Sandbox:
    def __init__(self, base):
        self.root = tempfile.mkdtemp(prefix="pkg.", dir=base)
        self.bin = os.path.join(self.root, "bin")
        self.home = os.path.join(self.root, "home")
        self.log = os.path.join(self.root, "calls.log")
        self.errlog = os.path.join(self.root, "err.log")
        os.mkdir(self.bin)
        os.mkdir(self.home)
        for name, body in STANDINS.items():
            path = os.path.join(self.bin, name)
            with open(path, "w") as f:
                f.write('#!/bin/sh\necho "%s $*" >> "$PKG_TEST_LOG"\n%s\n'
                        % (name, body))
            os.chmod(path, 0o755)
        for tool in REAL_TOOLS:
            real = shutil.which(tool)
            if real:
                os.symlink(real, os.path.join(self.bin, tool))

    def reset(self):
        for p in (self.log, self.errlog):
            if os.path.exists(p):
                os.unlink(p)

    def calls(self):
        if not os.path.exists(self.log):
            return []
        with open(self.log) as f:
            return [line.rstrip("\n") for line in f]

    def err_trap_hits(self):
        if not os.path.exists(self.errlog):
            return 0
        with open(self.errlog) as f:
            return len(f.read().split())

    def run(self, script):
        """Run SCRIPT non-interactively, with no terminal on stdin."""
        self.reset()
        env = {
            "PATH": self.bin,
            "HOME": self.home,
            "PKG_TEST_LOG": self.log,
            "ERR_LOG": self.errlog,
            "LC_ALL": "C",
        }
        p = subprocess.run([BASH, "--norc", "--noprofile", "-c", script],
                           stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, env=env, timeout=30)
        return (p.returncode, p.stdout.decode("utf-8", "replace"),
                p.stderr.decode("utf-8", "replace"))

    def cleanup(self):
        shutil.rmtree(self.root, ignore_errors=True)


def test_dry_run_runs_nothing(sb):
    scripts = [
        "pkg -n install vlc",
        "pkg -n -y install vlc",
        "pkg -n update vlc",
        "pkg -n delete vlc",
        "pkg -n info vlc",
        "pkg -n download vlc",
        "pkg -n download google chrome",
        "pkg -n -y delete google chrome",
    ]
    for s in scripts:
        rc, out, err = sb.run(s)
        calls = sb.calls()
        check("dry run: %s executes nothing" % s,
              rc == 0 and not calls,
              "rc=%d calls=%r\nstdout=%s\nstderr=%s" % (rc, calls, out, err))

    rc, out, err = sb.run("pkg -n install vlc")
    check("dry run: still shows the command it would run",
          "apt-get install 'vlc'" in out, out)
    check("dry run: says the installed check was skipped",
          "not checked (dry run)" in out, out)


def test_probes_and_errexit(sb):
    # Every probe here answers "no".  Under set -e that used to end the
    # script at the first one.
    rc, out, err = sb.run(
        "set -e; trap 'echo e >> \"$ERR_LOG\"' ERR; "
        "pkg info vlc; echo survived")
    calls = sb.calls()
    check("set -e: a probe answering no does not end the script",
          rc == 0 and "survived" in out,
          "rc=%d\nstdout=%s\nstderr=%s" % (rc, out, err))
    check("set -e: the probes did run",
          any(c.startswith("dpkg-query") for c in calls)
          and any(c.startswith("snap list") for c in calls), repr(calls))
    check("ERR trap: no probe fires it", sb.err_trap_hits() == 0,
          "hits=%d" % sb.err_trap_hits())
    check("info: the read-only command ran after the probes",
          "apt-cache policy vlc" in calls, repr(calls))

    # Both are back in force once pkg returns.
    rc, out, err = sb.run("set -e; pkg info vlc; false; echo not-reached")
    check("set -e: back in force after pkg returns",
          rc != 0 and "not-reached" not in out,
          "rc=%d\nstdout=%s" % (rc, out))

    rc, out, err = sb.run(
        "trap 'echo e >> \"$ERR_LOG\"' ERR; pkg info vlc; false; true")
    check("ERR trap: restored, and fires for the user's own command",
          sb.err_trap_hits() == 1, "hits=%d" % sb.err_trap_hits())


def test_non_interactive_needs_yes(sb):
    rc, out, err = sb.run("pkg install vlc")
    calls = sb.calls()
    check("no -y: a script cannot be prompted, so nothing is installed",
          rc != 0 and not any(c.startswith("apt-get") for c in calls),
          "rc=%d calls=%r" % (rc, calls))
    check("no -y: the refusal says how to proceed",
          "rerun with -y" in err, err)

    rc, out, err = sb.run("pkg download vlc")
    calls = sb.calls()
    check("no -y: download installs nothing either",
          rc != 0 and "snap install vlc" not in calls,
          "rc=%d calls=%r" % (rc, calls))


def test_yes_reaches_package_manager(sb):
    rc, out, err = sb.run("pkg -y install vlc")
    calls = sb.calls()
    check("-y: install runs, with the package manager's own -y",
          rc == 0 and "apt-get install -y vlc" in calls,
          "rc=%d calls=%r\nstderr=%s" % (rc, calls, err))
    check("-y: the index refresh runs first",
          "apt-get update" in calls
          and calls.index("apt-get update")
          < calls.index("apt-get install -y vlc")
          if "apt-get install -y vlc" in calls else False, repr(calls))

    rc, out, err = sb.run("pkg -y download vlc")
    calls = sb.calls()
    check("-y: download runs the snap command",
          rc == 0 and "snap install vlc" in calls,
          "rc=%d calls=%r\nstderr=%s" % (rc, calls, err))

    # An argument is data: a name that looks like shell syntax reaches
    # the tool as one word.
    rc, out, err = sb.run("pkg -y install 'x;touch pwned'")
    calls = sb.calls()
    check("-y: a hostile name stays one quoted argument",
          not os.path.exists(os.path.join(sb.home, "pwned"))
          and not any(c.startswith("touch") for c in calls),
          "calls=%r" % (calls,))


def test_runs_what_it_shows(sb):
    # The commands used to run in the caller's shell, where its aliases
    # and functions applied: pkg showed one command and ran another.
    rc, out, err = sb.run(
        "apt-get () { echo 'apt-get hijacked' >> \"$PKG_TEST_LOG\"; }; "
        "sudo () { echo 'sudo hijacked' >> \"$PKG_TEST_LOG\"; }; "
        "pkg -y install vlc")
    calls = sb.calls()
    check("functions: one named like the tool does not replace it",
          rc == 0 and "apt-get install -y vlc" in calls
          and not any("hijacked" in c for c in calls),
          "rc=%d calls=%r\nstderr=%s" % (rc, calls, err))

    # A probe answered by a function: vlc "installed", so nothing ran.
    rc, out, err = sb.run(
        "dpkg-query () { echo 'install ok installed'; }; "
        "pkg -y install vlc")
    calls = sb.calls()
    check("functions: a probe is not answered by one",
          rc == 0 and "apt-get install -y vlc" in calls,
          "rc=%d calls=%r\nstdout=%s" % (rc, calls, out))

    rc, out, err = sb.run(
        "shopt -s expand_aliases\n"
        "alias apt-get='echo apt-get hijacked >> \"$PKG_TEST_LOG\" #'\n"
        "pkg -y install vlc")
    calls = sb.calls()
    check("aliases: one named like the tool does not replace it",
          rc == 0 and "apt-get install -y vlc" in calls
          and not any("hijacked" in c for c in calls),
          "rc=%d calls=%r\nstderr=%s" % (rc, calls, err))

    # The string reaches sh as printed: the caller's shell neither
    # expands it nor takes its quotes off.
    rc, out, err = sb.run("pkg -y install 'x$HOME'")
    calls = sb.calls()
    check("the command reaches the shell as printed, quotes and all",
          rc == 0 and "apt-get install -y x$home" in calls,
          "rc=%d calls=%r\nstdout=%s" % (rc, calls, out))

    # Bash looks up a function for a name with a slash in it as well.
    rc, out, err = sb.run(
        "function /bin/sh { echo 'sh hijacked' >> \"$PKG_TEST_LOG\"; }; "
        "pkg -y install vlc")
    calls = sb.calls()
    check("functions: one named /bin/sh does not replace the shell",
          rc == 0 and "apt-get install -y vlc" in calls
          and not any("hijacked" in c for c in calls),
          "rc=%d calls=%r\nstderr=%s" % (rc, calls, err))


def main():
    if not os.access(BASH, os.X_OK):
        print("no shell at %s: build it first" % BASH)
        print("\n0 passed, 1 failed")
        return 1
    base = os.environ.get("INTELLISENSE_TEST_TMP") or None
    sb = Sandbox(base)
    try:
        test_dry_run_runs_nothing(sb)
        test_probes_and_errexit(sb)
        test_non_interactive_needs_yes(sb)
        test_yes_reaches_package_manager(sb)
        test_runs_what_it_shows(sb)
    finally:
        sb.cleanup()
    print("\n%d passed, %d failed" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
