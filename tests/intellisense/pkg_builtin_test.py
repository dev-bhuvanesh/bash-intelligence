#!/usr/bin/env python3
"""End-to-end checks for the pkg builtin, run against the built shell.

Nothing here touches the real package manager.  Every tool pkg can
call (apt-get, apt-cache, dpkg-query, snap, sudo, wget, dpkg) is
replaced by a stand-in on PATH that records its arguments in a log and
answers the way the test needs.  PATH holds only the stand-ins plus
links to the few real tools the probes pipe through (grep, sed), so
the backend detected is apt on any host, whatever its distribution.

pkg exists only in an interactive shell, from its first prompt on, so
each check types a line at the prompt of one, over a pseudo-terminal:
the script runs in a subshell with its output in files and no terminal
on its standard input.  Separate shells check where pkg must not exist:
`bash -c', and an interactive shell in which a pkg command on PATH or a
startup file's function already answers to the name.

What is checked is the behaviour around the commands, which the unit
test of the command builder cannot see: a dry run runs nothing at all,
the probes neither end a set -e script nor fire its ERR trap (and both
are back in force afterwards), pkg does not act without -y when there
is no terminal to ask on, -y reaches the package manager, and what runs
is what was shown: the caller's aliases and functions do not reach it.

Usage:  python3 pkg_builtin_test.py path/to/bash
"""

import os
import pty
import select
import shutil
import signal
import subprocess
import sys
import tempfile
import time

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
# snap list, dpkg-query and rpm -q report "not installed"; apt-cache
# show and dnf info report "available", except for the packages named
# in $PKG_TEST_UNAVAILABLE; everything else succeeds.
UNAVAILABLE = ('case " $PKG_TEST_UNAVAILABLE " in *" $2 "*) exit 1;; '
               'esac')
STANDINS = {
    "apt-get": 'exit 0',
    "apt-cache": 'case "$1" in\n'
                 'policy) echo "  Installed: (none)";;\n'
                 'show) %s;;\n'
                 'esac\nexit 0' % UNAVAILABLE,
    "dpkg-query": 'exit 1',
    "dpkg": 'echo amd64; exit 0',
    "snap": 'case "$1" in list) exit 1;; esac\nexit 0',
    "wget": 'exit 0',
    # Only used when the suite runs as a normal user.
    "sudo": 'exec "$@"',
}

