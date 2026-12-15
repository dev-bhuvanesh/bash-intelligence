/* descriptions.h -- Bash IntelliSense: real descriptions for
   commands and their flags, shown in the popup.

   Every row the popup offers for a command or a flag carries an
   actual, human-readable description - never a placeholder word
   like "command" or "hint".  Two sources feed this:

     1. Curated tables in descriptions.c, covering the commands and
	flags people type constantly (ls, cp, grep, git, man, ...).

     2. Tool-family patterns, for names the tables do not list
	individually but whose family is recognizable.

   Nothing here consults the system at run time.  An earlier design
   looked a missing command up in the whatis(1) database by spawning a
   subprocess; several rounds of narrower fixes each addressed a real
   way that corrupted terminal output around the popup, and the
   corruption kept resurfacing, so the subprocess was removed
   entirely.  A command outside both sources gets a blank description,
   which is the correct answer - never a placeholder.

   Flags are curated only: per-flag documentation cannot be parsed
   reliably out of --help or man page text in bounded time, so only
   flags with a real description are ever offered; anything without
   one is simply not suggested, rather than shown unlabeled or
   fake. */

/* Copyright (C) 2026 Free Software Foundation, Inc.

   This file is part of the GNU Readline Library (Readline).

   Readline is free software: you can redistribute it and/or modify it
   under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.

   Readline is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with Readline.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef _SUGG_DESCRIPTIONS_H_
#define _SUGG_DESCRIPTIONS_H_

/* A description of command CMD, or NULL when none is available (not
   in the curated table, and no whatis(1) entry either).  Checks the
   curated table first; on a miss, looks the name up against the
   system's whatis database once and caches the answer (positive or
   negative) for the rest of this session under CMD's own name, so
   later calls for the same CMD never spawn a process again.  The
   returned string belongs to the description subsystem; do not free
   it and do not hold the pointer across many keystrokes without
   re-fetching (though in practice it never changes once cached). */
extern const char *sugg_cmd_description (const char *cmd);

/* How commonly CMD is used across Linux systems worldwide, as a
   coarse tier (0 = most common); commands not in the table return a
   large number so they sort after every known one.  Used only to
   order the popup - session-specific usage (how often THIS user has
   typed something) still takes priority over this. */
extern int sugg_cmd_popularity (const char *name);

/* Call FN (NAME, ARG) for every name in the popularity table that
   starts with PREFIX.  With the names that have a recorded use, these
   are the only ones that rank ahead of byte order. */
typedef void (*sugg_popular_cb_t) (const char *name, void *arg);
extern void sugg_popular_foreach (const char *prefix, sugg_popular_cb_t fn,
				  void *arg);

/* Non-zero when NAME is an internal/non-interactive helper binary
   (a tracing tool's compiled helper, a toolchain wrapper, ...) that
   should never appear in the popup, regardless of how it ranks. */
extern int sugg_cmd_is_noise (const char *name);

/* A description of FLAG as used by CMD, or NULL when that pair is
   not in the curated table.  No live lookup is attempted for flags;
   see the file comment for why.  The popup must not offer a flag
   whose description comes back NULL here. */
extern const char *sugg_flag_description (const char *cmd, const char *flag);

/* The full NULL-terminated list of curated flags for CMD, sourced
   from the same table that backs sugg_flag_description, so every flag
   it returns is guaranteed to have a real description.  Returns NULL
   when CMD has no curated flags. */
extern const char * const *sugg_desc_flag_list (const char *cmd);

/* The universal flags offered for a command with no curated entry of
   its own, together with their descriptions - "-h"/"--help" and
   friends are close enough to universal across command-line tools
   that a real, accurate description is possible even without
   knowing the specific command. */
extern const char * const *sugg_universal_flags (void);

/* A real description for one of the flags sugg_universal_flags()
   lists, or NULL.  Every flag that list returns has one. */
extern const char *sugg_universal_flag_description (const char *flag);

/* What a command expects in its argument position (cmd_arg_types[] in
   descriptions.c).  Everything downstream switches on the type, never
   on the command's name. */
#define SUGG_ARG_NONE	0	/* nothing special: cheat-sheet flags */
#define SUGG_ARG_DIR	1	/* directories only */
#define SUGG_ARG_FILE	2	/* directories first, then files */

extern int sugg_arg_type (const char *cmd);

#endif /* _SUGG_DESCRIPTIONS_H_ */
