# CLAUDE.md

Guidance for Claude Code (claude.ai/code) working in this repository.

This file describes the project **as it actually is on disk**. Every claim
here was checked against the source. If you change behaviour, update this
file in the same session.

---

## Project overview

This is **GNU Bash 5.3 source** with two custom features grafted on.
The base commit is `005ba84 "BASE: Bash 5.3 project"`, which already
contained the whole Phase-0 feature; everything after it was added in
later sessions.

1. **Bash IntelliSense** — a VS-Code-style live suggestion popup for the
   interactive line editor. It appears *while you type*, with no TAB
   press: command completion, directory and file completion, cheat-sheet
   flag hints, history suggestions, one-line descriptions, typo-tolerant
   fuzzy matching, keyboard navigation with inline preview, and debounced
   redraws.
2. **`pkg` builtin** — a cross-distro software-management assistant
   (`pkg install|update|delete|info|download <name>`) that detects the
   system package manager and resolves everyday names ("google chrome")
   to real package names. A companion **`lsi`** builtin is an
   icon/colour-aware `ls`.

The overriding design constraint: **non-interactive Bash must stay
byte-for-byte compatible with upstream.** Both features are inert in
scripts, pipes and `bash -c`, and both self-disable cleanly.

Only **four** upstream tracked files differ from vanilla. Everything else
is net-new files. To see exactly what was grafted on:

```sh
git diff -- bashline.c Makefile.in builtins/Makefile.in lib/readline/Makefile.in
```

---

## Architecture

### How a keystroke flows

```
key press
  → readline processes it (insert / delete / move — untouched)
  → readline repaints the edit line  ← the user's character is on screen HERE
  → rl_redisplay_function hook = sugg_redisplay_hook()   [suggestion.c]
      ├─ bail out: recursion, feature off, popup unusable, RL_STATE_DONE,
      │            isearch, completion, history browsing, suppressed state
      ├─ build a "point:line" signature of the edit state
      ├─ signature unchanged → cheap repaint with the current highlight
      └─ signature changed  → debounce_defer_p()
            ├─ input already queued or arrives within the settle window
            │     → return, leaving the request outstanding for the next redisplay
            └─ settled → compute_items() → sugg_popup_draw()
```

`compute_items()` picks exactly one mode from the line and cursor:

| Mode | Trigger | Provider |
|---|---|---|
| `SUGG_MODE_CMD` | cursor inside the first word | `matcher.c` trie + `histmatch.c` + `fuzzy.c` |
| `SUGG_MODE_CD` | first word declares `SUGG_ARG_DIR` (e.g. `cd`) | `cache.c` directory listing |
| `SUGG_MODE_FILE` | first word declares `SUGG_ARG_FILE` (e.g. `vim`) | `cache.c` + `fileicons.c` |
| `SUGG_MODE_ARG` | command word complete, other cases | `descriptions.c` flag tables |

What a command "expects" is **data, not code**: the `cmd_arg_types[]`
table in `suggestion.c` maps a command name to `SUGG_ARG_DIR` /
`SUGG_ARG_FILE` / `SUGG_ARG_NONE`. Everything downstream switches on the
*type*, never the name. Adding a command means adding a table row.

### Integration points into unmodified code

Deliberately tiny:

* `bashline.c` `initialize_readline()` calls `sugg_initialize()`, then
  registers builtin names and reserved words with the matcher and
  predefines the convenience aliases. **This is the only touch point in
  the shell core.** The parser, command execution and shell semantics are
  untouched.
* Three `Makefile.in` files add the new object files to existing lists.

Everything else lives in new files under `lib/readline/`, plus
`pkgmgr.c`/`pkgmgr.h` and two `builtins/*.def` files.

---

## Important files

### The four modified upstream files — treat with care

| File | What was added |
|---|---|
| `bashline.c` | `#include <readline/suggestion.h>`; a ~66-line block in `initialize_readline()`: `sugg_initialize()`, matcher seeding, `ls=lsi` alias, `pkg` aliases |
| `lib/readline/Makefile.in` | New sources/headers/objects (`SUGGOBJ`) and their dependency rules |
| `Makefile.in` | `pkgmgr.c`/`pkgmgr.o`; readline source/object lists |
| `builtins/Makefile.in` | `pkg.def` and `lsi.def` wiring |

### IntelliSense modules — ACTIVE (in the live keystroke path)

All new, all flat in `lib/readline/`.  These nine are the ones
`suggestion.c`/`popup.c` actually call.


