# .claude/CLAUDE.md — Operating Manual

Working agreement for Claude Code in this repository.

The root [CLAUDE.md](../CLAUDE.md) is the **architecture reference** — what
the feature is and why. This file is the **operating manual** — how to
build, change, verify and not break it.

Every factual claim here was checked against the working tree on
**2026-08-16** and carries a `file:line` anchor where one applies. Anchors
rot. If one does not resolve, re-verify before trusting the sentence around
it, and fix the anchor in the same session.

---

## 0. The one thing to read before deleting anything

**Eleven modules have no callers, on purpose.** The Phase 2–7 data, cache,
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

State of this checkout, verified 2026-08-16.

| Fact | Value |
|---|---|
| Branch | `dev-bhuvanesh` (only branch, no remotes) |
| Working tree | clean |
| Base | GNU Bash 5.3 upstream |
| Configured? | **Yes** — `config.status`, `Makefile`, `config.h` present |
| Built? | **Yes** — `./bash` and `lib/readline/libreadline.a` present |
| `.termlib/` | contains the load-bearing `libtinfo.so` symlink |
| Modules | flat in `lib/readline/`; **no** `intellisense/` subdirectory |

Commit history (newest first):

```
bb886ac readme update
ca9b3fa code cleand up
c6cf73a Added the efficiency madules
5996630 Added the data structure
7ec2c1c Add scroll bar in popup
7358f9c Add .claude and memory.md files
005ba84 BASE: Bash 5.3 project
```

`005ba84` already contained the entire Phase-0 feature. Everything from
`7ec2c1c` on was added later.

> **Build artifacts are committed.** `7ec2c1c` swept ~243 of them into git
> (`bash`, `libreadline.a`, `*.o`, generated Makefiles). Every rebuild
> therefore shows a dozen binaries as modified. Do not `git add` more; do
> not clean them up unasked.

---

## 2. Hard invariants

Non-negotiable. Violating any of these is a defect regardless of what else
the change achieves. Check every one before declaring work done.

1. **Non-interactive Bash stays byte-for-byte upstream.**
   `./bash -c 'echo $((6*7))'` → `42`, nothing else on stdout or stderr.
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
   key calls its stock function: arrows → history/movement, TAB →
   `rl_complete`, RETURN → accept-line, SPC → `rl_insert`, Backspace →
   `rl_rubout`.
6. **Ctrl+C / Ctrl+D / Ctrl+L stay unbound.**
7. **Input is never delayed.** Waiting happens only when no input is
   pending, and only after the line has been repainted.
8. **`in_hook` is cleared on every return path** of the redisplay hook.
9. **Never invent user-facing text.** A blank description is correct for an
   unknown command. Load-bearing for 2504 curated rows.
10. **C89/C90 dialect**, `config.h` feature tests, surrounding brace style.
    No declarations-after-statements, no `//` comments.
