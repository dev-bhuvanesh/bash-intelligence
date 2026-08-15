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

Last full verification pass: **2026-08-15**.

---

## S — State of the checkout

**S1. Branch and history.** *(verified 2026-08-15)*
Branch `dev-bhuvanesh`; it is the only branch and there are no remotes.
History is a single commit, `005ba84 BASE: Bash 5.3 project`. The working
tree is clean — every custom file (10 IntelliSense modules, `pkgmgr.c/.h`,
`builtins/pkg.def`, `builtins/lsi.def`, the test suite, `CLAUDE.md`,
`README.INTELLISENSE`) is committed in that one commit.
*Why it matters:* there is no per-feature commit history to bisect or read
rationale from. This file and the two `CLAUDE.md`s are the only record of
*why*.

**S2. The tree is not configured and not built.** *(verified 2026-08-15)*
No `config.status`, no generated `Makefile`, no `config.h`, no `./bash`
binary. `.termlib/` exists but is **empty**.
*Why it matters:* root `CLAUDE.md` states "this checkout is already
configured". It is not. Anything that runs `make` or the test suite must
bootstrap first — see `.claude/CLAUDE.md` §3. Configuring **without** the
terminfo `LDFLAGS` reintroduces the paste bug (D1).

**S3. IntelliSense sources are flat in `lib/readline/`.** *(verified
2026-08-15)*
Ten modules: `suggestion`, `matcher`, `cache`, `ranking`, `popup`,
`histmatch`, `descriptions`, `fileicons`, `fuzzy`. `SUGGOBJ`
(`lib/readline/Makefile.in:110`) lists exactly those ten, flat, and
`Makefile.in:314-338` references them as `$(RL_LIBSRC)/<name>.c`.
There is no `lib/readline/intellisense/` subdirectory (an empty one existed
and was removed in the 2026-08-15 cleanup).
*Why it matters:* root `CLAUDE.md` documents the `intellisense/` layout
throughout. New sources go **flat**; the build does not look in the subdir.

---

## X — Divergences between root CLAUDE.md and this tree

Root `CLAUDE.md` describes a **later, different state** of the project than
the one checked out here. Precedence when they conflict: **tree >
`.claude/CLAUDE.md` > root `CLAUDE.md`.**

**X1. `sysprov.c/.h` does not exist in this tree.** *(verified 2026-08-15)*
Root `CLAUDE.md` documents it at length — `/proc` process lists, users,
groups, systemd units, installed packages, git branches, ssh hosts — as the
provider for `SUGG_MODE_LIST`. No such file exists and `SUGGOBJ` does not
reference it. **`SUGG_MODE_LIST` does not exist either.**

**X2. Four suggestion modes, not five.** *(verified 2026-08-15,
`suggestion.c:77-81`)*
`SUGG_MODE_NONE` 0, `SUGG_MODE_CMD` 1, `SUGG_MODE_CD` 2, `SUGG_MODE_ARG` 3,
`SUGG_MODE_FILE` 4.

**X3. Three argument types, not four.** *(verified 2026-08-15,
`suggestion.c:380-382`)*
`SUGG_ARG_NONE` 0, `SUGG_ARG_DIR` 1, `SUGG_ARG_FILE` 2. There is **no**
`SUGG_ARG_FILE_ONLY`. Root `CLAUDE.md` describes `cat`, `less`, `more`,
`head`, `tail`, `wc`, `source`, `sh`, `bash` as file-only with directories
suppressed and a `want_dirs` flag on `compute_file_items()`; in this tree
they are all plain `SUGG_ARG_FILE` (`suggestion.c:400-409`) and directories
are offered.

**X4. Only one dispatch table exists.** *(verified 2026-08-15)*
`cmd_arg_types[]` (`suggestion.c:391`), read by `sugg_arg_type()`
(`suggestion.c:416`). Root `CLAUDE.md`'s `cmd_flag_types[]`,
`cmd_sub_types[]` and `context_arg_type()` — the three-table, most-specific-
first resolution giving `sudo -u` users, `systemctl start` units and
`git checkout` branches — are **not present**.

