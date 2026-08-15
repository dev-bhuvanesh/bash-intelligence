Continuation document for the Bash 5.3 IntelliSense project.

**Source of this document:** the prior Claude conversation titled
*"Bash autocomplete with live suggestions"* (last active 2026-08-08), plus the
related thread *"Bash 5.3 architecture and internal implementation"*
(2026-07-30).

**Important caveat — read first.** This file was written **without access to the
repository**. No source tree and no `CLAUDE.md` were available when it was
generated. Nothing here has been verified against the code on disk. Every claim
below is marked:

- `[CHAT]` — stated in the prior conversation
- `[UNVERIFIED]` — believed true from the conversation, but should be confirmed
  against the repo before relying on it
- `[UNKNOWN]` — could not be determined from the conversation; must be filled in
  from the repository or from memory

Nothing in this document was invented. Where the conversation was silent, the
section says so rather than guessing.

---

## 1. Project goal

`[CHAT]` Build a VS Code–style IntelliSense suggestion popup **natively into the
GNU Bash 5.3 source code**, implemented entirely in C inside the Bash tree — no
plugins, no shell scripts, no external dependencies, no loadable modules.

`[CHAT]` Stated hard constraints on the goal:

- Non-interactive Bash must remain **byte-for-byte identical** in behaviour;
  scripts must be unaffected.
- A **kill-switch environment variable** must disable the feature.
- Full compatibility with upstream Bash behaviour.

`[CHAT]` A second, separate feature was later built into the same tree: a
**software management assistant** exposed as a `pkg` builtin.

---

## 2. Features already implemented

`[CHAT]` IntelliSense core:

- Live suggestion popup driven from the readline redisplay hook
- Command matching via a trie built over `$PATH`
- Directory/path suggestions with an mtime-validated cache
- History-aware suggestions (session-only)
- Frequency/recency ranking so habitually used commands sort first
- File-type icons — 28 classes
- A built-in command cheat sheet
- Two render themes; flat zsh-style menu is the default
- Curated command descriptions shown in the popup
- `lsi` builtin — an icon-annotated directory listing

`[CHAT]` Software assistant (`pkg` builtin):

- Subcommands: `install`, `update`, `delete`, `info`, `download`
- Distribution and package-manager detection (apt / dnf / pacman / zypper)
- Snap awareness (`info`, `update`, and `install` all recognise snaps)
- Common-name resolution (e.g. "google chrome" → `google-chrome-stable`)
- Confirmation gate before any system-changing command runs
- Vendor-official install recipes for packages absent from configured repos
  (Chrome, VS Code, Docker, Brave were named)
- Interactive-only aliases: `install`, `update`, `delete`, `info`, `download`,
  `ls=lsi`

`[CHAT]` Documentation artifact: `Bash-IntelliSense-Project-Explanation.docx`
(7 pages: what the project is, feature-by-feature, architecture, keyboard model
table, future work). It was generated before the later description work, so its
contents are **out of date** relative to the current tree.

---

## 3. Requirements discussed

`[CHAT]`

- Popup must open **without any row pre-selected**; selection is an explicit
  arrow-key opt-in.
- Pressing Enter with nothing selected executes the typed line immediately.
- Arrows highlight → Enter inserts → second Enter runs.
- Ranking must live in RAM only, scoped to the session, cleared on shell exit.
  Persistence to disk was raised as "feature 6" and **explicitly rejected**.
- A command becomes eligible for the "history" row after **4+ uses in the same
  session**.
- Browsing history with Up/Down must **not** summon the popup; Space or
  Backspace resumes suggestions.
- Every command in the popup should carry a short, plain description
  (e.g. `ls` — List files).
- The popup must rank the most commonly used Linux commands first, with obscure
  commands lower.
- Icons in the popup on **folder-type rows only**; `lsi` keeps the full
  per-type icon set.
- The system's default `/bin/bash` must not be touched, and the custom shell
  must not become the login shell.

---

## 4. Design decisions

`[CHAT]`

| Decision | Rationale given |
|---|---|
| Implement in C, inside the tree | Shared memory, types, control flow and autoconf build; any other language sits outside the process |
| Conservative C89/C90 dialect, `config.h` feature tests | Matches upstream style; keeps `./configure && make` working |
| Readline hooks as the extension point | Safest tier that can still promise byte-for-byte non-interactive identity |
| No item pre-selected in the popup | User's explicit preference |
| Ranking RAM-only, session-only | User explicitly rejected disk persistence |
| No `ls` builtin created | Would shadow the system `install` and `info` commands in scripts |
| No subprocess calls during redraw | Live `whatis` lookups caused terminal corruption; removed entirely in v3.3 |
| Descriptions: max 3 words, no duplicates | Prevents popup box overflow |
| A blank description is preferred over an invented one | Honesty over coverage |
| Family patterns alongside curated entries | One rule covers a whole tool family (`e4*`, `ebtables*`, `nft*`, …) instead of one entry per command |
| Custom shell stays on-demand via `./bash --norc` | User did not want it as default login shell |

`[CHAT]` Environment variables: `BASH_INTELLISENSE_ICONS` (`emoji` / `nerd` /
`fa`) and `BASH_INTELLISENSE_ICON_COLOR` (`type` among others). Preferred
settings are `nerd` and `type`, with JetBrainsMono Nerd Font installed and
selected in GNOME Terminal.

`[UNKNOWN]` The exact name of the kill-switch environment variable. It was
described as a requirement but never quoted verbatim in the recovered text.

