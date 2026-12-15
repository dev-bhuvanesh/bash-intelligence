# CLAUDE.md

Guidance for Claude Code (claude.ai/code) working in this repository.

This file describes the project **as it actually is on disk**. Every claim
here was checked against the source on 2026-12-09, and again wherever
later changes touched it, most recently on 2026-12-14. If you change
behaviour, update this file in the same session.

---

## Project overview

This is **GNU Bash 5.3 source** at patch level 9, with two custom
features grafted on.
The base commit is `005ba84 "BASE: Bash 5.3 project"`, which already
contained the whole Phase-0 feature; everything after it was added in
later sessions. That base was the 5.3 release itself, patch level 0;
upstream's official patches `bash53-001` to `bash53-009` were applied
later, in one commit of their own (`git log -- patchlevel.h` finds it).
They change none of the five files the graft touches.

1. **Bash IntelliSense** — a VS-Code-style live suggestion popup for the
   interactive line editor. It appears *while you type*, with no TAB
   press: command completion, directory and file completion, cheat-sheet
   flag hints, history suggestions, one-line descriptions, typo-tolerant
   fuzzy matching, keyboard navigation with inline preview, and debounced
   redraws.
2. **`pkg` builtin** — a cross-distro software-management assistant
   (`pkg install|update|delete|info|download <name>`) that detects the
   system package manager and resolves everyday names ("google chrome")
   to real package names. It exists at the interactive prompt only, and
   only when nothing else answers to the name `pkg`.

The overriding design constraint: **non-interactive Bash must stay
byte-for-byte compatible with upstream.** Both features are inert in
scripts, pipes and `bash -c` — the engine does not even start in a shell
that is not interactive, and `pkg` is not a builtin there at all — and
both self-disable cleanly.

Only **five** upstream tracked files differ from vanilla: four build and
shell files, plus `MANIFEST`, which lists the new files. Everything else
is net-new files. `tests/intellisense/upstream_diff.py` checks exactly
that on every run, against the SHA-256 of every file in upstream Bash
5.3 at the same patch level
(`tests/intellisense/upstream-bash-5.3.sha256`, whose header records
how it was obtained and verified). The base commit already carries the
Phase-0 edits to these files, so git alone cannot show the whole graft;
what later sessions changed in them is:

```sh
git diff 005ba84 -- bashline.c Makefile.in builtins/Makefile.in \
    lib/readline/Makefile.in MANIFEST
```

---

## Architecture

### How a keystroke flows

```
key press
  → readline processes it (insert / delete / move — untouched)
  → readline repaints the edit line  ← the user's character is on screen HERE
  → rl_redisplay_function hook = sugg_redisplay_hook()   [suggestion.c]
      ├─ bail out: recursion, feature off, popup unusable
      ├─ first redisplay of a line → line_begin(): ask the shell what this
      │      line is, learn the previous line if the shell kept it in its
      │      history, revalidate $PATH, reset all per-line state
      ├─ bail out: not a command line (read -e reply, here-document),
      │            blocked readline state, history browsing
      ├─ build a "point:line" signature of the edit state
      ├─ signature unchanged → cheap repaint with the current highlight
      └─ signature changed  → debounce_defer_p()
            ├─ input already queued or arrives within the settle window
            │     → return, leaving the request outstanding for the next redisplay
            └─ settled → compute_items() → sugg_popup_draw()
```

`compute_items()` hands the line and the cursor to `sugg_compute()`
(`suggprov.c`), which touches no readline state. It first asks
`ctxparse.c` which simple command the cursor is in — past `|`, `;`,
`&&`, `$(`, assignments and `sudo`-style prefix words, and nowhere
inside quotes, comments or arithmetic — then picks exactly one mode
from that command's word and the cursor. The argument under the cursor
is read as the shell reads words, so a quoted or escaped blank stays
inside it (`vim my\ fi`, `cd "src"/my`):

| Mode | Trigger | Provider |
|---|---|---|
| `SUGG_MODE_CMD` | cursor inside the command word | `matcher.c` trie + `histmatch.c` + `fuzzy.c` |
| `SUGG_MODE_CD` | the command declares `SUGG_ARG_DIR` (e.g. `cd`) | `cache.c` directory listing |
| `SUGG_MODE_FILE` | the command declares `SUGG_ARG_FILE` (e.g. `vim`) | `cache.c` + `fileicons.c` |
| `SUGG_MODE_ARG` | command word complete, other cases | `descriptions.c` flag tables |

What a command "expects" is **data, not code**: the `cmd_arg_types[]`
table in `descriptions.c` maps a command name to `SUGG_ARG_DIR` /
`SUGG_ARG_FILE` / `SUGG_ARG_NONE`. Everything downstream switches on the
*type*, never the name. Adding a command means adding a table row.