**X5. Root CLAUDE.md's git facts are wrong for this checkout.** *(verified
2026-08-15)*
It describes branch `intellisense` with three commits (`0125c4c`, `5589bb1`,
`cca626d`) and files tracked under `lib/readline/intellisense/`. See S1.

> **Open decision (see O1):** root `CLAUDE.md` is either aspirational, or
> from a sibling checkout, or this branch predates that work. Nobody has
> confirmed which. Do not "fix" root `CLAUDE.md` to match the tree without
> asking — it may be the spec for work still to be done.

---

## D — Decisions and the failures behind them

These look arbitrary until you know what went wrong.

**D1. Link against system terminfo via a local `.termlib/` symlink.**
This machine has no `-dev` symlink for the terminfo library, only the runtime
`libtinfo.so.6`. A plain `./configure` therefore falls back to the bundled
`lib/termcap/libtermcap.a` ("using gnutermcap"), which reads `/etc/termcap` —
a file that does not exist here. `tgetent` fails, readline takes its
unknown-terminal branch and force-disables bracketed paste
(`_rl_enable_bracketed_paste = 0`), Bash never emits `ESC[?2004h`, the
terminal never frames pastes, and **every pasted newline becomes a real
Enter — a multi-line paste executes itself line by line.**
Vanilla Bash behaves identically given an unframed paste; the protection is
entirely terminal-side.
*Consequence:* `./config.status --recheck` is safe (it replays the stored
`LDFLAGS`); a bare `./configure` is **not**. Verify with `./bash -i`, which
must emit `ESC[?2004h` at the first prompt.

**D2. Never spawn a subprocess during redraw.**
Doing so caused a long-running terminal-corruption bug. The ~2504 curated
rows in `descriptions.c` exist precisely so the redraw path needs no external
process. This is why the dead `whatis(1)` machinery (K2) was abandoned rather
than finished.

**D3. Ranking and history are never persisted.** *(amended 2026-08-15)*
Ranking and history data are RAM-only and session-scoped, gone on exit. An
explicit choice, not an omission.

The rule used to read "nothing is persisted to disk". That was accurate
until the persistent suggestion cache (`pcache.c`) was built, and it was
left standing for several phases while the code contradicted it — long
enough to be worth recording as a hazard rather than just fixing. A rule
the code disagrees with is worse than no rule: the next session either
trusts it and reverts working code, or stops trusting the document.

The exception is bounded and deliberate: `pcache.c` writes *discovered
data* — command names, normalized descriptions, option tables — under
`$XDG_CACHE_HOME/bash-intellisense`. It never writes anything about the
user's typing. It is never the source of truth, every byte can be rebuilt
from the providers, it is validated on load (schema version, source
identity, checksum, size), whatever fails validation is deleted, writes
are atomic via `rename`, and the directory is created lazily so startup
does no I/O.

*Why:* "do not add a cache file" was the old wording and it is now wrong.
The live constraint is narrower — **do not persist ranking or history** —
and nothing should widen it back.

**D4. `_rl_input_available()` is not a poll.**
It waits up to `_keyboard_input_timeout` (100 ms by default) because it
exists to disambiguate escape sequences. Using it as a pending-input test
**silently tripled the debounce interval**. Use a `select()` with your own
timeout, and `_rl_pushed_input_available()` (a plain index comparison) for
readline's pushback queue, which `select` cannot see.

**D5. A single DSR timeout must not be fatal.**
Cursor position comes from an `ESC[6n` round trip. A terminal that does not
answer has to degrade gracefully: the renderer tolerates `DSR_MAX_FAILURES`
(3, `popup.c:76`) consecutive failures before disabling the popup for the
session.

**D6. `Term.pump()` cannot space keystrokes in the pty tests.**
Its inner `select` has 50 ms granularity, so `pump(0.008)` really sleeps up
to 50 ms and "fast typing" lands exactly on the debounce boundary. Sleep for
the gap and drain non-blocking instead (`type_spaced`). Timing-sensitive
tests must be run 3+ times before being trusted.

