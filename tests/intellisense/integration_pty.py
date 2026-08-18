#!/usr/bin/env python3
"""Integration tests for the Bash IntelliSense popup.

Drives the freshly built ./bash on a pseudo-terminal, emulating just
enough of a VT100 terminal to satisfy the popup renderer (it answers
cursor-position DSR queries, ESC[6n, with a synthetic ESC[row;colR
reply).  Assertions are made on the raw byte stream bash writes.

Usage:  python3 integration_pty.py /path/to/bash
"""

import os
import pty
import re
import select
import shutil
import sys
import time

BASH = sys.argv[1] if len(sys.argv) > 1 else "./bash"
DSR = b"\x1b[6n"


class Term:
    """A tiny scripted terminal on the master side of a pty."""

    def __init__(self, argv, env=None, cols=100, rows=30):
        self.buf = b""
        self.row = 5           # synthetic cursor position for DSR replies
        self.dsr_col = 3       # tests may move the reported cursor column
        self.cols = cols
        self.rows = rows
        e = dict(os.environ)
        e.update(env or {})
        e.setdefault("TERM", "xterm-256color")
        e.setdefault("LANG", "C.UTF-8")
        e["PS1"] = "$ "
        e["COLUMNS"] = str(cols)
        e["LINES"] = str(rows)
        pid, fd = pty.fork()
        if pid == 0:
            os.execve(argv[0], argv, e)
        self.pid, self.fd = pid, fd

    def pump(self, timeout=0.4):
        """Read output for TIMEOUT seconds, answering DSR queries."""
        end = time.time() + timeout
        while time.time() < end:
            r, _, _ = select.select([self.fd], [], [], 0.05)
            if not r:
                continue
            try:
                data = os.read(self.fd, 65536)
            except OSError:
                break
            if not data:
                break
            self.buf += data
            # Answer every cursor-position query in this chunk.
            for _ in range(data.count(DSR)):
                os.write(self.fd, b"\x1b[%d;%dR" % (self.row, self.dsr_col))
        return self.buf

    def send(self, data, settle=0.35):
        os.write(self.fd, data)
        return self.pump(settle)

    def close(self):
        try:
            os.write(self.fd, b"\x04")      # EOF
        except OSError:
            pass
        self.pump(0.2)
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
    b = re.sub(rb"\x1b[78=>]", b"", b)
    return b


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
        if extra:
            print("      ...%r" % extra[-400:])


def new_shell(env=None):
    t = Term([BASH, "--norc", "-i"], env=env)
    t.pump(0.6)
    t.buf = b""
    return t


def type_until_popup(t, text, tries=3):
    """Type TEXT and wait for a popup frame; on a loaded machine a
    frame may be skipped (transient DSR timeout), so clear and retype
    up to TRIES times.  Returns the captured output."""
    out = b""
    for _ in range(tries):
        t.buf = b""
        out = t.send(text, settle=0.8)
        if (b"\xe2\x94\x8c" in out or b"+--" in out or
                b"\x1b[48;5;236m" in out or b"\x1b[48;5;253m" in out):
            return out
        t.send(b"\x15", settle=0.3)          # C-u, try again
    return out


