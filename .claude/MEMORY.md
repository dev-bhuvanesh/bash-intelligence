# .claude/MEMORY.md — Project Memory

Durable, cross-session memory for this repository: verified state, decisions
and their reasons, traps already paid for, and open threads.

**Rules for this file**

* One entry = one durable fact. If it is only true for the current
  conversation, it does not belong here.
* Every entry carries a **verified-on** date and, where it can, a `file:line`
  anchor.
* Do not record what the repo already records — code structure, git history,
  or anything a `grep` answers in one shot. Record what is **non-obvious**:
  why a decision was made, what failed, what a document gets wrong.
* When an entry turns out to be wrong, **delete or correct it**. A stale
  memory is worse than none.
* Newest verification wins. Re-verify anything older than a few sessions
  before acting on it.

Last full verification pass: **2026-08-16**.

---

## 0 — Read this first

Two things a new session gets wrong most often:

1. **Eleven modules have no callers on purpose.** The Phase 2–7 data,
   cache, index and efficiency layers are built, tested and compiled into
   `libreadline.a`, but nothing in `suggestion.c` calls them yet. That is
   the planned state, not dead code. See **W** below before deleting
   anything.
2. **Root `CLAUDE.md` and `.claude/CLAUDE.md` are now both accurate**
   (as of 2026-08-16). They were badly divergent for several sessions;
   that is fixed. `OLD_CHAT_CONTEXT.md` is a *transcript*, not a
   description of the tree — see X3.

---

## S — State of the checkout

**S1. Branch and history.** *(verified 2026-08-16)*
Branch `dev-bhuvanesh`; only branch, no remotes. Working tree clean.
Commits, newest first:

```
bb886ac readme update
ca9b3fa code cleand up
c6cf73a Added the efficiency madules
5996630 Added the data structure
7ec2c1c Add scroll bar in popup
7358f9c Add .claude and memory.md files
005ba84 BASE: Bash 5.3 project
```

`005ba84` already contained the whole Phase-0 feature (popup engine,
matcher, cache, ranking, descriptions, and `pkg`). Everything from
`7ec2c1c` onward was added in sessions with me.

**S2. The tree IS configured and built.** *(verified 2026-08-16)*
`config.status`, `Makefile`, `config.h`, `./bash` and
`lib/readline/libreadline.a` all present; `.termlib/libtinfo.so` exists.
*This reverses the old S2, which said the tree was unconfigured.* It was
bootstrapped on 2026-08-15 with the terminfo `LDFLAGS` (D1).

**S3. Module layout is flat in `lib/readline/`.** *(verified 2026-08-16)*
There is no `intellisense/` subdirectory — an empty one existed and was
removed in the 2026-08-15 cleanup. `SUGGOBJ`
(`lib/readline/Makefile.in:110-111`) lists 20 objects, flat.

**S4. Build artifacts are committed.** *(verified 2026-08-16)*
`7ec2c1c` swept ~243 build artifacts into git — `bash`, `libreadline.a`,
`*.o`, generated `Makefile`s, `config.log`, `y.tab.o`. `.git` is ~29 MB.
*Consequence:* every rebuild shows a dozen binaries as modified, and
`git status` is permanently noisy. Flagged to the owner three times; not
acted on, because removing them is a destructive git operation on their
commits. Fix when asked: `git rm --cached` plus a `.gitignore`.

---

## W — What is wired, what is not, what is gone

**This section is the one that prevents accidental deletion.**
*(verified 2026-08-16 by `nm --undefined-only suggestion.o popup.o` for
callers, and by checking each module's symbols against the `bash`
binary.)*

### W1. ACTIVE — 9 modules, in the live keystroke path

| Module | Lines (c+h) | Role |
|---|---|---|
| `suggestion` | 1632+93 | engine, redisplay hook, modes, bindings, debounce, preview |
| `popup` | 1320+58 | renderer, layout, scrollbar, DSR round trip |
| `descriptions` | 2952+95 | 2504 curated rows: commands, families, popularity, flags |
| `matcher` | 499+58 | `$PATH` trie |
| `fuzzy` | 372+48 | typo-tolerant fallback |
| `cache` | 354+57 | directory cache + result LRU |
| `ranking` | 330+59 | frequency/recency, RAM only |
| `fileicons` | 196+32 | extension → type class for file suggestions |
| `histmatch` | 64+41 | promoted lines, read out of `ranking` |