| File | Responsibility |
|---|---|
| `suggestion.c/.h` | Engine and readline glue. Redisplay hook, the four modes, context detection, `cmd_arg_types[]`, key bindings, accept/preview logic, debounce. The biggest and most central file. |
| `matcher.c/.h` | Trie over every `$PATH` executable plus registered builtins/keywords. Slab-allocated, rebuilt only when `$PATH` changes. Also `sugg_matcher_foreach()`, a non-allocating enumerator used by fuzzy search. |
| `cache.c/.h` | mtime-validated directory listing cache, and a generation-checked LRU of complete query results. |
| `histmatch.c/.h` | Promoted command lines from the engine's own session table in `ranking.c`, not the shell's history list. Session-only. |
| `ranking.c/.h` | Per-session frequency/recency tables (RAM only). Comparator: exact prefix → frequency → recency → global popularity → alphabetical. |
| `popup.c/.h` | Renderer. Plain VT100/ECMA-48 escapes, one `write(2)` per frame, cursor position via a DSR (`ESC[6n`) round trip. Contains the layout calculator (`compute_flat_layout`) kept separate from row rendering. |
| `descriptions.c/.h` | The large data file (2504 table rows): curated command descriptions, 61 tool-family fallback patterns, a global popularity tier table, and per-command flag/subcommand tables with descriptions. |
| `fileicons.c/.h` | Extension/filename → icon class. Used by `lsi` (and by file-mode classification). |
| `fuzzy.c/.h` | Typo-tolerant matching: optimal string alignment distance (Levenshtein **plus adjacent transposition**) with early cutoff, scored against popularity. |

### IntelliSense modules — UNWIRED (built, tested, not connected)

Eleven further modules exist under `lib/readline/`.  They are compiled
into `libreadline.a` and each has its own test suite, but **nothing in
`suggestion.c` calls them yet.**

| File | Responsibility |
|---|---|
| `suggmodel.c/.h` | `sugg_entry_t` — one record type for every kind of suggestion (command, option, file, directory) |
| `dbversion.c/.h` | Schema version and the OK / MIGRATE / REBUILD compatibility policy |
| `datastore.c/.h` | Storage interface (insert/lookup/update/remove/exists) plus an in-memory backend |
| `suggdb.c/.h` | Command and option databases; owns the lifetime announcement hook |
| `suggcache.c/.h` | In-memory result cache: chained hash threaded through an intrusive LRU |
| `pcache.c/.h` | Persistent on-disk cache: sharded by (kind, scope), versioned, checksummed, atomic writes |
| `prefixidx.c/.h` | Command/option/directory prefix indexes; sorted arrays yielding zero-copy ranges |
| `incremental.c/.h` | Change detection and targeted incremental updates across db/cache/index |
| `strpool.c/.h` | Interning for repeated strings (descriptions and owners) |
| `lazydesc.c/.h` | Deferred, once-only description resolution with negative memoization |
| `resultwin.c/.h` | Bounded selection of the visible window out of a large result set |

> **Zero callers is the intended state, not dead code.**  The
> integration phase that connects these to `suggestion.c` has not been
> written.  Verify it yourself: every module is in the archive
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
| `pkgmgr.c/.h` | All backend logic: package-manager detection, name resolution, command builders, third-party repo recipes, snap "download database". **Executes nothing** — every function returns a string. |
| `builtins/pkg.def` | The builtin wrapper: argument parsing (`-y`, `-n`), printing the resolved command, the confirmation prompt, and dispatch. The **only** place a command is run, via `parse_and_execute()`. |
| `builtins/lsi.def` | Icon/colour-aware `ls`. Emits escapes only when `isatty(1)`. |

### Documentation and tests

| Path | Purpose |
|---|---|
| `README.INTELLISENSE` | End-user feature documentation. **Currently stale — see Known issues.** |
| `OLD_CHAT_CONTEXT.md` | Detailed change log and rationale for work done across sessions. Read it before large changes; it records *why* several non-obvious decisions were made. |
| `INSTALL.txt` | Short install note. |
| `tests/intellisense/` | The feature's own test suite (see Testing). |
| `tests/` | Upstream Bash regression suite, untouched. |

---

## Features (verified present in the source)

* **Live command suggestions** while typing, no TAB needed
  (`compute_command_items`).
* **Directory completion** after commands declaring `SUGG_ARG_DIR`;
  `../` pinned first, hidden directories excluded, ranked by use.
