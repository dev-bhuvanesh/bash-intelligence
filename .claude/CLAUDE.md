# .claude/CLAUDE.md — Operating Manual

Working agreement for Claude Code in this repository.

The root [CLAUDE.md](../CLAUDE.md) is the **architecture reference** — what
the feature is and why. This file is the **operating manual** — how to
build, change, verify and not break it.

Every factual claim here was checked against the working tree on
**2026-12-09**, and again wherever later changes touched it, most recently
on **2026-12-14**, and carries a `file:line` anchor where one applies.
Anchors rot. If one does not resolve, re-verify before trusting the
sentence around it, and fix the anchor in the same session.

---

## 0. The one thing to read before deleting anything

**Twelve modules have no callers, on purpose.** The Phase 2–7 data, cache,
index and efficiency layers are built, unit-tested and compiled into
`libreadline.a`, but nothing in `suggestion.c` calls them yet. That is the
planned state.

Confirm it yourself in one command — none of their symbols is in the
binary:

```sh
nm bash | grep -w sugg_cmddb_add                 # nothing: suggdb not linked in
ar t lib/readline/libreadline.a | grep suggdb    # suggdb.o: it IS compiled
```

See [§5.2](#52-unwired--built-tested-not-connected). Do not remove them,
their public API, their `_ready()` / `_stats()` predicates or their tests
because "nothing calls it".

---

## 1. Ground truth

State of this checkout, verified 2026-12-14.

| Fact | Value |
|---|---|
| Remote | `origin` = GitHub `dev-bhuvanesh/bash-intelligence` (`main` plus working branches) |
| Base | GNU Bash 5.3 upstream, commit `005ba84` (patch level 0); upstream's official patches `bash53-001` to `-009` applied since, in one commit of their own, so the tree is at patch level 9 |
| Upstream check | `tests/intellisense/upstream_diff.py`: every upstream file present, only the five of §5 differ, against `upstream-bash-5.3.sha256` (5.3 at patch level 9) |
| Tracked build products | **None** since `698dddc`; `.gitignore` covers them |
| Configured / built? | Not in a fresh clone — run `./configure && make` first ([§3](#3-build)) |
| `.termlib/` | tracked `libtinfo.so` symlink, the link-time shim of [§3.1](#31-terminfo-is-load-bearing) |
| Modules | flat in `lib/readline/`; **no** `intellisense/` subdirectory |
| CI | `.github/workflows/intellisense.yml`, green on `ubuntu-24.04` |

History, newest first (`git log --oneline` for the rest):

```
dedca99 Keep the popup off a recalled history line, however it came back
d160b9b Apply upstream patches bash53-001 to bash53-009
1c5b9e2 Check the graft against upstream Bash 5.3, file by file
8233197 Decide two popup rules by data, not by name
7c08d1d pkg: run exactly the command it shows, untouched by aliases and functions
b7c5fe5 Rank every command a line runs, not just its first word
77a952e CI: build from a clean checkout and run every IntelliSense suite
2c18b7c Build: let make and MANIFEST see every IntelliSense source
bf01ea1 Suggest for the command under the cursor, not the line's first word
900691b pcache: safe temporaries, a checked directory, no collateral deletion
29cc5ff resultwin: page past the ranked top without repeating or dropping entries
9fa0387 Let a rescan own only its provider's records; never call an unwatchable source unchanged
a9acc1a Keep the prefix index listening whatever else installs a hook
72ad263 pkg: a dry run that runs nothing, and a yes that reaches the review
45ff5fd Make the popup a well-behaved guest of readline and the shell
518c17b Stop the description tables inventing text; index them
1559315 Run every IntelliSense suite, privately, whatever fails
7f931d6 Bound the session ranking table
2af6b2e Notice directory changes that whole-second stamps missed
698dddc Stop tracking build products
28be1c1 Fix IntelliSense test runner for paths containing spaces
...
7ec2c1c Add scroll bar in popup
7358f9c Add .claude and memory.md files
005ba84 BASE: Bash 5.3 project
```

`005ba84` already contained the entire Phase-0 feature. Everything from
`7ec2c1c` on was added later; `698dddc` onwards is the December 2026
architecture-audit remediation, whose commit messages record the defect,
the fix and the measurements for each change.

---

## 2. Hard invariants

Non-negotiable. Violating any of these is a defect regardless of what else
the change achieves. Check every one before declaring work done.

1. **Non-interactive Bash stays byte-for-byte upstream.**
   `./bash -c 'echo $((6*7))'` → `42`, nothing else on stdout or stderr.
   The engine starts only in an interactive shell
   ([bashline.c:765-769](../bashline.c#L765-L769)), so `bind` and `read -e`
   in a script see exactly what upstream shows them; and `pkg` is added to
   the builtin table only at an interactive prompt, so a script's
   `enable -a`, `compgen -b`, `help` and command lookup are upstream's.
2. **No subprocess during redraw.** Ever. This caused a long-lived
   terminal-corruption bug; the curated tables in `descriptions.c` exist
   precisely so the redraw path needs no external process. The `whatis`
   machinery that once broke this was deleted outright.
3. **Ranking and history are never persisted.** RAM-only, session-scoped.
   `pcache.c` is a bounded exception that persists *discovered* data only —
   see [§7](#7-two-data-handling-rules).
4. **Never touch `/bin/bash`. Never run `chsh`.** Test with
   `./bash --norc -i`.
5. **Key bindings must fall through.** With no popup visible every bound
   key runs what it was bound to before the engine bound it — the stock
   function, or the user's own inputrc function or macro, with its numeric
   argument. The terminal's erase, kill, word-erase and literal-next
   characters are not the engine's to keep: readline rebinds them at
   every prompt (`bind-tty-special-chars`), so a key among them — DEL,
   usually — is recognised by `rl_last_func`, never by a binding.
6. **Ctrl+C / Ctrl+D / Ctrl+L stay unbound, and so does a bare ESC.**
   Only ESC ESC is bound, in emacs mode
   ([suggestion.c:2360-2361](../lib/readline/suggestion.c#L2360-L2361)).
7. **Input is never delayed.** Waiting happens only when no input is
   pending, and only after the line has been repainted.
8. **`in_hook` is cleared on every return path** of the redisplay hook.
9. **Never invent user-facing text.** A blank description is correct for an
   unknown command. Load-bearing for the curated rows; `tables_lint.py`
   checks the data.
10. **C89/C90 dialect**, `config.h` feature tests, surrounding brace style.
    No declarations-after-statements, no `//` comments, no variadic macros.
11. **A lazy `peek` never resolves.** `sugg_lazy_peek` may be called from a
    drawing path; `sugg_lazy_resolve` may not. See
    [§7](#7-two-data-handling-rules).
12. **The renderer never queries the terminal.** No `ESC[6n`: frames are
    placed relative to readline's own edit area. The pty suite asserts it.
13. **Names are never trusted.** Everything displayed goes through the
    renderer's escaping pass; everything inserted is quoted as one shell
    word.

---

## 3. Build

A fresh clone has no build products. Configure and build first:

```sh
./configure          # read §3.1 first on a machine without libncurses-dev
make
```

### 3.1 Terminfo is load-bearing

Getting this wrong silently reintroduces a bug where **every pasted newline
executes as a real Enter**.

Cause chain: no terminfo `-dev` symlink → `configure` falls back to bundled
`lib/termcap/libtermcap.a` ("using gnutermcap") → that reads
`/etc/termcap`, which usually does not exist → `tgetent` fails → readline
force-disables bracketed paste → Bash never emits `ESC[?2004h` → the
terminal never frames pastes.

* With `libncurses-dev` installed, configure says `using libtinfo` (or
  `using libtermcap` where that is a link to it, as on Ubuntu). Fine.
* Without it, use the link-time shim:

```sh
mkdir -p .termlib
ln -sf /lib/x86_64-linux-gnu/libtinfo.so.6 .termlib/libtinfo.so
./configure LDFLAGS="-L$PWD/.termlib"     # must print "using libtinfo"
make
```

* `./config.status --recheck` is **safe** — it replays the stored `LDFLAGS`.
* A bare `./configure` on such a machine is **not**.

Verify: the pty check "paste: the first prompt asks the terminal to frame
pastes" passes; by hand, `./bash -i` emits `ESC[?2004h` at the first
prompt. CI refuses a gnutermcap configure outright.

### 3.2 Regenerate after editing a `Makefile.in`

```sh
./config.status lib/readline/Makefile    # or Makefile, builtins/Makefile
```

Skipping this leaves the build using the stale *generated* Makefile.
Symptom: `undefined reference` for a file you know you added.

### 3.3 When results look impossible

```sh
rm -f lib/readline/*.o lib/readline/libreadline.a bash && make
```

### 3.4 A clean checkout's timestamps

A checkout gives files arbitrary relative ages, and `Makefile.in` has rules
that regenerate `configure` (autoconf) and `y.tab.c` (bison) when their
sources look newer. CI therefore touches the sources, then the shipped
generated files, before configuring. Do the same if make starts running
autoconf or bison in a fresh clone.

### 3.5 An installed readline has no engine

The engine reads readline internals declared in `rlprivate.h`
(`_rl_vis_botlin`, `_rl_last_c_pos`, `_rl_input_queued`, … — root
`CLAUDE.md` lists them), so it exists only in the bundled readline.
`Makefile.in` writes `suggengine.h`, defining `HAVE_SUGG_ENGINE` only
when `READLINE_DEP` is non-empty, and `bashline.c` compiles every
engine call under it: `./configure --with-installed-readline` builds a
shell with `pkg` and no popup. Checked on 2026-12-15 in a copy of the
tree against the system readline 8.2: `bashline.o` references no
`sugg_` symbol. That link still fails, on four readline-8.3 functions
upstream Bash 5.3 itself calls (`rl_completion_rewrite_hook`,
`rl_full_quoting_desired`, `rl_macro_display_hook`,
`rl_print_keybinding`); with readline 8.3 installed it would link.

---

## 4. Verify

```sh
sh tests/intellisense/run.sh
```

**13 suites, 15 runs (two sanitizer passes), 1,404 assertions**, all must
pass:

| Suite | Count | Covers |
|---|---|---|
| `integration_pty.py` | 189 | the live shell over a pseudo-terminal |
| `incremental_test.c` | 155 | change detection, targeting, consistency |
| `datalayer_test.c` | 149 | model, store, databases, versioning |
| `efficiency_test.c` | 132 | dedup, lazy resolution, bounded retrieval |
| `pcache_test.c` | 131 | on-disk storage, validation, atomic writes, file safety |
| `unit_bench.c` | 98 | matcher, dircache, stamps, LRU, ranking, fuzzy, descriptions, context, mounts |
| `suggcache_test.c` | 89 | `suggcache.c`: lookup, metadata, size, LRU eviction |
| `prefixidx_test.c` | 83 | command / option / directory indexes |
| `lifetime_test.c` | 75 | ownership, use-after-free, observers |
| `pkgmgr_test.c` | 45 | `pkg` backend command strings |
| `pkg_builtin_test.py` | 28 | the `pkg` builtin with stand-in package tools |
| `tables_lint.py` | 14 | the description tables' data |
| `upstream_diff.py` | 9 | every upstream file present, only the five of §5 changed |

`run.sh` also re-runs `lifetime` and `efficiency` under
**AddressSanitizer + UndefinedBehaviorSanitizer** when available. Without
instrumentation a freed entry usually still returns plausible bytes and
those suites pass with the defect present.

`run.sh` keeps going after a failing suite, prints a summary naming every
failure, and exits non-zero if there was one. All binaries and fixtures
live in one private `mktemp -d` directory, removed on exit and exported to
the suites as `$INTELLISENSE_TEST_TMP`.

> `run.sh` has **one** shared source definition (`DATA_SRC` plus per-layer
> additions). It used to carry seven duplicated lists, which caused two
> build breaks in a single session. Do not reintroduce per-suite lists.
>
> The C suites share **one** harness, `tests/intellisense/harness.h`:
> `CHECK`, the tallies, `harness_report()` (the closing line `run.sh`
> counts from) and the accounting allocator that fails a suite for
> bytes still live. `pkgmgr_test.c`, a suite of shell sources, keeps its
> own `sh_xmalloc` under `HARNESS_OWN_ALLOCATOR`. Nine copies had drifted
> apart; do not copy it into a suite again.

The same run passes in CI on `ubuntu-24.04` (run `49182247008`, at
`dedca99`, all 15 runs green).

### Upstream regression suite

```sh
cd tests && sh run-all          # compare against a vanilla build's output
```

Some upstream tests are sensitive to the host (PIDs, paths, locale), so
judge the result by diffing against the output of a build without the
feature rather than by expecting zero diffs.

### Manual smoke checks

```sh
./bash --norc -i                      # never chsh, never touch /bin/bash
./bash -c 'echo $((6*7))'             # must be 42 and nothing else
BASH_INTELLISENSE=0 ./bash -i         # kill switch
./bash -c 'type -t pkg; type -a ls'   # no pkg in a script; ls is external
./bash --norc -i, then: type pkg      # pkg is a builtin at the prompt
```

### Writing tests here

* **Timing-sensitive tests: run 3+ times.**
* **`Term.pump()` cannot space keystrokes** — its `select` has 20 ms
  granularity, so a short pump really sleeps longer and lands on the
  debounce boundary. Sleep for the gap and drain non-blocking
  (`type_spaced`).
* **Count popup redraws by counting frames** — every frame starts with the
  `FRAME` sequence in `integration_pty.py` (IND…, CUU, DECSC). The harness
  no longer answers `ESC[6n`; it records whether one was ever sent, and a
  final check asserts none was.
* **Assert on the screen, not only the bytes** — `vtscreen.py` models the
  terminal, so `popup_text(t)` and `shaded_rows(t)` see what a user sees.
* When a test fails after a behaviour change, decide whether the **test** or
  the **code** is wrong. Several here were correctly fixed rather than the
  code.

---

## 5. Map

### Keystroke path

```
key press
  → readline processes it (insert/delete/move — untouched)
  → readline repaints the edit line   ← the user's character is on screen HERE
  → rl_redisplay_function = sugg_redisplay_hook()      [suggestion.c:1650]
      ├─ bail: recursion, feature off, popup unusable
      ├─ first redisplay of a line → line_begin()      [suggestion.c:1384]
      │      ask the shell what the line is, settle the previous line
      │      against the history list, revalidate $PATH, reset state
      ├─ bail: not a command line, blocked state, history browsing
      ├─ build a "point:line" signature of the edit state
      ├─ signature unchanged → cheap repaint with current highlight
      └─ signature changed  → debounce_defer_p()       [suggestion.c:1568]
            ├─ input queued or arriving within the settle window
            │     → return; the request stays outstanding
            └─ settled → compute_items() → sugg_popup_draw()
                  └─ sugg_compute()  [suggprov.c]: the line and cursor in,
                     the candidate list out; no readline state
                        └─ sugg_parse_context(): which command the cursor is in
```

### 5.1 ACTIVE — 13 modules in the live path

| File | Lines (c+h) | Responsibility |
|---|---|---|
| `suggestion.c/.h` | 2459+112 | engine and readline glue: redisplay hook, named bindings and their fall-through, accept/preview and quoting, the cd browser, debounce, per-line lifecycle; all per-line state in one struct, `ls`, dropped whole by `line_reset()` |
| `descriptions.c/.h` | 3146+95 | 2,256 command descriptions, 90 family patterns, popularity tiers, flag tables for 28 commands, their name-sorted indexes, and `cmd_arg_types[]`. Static data only |
| `suggprov.c/.h` | 663+78 | the providers: `sugg_compute()` from a line and a cursor to a `sugg_list_t` — the four modes, the command, directory, file and flag providers, the shell-word reading of the argument; no readline state, unit-tested |
| `popup.c/.h` | 1356+75 | renderer: plain VT100/ECMA-48, one `write(2)` per frame, no terminal queries, layout, scrollbar, escaping of displayed names |
| `matcher.c/.h` | 577+66 | trie over `$PATH` plus the shell's own names, replaced per line and patched in place; rebuilt when `$PATH` or one of its directories changes |
| `ctxparse.c/.h` | 494+70 | which simple command the cursor is in, and every command word of a kept line for ranking; pure, no allocation |
| `ranking.c/.h` | 405+66 | per-session frequency/recency, RAM only, bounded at 4,096 entries; commands, directories and whole lines counted apart |
| `cache.c/.h` | 374+60 | directory cache keyed by device and inode + generation-checked result LRU |
| `fuzzy.c/.h` | 372+48 | optimal string alignment (Levenshtein + transposition), fallback tier only |
| `fileicons.c/.h` | 228+39 | extension/filename → icon class for file suggestions; whether a mount point holds removable media |
| `dirstamp.c/.h` | 94+77 | directory stamps: identity, nanosecond times, size, the two-second racy window |
| `histmatch.c/.h` | 64+41 | promoted lines, read out of `ranking.c` — **not** the shell's history list |
| `sugghash.c/.h` | 57+41 | the one string hash, FNV-1a, for `ranking.c` and the §5.2 layer; `pcache`'s on-disk checksum is this function, so known answers in `unit_bench.c` pin it |

### 5.2 UNWIRED — built, tested, not connected

| File | Lines (c+h) | Responsibility |
|---|---|---|
| `pcache.c/.h` | 1215+236 | persistent on-disk cache: sharded, versioned, checksummed, exclusive temporaries, checked directory, per-`$PATH` command shards |
| `incremental.c/.h` | 920+227 | change detection and targeted incremental updates; origin-aware rescans |
| `prefixidx.c/.h` | 808+227 | sorted-array prefix indexes yielding ranges, zero-copy |
| `suggcache.c/.h` | 742+241 | in-memory result cache, hash + intrusive LRU, eviction observers |
| `datastore.c/.h` | 521+161 | storage interface + in-memory backend |
| `suggdb.c/.h` | 485+183 | command and option databases; owns the lifetime hook and observer list |
| `lazydesc.c/.h` | 407+122 | deferred, once-only description resolution |
| `resultwin.c/.h` | 321+117 | bounded selection of the visible window, deep paging without repeats |
| `strpool.c/.h` | 274+87 | interning for repeated strings |
| `suggmodel.c/.h` | 273+157 | `sugg_entry_t`: one record for every suggestion kind |
| `dbversion.c/.h` | 82+76 | schema version and compatibility policy |
| `sugglayer.c/.h` | 189+55 | the layer brought up as one: dependency order, reverse teardown, whole back-out on failure; the integration's single entry point |

They *are* connected to each other (`strpool` ← `suggmodel` ← everything
else). They are simply not connected to the shell. See
[§0](#0-the-one-thing-to-read-before-deleting-anything).

### 5.3 REMOVED permanently — do not re-add

* `cheats.c/.h` — superseded by the flag tables in `descriptions.c`.
* the `whatis(1)` live lookup in `descriptions.c` — it contained a
  `fork`/`execlp` that would have violated invariant 2.
* the DSR (`ESC[6n`) cursor-position round trip and `DSR_MAX_FAILURES` —
  replaced by drawing relative to readline's edit area (invariant 12).
* `SUGG_HIST_SCAN` — referenced only by a stale comment.
* `lib/readline/intellisense/` — an empty directory.
* popup icons — the glyph tables (emoji, ASCII, Nerd Font, Font
  Awesome), their selector `BASH_INTELLISENSE_ICONS` and the icon-column
  plumbing, unreachable since the layout stopped reserving a column.
  An icon class now shows as its label, its name colour and, for a
  directory-like class (`sugg_icon_dir_p()`, `fileicons.c`), a trailing
  `/`.

### Modes — [suggprov.h:27-31](../lib/readline/suggprov.h#L27-L31)

| Mode | Value | Trigger | Provider |
|---|---|---|---|
| `SUGG_MODE_NONE` | 0 | nothing to show | — |
| `SUGG_MODE_CMD` | 1 | cursor inside the command word | `matcher` + `histmatch` + `fuzzy` |
| `SUGG_MODE_CD` | 2 | the command declares `SUGG_ARG_DIR` | `cache` |
| `SUGG_MODE_ARG` | 3 | command word complete | `descriptions` flag tables |
| `SUGG_MODE_FILE` | 4 | the command declares `SUGG_ARG_FILE` | `cache` + `fileicons` |

"The command word" is the one `sugg_parse_context()`
([ctxparse.c:362](../lib/readline/ctxparse.c#L362)) finds for the cursor,
not the line's first word. There are **four** modes plus NONE. There is no
`SUGG_MODE_LIST`, and no `sysprov.c` — neither has ever existed in this
tree.

### Argument types — [descriptions.h:98-100](../lib/readline/descriptions.h#L98-L100)

`SUGG_ARG_NONE` (0) · `SUGG_ARG_DIR` (1) · `SUGG_ARG_FILE` (2). Three, not
four; there is no `SUGG_ARG_FILE_ONLY`.

What a command "expects" is **data, not code**: `cmd_arg_types[]`
([descriptions.c:3173](../lib/readline/descriptions.c#L3173)) maps a name to a
type; `sugg_arg_type()`
([descriptions.c:3202](../lib/readline/descriptions.c#L3202)) is the only lookup.
It is the only dispatch table — there is no `cmd_flag_types[]` or
`cmd_sub_types[]`.

### Tuning constants

| Constant | Value | Defined at |
|---|---|---|
| `SUGG_MAX_ITEMS` | 128 | [suggestion.h:71](../lib/readline/suggestion.h#L71) |
| `SUGG_POPUP_VISIBLE` | 8 | [suggestion.h:72](../lib/readline/suggestion.h#L72) |
| `SUGG_DEBOUNCE_DEFAULT_MS` | 50 | [suggestion.c:1523](../lib/readline/suggestion.c#L1523) |
| `SUGG_DEBOUNCE_MAX_MS` | 1000 | [suggestion.c:1524](../lib/readline/suggestion.c#L1524) |
| `SUGG_HIST_SHOW` | 4 | [histmatch.h:25](../lib/readline/histmatch.h#L25) |
| `SUGG_HIST_MIN_USES` | 3 | [histmatch.h:26](../lib/readline/histmatch.h#L26) |
| `SUGG_FUZZY_MIN_EXACT` | 5 | [fuzzy.h:32](../lib/readline/fuzzy.h#L32) |
| `SUGG_RANK_MAX_ENTRIES` | 4096 | [ranking.c:58](../lib/readline/ranking.c#L58) |
| `SUGG_RANK_TOP_MAX` | 128 | [ranking.h:83](../lib/readline/ranking.h#L83) |
| `CTX_MAX_DEPTH` | 16 | [ctxparse.c:50](../lib/readline/ctxparse.c#L50) |
| `SUGG_CACHE_DEFAULT_ENTRIES` | 256 | [suggcache.h:67](../lib/readline/suggcache.h#L67) |
| `SUGG_CACHE_DEFAULT_BYTES` | 512 KiB | [suggcache.h:68](../lib/readline/suggcache.h#L68) |
| `SUGG_CACHE_MAX_OBSERVERS` | 8 | [suggcache.h:157](../lib/readline/suggcache.h#L157) |
| `SUGG_DB_MAX_OBSERVERS` | 8 | [suggdb.h:91](../lib/readline/suggdb.h#L91) |
| `SUGG_INDEX_SCAN_MAX` | 32 | [prefixidx.h:74](../lib/readline/prefixidx.h#L74) |
| `SUGG_INDEX_MAX_REGISTERED` | 128 | [prefixidx.h:79](../lib/readline/prefixidx.h#L79) |
| `SUGG_WINDOW_MAX_RANK` | 4096 | [resultwin.h:70](../lib/readline/resultwin.h#L70) |
| `SUGG_PCACHE_MAX_SHARDS` | 512 | [pcache.h:73](../lib/readline/pcache.h#L73) |
| `SUGG_WATCH_MAX` | 64 | [incremental.h:75](../lib/readline/incremental.h#L75) |
| `SUGG_LAZY_MAX_NAME` | 256 | [lazydesc.h:64](../lib/readline/lazydesc.h#L64) |
| `SUGG_DB_VERSION_MAJOR` | 1 | [dbversion.h:42](../lib/readline/dbversion.h#L42) |

`SUGG_HIST_MIN_USES` is `3` and the test is `freq <= min_uses → skip`, so a
line appears from its **4th** use. Intended, and covered by tests.

### Integration points into unmodified shell code

Five upstream tracked files differ from vanilla, and `upstream_diff.py`
fails if any other does:

| File | What was added |
|---|---|
| [bashline.c](../bashline.c) | `bash_sugg_context()` ([:457](../bashline.c#L457)), `bash_define_pkg_aliases()` ([:483](../bashline.c#L483)), `bash_pkg_setup()` ([:525](../bashline.c#L525)) and its deferral hook `bash_pkg_startup()` ([:541](../bashline.c#L541)); in `initialize_readline()`, for interactive shells only: `sugg_register_functions()` ([:632](../bashline.c#L632)), the context hook and `sugg_initialize()` ([:767-768](../bashline.c#L767-L768)), matcher seeding with enabled builtins and reserved words, and `pkg` with its aliases at the first prompt ([:797](../bashline.c#L797)). **The only touch point in the shell core.** |
| [lib/readline/Makefile.in](../lib/readline/Makefile.in) | `SUGGOBJ` ([:119](../lib/readline/Makefile.in#L119)) — 25 objects — sources, headers and dependency rules |
| [Makefile.in](../Makefile.in) | `pkgmgr.c`/`.o`, readline source/object lists |
| [builtins/Makefile.in](../builtins/Makefile.in) | `pkg.def` wiring and `pkg.o` dependency rules |
| [MANIFEST](../MANIFEST) | the feature's files, so `support/mkclone` copies them |

The parser, command execution and shell semantics are untouched.

### Environment variables

| Variable | Read at | Effect |
|---|---|---|
| `BASH_INTELLISENSE` | [suggestion.c:2370](../lib/readline/suggestion.c#L2370) | `0`/`no`/`off` disables the popup |
| `BASH_INTELLISENSE_DEBOUNCE_MS` | [suggestion.c:1533](../lib/readline/suggestion.c#L1533) | settle interval; default 50, 0 off, max 1000 |
| `BASH_INTELLISENSE_FUZZY` | [fuzzy.c:285](../lib/readline/fuzzy.c#L285) | `0` disables typo matching |
| `BASH_INTELLISENSE_THEME` | [popup.c:753](../lib/readline/popup.c#L753) | `box` / `flat`; default flat in UTF-8, box otherwise |
| `BASH_PKG_ALIASES` | [bashline.c:499](../bashline.c#L499) | `0` suppresses the `pkg` aliases, whatever `BASH_INTELLISENSE` says |

Read through `sh_get_env_value()` in readline files, `get_string_value()` in
shell files.

### Software assistant

| File | Responsibility |
|---|---|
| [pkgmgr.c](../pkgmgr.c) (1317 lines) | backend: manager detection, name resolution, command builders, vendor recipes, the download database. One spelling table, `pkg_spellings[]`, serves all three name-keyed tables; `pkg_download_usable()` says whether a download can run here (a row's `only` package manager, snapd for a snap). **Executes nothing** — every function returns a string |
| [builtins/pkg.def](../builtins/pkg.def) | the builtin. No `$BUILTIN` stanza: `pkg_register_builtin()` adds it to the builtin table at the first interactive prompt, and only when nothing on `$PATH`, no function, alias or builtin is called `pkg`, so scripts see upstream's builtins exactly. Argument parsing (`-y`, `-n`), the confirmation gate, dispatch. The **only** place a command runs: `run_command()` ([:132](../builtins/pkg.def#L132)) hands the executor `/bin/sh -c CMD` already split and unexpanded, with function lookup off, so the caller's aliases and functions never apply. `-n` runs nothing, probes included; probes suspend `errexit` and the `ERR` trap |
| external `ls` | system GNU Coreutils command selected through `PATH`; IntelliSense only suggests it and its curated flags |

Backends: `PKG_APT`, `PKG_DNF`, `PKG_YUM`, `PKG_PACMAN`, `PKG_ZYPPER`,
`PKG_APK` ([pkgmgr.h:29-34](../pkgmgr.h#L29-L34)).

---

## 6. Recipes

### Make a command suggest directories or files

One table row. Do not add a branch.

```c
/* descriptions.c, cmd_arg_types[] ~line 3173 */
{ "mycmd", SUGG_ARG_DIR },      /* or SUGG_ARG_FILE */
```

### Add a command description or flag hints

Add rows to the tables in [descriptions.c](../lib/readline/descriptions.c).
Style is enforced by `tables_lint.py`: **short imperative phrase,
capitalised, no trailing period** — "List files", "Change directory". A
family prefix must be at least three characters and reachable. If you do
not know what a command does, **leave it out** — a blank is correct;
invented text is a defect.

### Teach `pkg` a name

One place per fact, in [pkgmgr.c](../pkgmgr.c). Another spelling of
software already known: a row in `pkg_spellings[]`, stored normalized
(lowercase, `-` and `_` as one space). Its package name differs between
package managers: a row in `pkg_aliases[]`, filling a backend's field
only where the generic name is wrong there, and `""` only where the
software is certainly not packaged. Its vendor's repository: a row in
`repo_recipes[]`, the vendor's documented procedure and nothing else.
An official download: a row in `dl_entries[]`, with `only` set if its
commands need one package manager. Never guess a package name; leave
the field NULL instead.

### Add a new module

1. Create `lib/readline/<name>.c` / `.h` — **flat**.
2. Add `<name>.o` to `SUGGOBJ`
   ([lib/readline/Makefile.in:119](../lib/readline/Makefile.in#L119)), the
   source and header to `CSOURCES`/`HSOURCES`, and a dependency rule.
3. Add the source and header to `READLINE_SOURCE` in
   [Makefile.in](../Makefile.in) — that list is what triggers the readline
   sub-make, so a file missing from it never relinks `bash`.
4. Add both files to [MANIFEST](../MANIFEST).
5. `./config.status lib/readline/Makefile && ./config.status Makefile`
6. Add its sources to the right variable in
   [tests/intellisense/run.sh](../tests/intellisense/run.sh) — the shared
   one, not a new per-suite list.
7. `make`

Skipping step 5 produces an `undefined reference` for a file you know you
added.

### Debug a popup rendering problem

* Capture the byte stream with the pty harness; do not eyeball a terminal.
* Count frames by the `FRAME` sequence; inspect the screen through
  `vtscreen.py` (`t.screen.dump()`).
* The frame must be a clean rectangle: one width for every row, never wider
  than the terminal. Erase stale rows when the frame moves or shrinks.
* The popup is erased from `sugg_deprep_hook`
  ([suggestion.c:1437](../lib/readline/suggestion.c#L1437)), which runs
  however a line ends.

---

## 7. Two data-handling rules

**Persistence.** Ranking and history are RAM-only, session-scoped, gone on
exit — nothing about what the user types is ever written. `pcache.c` is the
one exception and persists *discovered* data only (command names,
normalized descriptions, option tables) under
`$XDG_CACHE_HOME/bash-intellisense`. It is never authoritative: everything
can be rebuilt from the providers, and it is validated on load against a
schema version, a source identity and a checksum. A damaged shard is
deleted rather than repaired; an intact one written for another `$PATH`,
binary or build is left alone. Writes go to an exclusive temporary file and
are renamed into place; the directory must be a real directory owned by the
user and writable by nobody else; it is created lazily so startup does no
I/O; and any failure means "not cached".

**Lazy descriptions.** `sugg_lazy_peek` answers only from what is already
stored and **never** resolves, forks or blocks — it is the one a drawing
path may call. `sugg_lazy_resolve` may invoke the resolver and belongs
outside redisplay entirely. Resolution happens at most once per name,
*including* names that turn out to have no description — otherwise the most
expensive answer in the system would be re-derived on every keystroke.

---

## 8. Known dead ends

Recorded so nobody rediscovers them.

1. **`sugg_rank_line_uses` and `sugg_hist_mark_session_start` are dead** but
   deliberately kept — the first is half of a documented public pair, the
   second is an intentional no-op stub with a comment saying so.
2. **`OLD_CHAT_CONTEXT.md` is a `[CHAT]`-tagged transcript**, not an
   inventory. Its module table still lists `cheats.c`. Read it for
   rationale; do not read it as current state, and do not rewrite it.
3. **Integration of §5.2 has open design questions**: a live prefix index
   mirrors every database add with a `memmove`, so a bulk reload is
   O(n²) and needs a reload protocol; `pcache.c` and `lazydesc.c` need a
   point between commands, outside redisplay, at which to write and
   resolve; and concurrent `pcache` writers lose updates (the later rename
   wins), which a cache can afford.

---

## 9. Definition of done

- [ ] Change is confined to the isolated modules, or to one of the five
      permitted upstream files with a stated reason.
- [ ] `make` is clean — no new warnings.
- [ ] `sh tests/intellisense/run.sh` — every suite passes. Timing-sensitive
      changes run 3+ times.
- [ ] Sanitized suites pass (`run.sh` does this automatically).
- [ ] Upstream suite (`cd tests && sh run-all`) shows no new diffs against
      a build without the change.
- [ ] `./bash -c 'echo $((6*7))'` → `42`, nothing else.
- [ ] `BASH_INTELLISENSE=0 ./bash -i` still works.
- [ ] `./bash -c 'type -t pkg; type -a ls'` → no `pkg`, and `ls` is external;
      at a `./bash --norc -i` prompt, `type pkg` → a builtin.
- [ ] All [invariants](#2-hard-invariants) hold.
- [ ] Anything on the keystroke path is **measured** before and after.
- [ ] No debugging instrumentation left; rebuilt clean after removing it.
- [ ] User-visible text spell-checked; imperative, capitalised, no trailing
      period.
- [ ] Behaviour change → `README.INTELLISENSE`, root `CLAUDE.md` and this
      file updated **in the same session**.
- [ ] New durable fact or decision → recorded in [MEMORY.md](MEMORY.md).
- [ ] Nothing new was `git add`ed that is a build artifact.
- [ ] CI is green on the pushed branch.

---

## 10. Working style here

* **Understand before changing.** Read the file, not just the function.
* **Search for the definition and all callers first**
  (`grep -rn "name" --include=*.c --include=*.h .`). Then check
  [§5.2](#52-unwired--built-tested-not-connected) before concluding
  something is dead.
* **Data over code.** New commands go in tables, not new branches.
* **Smallest change that works.**
* **Reuse existing mechanisms.** The bindings, trie, caches, ranking
  comparator and icon classes already exist. Extend them.
* **Respect the layering.** Layout stays separate from rendering;
  `pkgmgr.c` builds strings and `pkg.def` executes them; providers are
  selected by argument *type*, never by name.
* **Comment voice:** explain *why*, not *what*, and record the failure a
  non-obvious decision prevents.
* **Report honestly.** If tests fail, say so and show the output. If a step
  was skipped, say which.
* **`grep` differs between machines** — the original development machine
  has `ugrep` (a pattern starting with `-` needs `grep -e`, and `-E` is
  stricter about unescaped parentheses); cloud containers have GNU grep.
  Write patterns that work in both.