11. **A lazy `peek` never resolves.** `sugg_lazy_peek` may be called from a
    drawing path; `sugg_lazy_resolve` may not. See
    [§7](#7-two-data-handling-rules).

---

## 3. Build

The tree is already configured and built. `make` is enough for most work.

### 3.1 The terminfo link is load-bearing

Only relevant if you reconfigure. Skipping it silently reintroduces a bug
where **every pasted newline executes as a real Enter**.

Cause chain: no terminfo `-dev` symlink here → `configure` falls back to
bundled `lib/termcap/libtermcap.a` ("using gnutermcap") → that reads
`/etc/termcap`, which does not exist → `tgetent` fails → readline
force-disables bracketed paste → Bash never emits `ESC[?2004h` → the
terminal never frames pastes.

```sh
mkdir -p .termlib
ln -sf /lib/x86_64-linux-gnu/libtinfo.so.6 .termlib/libtinfo.so
./configure LDFLAGS="-L$PWD/.termlib"     # must print "using libtinfo"
make
```

* `./config.status --recheck` is **safe** — it replays the stored `LDFLAGS`.
* A bare `./configure` is **not**.

Verify: `./bash -i` must emit `ESC[?2004h` at the first prompt.
Clean alternative: `sudo apt install libncurses-dev`.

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

---

## 4. Verify

```sh
sh tests/intellisense/run.sh
```

**11 suites, 1,105 assertions**, all must pass:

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

`run.sh` additionally re-runs `lifetime` and `efficiency` under
**AddressSanitizer + UndefinedBehaviorSanitizer** when available. Without
instrumentation a freed entry usually still returns plausible bytes and
those suites pass with the defect present.

> `run.sh` has **one** shared source definition (`DATA_SRC` plus per-layer
> additions). It used to carry seven duplicated lists, which caused two
> build breaks in a single session. Do not reintroduce per-suite lists.

### Upstream regression suite

```sh
cd tests && sh run-all          # must exit 0 with zero diffs
```

### Manual smoke checks

```sh
./bash --norc -i                      # never chsh, never touch /bin/bash
./bash -c 'echo $((6*7))'             # must be 42 and nothing else
BASH_INTELLISENSE=0 ./bash -i         # kill switch
./bash -ic 'type pkg; type lsi'       # both "shell builtin"
```

### Writing tests here

* **Timing-sensitive tests: run 3+ times.**
* **`Term.pump()` cannot space keystrokes** — its `select` has 50 ms
  granularity, so `pump(0.008)` really sleeps up to 50 ms and lands on the
  debounce boundary. Sleep for the gap and drain non-blocking
  (`type_spaced`).
* **Count popup redraws by counting DSR probes (`\x1b[6n`)** — every draw
  begins with one.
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
  → rl_redisplay_function = sugg_redisplay_hook()      [suggestion.c]
      ├─ bail: recursion, feature off, popup unusable, RL_STATE_DONE,
      │        isearch, completion, history browsing, suppressed
      ├─ build a "point:line" signature of the edit state
      ├─ signature unchanged → cheap repaint with current highlight
      └─ signature changed  → debounce_defer_p()
            ├─ input queued or arriving within the settle window
            │     → return; the request stays outstanding
            └─ settled → compute_items() → sugg_popup_draw()
```

### 5.1 ACTIVE — 9 modules in the live path

| File | Lines (c+h) | Responsibility |
|---|---|---|
| `suggestion.c/.h` | 1632+93 | engine and readline glue: redisplay hook, four modes, `cmd_arg_types[]`, bindings, accept/preview, debounce |
| `popup.c/.h` | 1320+58 | renderer: plain VT100/ECMA-48, one `write(2)` per frame, DSR round trip, layout, scrollbar |
| `descriptions.c/.h` | 2952+95 | 2504 curated rows: command descriptions, family patterns, popularity tiers, flag tables. Static data only |
| `matcher.c/.h` | 499+58 | trie over `$PATH` plus registered builtins/keywords; rebuilt only when `$PATH` changes |
| `fuzzy.c/.h` | 372+48 | optimal string alignment (Levenshtein + transposition), fallback tier only |
| `cache.c/.h` | 354+57 | mtime-validated directory cache + generation-checked result LRU |
| `ranking.c/.h` | 330+59 | per-session frequency/recency, RAM only |
| `fileicons.c/.h` | 196+32 | extension/filename → icon class; drives `lsi` |
| `histmatch.c/.h` | 64+41 | promoted lines, read out of `ranking.c` — **not** the shell's history list |

### 5.2 UNWIRED — built, tested, not connected

| File | Lines (c+h) | Responsibility |
|---|---|---|
| `pcache.c/.h` | 966+207 | persistent on-disk cache: sharded, versioned, atomic writes |
| `incremental.c/.h` | 883+220 | change detection and targeted incremental updates |
| `prefixidx.c/.h` | 807+223 | sorted-array prefix indexes yielding ranges, zero-copy |
| `suggcache.c/.h` | 696+231 | in-memory result cache, hash + intrusive LRU |
| `datastore.c/.h` | 521+161 | storage interface + in-memory backend |
| `suggdb.c/.h` | 422+172 | command and option databases; owns the lifetime hook |
| `lazydesc.c/.h` | 407+122 | deferred, once-only description resolution |
| `strpool.c/.h` | 274+87 | interning for repeated strings |
| `suggmodel.c/.h` | 273+157 | `sugg_entry_t`: one record for every suggestion kind |
| `resultwin.c/.h` | 258+113 | bounded selection of the visible window |
| `dbversion.c/.h` | 82+76 | schema version and compatibility policy |

They *are* connected to each other (`strpool` ← `suggmodel` ← everything
else). They are simply not connected to the shell. See
[§0](#0-the-one-thing-to-read-before-deleting-anything).

### 5.3 REMOVED permanently — do not re-add

* `cheats.c/.h` — superseded by the flag tables in `descriptions.c`.
* the `whatis(1)` live lookup in `descriptions.c` — it contained a
  `fork`/`execlp` that would have violated invariant 2.
* `SUGG_HIST_SCAN` — referenced only by a stale comment.
* `lib/readline/intellisense/` — an empty directory.
* popup icons — `popup.c:1138` pins `iconw = 0`.

### Modes — [suggestion.c:76-80](../lib/readline/suggestion.c#L76-L80)

| Mode | Value | Trigger | Provider |
|---|---|---|---|
| `SUGG_MODE_NONE` | 0 | nothing to show | — |
| `SUGG_MODE_CMD` | 1 | cursor inside the first word | `matcher` + `histmatch` + `fuzzy` |
| `SUGG_MODE_CD` | 2 | first word declares `SUGG_ARG_DIR` | `cache` |
| `SUGG_MODE_ARG` | 3 | command word complete | `descriptions` flag tables |
| `SUGG_MODE_FILE` | 4 | first word declares `SUGG_ARG_FILE` | `cache` + `fileicons` |

There are **four** modes plus NONE. There is no `SUGG_MODE_LIST`, and no
`sysprov.c` — neither has ever existed in this tree.

### Argument types — [suggestion.c:379-381](../lib/readline/suggestion.c#L379-L381)

`SUGG_ARG_NONE` (0) · `SUGG_ARG_DIR` (1) · `SUGG_ARG_FILE` (2). Three, not
four; there is no `SUGG_ARG_FILE_ONLY`.

What a command "expects" is **data, not code**: `cmd_arg_types[]`
([suggestion.c:390](../lib/readline/suggestion.c#L390)) maps a name to a
type; `sugg_arg_type()`
([suggestion.c:419](../lib/readline/suggestion.c#L419)) is the only lookup.
It is the only dispatch table — there is no `cmd_flag_types[]` or
`cmd_sub_types[]`.

### Tuning constants

| Constant | Value | Defined at |
|---|---|---|
| `SUGG_MAX_ITEMS` | 128 | [suggestion.h:71](../lib/readline/suggestion.h#L71) |
| `SUGG_POPUP_VISIBLE` | 8 | [suggestion.h:72](../lib/readline/suggestion.h#L72) |
| `SUGG_DEBOUNCE_DEFAULT_MS` | 50 | [suggestion.c:886](../lib/readline/suggestion.c#L886) |
| `SUGG_DEBOUNCE_MAX_MS` | 1000 | [suggestion.c:887](../lib/readline/suggestion.c#L887) |
| `SUGG_HIST_SHOW` | 4 | [histmatch.h:25](../lib/readline/histmatch.h#L25) |
| `SUGG_HIST_MIN_USES` | 3 | [histmatch.h:26](../lib/readline/histmatch.h#L26) |
| `SUGG_FUZZY_MIN_EXACT` | 5 | [fuzzy.h:32](../lib/readline/fuzzy.h#L32) |
| `DSR_MAX_FAILURES` | 3 | [popup.c:76](../lib/readline/popup.c#L76) |
| `SUGG_CACHE_DEFAULT_ENTRIES` | 256 | [suggcache.h:67](../lib/readline/suggcache.h#L67) |
| `SUGG_CACHE_DEFAULT_BYTES` | 512 KiB | [suggcache.h:68](../lib/readline/suggcache.h#L68) |
| `SUGG_INDEX_SCAN_MAX` | 32 | [prefixidx.h:74](../lib/readline/prefixidx.h#L74) |
| `SUGG_INDEX_MAX_REGISTERED` | 128 | [prefixidx.h:79](../lib/readline/prefixidx.h#L79) |
| `SUGG_WINDOW_MAX_RANK` | 4096 | [resultwin.h:66](../lib/readline/resultwin.h#L66) |
| `SUGG_PCACHE_MAX_SHARDS` | 512 | [pcache.h:73](../lib/readline/pcache.h#L73) |
| `SUGG_WATCH_MAX` | 64 | [incremental.h:75](../lib/readline/incremental.h#L75) |
| `SUGG_LAZY_MAX_NAME` | 256 | [lazydesc.h:64](../lib/readline/lazydesc.h#L64) |
| `SUGG_DB_VERSION_MAJOR` | 1 | [dbversion.h:42](../lib/readline/dbversion.h#L42) |

`SUGG_HIST_MIN_USES` is `3` and the test is `freq <= min_uses → skip`, so a
line appears from its **4th** use. Intended, and covered by tests.

### Integration points into unmodified shell code

Four upstream tracked files differ from vanilla:

| File | What was added |
|---|---|
| [bashline.c](../bashline.c) | `sugg_initialize()` ([:650](../bashline.c#L650)), matcher seeding ([:663-665](../bashline.c#L663-L665)), `ls`=`lsi` alias ([:678-680](../bashline.c#L678-L680)), `pkg` aliases ([:691-706](../bashline.c#L691-L706)). **The only touch point in the shell core.** |
| [lib/readline/Makefile.in](../lib/readline/Makefile.in) | `SUGGOBJ` ([:110-111](../lib/readline/Makefile.in#L110-L111)) — 20 objects — and dependency rules |
| [Makefile.in](../Makefile.in) | `pkgmgr.c`/`.o`, readline source/object lists |
| [builtins/Makefile.in](../builtins/Makefile.in) | `pkg.def` and `lsi.def` wiring |

The parser, command execution and shell semantics are untouched.

### Environment variables

| Variable | Read at | Effect |
|---|---|---|
| `BASH_INTELLISENSE` | [suggestion.c:1605](../lib/readline/suggestion.c#L1605) | `0`/`no`/`off` disables the popup |
| `BASH_INTELLISENSE_DEBOUNCE_MS` | [suggestion.c:896](../lib/readline/suggestion.c#L896) | settle interval; default 50, 0 off, max 1000 |
| `BASH_INTELLISENSE_FUZZY` | [fuzzy.c:285](../lib/readline/fuzzy.c#L285) | `0` disables typo matching |
| `BASH_INTELLISENSE_ICONS` | [popup.c:603](../lib/readline/popup.c#L603) | `nerd` (default) / `emoji` / `fa` — **affects `lsi` only** |
| `BASH_INTELLISENSE_THEME` | [popup.c:651](../lib/readline/popup.c#L651) | `box` / `flat`; default flat in UTF-8 |
| `BASH_INTELLISENSE_ICON_COLOR` | [builtins/lsi.def:107](../builtins/lsi.def#L107) | 256-colour index, or `type` |
| `BASH_INTELLISENSE_LS` | [bashline.c:678](../bashline.c#L678) | `0` suppresses the `ls`=`lsi` alias |
| `BASH_PKG_ALIASES` | [bashline.c:691](../bashline.c#L691) | `0` suppresses the `pkg` aliases |

Read through `sh_get_env_value()` in readline files, `get_string_value()` in
shell files.

### Software assistant

| File | Responsibility |
|---|---|
| [pkgmgr.c](../pkgmgr.c) (1230 lines) | backend: manager detection, name resolution, command builders, vendor recipes. **Executes nothing** — every function returns a string |
| [builtins/pkg.def](../builtins/pkg.def) (683 lines) | the builtin: argument parsing (`-y`, `-n`), the confirmation gate, dispatch. The **only** place a command runs, via `parse_and_execute()` |
| [builtins/lsi.def](../builtins/lsi.def) (345 lines) | icon/colour-aware `ls`; escapes only when `isatty(1)` |

Backends: `PKG_APT`, `PKG_DNF`, `PKG_YUM`, `PKG_PACMAN`, `PKG_ZYPPER`,
`PKG_APK` ([pkgmgr.h:29-34](../pkgmgr.h#L29-L34)).

---

## 6. Recipes

### Make a command suggest directories or files

One table row. Do not add a branch.

```c
/* suggestion.c, cmd_arg_types[] ~line 390 */
{ "mycmd", SUGG_ARG_DIR },      /* or SUGG_ARG_FILE */
```

### Add a command description or flag hints

Add rows to the tables in [descriptions.c](../lib/readline/descriptions.c).
Style is enforced: **short imperative phrase, capitalised, no trailing
period** — "List files", "Change directory". If you do not know what a
command does, **leave it out** — a blank is correct; invented text is a
defect.

### Add a new module

1. Create `lib/readline/<name>.c` / `.h` — **flat**.
2. Add `<name>.o` to `SUGGOBJ`
   ([lib/readline/Makefile.in:110](../lib/readline/Makefile.in#L110)) and a
   dependency rule.
3. Add the source and header to the readline lists in
   [Makefile.in](../Makefile.in).
4. `./config.status lib/readline/Makefile && ./config.status Makefile`
5. Add its sources to the right variable in
   [tests/intellisense/run.sh](../tests/intellisense/run.sh) — the shared
   one, not a new per-suite list.
6. `make`

Skipping step 4 produces an `undefined reference` for a file you know you
added.

### Debug a popup rendering problem

* Capture the byte stream with the pty harness; do not eyeball a terminal.
* Every frame starts with `\x1b[6n`; count them to count draws.
* The frame must be a clean rectangle: one width for every row, never wider
  than the terminal. Erase stale rows when the frame moves or shrinks.
* Bytes read while waiting for a DSR reply must be pushed back with
  `rl_stuff_char`.

---

## 7. Two data-handling rules

**Persistence.** Ranking and history are RAM-only, session-scoped, gone on
exit — nothing about what the user types is ever written. `pcache.c` is the
one exception and persists *discovered* data only (command names,
normalized descriptions, option tables) under
`$XDG_CACHE_HOME/bash-intellisense`. It is never authoritative: everything
can be rebuilt from the providers, it is validated on load against a schema
version, a source identity and a checksum, anything failing validation is
deleted rather than repaired, writes are atomic via `rename`, and the
directory is created lazily so startup does no I/O.

**Lazy descriptions.** `sugg_lazy_peek` answers only from what is already
stored and **never** resolves, forks or blocks — it is the one a drawing
path may call. `sugg_lazy_resolve` may invoke the resolver and belongs
outside redisplay entirely. Resolution happens at most once per name,
*including* names that turn out to have no description — otherwise the most
expensive answer in the system would be re-derived on every keystroke.

---

## 8. Known dead ends

Recorded so nobody rediscovers them.

1. **Stale comment at [popup.c:591](../lib/readline/popup.c#L591)** — says
   `0 = emoji (default)`, but `icon_set()` returns `ICONS_NERD` when the
   variable is unset. The code is right; the comment is wrong.
2. **Popup width can grow while scrolling, in principle.** Descriptions are
   resolved lazily for the visible window only. Not reproduced across five
   prefixes; resolving all 128 candidates up front would cost a linear scan
   of the description table per keystroke.
3. **Root `Makefile.in` omits `descriptions.c` and `fuzzy.c`** from
   `READLINE_SOURCE`. All 11 Phase 2–7 modules *are* listed. The build works
   because `SUGGOBJ` is what compiles; this affects `make dist`/`make tags`
   only.
4. **`sugg_rank_line_uses` and `sugg_hist_mark_session_start` are dead** but
   deliberately kept — the first is half of a documented public pair, the
   second is an intentional no-op stub with a comment saying so.
5. **`OLD_CHAT_CONTEXT.md` is a `[CHAT]`-tagged transcript**, not an
   inventory. Its module table still lists `cheats.c`. Read it for
   rationale; do not read it as current state, and do not rewrite it.

---

## 9. Definition of done

- [ ] Change is confined to the isolated modules, or to one of the four
      permitted upstream files with a stated reason.
- [ ] `make` is clean — no new warnings.
- [ ] `sh tests/intellisense/run.sh` — all 11 suites pass. Timing-sensitive
      changes run 3+ times.
- [ ] Sanitized suites pass (`run.sh` does this automatically).
- [ ] `cd tests && sh run-all` — exit 0, zero diffs.
- [ ] `./bash -c 'echo $((6*7))'` → `42`, nothing else.
- [ ] `BASH_INTELLISENSE=0 ./bash -i` still works.
- [ ] `./bash -ic 'type pkg; type lsi'` → both "shell builtin".
- [ ] All [invariants](#2-hard-invariants) hold.
- [ ] Anything on the keystroke path is **measured** before and after.
- [ ] No debugging instrumentation left; rebuilt clean after removing it.
- [ ] User-visible text spell-checked; imperative, capitalised, no trailing
      period.
- [ ] Behaviour change → `README.INTELLISENSE`, root `CLAUDE.md` and this
      file updated **in the same session**.
- [ ] New durable fact or decision → recorded in [MEMORY.md](MEMORY.md).
- [ ] Nothing new was `git add`ed that is a build artifact.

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
  comparator and icon tables already exist. Extend them.
* **Respect the layering.** Layout stays separate from rendering;
  `pkgmgr.c` builds strings and `pkg.def` executes them; providers are
  selected by argument *type*, never by name.
* **Comment voice:** explain *why*, not *what*, and record the failure a
  non-obvious decision prevents.
* **Report honestly.** If tests fail, say so and show the output. If a step
  was skipped, say which.
* **`grep` here is `ugrep`** — a pattern starting with `-` needs
  `grep -e`, and `-E` is stricter about unescaped parentheses.