### Integration points into unmodified code

Deliberately tiny:

* `bashline.c` `initialize_readline()` is the **only touch point in the
  shell core**. In an interactive shell only, it names the engine's key
  commands before `~/.inputrc` is read (`sugg_register_functions()`),
  installs `bash_sugg_context()` — the hook through which the shell tells
  the engine, per line, whether readline is reading a command line, a
  continuation, a here-document body or a `read -e` reply — installs
  `bash_sugg_names()`, through which the engine asks at the start of
  every command line for the enabled builtins, the reserved words, the
  aliases and the functions as they stand then, and calls
  `sugg_initialize()`. At the first prompt — deferred
  through `rl_startup_hook` when a startup file's `bind` brought
  readline up early — `bash_pkg_setup()` adds the `pkg` builtin
  (`pkg_register_builtin()`, in `pkg.def`) if nothing else answers to
  the name, and then the `pkg` aliases for names that nothing else
  answers to. The parser, command execution and shell semantics are
  untouched.
* Three `Makefile.in` files add the new object files and their
  dependencies; `MANIFEST` lists the new files so `support/mkclone`
  copies them. The top-level `Makefile.in` also writes `suggengine.h`,
  which defines `HAVE_SUGG_ENGINE` only when readline is the bundled
  copy; `bashline.c` compiles the engine glue under that guard, so a
  build `--with-installed-readline` links without the engine, `pkg`
  included.

### Why the engine lives inside the bundled readline

The engine reads readline internals that no installed `libreadline`
promises: `_rl_last_c_pos`, `_rl_last_v_pos` and `_rl_vis_botlin` (where
readline drew the edit line, which the popup is placed relative to),
`_rl_keymap`, `_rl_echoing_p`, `_rl_input_queued`,
`_rl_pushed_input_available`, `_rl_peek_macro_key` and
`_rl_with_macro_input` (pending input, macros and the bindings it falls
through to), all declared in `rlprivate.h`. They are why its sources
sit in `lib/readline/` and are archived into `libreadline.a`, and why
an installed readline gets no popup at all rather than one built on
guesses.

Everything else lives in new files under `lib/readline/`, plus
`pkgmgr.c`/`pkgmgr.h` and `builtins/pkg.def`.

---

## Important files

### The five modified upstream files — treat with care

| File | What was added |
|---|---|
| `bashline.c` | `#include "suggengine.h"`, `<readline/suggestion.h>` (under `HAVE_SUGG_ENGINE`) and `"pkgmgr.h"`; `bash_sugg_context()`, `bash_sugg_names()`, `bash_define_pkg_aliases()`, `bash_pkg_setup()`, `bash_pkg_startup()`, and guarded blocks in `initialize_readline()` |
| `lib/readline/Makefile.in` | New sources/headers/objects (`SUGGOBJ`) and their dependency rules |
| `Makefile.in` | `pkgmgr.c`/`pkgmgr.o`; readline source/object lists (`READLINE_SOURCE` is what triggers the readline sub-make); the `suggengine.h` rule |
| `builtins/Makefile.in` | `pkg.def` wiring and the `pkg.o` dependency rules |
| `MANIFEST` | The feature's sources, `README.INTELLISENSE` and `tests/intellisense/` |

### IntelliSense modules — ACTIVE (in the live keystroke path)

All new, all flat in `lib/readline/`. These thirteen are the live path:
`suggestion.c`, `suggprov.c` and `popup.c` call them directly, or, for
`dirstamp.c`, through `cache.c` and `matcher.c`, and for `sugghash.c`
through `ranking.c`.

