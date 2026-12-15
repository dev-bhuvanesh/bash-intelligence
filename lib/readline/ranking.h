/* ranking.h -- Bash IntelliSense: suggestion priority ranking. */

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

#ifndef _SUGG_RANKING_H_
#define _SUGG_RANKING_H_

/* Record one use of NAME (accepted from the popup or executed as a
   command).  Bumps its frequency counter and recency tick. */
extern void sugg_rank_note_use (const char *name);

/* Fetch NAME's use statistics; both outputs are 0 when NAME has never
   been recorded. */
extern void sugg_rank_stats (const char *name, unsigned int *freq,
			     unsigned int *tick);

/* The same for a directory, by its basename: the one given to a command
   that takes a directory (cd DIR), counted apart from command names so
   a directory and a command that share a name never rank each other. */
extern void sugg_rank_note_dir (const char *name);
extern void sugg_rank_dir_stats (const char *name, unsigned int *freq,
				 unsigned int *tick);

/* Record one execution of a complete command LINE, and report how
   many times it has been executed this session.  Kept separate from
   the command-name counters above, and independent of the history
   list, so shell settings that collapse duplicates (HISTCONTROL=
   ignoredups and friends) cannot hide repeated use.  RAM only:
   nothing is written to disk and everything is lost on exit. */
extern void sugg_rank_note_line (const char *line);
extern unsigned int sugg_rank_line_uses (const char *line);

/* Collect the command lines recorded this session that begin with the
   PLEN bytes of PREFIX and have been executed more than MIN_USES
   times, most used first, then most recent.  Lines identical to the
   prefix itself are skipped (there would be nothing to insert).  Up
   to MAX malloc'd copies are stored in OUT and the count returned.
   The source is the engine's own RAM-only table, so promotion works
   no matter how the shell's history list is configured. */
extern int sugg_rank_lines (const char *prefix, int plen,
			    unsigned int min_uses, char **out, int max);

/* Sort NAMES[0..N-1] in place by the ranking policy:
     1. exact match with PREFIX first,
     2. higher use frequency,
     3. more recent use,
     4. the curated popularity tier (sugg_cmd_popularity),
     5. ascending byte order.  */
extern void sugg_rank_sort (char **names, int n, const char *prefix);

/* How many names and lines the session tables hold.  Bounded: past a
   fixed limit the one-off and least recently used entries are dropped,
   so a long-lived shell neither grows without end nor pays per keystroke
   for its whole past. */
extern unsigned int sugg_rank_count (void);

#endif /* _SUGG_RANKING_H_ */
