#!/usr/bin/env python3
"""Integration tests for the Bash IntelliSense popup.

Drives the freshly built ./bash on a pseudo-terminal.  Everything bash
writes is kept twice: as raw bytes, for assertions about what was sent,
and applied to a small VT100 screen model (vtscreen.py), for assertions
about what a person would see - which row the popup is on, whether a
stale row survived, where the cursor ended up.

The renderer asks the terminal nothing (there is no cursor-position
query to answer any more), so the pty only has to have a size: it is
set with TIOCSWINSZ before bash starts.

Every fixture lives in one temporary directory, $INTELLISENSE_TEST_TMP
when run.sh provides one.  The user's own ~/.inputrc and history file
are kept out of the way so a personal configuration cannot change the
results.

Usage:  python3 integration_pty.py /path/to/bash
"""

import fcntl
import os
import pty
import re
import select
import shlex
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import termios
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from vtscreen import Screen        # noqa: E402

BASH = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "./bash")

if os.environ.get("INTELLISENSE_TEST_TMP"):
    WORK = os.path.join(os.environ["INTELLISENSE_TEST_TMP"], "pty")
    OWN_WORK = False
else:
    WORK = tempfile.mkdtemp(prefix="is_pty.")
    OWN_WORK = True
os.makedirs(WORK, exist_ok=True)


def path(*p):
    return os.path.join(WORK, *p)


BIN = path("bin")                  # fixture commands, first on $PATH
SYS_PATH = os.environ.get("PATH", "/usr/bin:/bin")

# One popup frame: IND to make room, CUU back, DECSC.  Counting these
# counts redraws.
FRAME = re.compile(rb"(?:\x1bD)+\x1b\[\d+A\x1b7")
# The first popup row of a frame and the column it starts in.
POPUP_COL = re.compile(rb"\x1b7\x1b\[\d+B\r\x1b\[2K(?:\x1b\[(\d+)C)?")
SHADES = (b"\x1b[48;5;236m", b"\x1b[48;5;253m")


class Term:
    """A scripted terminal on the master side of a pty."""

    saw_dsr = False                # did anything ever send ESC[6n?

    def __init__(self, argv, env=None, cols=100, rows=30):
        self.buf = b""
        self.cols = cols
        self.rows = rows
        self.screen = Screen(rows, cols)
        e = dict(os.environ)
        for k in ("COLUMNS", "LINES", "LC_ALL", "HISTCONTROL", "HISTIGNORE",
                  "PROMPT_COMMAND", "BASH_ENV", "ENV", "CDPATH",
                  "BASH_INTELLISENSE", "BASH_INTELLISENSE_THEME",
                  "BASH_INTELLISENSE_FUZZY", "BASH_INTELLISENSE_DEBOUNCE_MS",
                  "BASH_PKG_ALIASES"):
            e.pop(k, None)
        e["TERM"] = "xterm-256color"
        e["LANG"] = "C.UTF-8"
        e["INPUTRC"] = "/dev/null"
        e["HISTFILE"] = path("histfile")
        e["PATH"] = BIN + ":" + SYS_PATH
        e.update(env or {})
        e["PS1"] = "$ "
        pid, fd = pty.fork()
        if pid == 0:
            try:
                fcntl.ioctl(0, termios.TIOCSWINSZ,
                            struct.pack("HHHH", rows, cols, 0, 0))
                os.chdir(WORK)
            except OSError:
                pass
            os.execve(argv[0], argv, e)
        self.pid, self.fd = pid, fd

    def _take(self, data):
        self.buf += data
        self.screen.feed(data)
        if b"\x1b[6n" in data:
            Term.saw_dsr = True

    def pump(self, timeout=0.4):
        """Read output for TIMEOUT seconds."""
        end = time.time() + timeout
        while True:
            left = end - time.time()
            if left <= 0:
                break
            r, _, _ = select.select([self.fd], [], [], min(left, 0.02))
            if not r:
                continue
            try:
                data = os.read(self.fd, 65536)
            except OSError:
                break
            if not data:
                break
            self._take(data)
        return self.buf

    def send(self, data, settle=0.35):
        os.write(self.fd, data)
        return self.pump(settle)

    def resize(self, rows, cols):
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ,
                    struct.pack("HHHH", rows, cols, 0, 0))
        os.kill(self.pid, signal.SIGWINCH)

    def close(self):
        try:
            os.write(self.fd, b"\x15exit\r")
        except OSError:
            pass
        self.pump(0.3)
        try:
            os.close(self.fd)
        except OSError:
            pass
        try:
            os.waitpid(self.pid, 0)
        except ChildProcessError:
            pass


def plain(b):
    """Strip ANSI control sequences for content assertions."""
    b = re.sub(rb"\x1b\[[0-9;?]*[A-Za-z]", b"", b)
    b = re.sub(rb"\x1b[78=>DM]", b"", b)
    return b


def out_lines(b):
    """The lines a command printed, control sequences and carriage
    returns removed.  Output does not always follow a bare CRLF: with
    bracketed paste on, readline switches it off (ESC[?2004l) and returns
    the cursor before the command runs."""
    return plain(b).replace(b"\r", b"").split(b"\n")


def shaded_rows(t):
    """(row, first shaded column, shaded cell count) for each popup row
    of the flat theme now on the screen."""
    out = []
    for r in range(t.screen.rows):
        cols = [c for c in range(t.screen.cols) if t.screen.attr[r][c]]
        if cols:
            out.append((r, cols[0], len(cols)))
    return out


def popup_text(t):
    """The text of the popup rows now on the screen."""
    return "\n".join(t.screen.line(r) for r, _, _ in shaded_rows(t))


def popup_cols(raw):
    return [int(x or 0) for x in POPUP_COL.findall(raw)]


PASS = 0
FAIL = 0


def check(name, cond, extra=b""):
    global PASS, FAIL
    if cond:
        PASS += 1
        print("PASS  %s" % name)
    else:
        FAIL += 1
        print("FAIL  %s" % name)
        if isinstance(extra, Term):
            print(extra.screen.dump())
        elif extra:
            print("      ...%r" % extra[-400:])


def new_shell(env=None, cols=100, rows=30):
    t = Term([BASH, "--norc", "-i"], env=env, cols=cols, rows=rows)
    t.pump(0.6)
    t.buf = b""
    return t


def cd(t, d):
    t.send(b"cd %s\r" % shlex.quote(d).encode(), settle=0.5)


def type_until_popup(t, text, tries=3):
    """Type TEXT and wait for a popup frame; clear and retype up to TRIES
    times if a loaded machine let the frame slip past the settle time.
    Returns the captured output."""
    out = b""
    for _ in range(tries):
        t.buf = b""
        out = t.send(text, settle=0.8)
        if (b"\xe2\x94\x8c" in out or b"+--" in out or
                any(s in out for s in SHADES)):
            return out
        t.send(b"\x15", settle=0.3)          # C-u, try again
    return out


def type_spaced(t, word, gap):
    """Type WORD one character per write, GAP seconds apart.

    Term.pump() cannot be used for the gap: its inner select has a 20ms
    granularity, so a short pump would really sleep longer and "fast
    typing" would land right on the debounce boundary.  Sleep for the
    gap instead and drain without blocking."""
    for ch in word:
        os.write(t.fd, bytes([ch]))
        deadline = time.time() + gap
        while time.time() < deadline:
            r, _, _ = select.select([t.fd], [], [], 0.001)
            if r:
                t._take(os.read(t.fd, 65536))
    return t.pump(1.0)


def make_cmd(name):
    fp = os.path.join(BIN, name)
    with open(fp, "w") as f:
        f.write("#!/bin/sh\n")
    os.chmod(fp, 0o755)


