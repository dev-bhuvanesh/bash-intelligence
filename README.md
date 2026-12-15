# Bash IntelliSense

GNU Bash 5.3, with upstream's official patches through patch level 9, and
two additions for interactive use:

1. **IntelliSense**, a VS Code-style suggestion popup that appears *while you
   type*, with no TAB press. It suggests commands, directories, files, flags
   and frequently used command lines.
2. **`pkg`**, a builtin at the interactive prompt that installs, updates and
   removes software on any major Linux distribution using everyday names such
   as `pkg install google chrome`.

Both features are written in C inside the Bash and readline source tree.
There are no plugins, scripts, curses dependency or helper processes.
**Non-interactive Bash is unchanged:** scripts, pipes and `bash -c` behave
byte-for-byte like upstream Bash 5.3.

```
$ gi
  git                 Version control
  ginstall-info       Update info/dir entries
  gio                 GIO commandline tool
  gio-querymodules    GIO module cache creation
```

---

## Features

### IntelliSense popup

- **Live command suggestions.** While you type a command name, the popup
  lists matching `$PATH` executables, builtins, reserved words, aliases and
  functions, each with a one-line description where one is known.
- **Follows the command under the cursor.** After a pipe, `;`, `&&`, `$(`,
  a variable assignment or `sudo`, the popup works on the command being
  typed there: `cat notes.txt | grep -` offers grep's flags. Nothing is
  offered inside quotes or comments.
- **Directory browser after `cd`.** Only directories are listed, with `..`
  first and hidden directories excluded. The list filters as you type, and
  `~`, relative, absolute and nested paths all work. Right arrow enters a
  directory, Left arrow goes back, and Up/Down preview the path in the line
  without changing your working directory.
- **File suggestions** after file commands such as `vim`, `nano`, `cat`,
  `less`, `cp`, `mv`, `rm`, `code`, `python` and `tar`. Directories are
  listed first, then files.
- **Flag and subcommand hints.** After common commands such as `ls`, `grep`,
  `tar`, `git`, `apt` and `systemctl`, the popup lists their options with
  real descriptions. Typing `-` after any other command offers the universal
  options (`--help`, `--version`, …).
- **Typo tolerance.** `cet` finds `cat`, `mkdr` finds `mkdir` and `chmdo`
  finds `chmod`. This uses optimal string alignment distance (Levenshtein
  plus adjacent transposition) and only runs when few exact matches exist.
- **Frequently used lines.** A command line you have run four times in the
  current session is offered again. Only lines the shell keeps in its
  history count, so anything `HISTCONTROL` or `HISTIGNORE` leaves out never
  comes back. This data is kept in memory only and is never read from or
  written to your history file.
- **Safe with odd file names.** Names are escaped before they are drawn, so
  a file name carrying terminal escape sequences is shown, not obeyed, and
  an accepted name is quoted as one shell word.
- **Ranking.** Suggestions are ordered by exact prefix, then how often you
  used them this session, how recently, a curated popularity tier, and
  finally alphabetically, across every match.
- **Scrolling.** At most 8 rows are shown, with a scrollbar when there are
  more.
- **Debounced redraws.** The suggestion list waits for typing to settle
  (50 ms by default). Typed characters are never delayed.
- **Accurate descriptions.** Over 2,500 curated table rows are compiled
  into the shell. A command nothing is known about gets a blank
  description, never invented text.

### `pkg`: cross-distribution software manager

```sh
pkg install visual studio code
pkg update steam
pkg delete google chrome
pkg info vlc media player
pkg download visual studio code
```

- Detects the system package manager: **apt, dnf, yum, pacman, zypper or
  apk**.
- Translates everyday names into real package names: one table of
  spellings ("vscode", "VS Code", "code") serves every operation.
- Software the distribution does not carry is installed the vendor's own
  way: its snap where snapd is installed, Chrome's `.deb` on apt, and
  otherwise the vendor's repository and signing key, which `pkg` says
  before it asks.
- Prints the exact command first and runs it only after you answer `y`;
  the package manager then shows its own transaction and asks as well.
  `info` is read only. With no terminal to ask on, such as input from a
  file or a pipe, it runs nothing unless given `-y`.
- `-y` answers yes in advance: it skips the prompt and passes the package
  manager's own assume-yes option (`-y`, or `--noconfirm` for pacman).
- `-n` is a dry run: it prints the command and runs nothing, not even the
  check for whether the software is installed.
- Every command runs exactly as printed, in `/bin/sh`: your aliases and
  shell functions never change what runs.
- The checks for whether something is installed never stop a `set -e`
  script or fire its `ERR` trap.
- `pkg` exists at the interactive prompt only, and only when nothing else
  is called `pkg`: a `pkg` command on your `PATH` (FreeBSD's package tool,
  Node's packager), a function or an alias keeps the name. Scripts and
  `bash -c` never see it.
- Interactive shells also get the aliases `install`, `update`, `delete`,
  `info` and `download`, for names nothing else uses. Set
  `BASH_PKG_ALIASES=0` to turn them off.

---

## Keyboard controls

These keys apply only while the popup is visible. With no popup, every key
does what it did before, including anything your `~/.inputrc` binds to it.

| Key | Action |
|---|---|
| Up / Down | Move the highlight and preview it in the edit line |
| Right | Accept the suggestion, or enter the highlighted `cd` directory |
| Left | Return to the previous `cd` browsing level |
| Enter | Commit the highlighted suggestion; press Enter again to run it |
| TAB | Close the popup and use normal readline completion |
| Esc Esc | Close the popup and restore what you typed (emacs mode; in vi mode Esc leaves insert mode as usual) |

Accepting a command such as `cd` inserts it with a trailing space and opens
the matching list straight away. Nothing is executed until you press Enter.
A line brought back from the history, with the arrows, Ctrl+P, a search or
any other history command, gets no popup, so Up keeps going back; Space,
Backspace or clearing the line brings suggestions back.
Ctrl+C, Ctrl+D, Ctrl+L and a single Esc are deliberately left unbound. The
popup's own commands are named (`intellisense-next`,
`intellisense-dismiss`, …), so `~/.inputrc` can bind them to other keys.