# The same system without snapd, and a dnf system: install chooses
# between a download and the vendor's repository by what can run.
NO_SNAP = dict((k, v) for k, v in STANDINS.items() if k != "snap")
DNF_STANDINS = {
    "dnf": 'case "$1" in info) %s;; esac\nexit 0' % UNAVAILABLE,
    "rpm": 'exit 1',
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
        os.mkdir(self.home)
        self.make_bin(self.bin, STANDINS)
        self.bin_nosnap = os.path.join(self.root, "bin-nosnap")
        self.make_bin(self.bin_nosnap, NO_SNAP)
        self.bin_dnf = os.path.join(self.root, "bin-dnf")
        self.make_bin(self.bin_dnf, DNF_STANDINS)
        ext = os.path.join(self.root, "ext")
        os.mkdir(ext)
        with open(os.path.join(ext, "pkg"), "w") as f:
            f.write('#!/bin/sh\necho external pkg "$@"\n')
        os.chmod(os.path.join(ext, "pkg"), 0o755)
        self.ext_path = ext + ":" + self.bin
        self.shell = None

    @staticmethod
    def make_bin(directory, standins):
        os.mkdir(directory)
        for name, body in standins.items():
            path = os.path.join(directory, name)
            with open(path, "w") as f:
                f.write('#!/bin/sh\necho "%s $*" >> "$PKG_TEST_LOG"\n%s\n'
                        % (name, body))
            os.chmod(path, 0o755)
        for tool in REAL_TOOLS:
            real = shutil.which(tool)
            if real:
                os.symlink(real, os.path.join(directory, tool))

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

    def env(self, path=None):
        return {
            "PATH": path or self.bin,
            "HOME": self.home,
            "PKG_TEST_LOG": self.log,
            "ERR_LOG": self.errlog,
            "LC_ALL": "C",
            "TERM": "dumb",
            "HISTFILE": "/dev/null",
            "BASH_INTELLISENSE": "0",
        }

    def start(self):
        self.shell = Interactive(self.env(), cwd=self.home)

    def run(self, script):
        """Run SCRIPT at the interactive shell's prompt, in a subshell
        with no terminal on its standard input."""
        self.reset()
        return self.shell.run(script, self.root)

    def run_c(self, script, path=None):
        """Run SCRIPT with `bash -c'."""
        self.reset()
        p = subprocess.run([BASH, "--norc", "--noprofile", "-c", script],
                           stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, env=self.env(path),
                           cwd=self.home, timeout=30)
        return (p.returncode, p.stdout.decode("utf-8", "replace"),
                p.stderr.decode("utf-8", "replace"))

    def cleanup(self):
        if getattr(self, "shell", None):
            self.shell.close()
        shutil.rmtree(self.root, ignore_errors=True)


class Interactive:
    """An interactive shell on a pseudo-terminal, driven one line at a
    time.  run() types a line that sources the script in a subshell,
    with its output and status in files, and waits for the status."""

    def __init__(self, env, cwd, rcfile=None):
        args = [BASH, "--noprofile"]
        args += ["--rcfile", rcfile] if rcfile else ["--norc"]
        args.append("-i")
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            try:
                os.chdir(cwd)
                os.execve(BASH, args, env)
            finally:
                os._exit(127)
        self.seq = 0

    def drain(self, wait=0.0):
        end = time.time() + wait
        while True:
            left = max(0.0, end - time.time())
            r, _, _ = select.select([self.fd], [], [], left)
            if not r:
                if time.time() >= end:
                    return
                continue
            try:
                if not os.read(self.fd, 65536):
                    return
            except OSError:
                return

    def run(self, script, workdir, timeout=30):
        self.seq += 1
        base = os.path.join(workdir, "run%d" % self.seq)
        # Every shell numbers its runs from one in the same directory.
        # A status file left by an earlier shell made this one look
        # finished the moment it started, with its output still empty.
        for ext in (".rc", ".out", ".err"):
            try:
                os.unlink(base + ext)
            except OSError:
                pass
        with open(base + ".sh", "w") as f:
            f.write(script + "\n")
        line = ("( . '%s.sh' ) >'%s.out' 2>'%s.err' </dev/null; "
                "echo $? >'%s.rc'\n" % (base, base, base, base))
        os.write(self.fd, line.encode())
        end = time.time() + timeout
        status = None
        while time.time() < end:
            self.drain(0.02)
            try:
                with open(base + ".rc") as f:
                    text = f.read()
            except OSError:
                continue
            if text.endswith("\n"):
                status = int(text)
                break
        if status is None:
            return (-1, "", "timed out waiting for the prompt")
        out = open(base + ".out", encoding="utf-8", errors="replace").read()
        err = open(base + ".err", encoding="utf-8", errors="replace").read()
        return (status, out, err)

    def close(self):
        try:
            os.write(self.fd, b"exit\n")
        except OSError:
            pass
        end = time.time() + 5
        while time.time() < end:
            self.drain(0.05)
            pid, _ = os.waitpid(self.pid, os.WNOHANG)
            if pid:
                break
        else:
            os.kill(self.pid, signal.SIGKILL)
            os.waitpid(self.pid, 0)
        os.close(self.fd)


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


def test_no_terminal_needs_yes(sb):
    rc, out, err = sb.run("pkg install vlc")
    calls = sb.calls()
    check("no -y: with no terminal to ask on, nothing is installed",
          rc != 0 and not any(c.startswith("apt-get") for c in calls),
          "rc=%d calls=%r" % (rc, calls))
    check("no -y: the refusal says why, and how to proceed",
          "no terminal to confirm on" in err and "rerun with -y" in err,
          err)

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


def shown_command(out):
    """The command pkg showed at its confirmation prompt, or ""."""
    for line in out.split("\n"):
        if line.strip().startswith("command: "):
            return line.strip()[len("command: "):]
    return ""


def test_vendor_fallbacks(sb):
    # Software missing from the configured repositories is installed
    # the vendor's way: a download where it can run here, the vendor's
    # repository elsewhere.  The download used to be taken everywhere,
    # so the dnf and zypper repository recipes were never reached.
    # No -y and no terminal: pkg shows the command and runs nothing.
    def attempt(path, missing, line):
        rc, out, err = sb.run("PATH=%s; export PKG_TEST_UNAVAILABLE=%s; %s"
                              % (path, missing, line))
        calls = sb.calls()
        ran = [c for c in calls if " install" in c or "add-repo" in c]
        return rc, out, err, shown_command(out), ran

    rc, out, err, cmd, ran = attempt(sb.bin, "docker-ce",
                                     "pkg install docker")
    check("fallback: with snapd, a missing package comes from its snap",
          cmd.endswith("snap install docker") and not ran,
          "cmd=%r ran=%r\nstdout=%s" % (cmd, ran, out))

    rc, out, err, cmd, ran = attempt(sb.bin_nosnap, "docker-ce",
                                     "pkg install docker")
    check("fallback: without snapd, the vendor's repository instead",
          "download.docker.com" in cmd
          and cmd.endswith("apt-get install 'docker-ce'")
          and "snap" not in cmd and not ran,
          "cmd=%r ran=%r\nstdout=%s" % (cmd, ran, out))
    check("fallback: ... and it says a repository is being added",
          "adds the official Docker repository" in out, out)

    rc, out, err, cmd, ran = attempt(sb.bin_nosnap, "google-chrome-stable",
                                     "pkg install google chrome")
    check("fallback: chrome's .deb on apt, which needs no snapd",
          "google-chrome.deb" in cmd and not ran,
          "cmd=%r ran=%r\nstdout=%s" % (cmd, ran, out))

    rc, out, err, cmd, ran = attempt(sb.bin_dnf, "google-chrome-stable",
                                     "pkg install google chrome")
    check("fallback: on dnf, Google's rpm repository, not the .deb",
          "dl.google.com/linux/chrome/rpm" in cmd
          and cmd.endswith("dnf install 'google-chrome-stable'")
          and ".deb" not in cmd and not ran,
          "cmd=%r ran=%r\nstdout=%s" % (cmd, ran, out))

    rc, out, err, cmd, ran = attempt(sb.bin_nosnap, "spotify-client",
                                     "pkg install spotify")
    check("fallback: a snap-only download without snapd says what to do",
          rc != 0 and not cmd and "install snapd" in out
          and "pkg download spotify" in out,
          "rc=%d cmd=%r\nstdout=%s" % (rc, cmd, out))

    for line in ("pkg download google chrome", "pkg -n download chrome"):
        rc, out, err = sb.run("PATH=%s; %s" % (sb.bin_dnf, line))
        calls = sb.calls()
        check("download: %s on dnf stops, and runs nothing" % line,
              rc != 0 and not calls and "package for apt" in out
              and "pkg install" in out,
              "rc=%d calls=%r\nstdout=%s" % (rc, calls, out))


def test_exists_only_at_the_prompt(sb):
    # A builtin in the static table existed in every shell: it shadowed
    # a pkg command on PATH in scripts and was listed by enable, compgen
    # and help there.  Scripts now see upstream's builtins exactly.
    rc, out, err = sb.run_c("type -t pkg; echo \"[$?]\"")
    check("bash -c: there is no pkg", out == "[1]\n",
          "stdout=%r stderr=%r" % (out, err))
    rc, out, err = sb.run_c(
        "enable -a | grep -cw pkg; compgen -b | grep -cx pkg; "
        "help pkg >/dev/null 2>&1; echo \"help $?\"")
    check("bash -c: enable, compgen and help do not know it",
          out == "0\n0\nhelp 1\n", "stdout=%r stderr=%r" % (out, err))

    rc, out, err = sb.run_c("pkg install vlc", path=sb.ext_path)
    check("bash -c: a pkg command on PATH is the one that runs",
          rc == 0 and out == "external pkg install vlc\n",
          "rc=%d stdout=%r stderr=%r" % (rc, out, err))

    rc, out, err = sb.run("type -t pkg; help pkg")
    check("prompt: pkg is a builtin, with help",
          out.startswith("builtin\npkg: pkg install|update|delete"),
          "stdout=%r stderr=%r" % (out, err))
    rc, out, err = sb.run("alias")
    check("prompt: its everyday aliases are defined",
          "alias info='pkg info'" in out, "stdout=%r" % out)


def test_steps_aside(sb):
    # Something already answering to pkg keeps the name; the aliases
    # then have nothing to map to and are not defined either.
    shell = Interactive(sb.env(sb.ext_path), cwd=sb.home)
    try:
        rc, out, err = shell.run("type -t pkg; alias; pkg info vlc",
                                 sb.root)
    finally:
        shell.close()
    check("prompt: a pkg command on PATH keeps the name, and no alias "
          "is defined", out == "file\nexternal pkg info vlc\n",
          "stdout=%r stderr=%r" % (out, err))

    # A startup file runs before the first prompt; a `bind' in it brings
    # readline up early, and pkg still waits for the prompt.
    rcfile = os.path.join(sb.root, "rc")
    with open(rcfile, "w") as f:
        f.write("bind 'set bell-style none'\n"
                "pkg () { echo 'function pkg'; }\n"
                "info () { echo 'function info'; }\n")
    shell = Interactive(sb.env(), cwd=sb.home, rcfile=rcfile)
    try:
        rc, out, err = shell.run(
            "pkg; info; unset -f pkg; type -t pkg; echo \"[$?]\"; alias",
            sb.root)
    finally:
        shell.close()
    check("prompt: a startup file's function keeps the name, even after "
          "a bind", out == "function pkg\nfunction info\n[1]\n",
          "stdout=%r stderr=%r" % (out, err))

    rcfile = os.path.join(sb.root, "rc2")
    with open(rcfile, "w") as f:
        f.write("bind 'set bell-style none'\n"
                "PATH=%s\n" % sb.ext_path)
    shell = Interactive(sb.env(), cwd=sb.home, rcfile=rcfile)
    try:
        rc, out, err = shell.run("type -t pkg", sb.root)
    finally:
        shell.close()
    check("prompt: a pkg command a startup file puts on PATH after a bind "
          "keeps the name", out == "file\n",
          "stdout=%r stderr=%r" % (out, err))


def main():
    if not os.access(BASH, os.X_OK):
        print("no shell at %s: build it first" % BASH)
        print("\n0 passed, 1 failed")
        return 1
    base = os.environ.get("INTELLISENSE_TEST_TMP") or None
    sb = Sandbox(base)
    try:
        sb.start()
        test_exists_only_at_the_prompt(sb)
        test_steps_aside(sb)
        test_dry_run_runs_nothing(sb)
        test_probes_and_errexit(sb)
        test_no_terminal_needs_yes(sb)
        test_yes_reaches_package_manager(sb)
        test_runs_what_it_shows(sb)
        test_vendor_fallbacks(sb)
    finally:
        sb.cleanup()
    print("\n%d passed, %d failed" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