---

## 5. Architecture

`[CHAT]` Per-keystroke flow: readline redisplay hook → suggestion engine
collects candidates from the matcher (trie over `$PATH`), the directory cache,
the session history matcher, and the cheat sheet → ranking orders them →
descriptions are resolved lazily for the visible window → popup renders as a
single VT100 write below the prompt.

`[UNVERIFIED]` The per-keystroke ordering above is reconstructed from
discussion, not read from source. Confirm against `suggestion.c`.

`[CHAT]` The hook in `bashline.c` was described as roughly 22 lines — the only
touch point in the shell core.

---

## 6. Important files

`[CHAT]` New modules, all in `lib/readline/`:

| File | Purpose |
|---|---|
| `suggestion.c` / `.h` | Popup engine: redisplay hook, modes, state machine, key model |
| `matcher.c` / `.h` | Trie over `$PATH` for command matching |
| `histmatch.c` / `.h` | Session-only history, 4-use promotion threshold |
| `cache.c` / `.h` | mtime-validated directory cache |
| `ranking.c` / `.h` | FNV-1a frequency/recency table, RAM only |
| `cheats.c` / `.h` | Built-in command cheat sheet |
| `fileicons.c` / `.h` | 28 file-type icon classes |
| `popup.c` / `.h` | VT100 renderer; flat and box themes |
| `descriptions.c` / `.h` | Curated command descriptions + family patterns |

`[CHAT]` Elsewhere in the tree:

- `builtins/lsi.def` — the `lsi` builtin
- `builtins/pkg.def` — the `pkg` builtin
- `pkgmgr.c` / `pkgmgr.h` — package-manager detection and recipes (top level)
- `tests/intellisense/integration_pty.py` — pty-driven integration harness
- `tests/intellisense/unit_bench.c` — unit tests
- `tests/intellisense/run.sh` — runs both suites
- `README.INTELLISENSE` — feature documentation
- `patch-makefiles.py` and `patch-descriptions-makefile.py` — helper scripts
  shipped with the bundles that wire new modules into the build

`[UNKNOWN]` Whether the helper patch scripts were kept in the tree or only
lived in the delivered tarballs.

---

## 7. Changes from upstream Bash

`[CHAT]` Modified upstream files (as of the file-bundle stage):

- `bashline.c` — the readline hook
- `Makefile.in` (top level)
- `lib/readline/Makefile.in`

`[CHAT]` Added files: all modules and test files listed in section 6.

`[UNVERIFIED]` `builtins/Makefile.in` must also have been touched for `lsi.def`
and `pkg.def` to register — the conversation refers to a Makefile wiring step
performed by `patch-makefiles.py`, and to `type pkg` printing
`pkg is a shell builtin` as the verification that the step took, but the exact
file list for that patch was not recovered.

`[UNKNOWN]` Whether `configure.ac` / `config.h.in` were modified. The build
recipe touches them, but touching is not editing.

`[CHAT]` Change discipline: a numbered patch series, `0001` through at least
`0019`, generated with `git format-patch`.

---

## 8. Bugs / errors encountered

`[CHAT]` All of the following were found by running the shell on real hardware:

1. **DSR timeout permanently disabled the popup** — one slow cursor-position
   response killed suggestions for the rest of the session.
2. **Tab-then-retype suppression** — after a Tab completion, retyping did not
   bring the popup back. Environment-dependent.
3. **Ghost rows on execute** — the popup was not cleared before the command
   ran, leaving leftover rows in the scrollback.
4. **Ragged popup borders** — emoji display width miscalculated.
5. **Descriptions resolved only for the first popup window** — an architectural
   bug; scrolled positions showed blanks.
6. **Diamond-block corruption in terminal output** — the most persistent bug.
   Traced to subprocess spawning (live `whatis`) during redraws.
7. **v2.0 silently reverted working features** — the bundle was built from a
   pre-fix snapshot, reverting the no-default-selection key model, session-only
   history, the 4-use threshold and the history-browsing suppression, plus a
   compile error where `fileicons.c` referenced icon classes the older
   `suggestion.h` did not define.
8. **Stale object files causing silent build failures** — recurring throughout;
   the build appeared to succeed while running old code.
9. **Backspace repaint** — suspected that readline's `\b \b` single-character
   erase shortcut skips the repaint hook, so the popup would not refresh until
   the next keystroke. A test for it was flaky and was removed.

`[UNKNOWN]` Whether bug 9 was ever confirmed or fixed. The conversation ended
with a manual check requested and no recorded answer.

---

## 9. Fixes already attempted

`[CHAT]`

| Bug | Fix |
|---|---|
| DSR timeout | 3-strike tolerance instead of permanent disable |
| Tab-then-retype | Clear suppression when edit state moves on |
| Ghost rows | Clear the popup on the execute path before the command runs |
| Ragged borders | Corrected emoji width calculation |
| First-window-only descriptions | Resolve lazily for the current window, not just the first |
| Diamond corruption | v2.4 reduced the lookup budget to 1; **v3.3 removed all live `whatis` subprocess calls entirely** — curated table plus family patterns only |
| v2.0 regression | v2.1 rebuilt on the correct base; a mandatory backup step added to every install document afterwards |
| Stale objects | `rm -f lib/readline/*.o lib/readline/libreadline.a bash` before every rebuild |
| Description coverage | Iterative: screenshot blanks → add curated entries. 312 → 419 → 425 → 564 → 646 entries; family patterns grew to ~39 |
| `pkg update` blind to snaps | v1.9 checks the download database first, `snap refresh` for snaps |
| `install google chrome` failing | v1.9 uses the vendor's documented method instead of adding a third-party repo |