---

## Configuration

| Variable | Effect |
|---|---|
| `BASH_INTELLISENSE=0` (or `no`, `off`) | Disable the popup entirely |
| `BASH_INTELLISENSE_DEBOUNCE_MS` | Settle interval in ms: default 50, `0` disables, maximum 1000 |
| `BASH_INTELLISENSE_FUZZY=0` | Disable typo-tolerant matching |
| `BASH_INTELLISENSE_THEME` | `flat` (default in UTF-8) or `box` for a bordered popup |
| `BASH_PKG_ALIASES=0` | Do not define the `install`/`update`/… aliases |

The popup also switches itself off when stdin or stdout is not a terminal,
or when `TERM` is unset, `dumb` or `emacs`. It never starts in a
non-interactive shell, and it never queries the terminal.

---

## Build and run

```sh
./configure
make
./bash --norc -i          # try it without installing
```

> **Make sure `configure` does not report `using gnutermcap`** (`using
> libtinfo`, or `using libtermcap` on Ubuntu, is right). Install
> `libncurses-dev` (Debian/Ubuntu) or `ncurses-devel` (Fedora/RHEL) first.
> Without a terminfo library, `configure` falls back to the bundled termcap,
> readline disables bracketed paste, and **a pasted multi-line block runs
> line by line**. If you can't install the dev package, link the runtime
> library instead:
>
> ```sh
> mkdir -p .termlib
> ln -sf /lib/x86_64-linux-gnu/libtinfo.so.6 .termlib/libtinfo.so
> ./configure LDFLAGS="-L$PWD/.termlib"
> ```

Try the new shell with `./bash --norc -i` before deciding to install it. The
project does not replace `/bin/bash` or change your login shell.

Quick checks:

```sh
./bash -c 'echo $((6*7))'           # prints 42 and nothing else
./bash -c 'type -t pkg; type -a ls' # no pkg in a script; ls is still the system command
BASH_INTELLISENSE=0 ./bash --norc -i
```

---

## Tests

```sh
sh tests/intellisense/run.sh        # IntelliSense suites (needs python3 and a built ./bash)
cd tests && sh run-all              # upstream Bash regression suite
```

`tests/intellisense/` contains C unit and benchmark suites, a lint for the
description tables, tests for `pkg`, a check that no upstream Bash file
differs beyond the five the feature needs, and `integration_pty.py`, which
drives the built shell through a pseudo-terminal and checks both the output
bytes and what the screen shows. `run.sh` runs every suite even after a failure,
prints a summary, and reruns the memory-lifetime and efficiency suites
under AddressSanitizer and UndefinedBehaviorSanitizer when they are
available. GitHub Actions builds a clean checkout and runs all of it on
every push.

---

## How it works

```
key press
  → readline edits and repaints the line   (unchanged)
  → sugg_redisplay_hook()                  lib/readline/suggestion.c
      → wait for typing to settle (debounce)
      → find the command under the cursor  lib/readline/ctxparse.c
      → choose a mode: command | cd | file | flag   lib/readline/suggprov.c
      → collect, rank and draw the popup   one write(2) per frame
```

All new code lives in separate files. The only change to the shell core is
in `bashline.c` (`initialize_readline()`): in interactive shells it starts
the engine, tells it what each line being read is, and at the first prompt
adds the `pkg` builtin and its aliases. The other changes add build rules to three `Makefile.in` files and
list the new files in `MANIFEST`.

| Module (`lib/readline/`) | Role |
|---|---|
| `suggestion.c` | Engine, readline hook, key bindings, debounce |
| `suggprov.c` | The providers: from the line and cursor to the candidate list |
| `popup.c` | VT100/ECMA-48 renderer, layout and scrollbar |
| `ctxparse.c` | Which command the cursor is in |
| `matcher.c` | Trie over `$PATH`, rebuilt when `$PATH` or one of its directories changes |
| `descriptions.c` | Curated descriptions, popularity tiers and flag tables |
| `fuzzy.c` | Typo-tolerant matching |
| `cache.c`, `dirstamp.c` | Directory listing cache, its change stamps, and the result LRU cache |
| `ranking.c`, `histmatch.c` | Session-only frequency and recency, promoted lines |
| `fileicons.c` | File-type classification |

The `pkg` logic is in `pkgmgr.c`, which only builds command strings, and in
`builtins/pkg.def`, which confirms and runs them.

Another group of modules is built and unit-tested but **not yet connected**
to the popup: a suggestion data model, databases, an in-memory and an
on-disk cache, prefix indexes, incremental updates, string interning, lazy
descriptions and bounded result windows. They are waiting for a later
integration step.

**Measured performance** (from the bundled benchmarks, which vary by
machine): a few microseconds per keystroke lookup across 50,000 commands, a
directory-cache hit well under 2 µs, and about 1.1 MiB of trie memory for
50,000 names.

---

## Documentation

- [`README.INTELLISENSE`](README.INTELLISENSE): full feature reference
- [`CLAUDE.md`](CLAUDE.md): architecture and contributor notes
- [`README`](README): the original GNU Bash 5.3 README

## License

Bash is free software under the **GNU General Public License v3 or later**.
See [`COPYING`](COPYING). The additions in this repository use the same
license.