* **File completion** after commands declaring `SUGG_ARG_FILE`;
  directories first, then files.
* **Cheat-sheet flag/subcommand hints** once the command word is
  complete; a flag is only offered if it also has a real description.
  Typing `-` after an unknown command offers the universal option set.
* **History suggestions** — session-only, promoted after more than
  `SUGG_HIST_MIN_USES` (3) uses, i.e. from the 4th use; lines whose
  command word is not a known command are dropped so typos never
  resurface.
* **Popup descriptions** — one short line per suggestion, from curated
  tables plus family patterns. A blank is correct for an unknown
  command; placeholder text is never invented.
* **Fuzzy search** — `cet`→cat, `mkdr`→mkdir, `chmdo`→chmod,
  `grpe`→grep, `pwsd`→passwd. Strictly a fallback tier: it only runs
  when fewer than `SUGG_FUZZY_MIN_EXACT` (5) exact prefix matches were
  found **and** the typed word is not itself a known command.
* **Keyboard navigation** — Up/Down move the highlight, which is
  **previewed inline** into the edit line; Right or RETURN accepts;
  RETURN again executes; ESC ESC dismisses and restores what was typed;
  TAB hands over to normal readline completion.
* **Context-aware chaining** — accepting a command that declares an
  argument type inserts the command *plus one space* and re-enters
  context detection, so selecting `cd` immediately opens the directory
  list. Nothing is executed.
* **Debounced suggestion generation** — the expensive path waits for
  typing to settle (`BASH_INTELLISENSE_DEBOUNCE_MS`, default 50 ms).
  Typed characters are never delayed.
* **Ranking** — exact prefix, then session frequency, then recency, then
  a curated global popularity tier, then alphabetical.
* **Plain-text popup** — the popup draws **no icons**; directories are
  marked by a trailing `/` and a text label. `lsi` keeps the full icon
  set.
* **Scrolling with a scrollbar** — at most `SUGG_POPUP_VISIBLE` (8) rows
  are shown; a one-column gutter at the right edge carries a thumb sized
  and positioned from the total match count, and the highlighted row is
  always kept in view. When everything fits, no gutter is drawn and the
  frame width is unchanged.
* **`pkg` builtin** — install/update/delete/info/download with
  distro detection, name resolution, vendor recipes, snap awareness, and
  a confirmation gate.
* **`lsi` builtin** — icon and colour aware listing, plain when piped.

### Environment variables

| Variable | Read in | Effect |
|---|---|---|
| `BASH_INTELLISENSE` | `suggestion.c` | `0`/`no`/`off` disables the popup entirely |
| `BASH_INTELLISENSE_DEBOUNCE_MS` | `suggestion.c` | Settle interval, default 50, `0` disables, max 1000 |
| `BASH_INTELLISENSE_FUZZY` | `fuzzy.c` | `0` disables typo matching |
| `BASH_INTELLISENSE_ICONS` | `popup.c` | `nerd` (default) / `emoji` / `fa` — affects `lsi` only, the popup is plain text |
| `BASH_INTELLISENSE_THEME` | `popup.c` | `box` for the bordered popup; default is the flat menu |
| `BASH_INTELLISENSE_ICON_COLOR` | `builtins/lsi.def` | 256-colour index, or `type` |
| `BASH_INTELLISENSE_LS` | `bashline.c` | `0` suppresses the `ls=lsi` alias |
| `BASH_PKG_ALIASES` | `bashline.c` | `0` suppresses the `install`/`update`/... aliases |

---

## Build

Standard autotools flow.  This checkout **is configured and built**
(verified 2026-08-16): `config.status`, the generated `Makefile`s,
`config.h`, `./bash` and `lib/readline/libreadline.a` all exist, and
`.termlib/libtinfo.so` is in place.

```sh
make                 # builds ./bash
```

### ⚠️ The terminfo link is load-bearing — do not reconfigure without it

This machine has no `-dev` symlink for the terminfo library (only the
runtime `libtinfo.so.6`), so a plain `./configure` falls back to the
bundled `lib/termcap/libtermcap.a` ("using gnutermcap").  That library
reads `/etc/termcap`, which does not exist here, so `tgetent` fails,
readline takes its unknown-terminal branch and force-disables bracketed
paste (`_rl_enable_bracketed_paste = 0`, `terminal.c:678`).  Bash then
never emits `ESC[?2004h`, the terminal never frames pastes, and **every
pasted newline becomes a real Enter — a multi-line paste executes
itself line by line.**  Vanilla bash behaves identically when given an
unframed paste; the protection is entirely terminal-side.