| File | Responsibility |
|---|---|
| `suggestion.c/.h` | Engine and readline glue. Redisplay hook, named key commands and their fall-through, accept/preview logic and quoting, the cd browser, debounce, the per-line lifecycle. Everything it knows about the line being edited is one struct (`ls`), dropped whole when a line starts. |
| `suggprov.c/.h` | The providers: `sugg_compute()` turns a line and a cursor into a candidate list (`sugg_list_t`) — the four modes, the command, directory, file and flag providers, and the argument-word reading they share. No readline or terminal state, so `unit_bench.c` tests it directly. |
| `ctxparse.c/.h` | Which simple command the cursor is in, and every command word of a kept line for ranking (`sugg_command_words`). Pure functions over the line: no readline or shell state, no allocation. |
| `matcher.c/.h` | Trie over every `$PATH` executable plus the shell's own names — builtins, reserved words, aliases, functions — replaced as a set once per line (`sugg_matcher_shell_*`) and patched in place when they change. Slab-allocated, rebuilt when `$PATH` changes or one of its directories does (`sugg_matcher_revalidate()`, once per line). Also `sugg_matcher_foreach()`, a non-allocating enumerator used by the command provider and fuzzy search. |
| `cache.c/.h` | Directory listing cache keyed by device and inode and validated by `dirstamp.c`, and a generation-checked LRU of complete query results. |
| `dirstamp.c/.h` | One stamp of a directory — identity, nanosecond times, size — compared field by field; a listing read within two seconds of the directory's last change is re-read on next use. |
| `histmatch.c/.h` | Promoted command lines from the engine's own session table in `ranking.c`, not the shell's history list. Session-only. |
| `ranking.c/.h` | Per-session frequency/recency tables (RAM only, bounded at 4,096 entries). Comparator: exact prefix → frequency → recency → global popularity → alphabetical; a bounded best-N selection by the same policy (`sugg_rank_top_*`). |
| `popup.c/.h` | Renderer. Plain VT100/ECMA-48 escapes, one `write(2)` per frame, drawn relative to readline's own edit area — it never queries the terminal. Contains the layout calculator (`compute_layout`), shared by the flat and box themes and kept separate from row rendering, and the one escaping pass every displayed name goes through. |
| `descriptions.c/.h` | The large data file: 2,256 curated command descriptions, 90 tool-family fallback patterns, a global popularity tier table, flag/subcommand tables for 28 commands, and `cmd_arg_types[]`, what a command takes as its argument (`sugg_arg_type()`). Description and popularity lookups are binary searches over a name-sorted index built on first use. |
| `fileicons.c/.h` | Extension/filename → icon class, used by file-mode classification; and whether a mount point holds removable media (`removable_roots[]`). |
| `fuzzy.c/.h` | Typo-tolerant matching: optimal string alignment distance (Levenshtein **plus adjacent transposition**) with early cutoff, scored against popularity. |
| `sugghash.c/.h` | The one string hash (FNV-1a) of the engine and its data layer: `ranking.c` on the live path, and `suggmodel`, `strpool`, `lazydesc` and `pcache` below. Five modules carried a copy each; `pcache.c`'s checksum is on disk, so they must not drift. Known answers in `unit_bench.c` pin it. |

### IntelliSense modules — UNWIRED (built, tested, not connected)

Twelve further modules exist under `lib/readline/`. They are compiled
into `libreadline.a` and each has its own test suite, but **nothing in
`suggestion.c` calls them yet.**

| File | Responsibility |
|---|---|
| `suggmodel.c/.h` | `sugg_entry_t` — one record type for every kind of suggestion (command, option, file, directory) |
| `dbversion.c/.h` | Schema version and the OK / MIGRATE / REBUILD compatibility policy |
| `datastore.c/.h` | Storage interface (insert/lookup/update/remove/exists) plus an in-memory backend |
| `suggdb.c/.h` | Command and option databases; owns the lifetime announcement hook and an observer list beside it |
| `suggcache.c/.h` | In-memory result cache: chained hash threaded through an intrusive LRU, with an eviction observer list |
| `pcache.c/.h` | Persistent on-disk cache: sharded by (kind, scope), versioned, checksummed, exclusive temporaries renamed into place, per-`$PATH` command shards |
| `prefixidx.c/.h` | Command/option/directory prefix indexes; sorted arrays yielding zero-copy ranges |
| `incremental.c/.h` | Change detection and targeted incremental updates across db/cache/index; a rescan owns only its own provider's records |
| `strpool.c/.h` | Interning for repeated strings (descriptions and owners) |
| `lazydesc.c/.h` | Deferred, once-only description resolution with negative memoization |
| `resultwin.c/.h` | Bounded selection of the visible window out of a large result set |
| `sugglayer.c/.h` | The layer's one setup point: brings every module above up in dependency order and down in reverse, backs out whole when one fails; the on-disk cache is optional. The integration's single entry point |

> **Zero callers is the intended state, not dead code.** The
> integration phase that connects these to `suggestion.c` has not been
> written. Verify it yourself: every module is in the archive
> (`ar t lib/readline/libreadline.a`) and **none of their symbols is in
> the `bash` binary** (`nm bash | grep -w sugg_cmddb_add` → nothing).
>
> Do not delete these modules, their public API, their `_ready()` /
> `_stats()` predicates, or their tests on the grounds that nothing
> calls them.

They *are* wired to each other — `strpool` ← `suggmodel` ← every other
layer — so they can be exercised and benchmarked today through their
suites.

### Software assistant

