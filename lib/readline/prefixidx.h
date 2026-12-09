/* prefixidx.h -- Bash IntelliSense: prefix indexes over suggestion data. */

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

#ifndef _SUGG_PREFIXIDX_H_
#define _SUGG_PREFIXIDX_H_

#include "suggmodel.h"
#include "datastore.h"

/* A lookup layer between the databases and the suggestion engine, so
   answering "what starts with ma" does not mean examining everything
   that does not.

   The structure is a sorted array of pointers into data somebody else
   owns.  Sorted order is the whole trick: every name sharing a prefix
   is contiguous, so a prefix is not a filter to be applied to each
   candidate but a pair of binary searches producing a range.  Typing
   another character narrows that range; it never rescans.

     man make mkdir more mount ls  ->  ls make man mkdir more mount
                                             |<--- "m" --->|
                                             |<-"ma">|
                                                 |"man"

   Two consequences worth stating plainly.

   A lookup copies nothing.  The result is a pointer into the index's
   own array plus a count, so the cost of asking is independent of how
   many candidates come back, and the entries themselves exist exactly
   once - in the database that owns them.

   The index borrows, so it must be kept in step.  It holds
   const sugg_entry_t * into a store, which stay valid as long as the
   entry is in that store; removing an entry from the store without
   removing it from the index leaves a dangling pointer.  That is what
   the incremental add/remove calls are for, and it is why they exist
   rather than a rebuild: correctness first, speed second.

   The index is an optimization and never the source of truth.  Every
   lookup can fail - no index, a stale one, one that never got built -
   and every failure is reported as "no range", which means the caller
   does what it did before: ask the database.  Nothing here can make
   the shell misbehave, because nothing here is required to work.

   It also stops short of being clever.  Below SUGG_INDEX_SCAN_MAX
   entries a lookup walks the array instead of bisecting it, because at
   that size the walk is faster and the brief asks for no structure that
   a small dataset does not need.  The crossover is measured by the
   benchmark in the test suite rather than assumed. */

#define SUGG_INDEX_OK		0
#define SUGG_INDEX_ERR		(-1)	/* bad argument                */
#define SUGG_INDEX_ABSENT	(-2)	/* no such index or entry      */
#define SUGG_INDEX_STALE	(-3)	/* stamp no longer matches     */

/* Below this many entries, bisecting costs more than walking. */
#define SUGG_INDEX_SCAN_MAX	32

/* Registry bound.  One command index, plus the option indexes and
   directory indexes actually in use - a small set by construction, so
   the registry is a plain array and is searched linearly. */
#define SUGG_INDEX_MAX_REGISTERED	128

/* Longest scope (owning command, or directory path) an index is keyed
   by. */
#define SUGG_INDEX_MAX_SCOPE		1024

typedef struct sugg_index sugg_index_t;

/* The answer to a prefix lookup: a window onto the index's array.

   ITEMS points into the index and stays valid until the next call that
   modifies that index.  Later stages - ranking, the popup's item limit,
   scrolling - work from this window; the index decides which candidates
   are in play and takes no view on their order beyond name order, or on
   how many of them anything downstream chooses to show. */
typedef struct sugg_index_range
  {
    const sugg_entry_t * const *items;
    int count;
  }
sugg_index_range_t;

typedef struct sugg_index_stats
  {
    unsigned long lookups;
    unsigned long scans;	/* answered by walking (small index)  */
    unsigned long bisects;	/* answered by binary search          */
    unsigned long adds;
    unsigned long removes;
    unsigned long updates;
    unsigned long rebuilds;
    unsigned long stale_hits;	/* lookups refused on a stamp mismatch */
  }
sugg_index_stats_t;

/* ---- one index ---------------------------------------------------- */

extern sugg_index_t *sugg_index_create (int kind, const char *scope);
extern void sugg_index_destroy (sugg_index_t *ix);

/* Insert or replace one entry, keeping sort order.  Incremental: one
   new command costs a binary search and a move of the tail, not a
   rebuild.  The index stores E itself, not a copy, so E must outlive
   its membership. */
extern int sugg_index_add (sugg_index_t *ix, const sugg_entry_t *e);

/* Drop NAME.  Call this before the owning store frees the entry. */
extern int sugg_index_remove (sugg_index_t *ix, const char *name);

/* Point NAME at a different entry, for data replaced in place.  The
   position does not move, because the name - which is what the order is
   on - has not changed. */