Symbols `suggestion.o`/`popup.o` actually import: `sugg_matcher_*`,
`sugg_dircache_get`, `sugg_lru_get/put`, `sugg_rank_*`, `sugg_hist_*`,
`sugg_fuzzy_lookup`, `sugg_file_icon`, `sugg_desc_flag_list`,
`sugg_flag_description`, `sugg_cmd_description`, `sugg_universal_flag*`,
`sugg_cmd_is_noise`, `sugg_popup_*`.

### W2. UNWIRED — 11 modules, built and tested, nothing calls them

`suggmodel` (273+157), `dbversion` (82+76), `datastore` (521+161),
`suggdb` (422+172), `suggcache` (696+231), `pcache` (966+207),
`prefixidx` (807+223), `incremental` (883+220), `strpool` (274+87),
`lazydesc` (407+122), `resultwin` (258+113).

> **Zero callers is the expected state.** Every one of these is in
> `libreadline.a` and **none has a symbol in the `bash` binary** — that
> is the check to repeat (`nm bash | grep -w sugg_cmddb_add` → nothing).
> The integration phase that will call them has not been written. Do not
> delete them, their public API, their `_ready()`/`_stats()` predicates,
> or their tests on the grounds that nothing calls them.

Exception worth knowing: `suggmodel.c` **is** wired into the others —
`strpool` is called by `suggmodel`, which every unwired layer uses. They
are internally connected; they are just not connected to the shell.

### W3. REMOVED permanently *(2026-08-15 cleanup)*

* `cheats.c` / `cheats.h` — separate cheat-sheet table, superseded by the
  flag tables in `descriptions.c`. Proven dead: the only apparent outside
  reference was a *comment* in `descriptions.h`.
* ~320 lines of `whatis(1)` machinery in `descriptions.c` —
  `run_whatis()`, `sugg_live_cmd_description()`, `sanitize_and_truncate()`,
  the live cache, the spawn-gap throttle, `sugg_live_lookup_reset()` and
  its two no-op call sites. GCC proved the chain unreachable.
  **It contained a live `fork`/`execlp`** that would have violated D2 the
  moment anyone wired it back up; removing it removed the hazard, not
  just the bytes.
* `SUGG_HIST_SCAN` — a constant referenced only by a stale comment.
* The empty `lib/readline/intellisense/` directory.
* Popup icons — `popup.c:1138` pins `iconw = 0`. The icon tables remain
  part of the renderer, but no command-listing builtin uses them.

---

## D — Decisions and the failures behind them

These look arbitrary until you know what went wrong.

**D1. Link against system terminfo via `.termlib/`.** *(still current)*
No terminfo `-dev` symlink on this machine, only runtime `libtinfo.so.6`.
A bare `./configure` falls back to bundled `lib/termcap/libtermcap.a`
("using gnutermcap"), which reads a nonexistent `/etc/termcap`; `tgetent`
fails, readline force-disables bracketed paste, bash never emits
`ESC[?2004h`, and **every pasted newline executes as a real Enter**.
`./config.status --recheck` is safe (replays stored `LDFLAGS`); a bare
`./configure` is not. Verify with `./bash -i` emitting `ESC[?2004h`.

**D2. Never spawn a subprocess during redraw.**
Caused a long-running terminal-corruption bug. The 2504 curated rows in
`descriptions.c` exist precisely so the redraw path needs no external
process. This is why the `whatis` machinery was abandoned and then
deleted (W3), and why `lazydesc` splits `peek` from `resolve` (D9).

**D3. Ranking and history are never persisted.** *(amended 2026-08-15)*
RAM only, session-scoped, gone on exit.

The rule used to read "nothing is persisted to disk". That was accurate
until `pcache.c` was built, and it was left standing for several phases
while the code contradicted it — worth recording as a hazard, not just
fixing. A rule the code disagrees with is worse than no rule: the next
session either trusts it and reverts working code, or stops trusting the
document.

The exception is bounded: `pcache.c` writes *discovered data* — command
names, normalized descriptions, option tables — under
`$XDG_CACHE_HOME/bash-intellisense`. Never anything about the user's
typing. Never the source of truth; validated on load against schema
version, source identity and checksum; whatever fails validation is
deleted; writes atomic via `rename`; directory created lazily so startup
does no I/O. **The live constraint is "do not persist ranking or
history" — do not widen it back.**

