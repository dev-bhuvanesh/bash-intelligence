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

/* Call FN (NAME, ARG) for every command name with a recorded use that
   starts with PREFIX, in no particular order.  Directories and whole
   lines are not command names and are never visited.  Only these
   names, and the curated popular ones, can rank ahead of byte order;
   the command provider relies on that to stop its walk early. */
typedef void (*sugg_rank_name_cb_t) (const char *name, void *arg);
extern void sugg_rank_foreach_used (const char *prefix,
				    sugg_rank_name_cb_t fn, void *arg);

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

/* The best of any number of names by the same policy, in storage for
   only the ones kept.  Offer sugg_rank_top_add every name that could
   make the list, not a capped first batch: ranking only the
   alphabetically first 512 matches, as the popup used to, meant a
   command used every day but late in the alphabet could never reach the
   top under a short prefix.  A name is copied only while it is among
   the best MAX (at most SUGG_RANK_TOP_MAX).  Nothing here is persisted. */
#define SUGG_RANK_TOP_MAX	128

typedef struct sugg_rank_top_ent
{
  char *name;			/* malloc'd copy */
  int exact;			/* the name is the prefix itself */
  unsigned int freq, tick;	/* session use, as sugg_rank_stats */
  int pop;			/* curated popularity tier */
}
sugg_rank_top_ent_t;

typedef struct sugg_rank_top
{
  sugg_rank_top_ent_t ent[SUGG_RANK_TOP_MAX];	/* a heap, worst at [0] */
  int count, max;
  const char *prefix;
}
sugg_rank_top_t;

extern void sugg_rank_top_init (sugg_rank_top_t *top, const char *prefix,
				int max);
extern void sugg_rank_top_add (sugg_rank_top_t *top, const char *name);

/* Move the kept names into OUT, best first, and return how many; the
   caller owns them, and TOP is empty again. */
extern int sugg_rank_top_take (sugg_rank_top_t *top, char **out);

/* How many names and lines the session tables hold.  Bounded: past a
   fixed limit the one-off and least recently used entries are dropped,
   so a long-lived shell neither grows without end nor pays per keystroke
   for its whole past. */
extern unsigned int sugg_rank_count (void);

#endif /* _SUGG_RANKING_H_ */
