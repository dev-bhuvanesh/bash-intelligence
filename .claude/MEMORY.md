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

Last full verification pass: **2026-12-09**.

---

## 0 — Read this first

Three things a new session gets wrong most often:

1. **Twelve modules have no callers on purpose.** The Phase 2–7 data,
   cache, index and efficiency layers are built, tested and compiled into
   `libreadline.a`, but nothing in `suggestion.c` calls them yet. That is
   the planned state, not dead code. See **W** below before deleting
   anything.
2. **A fresh clone is not built.** Build products stopped being tracked in
   `698dddc`; run `./configure && make` before anything that needs
   `./bash` (S2, D1).
3. **`OLD_CHAT_CONTEXT.md` is a transcript**, not a description of the
   tree — see X3. Root `CLAUDE.md`, `.claude/CLAUDE.md` and
   `README.INTELLISENSE` were all re-verified against the code on
   2026-12-09.

---

## S — State of the checkout

**S1. History.** *(verified 2026-12-09)*
`origin` is GitHub `dev-bhuvanesh/bash-intelligence`. `005ba84` already
contained the whole Phase-0 feature (popup engine, matcher, cache, ranking,
descriptions, and `pkg`). `698dddc` onwards is the December 2026
architecture-audit remediation; each commit message records the defect it
fixes, how it was reproduced and what was measured.

**S2. Nothing generated is tracked.** *(verified 2026-12-09)*
`698dddc` untracked 273 configure and make products and added a
`.gitignore`. They recorded the original machine's absolute build directory
(`/home/pr/bash-5.3`), so an in-place `make` in any other clone failed
before compiling anything. Upstream-distributed generated files that
`MANIFEST` lists (`configure`, `y.tab.c`, `y.tab.h`, `parser-built`) stay
tracked, as does the `.termlib/libtinfo.so` shim. *Consequence for anyone
pulling it:* the untracked files disappear from their working tree, so they
must reconfigure (D1) and rebuild.

**S3. Module layout is flat in `lib/readline/`.** *(verified 2026-12-09)*
There is no `intellisense/` subdirectory. `SUGGOBJ`
(`lib/readline/Makefile.in:117-118`) lists 22 objects, flat: 11 active,
11 unwired.