**D4. `_rl_input_available()` is not a poll.**
It waits up to `_keyboard_input_timeout` (100 ms) because it disambiguates
escape sequences. Using it as a pending-input test **silently tripled the
debounce interval**. Use `select()` with your own timeout, and
`_rl_pushed_input_available()` for readline's pushback queue.

**D5. A single DSR timeout must not be fatal.**
`DSR_MAX_FAILURES` (3, `popup.c:76`) consecutive failures before the popup
disables itself for the session.

**D6. `Term.pump()` cannot space keystrokes in the pty tests.**
Its inner `select` has 50 ms granularity, so `pump(0.008)` really sleeps up
to 50 ms and "fast typing" lands exactly on the debounce boundary. Sleep
for the gap and drain non-blocking (`type_spaced`). Run timing tests 3+
times.

**D7. Several tests were correctly fixed rather than the code.**
Once arrows began previewing inline, tests that cleared the capture buffer
*between* Down and RETURN were looking in the wrong frame.

**D8. The popup renders no icons.** `popup.c:1138`, `iconw = 0`.

**D9. `lazydesc` splits peek from resolve.** `sugg_lazy_peek` answers only
from what is stored and **never** resolves, forks or blocks — it is the
one a drawing path may call. `sugg_lazy_resolve` may invoke the resolver
and belongs outside redisplay. Resolution happens at most once per name,
including for names that turn out to have no description (negative
memoization) — otherwise the most expensive answer would be re-derived
forever.

**D10. Ownership is enforced by the owner, not by callers.**
The prefix index holds borrowed `const sugg_entry_t *`. Relying on callers
to detach before removing did not work — the order is invisible at the
call site and getting it wrong is a use-after-free, which is exactly what
the first code written against that contract did. So `suggdb` announces
`SUGG_DB_ADDED` / `REMOVING` / `CLEARING` and the index detaches from the
announcement. `suggcache` does the same for evictions. **There is no
ordering left for a caller to get wrong.**

**D11. Interning covers `desc` and `parent`, not `name`.**
That is where the repetition is (measured: ~64% of string bytes in a
realistic option+directory workload were repeats). `name` is near-unique
*and* is the key everything hashes and sorts on, so interning it would add
a hash to the hot path for no gain.

---

## X — Documentation status

**X1. Root `CLAUDE.md` and `.claude/CLAUDE.md` are accurate.**
*(rewritten 2026-08-16)* The long-standing divergence — `sysprov.c`,
`SUGG_MODE_LIST`, five modes, `SUGG_ARG_FILE_ONLY`, three dispatch tables,
the `intellisense/` layout, "already configured" — is gone. Those things
never existed in this tree; they were carried over from a different or
aspirational state. **If you find yourself looking for `sysprov.c`, stop:
it has never existed here.**

**X2. `README.INTELLISENSE` is accurate.** *(rewritten 2026-08-16)* It
now documents active vs. unwired vs. removed, the persistent-cache
exception, and the lazy-peek rule. Its one mention of `cheats.c` is
deliberate — it sits in the "removed permanently" section.

**X3. `OLD_CHAT_CONTEXT.md` is a transcript, not a description.**
Every line is prefixed `[CHAT]`, marking it as what a prior conversation
*said*. Its module table (line ~156) still lists `cheats.c/.h`, which no
longer exists. **Left unmodified on purpose** — editing a transcript
falsifies the record. Read it for rationale, never as an inventory.
*Open question for the owner (O1).*

---

## E — Environment quirks of this machine

**E1. `grep` is `ugrep`.** A pattern beginning with `-` is parsed as an
option. Use `grep -e "->icon"`. It is also stricter about unescaped
parentheses in `-E` patterns than GNU grep.

**E2. No terminfo `-dev` package.** Root cause of D1. Clean fix if ever
wanted: `sudo apt install libncurses-dev`.

**E3. No `valgrind`.** Memory verification is ASan + UBSan, which
`run.sh` invokes automatically for the lifetime and efficiency suites.

**E4. Build cruft is committed, not ignored.** See S4. Do not tidy it as
a courtesy; do not `git add` more of it.