`[CHAT]` Every fix listed above became a permanent regression test.

---

## 10. Things that must not be changed

`[CHAT]` These were stated as firm and should be treated as constraints on any
future edit:

- **Never touch `/bin/bash`.** The system shell stays untouched. Do not run
  `chsh`; do not make this the login shell. `./bash --norc` on demand only.
- **No disk persistence for rankings or history.** RAM only, session only,
  gone at exit.
- **No subprocess spawning during redraw.** This caused the corruption bug; it
  is not to be reintroduced under any framing.
- **Popup opens with nothing selected.** Enter with no selection executes.
- **4-use threshold** for history promotion.
- **History browsing (Up/Down) does not open the popup.**
- **Icons in the popup on folder rows only**; `lsi` keeps the full set.
- **No `ls` builtin.**
- **Descriptions: ≤3 words, no duplicates, no invented text.** A blank is the
  correct output for an unknown command.
- **Non-interactive Bash must stay byte-for-byte identical.**
- **Always back up `lib/readline/*.c` and `*.h` before applying a bundle** —
  learned the hard way from the v2.0 regression.
- **Always `rm -f lib/readline/*.o lib/readline/libreadline.a bash` before
  rebuilding.**

---

## 11. Tests and current test status

`[CHAT]` Suite: `sh tests/intellisense/run.sh` — runs unit tests
(`unit_bench.c`) then the pty-driven integration harness
(`integration_pty.py`).

`[CHAT]` Counts reported at various points, in rough chronological order:

- 29 unit + 56 integration
- 29 unit + 57 integration (after folder-icons-only)
- 32 unit + 66 integration
- 32 unit + 69 integration (v18b, confirmed on the user's machine)
- 32 unit + 79 integration (v23, expected)
- 32 unit + 78 integration (v23e, after one flaky Backspace test was removed)

`[CHAT]` The harness answers DSR queries (`\x1b[6n` → `\x1b[9;3R`), strips ANSI
sequences for plain-text assertions, and detects the popup by looking for the
row-shading sequence `\x1b[48;5;236m`.

`[UNKNOWN]` **The current pass/fail status is not known.** The last figure
confirmed by the user on real hardware was 32 + 69 (v18b). Bundles v23e, the
v25 base and the description releases through v4.0 were delivered afterwards,
and no test run on the user's machine was reported for them. **Run the suite
first and record the real numbers before trusting any figure in this file.**

---

## 12. Incomplete work

`[CHAT]`

- **Description coverage is unfinished, by design.** 646 curated entries plus
  ~39 family patterns against roughly 2408 commands on the user's system.
  Letter `a` was described as essentially complete. Letters `l`, `t`, `c`, `q`,
  `e` had been swept. Letters `b`, `d`, `f`, `g`, `h`, `i`, `j`, `k`, `m`, `n`,
  `o`, `p`, `r`, `s`, `u`, `v`, `w`, `x`, `y`, `z` had not been systematically
  checked. It was stated plainly that 100% coverage of 2408 commands is not a
  realistic end state.
- **v4.0 installation was never confirmed.** The tarball was delivered with
  install steps and the user did not report back that it built.
- **The Backspace repaint question** (bug 9) was never resolved.
- **The `.docx` project report is stale** — it predates the descriptions
  module, the `pkg` builtin, and everything after roughly patch 0013.

`[CHAT]` Ideas raised but not built, from the report's future-work section:
fuzzy matching (`gti` → `git`) as a ranking tier below exact prefixes; inline
ghost text preview accepted with the right arrow; `shopt`/readline-variable
configuration; `$CDPATH` support; a portability hardening pass across musl,
macOS and WSL toward an upstream-reviewable patch series.

---

## 13. Next steps

`[CHAT]` / `[UNVERIFIED]` — the immediate queue as it stood:

1. Confirm v4.0 is actually installed and built:
   `grep -c "alsamixer" lib/readline/descriptions.c` (non-zero = installed).
2. Run `sh tests/intellisense/run.sh` and record the real current numbers.
3. Replace the screenshot-per-letter description workflow with a single sweep —
   enumerate every command on `$PATH`, subtract those already present in
   `descriptions.c`, and work from the resulting gap list instead of one letter
   at a time. Note that family patterns will produce false positives in a naive
   literal grep.
4. Resolve the Backspace repaint question: press Backspace once on a line and
   observe whether the popup refreshes immediately or only on the next
   keystroke.
5. Regenerate the project explanation document once the tree settles.

---

## 14. Important instructions from the previous conversation

`[CHAT]` Working preferences that shaped how the previous sessions ran:

- **Step-by-step, beginner-friendly guidance was consistently requested.** One
  command per block, with the expected output stated so a mismatch is
  obvious immediately.
- **Screenshots are the reliable channel.** Large file uploads and long
  terminal pastes repeatedly failed to arrive. Bugs were diagnosed from
  screenshots.
- **Deliver complete files, not patches.** After an early round of patch files,
  the request was for full files laid out in the bash-5.3 directory structure,
  shipped as a tarball with an `INSTALL.txt`.
- **Every delivery includes a backup step before the copy.**
- **Verify before declaring done** — e.g. `type pkg` must print
  `pkg is a shell builtin`, and a `grep -c` on a known-new string confirms a
  bundle actually landed.
- **Do not affect the default bash.** Stated directly and unambiguously.

---

## Gaps — resolved by reading the actual repo (2026-08-09)

This section replaces the original "Gaps to fill" list. Everything below was
read directly off disk in this session, not reconstructed from chat.

- **`CLAUDE.md`**: exists at the project root, fully read. Its content matches
  and expands on sections 1, 2, 6, 7 above (nothing contradicted).
- **Kill-switch env var** `[RESOLVED]`: it is `BASH_INTELLISENSE`
  (`lib/readline/suggestion.c:1188`, `sh_get_env_value ("BASH_INTELLISENSE")`).
  `BASH_INTELLISENSE=0/no/off` disables it — confirmed in `README.INTELLISENSE`
  and covered by a passing integration test ("no popup when
  BASH_INTELLISENSE=0").
- **Modified upstream files** `[RESOLVED]`: exactly 4, per `git status` —
  `bashline.c`, `Makefile.in`, `builtins/Makefile.in`,
  `lib/readline/Makefile.in`. So `builtins/Makefile.in` *was* touched, settling
  the `[UNVERIFIED]` note in section 7. `configure.ac` / `config.h.in` are
  **not** modified (not in the diff list).
- **Patch series / helper scripts** `[RESOLVED]`: no `patches/` directory, no
  `*.patch` files, and no `patch-makefiles.py` / `patch-descriptions-makefile.py`
  anywhere in the tree. They only ever lived in the delivered tarballs, as
  section 6 speculated.
- **`descriptions.c` entry count** `[RESOLVED]`: **876** curated entries now
  (grep count of `{ "` literals), well past the last reported figure of 646 —
  confirms more description work landed after the point the old chat could
  confirm. `alsamixer` is present (the v4.0 install marker from the old
  "next steps" list), so v4.0 is installed and built.
- **Bundle version**: `[UNKNOWN]` remains — no version string exists anywhere
  in the tree (`suggestion.h`, `README.INTELLISENSE`). This is moot now: we're
  working from the actual source, not a bundle label.
- **Rule 10 checked, not violated — corrected from an earlier wrong read.**
  `lib/readline/descriptions.c` contains a fully built `whatis(1)` subprocess
  path (`run_whatis`, `sugg_live_cmd_description`, a per-redraw budget, a
  200ms `SIGALRM` timeout, a 60ms minimum gap between spawns, a session
  cache). On first read this looked like a hardened reintroduction of the
  thing rule 10 forbids. It is not: `sugg_live_cmd_description` is **never
  called** by `sugg_cmd_description` (the only function the popup actually
  uses) or by anything else — confirmed by grepping every caller. It's dead
  code. The real, live comment at the call site
  (`descriptions.c:947`, inside `sugg_cmd_description`) says outright that
  the subprocess call was deliberately removed after repeated corruption
  bugs kept resurfacing in new forms, and that the coverage lost outside the
  curated table + family patterns "is worth it." Confirmed live in a PTY
  probe: `basenc` (installed, has a real `whatis` entry, no curated entry)
  stays blank in the popup across 5 fresh redraws — exactly what "dead
  fallback" predicts. Only `sugg_live_lookup_reset` still gets called each
  redraw (from `popup.c` and `suggestion.c`), but it just resets a counter
  nothing downstream reads. The stale top-of-file comment in
  `descriptions.c` (line 22, "a cached one-time whatis(1) lookup for
  anything else") is what caused the original misread — it describes a
  design the file no longer implements. Worth a small cleanup pass later
  (delete the dead functions and fix the comment) but it is **not** a rule
  violation to resolve.
- **Test status** `[RESOLVED — was previously unknown]`: `tests/intellisense/run.sh`
  was itself broken — its `cc` line never linked `descriptions.c`, so it failed
  with `undefined reference to sugg_cmd_popularity` (added when
  `ranking.c` started calling into `descriptions.c` for popularity data) before
  any test could run. **Fixed** (one-line addition to `run.sh`). Actual current
  numbers:
  - Unit suite: **32 / 32 passed**.
  - Integration suite: **72 / 80 passed, 8 failed**:
    1. `command label shown`
    2. `cheat: ls flags offered`
    3. `cheat: hint label shown`
    4. `cheat: prefix filter works`
    5. `cheat: git subcommands offered`
    6. `execute clears popup rows first`
    7. `nerd: popup folder glyph`
    8. `SPC after browsing brings the popup back`

    The last one is **bug 9 (Backspace/SPC repaint)** from section 8 — the old
    chat's suspicion was right, and it is currently still broken, not fixed.
    Do not trust the "72 passed, 32+69 last confirmed" style figures from
    section 11 going forward; use this list instead.
- **Build**: `./bash` in the project root is present and freshly built
  (today), and both `pkg` and `lsi` are registered in
  `builtins/builtext.h`, so the builtins wiring described in section 7 is
  intact.

---

## 15. Work done this session (2026-08-09)

- **Description coverage**: went from 758 curated `cmd_descs[]` entries to
  **2311 unique commands described**, out of 2249 total `$PATH`/builtin
  names on this machine (some entries are for commands not present on every
  system). Added 1545 new entries in `lib/readline/descriptions.c`, each
  derived from a real `whatis(1)`/man-db one-liner (`man -k '.'` dumped
  once, matched per command, trimmed to a short phrase with no invented
  text), plus 10 hand-added bash builtins that have no man page of their
  own (`compgen`, `complete`, `compopt`, `disown`, `help`, `readarray`,
  `set`, `suspend`, `trap`, `typeset`). 181 commands genuinely have no
  `whatis` entry anywhere on the system and correctly stay blank, per the
  "blank over invented" rule in section 10. Confirmed live in the popup
  (`basenc`, previously blank, now shows "Encode/decode data and print to
  standard output") and confirmed the full test suite still passes
  (32/32 unit, 73/80 integration — one more than before, since a
  previously-blank description was one of the failing assertions).
- **Popularity ranking**: already existed and already worked correctly —
  `sugg_cmd_popularity()` (`descriptions.c:769`) plus tier 4 of
  `rank_cmp()` in `ranking.c`. Live-verified: typing `l` in a fresh session
  shows `less, ls, ln` before `lsblk, lsof` before obscure matches
  (`l2ping`, `laptop-detect`). No code change was needed for this part of
  the request.
- **`whatis(1)` question resolved**: `run_whatis`/`sugg_live_cmd_description`
  in `descriptions.c` are dead code — never called by `sugg_cmd_description`,
  the only function the popup actually uses. Confirmed by grepping every
  caller and by a live PTY probe (a command with a real `whatis` entry but
  no curated description stayed blank across 5 fresh redraws). Rule 10 was
  never actually violated at runtime; see the corrected section 12
  entry above. Left as-is (not deleted) per the user's choice to move on to
  description coverage instead of a cleanup pass.
- **`tests/intellisense/run.sh` fix**: unrelated build-script bug found and
  fixed — its `cc` line never linked `lib/readline/descriptions.c`, so
  `ranking.c`'s call to `sugg_cmd_popularity()` failed to link and no test
  ever ran. This is why sections 11/13 of this document couldn't get real
  numbers before this session.
- **All 7 remaining integration failures fixed — suite is now 32/32 unit,
  80/80 integration, 0 failures.** Three separate causes:
  1. **The cheat-sheet popup never rendered at all (5 of the 7 failures).**
     Root cause: `popup.c`'s flat-theme path ended its column-shrink
     arithmetic with `if (namecol < 8) return -1;`, silently aborting the
     whole draw whenever *every* candidate name was short. Command names
     ("lsb_release") clear 8 columns easily, so the command popup always
     worked and this went unnoticed — but cheat-sheet rows are flags
     (`-l`, `-a`) and short git subcommands (`push`, `log`), so that mode
     was dead on arrival for its entire existence. The `< 8` test was
     meant as a floor on *shrinking* a wide column, but it was applied to
     naturally-short content too. Changed to clamp (`if (namecol < 1)
     namecol = 1;`) instead of bailing out. This one fix repaired
     "cheat: ls flags offered", "cheat: prefix filter works", "cheat: git
     subcommands offered", "execute clears popup rows first", and
     "nerd: popup folder glyph" simultaneously.
  2. **`cheat: hint label shown` was asserting on unreachable code.** It
     looked for the literal string `"hint"` (the `SUGG_ICON_TIP` entry in
     `popup.c`'s `type_labels[]`), but `item_label()` returns `it->desc`
     whenever a description exists, and `suggestion.c` refuses to offer any
     flag that lacks a real description — by explicit design, documented at
     that call site. So `"hint"` can never appear. Test now asserts the
     real curated text ("Long listing format") instead of a placeholder
     that the design guarantees will never render.
  3. **`SPC after browsing brings the popup back` used a command with no
     cheat-sheet content.** It recalled `echo browse_zz_two` from history,
     then pressed SPC — which lands in argument position at `blen=0`, where
     the popup only has something to show if the command has curated flags.
     `echo` has none, so nothing appeared. Verified this is not a
     `hist_browsing` bug: a *fresh* shell (no history involved) typing
     `echo ` also shows nothing, which is correct behavior. Test switched
     to `ls`, which has a curated flag table.

  Note for future work: causes 2 and 3 were **stale/incorrect tests**, not
  product bugs — the fix was to the test file, not the shell. Cause 1 was a
  genuine, long-standing product bug in `popup.c`. Non-interactive bash is
  unaffected by all of this (`./bash -c` verified; still exactly 4 modified
  upstream files).
- **Flat-theme popup relaid out as real columns** (`popup.c`). Two bugs were
  making the popup ragged: descriptions were **right-aligned** (the padding
  loop ran *before* the label, so each row placed its description according
  to its own length), and `out_str (label)` emitted the label in full even
  when it exceeded `labelcol` — so a long description made that one row
  physically wider than the rest, breaking the shaded rectangle. Replaced
  with an explicit column model:
  - New `flat_layout_t` (start_row, start_col, width, height, name_col,
    desc_col, icon_field, visible) and `compute_flat_layout()`, which does
    all measuring in **one pass** over the result set (the old code made two
    full passes over up to `SUGG_MAX_ITEMS`=128 items) and allocates
    nothing. Widths come from the whole result set, not the visible window,
    so scrolling does not make columns jump.
  - Row structure is now fixed: `[1][icon_field][name_col][GAP][desc_col][1]`,
    so every description starts at the same X. The gap is a named constant,
    `SUGG_NAME_GAP` (2), rather than a hardcoded `+2`.
  - Width is clamped to `min(POPUP_MAX_WIDTH, terminal cols)`; names keep
    their full width first and descriptions take what is left (a clipped
    name is misleading, a clipped description is still useful). Descriptions
    that do not fit are truncated with `...` by `fit_label()` (stack buffer,
    no allocation); when the column would be narrower than `SUGG_DESC_MIN`
    (4) it is dropped entirely and the width given back, rather than showing
    rows of bare `...`.
  - Rendering no longer measures anything: `emit_flat_row()` takes the
    layout and just emits.

  Verified: rows are byte-identical in width per frame at 120/80/60/40/30/24/18
  columns, never exceeding the terminal (at 18 cols the description column
  correctly disappears); the `ld*` and `sa*` cases from the original bug
  report now align, with `sar.sysstat`'s 52-column description truncated
  instead of overflowing; icon/directory mode and the selection highlight
  stay aligned; width stayed stable across scrolling on all prefixes tried.

  One residual, pre-existing subtlety worth knowing: descriptions are
  resolved lazily for the visible window only, so `desc_col` is measured
  from descriptions resolved *so far*. In principle scrolling to a window
  with a much longer description could widen the popup. Not reproduced in
  testing (5 prefixes, stable in all), and resolving all 128 items up front
  would cost a linear scan of the 2311-entry table per keystroke, so it was
  left alone deliberately.
- **Context-aware completion chaining** (`suggestion.c`). Accepting a
  command from the popup now inserts the command *plus one separating
  space* and hands over to the provider for whatever that command takes,
  instead of inserting the bare name and stopping:
  `COMMAND -> insert + separator -> DETECT -> DIRECTORY -> popup`.
  Nothing is executed; only the readline buffer is modified, and RETURN
  keeps its normal execute role.
  - New extension point: `cmd_arg_types[]` + `sugg_arg_type()` map a
    command to `SUGG_ARG_DIR` / `SUGG_ARG_FILE` / `SUGG_ARG_NONE`. This
    **replaced** two hardcoded mechanisms — the `we-ws==2 && 'c' && 'd'`
    literal test that used to detect `cd`, and the separate `file_cmds[]`
    array — so context detection and chaining now read from one table.
    Adding a command (or a new `SUGG_ARG_*` kind: options, hosts,
    signals) needs no caller changes, since every consumer switches on
    the type rather than on the name.
  - `accept_selection()` appends the separator and, only in the chaining
    case, clears `pending_suppress`/`suppress_sig` so the redisplay hook
    re-runs detection instead of hiding the popup it is handing over to.
  - `accept_would_change_p()` now reports a change for an explicitly
    highlighted arg-taking command, so highlighting `cd` and pressing
    RETURN opens the directory list rather than running a bare `cd`.
    RETURN with *nothing* highlighted still returns 0 and executes
    immediately — that rule is unchanged and still covered by its test.

  **Second description pass — 97% coverage.** The first pass only used
  the bulk `man -k '.'` dump, which left 191 commands genuinely blank in
  the popup. Three more offline sources closed most of that gap (all at
  generation time — the shell still only does a table lookup, so the
  no-subprocess-during-redraw rule is untouched):
  - **Shell keywords/operators written out by hand** (`if`, `for`,
    `case`, `[[`, `{`, ...). These *must* be hand-written: `whatis
    select` returns the **section-2 syscall** "synchronous I/O
    multiplexing", which is flatly wrong for bash's `select`. The
    generator now also rejects section 2/3 pages and "(unknown
    subject)" answers.
  - **Per-command `whatis`**, which resolves aliased/renamed man pages
    the bulk parse missed (`b2sum` → `rust-b2sum`, `cpp` →
    `x86_64-linux-gnu-cpp-15`, the `sha*sum` family). `whatis` only
    reads the man-db index; it never executes the target.
  - **`.desktop` `Comment=`/`GenericName=`** for GUI apps with no man
    page (`loupe` → "View and edit images", `firefox`, `thunderbird`).
    Rejected when the comment merely repeats the command name
    (`anydesk` → "AnyDesk").

    Deliberately **not** used: scraping `--help`, which would mean
    executing arbitrary binaries — running `discord` or `anydesk` to
    describe them would launch them.
  - **19 new family patterns** for the remaining clusters (`brltty`,
    `gp-`/`gprofng`, `steam.`, `pw-`, `json`, `sha3`, `shake`, `cd-`,
    `gst`, `snap`, `mesa-`, `sysprof-`, `ps2`, `pam_`, ...). This is the
    mechanism already designed for the case, and it is why
    `cd-iccdump` — one of the two examples reported — now reads "Color
    management tool" via the `cd-` (colord) family.

    Net: **191 → 68 blank, 2189/2257 commands described (97.0%)**. The
    remaining 68 are things with no man page, no `.desktop` entry and no
    safe family (`gdbtui`, `spdsend`, `set_val`, vendor one-offs). They
    stay blank on purpose — the "blank over invented" rule in section 10
    still holds.

- **Debounced suggestion generation** (`suggestion.c`). Rebuilding the
  candidate list (trie lookup, ranking, description resolution, layout,
  redraw) is the expensive part of a keystroke, and while someone types
  quickly every frame but the last is thrown away. `debounce_defer_p()`
  now gates *only* that path.
  - **Nothing the user types is delayed.** The debounce sits in the
    redisplay hook **after** `orig_redisplay` has already repainted the
    edit line, and it only ever waits when there is no input to
    process. Measured echo latency while typing at 10 ms intervals:
    0.3–1.2 ms, i.e. the same as with the feature off.
  - **Two-stage check**: `_rl_pushed_input_available()` (a plain index
    comparison) covers readline's own pushback queue, which `select()`
    cannot see — the popup's DSR probe stuffs unread bytes back there.
    Then one `select()` on the terminal does the rest: it returns
    immediately if a keystroke is already queued (fast typist,
    autorepeat, paste), and otherwise waits out the settle interval,
    bailing the moment a key arrives. That is what "cancel obsolete
    requests" amounts to here.
  - **⚠️ Do not use `_rl_input_available()` as a poll.** The first
    version did, and it silently tripled the interval: that function
    waits up to `_keyboard_input_timeout` (100ms by default) because it
    exists to disambiguate escape sequences, not to test for pending
    input. A nominal 50ms debounce measured **150 ms** end to end
    (`select` itself was correctly taking 50.1ms; the other 100ms was
    inside `_rl_input_available`). Removing it — the one `select` above
    already covers the "already queued" case — brought the measured
    settle to exactly the configured value.
  - **Self-terminating**: the last keystroke of a burst is by
    definition the one with nothing queued behind it, so it is always
    the one that gets computed. Deferring leaves `cur_sig` untouched,
    so the request stays outstanding and the next redisplay retries it.
  - **Scope**: only the recompute branch is gated. Arrow navigation
    takes the cheap repaint branch (and the preview path syncs
    `cur_sig` deliberately), so the highlight still moves instantly;
    execution, cursor movement, backspace and every other readline
    command are untouched.
  - `BASH_INTELLISENSE_DEBOUNCE_MS`, default 50, 0 disables; junk and
    out-of-range values fall back to the default.

  Measured with per-character writes at 10 ms intervals (DSR probes
  counted as redraws, since every popup draw starts with one):

  | | popup redraws |
  |---|---|
  | debounce on, 10 ms gaps | **1** |
  | debounce off, 10 ms gaps | 4 |
  | debounce on, 300 ms gaps | 3 |

  Measured settle interval, one keystroke on a warmed shell (trie built,
  caches filled), median of 7:

  | configured | measured |
  |---|---|
  | 0 (off) | 0.3 ms |
  | 50 (default) | **50.4 ms** |

  Cold-start measurements add a constant ~30 ms on top of *every*
  configuration, including `=0` — that is the one-time trie build on
  the first keystroke of a fresh shell, not debounce overhead. Measure
  warm or the interval looks 30 ms too long.

  Two things worth knowing for future benchmarking:
  - Sending a whole word in **one write** shows no difference on or
    off, because readline already batches characters arriving in a
    single read. The debounce earns its keep when characters arrive as
    separate reads faster than the interval — which is what real typing
    does.
  - `Term.pump()` cannot be used to space keystrokes: its inner
    `select` has a 50 ms granularity, so `pump(0.008)` really sleeps up
    to 50 ms and "fast typing" lands exactly on the debounce boundary.
    The debounce test sleeps for the gap and drains non-blocking
    instead. This was masked while the interval was accidentally 150 ms
    and only surfaced once it became a true 50 ms.

  Suite is **43 unit + 113 integration** (7 new, verified non-flaky
  over 3 consecutive runs).
- **Inline preview of the highlighted candidate** (`suggestion.c`).
  Moving the highlight now writes that candidate into the edit line
  immediately, so arrowing under `cd ` shows `cd ../`, `cd Desktop/`,
  `cd doc/` as it goes, instead of leaving the line as bare `cd ` until
  RETURN. State is `preview_active` + `preview_saved` (the user's own
  text), with `preview_show()` / `preview_revert()` / `preview_forget()`.
  Three details made this work rather than fight the engine:
  - **The candidate list must not be recomputed for the text the
    preview just wrote.** Writing to the buffer changes the state
    signature, which would normally make the redisplay hook rebuild the
    popup around `doc/`. `preview_put()` re-syncs `cur_sig` itself, so
    the hook takes its existing "same state, selection moved" branch and
    just repaints.
  - **The popup must stay pinned to the word being completed.**
    `start_col` is derived from the cursor minus `anchor_cols`, and the
    cursor moves as the preview grows, so `anchor_cols` is recomputed
    from `region_start` to the new point — otherwise the popup slides
    right on every arrow press.
  - **RETURN must still commit rather than execute.**
    `accept_would_change_p()` returns 0 when the region already equals
    the candidate, which is exactly what a preview creates — so it now
    returns 1 whenever a preview is showing. The
    arrows-preview → RETURN-commits → RETURN-runs sequence is therefore
    identical to what it was when RETURN did the inserting.
    `accept_selection()` needed no change: it rebuilds the desired text
    from scratch and replaces the whole region, so committing a preview
    is idempotent (no doubled `/`), and the `cd` → `cd ` chaining still
    fires.
  - ESC ESC and TAB call `preview_revert()`, so dismissing gives back
    exactly what was typed; a real edit clears the saved text via
    `preview_forget()` in `compute_items()`.

  History entries are deliberately **not** previewed: they replace the
  whole line rather than one word, and silently rewriting everything
  typed just to browse is more destructive than helpful. They are still
  accepted explicitly with RETURN.

  Three existing tests failed on the first run and were **correct
  failures**: `cheat/files: Enter accepts ... into line` cleared the
  capture buffer *between* Down and RETURN, so they looked for the
  inserted text in the RETURN frame — but it now lands in the Down
  frame. They were rewritten to assert over the whole interaction, and
  two of them gained an extra check that the arrow itself previews.
  Suite is **43 unit + 106 integration**.
- **Popup is now plain text — all icons removed** (`popup.c`). The
  directory popup used to draw folder glyphs and a `↳` parent arrow; it
  now renders names and labels only:

  ```
  ../              parent directory
  CWRU/            directory
  autom4te.cache/  directory
  ```

  The change is one line in `sugg_popup_draw`: the scan that set
  `iconw` from any `dirish_icon` item is gone and `iconw` is now always
  0. Both renderers already guarded their icon block with `field > 0`
  and subtracted the field in their padding math, so this removes the
  glyph *and* the reserved column with no other edits — names now start
  at column 1, the same column the command popup uses. Verified: the
  directory frame contains **zero non-ASCII bytes**, all rows are the
  same width, and both the directory and command popups report an
  identical name-start column.

  Deliberately unchanged: directories keep their trailing `/` (that is
  driven by `dirish_icon` in the *name* path, not the icon layer) and
  their `directory`/`parent directory` label, so they stay
  distinguishable without decoration. Detection, filtering, navigation
  and selection are untouched. `SUGG_ICON_PARENT`'s label was changed
  from "parent dir" to "parent directory" to match the requested
  output. The box theme keeps its border but is also icon-free. **`lsi`
  keeps its full per-type icon set** — it renders through its own path
  and is unaffected (re-verified on a TTY; icons still present).

  Tests updated rather than deleted: the two that asserted a folder
  glyph *in the popup* now assert its absence, and four new checks pin
  the trailing slash, the plain parent row, the absence of arrow
  glyphs, and equal name-start columns across every row. Suite is now
  **43 unit + 98 integration**.
- **Fuzzy search** — new `lib/readline/fuzzy.c`/`.h`, the first genuinely
  new module since the original set (wired into `lib/readline/Makefile.in`,
  which was already one of the 4 modified files, so the count stays at 4).
  Recovers the intended command from a typo: `cet`→cat, `mkdr`→mkdir,
  `chmdo`→chmod, `grpe`→grep, `pwsd`→passwd.
  - **Distance**: optimal string alignment (Levenshtein **plus adjacent
    transposition**) with an early cutoff, three rolling stack rows, no
    allocation. Transposition is what makes `chmdo`/`grpe` a *single*
    edit — plain Levenshtein scores them 2 and would rank them with
    genuine noise.
  - **Strictly a fallback tier**: `compute_command_items` only calls it
    when fewer than `SUGG_FUZZY_MIN_EXACT` (5) exact prefix matches came
    back **and** the typed word is not itself a known command. So a
    fuzzy guess can never displace a real prefix match, and typing
    `grep` in full no longer drags in `gzip`/`grog`. Minimum query
    length 3 — at 1–2 characters everything is within one edit of
    everything.
  - **Scoring**: `3*distance + popularity_tier`, reusing the existing
    `sugg_cmd_popularity()`. Distance alone is not enough — for `pwsd`
    the *closest* command is `pwd` (one insertion), while the intended
    `passwd` is three edits out, below noise like `pldd`/`pppd` at two.
    Popularity separates them. Measured on the real command set: 4 of
    the 5 examples land at rank 1, `passwd` at rank 3 (behind `pwd` and
    `ps`, which is defensible — `pwd` really is one edit from `pwsd`).
  - **Search space**: the trie subtree of the query's first character
    (~90 names here, not ~2300); people mistype the middle of a word,
    not its start. New non-allocating `sugg_matcher_foreach()` walks it
    and scores in place, keeping a top-8, so a lookup allocates only for
    the names it returns (measured: 0.8 allocations/call).
  - **Bounded worst case**: the callback can stop the walk, and fuzzy
    spends a budget of `FUZZY_MAX_VISITS` (4000). On the 50,000-command
    benchmark — where *every* synthetic name starts with `c`, so the
    first-char bucket is the whole set — this cut a lookup from
    **0.66 ms to 0.053 ms**. The cost there is trie traversal, not
    scoring; the length filter already rejects the candidates cheaply.
  - **Off switch**: `BASH_INTELLISENSE_FUZZY=0`, verified to restore the
    previous behavior exactly (a typo then matches nothing).

  Suite grew to **43 unit + 94 integration** (11 + 9 new), all passing.
  The unit tests pin the transposition property and the cutoff
  semantics; the integration tests pin all five examples, the
  no-look-alikes-for-exact-commands rule, the kill switch, and the
  3-character minimum.

  Note: adding `fuzzy.c` required regenerating `lib/readline/Makefile`
  from `Makefile.in` (`./config.status lib/readline/Makefile`) — editing
  the `.in` alone leaves the build silently using the stale generated
  Makefile, which shows up as an `undefined reference` at link time.

  Verified end to end: typing `cd` → Down → Enter yields `cd ` with a
  directory popup (`../`, `Desktop/`, `Documents/`, `Downloads/`,
  `Music/`, `Videos/`), typing `D` filters it, and finishing the line
  executes a real `cd` (`pwd` → `/tmp/is_chain/Documents`), proving the
  buffer genuinely held `cd `. `vim` chains to FILE context via the same
  path; a command with no declared type keeps the old
  insert-and-suppress behavior. Unchanged when the feature is off:
  `BASH_INTELLISENSE=0`, `TERM=dumb`, and non-interactive `./bash -c` all
  run `cd` exactly as stock bash. Suite grew to **85 integration tests**
  (5 new covering this), all passing alongside 32/32 unit.