| File | Responsibility |
|---|---|
| `pkgmgr.c/.h` | All backend logic: package-manager detection, name resolution, command builders, third-party repo recipes, snap "download database". One spelling table (`pkg_spellings[]`) maps every name people type to the one name all three tables are keyed by; a download row names the package manager it needs, and `pkg_download_usable()` says whether it can run here. **Executes nothing** — every function returns a string. |
| `builtins/pkg.def` | The builtin wrapper. It has no `$BUILTIN` stanza, so `pkg` is not in the static builtin table: `pkg_register_builtin()` adds it at the first interactive prompt, the way `enable -f` adds a loadable builtin, and only when no command on `$PATH`, function, alias or builtin is called `pkg`. Argument parsing (`-y`, `-n`), printing the resolved command, the confirmation prompt, and dispatch. The **only** place a command is run: each runs as `/bin/sh -c CMD` in its own process, handed to the executor already split and unexpanded with function lookup off, as the `command` builtin does, so the caller's aliases and functions never apply. A dry run (`-n`) runs nothing at all, probes included; probes run with `errexit` and the `ERR` trap suspended, as the condition of an `if` would. |

### Documentation, tests and CI

| Path | Purpose |
|---|---|
| `README.INTELLISENSE` | End-user feature documentation. |
| `README.md` | The repository's landing page: both features, briefly. |
| `OLD_CHAT_CONTEXT.md` | Detailed change log and rationale for work done in early sessions. Read it before large changes; it records *why* several non-obvious decisions were made. |
| `INSTALL.txt` | Short build note. |
| `tests/intellisense/` | The feature's own test suite (see Testing). |
| `tests/` | Upstream Bash regression suite, untouched. |
| `.github/workflows/intellisense.yml` | CI: builds a clean checkout and runs `tests/intellisense/run.sh` on every push and pull request. |

---

## Features (verified present in the source)

* **Live command suggestions** while typing, no TAB needed
  (`command_items` in `suggprov.c`), for the command under the cursor — after a
  pipe, `;`, `&&`, `$(`, an assignment or `sudo` as much as at the start
  of the line. Nothing is offered inside quotes, comments, arithmetic or
  `${…}`. Programs on `$PATH` are offered with the shell's own names as
  they stand at each prompt: enabled builtins, reserved words, aliases
  and functions — not functions named `_like_this`, helpers by
  convention. A function defined at one prompt is offered at the next;
  one unset, or a builtin disabled with `enable -n`, is not.
* **Directory completion** after commands declaring `SUGG_ARG_DIR`;
  `../` pinned first, hidden directories excluded, ranked by use.
  Options before the directory (`cd -P `) are passed over.
* **File completion** after commands declaring `SUGG_ARG_FILE`;
  directories first, then files.
* **Arguments read as the shell reads them** — a blank that is quoted
  or escaped is part of the argument, so `vim my\ f` offers `my file`
  and a quoted directory part (`cd "src"/my`) is followed. Such an
  argument is replaced whole and written back quoted as one word; one
  with `$`, a backtick, a glob character or an open quote gets no
  popup.
* **Cheat-sheet flag/subcommand hints** once the command word is
  complete; a flag is only offered if it also has a real description.
  Typing `-` after an unknown command offers the universal option set.
* **History suggestions** — session-only, promoted after more than
  `SUGG_HIST_MIN_USES` (3) uses, i.e. from the 4th use. A line is learnt
  only once the shell has put it in its history list, so `HISTCONTROL`,
  `HISTIGNORE` and `set +o history` are respected. Lines whose command
  word is not a known command are dropped so typos never resurface, and
  lines whose command declares `SUGG_ARG_DIR` (`cd DIR`, `pushd DIR`)
  are left to the directory popup after that command.
* **Popup descriptions** — one short line per suggestion, from curated
  tables plus family patterns, resolved once per candidate list before
  layout. A blank is correct for an unknown command; placeholder text is
  never invented.
* **Fuzzy search** — `cet`→cat, `mkdr`→mkdir, `chmdo`→chmod,
  `grpe`→grep, `pwsd`→passwd. Strictly a fallback tier: it only runs
  when fewer than `SUGG_FUZZY_MIN_EXACT` (5) exact prefix matches were
  found **and** the typed word is not itself a known command.
* **Keyboard navigation** — Up/Down move the highlight, which is
  **previewed inline** into the edit line; Right or RETURN accepts;
  RETURN again executes; ESC ESC (emacs mode) dismisses and restores
  what was typed; TAB hands over to readline completion. A bare ESC is
  never bound. A line recalled from the history — by the arrows, C-p,
  a search, M-<, operate-and-get-next, vi's `k`, anything that moves
  readline's history position — gets no popup, so Up keeps stepping
  back; SPC, BACKSPACE, emptying the line or running it ends that.
* **Composable bindings** — the key commands are named
  (`intellisense-next`, `intellisense-dismiss`, …) and can be bound in
  `~/.inputrc`. With no popup showing, each key runs whatever it was
  bound to before the engine bound it, user bindings and macros
  included.