---

## T — Tests

**T1. `sh tests/intellisense/run.sh` runs 11 suites, 1,105 assertions.**
*(verified 2026-08-16)*

| Suite | Count | Covers |
|---|---|---|
| `datalayer_test.c` | 149 | model, store, databases, versioning |
| `incremental_test.c` | 140 | detection, targeting, consistency |
| `efficiency_test.c` | 130 | dedup, lazy, bounded retrieval |
| `integration_pty.py` | 120 | live shell over a pty |
| `pcache_test.c` | 101 | on-disk storage, validation, atomicity |
| `cache_test.c` | 89 | lookup, metadata, size, eviction |
| `prefixidx_test.c` | 83 | command/option/directory indexes |
| `lifetime_test.c` | 60 | ownership, use-after-free |
| `unit_bench.c` | 43 | matcher, dircache, LRU, ranking, fuzzy |

Plus sanitized re-runs of `lifetime` and `efficiency` (60 + 130 again).

**T2. `run.sh` has ONE shared source list.** `DATA_SRC` plus per-layer
additions. It used to have seven duplicated lists, and that duplication
caused two build breaks in one session (a doubled `strpool.c`, then a
missing one) — both surfacing as link errors in an *unrelated* suite.
Do not reintroduce per-suite lists.

**T3. The pty harness fakes a terminal**, answering `ESC[6n` with a
synthetic `ESC[row;colR`. Count popup redraws by counting DSR probes.

**T4. `unit_bench.c` covers only the Phase-0 data modules.**
`suggestion.c` and `popup.c` are exercised only through the pty suite —
weight manual checking accordingly when changing them.

---

## M — Measurements *(2026-08-16, this machine)*

Phase-0 path:
```
trie build, 50,000 executables    ~97 ms   (first keystroke)
steady-state lookup               ~3.2 µs
directory-cache hit               ~1.4 µs  (one stat(2))
LRU result-cache hit              ~29 ns
trie memory, 50,000 names         ~1.13 MiB, 582 mallocs
```

Unwired layers (their own suites report these):
```
prefix index, 20,000 entries      ~120 ns lookup vs ~356 µs linear scan
index memory                      8-13 bytes/entry (pointers, not copies)
in-memory cache lookup            flat 56-101 ns from 64 to 4096 entries
string interning                  98% of shared-field bytes saved
bounded retrieval                 8 of 5000 ranked ~8x cheaper than sorting all
incremental add vs full rebuild   765 ns vs 11.4 ms
```

---

## O — Open threads

**O1. `OLD_CHAT_CONTEXT.md` lists `cheats.c` as a current module.**
*(opened 2026-08-16)* It is a `[CHAT]`-tagged transcript, so editing it
falsifies the record — but a skimming reader could take its table as an
inventory, and root `CLAUDE.md` points sessions at it for rationale.
Owner's call: leave as an accurate transcript, or add a dated footnote
that `cheats.c` was since removed. **Do not silently rewrite it.**

**O2. Root `Makefile.in` omits `descriptions.c` and `fuzzy.c` from
`READLINE_SOURCE`.** *(verified 2026-08-16)* All 11 Phase 2–7 modules
*are* listed; only those two Phase-0 files are missing. The build works
because `SUGGOBJ` in `lib/readline/Makefile.in` is what compiles, and the
top level reaches `libreadline.a` through `$(LIBDEP)`. A consistency
defect affecting `make dist`/`make tags`, not a breakage.

**O3. Two genuinely dead items left in wired modules.**
`sugg_rank_line_uses` (`ranking.c`) — zero callers; the promotion path
reads `freq` directly through `sugg_rank_lines`. It is half of a
documented public pair with `sugg_rank_note_line`.
`sugg_hist_mark_session_start` — an empty function with one call site and
a comment saying it deliberately does nothing.
Both reported and deliberately not removed: deleting half a public API, or
an intentional stub, is worse than the ~20 dead lines. Revisit only if the
owner asks.

**O4. Integration has not started.** Nothing connects W2 to
`suggestion.c`. That phase is the first with real regression risk — the
five previous phases could not break the shell, because nothing called
them. When it happens, the request→memcache→pcache→index→provider flow has
to work inside a redisplay hook, under D2 and D4.