The build therefore links against the system terminfo via a local
link-time symlink:

```sh
mkdir -p .termlib
ln -sf /lib/x86_64-linux-gnu/libtinfo.so.6 .termlib/libtinfo.so
./configure LDFLAGS="-L$PWD/.termlib"      # -> "using libtinfo"
```

Only the symlink is needed at link time; the SONAME resolves to the
already-installed runtime library, so nothing extra is required to run.

* `./config.status --recheck` is **safe** — it replays the stored
  `LDFLAGS`.
* A bare `./configure` is **not** — it silently reintroduces the paste
  bug.  Verify with:

```sh
./bash -i    # should emit ESC[?2004h at the first prompt
```

The clean alternative is `sudo apt install libncurses-dev`, after which
a plain `./configure` finds `-ltinfo` on its own.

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

`.o` files, generated `Makefile`s, `config.h`, `config.status` and
similar artefacts are untracked cruft in this tree. Don't clean them up
and don't `git add` them.

---

## Testing

### IntelliSense suite (run this for any change to the feature)

```sh
sh tests/intellisense/run.sh
```

**Eleven suites, 1,105 assertions**, all must pass:

| Suite | Count | Covers |
|---|---|---|
| `datalayer_test.c` | 149 | model, store, databases, versioning |
| `incremental_test.c` | 140 | change detection, targeting, consistency |
| `efficiency_test.c` | 130 | dedup, lazy resolution, bounded retrieval |
| `integration_pty.py` | 120 | the live shell over a pseudo-terminal |
| `pcache_test.c` | 101 | on-disk storage, validation, atomic writes |
| `cache_test.c` | 89 | lookup, metadata, size, LRU eviction |
| `prefixidx_test.c` | 83 | command / option / directory indexes |
| `lifetime_test.c` | 60 | ownership, use-after-free |
| `unit_bench.c` | 43 | matcher, dircache, LRU, ranking, fuzzy |

`unit_bench.c` compiles the Phase-0 data modules standalone (no readline,
no terminal) with stub allocators that also do memory accounting, and
includes a 50,000-command benchmark asserting sub-millisecond lookups.
`integration_pty.py` drives the built `./bash` over a pseudo-terminal,
emulating just enough VT100 to satisfy the renderer (it answers `ESC[6n`
with a synthetic `ESC[row;colR`) and asserting on the raw byte stream.

`run.sh` additionally re-runs the `lifetime` and `efficiency` suites
under **AddressSanitizer + UndefinedBehaviorSanitizer** where available:
without instrumentation a freed entry usually still returns plausible
bytes and those suites pass with the defect present.

The suite has **one** shared source-file definition; do not reintroduce
per-suite link lists.

