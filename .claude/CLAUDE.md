# .claude/CLAUDE.md — Operating Manual

Working agreement for Claude Code in this repository.

The root [CLAUDE.md](../CLAUDE.md) is the **architecture reference** — what
the feature is and why. This file is the **operating manual** — how to
bootstrap, change, verify and not break it.

Every factual claim here was checked against the working tree on
**2026-08-15** and carries a `file:line` anchor. Anchors rot. If one does
not resolve, re-verify before trusting the sentence around it, and fix the
anchor in the same session.

> **Read this first:** the root `CLAUDE.md` describes a **later, different
> state** of this project than the one checked out here. See
> [§1 Ground truth](#1-ground-truth) and [MEMORY.md](MEMORY.md). Trusting it
> blindly will send you looking for files that do not exist.

---

## 1. Ground truth

State of this checkout, verified 2026-08-15.

| Fact | Value |
|---|---|
| Branch | `dev-bhuvanesh` (the only branch; no remotes) |
| History | one commit — `005ba84 BASE: Bash 5.3 project` |
| Working tree | clean — every custom file is committed |
| Base | GNU Bash 5.3 upstream |
| Configured? | **No.** No `config.status`, no `Makefile`, no `config.h` |
| Built? | **No.** `./bash` does not exist |
| `.termlib/` | exists but **empty** — the load-bearing symlink is missing |

### Where the code actually lives

The ten IntelliSense modules are **flat in `lib/readline/`**:

```
suggestion  matcher  cache  ranking  popup
histmatch   cheats   descriptions  fileicons  fuzzy
```

`lib/readline/intellisense/` exists but is **empty**. Do not put new sources
there, and do not "restore" files into it — the build does not look there.
`SUGGOBJ` ([lib/readline/Makefile.in:110](../lib/readline/Makefile.in#L110))
lists exactly those ten objects, flat.

### Where root CLAUDE.md diverges from this tree

These are not nitpicks — each one will waste a session if you trust it.

| Root CLAUDE.md claims | This tree actually has |
|---|---|
| Modules under `lib/readline/intellisense/` | Flat in `lib/readline/`; the subdir is empty |
| Branch `intellisense`, 3 commits | Branch `dev-bhuvanesh`, 1 commit |
| `sysprov.c/.h` provides `SUGG_MODE_LIST` | **No `sysprov.c` at all.** No `SUGG_MODE_LIST` |
| 5 suggestion modes | 4 — `CMD`, `CD`, `ARG`, `FILE` ([suggestion.c:77-81](../lib/readline/suggestion.c#L77-L81)) |
| `SUGG_ARG_FILE_ONLY` for `cat`/`less`/… | 3 arg types only: `NONE`, `DIR`, `FILE` ([suggestion.c:380-382](../lib/readline/suggestion.c#L380-L382)). `cat` is plain `SUGG_ARG_FILE` |
| `cmd_flag_types[]`, `cmd_sub_types[]`, `context_arg_type()` | Not present. Only `cmd_arg_types[]` ([suggestion.c:391](../lib/readline/suggestion.c#L391)) + `sugg_arg_type()` ([suggestion.c:416](../lib/readline/suggestion.c#L416)) |
| "This checkout is already configured" | It is not. See [§3](#3-bootstrap) |

**Rule:** when the two documents conflict, **the tree wins**, then this
file, then root `CLAUDE.md`. Record any new divergence you find in
[MEMORY.md](MEMORY.md) rather than re-deriving it next session.

---

## 2. Hard invariants

Non-negotiable. Violating any of these is a defect regardless of what else
the change achieves. Check every one before declaring work done.

1. **Non-interactive Bash stays byte-for-byte upstream.** Scripts, pipes and
   `bash -c` must be unaffected. `./bash -c 'echo $((6*7))'` → `42`, nothing
   else on stdout or stderr.
2. **No subprocess during redraw.** Ever. Not `ps`, `git`, `systemctl`,
   `whatis`, `apt`. This caused a long-lived terminal-corruption bug. The
   curated tables in `descriptions.c` exist precisely so the redraw path
   needs no external process.
3. **Ranking and history are never persisted.** They are RAM-only,
   session-scoped, gone on exit. Deliberate, and still true.
   The persistent suggestion cache (`pcache.c`) is the one thing that
   writes to disk, on stated terms — see [§8.6](#8-known-dead-ends).
4. **Never touch `/bin/bash`. Never run `chsh`.** Never make this build a
   login shell. Test with `./bash --norc -i`.
5. **Key bindings must fall through.** With no popup visible, every bound
   key calls its stock readline function: arrows → history/movement,
   TAB → `rl_complete`, RETURN → accept-line, SPC → `rl_insert`,
   Backspace → `rl_rubout`. Breaking a fall-through breaks the shell.
6. **Ctrl+C / Ctrl+D / Ctrl+L stay unbound.** Interrupt, EOF and
   clear-screen belong to readline and the shell.
7. **Input is never delayed.** Waiting happens only when no input is
   pending, and only after the line has been repainted.
8. **`in_hook` is cleared on every return path** of the redisplay hook.
9. **Never invent user-facing text.** A blank description is the correct
   output for an unknown command. This rule is load-bearing for a table of
   ~2504 curated rows ([descriptions.c](../lib/readline/descriptions.c)).
10. **C89/C90 dialect, `config.h` feature tests, surrounding brace style.**
    No C99 declarations-after-statements, no `//` comments.

---

## 3. Bootstrap

This tree is **not configured**. Do this once, in order.

### 3.1 The terminfo symlink is load-bearing

Skipping it silently reintroduces a paste bug where **every pasted newline
executes as a real Enter** — a multi-line paste runs itself line by line.

Cause chain: no `-dev` symlink for terminfo → `configure` falls back to the
bundled `lib/termcap/libtermcap.a` ("using gnutermcap") → that reads
`/etc/termcap`, which does not exist here → `tgetent` fails → readline takes
its unknown-terminal branch and force-disables bracketed paste
(`_rl_enable_bracketed_paste = 0`) → Bash never emits `ESC[?2004h` → the
terminal never frames pastes.

```sh
mkdir -p .termlib
ln -sf /lib/x86_64-linux-gnu/libtinfo.so.6 .termlib/libtinfo.so
./configure LDFLAGS="-L$PWD/.termlib"     # must print "using libtinfo"
make
```

Only the symlink is needed at link time; the SONAME resolves to the
installed runtime library.

* `./config.status --recheck` is **safe** — it replays the stored `LDFLAGS`.
* A bare `./configure` is **not** — it silently reintroduces the bug.

Verify:

```sh
./bash -i        # must emit ESC[?2004h at the first prompt
```

Clean alternative: `sudo apt install libncurses-dev`, after which a plain
`./configure` finds `-ltinfo` on its own.

### 3.2 Regenerate after editing a `Makefile.in`

```sh
./config.status lib/readline/Makefile    # or Makefile, builtins/Makefile
```

Editing `Makefile.in` alone leaves the build using the stale *generated*
Makefile. Symptom: a confusing `undefined reference` at link time for a file
you know you added.

After editing a `.def` file, just `make` — `builtins/mkbuiltins` regenerates
the `.c`.

### 3.3 When results look impossible

```sh
rm -f lib/readline/*.o lib/readline/libreadline.a bash && make
```

`.o` files, generated Makefiles, `config.h`, `config.status` and similar are
untracked build cruft. Do not clean them up as a courtesy, and never
`git add` them.

---

## 4. Verify

### The suite

```sh
sh tests/intellisense/run.sh
```

Two parts, both must pass ([tests/intellisense/run.sh](../tests/intellisense/run.sh)):

* **`unit_bench.c`** — 43 `CHECK()` assertions plus benchmarks. Compiles the
  data modules standalone (no readline, no terminal) with stub allocators
  that also do memory accounting. Includes a 50,000-command benchmark
  asserting sub-millisecond lookups. Prints `N passed, M failed`; exits
  non-zero on any failure.
* **`integration_pty.py`** — drives the built `./bash` over a pseudo-terminal,
  emulating just enough VT100 to satisfy the renderer (it answers `ESC[6n`
  with a synthetic `ESC[row;colR`) and asserting on the raw byte stream.
  Prints `N passed, M failed`
  ([integration_pty.py:860](../tests/intellisense/integration_pty.py#L860)).

Requires `python3` and a built `./bash`.

> **`run.sh` compiles only six of the ten modules** — `matcher`, `cache`,
> `ranking`, `fileicons`, `descriptions`, `fuzzy`. `suggestion.c`, `popup.c`,
> `histmatch.c` and `cheats.c` are **not** unit-tested; they are covered only
> through the pty suite. A change confined to those four is exercised
> exclusively by the integration tests — weight your manual checking
> accordingly.

### Upstream regression suite

```sh
cd tests && sh run-all          # full; forks many subshells
cd tests && sh arith.tests      # one area
```

### Manual smoke checks

```sh
./bash --norc -i                      # never chsh, never touch /bin/bash
./bash -c 'echo $((6*7))'             # non-interactive must be unaffected
BASH_INTELLISENSE=0 ./bash -i         # kill switch
./bash -ic 'type pkg; type lsi'       # both must report "shell builtin"
```

### Writing tests here

* **Timing-sensitive tests must be run 3+ times** before you trust them. The
  debounce tests are timing-based.
* **`Term.pump()` cannot space keystrokes.** Its inner `select` has 50 ms
  granularity, so `pump(0.008)` really sleeps up to 50 ms and "fast typing"
  lands exactly on the debounce boundary. Sleep for the gap and drain
  non-blocking instead (see `type_spaced`).
* **Count popup redraws by counting DSR probes (`\x1b[6n`)** — every draw
  begins with one.
* When a test fails after a behaviour change, decide whether the **test** or
  the **code** is wrong. Several tests here were correctly fixed rather than
  the code: once arrow keys began previewing inline, tests that cleared the
  capture buffer *between* Down and RETURN were looking in the wrong frame.

---

## 5. Map

### Keystroke path

```
key press
  → readline processes it (insert/delete/move — untouched)
  → readline repaints the edit line   ← the user's character is on screen HERE
  → rl_redisplay_function = sugg_redisplay_hook()      [suggestion.c]
      ├─ bail: recursion, feature off, popup unusable, RL_STATE_DONE,
      │        isearch, completion, history browsing, suppressed
      ├─ build a "point:line" signature of the edit state
      ├─ signature unchanged → cheap repaint with current highlight
      └─ signature changed  → debounce_defer_p()
            ├─ input queued or arriving within the settle window
            │     → return, request stays outstanding for the next redisplay
            └─ settled → compute_items() → sugg_popup_draw()
```

### Modes — [suggestion.c:77-81](../lib/readline/suggestion.c#L77-L81)

| Mode | Value | Trigger | Provider |
|---|---|---|---|
| `SUGG_MODE_NONE` | 0 | nothing to show | — |
| `SUGG_MODE_CMD` | 1 | cursor inside the first word | `matcher.c` trie + `histmatch.c` + `fuzzy.c` |
| `SUGG_MODE_CD` | 2 | first word declares `SUGG_ARG_DIR` | `cache.c` directory listing |
| `SUGG_MODE_ARG` | 3 | command word complete | `descriptions.c` flag tables |
| `SUGG_MODE_FILE` | 4 | first word declares `SUGG_ARG_FILE` | `cache.c` + `fileicons.c` |

### Argument types — [suggestion.c:380-382](../lib/readline/suggestion.c#L380-L382)

`SUGG_ARG_NONE` (0) · `SUGG_ARG_DIR` (1) · `SUGG_ARG_FILE` (2)

What a command "expects" is **data, not code**: `cmd_arg_types[]`
([suggestion.c:391](../lib/readline/suggestion.c#L391)) maps a name to a
type; `sugg_arg_type()`
([suggestion.c:416](../lib/readline/suggestion.c#L416)) is the only lookup.
Everything downstream switches on the **type**, never the name.

### Modules

| File | Responsibility |
|---|---|
| `suggestion.c/.h` | Engine and readline glue. Redisplay hook, the four modes, context detection, `cmd_arg_types[]`, key bindings, accept/preview, debounce. Largest and most central. |
| `matcher.c/.h` | Trie over every `$PATH` executable plus registered builtins/keywords. Slab-allocated, rebuilt only when `$PATH` changes. `sugg_matcher_foreach()` is a non-allocating enumerator used by fuzzy search. |
| `cache.c/.h` | mtime-validated directory listing cache + a generation-checked LRU of complete query results. |
| `histmatch.c/.h` | Bounded backward scan of in-memory history, deduped, most recent first. Session-only. |
| `ranking.c/.h` | Per-session frequency/recency tables (RAM only). Comparator: exact prefix → frequency → recency → global popularity → alphabetical. |
| `popup.c/.h` | Renderer. Plain VT100/ECMA-48, one `write(2)` per frame, cursor position via a DSR (`ESC[6n`) round trip. Layout (`compute_flat_layout`, [popup.c:751](../lib/readline/popup.c#L751)) kept separate from row rendering. |
| `descriptions.c/.h` | 3281 lines, ~2504 table rows: curated command descriptions, tool-family fallback patterns, global popularity tiers, per-command flag/subcommand tables. |
| `fileicons.c/.h` | Extension/filename → icon class. Drives `lsi`. |
| `fuzzy.c/.h` | Optimal string alignment distance (Levenshtein **plus adjacent transposition**) with early cutoff, scored against popularity. |
| `cheats.c/.h` | **Dead code.** See [§8](#8-known-dead-ends). |

### Tuning constants

| Constant | Value | Defined at |
|---|---|---|
| `SUGG_MAX_ITEMS` | 128 | [suggestion.h](../lib/readline/suggestion.h) |
| `SUGG_POPUP_VISIBLE` | 8 | [suggestion.h](../lib/readline/suggestion.h) |
| `SUGG_DEBOUNCE_DEFAULT_MS` | 50 | [suggestion.c:888](../lib/readline/suggestion.c#L888) |
| `SUGG_DEBOUNCE_MAX_MS` | 1000 | [suggestion.c:889](../lib/readline/suggestion.c#L889) |
| `SUGG_HIST_SCAN` | 2000 | [histmatch.h:26](../lib/readline/histmatch.h#L26) |
| `SUGG_HIST_MIN_USES` | 3 | [histmatch.h:28](../lib/readline/histmatch.h#L28) |
| `SUGG_FUZZY_MIN_EXACT` | 5 | [fuzzy.h:32](../lib/readline/fuzzy.h#L32) |
| `DSR_MAX_FAILURES` | 3 | [popup.c:76](../lib/readline/popup.c#L76) |

`SUGG_HIST_MIN_USES` is `3` and the comment says "appear only after this many
uses", but the test is `freq <= min_uses → skip`, so a line appears from its
**4th** use. Behaviour is intended and covered by tests; only the wording
is off.

### Integration points into unmodified shell code

Deliberately tiny — **four** upstream tracked files differ from vanilla:

| File | What was added |
|---|---|
| [bashline.c](../bashline.c) | `#include`; a block in `initialize_readline()`: `sugg_initialize()` ([bashline.c:650](../bashline.c#L650)), matcher seeding with builtins and reserved words, the `ls`=`lsi` alias ([bashline.c:678](../bashline.c#L678)), the `pkg` aliases ([bashline.c:695-706](../bashline.c#L695-L706)). **The only touch point in the shell core.** |
| [lib/readline/Makefile.in](../lib/readline/Makefile.in) | `SUGGOBJ` ([:110](../lib/readline/Makefile.in#L110)) and dependency rules |
| [Makefile.in](../Makefile.in) | `pkgmgr.c` in `CSOURCES` ([:491](../Makefile.in#L491)), `pkgmgr.o` in `OBJECTS` ([:540](../Makefile.in#L540)), readline source/object lists ([:314-338](../Makefile.in#L314-L338)) |
| [builtins/Makefile.in](../builtins/Makefile.in) | `pkg.def` and `lsi.def` wiring |

The parser, command execution and shell semantics are untouched. Keep it
that way.

```sh
git diff -- bashline.c Makefile.in builtins/Makefile.in lib/readline/Makefile.in
```

### Environment variables

| Variable | Read in | Effect |
|---|---|---|
| `BASH_INTELLISENSE` | [suggestion.c:1607](../lib/readline/suggestion.c#L1607) | `0`/`no`/`off` disables the popup entirely |
| `BASH_INTELLISENSE_DEBOUNCE_MS` | [suggestion.c:898](../lib/readline/suggestion.c#L898) | Settle interval; default 50, `0` disables, max 1000 |
| `BASH_INTELLISENSE_FUZZY` | [fuzzy.c:285](../lib/readline/fuzzy.c#L285) | `0` disables typo matching |
| `BASH_INTELLISENSE_ICONS` | [popup.c:603](../lib/readline/popup.c#L603) | `nerd` (default) / `emoji` / `fa` |
| `BASH_INTELLISENSE_THEME` | [popup.c:651](../lib/readline/popup.c#L651) | `box` for the bordered popup; default flat menu |
| `BASH_INTELLISENSE_ICON_COLOR` | [builtins/lsi.def](../builtins/lsi.def) | 256-colour index, or `type` |
| `BASH_INTELLISENSE_LS` | [bashline.c:678](../bashline.c#L678) | `0` suppresses the `ls`=`lsi` alias |
| `BASH_PKG_ALIASES` | [bashline.c](../bashline.c) | `0` suppresses the `install`/`update`/… aliases |

All read through `sh_get_env_value()`, not `getenv()`.

### Software assistant

| File | Responsibility |
|---|---|
| [pkgmgr.c](../pkgmgr.c) (1230 lines) | Backend: manager detection ([:246](../pkgmgr.c#L246)), name resolution, command builders, third-party repo recipes, snap database. **Executes nothing** — every function returns a string. |
| [builtins/pkg.def](../builtins/pkg.def) (683 lines) | The builtin wrapper: argument parsing (`-y`, `-n`), printing the resolved command, the confirmation prompt, dispatch ([:319-333](../builtins/pkg.def#L319-L333)). The **only** place a command runs, via `parse_and_execute()`. |
| [builtins/lsi.def](../builtins/lsi.def) (345 lines) | Icon/colour-aware `ls`. Emits escapes only when `isatty(1)`. |

Backends: `PKG_APT`, `PKG_DNF`, `PKG_YUM`, `PKG_PACMAN`, `PKG_ZYPPER`,
`PKG_APK` ([pkgmgr.h:29-33](../pkgmgr.h#L29-L33)).
Verbs: `install`, `update`/`upgrade`, `delete`/`remove`/`uninstall`,
`info`/`show`, `download`.

---

## 6. Recipes

### Make a command suggest directories or files

One table row. Do not add a branch.

```c
/* suggestion.c, cmd_arg_types[] ~line 391 */
{ "mycmd", SUGG_ARG_DIR },      /* or SUGG_ARG_FILE */
```

Then `make && sh tests/intellisense/run.sh`.

### Add a command description or flag hints

Add rows to the tables in [descriptions.c](../lib/readline/descriptions.c).
Style is enforced: **short imperative phrase, capitalised, no trailing
period** — "List files", "Change directory". A flag is only offered if it
also carries a real description. If you do not know what a command does,
**leave it out** — a blank is correct; invented text is a defect.

### Add a file icon class

Extend the tables in [fileicons.c](../lib/readline/fileicons.c) and, if a new
class is needed, `enum sugg_icon` in
[suggestion.h](../lib/readline/suggestion.h). Note the popup itself pins
`iconw = 0` ([popup.c:1034](../lib/readline/popup.c#L1034)) — it renders no
icons — so icon work affects `lsi`, not the popup.

### Add a new module

1. Create `lib/readline/<name>.c` / `.h` — **flat, not in `intellisense/`**.
2. Add `<name>.o` to `SUGGOBJ`
   ([lib/readline/Makefile.in:110](../lib/readline/Makefile.in#L110)) and a
   dependency rule.
3. Add the source and header to the readline lists in
   [Makefile.in:314-338](../Makefile.in#L314-L338).
4. `./config.status lib/readline/Makefile && ./config.status Makefile`
5. `make`

Skipping step 4 produces an `undefined reference` for a file you know you
added.

### Debug a popup rendering problem

* Capture the byte stream — the pty harness is the right tool; do not eyeball
  a terminal.
* Every frame starts with a DSR probe (`\x1b[6n`); count them to count draws.
* The frame must be a clean rectangle: one width for every row, never wider
  than the terminal. Erase stale rows when the frame moves or shrinks, and
  clear the popup **before** a command executes or its output lands on stale
  rows.
* Bytes read while waiting for a DSR reply must be pushed back with
  `rl_stuff_char` so no keystroke is lost.

---

## 7. Failure playbook

| Symptom | Cause | Fix |
|---|---|---|
| `undefined reference` to a file you added | Edited `Makefile.in`, stale generated `Makefile` | `./config.status <path>/Makefile` |
| Pasted multi-line text executes line by line | Built without the terminfo link → bracketed paste disabled | [§3.1](#31-the-terminfo-symlink-is-load-bearing); check `configure` said "using libtinfo" |
| Results look impossible / changes have no effect | Stale objects | `rm -f lib/readline/*.o lib/readline/libreadline.a bash && make` |
| Debounce test flaky | `Term.pump()` used to space keystrokes (50 ms `select` granularity) | Sleep for the gap, drain non-blocking; see `type_spaced`. Run 3+ times |
| Popup never appears | Kill switch, non-tty, or 3 consecutive DSR failures disabled it for the session | Check `BASH_INTELLISENSE`; confirm the terminal answers `ESC[6n` |
| Terminal corrupted after typing | Something spawned a subprocess during redraw | Invariant 2. Find it and remove it |
| Suggestions lag behind keystrokes | Work moved ahead of the repaint in the hook | The hook runs **after** `orig_redisplay`; never do pre-paint work there |
| Arrow keys stopped browsing history | A binding lost its fall-through | Invariant 5 |
| `grep` rejects a pattern starting with `-` | This shell's `grep` is `ugrep` | Use `grep -e "->icon"` |

---

## 8. Known dead ends

Recorded so nobody rediscovers them.

1. **`cheats.c` / `cheats.h` are dead code.** `suggestion.c` still
   `#include`s `cheats.h` but never calls `sugg_cheat_lookup()` or
   `sugg_cheat_universal`. Flag hints come from `descriptions.c`
   (`sugg_desc_flag_list`, `sugg_universal_flags`). Still compiled and linked
   into `SUGGOBJ`.
2. **Dead `whatis(1)` machinery in `descriptions.c`.** `run_whatis()` and
   `sugg_live_cmd_description()` are fully implemented but unreachable —
   `sugg_cmd_description()` never calls them. `sugg_live_lookup_reset()` *is*
   called from `popup.c` and `suggestion.c`, but only resets a budget nothing
   live reads, so both call sites are no-ops. The file's header comment
   describes the old design and is wrong.
3. **`lib/readline/intellisense/` is an empty directory.** A layout migration
   that is not present in this branch. Ignore it.
4. **Stale comment at [popup.c:591](../lib/readline/popup.c#L591)** — says
   `0 = emoji (default)`, but `icon_set()` returns `ICONS_NERD` when the
   variable is unset ([popup.c:604](../lib/readline/popup.c#L604)). The code
   is right; the comment is wrong.
6. **The persistent cache is a deliberate exception to the "nothing is
   persisted" rule.** `pcache.c` writes discovered commands and option
   descriptions under `$XDG_CACHE_HOME/bash-intellisense`. It is not a
   dead end and not an oversight: it is never authoritative, everything
   in it can be rebuilt from the providers, it is validated on load
   against a schema version, a source identity and a checksum, anything
   failing validation is deleted, writes are atomic via `rename`, and
   the directory is created lazily so startup does no I/O. Ranking and
   history are still never written. Do not "fix" this back.

5. **`README.INTELLISENSE` is stale.** Still describes popup icons, which are
   pinned off ([popup.c:1034](../lib/readline/popup.c#L1034)); still claims
   emoji is the default icon mode; does not mention fuzzy search, debouncing
   or inline preview.

---

## 9. Definition of done

Do not report completion until every line is true.

- [ ] Change is confined to the isolated modules, or to one of the four
      permitted upstream files with a stated reason.
- [ ] `make` is clean — no new warnings.
- [ ] `sh tests/intellisense/run.sh` — both parts pass. Timing-sensitive
      changes run 3+ times.
- [ ] `./bash -c 'echo $((6*7))'` → `42`, nothing else.
- [ ] `BASH_INTELLISENSE=0 ./bash -i` still works.
- [ ] `./bash -ic 'type pkg; type lsi'` → both "shell builtin".
- [ ] All [invariants](#2-hard-invariants) hold.
- [ ] Anything on the keystroke path is **measured** before and after. This
      project backs its performance claims with numbers; keep it that way.
- [ ] No debugging instrumentation left behind; rebuilt clean after removing
      it.
- [ ] User-visible text spell-checked; imperative, capitalised, no trailing
      period; spelling convention matches the surrounding file.
- [ ] Behaviour change → `README.INTELLISENSE`, root `CLAUDE.md` and this
      file updated **in the same session**.
- [ ] New durable fact or decision → recorded in [MEMORY.md](MEMORY.md).
- [ ] Nothing untracked was `git add`ed (`.o`, generated Makefiles,
      `config.h`, `config.status`, `bash`, `.termlib/`).

---

## 10. Working style here

* **Understand before changing.** Read the file, not just the function.
* **Search for the definition and all callers first**
  (`grep -rn "name" --include=*.c --include=*.h .`). Several functions in
  this tree are defined but unreachable — confirm which before relying on
  behaviour.
* **Data over code.** New commands go in tables, not new branches.
* **Smallest change that works.** Do not rewrite a working section to change
  one line.
* **Reuse existing mechanisms.** The bindings, trie, LRU cache, ranking
  comparator and icon tables already exist. Extend them; do not add parallel
  machinery.
* **Respect the layering.** Layout stays separate from rendering; `pkgmgr.c`
  builds strings and `pkg.def` executes them; providers are selected by
  argument *type*, never by name.
* **Comment voice:** explain *why*, not *what*, and record the failure a
  non-obvious decision prevents.
* **Report honestly.** If tests fail, say so and show the output. If a step
  was skipped, say which.