**D7. Several tests were correctly fixed rather than the code.**
Once arrow keys began previewing the highlighted item inline into the edit
line, tests that cleared the capture buffer *between* Down and RETURN were
looking in the wrong frame. When a test fails after a behaviour change, work
out which of the two is wrong — do not reflexively change the code.

**D8. The popup renders no icons.** *(verified 2026-08-15, `popup.c:1034`)*
`iconw` is pinned to `0`, so the popup is plain text; directories are marked
by a trailing `/` and a text label. The icon machinery (`fileicons.c`,
`enum sugg_icon`, `BASH_INTELLISENSE_ICONS`) still drives `lsi`.

**D9. `pkgmgr.c` executes nothing.**
Every function returns a string. `builtins/pkg.def` is the **only** place a
command runs, via `parse_and_execute()`, behind a confirmation gate. Keep
the split.

---

## K — Known-broken, dead, or stale (deliberately not fixed)

**K1. `cheats.c` / `cheats.h` — REMOVED 2026-08-15.**
They were dead: `suggestion.c` included the header but never called
`sugg_cheat_lookup()` or `sugg_cheat_universal`, and flag hints come from
`descriptions.c` (`sugg_desc_flag_list`, `sugg_universal_flags`). Proven by
symbol trace — the only apparent outside reference was a *comment* in
`descriptions.h`. Files, `SUGGOBJ` entry, dependency rules and the orphaned
include are all gone.

**K2. Dead `whatis(1)` machinery in `descriptions.c` — REMOVED 2026-08-15.**
About 320 lines: `run_whatis()`, `sugg_live_cmd_description()`,
`sanitize_and_truncate()`, the live-lookup cache, the spawn-gap throttle and
`sugg_live_lookup_reset()`. GCC confirmed `sugg_live_cmd_description` was
"defined but not used", which made the whole chain beneath it unreachable.

*Worth knowing:* it contained a live `fork`/`execlp` reachable only if
someone wired it back up — a standing invitation to violate D2 from the
redraw path. Removing it removed that hazard, not just the bytes. The two
`sugg_live_lookup_reset()` call sites in `popup.c`/`suggestion.c` were
no-ops and went with it, along with seven includes that existed only for
the subprocess code.

**K3. `README.INTELLISENSE` is stale.**
Describes popup icons (removed — D8), claims emoji is the default icon mode
(the code returns nerd, `popup.c:604`), and does not mention fuzzy search,
debouncing or inline preview at all.

**K4. Stale comment at `popup.c:591`.** Says `0 = emoji (default)`;
`icon_set()` returns `ICONS_NERD` when the variable is unset. Code right,
comment wrong.

**K5. `SUGG_HIST_MIN_USES` comment is imprecise.** The constant is `3`
(`histmatch.h:28`) and the comment says "appear only after this many uses",
but the test is `freq <= min_uses → skip`, so a line appears from its **4th**
use. Behaviour intended and covered by tests; only the wording is off.

**K6. Popup width can grow while scrolling, in principle.**
Descriptions are resolved lazily for the visible window only, so `desc_col`
reflects what has been resolved so far. Not reproduced across five prefixes;
resolving all 128 candidates up front would cost a linear scan of the
description table per keystroke, so it was left alone.

**K7. `run.sh` unit-tests only six of the ten modules.** *(verified
2026-08-15)*
It compiles `matcher`, `cache`, `ranking`, `fileicons`, `descriptions`,
`fuzzy`. **`suggestion.c`, `popup.c` and `histmatch.c` have no
unit coverage** — they are exercised only through the pty suite. Weight
manual checking accordingly when a change lands in those four.

**K8. `lib/readline/intellisense/` — REMOVED 2026-08-15.** It was an empty
directory left by a layout migration that never happened on this branch.
Sources go flat in `lib/readline/`. See S3.

---

## E — Environment quirks of this machine

**E1. `grep` is `ugrep`.** *(verified 2026-08-15)*
A pattern beginning with `-` is parsed as an option and rejected with
`ugrep: invalid option`. Use `grep -e "->icon"`.