Requires `python3` and a built `./bash`.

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
./bash -ic 'type pkg; type lsi'  # both must report "shell builtin"
```

### Writing tests for this project

* **Timing-sensitive tests must be run several times** before you trust
  them. The debounce tests are timing-based; verify over 3+ consecutive
  runs.
* **`Term.pump()` cannot be used to space keystrokes.** Its inner
  `select` has a 50 ms granularity, so `pump(0.008)` really sleeps up to
  50 ms and "fast typing" lands exactly on the debounce boundary. Sleep
  for the gap and drain non-blocking instead (see `type_spaced`).
* Popup redraws can be counted by counting DSR probes (`\x1b[6n`), since
  every draw begins with one.
* When a test fails after a behaviour change, work out whether the
  **test** or the **code** is wrong. Several tests have been correctly
  fixed rather than the code — for example, once arrow keys began
  previewing, tests that cleared the capture buffer *between* Down and
  RETURN were looking in the wrong frame.

---

## Development rules

1. **Prefer extending the isolated modules** over touching parser,
   execution or core shell files. If a change seems to need an edit
   outside the four modified files, stop and reconsider.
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
   for the descriptions tables.
6. **Ranking and history are never persisted.** They are RAM only,
   session scoped, gone on exit. This was an explicit decision and it
   still holds.

   The one exception is `pcache.c`, the persistent suggestion cache,
   which writes discovered commands and option descriptions under
   `$XDG_CACHE_HOME/bash-intellisense` so they survive a restart. It is
   an exception on stated terms: it is never the source of truth, every
   byte in it can be rebuilt from the providers, it is validated on
   load against a schema version, a source identity and a checksum, and
   anything that fails validation is deleted rather than repaired.
   Writes are atomic (temporary file plus `rename`), the directory is
   created lazily on first write so startup performs no I/O, and a
   failure anywhere in the layer degrades to "not cached". Nothing
   about a user's typing or ranking is written; a lost cache costs a
   rebuild and nothing else.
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
  cache, the ranking comparator and the icon tables already exist —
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
  disambiguate escape sequences. Using it as a pending-input test
  silently tripled the debounce interval. Use a `select()` with your own
  timeout; use `_rl_pushed_input_available()` (a plain index comparison)
  for readline's pushback queue, which `select` cannot see.
* **Cursor position** comes from a DSR round trip. A terminal that does
  not answer must degrade gracefully: the renderer tolerates
  `DSR_MAX_FAILURES` (3) consecutive failures before disabling the popup
  for the session. Do not make a single timeout fatal.
* **Escape sequences**: emit plain VT100/ECMA-48 only, one `write(2)` per
  frame, and always restore the cursor to the edit line afterwards. Bytes
  read while waiting for a DSR reply must be pushed back with
  `rl_stuff_char` so no keystroke is lost.
* **Popup rendering**: the frame must be a clean rectangle — one width for
  every row, never exceeding the terminal. Erase stale rows when the frame
  moves or shrinks, and clear the popup *before* a command executes or its
  output lands on top of stale rows.
* **Key bindings must fall through.** Every binding installed by
  `bind_keys()` calls the stock readline function when no popup is
  visible: arrows → history/cursor movement, TAB → `rl_complete`,
  RETURN → execute, SPC → `rl_insert`, Backspace → `rl_rubout`.
  Breaking a fall-through breaks the shell for everyone.
* **Ctrl+C / Ctrl+D / Ctrl+L are not bound and must stay unbound.**
  Interrupt, EOF and clear-screen belong to readline and the shell.
  If a future change needs them, clear the popup first and delegate.
* **Arrow keys** must remain usable for history when no popup is showing;
  history browsing must not summon the popup (`hist_browsing`).
* **Backspace and delete** must edit at full speed; only the suggestion
  refresh may lag.
* **Blocked states**: do nothing while `RL_STATE_DONE`, `ISEARCH`,
  `NSEARCH`, `NUMERICARG`, `MACRODEF`, `VIMOTION` or `COMPLETING` is set
  (`blocked_state_p`).
* **History**: read the in-memory list only; never touch the history file,
  and never suggest entries loaded from it.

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

0. **Build artifacts are committed.** Commit `7ec2c1c` swept ~243 of
   them into git — `bash`, `libreadline.a`, `*.o`, generated Makefiles,
   `config.log`.  Every rebuild therefore shows a dozen binaries as
   modified and `git status` is permanently noisy.  Do not `git add`
   more of them, and do not clean them up unasked: removing them is a
   destructive operation on the owner's commits.
3. **`OLD_CHAT_CONTEXT.md` is a transcript, not an inventory.** Every
   line is prefixed `[CHAT]`, marking it as what a prior conversation
   *said*.  Its module table still lists `cheats.c/.h`, which no longer
   exists.  Read it for rationale; do not read it as current state, and
   do not rewrite it — editing a transcript falsifies the record.
4. **`SUGG_HIST_MIN_USES` comment is imprecise.** The constant is `3` and
   the comment says "appear only after this many uses", but the test is
   `freq <= min_uses → skip`, so a line appears from its **4th** use. The
   behaviour is intended and covered by tests; only the wording is off.
5. **Top-level `Makefile.in` dependency lists are incomplete.**
   `descriptions.c` and `fuzzy.c` are missing from `READLINE_SOURCE`.
   All eleven Phase 2–7 modules *are* listed; only those two Phase-0
   files are not.  `SUGGOBJ` in `lib/readline/Makefile.in` is what
   actually compiles, and the top level reaches `libreadline.a` through
   `$(LIBDEP)`, so nothing breaks — it affects `make dist` / `make tags`
   only.  A consistency defect, not a breakage.
6. **Popup width can grow while scrolling, in principle.** Descriptions
   are resolved lazily for the visible window only, so `desc_col` reflects
   what has been resolved so far. Not reproduced in testing across five
   prefixes; resolving all 128 candidates up front would cost a linear
   scan of the description table per keystroke, so it was left alone.