* **Names are never trusted** — every displayed name goes through one
  escaping pass (control characters as `^X`, unprintable bytes as `?`),
  and accepted or previewed names are quoted as one shell word.
* **Context-aware chaining** — accepting a command that declares an
  argument type inserts the command *plus one space* and re-enters
  context detection, so selecting `cd` immediately opens the directory
  list. Nothing is executed.
* **Debounced suggestion generation** — the expensive path waits for
  typing to settle (`BASH_INTELLISENSE_DEBOUNCE_MS`, default 50 ms).
  Typed characters are never delayed, and keyboard macros are not
  debounced.
* **Ranking** — exact prefix, then session frequency, then recency, then
  a curated global popularity tier, then alphabetical. Every match is
  ranked, not a first batch: a command used often but late in the
  alphabet tops even a one-letter prefix. Every command a
  kept line runs counts as a use — `sudo`, `apt` and `grep` in
  `sudo apt update | grep x` — once, when the line runs: accepting a
  suggestion counts nothing. The directory given to a command declaring
  `SUGG_ARG_DIR` counts too, read as the shell reads the word
  (`cd 'my dir'` credits `my dir`, `cd -P x` credits `x`), but in a
  namespace of its own: a directory and a command that share a name
  never rank each other.
* **Plain-text popup** — the popup draws **no icons**; directories are
  marked by a trailing `/` and a text label.
* **Scrolling with a scrollbar** — at most `SUGG_POPUP_VISIBLE` (8) rows
  are shown; a one-column gutter at the right edge carries a thumb sized
  and positioned from the total match count, and the highlighted row is
  always kept in view. When everything fits, no gutter is drawn and the
  frame width is unchanged.