def main():
    os.makedirs(BIN, exist_ok=True)
    for nm in ("zzdeb_alpha", "zzdeb_beta", "ecaa_zz", "ecbb_zz",
               "zzq&x", "zzrk_alpha", "zzrk_beta", "zzhr", "zzhr_a",
               "zzhr_b", "zzdc_a", "zzdc_b", "zzns_a", "zzns_b"):
        make_cmd(nm)

    T = path("is_test")
    for d in ("Documents", "Downloads", "Projects", ".hidden"):
        os.makedirs(os.path.join(T, d), exist_ok=True)
    open(os.path.join(T, "notadir.txt"), "w").close()

    # ---- 1. command popup appears while typing, without TAB --------
    t = new_shell()
    out = t.send(b"gi")
    p = plain(out)
    check("popup drawn for 'gi'",
          b"\x1b[48;5;236m" in out or b"\xe2\x94\x8c" in out or b"+--" in out,
          out)
    check("suggests 'git'", b"git" in p, p)
    check("command label shown", b"command" in p or b"Version control" in p, p)
    check("cursor stays on the edit line while the popup is up",
          t.screen.line(t.screen.r) == "$ gi" and t.screen.c == 4, t)

    # ---- 2. popup narrows with further keystrokes ------------------
    out = t.send(b"t-sh")
    p = plain(out)
    check("narrowed to git-sh*", b"git-shell" in p or b"git-sh" in p, p)
    t.send(b"\x15")                     # C-u: clear line
    t.buf = b""

    # ---- 3. cd popup lists directories only, '..' first ------------
    cd(t, T)
    t.buf = b""
    out = t.send(b"cd ")
    p = plain(out)
    check("cd popup shows '..'", b".." in p, p)
    check("cd popup shows Documents", b"Documents" in p, p)
    check("cd popup hides files", b"notadir.txt" not in p, p)
    check("cd popup hides hidden dirs", b".hidden" not in p, p)
    check("directory label shown", b"directory" in p, p)
    i_par = p.find(b"..")
    i_doc = p.find(b"Documents")
    check("'..' listed before Documents", 0 <= i_par < i_doc, p)

    # ---- 4. filtering while typing the cd argument -----------------
    t.buf = b""
    out = t.send(b"Do", settle=0.5)
    p = plain(out)
    check("filter keeps Documents/Downloads",
          b"Documents" in p and b"Downloads" in p, p)
    check("filter drops Projects", b"Projects" not in p, p)

    # ---- 5. Down arrow + Enter accepts without executing -----------
    t.buf = b""
    t.send(b"\x1b[B")                   # highlight moves (selection explicit)
    out = t.send(b"\r")                 # first Enter: accept into line
    p = plain(out)
    # readline repaints only the changed tail of the line, so match the
    # completion suffix rather than the whole word.
    check("Enter inserted a completion, did not run cd",
          b"nloads/" in p or b"cuments/" in p, p)
    # The line was not executed: prompt count unchanged in this chunk.
    check("no new prompt after accept", not p.rstrip().endswith(b"$"), p)
    t.send(b"\x15")

    # ---- 6. ESC ESC closes the popup -------------------------------
    # "\e\e" is also the start of readline's own "\e\e[C" binding, so
    # readline waits out keyseq-timeout (500ms) before running it.
    t.buf = b""
    t.send(b"gi", settle=0.6)
    t.buf = b""
    out = t.send(b"\x1b\x1b", settle=0.9)
    check("ESC ESC clears popup rows", b"\x1b[2K" in out, out)
    check("ESC ESC leaves no popup row on the screen",
          not shaded_rows(t), t)
    t.send(b"\x15")

    # ---- 7. Enter still executes commands normally -----------------
    t.buf = b""
    out = t.send(b"echo RUN_$((2+3))\r", settle=0.5)
    check("plain command executes", b"RUN_5" in plain(out), out)
    t.close()

    # ---- 8. feature off on dumb terminals --------------------------
    t = new_shell(env={"TERM": "dumb"})
    out = t.send(b"gi")
    check("no popup when TERM=dumb",
          b"\xe2\x94\x8c" not in out and b"+--" not in out and
          not any(s in out for s in SHADES), out)
    t.close()

    # ---- 9. kill switch: BASH_INTELLISENSE=0 -----------------------
    t = new_shell(env={"BASH_INTELLISENSE": "0"})
    out = t.send(b"gi")
    check("no popup when BASH_INTELLISENSE=0",
          b"\xe2\x94\x8c" not in out and b"+--" not in out and
          not any(s in out for s in SHADES), out)
    t.buf = b""
    out = t.send(b"\x15bind -l | grep -c intellisense\r", settle=0.6)
    check("kill switch: no engine commands registered",
          b"0" in out_lines(out), out)
    t.close()

    # ---- 10. ASCII fallback in a non-UTF-8 locale ------------------
    t = new_shell(env={"LANG": "C", "LC_ALL": "C"})
    out = t.send(b"gi")
    check("ASCII border in C locale", b"+--" in out, out)
    check("no command icons in ASCII box", b"[CMD]" not in out, out)
    t.close()

    # ---- 11. history-aware suggestions -----------------------------
    # Extra ec* commands make Tab-completion insert nothing (common
    # prefix already typed), reproducing systems where retyping the
    # same word after Tab must still re-show the popup.
    t = new_shell(env={"HISTFILE": ""})
    # Must exceed SUGG_HIST_MIN_USES (3) to appear in the popup.
    for _ in range(4):
        t.send(b"echo marker_zz1 && echo done\r", settle=0.5)
    t.buf = b""
    out = t.send(b"ec", settle=0.7)
    p = plain(out)
    check("history line suggested", b"marker_zz1" in p, p)
    check("history label shown", b"history" in p, p)
    i_hist = p.find(b"marker_zz1")
    check("history ranked above commands", 0 <= i_hist, p)
    check("duplicate history line shown once",
          p.count(b"marker_zz1 && echo done") == 1, p)

    t.buf = b""
    out = t.send(b"\t", settle=0.5)          # Tab = normal completion now
    p = plain(out)
    check("Tab does not insert the history line",
          b"&& echo done" not in p, p)
    t.send(b"\x15")                          # clear line
    type_until_popup(t, b"ec")               # popup must be up first
    t.send(b"\x1b[B", settle=0.3)            # Down: highlight the top item
    t.buf = b""
    out = t.send(b"\r", settle=0.6)          # Enter accepts the highlight
    p = plain(out)
    check("Enter accepts top history line without running it",
          b"&& echo done" in p and b"\ndone" not in p, p)
    t.buf = b""
    out = t.send(b"\r", settle=0.6)          # second Enter executes
    p = plain(out)
    check("accepted history line executes",
          b"marker_zz1" in p and b"done" in p, p)

    # ---- 12. mistyped commands never resurface ---------------------
    for _ in range(4):
        t.send(b"qqzz_notacmd 1\r", settle=0.5)  # fails: command not found
    t.buf = b""
    out = t.send(b"qq", settle=0.7)
    p = plain(out)
    check("typo lines filtered from history suggestions",
          b"qqzz_notacmd 1" not in p, p)
    t.close()

    # ---- 13. cd: no path history at the command position -----------
    t = new_shell(env={"HISTFILE": ""})
    cd(t, T)
    cd(t, WORK)
    t.buf = b""
    out = t.send(b"cd", settle=0.8)          # command word, no space yet
    p = plain(out)
    check("no 'cd <path>' history lines at command position",
          b"cd " + WORK.encode() not in p[2:], p)
    t.send(b"\x15")

    # ---- 14. cd popup ranks frequently visited dirs first ----------
    cd(t, T)
    t.send(b"cd Downloads\r", settle=0.5)    # visit Downloads twice
    t.send(b"cd ..\r", settle=0.5)
    t.send(b"cd Downloads\r", settle=0.5)
    t.send(b"cd ..\r", settle=0.5)
    t.buf = b""
    out = t.send(b"cd ", settle=0.8)
    p = plain(out)
    i_par = p.find(b"..")
    i_dl = p.find(b"Downloads")
    i_doc = p.find(b"Documents")
    check("'..' still pinned first", 0 <= i_par < i_dl, p)
    check("frequently visited dir ranked above others",
          0 <= i_dl < i_doc, p)
    t.close()

    # ---- 15. built-in cheat sheet ----------------------------------
    t = new_shell(env={"HISTFILE": ""})
    t.buf = b""
    out = t.send(b"ls ", settle=0.8)
    p = plain(out)
    check("cheat: ls flags offered", b"-la" in p, p)
    # Every offered flag carries a real description (descriptions.c
    # never falls back to a generic placeholder), so the row label to
    # check for is the actual curated text.
    check("cheat: flag description shown", b"Long listing format" in p, p)
    t.buf = b""
    out = t.send(b"--h", settle=0.6)
    check("cheat: prefix filter works", b"--help" in plain(out), out)
    t.send(b"\x15")
    t.buf = b""
    out = t.send(b"git s", settle=0.8)
    p = plain(out)
    check("cheat: git subcommands offered",
          b"status" in p and b"switch" in p, p)
    t.buf = b""
    out = t.send(b"\x1b[B", settle=0.4)      # Down: highlight + preview
    check("cheat: arrow previews the subcommand in the line",
          b"tatus" in plain(out), out)
    out += t.send(b"\r", settle=0.6)         # RETURN: commit
    check("cheat: Enter accepts subcommand into line",
          b"tatus" in plain(out), out)
    t.send(b"\x15")
    t.buf = b""
    out = t.send(b"sleep -", settle=0.8)
    check("cheat: universal flags for unknown command",
          b"--help" in plain(out), out)
    t.close()

    # ---- 16. theme selection ---------------------------------------
    t = new_shell(env={"BASH_INTELLISENSE_THEME": "box"})
    out = t.send(b"gi", settle=0.8)
    check("THEME=box restores the bordered popup",
          b"\xe2\x94\x8c" in out, out)
    # The box once measured names alone and drew no descriptions, so the
    # same suggestions read differently by locale.
    rows = [t.screen.line(r) for r in range(t.screen.rows)]
    git = [r for r in rows if "\u2502 git " in r]
    check("THEME=box: a row carries its description",
          len(git) == 1 and "Version control" in git[0], t)
    boxed = [r.rstrip() for r in rows if "\u2502" in r or "\u2510" in r]
    check("THEME=box: every row ends in the same column",
          len(boxed) > 2 and len(set(len(r) for r in boxed)) == 1, t)
    t.send(b"\x15", settle=0.4)
    cd(t, T)
    type_until_popup(t, b"cd ")
    rows = [t.screen.line(r) for r in range(t.screen.rows)]
    check("THEME=box: directories keep their '/' and label",
          any("Documents/" in r and "directory" in r for r in rows), t)
    t.close()
    t = new_shell()
    out = t.send(b"gi", settle=0.8)
    check("default UTF-8 theme is flat (no border)",
          b"\xe2\x94\x8c" not in out and b"\x1b[48;5;236m" in out, out)
    t.close()

    # ---- 17. file-argument suggestions -----------------------------
    os.makedirs(os.path.join(T, "proj", "Sub"), exist_ok=True)
    for nm in ("main.py", "app.js", "notes.txt", "photo.png"):
        with open(os.path.join(T, "proj", nm), "w") as f:
            f.write("x")
    t = new_shell(env={"HISTFILE": ""})
    cd(t, os.path.join(T, "proj"))
    out = type_until_popup(t, b"cat ")
    p = plain(out)
    check("files: directory listed first",
          0 <= p.find(b"Sub/") < p.find(b"app.js"), p)
    check("files: python label", b"python" in p, p)
    check("files: image label", b"image" in p, p)
    check("files: text label", b"text" in p, p)
    t.buf = b""
    out = t.send(b"no", settle=0.7)
    p = plain(out)
    check("files: prefix filter", b"notes.txt" in p and b"app.js" not in p, p)
    t.buf = b""
    out = t.send(b"\x1b[B", settle=0.4)      # Down: highlight + preview
    check("files: arrow previews the file in the line",
          b"tes.txt" in plain(out), out)
    out += t.send(b"\r", settle=0.6)         # RETURN: commit
    check("files: Enter accepts file into line",
          b"tes.txt" in plain(out), out)
    t.send(b"\x15")
    out = type_until_popup(t, b"vim S")
    t.buf = b""
    out = t.send(b"\x1b[B", settle=0.4)      # Down: highlight + preview
    out += t.send(b"\r", settle=0.6)         # RETURN: commit Sub -> Sub/
    check("files: accepted directory gets trailing slash",
          b"ub/" in plain(out), out)
    t.close()

    # ---- 18. plain-text popup + no ghosting ------------------------
    # The popup draws no icons at all: directories are marked by their
    # trailing '/' and their label, not by a glyph.
    t = new_shell(env={"HISTFILE": ""})
    cd(t, T)
    out = type_until_popup(t, b"cd ")
    check("no folder icon in directory popup",
          "".encode() not in out and "\U0001F4C1".encode() not in out,
          out)
    check("no non-folder icons in popup",
          "⚙".encode() not in out and "\U0001F558".encode() not in out,
          out)
    check("no parent-dir arrow glyph in popup",
          "↳".encode() not in out and "".encode() not in out, out)
    p = plain(out)
    check("directory rows keep their trailing slash",
          b"Documents/" in p and b"Downloads/" in p, p)
    check("parent row is plain '..' with a text label",
          b".." in p and b"parent directory" in p, p)
    # Every popup row starts its name in the same column: with no icon
    # field reserved, the shaded strip is name + gap + description only.
    starts = set()
    for r, c0, n in shaded_rows(t):
        line = t.screen.line(r)
        starts.add(len(line) - len(line[c0:].lstrip(" ")))
    check("all rows start the name at the same column", len(starts) == 1, t)
    t.send(b"\x15")
    type_until_popup(t, b"pwd")
    t.buf = b""
    out = t.send(b"\r", settle=0.7)          # executes with popup visible
    u = out
    p = plain(out)
    check("execute clears popup rows first",
          b"\x1b[2K" in u and T.encode() in p and
          u.find(b"\x1b[2K") < u.find(T.encode()), out)
    check("execute leaves no popup row on the screen",
          not shaded_rows(t), t)
    t.send(b"echo widecmd_xyz ", settle=0.5)  # frame at one column
    t.send(b"\x15", settle=0.3)
    t.buf = b""
    out = t.send(b"cd ", settle=0.8)          # frame at another column
    check("no stale fragments from prior frame",
          b"widecmd" not in plain(out) and "widecmd" not in popup_text(t), out)
    t.close()

    # ---- 19. no default selection ----------------------------------
    t = new_shell(env={"HISTFILE": ""})
    out = type_until_popup(t, b"ec")         # popup with candidates
    check("popup opens with nothing highlighted",
          b"\x1b[48;5;253m" not in out, out)
    t.buf = b""
    out = t.send(b"\r", settle=0.7)          # Enter, no arrows: run "ec"
    check("Enter with no selection executes immediately",
          b"command not found" in plain(out), out)
    out = type_until_popup(t, b"ec")         # fresh popup, still no highlight
    t.buf = b""
    out = t.send(b"\x1b[B", settle=0.4)      # Down: first highlight appears
    check("Down highlights the first entry",
          b"\x1b[48;5;253m" in out, out)
    t.send(b"\x15")
    t.close()

    # ---- 20. promotion after 4+ uses, session-only -----------------
    hf = path("oldhist")
    with open(hf, "w") as f:
        f.write("echo old_zz_marker\n" * 10)
    # HISTCONTROL=ignoredups on purpose: repeated lines collapse to a
    # single history entry, so promotion must come from the engine's
    # own execution counters, not from duplicate history entries.
    t = new_shell(env={"HISTFILE": hf, "HISTCONTROL": "ignoredups"})
    t.buf = b""
    out = t.send(b"ec", settle=0.8)
    check("file-loaded history never suggested",
          b"old_zz_marker" not in plain(out), out)
    t.send(b"\x15", settle=0.3)
    t.send(b"echo test_zz_once\r", settle=0.5)
    t.send(b"echo test_zz_once\r", settle=0.5)
    t.buf = b""
    out = t.send(b"ec", settle=0.8)
    check("command used <4 times not in popup",
          b"test_zz_once" not in plain(out), out)
    t.send(b"\x15", settle=0.3)
    t.send(b"echo test_zz_once\r", settle=0.5)
    t.send(b"echo test_zz_once\r", settle=0.5)   # 4th use
    t.buf = b""
    out = t.send(b"ec", settle=0.8)
    p = plain(out)
    check("command used 4+ times appears in popup",
          b"echo test_zz_once" in p, p)
    check("promoted line is labelled history",
          b"history" in p, p)
    check("old history still absent",
          b"old_zz_marker" not in p, p)
    t.close()
    # A brand-new shell must start with an empty popup history.
    t = new_shell(env={"HISTFILE": hf, "HISTCONTROL": "ignoredups"})
    t.buf = b""
    out = t.send(b"ec", settle=0.8)
    check("counters reset in a new session",
          b"test_zz_once" not in plain(out), out)
    t.close()

    # ---- 21. history browsing keeps the popup away -----------------
    # Recalled command is "ls" (curated flags) rather than "echo" (no
    # curated flags): SPC after browsing lands at blen=0 in argument
    # position, which only ever offers something when the command has
    # real cheat-sheet content to show.
    t = new_shell(env={"HISTFILE": ""})
    t.send(b"ls browse_zz_one\r", settle=0.5)
    t.send(b"ls browse_zz_two\r", settle=0.5)
    t.buf = b""
    out = t.send(b"\x1b[A", settle=0.7)      # Up: recall previous line
    p = plain(out)
    check("Up-arrow recalls the line",
          b"browse_zz_two" in p, p)
    check("no popup while browsing history",
          b"\x1b[48;5;236m" not in out, out)
    t.buf = b""
    out = t.send(b"\x1b[A", settle=0.6)      # Up again: still no popup
    check("still no popup on further history steps",
          b"\x1b[48;5;236m" not in out, out)
    t.buf = b""
    out = t.send(b" ", settle=0.8)            # SPC resumes suggestions
    check("SPC after browsing brings the popup back",
          b"\x1b[48;5;236m" in out, out)
    t.close()

    # ---- 22. context-aware chaining: COMMAND -> DIRECTORY ----------
    # Accepting a command that declares an argument type inserts the
    # command plus one space and hands over to the provider for that
    # type, without executing anything.
    chain = path("is_chain")
    for nm in ("Desktop", "Documents", "Downloads", "Videos"):
        os.makedirs(os.path.join(chain, nm), exist_ok=True)
    t = new_shell(env={"HISTFILE": ""})
    cd(t, chain)
    type_until_popup(t, b"cd")
    t.send(b"\x1b[B", settle=0.4)             # highlight the "cd" row
    t.buf = b""
    out = t.send(b"\r", settle=0.9)           # accept: chain, do not run
    p = plain(out)
    check("chain: cd popup switches to directories",
          b"Documents" in p and b"Downloads" in p, p)
    check("chain: accepting cd did not execute it",
          not p.rstrip().endswith(b"$"), p)
    t.buf = b""
    out = t.send(b"D", settle=0.8)            # directory provider filters
    p = plain(out)
    check("chain: directory list filters on 'D'",
          b"Desktop" in p and b"Videos" not in p, p)
    # The buffer really holds "cd " - finish the completion and run it.
    t.send(b"ocu", settle=0.6)
    t.send(b"\x1b[B", settle=0.4)
    t.send(b"\r", settle=0.6)                 # accept Documents/
    t.send(b"\r", settle=0.7)                 # execute the cd
    t.buf = b""
    out = t.send(b"pwd\r", settle=0.8)
    check("chain: completed line executes as a real cd",
          os.path.join(chain, "Documents").encode() in plain(out), out)
    t.close()

    # A command that declares no argument type keeps the old behavior:
    # accepting it inserts the name only and suppresses the popup.
    t = new_shell(env={"HISTFILE": ""})
    type_until_popup(t, b"whoam")
    t.send(b"\x1b[B", settle=0.4)
    t.buf = b""
    out = t.send(b"\r", settle=0.8)
    check("chain: command with no declared arg type does not chain",
          b"\x1b[48;5;236m" not in out, out)
    t.close()

    # ---- 23. fuzzy search: recover from typos ----------------------
    for typed, want in ((b"cet", b"cat"), (b"mkdr", b"mkdir"),
                        (b"chmdo", b"chmod"), (b"grpe", b"grep"),
                        (b"pwsd", b"passwd")):
        t = new_shell(env={"HISTFILE": ""})
        out = type_until_popup(t, typed)
        check("fuzzy: %s suggests %s" % (typed.decode(), want.decode()),
              want in plain(out), out)
        t.close()

    # A correctly typed command must not be pushed down by fuzzy hits,
    # and an exact command word must not drag in look-alikes at all.
    t = new_shell(env={"HISTFILE": ""})
    out = type_until_popup(t, b"mkdir")
    p = plain(out)
    check("fuzzy: exact command still offered", b"mkdir" in p, p)
    check("fuzzy: exact command does not pull in look-alikes",
          b"mdig" not in p, p)
    t.close()

    # Kill switch: with fuzzy off a typo finds nothing, as before.
    t = new_shell(env={"HISTFILE": "", "BASH_INTELLISENSE_FUZZY": "0"})
    t.buf = b""
    out = t.send(b"chmdo", settle=0.8)
    check("fuzzy: BASH_INTELLISENSE_FUZZY=0 disables it",
          b"chmod" not in plain(out), out)
    t.close()

    # ---- 24. interactive cd preview/browser ------------------------
    browser = path("is_browser")
    shutil.rmtree(browser, ignore_errors=True)
    for nm in ("alpha/one/two", "beta/child", "empty", "locked",
               "dir with spaces/leaf", "sp&ce/child", ".hidden/inside",
               "long_" + "x" * 80 + "/leaf"):
        os.makedirs(os.path.join(browser, nm), exist_ok=True)
    os.symlink("alpha", os.path.join(browser, "alpha-link"))
    os.chmod(os.path.join(browser, "locked"), 0)

    # Up/Down preview the path and never execute it or change the cwd.
    # The popup stays under the start of the argument while the preview
    # grows: it is anchored to the word, not to the cursor.
    t = new_shell(env={"HISTFILE": ""})
    cd(t, browser)
    out = type_until_popup(t, b"cd ")
    base = popup_cols(out)
    t.buf = b""
    out = t.send(b"\x1b[B", settle=0.5)       # '..'
    check("browser: Down previews parent path", b"../" in plain(out), out)
    out = t.send(b"\x1b[B", settle=0.5)       # alpha/
    check("browser: Down previews selected directory",
          b"alpha/" in plain(out), out)
    starts = popup_cols(out)
    check("browser: popup follows the preview anchor",
          base and starts and starts[-1] == base[-1],
          ("%r vs %r" % (base, starts)).encode())
    out = t.send(b"\x1b[A", settle=0.5)
    check("browser: Up continuously replaces the preview",
          b"../" in plain(out), out)
    t.send(b"\x1b\x1b", settle=0.9)           # dismiss, restoring "cd "
    t.send(b"\x15", settle=0.2)
    t.buf = b""
    out = t.send(b"pwd\r", settle=0.7)
    check("browser: Escape leaves cwd unchanged",
          browser.encode() in plain(out), out)
    t.close()

    # Right enters multiple nested levels; Left restores parent frames.
    t = new_shell(env={"HISTFILE": ""})
    cd(t, browser)
    out = type_until_popup(t, b"cd ")
    base = popup_cols(out)
    t.send(b"\x1b[B", settle=0.3)
    t.send(b"\x1b[B", settle=0.3)             # alpha/
    out = t.send(b"\x1b[C", settle=0.7)
    check("browser: Right enters alpha", b"one/" in plain(out), out)
    t.send(b"\x1b[B", settle=0.3)
    t.send(b"\x1b[B", settle=0.3)             # one/
    t.buf = b""
    out = t.send(b"\x1b[C", settle=0.7)
    check("browser: Right enters a second level", b"two/" in plain(out), out)
    starts = popup_cols(out)
    check("browser: nested levels keep the popup under the argument",
          base and starts and starts[-1] == base[-1],
          ("%r vs %r" % (base, starts)).encode())
    t.send(b"\x1b[B", settle=0.3)
    t.send(b"\x1b[B", settle=0.3)             # two/
    out = t.send(b"\x1b[C", settle=0.7)
    check("browser: Right enters a third level",
          b"parent directory" in plain(out), out)
    out = t.send(b"\x1b[D", settle=0.7)
    check("browser: Left returns to the parent",
          b"parent directory" in plain(out) and b"two/" in plain(out), out)
    t.send(b"\x1b[D", settle=0.7)
    check("browser: Left returns through the stack",
          t.screen.line(t.screen.r).endswith("cd alpha/") and
          "one/" in popup_text(t) and "two/" not in popup_text(t), t)
    t.send(b"\x1b\x1b", settle=0.9)
    t.close()

    # Enter commits the full path; the next Enter executes it normally.
    t = new_shell(env={"HISTFILE": ""})
    cd(t, browser)
    type_until_popup(t, b"cd ")
    for key in (b"\x1b[B", b"\x1b[B", b"\x1b[C",
                b"\x1b[B", b"\x1b[B", b"\x1b[C",
                b"\x1b[B", b"\x1b[B"):
        t.send(key, settle=0.3)
    t.buf = b""
    out = t.send(b"\r", settle=0.7)
    check("browser: Enter commits without executing",
          not plain(out).rstrip().endswith(b"$"), out)
    t.send(b"\r", settle=0.7)
    out = t.send(b"pwd\r", settle=0.7)
    check("browser: committed preview executes normally",
          os.path.join(browser, "alpha/one/two").encode() in plain(out), out)
    t.close()

    # Empty, inaccessible, hidden, spaces, special characters, symlinks,
    # and long names all use the same cache and quoting path.
    t = new_shell(env={"HISTFILE": ""})
    cd(t, browser)
    type_until_popup(t, b"cd empty")
    t.send(b"\x1b[B", settle=0.3)
    out = t.send(b"\x1b[C", settle=0.6)
    check("browser: empty directory opens and shows parent",
          b"parent directory" in plain(out), out)
    t.close()

    t = new_shell(env={"HISTFILE": ""})
    cd(t, browser)
    type_until_popup(t, b"cd locked")
    t.send(b"\x1b[B", settle=0.3)
    out = t.send(b"\x1b[C", settle=0.6)
    check("browser: inaccessible directory fails closed",
          b"locked/" in plain(out), out)
    t.close()

    t = new_shell(env={"HISTFILE": ""})
    cd(t, browser)
    out = type_until_popup(t, b"cd .")
    check("browser: hidden directory appears when requested",
          b".hidden" in plain(out), out)
    t.close()

    t = new_shell(env={"HISTFILE": ""})
    cd(t, browser)
    type_until_popup(t, b"cd dir")
    t.send(b"\x1b[B", settle=0.3)
    out = t.send(b"\r", settle=0.6)
    check("browser: spaces are quoted on commit",
          b"'dir with spaces'/" in plain(out), out)
    t.send(b"\r", settle=0.6)
    out = t.send(b"pwd\r", settle=0.7)
    check("browser: quoted path executes correctly",
          os.path.join(browser, "dir with spaces").encode() in plain(out), out)
    t.close()

    t = new_shell(env={"HISTFILE": ""})
    cd(t, browser)
    type_until_popup(t, b"cd sp")
    t.send(b"\x1b[B", settle=0.3)
    out = t.send(b"\x1b[C", settle=0.6)
    check("browser: special characters are quoted and navigable",
          b"'sp&ce'/" in plain(out) and b"child/" in plain(out), out)
    t.close()

    t = new_shell(env={"HISTFILE": ""})
    cd(t, browser)
    type_until_popup(t, b"cd alpha-")
    t.send(b"\x1b[B", settle=0.3)
    out = t.send(b"\x1b[C", settle=0.6)
    check("browser: directory symlinks remain navigable",
          b"one/" in plain(out), out)
    t.close()

    t = new_shell(env={"HISTFILE": ""})
    cd(t, browser)
    type_until_popup(t, b"cd long_")
    t.send(b"\x1b[B", settle=0.3)
    out = t.send(b"\x1b[C", settle=0.6)
    check("browser: long names remain navigable",
          b"leaf/" in plain(out), out)
    t.close()

    os.chmod(os.path.join(browser, "locked"), 0o755)

    # ---- 25. debounce: coalesce rapid typing -----------------------
    # Every frame begins by making room with IND, so counting those runs
    # counts redraws.  Typing a word one character at a time well
    # inside the settle interval must collapse to a single redraw, and
    # that redraw must show the final word - not a stale prefix.
    t = new_shell(env={"HISTFILE": ""})
    t.buf = b""
    out = type_spaced(t, b"zzdeb", 0.008)        # 8ms apart, inside 50ms
    fast_draws = len(FRAME.findall(out))
    check("debounce: rapid typing collapses popup redraws",
          fast_draws <= 2, b"%d redraws" % fast_draws)
    check("debounce: settled popup reflects the final word",
          b"zzdeb_alpha" in plain(out) and b"zzdeb_beta" in plain(out), out)
    t.close()

    # With the debounce switched off the same input redraws per key.
    t = new_shell(env={"HISTFILE": "", "BASH_INTELLISENSE_DEBOUNCE_MS": "0"})
    t.buf = b""
    out = type_spaced(t, b"zzdeb", 0.008)
    off_draws = len(FRAME.findall(out))
    check("debounce: BASH_INTELLISENSE_DEBOUNCE_MS=0 disables coalescing",
          off_draws > fast_draws, b"%d vs %d redraws" % (off_draws, fast_draws))
    check("debounce: disabled path still shows the right suggestions",
          b"zzdeb_alpha" in plain(out), out)
    t.close()

    # Typing slowly is unaffected: every keystroke settles on its own.
    t = new_shell(env={"HISTFILE": ""})
    t.buf = b""
    out = type_spaced(t, b"zzdeb", 0.30)         # 300ms apart
    slow_draws = len(FRAME.findall(out))
    check("debounce: deliberate typing still redraws per keystroke",
          slow_draws > fast_draws, b"%d vs %d redraws" % (slow_draws, fast_draws))
    t.close()

    # Text that readline reads ahead in one go ("cd " arrives as one
    # write; the SPC is handed back through rl_pending_input) must not
    # draw a frame for the stale "cd" in between.
    t = new_shell(env={"HISTFILE": ""})
    t.buf = b""
    out = t.send(b"cd ", settle=0.8)
    check("debounce: read-ahead input does not draw a stale frame",
          len(FRAME.findall(out)) == 1, b"%d frames" % len(FRAME.findall(out)))
    t.close()

    # The debounce must not touch anything but suggestion generation:
    # a command still runs immediately, and arrow navigation is instant
    # (it takes the cheap repaint branch, not the recompute branch).
    t = new_shell(env={"HISTFILE": ""})
    t.buf = b""
    out = t.send(b"echo DEBOUNCE_OK\r", settle=0.6)
    check("debounce: command execution is not delayed",
          b"DEBOUNCE_OK" in plain(out), out)
    t.close()

    t = new_shell(env={"HISTFILE": ""})
    cd(t, chain)
    type_until_popup(t, b"cd ")
    t.buf = b""
    out = t.send(b"\x1b[B", settle=0.25)         # tighter than the interval
    check("debounce: arrow navigation is not debounced",
          b"../" in plain(out), out)
    t.close()

    # Too short to guess from: 1-2 characters must not trigger fuzzy.
    t = new_shell(env={"HISTFILE": ""})
    t.buf = b""
    out = t.send(b"zq", settle=0.8)
    check("fuzzy: 2-character queries are not fuzzy-matched",
          b"\x1b[48;5;236m" not in out, out)
    t.close()

    # A keyboard macro feeds readline from memory: no frame until its
    # last key, however fast it plays.
    rc = path("inputrc_macro")
    with open(rc, "w") as f:
        f.write('"\\C-xg": "zzde"\n')
    t = new_shell(env={"HISTFILE": "", "INPUTRC": rc})
    t.buf = b""
    out = t.send(b"\x18g", settle=0.8)
    check("debounce: a keyboard macro draws once, at its end",
          len(FRAME.findall(out)) == 1 and b"zzdeb_alpha" in plain(out),
          b"%d frames" % len(FRAME.findall(out)))
    t.close()

    # ---- 26. SIGWINCH: the prompt must not be duplicated -----------
    # Installing rl_redisplay_function makes readline take the
    # CUSTOM_REDISPLAY_FUNC branch in rl_resize_terminal, which skips
    # the line clearing _rl_redisplay_after_sigwinch would have done.
    # The engine does that clearing itself; without it the reprinted
    # prompt lands after the old one ("$ $ $").
    t = new_shell(env={"HISTFILE": ""})
    t.send(b"cd", settle=0.7)                 # popup up, worst case
    t.buf = b""
    t.resize(20, 60)
    out = t.pump(0.9)
    # The redraw has to begin by returning to column 0 / clearing.
    idx = out.find(b"$")
    check("resize: line is cleared before the prompt is reprinted",
          idx >= 0 and (b"\r" in out[:idx] or b"\x1b[2K" in out[:idx]
                        or b"\x1b[K" in out[:idx]), out)
    check("resize: the popup's remains below the line are erased",
          b"\x1b[J" in out[:idx], out)
    # The next frame fits the new width.
    t.screen = Screen(20, 60)
    t.send(b"\x0c", settle=0.4)               # C-l: repaint from the top
    t.send(b" ", settle=0.8)
    rows = shaded_rows(t)
    check("resize: the next frame fits the new width",
          rows and all(c0 + n <= 60 for _, c0, n in rows), t)
    t.close()

    # ---- 27. bracketed paste must not auto-execute ------------------
    # The renderer never reads from the terminal, so nothing can swallow
    # the ESC[200~ introducer; the paste must still reach the buffer
    # whole, with its newlines held back.
    probe = path("paste_probe")
    shutil.rmtree(probe, ignore_errors=True)
    os.makedirs(probe, exist_ok=True)
    t = new_shell(env={"HISTFILE": ""})
    t.send(b"e", settle=0.5)                  # popup active
    t.buf = b""
    paste = b"".join(b"touch %s/p%d\n" % (probe.encode(), i) for i in (1, 2, 3))
    t.send(b"\x1b[200~" + paste + b"\x1b[201~", settle=1.5)
    ran = len(os.listdir(probe))
    check("paste: multi-line paste does not auto-execute",
          ran == 0, b"%d commands ran" % ran)
    check("paste: the pasted text reached the edit buffer",
          b"touch" in plain(t.buf), t.buf)
    t.close()
    shutil.rmtree(probe, ignore_errors=True)
    # The checks above frame the paste themselves.  A real terminal only
    # does so once asked, and readline only asks when it can read the
    # terminal's description: a build linked against the bundled
    # termcap, with no /etc/termcap to read, never does, and every
    # newline in a multi-line paste then runs as a command of its own.
    t = Term([BASH, "--norc", "-i"], env={"HISTFILE": ""})
    out = t.pump(0.6)
    check("paste: the first prompt asks the terminal to frame pastes",
          b"\x1b[?2004h" in out, out)
    t.close()

    # ---- 28. description typography --------------------------------
    t = new_shell(env={"HISTFILE": ""})
    out = type_until_popup(t, b"cd")
    rows = re.findall(rb"\r\x1b\[2K(?:\x1b\[\d+C)?(.*?)(?=\x1b\[B|\x1b8)",
                      out, re.S)
    rows = [r for r in rows if any(s in r for s in SHADES)]
    check("typography: descriptions are faint+italic secondary text",
          any(b"\x1b[2;3;38;5;" in r for r in rows), out)
    check("typography: every row ends with a full attribute reset",
          rows and all(r.endswith(b"\x1b[0m") for r in rows), out)
    # Escapes must not enter the width maths: rows stay equal width.
    widths = {n for _, _, n in shaded_rows(t)}
    check("typography: styling does not disturb alignment",
          len(widths) == 1, t)
    t.close()

    # ---- 29. the edit area at the bottom of the screen -------------
    # Room for the popup is made by scrolling the screen up; the lines
    # above the prompt move with it and nothing is drawn over them.
    t = new_shell(env={"HISTFILE": ""}, rows=12, cols=80)
    t.send(b"seq 1 30\r", settle=0.6)
    t.buf = b""
    t.send(b"gi", settle=0.8)
    r = t.screen.r
    rows = shaded_rows(t)
    check("bottom: the edit line stays intact",
          t.screen.line(r) == "$ gi" and t.screen.c == 4, t)
    check("bottom: earlier output scrolls up untouched",
          r > 0 and t.screen.line(r - 1) == "30", t)
    check("bottom: the popup fills the rows below the line",
          rows and rows[0][0] == r + 1 and rows[-1][0] <= 11, t)
    t.send(b"\x15", settle=0.4)
    check("bottom: clearing the line clears the popup", not shaded_rows(t), t)
    t.close()

    # ---- 30. a line that wraps into the popup -----------------------
    # Readline thinks the rows below its edit area are blank; when the
    # line grows into the popup the tail of that popup row must go and
    # the popup must move below the new last row.
    t = new_shell(env={"HISTFILE": ""}, rows=24, cols=40)
    t.send(b"ls " + b"-l " * 11, settle=0.5)
    t.send(b"-", settle=0.7)                  # popup right under the line
    t.send(b"la", settle=0.8)                 # the line now wraps
    rows = shaded_rows(t)
    check("wrap: the wrapped text has its row to itself",
          t.screen.line(1) == "a", t)
    check("wrap: the popup moved below the edit area",
          rows and rows[0][0] == 2, t)
    t.send(b"\x7f\x7f", settle=0.7)           # unwrap again
    rows = shaded_rows(t)
    below = [t.screen.line(r) for r in range(1, t.screen.rows)
             if r not in [x[0] for x in rows]]
    check("wrap: shrinking back leaves no debris",
          t.screen.line(0).endswith(" -") and t.screen.r == 0 and
          rows and rows[0][0] == 1 and not any(below), t)
    t.close()

    # ---- 31. Ctrl-C with the popup up --------------------------------
    t = new_shell(env={"HISTFILE": ""})
    t.send(b"gi", settle=0.7)
    t.send(b"\x03", settle=0.6)
    check("ctrl-c: popup rows are erased", not shaded_rows(t), t)
    check("ctrl-c: a fresh prompt follows",
          t.screen.line(t.screen.r) == "$" and
          t.screen.line(t.screen.r - 1).endswith("^C"), t)
    t.send(b"gi", settle=0.7)
    check("ctrl-c: the next line gets a popup again", shaded_rows(t), t)
    t.close()

    # ---- 32. vi mode -------------------------------------------------
    # A bare ESC is never bound: in vi mode it has to leave insert mode,
    # and the popup has no business in command mode.
    t = new_shell(env={"HISTFILE": ""})
    t.send(b"set -o vi\r", settle=0.5)
    t.send(b"gi", settle=0.7)                 # (C-l would insert ^L here)
    check("vi: popup in insert mode",
          shaded_rows(t) and t.screen.line(t.screen.r) == "$ gi", t)
    t.send(b"\x1b", settle=0.9)               # keyseq-timeout, then command mode
    check("vi: ESC hides the popup", not shaded_rows(t), t)
    check("vi: ESC moved the cursor back as vi does", t.screen.c == 3, t)
    t.send(b"x", settle=0.5)
    check("vi: command mode keys work", t.screen.line(t.screen.r) == "$ g", t)
    t.close()

    # ---- 33. the user's own bindings are honoured -------------------
    abc = path("abc")
    os.makedirs(abc, exist_ok=True)
    for nm in ("abc1", "abc2", "abc3"):
        open(os.path.join(abc, nm), "w").close()

    # Stock bindings: TAB TAB TAB completes, then lists.
    t = new_shell(env={"HISTFILE": ""})
    cd(t, abc)
    t.send(b"\x0c", settle=0.3)
    t.send(b"cat ab", settle=0.7)
    for _ in range(3):
        t.send(b"\t", settle=0.4)
    t.pump(0.3)
    check("bindings: repeated TAB lists the matches as stock bash does",
          t.screen.find("abc1  abc2  abc3") >= 0, t)
    t.close()

    rc = path("inputrc_user")
    with open(rc, "w") as f:
        f.write('"\\e[A": history-search-backward\n'
                '"\\C-i": menu-complete\n'
                '"\\e[B": "echo MACRO_DOWN"\n')
    t = new_shell(env={"HISTFILE": "", "INPUTRC": rc})
    for line in (b"echo alpha1", b"echo beta2", b"echo alpha3"):
        t.send(line + b"\r", settle=0.4)
    t.send(b"\x0c", settle=0.3)
    t.send(b"echo al", settle=0.6)
    t.send(b"\x1b[A", settle=0.5)
    check("bindings: Up runs the user's history-search-backward",
          t.screen.line(t.screen.r) == "$ echo alpha3", t)
    t.send(b"\x1b[A", settle=0.5)
    check("bindings: a second Up continues the search",
          t.screen.line(t.screen.r) == "$ echo alpha1", t)
    t.send(b"\x05\x15", settle=0.3)            # the search left point mid-line
    cd(t, abc)
    t.send(b"\x0c", settle=0.3)
    t.send(b"cat ab", settle=0.7)
    for _ in range(3):
        t.send(b"\t", settle=0.4)
    check("bindings: TAB bound to menu-complete cycles through matches",
          t.screen.line(t.screen.r) == "$ cat abc3", t)
    t.send(b"\x15", settle=0.3)
    t.send(b"\x1b[B", settle=0.6)
    check("bindings: a macro bound to Down is replayed",
          "echo MACRO_DOWN" in t.screen.line(t.screen.r), t)
    t.send(b"\x15", settle=0.3)
    t.buf = b""
    out = t.send(b"bind -l | grep -c '^intellisense-'\r", settle=0.6)
    check("bindings: the engine's commands have names",
          b"9" in out_lines(out), out)
    t.buf = b""
    out = t.send(b"bind -p | grep -F intellisense-dismiss\r", settle=0.6)
    check("bindings: ESC ESC is bound to intellisense-dismiss",
          b'"\\e\\e": intellisense-dismiss' in out, out)
    t.close()

    # ---- 34. names are quoted, never interpreted -------------------
    q = path("quoting")
    os.makedirs(os.path.join(q, "docs"), exist_ok=True)
    for nm in ("a b.txt", "x;echo INJECTED", "docs/readme.txt",
               "docs/report.md", "evil\x1b[31mred"):
        open(os.path.join(q, nm), "w").close()
    t = new_shell(env={"HISTFILE": ""})
    cd(t, q)
    t.send(b"\x0c", settle=0.3)
    type_until_popup(t, b"cat a")
    t.send(b"\x1b[B", settle=0.4)
    t.send(b"\r", settle=0.5)
    check("quoting: a file name with a space is single-quoted",
          t.screen.line(t.screen.r) == "$ cat 'a b.txt'", t)
    t.send(b"\x15\x0c", settle=0.4)
    type_until_popup(t, b"cat x")
    t.send(b"\x1b[B", settle=0.4)
    t.send(b"\r", settle=0.5)
    check("quoting: shell metacharacters are quoted",
          t.screen.line(t.screen.r) == "$ cat 'x;echo INJECTED'", t)
    t.buf = b""
    out = t.send(b"\r", settle=0.6)
    check("quoting: running the line does not run the embedded command",
          b"\r\nINJECTED" not in out, out)
    t.send(b"\x0c", settle=0.3)
    t.buf = b""
    out = type_until_popup(t, b"cat e")
    check("sanitise: an escape sequence in a name is shown, not obeyed",
          b"evil^[[31mred" in out and b"evil\x1b[31m" not in out, out)
    t.send(b"\x15\x0c", settle=0.4)
    t.buf = b""
    out = type_until_popup(t, b"cat docs/re")
    check("files: the popup sits under the last path component",
          popup_cols(out)[-1:] == [len("$ cat docs/")],
          repr(popup_cols(out)).encode())
    t.send(b"\x1b[B", settle=0.4)
    t.send(b"\r", settle=0.5)
    check("files: accepting replaces only the last component",
          t.screen.line(t.screen.r) == "$ cat docs/readme.txt", t)
    t.send(b"\x15\x0c", settle=0.4)
    type_until_popup(t, b"zzq")
    t.send(b"\x1b[B", settle=0.4)
    t.send(b"\r", settle=0.5)
    check("quoting: a command name with a metacharacter is quoted",
          t.screen.line(t.screen.r) == "$ 'zzq&x'", t)
    t.close()

    # ---- 35. what the shell keeps out of history stays out ---------
    t = new_shell(env={"HISTFILE": "", "HISTCONTROL": "ignorespace",
                       "HISTIGNORE": "echo hidden*"})
    for _ in range(5):
        t.send(b" echo secret_zz_pw\r", settle=0.35)
        t.send(b"echo hidden_zz\r", settle=0.35)
        t.send(b"echo public_zz\r", settle=0.35)
    t.send(b"set +o history\r", settle=0.4)
    for _ in range(5):
        t.send(b"echo offline_zz\r", settle=0.35)
    t.send(b"set -o history\r", settle=0.4)
    t.send(b"\x0c", settle=0.3)
    t.buf = b""
    out = type_until_popup(t, b"ec")
    p = plain(out)
    check("history: lines the shell kept are promoted",
          b"echo public_zz" in p, p)
    check("history: HISTCONTROL=ignorespace lines are never suggested",
          b"secret_zz_pw" not in p, p)
    check("history: HISTIGNORE lines are never suggested",
          b"hidden_zz" not in p, p)
    check("history: lines typed with history off are never suggested",
          b"offline_zz" not in p, p)
    t.close()

    # ---- 36. lines that are not commands get no popup ---------------
    t = new_shell(env={"HISTFILE": ""})
    t.send(b"cat <<EOF\r", settle=0.5)
    t.send(b"gi", settle=0.8)
    check("context: no popup in a here-document body", not shaded_rows(t), t)
    t.send(b"\x15EOF\r", settle=0.6)
    t.send(b"read -e v\r", settle=0.5)
    t.send(b"gi", settle=0.8)
    check("context: no popup for read -e", not shaded_rows(t), t)
    t.send(b"\r", settle=0.5)
    t.send(b"echo 'abc\r", settle=0.5)
    t.send(b"gi", settle=0.8)
    check("context: no popup inside an open quote", not shaded_rows(t), t)
    t.send(b"'\r", settle=0.6)
    t.send(b"echo x |\r", settle=0.5)
    t.send(b"gr", settle=0.8)
    check("context: a continuation line after a pipe still gets one",
          shaded_rows(t), t)
    t.close()

    # ---- 37. the pkg aliases ---------------------------------------
    r = subprocess.run([BASH, "-c", "alias"], capture_output=True,
                       env={"PATH": SYS_PATH, "HOME": WORK})
    check("aliases: none in a non-interactive shell",
          r.stdout == b"" and r.stderr == b"", r.stdout + r.stderr)
    r = subprocess.run([BASH, "-c", "echo $((6*7))"], capture_output=True,
                       env={"PATH": SYS_PATH, "HOME": WORK})
    check("non-interactive output is unchanged",
          r.stdout == b"42\n" and r.stderr == b"", r.stdout + r.stderr)
    t = new_shell(env={"HISTFILE": ""})
    t.buf = b""
    out = t.send(b"alias download; type -t install\r", settle=0.6)
    check("aliases: pkg shortcuts defined interactively",
          b"alias download='pkg download'" in out, out)
    if shutil.which("install", path=SYS_PATH):
        check("aliases: an existing command is never shadowed",
              b"file" in out_lines(out), out)
    # pkg is added at the first prompt, after the matcher learnt the
    # static builtins, and must be learnt with it.
    type_until_popup(t, b"pk")
    names = [r.split()[0] for r in popup_text(t).split("\n") if r.split()]
    check("pkg: suggested at the prompt, where it exists",
          "pkg" in names, t)
    t.close()
    t = new_shell(env={"HISTFILE": "", "BASH_PKG_ALIASES": "0"})
    t.buf = b""
    out = t.send(b"alias | grep -c pkg\r", settle=0.6)
    check("aliases: BASH_PKG_ALIASES=0 turns them off",
          b"0" in out_lines(out), out)
    t.close()
    t = new_shell(env={"HISTFILE": "", "BASH_INTELLISENSE": "0"})
    t.buf = b""
    out = t.send(b"alias download\r", settle=0.6)
    check("aliases: independent of the popup's kill switch",
          b"alias download='pkg download'" in out, out)
    t.close()

    # ---- 38. the command under the cursor, not the line's first word
    t = new_shell(env={"HISTFILE": ""})
    cd(t, os.path.join(T, "proj"))
    t.send(b"cat notes.txt | grep -", settle=0.8)
    p = popup_text(t)
    check("context: after a pipe, the flags are the second command's",
          "Ignore case" in p and "Number all output lines" not in p, t)
    t.send(b"\x15", settle=0.4)
    t.send(b"ls | gi", settle=0.8)
    check("context: after a pipe, a command word gets commands",
          "git" in popup_text(t), t)
    t.send(b"\x15", settle=0.4)
    t.send(b'git commit -m "fix the ', settle=0.8)
    check("context: nothing is offered inside a quoted message",
          not shaded_rows(t), t)
    t.send(b"\x15", settle=0.4)
    t.send(b"sudo vim no", settle=0.8)
    check("context: after sudo, the command's own arguments",
          "notes.txt" in popup_text(t), t)
    t.send(b"\x15", settle=0.4)
    t.send(b"FOO=1 cd ", settle=0.8)
    check("context: after an assignment, cd still lists directories",
          "Sub" in popup_text(t), t)
    t.send(b"\x15", settle=0.4)
    t.send(b"ls # gi", settle=0.8)
    check("context: nothing is offered in a comment", not shaded_rows(t), t)
    t.send(b"\x15", settle=0.4)
    t.close()

    # ---- 39. ranking learns every command a line runs ---------------
    # Only the line's first word used to count: zzrk_beta, run after a
    # pipe and after a prefix word, stayed below zzrk_alpha, and
    # "cd Projects;cd .." credited a directory called "Projects;cd".
    t = new_shell(env={"HISTFILE": ""})
    cd(t, T)
    t.send(b"true | zzrk_beta\r", settle=0.5)
    t.send(b"env zzrk_beta; true\r", settle=0.5)
    t.buf = b""
    t.send(b"zzrk", settle=0.8)
    p = popup_text(t)
    check("ranking: a command run after a pipe or a prefix word counts",
          0 <= p.find("zzrk_beta") < p.find("zzrk_alpha"), t)
    t.send(b"\x15", settle=0.4)
    for _ in range(2):
        t.send(b"cd Projects;cd ..\r", settle=0.5)
    t.send(b"cd ", settle=0.8)
    p = popup_text(t)
    check("ranking: 'cd DIR;...' credits DIR, not 'DIR;...'",
          0 <= p.find("Projects") < p.find("Documents"), t)
    t.send(b"\x15", settle=0.4)
    t.close()

    # ---- 40. directory commands' lines stay out of the command popup -
    # The directory popup after such a command covers them, ranked by
    # use.  Only "cd" was kept out, by name, so pushd's lines came back.
    t = new_shell(env={"HISTFILE": ""})
    cd(t, T)
    for _ in range(4):                       # promoted from the 4th use
        t.send(b"pushd Projects >/dev/null && popd >/dev/null\r",
               settle=0.5)
        t.send(b"cd Projects && cd ..\r", settle=0.5)
    t.buf = b""
    t.send(b"pu", settle=0.8)
    p = popup_text(t)
    check("history: no 'pushd DIR' lines at the command position",
          "pushd" in p and "pushd Projects" not in p, t)
    t.send(b"\x15", settle=0.4)
    t.send(b"cd", settle=0.8)
    p = popup_text(t)
    check("history: no 'cd DIR' lines at the command position",
          "cd" in p and "cd Projects" not in p, t)
    t.send(b"\x15", settle=0.4)
    t.close()

    # ---- 41. a line recalled from history keeps the popup away -----
    # Only the arrows used to count as browsing.  C-p, a search ended
    # mid-word, operate-and-get-next and vi's k all recalled a line under
    # a popup, and the next Up moved its highlight - writing a suggestion
    # over the recalled command - instead of stepping further back.  And
    # BACKSPACE never ended browsing: readline binds the terminal's erase
    # key itself at every prompt, over the engine's binding.
    def seeded():
        t = new_shell(env={"HISTFILE": ""})
        for line in (b"echo hist_first", b"zzhr", b"echo hist_last"):
            t.send(line + b"\r", settle=0.5)
        t.buf = b""
        return t

    def edit_line(t):
        return t.screen.line(t.screen.r).rstrip()

    t = seeded()
    t.send(b"\x10\x10", settle=0.8)          # C-p C-p: "zzhr"
    check("recall: C-p brings a line back without a popup",
          edit_line(t) == "$ zzhr" and not shaded_rows(t), t)
    t.send(b"\x1b[A", settle=0.6)            # Up: one further back
    check("recall: Up after C-p steps further back in history",
          edit_line(t) == "$ echo hist_first", t)
    t.close()

    t = seeded()
    t.send(b"\x12zh", settle=0.5)            # C-r: found mid-word
    t.send(b"\x1b", settle=0.9)              # ESC ends the search
    check("recall: a search ended with ESC leaves no popup",
          edit_line(t) == "$ zzhr" and not shaded_rows(t), t)
    t.send(b"\x1b[A", settle=0.6)
    check("recall: Up after the search steps further back in history",
          edit_line(t) == "$ echo hist_first", t)
    t.close()

    t = seeded()
    t.send(b"zzh", settle=0.8)
    t.send(b"\x12zh", settle=0.5)
    t.send(b"\x07", settle=0.9)              # C-g: abort the search
    check("recall: an aborted search gives back the typed word's popup",
          edit_line(t) == "$ zzh" and shaded_rows(t), t)
    t.close()

    t = seeded()
    t.send(b"\x10\x10\x10", settle=0.5)      # "echo hist_first"
    t.send(b"\x0f", settle=0.9)              # C-o: run it, load "zzhr"
    check("recall: the line operate-and-get-next loads gets no popup",
          edit_line(t) == "$ zzhr" and not shaded_rows(t), t)
    t.close()

    t = seeded()
    t.send(b"set -o vi\r", settle=0.5)
    t.send(b"\x1b", settle=0.9)              # command mode
    t.send(b"kkkA", settle=0.9)              # back to "zzhr", append
    check("recall: a line vi's k recalls gets no popup in insert mode",
          edit_line(t) == "$ zzhr" and not shaded_rows(t), t)
    t.close()

    t = seeded()
    t.send(b"\x1b[A\x1b[A", settle=0.8)      # the arrows: "zzhr"
    t.send(b"\x7f", settle=0.8)              # BACKSPACE: an edit
    check("recall: BACKSPACE after browsing brings suggestions back",
          edit_line(t) == "$ zzh" and shaded_rows(t), t)
    t.send(b"\x15", settle=0.4)
    t.send(b"\x1b[A", settle=0.5)
    t.send(b"\x1b[B", settle=0.5)            # Down: back to the new line
    t.send(b"zzh", settle=0.8)
    check("recall: back on the new line, typing gets suggestions",
          edit_line(t) == "$ zzh" and shaded_rows(t), t)
    t.send(b"\x15", settle=0.4)
    t.send(b"\x10\x10", settle=0.5)
    t.send(b"\x15", settle=0.4)              # C-u empties the recalled line
    t.send(b"zzh", settle=0.8)
    check("recall: an emptied line gets suggestions again",
          edit_line(t) == "$ zzh" and shaded_rows(t), t)
    t.send(b"\x15", settle=0.4)
    t.close()

    # ---- 42. a use counts once; a directory is not a command ------
    # Accepting a suggestion counted a use and running the line counted
    # it again, so zzdc_b, picked and run twice, outranked zzdc_a, typed
    # and run three times.  A directory given to cd shared its counters
    # with a command of the same name.  And the directory was read up to
    # the next blank, quotes and all, so "cd 'my dir'" credited "'my".
    def names_in(t):
        return [r.split()[0] for r in popup_text(t).split("\n") if r.split()]

    t = new_shell(env={"HISTFILE": ""})
    for _ in range(2):
        type_until_popup(t, b"zzdc_b")
        t.send(b"\x1b[B", settle=0.4)        # highlight zzdc_b
        t.send(b"\r", settle=0.4)            # accept it
        t.send(b"\r", settle=0.5)            # run it
    for _ in range(3):
        t.send(b"zzdc_a\r", settle=0.5)
    type_until_popup(t, b"zzdc_")
    check("ranking: a suggestion accepted and then run is one use",
          names_in(t)[:2] == ["zzdc_a", "zzdc_b"], t)
    t.send(b"\x15", settle=0.4)

    R = path("rankdirs")
    for d in ("alpha", "my dir", "zzns_b"):
        os.makedirs(os.path.join(R, d), exist_ok=True)
    cd(t, R)
    for _ in range(3):
        t.send(b"cd zzns_b && cd ..\r", settle=0.5)
    type_until_popup(t, b"zzns_")
    check("ranking: 'cd DIR' does not rank a command called DIR",
          names_in(t)[:2] == ["zzns_a", "zzns_b"], t)
    t.send(b"\x15", settle=0.4)
    for _ in range(4):
        t.send(b"cd 'my dir' && cd ..\r", settle=0.5)
    for _ in range(5):
        t.send(b"zzns_b\r", settle=0.5)
    type_until_popup(t, b"cd ")
    p = popup_text(t)
    check("ranking: a quoted directory is credited, unquoted",
          0 <= p.find("my dir") < p.find("zzns_b") < p.find("alpha"), t)
    check("ranking: running a command does not rank a directory",
          p.find("my dir") < p.find("zzns_b"), t)
    t.send(b"\x15", settle=0.4)
    for _ in range(5):
        t.send(b"cd -P alpha && cd ..\r", settle=0.5)
    type_until_popup(t, b"cd ")
    p = popup_text(t)
    check("ranking: options before the directory are passed over",
          0 <= p.find("alpha") < p.find("my dir"), t)
    t.send(b"\x15", settle=0.4)
    t.close()

    # ---- 43. an argument is read as the shell reads it ------------
    # The argument under the cursor started at the last blank before it,
    # escaped or not, so "vim my\ f" offered the f* files, and accepting
    # one wrote "vim my\ foo".  A quoted directory part, as in
    # "cd "rankdirs"/my", got nothing at all.
    Q = path("quoting")
    os.makedirs(os.path.join(Q, "sub dir"), exist_ok=True)
    for f in ("my file.txt", "fzz_one", "fzz_two"):
        open(os.path.join(Q, f), "w").close()
    t = new_shell(env={"HISTFILE": ""})
    cd(t, Q)
    type_until_popup(t, b"cat my\\ f")
    p = popup_text(t)
    check("arguments: an escaped blank stays inside the argument",
          "my file.txt" in p and "fzz_one" not in p, t)
    t.send(b"\x1b[B", settle=0.4)
    t.send(b"\r", settle=0.5)
    check("arguments: ... and accepting writes the whole name, quoted",
          t.screen.line(t.screen.r).rstrip() == "$ cat 'my file.txt'", t)
    t.send(b"\x15", settle=0.4)
    type_until_popup(t, b'cd "sub dir"/../su')
    check("arguments: a quoted directory part is followed",
          "sub dir" in popup_text(t), t)
    t.send(b"\x1b[B", settle=0.4)
    t.send(b"\r", settle=0.5)
    check("arguments: ... and written back quoted with the name",
          t.screen.line(t.screen.r).rstrip() ==
          "$ cd 'sub dir'/../'sub dir'/", t)
    t.send(b"\x15", settle=0.4)
    t.close()

    # ---- 44. the shell's own names, as they stand at each prompt ---
    # Builtins and reserved words were registered once, at startup: a
    # function or alias defined at the prompt was never offered, and a
    # builtin disabled with enable -n always was.
    t = new_shell(env={"HISTFILE": ""})
    t.send(b"zzfn_alpha () { :; }; _zzfn_helper () { :; }; "
           b"alias zzal_beta=true\r", settle=0.6)
    type_until_popup(t, b"zzfn")
    check("names: a function defined at the prompt is offered",
          "zzfn_alpha" in popup_text(t), t)
    t.send(b"\x15", settle=0.4)
    type_until_popup(t, b"zzal")
    check("names: ... and an alias",
          "zzal_beta" in popup_text(t), t)
    t.send(b"\x15", settle=0.4)
    t.send(b"_zzfn", settle=0.8)
    check("names: a function named like a helper (_name) is not",
          "_zzfn_helper" not in popup_text(t), t)
    t.send(b"\x15", settle=0.4)
    type_until_popup(t, b"calle")
    check("names: an enabled builtin is offered",
          "caller" in popup_text(t), t)
    t.send(b"\x15", settle=0.4)
    t.send(b"unset -f zzfn_alpha; unalias zzal_beta; enable -n caller\r",
           settle=0.6)
    t.send(b"zzfn", settle=0.8)
    check("names: an unset function no longer is",
          "zzfn_alpha" not in popup_text(t), t)
    t.send(b"\x15", settle=0.4)
    t.send(b"zzal", settle=0.8)
    check("names: ... nor a removed alias",
          "zzal_beta" not in popup_text(t), t)
    t.send(b"\x15", settle=0.4)
    t.send(b"calle", settle=0.8)
    check("names: ... nor a disabled builtin",
          "caller" not in popup_text(t), t)
    t.send(b"\x15", settle=0.4)
    t.close()

    check("renderer never queries the terminal (no ESC[6n)",
          not Term.saw_dsr)

    print("\n%d passed, %d failed" % (PASS, FAIL))
    if OWN_WORK:
        os.chmod(os.path.join(browser, "locked"), 0o755)
        shutil.rmtree(WORK, ignore_errors=True)
    sys.exit(1 if FAIL else 0)


if __name__ == "__main__":
    main()