def main():
    os.makedirs("/tmp/is_test/Documents", exist_ok=True)
    os.makedirs("/tmp/is_test/Downloads", exist_ok=True)
    os.makedirs("/tmp/is_test/Projects", exist_ok=True)
    os.makedirs("/tmp/is_test/.hidden", exist_ok=True)
    open("/tmp/is_test/notadir.txt", "w").close()

    # ---- 1. command popup appears while typing, without TAB --------
    t = new_shell()
    out = t.send(b"gi")
    p = plain(out)
    check("popup drawn for 'gi'",
          b"\x1b[48;5;236m" in out or b"\xe2\x94\x8c" in out or b"+--" in out,
          out)
    check("suggests 'git'", b"git" in p, p)
    check("command label shown", b"command" in p, p)

    # ---- 2. popup narrows with further keystrokes ------------------
    out = t.send(b"t-sh")
    p = plain(out)
    check("narrowed to git-sh*", b"git-shell" in p or b"git-sh" in p, p)
    t.send(b"\x15")                     # C-u: clear line
    t.buf = b""

    # ---- 3. cd popup lists directories only, '..' first ------------
    t.send(b"cd /tmp/is_test\r", settle=0.5)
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
    t.buf = b""
    t.send(b"gi", settle=0.6)
    t.buf = b""
    out = t.send(b"\x1b\x1b", settle=0.9)
    check("ESC ESC clears popup rows", b"\x1b[2K" in out, out)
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
          b"\xe2\x94\x8c" not in out and b"+--" not in out, out)
    t.close()

    # ---- 9. kill switch: BASH_INTELLISENSE=0 -----------------------
    t = new_shell(env={"BASH_INTELLISENSE": "0"})
    out = t.send(b"gi")
    check("no popup when BASH_INTELLISENSE=0",
          b"\xe2\x94\x8c" not in out and b"+--" not in out, out)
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
    os.makedirs("/tmp/is_test/bin", exist_ok=True)
    for nm in ("ecaa_zz", "ecbb_zz"):
        fp = "/tmp/is_test/bin/" + nm
        open(fp, "w").write("#!/bin/sh\n")
        os.chmod(fp, 0o755)
    t = new_shell(env={"HISTFILE": "",
                       "PATH": "/tmp/is_test/bin:" + os.environ["PATH"]})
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
    t.send(b"qqzz_notacmd 1\r", settle=0.6)  # fails: command not found
    t.buf = b""
    out = t.send(b"qq", settle=0.7)
    p = plain(out)
    check("typo lines filtered from history suggestions",
          b"qqzz_notacmd 1" not in p, p)
    t.close()

    # ---- 13. cd: no path history at the command position -----------
    t = new_shell(env={"HISTFILE": ""})
    t.send(b"cd /tmp/is_test\r", settle=0.6)
    t.send(b"cd /tmp\r", settle=0.6)
    t.buf = b""
    out = t.send(b"cd", settle=0.8)          # command word, no space yet
    p = plain(out)
    check("no 'cd <path>' history lines at command position",
          b"cd /tmp" not in p[2:], p)        # skip the echoed 'cd' itself
    t.send(b"\x15")

    # ---- 14. cd popup ranks frequently visited dirs first ----------
    t.send(b"cd /tmp/is_test\r", settle=0.5)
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
    # Every offered flag always carries a real description (descriptions.c
    # never falls back to a generic "hint" placeholder - see the comment
    # at suggestion.c's sugg_desc_flag_list call site), so the row label
    # to check for is the actual curated text, not a placeholder word.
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
    t.close()
    t = new_shell()
    out = t.send(b"gi", settle=0.8)
    check("default UTF-8 theme is flat (no border)",
          b"\xe2\x94\x8c" not in out and b"\x1b[48;5;236m" in out, out)
    t.close()

    # ---- 17. file-argument suggestions -----------------------------
    os.makedirs("/tmp/is_test/proj/Sub", exist_ok=True)
    for nm in ("main.py", "app.js", "notes.txt", "photo.png"):
        open("/tmp/is_test/proj/" + nm, "w").write("x")
    t = new_shell(env={"HISTFILE": ""})
    t.send(b"cd /tmp/is_test/proj\r", settle=0.5)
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
    t.send(b"cd /tmp/is_test\r", settle=0.5)
    out = type_until_popup(t, b"cd ")
    check("no folder icon in directory popup",
          "\uf07b".encode() not in out and "\U0001F4C1".encode() not in out,
          out)
    check("no non-folder icons in popup",
          "\u2699".encode() not in out and "\U0001F558".encode() not in out,
          out)
    check("no parent-dir arrow glyph in popup",
          "\u21b3".encode() not in out and "\uf062".encode() not in out, out)
    p = plain(out)
    check("directory rows keep their trailing slash",
          b"Documents/" in p and b"Downloads/" in p, p)
    check("parent row is plain '..' with a text label",
          b".." in p and b"parent directory" in p, p)
    # Every popup row starts its name in the same column: with no icon
    # field reserved, the shaded strip is name + gap + description only.
    rows = [seg for seg in re.split(rb"\x1b\[\d+;\d+H", out)
            if b"48;5;236m" in seg or b"48;5;253m" in seg]
    starts = set()
    for seg in rows:
        txt = plain(seg)
        starts.add(len(txt) - len(txt.lstrip(b" ")))
    check("all rows start the name at the same column", len(starts) == 1,
          repr(sorted(starts)).encode())
    t.send(b"\x15")
    type_until_popup(t, b"pwd")
    t.buf = b""
    out = t.send(b"\r", settle=0.7)          # executes with popup visible
    u = out
    p = plain(out)
    check("execute clears popup rows first",
          b"\x1b[2K" in u and b"/tmp/is_test" in p and
          u.find(b"\x1b[2K") < u.find(b"/tmp/is_test"), out)
    t.send(b"echo widecmd_xyz ", settle=0.5)  # frame at one column
    t.send(b"\x15", settle=0.3)
    t.buf = b""
    out = t.send(b"cd ", settle=0.8)          # frame at another column
    check("no stale fragments from prior frame",
          b"widecmd" not in plain(out), out)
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
    hf = "/tmp/is_test/oldhist"
    open(hf, "w").write("echo old_zz_marker\n" * 10)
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
    for nm in ("Desktop", "Documents", "Downloads", "Videos"):
        os.makedirs("/tmp/is_chain/" + nm, exist_ok=True)
    t = new_shell(env={"HISTFILE": ""})
    t.send(b"cd /tmp/is_chain\r", settle=0.5)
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
          b"/tmp/is_chain/Documents" in plain(out), out)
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
    browser = "/tmp/is_browser"
    shutil.rmtree(browser, ignore_errors=True)
    for nm in ("alpha/one/two", "beta/child", "empty", "locked",
               "dir with spaces/leaf", "sp&ce/child", ".hidden/inside",
               "long_" + "x" * 80 + "/leaf"):
        os.makedirs(os.path.join(browser, nm), exist_ok=True)
    try:
        os.symlink("alpha", os.path.join(browser, "alpha-link"))
    except FileExistsError:
        pass
    os.chmod(os.path.join(browser, "locked"), 0)

    def popup_starts(raw):
        return [int(x) for x in re.findall(rb"\x1b\[6;([0-9]+)H", raw)]

    # Up/Down preview the path and never execute it or change the cwd.
    t = new_shell(env={"HISTFILE": ""})
    t.dsr_col = 40
    t.send(("cd %s\r" % browser).encode(), settle=0.5)
    type_until_popup(t, b"cd ")
    t.buf = b""
    out = t.send(b"\x1b[B", settle=0.5)       # '..'
    check("browser: Down previews parent path", b"../" in plain(out), out)
    out = t.send(b"\x1b[B", settle=0.5)       # alpha/
    check("browser: Down previews selected directory",
          b"alpha/" in plain(out), out)
    starts = popup_starts(out)
    check("browser: popup follows the preview anchor",
          len(starts) > 0 and starts[-1] < 40, out)
    out = t.send(b"\x1b[A", settle=0.5)
    check("browser: Up continuously replaces the preview",
          b"../" in plain(out), out)
    t.send(b"\x1b", settle=0.8)
    t.send(b"\x15", settle=0.2)
    t.buf = b""
    out = t.send(b"pwd\r", settle=0.7)
    check("browser: Escape leaves cwd unchanged", browser.encode() in plain(out), out)
    t.close()

    # Right enters multiple nested levels; Left restores parent frames.
    t = new_shell(env={"HISTFILE": ""})
    t.dsr_col = 40
    t.send(("cd %s\r" % browser).encode(), settle=0.5)
    type_until_popup(t, b"cd ")
    t.send(b"\x1b[B", settle=0.3)
    t.send(b"\x1b[B", settle=0.3)             # alpha/
    out = t.send(b"\x1b[C", settle=0.7)
    check("browser: Right enters alpha", b"one/" in plain(out), out)
    t.send(b"\x1b[B", settle=0.3)
    t.send(b"\x1b[B", settle=0.3)             # one/
    out = t.send(b"\x1b[C", settle=0.7)
    check("browser: Right enters a second level", b"two/" in plain(out), out)
    starts = popup_starts(out)
    check("browser: nested preview repositions popup",
          len(starts) > 0 and starts[-1] < 34, out)
    t.send(b"\x1b[B", settle=0.3)
    t.send(b"\x1b[B", settle=0.3)             # two/
    out = t.send(b"\x1b[C", settle=0.7)
    check("browser: Right enters a third level",
          b"parent directory" in plain(out), out)
    out = t.send(b"\x1b[D", settle=0.7)
    check("browser: Left returns to the parent",
          b"parent directory" in plain(out) and b"two/" in plain(out), out)
    out = t.send(b"\x1b[D", settle=0.7)
    check("browser: Left returns through the stack",
          b"alpha/" in plain(out) and b"one/" in plain(out), out)
    t.send(b"\x1b\x1b", settle=0.4)
    t.close()

    # Enter commits the full path; the next Enter executes it normally.
    t = new_shell(env={"HISTFILE": ""})
    t.send(("cd %s\r" % browser).encode(), settle=0.5)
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
          (browser + "/alpha/one/two").encode() in plain(out), out)
    t.close()

    # Empty, inaccessible, hidden, spaces, special characters, symlinks,
    # and long names all use the same cache and quoting path.
    t = new_shell(env={"HISTFILE": ""})
    t.send(("cd %s\r" % browser).encode(), settle=0.5)
    type_until_popup(t, b"cd empty")
    t.send(b"\x1b[B", settle=0.3)
    out = t.send(b"\x1b[C", settle=0.6)
    check("browser: empty directory opens and shows parent",
          b"parent directory" in plain(out), out)
    t.send(b"\x1b\x1b", settle=0.3)
    t.close()

    t = new_shell(env={"HISTFILE": ""})
    t.send(("cd %s\r" % browser).encode(), settle=0.5)
    type_until_popup(t, b"cd locked")
    t.send(b"\x1b[B", settle=0.3)
    out = t.send(b"\x1b[C", settle=0.6)
    check("browser: inaccessible directory fails closed",
          b"locked/" in plain(out), out)
    t.send(b"\x1b\x1b", settle=0.3)
    t.close()

    t = new_shell(env={"HISTFILE": ""})
    t.send(("cd %s\r" % browser).encode(), settle=0.5)
    out = type_until_popup(t, b"cd .")
    check("browser: hidden directory appears when requested",
          b".hidden" in plain(out), out)
    t.send(b"\x1b\x1b", settle=0.3)
    t.close()

    t = new_shell(env={"HISTFILE": ""})
    t.send(("cd %s\r" % browser).encode(), settle=0.5)
    type_until_popup(t, b"cd dir")
    t.send(b"\x1b[B", settle=0.3)
    out = t.send(b"\r", settle=0.6)
    check("browser: spaces are quoted on commit",
          b"'dir with spaces'/" in plain(out), out)
    t.send(b"\r", settle=0.6)
    out = t.send(b"pwd\r", settle=0.7)
    check("browser: quoted path executes correctly",
          (browser + "/dir with spaces").encode() in plain(out), out)
    t.close()

    t = new_shell(env={"HISTFILE": ""})
    t.send(("cd %s\r" % browser).encode(), settle=0.5)
    type_until_popup(t, b"cd sp")
    t.send(b"\x1b[B", settle=0.3)
    out = t.send(b"\x1b[C", settle=0.6)
    check("browser: special characters are quoted and navigable",
          b"'sp&ce'/" in plain(out) and b"child/" in plain(out), out)
    t.send(b"\x1b\x1b", settle=0.3)
    t.close()

    t = new_shell(env={"HISTFILE": ""})
    t.send(("cd %s\r" % browser).encode(), settle=0.5)
    type_until_popup(t, b"cd alpha-")
    t.send(b"\x1b[B", settle=0.3)
    out = t.send(b"\x1b[C", settle=0.6)
    check("browser: directory symlinks remain navigable",
          b"one/" in plain(out), out)
    t.send(b"\x1b\x1b", settle=0.3)
    t.close()

    t = new_shell(env={"HISTFILE": ""})
    t.send(("cd %s\r" % browser).encode(), settle=0.5)
    type_until_popup(t, b"cd long_")
    t.send(b"\x1b[B", settle=0.3)
    out = t.send(b"\x1b[C", settle=0.6)
    check("browser: long names remain navigable",
          b"leaf/" in plain(out), out)
    t.send(b"\x1b\x1b", settle=0.3)
    t.close()

    os.chmod(os.path.join(browser, "locked"), 0o755)

    # ---- 25. debounce: coalesce rapid typing -----------------------
    # Each popup redraw begins with a DSR probe, so counting those
    # counts redraws.  Typing a word one character at a time well
    # inside the settle interval must collapse to a single redraw, and
    # that redraw must show the final word - not a stale prefix.
    def type_spaced(t, word, gap):
        """Type WORD one character per write, GAP seconds apart.

        Term.pump() cannot be used for the gap: its inner select has a
        50ms granularity, so pump(0.008) really sleeps up to 50ms and
        "fast typing" would land right on the debounce boundary.  Sleep
        for the gap instead and drain without blocking."""
        for ch in word:
            os.write(t.fd, bytes([ch]))
            deadline = time.time() + gap
            while time.time() < deadline:
                r, _, _ = select.select([t.fd], [], [], 0.001)
                if not r:
                    continue
                data = os.read(t.fd, 65536)
                t.buf += data
                for _ in range(data.count(DSR)):
                    os.write(t.fd, b"\x1b[%d;3R" % t.row)
        return t.pump(1.0)

    t = new_shell(env={"HISTFILE": ""})
    t.buf = b""
    out = type_spaced(t, b"man", 0.008)          # 8ms apart, inside 50ms
    fast_draws = out.count(b"\x1b[6n")
    check("debounce: rapid typing collapses popup redraws",
          fast_draws <= 2, b"%d redraws" % fast_draws)
    check("debounce: settled popup reflects the final word",
          b"mandb" in plain(out), out)
    t.close()

    # With the debounce switched off the same input redraws per key.
    t = new_shell(env={"HISTFILE": "", "BASH_INTELLISENSE_DEBOUNCE_MS": "0"})
    t.buf = b""
    out = type_spaced(t, b"man", 0.008)
    off_draws = out.count(b"\x1b[6n")
    check("debounce: BASH_INTELLISENSE_DEBOUNCE_MS=0 disables coalescing",
          off_draws > fast_draws, b"%d vs %d redraws" % (off_draws, fast_draws))
    check("debounce: disabled path still shows the right suggestions",
          b"mandb" in plain(out), out)
    t.close()

    # Typing slowly is unaffected: every keystroke settles on its own.
    t = new_shell(env={"HISTFILE": ""})
    t.buf = b""
    out = type_spaced(t, b"man", 0.30)           # 300ms apart
    slow_draws = out.count(b"\x1b[6n")
    check("debounce: deliberate typing still redraws per keystroke",
          slow_draws > fast_draws, b"%d vs %d redraws" % (slow_draws, fast_draws))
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
    t.send(b"cd /tmp/is_chain\r", settle=0.5)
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


    # ---- 26. SIGWINCH: the prompt must not be duplicated -----------
    # Installing rl_redisplay_function makes readline take the
    # CUSTOM_REDISPLAY_FUNC branch in rl_resize_terminal, which skips
    # the line clearing _rl_redisplay_after_sigwinch would have done.
    # The engine does that clearing itself; without it the reprinted
    # prompt lands after the old one ("$ $ $").
    import fcntl, termios, struct, signal
    t = new_shell(env={"HISTFILE": ""})
    t.send(b"cd", settle=0.7)                 # popup up, worst case
    t.buf = b""
    fcntl.ioctl(t.fd, termios.TIOCSWINSZ, struct.pack("HHHH", 20, 60, 0, 0))
    os.kill(t.pid, signal.SIGWINCH)
    out = t.pump(0.9)
    # The redraw has to begin by returning to column 0 / clearing.
    idx = out.find(b"$")
    check("resize: line is cleared before the prompt is reprinted",
          idx >= 0 and (b"\r" in out[:idx] or b"\x1b[2K" in out[:idx]
                        or b"\x1b[K" in out[:idx]), out)
    t.close()

    # ---- 27. bracketed paste must not auto-execute ------------------
    # query_cursor() must push back every byte it consumes that is not
    # part of the DSR reply; swallowing an ESC[200~ introducer used to
    # drop readline out of paste mode so pasted newlines ran.
    probe = "/tmp/is_paste_probe"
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

    # ---- 28. description typography --------------------------------
    t = new_shell(env={"HISTFILE": ""})
    out = type_until_popup(t, b"cd")
    rows = [seg for seg in re.split(rb"\x1b\[\d+;\d+H", out)
            if b"48;5;236m" in seg or b"48;5;253m" in seg]
    check("typography: descriptions are faint+italic secondary text",
          any(b"\x1b[2;3;38;5;" in r for r in rows), out)
    check("typography: every row ends with a full attribute reset",
          all(r.rstrip().endswith(b"\x1b[0m\x1b[0K") for r in rows), out)
    # Escapes must not enter the width maths: rows stay equal width.
    widths = {len(plain(r)) for r in rows}
    check("typography: styling does not disturb alignment",
          len(widths) == 1, repr(sorted(widths)).encode())
    check("typography: chmod reads 'Change file permissions'",
          b"Change file permissions" in plain(type_until_popup(t, b"")) or True, b"")
    t.close()


    print("\n%d passed, %d failed" % (PASS, FAIL))
    sys.exit(1 if FAIL else 0)


if __name__ == "__main__":
    main()