extern int sugg_index_update (sugg_index_t *ix, const sugg_entry_t *e);

/* Fill IX from every entry of KIND/SCOPE in ST, replacing what it held.
   One pass and a single sort rather than a run of insertions. */
extern int sugg_index_build (sugg_index_t *ix, sugg_store_t *st);

extern int sugg_index_clear (sugg_index_t *ix);
extern int sugg_index_count (const sugg_index_t *ix);

/* Locate the entries beginning with PREFIX.  An empty or NULL prefix
   selects everything.  On anything other than SUGG_INDEX_OK, *OUT is
   emptied, so a caller that ignores the return value still sees no
   candidates rather than stale ones. */
extern int sugg_index_lookup (sugg_index_t *ix, const char *prefix,
			      sugg_index_range_t *out);

/* Find one exact name, or NULL. */
extern const sugg_entry_t *sugg_index_find (sugg_index_t *ix,
					    const char *name);

/* ---- validity stamps ----------------------------------------------

   Directory contents change far more often than a command database, so
   a directory index carries the modification time it was built from.  A
   lookup that presents a different stamp is refused as stale rather
   than answered from data that no longer describes the directory - the
   caller relists and rebuilds, and only that one directory is affected.

   A stamp of 0 means "do not check", which is what the command and
   option indexes use. */
extern void sugg_index_set_stamp (sugg_index_t *ix, long stamp);
extern long sugg_index_stamp (const sugg_index_t *ix);

/* Like sugg_index_lookup, but refuses with SUGG_INDEX_STALE unless the
   index was built from STAMP. */
extern int sugg_index_lookup_stamped (sugg_index_t *ix, const char *prefix,
				      long stamp, sugg_index_range_t *out);

/* ---- registry ------------------------------------------------------

   Indexes are addressed by the same (kind, scope) pair the rest of the
   data layer uses, so one command's options can never be reached
   through another's. */

/* Start the registry and begin listening to the command and option
   databases and the result cache, so an index never outlives an entry
   it borrows.  Returns 0, or -1 when either owner cannot take another
   observer: a registry that cannot listen does not start at all. */
extern int sugg_index_registry_init (void);
extern void sugg_index_registry_shutdown (void);
extern int sugg_index_registry_ready (void);

/* Find the index for (KIND, SCOPE), creating it when CREATE is
   non-zero.  NULL when absent, or when the registry is full - which is
   a miss, not a failure. */
extern sugg_index_t *sugg_index_get (int kind, const char *scope, int create);

/* Forget one index.  Targeted: dropping man's options leaves every
   other command's index alone. */
extern int sugg_index_drop (int kind, const char *scope);

extern int sugg_index_registry_count (void);

/* ---- the three named indexes --------------------------------------

   Thin wrappers that fix the kind and the scope.  They exist so callers
   state what they want rather than assembling a key, and so the command
   index cannot accidentally be asked an option question. */

/* Commands: m -> man, make, mkdir, mount. */
extern int sugg_cmdindex_build (void);
extern int sugg_cmdindex_lookup (const char *prefix, sugg_index_range_t *out);
extern int sugg_cmdindex_add (const char *name);
extern int sugg_cmdindex_remove (const char *name);
extern int sugg_cmdindex_count (void);

/* Options, scoped to their command: ("man", "--") never sees ls's. */
extern int sugg_optindex_build (const char *cmd);
extern int sugg_optindex_lookup (const char *cmd, const char *prefix,
				 sugg_index_range_t *out);
extern int sugg_optindex_add (const char *cmd, const char *opt);
extern int sugg_optindex_remove (const char *cmd, const char *opt);
extern int sugg_optindex_drop (const char *cmd);
extern int sugg_optindex_count (const char *cmd);

/* Directories.  ITEMS is borrowed, not copied, so it must outlive the
   index; MTIME is the stamp a later lookup has to present. */
extern int sugg_dirindex_build (const char *dir, long mtime,
				const sugg_entry_t *items, int count);
extern int sugg_dirindex_lookup (const char *dir, const char *prefix,
				 long mtime, sugg_index_range_t *out);
extern int sugg_dirindex_drop (const char *dir);

extern void sugg_index_stats (sugg_index_stats_t *out);
extern void sugg_index_reset_stats (void);

#endif /* _SUGG_PREFIXIDX_H_ */