**E2. No terminfo `-dev` package installed.** Only the runtime
`libtinfo.so.6` at `/lib/x86_64-linux-gnu/`. This is the root cause of D1.
Clean fix if it is ever wanted: `sudo apt install libncurses-dev`, after
which a plain `./configure` finds `-ltinfo` on its own.

**E3. Build cruft is untracked and should stay that way.** `.o` files,
generated Makefiles, `config.h`, `config.status`, `./bash`, `.termlib/`,
`__pycache__/`. Do not tidy them up and never `git add` them.

---

## T — Test-suite facts

**T1. Two parts, both must pass.** *(verified 2026-08-15)*
`sh tests/intellisense/run.sh` builds and runs `unit_bench.c` (43 `CHECK()`
assertions plus benchmarks, including a 50,000-command benchmark asserting
sub-millisecond lookups) and then `integration_pty.py` against `./bash`.
Both print `N passed, M failed`; treat that line as authoritative rather than
any count written down here.

**T2. The pty harness fakes a terminal.** It emulates just enough VT100 to
satisfy the renderer, answering `ESC[6n` with a synthetic `ESC[row;colR`, and
asserts on the raw byte stream.

**T3. Count popup redraws by counting DSR probes (`\x1b[6n`)** — every draw
begins with one.

---

## O — Open threads

**O1. Reconcile root `CLAUDE.md` with the tree.** *(opened 2026-08-15)*
Root `CLAUDE.md` documents `sysprov.c`, five modes, `SUGG_ARG_FILE_ONLY`, the
three-table context resolution and the `intellisense/` layout — none of which
exist here (X1–X5). Three possibilities, none confirmed: it is a **spec** for
work not yet done; it was copied from a **sibling checkout**; or this branch
**predates** that work. Ask the owner before editing root `CLAUDE.md` — if it
is the spec, rewriting it to match the tree destroys the plan.

**O2. Bootstrap has never been run in this checkout.** *(opened 2026-08-15)*
Nothing here has been compiled or tested, so no claim in either `CLAUDE.md`
about runtime behaviour has been confirmed on this tree. First task that
needs a build should run `.claude/CLAUDE.md` §3 in full and record the result
here.

---

## C — Cleanup audit, 2026-08-15

**C1. What was removed, and how it was proven.**
`cheats.c/.h` (dead module), ~320 lines of `whatis(1)` machinery in
`descriptions.c`, the empty `intellisense/` directory, `SUGG_HIST_SCAN`
(a constant referenced only by a stale comment), and includes left
unused by those removals. Proof in each case was a symbol trace
(`nm --undefined-only`, `nm --defined-only` cross-referenced against every
`.c`/`.h`/`.def`/`.py` in the tree) or an explicit compiler
"defined but not used" — never "it looks unused".

**C2. What was deliberately NOT removed, and why.**
Several public symbols in the phase 2-7 data layer have no callers:
`sugg_lazy_ready`, `sugg_incr_ready`, `sugg_index_update`,
`sugg_optindex_remove`, `sugg_entry_same`, `sugg_intern_bytes`,
`sugg_watch_path` and others. **These are not dead — they are not yet
wired.** Those layers are built and tested but deliberately not
integrated into `suggestion.c`, so "no callers" is their expected state
and removing them would delete the API the integration phase is meant to
use. Do not "clean up" this list without checking integration status
first.

**C3. Genuinely dead but left alone, on purpose.**
* `sugg_rank_line_uses` (`ranking.c`) — zero callers; the promotion path
  reads `freq` directly through `sugg_rank_lines`. It is half of a
  documented public pair with `sugg_rank_note_line`, in a module that
  *is* wired, so removing half an API was judged worse than the ~13 dead
  lines.
* `sugg_hist_mark_session_start` — an empty function with one call site
  in `suggestion.c` and a comment explaining that it deliberately does
  nothing. An intentional stub, not an oversight.

**C4. Duplication left in place.** FNV-1a is implemented separately in
`suggmodel.c`, `strpool.c`, `lazydesc.c` and `pcache.c`. Each copy is
`static` and a few lines; consolidating would create a cross-module
dependency for no measurable gain, and the brief was to remove dead code,
not to refactor working code.