**S4. Five upstream files differ from vanilla.** *(verified 2026-12-13
against the release, and again against it at patch level 9 once O7 was
closed)* `bashline.c`, `Makefile.in`, `builtins/Makefile.in`,
`lib/readline/Makefile.in` and, since `2c18b7c`, `MANIFEST` (without the
feature's files a `support/mkclone` tree could not build). Every change
in them is an addition; the only `-` lines are upstream lines that
gained a continuation backslash. `upstream_diff.py` enforces it. The
base commit `005ba84` matched the release on every other file,
autoconf leftovers included, so it was made from the real tarball.

---

## W — What is wired, what is not, what is gone

**This section is the one that prevents accidental deletion.**
*(verified 2026-12-09 by `nm --undefined-only suggestion.o popup.o` for
callers, and by checking unwired symbols against the `bash` binary.)*

### W1. ACTIVE — 11 modules, in the live keystroke path

| Module | Lines (c+h) | Role |
|---|---|---|
| `suggestion` | 2417+112 | engine, redisplay hook, modes, bindings, debounce, preview, per-line lifecycle |
| `descriptions` | 3146+95 | 2,256 command rows, 90 families, popularity, 28 flag tables, sorted indexes |
| `popup` | 1356+75 | renderer, layout, scrollbar, escaping; no terminal queries |
| `matcher` | 577+66 | `$PATH` trie with per-directory stamps |
| `ranking` | 405+66 | frequency/recency, RAM only, bounded |
| `cache` | 374+60 | directory cache keyed by device/inode + result LRU |
| `fuzzy` | 372+48 | typo-tolerant fallback |
| `ctxparse` | 357+50 | which command the cursor is in |
| `fileicons` | 196+32 | extension → type class for file suggestions |
| `dirstamp` | 94+77 | directory stamps, used by `cache` and `matcher` |
| `histmatch` | 64+41 | promoted lines, read out of `ranking` |

Symbols `suggestion.o`/`popup.o` import from the feature:
`sugg_matcher_{add,generation,known,lookup,revalidate}`,
`sugg_dircache_get`, `sugg_lru_{get,put,flush}`,
`sugg_rank_{note_line,note_use,sort,stats}`, `sugg_hist_lookup`,
`sugg_hist_mark_session_start`, `sugg_fuzzy_lookup`, `sugg_file_icon`,
`sugg_parse_context`, `sugg_desc_flag_list`, `sugg_flag_description`,
`sugg_cmd_description`, `sugg_cmd_is_noise`, `sugg_universal_flag*`,
`sugg_popup_*`.

### W2. UNWIRED — 12 modules, built and tested, nothing calls them

`suggmodel` (273+157), `dbversion` (82+76), `datastore` (521+161),
`suggdb` (485+183), `suggcache` (742+241), `pcache` (1215+236),
`prefixidx` (808+227), `incremental` (920+227), `strpool` (274+87),
`lazydesc` (407+122), `resultwin` (321+117), `sugglayer` (189+55), the
one setup point that brings the rest up in order and backs out whole.

> **Zero callers is the expected state.** Every one of these is in
> `libreadline.a` and **none has a symbol in the `bash` binary** — that
> is the check to repeat (`nm bash | grep -w sugg_cmddb_add` → nothing).
> The integration phase that will call them has not been written. Do not
> delete them, their public API, their `_ready()`/`_stats()` predicates,
> or their tests on the grounds that nothing calls them.

Exception worth knowing: `suggmodel.c` **is** wired into the others —
`strpool` is called by `suggmodel`, which every unwired layer uses. They
are internally connected; they are just not connected to the shell.

### W3. REMOVED permanently

* `cheats.c` / `cheats.h` *(2026-08-15)* — separate cheat-sheet table,
  superseded by the flag tables in `descriptions.c`.
* ~320 lines of `whatis(1)` machinery in `descriptions.c` *(2026-08-15)*.
  **It contained a live `fork`/`execlp`** that would have violated D2 the
  moment anyone wired it back up.
* The DSR (`ESC[6n`) cursor-position round trip and `DSR_MAX_FAILURES`
  *(2026-12, `45ff5fd`)* — see D5.
* `SUGG_HIST_SCAN`, the empty `lib/readline/intellisense/` directory.
* Popup icons — `iconw = 0` was pinned from early on, so the glyph
  tables, `BASH_INTELLISENSE_ICONS` and the icon-column plumbing were
  unreachable; all of it was deleted on 2026-12-15 (see D8).

---

## D — Decisions and the failures behind them

These look arbitrary until you know what went wrong.

**D1. Terminfo must be found by configure.** *(still current, 2026-12-09)*
On the original machine there is no terminfo `-dev` symlink, only runtime
`libtinfo.so.6`. A bare `./configure` falls back to bundled
`lib/termcap/libtermcap.a` ("using gnutermcap"), which reads a nonexistent
`/etc/termcap`; `tgetent` fails, readline force-disables bracketed paste,
bash never emits `ESC[?2004h`, and **every pasted newline executes as a
real Enter**. Fix there: `./configure LDFLAGS="-L$PWD/.termlib"`.
Cloud containers have `libtermcap.so` → `libtinfo.so` and CI installs
`libncurses-dev`, so plain `./configure` works ("using libtermcap"). The
pty suite now fails on a gnutermcap build ("paste: the first prompt asks
the terminal to frame pastes"); the older paste checks framed the paste
themselves and passed on such a build.

**D2. Never spawn a subprocess during redraw.**
Caused a long-running terminal-corruption bug. The curated rows in
`descriptions.c` exist precisely so the redraw path needs no external
process. This is why the `whatis` machinery was abandoned and then
deleted (W3), and why `lazydesc` splits `peek` from `resolve` (D9).

**D3. Ranking and history are never persisted.** *(amended 2026-12-09)*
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
version, source identity and checksum. Since `900691b`: only *damaged*
shards are deleted (an intact shard for another `$PATH`, binary or build is
left alone — deleting those made two shells with different `$PATH`s destroy
each other's cache); every write uses its own `O_EXCL` dot-named temporary
(a fixed name let a planted link be followed and truncated); the directory
must be a real, user-owned, not group/other-writable directory; the sweep
removes only names pcache writes. **The live constraint is "do not persist
ranking or history" — do not widen it back.**

**D4. `_rl_input_available()` is not a poll.** *(still current)*
It waits up to `_keyboard_input_timeout` (100 ms) because it disambiguates
escape sequences. Using it as a pending-input test **silently tripled the
debounce interval** — and the code was found still doing so in December
2026 (key-to-frame 151 ms at a 50 ms setting). `debounce_defer_p()` now
checks `rl_pending_input`, `_rl_pushed_input_available()` and
`_rl_input_queued(0)` (`suggestion.c:1587-1588`), and keyboard macros skip
the debounce entirely (a 38-key macro took 5.62 s).

**D5. The renderer never queries the terminal.** *(2026-12, replaces the
old DSR rule)* Every frame and every clear used to send `ESC[6n` and wait
for the reply: a late reply was typed into the edit line, and ten Down
presses took 1.4 s over a 150 ms link. Frames are now placed relative to
the rows readline itself drew. Do not reintroduce a terminal query.

**D6. `Term.pump()` cannot space keystrokes in the pty tests.**
Its inner `select` has 20 ms granularity, so a short pump really sleeps
longer and "fast typing" lands on the debounce boundary. Sleep for the gap
and drain non-blocking (`type_spaced`). Run timing tests 3+ times.

**D7. Several tests were correctly fixed rather than the code.**
Once arrows began previewing inline, tests that cleared the capture buffer
*between* Down and RETURN were looking in the wrong frame.

**D8. The popup renders no icons.** No layout reserves an icon column,
and since 2026-12-15 the glyph tables and `BASH_INTELLISENSE_ICONS` are
gone too. A class shows as its type label, its name colour (flat theme)
and, when `sugg_icon_dir_p()` says it is directory-like, a trailing `/`.
Both themes share one layout (`compute_layout`): the box theme once
measured names alone and drew no descriptions.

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
call site and getting it wrong is a use-after-free. So `suggdb` announces
`SUGG_DB_ADDED` / `REMOVING` / `CLEARING` and the index detaches from the
announcement; `suggcache` does the same for evictions. *(amended
2026-12-09)* The index listens through **observer lists**
(`sugg_db_add_observer`, `sugg_cache_add_evict_observer`), not the single
hook slot: any later `sugg_db_set_event_hook` call used to detach it
silently, and the next removal was a heap-use-after-free under ASan.

**D11. Interning covers `desc` and `parent`, not `name`.**
That is where the repetition is (measured: ~64% of string bytes in a
realistic option+directory workload were repeats). `name` is near-unique
*and* is the key everything hashes and sorts on, so interning it would add
a hash to the hot path for no gain.

**D12. A line is learned only once the shell has kept it.** *(2026-12)*
The engine used to learn every RETURN, so a command typed with a leading
space to keep it out of history — a password on a command line — came back
as a suggestion. `history_settle()` (`suggestion.c:1365`) learns a line only
if the shell's history list grew by it (or folded it into a duplicate).

**D13. Fall-throughs run the key's previous binding.** *(2026-12)*
They used to be hard-coded stock functions, which silently overrode the
user's inputrc bindings for the arrows, TAB, RETURN, space and Backspace.
The engine now captures what each key did before it bound it, and its
commands are named (`intellisense-*`) so they can be bound in turn. A bare
ESC is never bound: in vi mode binding it made insert mode inescapable.

**D14. "The command" is the one under the cursor.** *(2026-12, `bf01ea1`)*
The engine took the line's first word, so `cat x | grep -` offered cat's
flags and a quoted commit message got git subcommands. `ctxparse.c` is a
heuristic over the typed text, not the shell's parser; when unsure it
answers "nothing" rather than guess. *(2026-12-13)* Ranking learns from the
same walk: every command word of a kept line counts (O5).

**D15. Browsing is a move of the history position, not a key.**
*(2026-12-14, `dedca99`)* Only the engine's arrows used to set
`hist_browsing`, so C-p, a search ended mid-word with ESC or C-j,
operate-and-get-next and vi's `k` recalled a line under a popup, and the
next Up wrote a suggestion over it (`zzhr` became `zzhr_bzhr`). In readline
8.3 every history command moves `where_history()` — the non-incremental and
prefix searches too, through `make_history_line_current` — and an aborted
search does not, so the hook latches on a move. `line_begin()` measures
from `history_length`, where readline starts each line, so
operate-and-get-next's pre-loaded line counts. An empty line ends browsing.

**D16. The terminal's special characters belong to readline.**
*(2026-12-14, `dedca99`)* With `bind-tty-special-chars` on (the default),
`rl_prep_terminal` rebinds the erase, kill, word-erase and literal-next
characters at every prompt, over whatever was bound. The engine's binding
of the erase character — DEL on most terminals — has therefore never run:
BACKSPACE did not end browsing, though the docs said it did. Such a key is
recognised by `rl_last_func` instead (`rl_rubout` for BACKSPACE).

**D17. The command provider ranks every match, but walks only a
popup's worth.** *(2026-12-15)* It used to rank the alphabetically first
512 matches, so under a short prefix a command used daily but late in
the alphabet never reached the top. Ranking every match through the
bounded selection (`sugg_rank_top_*`) cost 4.7 ms per cache miss for a
one-letter prefix on the 50,000-command bench, against 0.29 ms before.
What makes the walk short: a name that is not the prefix, has no
recorded use and is not in the popularity table ties with every other
such name on all but byte order, which is the trie's own order. So the
walk stops after `SUGG_MAX_ITEMS` names and adds the used and popular
names past that point, found directly (`sugg_rank_foreach_used`,
`sugg_popular_foreach`). End to end through `sugg_compute`, a miss now
costs 0.09-0.24 ms for every prefix, below the old provider's 0.11-0.55.
If the comparator ever gains a key that is not "used" or "popular",
this stopping rule has to learn it too.

**D18. The shell's names are asked for at every prompt.** *(2026-12-15)*
Builtins and a hard-coded list of reserved words used to be registered
once, at startup, so a function or alias defined at the prompt was
never offered and a builtin disabled with `enable -n` always was.
`bash_sugg_names()` now lists enabled builtins, `word_token_alist`'s
alphabetic words, aliases and functions (not `_helpers`) at the start
of every command line; the matcher compares the set with the last one
(one `memcmp` when nothing changed) and patches the trie in place when
it did, with a terminal bit per reason so a program on `$PATH` survives
a function of the same name being unset. Cost at the prompt with 300
functions and 50 aliases: 0.41 -> 0.48 ms median; nothing per keystroke.
The same change put the engine glue under `HAVE_SUGG_ENGINE` (3.5 in
`.claude/CLAUDE.md`), because the engine needs readline internals.

**D19. `pkg` has one table of spellings, and a download is taken only
where it can run.** *(2026-12-15)* The package names, the vendor
repositories and the download database each kept their own spellings
(duplicate rows, a hard-coded `repo_canonical_name()`, a `|`-separated
column), and they had drifted: "code" reached the VS Code snap but not
Microsoft's repository. `pkg_spellings[]` now maps every spelling to the
one name all three tables are keyed by; a spelling is a name for
people, so software with no package row still resolves to what the user
typed. Install preferred the download everywhere, which made every
dnf and zypper repository recipe unreachable: Fedora was offered
Chrome's `.deb`, a system without snapd a snap. `pkg_download_usable()`
now limits a row to the package manager it needs (`only`) and a snap to
where `snap` is on `PATH`. Once reachable, the dnf recipes turned out
broken: `dnf config-manager --add-repo` is gone in DNF5 (Fedora 41+),
and Chrome's added no key. They now import the key and write the
`.repo` file, as Microsoft documents for VS Code. Two data corrections
rode along: on pacman VS Code is `code` (Arch's own build; the AUR name
was never installable by pacman), and "notepadqq", a different editor,
no longer installs Notepad++. apk gained a column, filled only where
Alpine's name is certain (`build-base`, `docker`, `docker-cli-compose`)
or the software is certainly not packaged there.

**D20. One hash, one noise rule table.** *(2026-12-15)* Five modules
(`ranking`, `suggmodel`, `strpool`, `lazydesc`, `pcache`) carried their
own FNV-1a. `pcache`'s copy is an on-disk checksum, so a copy that
drifted would turn every saved shard into a "damaged" one and delete
it. They now share `sugghash.c`, pinned by known answers in
`unit_bench.c`; `sugg_entry_hash` was checked equal to the old code on
3,564 inputs, and an interleaved A/B of ranking and the provider showed
no cost. `sugg_cmd_is_noise()` became a table of suffix and infix rules
(`noise_rules[]` in `descriptions.c`), checked equal to the old branches
on 1,526 `$PATH` names.

---

## X — Documentation status

**X1. Root `CLAUDE.md` and `.claude/CLAUDE.md` are accurate.**
*(re-verified 2026-12-09)* Earlier versions described things that never
existed here (`sysprov.c`, `SUGG_MODE_LIST`, `SUGG_ARG_FILE_ONLY`, three
dispatch tables, an `intellisense/` layout). **If you find yourself looking
for `sysprov.c`, stop: it has never existed here.** The December audit
found the August rewrite had drifted again within weeks (anchors ~270
lines off, invariants the code violated), which is why each now carries a
verification date.

**X2. `README.INTELLISENSE` is accurate.** *(re-verified 2026-12-09)* It
documents active vs. unwired vs. removed, the persistent-cache exception,
the lazy-peek rule, the named key commands and the context rules. Its one
mention of `cheats.c` is deliberate — it sits in the "removed permanently"
section.

**X3. `OLD_CHAT_CONTEXT.md` is a transcript, not a description.**
Every line is prefixed `[CHAT]`, marking it as what a prior conversation
*said*. Its module table (line ~156) still lists `cheats.c/.h`, which no
longer exists. **Left unmodified on purpose** — editing a transcript
falsifies the record. Read it for rationale, never as an inventory.
*Open question for the owner (O1).*

---

## E — Environment quirks

**E1. `grep` differs.** The original machine has `ugrep`: a pattern
beginning with `-` is parsed as an option (use `grep -e "->icon"`), and it
is stricter about unescaped parentheses in `-E` patterns. Cloud containers
have GNU grep 3.11.

**E2. No terminfo `-dev` package on the original machine.** Root cause of
D1. Clean fix if ever wanted: `sudo apt install libncurses-dev`.

**E3. Sanitizers are the memory check.** The original machine has no
`valgrind`; `run.sh` runs ASan + UBSan for the lifetime and efficiency
suites everywhere. (Cloud containers do have `valgrind`.)

**E4. Running as root changes some checks.** In containers the suites run
as root, where a 0500 directory does not stop writes: `pcache_test.c` skips
its read-only-directory check and adds ownership checks instead, and says
so. Counts happen to come out equal (131 both as root here and as the
`runner` user in CI).

**E5. GNU hosts are unreachable from cloud sessions; Ubuntu's archive is
not.** *(2026-12-13)* ftp.gnu.org and its mirrors are refused by the
proxy. archive.ubuntu.com serves files over HTTPS (directory listings
answer 403), and the container's `ubuntu-archive-keyring.gpg` verifies
`dists/*/InRelease`, whose hashes pin `Sources.xz`, whose hashes pin
each source file. That is how `upstream-bash-5.3.sha256` was made. The
same chain pins the `.debian.tar.xz`, whose `debian/patches/bash53-00N.diff`
are upstream's official patches (each opens with upstream's "BASH PATCH
REPORT") redone as `-p1` diffs; each bumps `PATCHLEVEL`, so they apply
only in order.

---

## T — Tests

**T1. `sh tests/intellisense/run.sh` runs 13 suites — 15 runs with the
two sanitizer passes — 1,404 assertions.** *(verified 2026-12-14,
locally and in CI run `49182247008`)*

| Suite | Count |
|---|---|
| `integration_pty.py` | 189 |
| `incremental_test.c` | 155 |
| `datalayer_test.c` | 149 |
| `efficiency_test.c` | 132 (+132 sanitized) |
| `pcache_test.c` | 131 |
| `unit_bench.c` | 98 |
| `suggcache_test.c` | 89 |
| `prefixidx_test.c` | 83 |
| `lifetime_test.c` | 75 (+75 sanitized) |
| `pkgmgr_test.c` | 45 |
| `pkg_builtin_test.py` | 28 |
| `tables_lint.py` | 14 |
| `upstream_diff.py` | 9 |

**T2. `run.sh` has ONE shared source list.** `DATA_SRC` plus per-layer
additions. It used to have seven duplicated lists, and that duplication
caused two build breaks in one session (a doubled `strpool.c`, then a
missing one) — both surfacing as link errors in an *unrelated* suite.
Do not reintroduce per-suite lists.
The C suites likewise share one harness, `tests/intellisense/harness.h`
(2026-12-15): `CHECK`, the tallies, `harness_report()` and the
accounting allocator (`mem_live`, `mem_peak`, `mem_calls`). Nine copies
had drifted — two counted allocation calls under different names, one
never checked for leaks. `pkgmgr_test.c` brings shell sources with their
own `sh_xmalloc` and defines `HARNESS_OWN_ALLOCATOR`. `cache_test.c` was
renamed `suggcache_test.c`, after the module it tests: `cache.c` is a
different module, tested in `unit_bench.c`.

**T3. The pty harness models the screen** (`vtscreen.py`) and no longer
answers `ESC[6n`; it records whether one was ever sent and asserts none
was. Count popup redraws by counting the `FRAME` sequence.

**T4. `unit_bench.c` covers the Phase-0 data modules, `dirstamp`,
`ctxparse` and, since the providers left `suggestion.c` (2026-12-15),
`suggprov`'s `sugg_compute()`.** `suggestion.c` (now readline glue only)
and `popup.c` are exercised only through the pty suite — weight manual
checking accordingly when changing them.

**T5. `run.sh` used to stop at the first failure.** It ran under `set -e`,
so in cloud containers (where a few checks failed for environmental
reasons) every later suite went unreported. It now runs everything, in a
private `mktemp -d` directory, and summarizes.

---

## M — Measurements *(2026-12-09, cloud container)*

Phase-0 path (`unit_bench.c`):
```
trie build, 50,000 executables    ~50-60 ms (first keystroke)
steady-state lookup               ~2.3 µs
directory-cache hit               ~0.3 µs  (one stat(2))
LRU result-cache hit              ~33 ns
description lookup                ~70 ns   (was 1,897 ns before the index)
context of a 119-byte line        ~0.3-0.5 µs
trie memory, 50,000 names         ~1.13 MiB
```

The August figures (~97 ms, ~3.2 µs, ~1.4 µs, ~29 ns) were taken on the
original machine; compare like with like.

Ranking scan per keystroke, by distinct lines run (`7f931d6`):
1,000 → 1.9 µs; 20,000 → 12.3 µs (was 115 µs); 100,000 → 14.9 µs
(was 1,164 µs).

Unwired layers (their own suites report these, August figures):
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

**O2. Closed 2026-12-09.** `descriptions.c` and `fuzzy.c` were missing
from `READLINE_SOURCE`; fixed in `2af6b2e`. The old note called it a
`make dist` defect only — wrong: that list triggers the readline sub-make,
so editing those files did not relink `bash`.

**O3. Two genuinely dead items left in wired modules.**
`sugg_rank_line_uses` (`ranking.c:258`) — zero callers; the promotion path
reads `freq` directly through `sugg_rank_lines`. It is half of a
documented public pair with `sugg_rank_note_line`.
`sugg_hist_mark_session_start` (`histmatch.c:45`) — an empty function with
one call site and a comment saying it deliberately does nothing.
Both deliberately not removed: deleting half a public API, or an
intentional stub, is worse than the ~20 dead lines. Revisit only if the
owner asks.

**O4. Integration has not started.** Nothing connects W2 to
`suggestion.c`. That phase is the first with real regression risk. Open
design questions: a live prefix index mirrors each database add with a
`memmove`, so a bulk reload is O(n²) and needs a reload protocol; `pcache`
and `lazydesc` need a point between commands, outside redisplay, to write
and resolve (D2, D9); concurrent `pcache` writers lose updates (the later
rename wins), accepted for a cache.

**O5. Closed 2026-12-13.** Ranking learnt only a kept line's first word, so
`sudo apt update` was a use of `sudo` alone and nothing after a pipe
counted; `cd src;make` credited a directory called `src;make`. Now
`sugg_command_words()` (`ctxparse.c`) reports every word in command
position, prefix words included, and the directory of any `SUGG_ARG_DIR`
command (`cd`, `pushd`, `rmdir`) ends at the operator that ends it.

**O6. Closed 2026-12-13.** `pkg` ran its probes and commands through
`parse_and_execute` in the caller's shell, so `alias apt-get=nala` or a
function named `sudo` changed what ran after the confirmation. Each now
runs as `/bin/sh -c CMD`, built the way the `command` builtin builds its
own: words already split, `CMD_INHIBIT_EXPANSION`, `CMD_NO_FUNCTIONS`.
Both flags are load-bearing (bash runs a function named `/bin/sh`, and
an expanding caller unquotes the string); a mutant without either fails
`pkg_builtin_test.py`. A function the user deliberately `export -f`s is
part of the environment, like `PATH`, and still reaches the command when
`/bin/sh` is bash.

**O7. Closed 2026-12-13.** The tree was 5.3 patch level 0. On the
owner's go-ahead, upstream's `bash53-001` to `-009` were applied in
order, in one commit of their own (`git log -- patchlevel.h`), from
Ubuntu's verified source package (E5); the patched files match the
patched release byte for byte, and `upstream-bash-5.3.sha256` was
regenerated from it, its header recording each patch's SHA-256. The
patches touch none of the five files of S4. A further official patch
means the same again: apply it, then regenerate the manifest.