* **`pkg` builtin** — install/update/delete/info/download with distro
  detection, name resolution, vendor recipes, snap awareness, and a
  confirmation gate. Software missing from the configured repositories
  is installed from its download where that can run (a snap needs
  snapd; Chrome's `.deb` needs apt), and otherwise from the vendor's
  repository; `download` on a system its row cannot serve says so and
  runs nothing. `-n` is a true dry run; `-y` answers both `pkg`'s
  prompt and the package manager's. Every command runs exactly as
  printed, in `/bin/sh`: the user's aliases and functions do not apply.
  `pkg` exists at the interactive prompt only, and only when nothing
  else is called `pkg` — a command on `$PATH` (FreeBSD's package tool,
  Node's packager), a function or an alias keeps the name; scripts and
  `bash -c` never see it, nor do `enable -a`, `compgen -b` or `help`
  there. The aliases (`install`, `info`, …) are defined only when `pkg`
  was, and only for names nothing else claims.
* **External `ls`** — directory listing remains the system GNU Coreutils
  command selected through PATH; IntelliSense only suggests it and its
  curated flags.

### Environment variables

| Variable | Read in | Effect |
|---|---|---|
| `BASH_INTELLISENSE` | `suggestion.c` | `0`/`no`/`off` disables the popup entirely |
| `BASH_INTELLISENSE_DEBOUNCE_MS` | `suggestion.c` | Settle interval, default 50, `0` disables, max 1000 |
| `BASH_INTELLISENSE_FUZZY` | `fuzzy.c` | `0` disables typo matching |
| `BASH_INTELLISENSE_THEME` | `popup.c` | `box` / `flat`; default flat in UTF-8 locales, box otherwise |
| `BASH_PKG_ALIASES` | `bashline.c` | `0` suppresses the `install`/`update`/... aliases (independent of `BASH_INTELLISENSE`) |

---

## Build

Standard autotools flow. **The repository tracks sources only**: commit
`698dddc` stopped tracking the configure and make products, so a fresh
clone must be configured and built before anything else.

```sh
./configure          # see the terminfo note below first
make                 # builds ./bash
```

### ⚠️ Terminfo is load-bearing — check what configure found

configure must link readline against a library that can read the
terminal description. On a machine with no terminfo `-dev` symlink
(only the runtime `libtinfo.so.6`), a plain `./configure` falls back to
the bundled `lib/termcap/libtermcap.a` ("using gnutermcap"). That
library reads `/etc/termcap`, which usually does not exist, so `tgetent`
fails, readline takes its unknown-terminal branch and force-disables
bracketed paste (`_rl_enable_bracketed_paste = 0`, `terminal.c:678`).
Bash then never emits `ESC[?2004h`, the terminal never frames pastes,
and **every pasted newline becomes a real Enter — a multi-line paste
executes itself line by line.** Vanilla bash behaves identically when
given an unframed paste; the protection is entirely terminal-side.

* With `libncurses-dev` installed (as in CI), configure reports
  `using libtinfo`, or `using libtermcap` where `libtermcap.so` is a link
  to it. Either is fine.
* Without it, link against the runtime library through a local
  link-time symlink. The tracked `.termlib/libtinfo.so` exists for this:

```sh
mkdir -p .termlib
ln -sf /lib/x86_64-linux-gnu/libtinfo.so.6 .termlib/libtinfo.so
./configure LDFLAGS="-L$PWD/.termlib"      # -> "using libtinfo"
```

Only the symlink is needed at link time; the SONAME resolves to the
already-installed runtime library. `./config.status --recheck` replays
the stored `LDFLAGS`, so it is safe; a bare `./configure` on such a
machine is not. The pty suite checks the result: "paste: the first
prompt asks the terminal to frame pastes" fails on a gnutermcap build.

**After editing any `Makefile.in`, regenerate the matching Makefile:**

```sh
./config.status lib/readline/Makefile     # or Makefile, builtins/Makefile
```

Editing `Makefile.in` alone leaves the build using the stale *generated*
Makefile. The symptom is a confusing `undefined reference` at link time
for a file you know you added.

**After editing a `.def` file**, just `make` — the rule regenerates the
`.c` via `builtins/mkbuiltins`.

**When results look impossible, suspect stale objects:**

```sh
rm -f lib/readline/*.o lib/readline/libreadline.a bash && make
```

Build products are ignored by `.gitignore`. Never `git add` them.

---

## Testing

### IntelliSense suite (run this for any change to the feature)

```sh
sh tests/intellisense/run.sh
```

**Thirteen suites — fifteen runs, counting the two sanitizer passes —
1,404 assertions**, all must pass:

| Suite | Count | Covers |
|---|---|---|
| `integration_pty.py` | 189 | the live shell over a pseudo-terminal |
| `incremental_test.c` | 155 | change detection, targeting, consistency |
| `datalayer_test.c` | 149 | model, store, databases, versioning |
| `efficiency_test.c` | 132 | dedup, lazy resolution, bounded retrieval (+ sanitizer run) |
| `pcache_test.c` | 131 | on-disk storage, validation, atomic writes, file safety |
| `unit_bench.c` | 98 | matcher, dircache, stamps, LRU, ranking, fuzzy, descriptions, context, mounts |
| `suggcache_test.c` | 89 | `suggcache.c`: lookup, metadata, size, LRU eviction |
| `prefixidx_test.c` | 83 | command / option / directory indexes |
| `lifetime_test.c` | 75 | ownership, use-after-free, observers (+ sanitizer run) |
| `pkgmgr_test.c` | 45 | `pkg` backend command strings, quoting, sudo placement |
| `pkg_builtin_test.py` | 28 | the `pkg` builtin with stand-in package tools |
| `tables_lint.py` | 14 | the description tables' data |
| `upstream_diff.py` | 9 | every upstream file present, only the five of the graft changed |

`run.sh` builds every binary and fixture in one private `mktemp -d`
directory (exported as `$INTELLISENSE_TEST_TMP`), runs every suite even
after a failure, and ends with a summary; its exit status is non-zero if
anything failed. It re-runs the `lifetime` and `efficiency` suites under
**AddressSanitizer + UndefinedBehaviorSanitizer** where available:
without instrumentation a freed entry usually still returns plausible
bytes and those suites pass with the defect present.

`unit_bench.c` compiles the Phase-0 data modules standalone (no readline,
no terminal) with stub allocators that also do memory accounting, and
includes a 50,000-command benchmark asserting sub-millisecond lookups.
`integration_pty.py` drives the built `./bash` over a pseudo-terminal
with a small screen model (`vtscreen.py`) and asserts on what the
terminal shows as well as on the raw byte stream.

The suite has **one** shared source-file definition; do not reintroduce
per-suite link lists. The C suites likewise share one harness,
`tests/intellisense/harness.h`: `CHECK`, the tallies and the closing
report `run.sh` counts from, and the accounting allocator (`mem_live`,
`mem_peak`, `mem_calls`) that fails a suite for bytes still live at
the end. A suite of shell sources (`pkgmgr_test.c`) brings its own
`sh_xmalloc` and defines `HARNESS_OWN_ALLOCATOR`. Do not copy the
harness into a suite again: the copies had drifted apart.

Requires `python3` and a built `./bash`. The same run passes in CI on
`ubuntu-24.04`.

### Upstream Bash suite

```sh
cd tests && sh run-all           # full suite; forks many subshells
cd tests && sh arith.tests       # one area
```

### Manual checks

```sh
./bash --norc -i                 # never chsh, never touch /bin/bash
./bash -c 'echo $((6*7))'        # non-interactive must be unaffected
BASH_INTELLISENSE=0 ./bash -i    # kill switch
./bash -c 'type -t pkg; type -a ls' # no pkg in a script; ls is external
./bash --norc -i, then: type pkg   # pkg is a builtin at the prompt
```

### Writing tests for this project

* **Timing-sensitive tests must be run several times** before you trust
  them. The debounce tests are timing-based; verify over 3+ consecutive
  runs.
* **`Term.pump()` cannot be used to space keystrokes.** Its inner
  `select` has a 20 ms granularity, so a short pump really sleeps longer
  and "fast typing" lands on the debounce boundary. Sleep for the gap and
  drain non-blocking instead (see `type_spaced`).
* Popup redraws can be counted by counting frames: every frame begins
  with the `FRAME` sequence in `integration_pty.py` (index lines, cursor
  up, save cursor). The renderer sends no `ESC[6n`; a check asserts it.
* When a test fails after a behaviour change, work out whether the
  **test** or the **code** is wrong. Several tests have been correctly
  fixed rather than the code — for example, once arrow keys began
  previewing, tests that cleared the capture buffer *between* Down and
  RETURN were looking in the wrong frame.

---

## Development rules

1. **Prefer extending the isolated modules** over touching parser,
   execution or core shell files. If a change seems to need an edit
   outside the five modified files, stop and reconsider.
2. **Read `OLD_CHAT_CONTEXT.md`** before large changes. Several
   decisions look arbitrary until you know what failed previously.
3. **Data over code.** New commands go in tables (`cmd_arg_types[]`,
   `cmd_descs[]`, `families[]`, `popularity[]`, `cmd_flags[]`), not in
   new branches.
4. **Measure before and after** for anything on the keystroke path.
   Claims about performance in this project are backed by numbers; keep
   it that way.
5. **Never invent user-facing text.** A blank description is the correct
   output for a command nothing is known about. This rule is load-bearing
   for the descriptions tables, and `tables_lint.py` checks the data.
6. **Ranking and history are never persisted.** They are RAM only,
   session scoped, gone on exit. This was an explicit decision and it
   still holds.

   The one exception is `pcache.c`, the persistent suggestion cache,
   which writes discovered commands and option descriptions under
   `$XDG_CACHE_HOME/bash-intellisense` so they survive a restart. It is
   an exception on stated terms: it is never the source of truth, every
   byte in it can be rebuilt from the providers, it is validated on
   load against a schema version, a source identity and a checksum, a
   damaged shard is deleted rather than repaired (an intact one written
   for another `$PATH`, binary or build is left alone), every write goes
   to its own exclusive temporary file and is renamed into place, the
   directory is used only if it is a real directory owned by the user
   and writable by nobody else, and it is created lazily on first write
   so startup performs no I/O. A failure anywhere in the layer degrades
   to "not cached". Nothing about a user's typing or ranking is written;
   a lost cache costs a rebuild and nothing else.
7. **Never spawn a subprocess during redraw.** This caused a long-running
   terminal-corruption bug. The curated tables exist precisely so the
   redraw path needs no external process. This is also why `lazydesc.c`
   splits its two entry points: `sugg_lazy_peek` answers only from what
   is already stored and **never** resolves, forks or blocks — it is the
   one a drawing path may call — while `sugg_lazy_resolve` may invoke a
   resolver and belongs outside redisplay entirely.
8. **Never touch `/bin/bash`**, never run `chsh`, never make this build
   the login shell. Use `./bash --norc -i` on demand.
9. Keep the conservative C89/C90 dialect and `config.h` feature tests
   used throughout, and match the surrounding brace/indent style.

## Code modification rules

* **Understand the existing code before changing it.** Read the file, not
  just the function.
* **Search for definitions and all callers before changing a function**
  (`grep -rn "name" --include=*.c --include=*.h .`). Several functions in
  this tree are defined but unreachable; confirm which before relying on
  behaviour.
* **Preserve existing Bash functionality.** Non-interactive behaviour must
  stay byte-for-byte identical.
* **Make the smallest change that works.** Do not rewrite a working
  section to change one line.
* **Reuse existing mechanisms.** Readline bindings, the trie, the LRU
  cache, the ranking comparator and the icon classes already exist —
  extend them rather than adding parallel machinery.
* **Keep changes compatible with the architecture**: layout stays
  separate from rendering; `pkgmgr.c` builds strings and `pkg.def`
  executes them; providers are selected by argument *type*, not by name.
* **Remove debugging instrumentation before finishing.** If you add
  temporary tracing, delete it and rebuild clean.

---

## Terminal and readline safety

This project intercepts interactive input, so mistakes here are
user-visible and hard to recover from.

* **Redisplay hook**: `sugg_redisplay_hook` runs *after*
  `orig_redisplay`. Never do work there that must happen before the line
  is painted, and always clear `in_hook` on every return path.
* **Never delay input.** Any waiting must happen only when there is no
  input to process, and only after the line has been repainted.
* **`_rl_input_available()` is not a poll.** It waits up to
  `_keyboard_input_timeout` (100 ms by default) because it exists to
  disambiguate escape sequences. Using it as a pending-input test once
  tripled the debounce interval. `debounce_defer_p()` checks
  `rl_pending_input`, `_rl_pushed_input_available()` (readline's
  pushback queue, which `select` cannot see) and `_rl_input_queued(0)`,
  then waits with its own `select()` timeout.
* **The renderer never queries the terminal.** It used to send a DSR
  (`ESC[6n`) per frame and wait for the reply, which cost a round trip
  per frame and could type a late reply into the line. Frames are now
  placed relative to the rows readline itself drew. Do not reintroduce a
  terminal query.
* **Escape sequences**: emit plain VT100/ECMA-48 only, one `write(2)` per
  frame, and always restore the cursor to the edit line afterwards.
  Anything taken from the file system or the user goes through the
  renderer's escaping pass before it is written.
* **Popup rendering**: the frame must be a clean rectangle — one width for
  every row, never exceeding the terminal. Erase stale rows when the frame
  moves or shrinks. The popup is erased from readline's terminal teardown
  (`sugg_deprep_hook`), which runs however a line ends — RETURN, Ctrl+C,
  C-o — so a command's output never lands on top of stale rows.
* **Key bindings must fall through.** Every binding installed by
  `bind_keys()` runs, when no popup is visible, whatever the key was
  bound to before — the stock function, or the user's own inputrc
  function or macro, with its numeric argument. Breaking a fall-through
  breaks the shell for everyone.
* **A bare ESC is never bound.** In emacs mode it is the Meta prefix; in
  vi mode it leaves insert mode. Only ESC ESC is bound, in emacs mode.
* **Ctrl+C / Ctrl+D / Ctrl+L are not bound and must stay unbound.**
  Interrupt, EOF and clear-screen belong to readline and the shell.
  If a future change needs them, clear the popup first and delegate.
* **Arrow keys** must remain usable for history when no popup is showing;
  history browsing must not summon the popup (`hist_browsing`). Browsing
  is recognised by readline's history position moving
  (`where_history()`), not by which key moved it.
* **The terminal's special characters are readline's.** With
  `bind-tty-special-chars` on (the default), readline binds the erase,
  kill, word-erase and literal-next characters afresh at every prompt,
  over anything the engine bound at startup — so the engine's binding of
  DEL, the usual erase character, never runs. Recognise such a key by
  the command it ran (`rl_last_func`), as the redisplay hook does for
  BACKSPACE.
* **Backspace and delete** must edit at full speed; only the suggestion
  refresh may lag.
* **Blocked states**: do nothing while `RL_STATE_DONE`, `ISEARCH`,
  `NSEARCH`, `NUMERICARG`, `MACRODEF`, `VIMOTION` or `COMPLETING` is set
  (`blocked_state_p`).
* **History**: read the in-memory list only; never touch the history file,
  and never suggest entries loaded from it. Learn a line only once the
  shell has kept it (`history_settle`).

---

## Text quality

All user-visible text, comments and documentation must be checked for
**spelling, grammar, clarity and consistency** before you finish.

* Descriptions are short imperative phrases, capitalised, no trailing
  period ("List files", "Change directory").
* Keep the existing comment voice: explain *why*, not *what*, and record
  the failure a non-obvious decision prevents.
* Match the existing spelling convention in a file rather than mixing
  British and American forms.
* Never introduce a typo into a table of 2000+ curated strings — they are
  user-facing.
* If you change behaviour, update `README.INTELLISENSE` and this file in
  the same session.

---

## Known issues (found by inspection, deliberately not fixed)

These are recorded so future sessions do not rediscover them or trust
stale text.

1. **`OLD_CHAT_CONTEXT.md` is a transcript, not an inventory.** Every
   line is prefixed `[CHAT]`, marking it as what a prior conversation
   *said*. Its module table still lists `cheats.c/.h`, which no longer
   exists. Read it for rationale; do not read it as current state, and
   do not rewrite it — editing a transcript falsifies the record.
2. **The unwired modules still need their integration design.** Two
   decisions are open: every database add is mirrored into a live
   prefix index's sorted array with a `memmove`, so reloading n records
   into a live index costs O(n²) and a reload protocol is needed; and
   `pcache.c` and `lazydesc.c` need a point outside
   redisplay — between commands — at which to write and resolve.
   `pcache.c` also accepts lost updates: when two shells save the same
   shard, the later rename wins.
