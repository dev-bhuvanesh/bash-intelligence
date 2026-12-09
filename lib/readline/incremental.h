/* incremental.h -- Bash IntelliSense: change detection and incremental
   updates across the database, cache and prefix indexes. */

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

#ifndef _SUGG_INCREMENTAL_H_
#define _SUGG_INCREMENTAL_H_

#include <sys/types.h>
#include "suggmodel.h"

/* Noticing that something changed, and then changing only what it
   affected.

   The layers below this one each know how to update themselves; what
   was missing is anything that decides *when* and applies a change to
   all of them in an order that leaves no window where they disagree.
   That order is fixed:

     detect -> update the database -> invalidate the cache
            -> update the index    -> verify

   The database is authoritative.  The cache and the indexes are
   derived views of it, so when they cannot be updated they are
   discarded rather than repaired in place: a rebuilt index costs
   microseconds, while an index that disagrees with the database shows
   the user a command that is no longer there.  Every failure path here
   therefore ends in "drop the derived copy", never in "carry on and
   hope".

   Two properties are load-bearing.

   Only what changed is touched.  A change to make invalidates the
   cached answers for the prefixes of "make" - "", "m", "ma", "mak",
   "make" - and nothing else, so cached results for ls, cd or man are
   still there afterwards.  That is strlen(name)+1 constant-time drops
   rather than a scan or a clear.

   Nothing here blocks.  Detection is a string comparison for $PATH and
   one stat for a directory, throttled so that repeated polling cannot
   turn into repeated syscalls, and every entry point returns a code
   rather than failing.  A broken detector, database, cache or index
   degrades into "no incremental update happened", which the layers
   below already handle as an ordinary miss. */

#define SUGG_INCR_OK		0
#define SUGG_INCR_ERR		(-1)	/* nothing was applied            */
#define SUGG_INCR_DISABLED	(-2)	/* not initialized                */
#define SUGG_INCR_REPAIRED	1	/* applied, but a derived view
					   had to be rebuilt rather than
					   updated in place                */

/* What a detected change refers to. */
#define SUGG_CHANGE_NONE	0
#define SUGG_CHANGE_ADDED	1
#define SUGG_CHANGE_REMOVED	2
#define SUGG_CHANGE_MODIFIED	3

#define SUGG_WATCH_MAX		64	/* watched sources               */
#define SUGG_WATCH_MAX_KEY	1024

typedef struct sugg_change
  {
    int kind;			/* SUGG_KIND_* the change concerns  */
    int action;			/* SUGG_CHANGE_*                    */
    const char *key;		/* the watched source that moved    */
    const char *name;		/* the record, when known, else NULL */
  }
sugg_change_t;

typedef void (*sugg_change_cb_t) (const sugg_change_t *c, void *arg);

typedef struct sugg_incr_stats
  {
    unsigned long polls;
    unsigned long polls_skipped;	/* throttled away              */
    unsigned long changes;		/* sources seen to move        */
    unsigned long db_adds;
    unsigned long db_removes;
    unsigned long cache_drops;		/* individual keys dropped     */
    unsigned long cache_scope_drops;	/* whole scopes dropped        */
    unsigned long index_rebuilds;	/* derived view discarded      */
    unsigned long pcache_drops;		/* persistent shards removed   */
    unsigned long verifies;
    unsigned long inconsistencies;	/* found by verify, repaired   */
    unsigned long failures;
  }
sugg_incr_stats_t;

/* ---- lifecycle ----------------------------------------------------- */

extern int sugg_incr_init (void);
extern void sugg_incr_shutdown (void);
extern int sugg_incr_ready (void);

/* ---- change detection ---------------------------------------------

   A watch remembers a stamp for one source and reports when it moves.
   Two flavours, because the cheap one is worth keeping cheap:

   A string watch compares a value the caller already has - $PATH is
   the case that matters - and costs no syscall at all, so it is
   reasonable to check often.

   A path watch stats a directory or file for its modification time.
   That is one syscall, and repeated polls within the throttle interval
   reuse the previous answer rather than repeating it. */

/* Remember VALUE under KEY.  Returns 0, or -1 when the table is full,
   which is a "cannot detect" and not an error the caller must handle:
   the sugg_changed_* functions below report such a source as changed
   on every call. */
extern int sugg_watch_string (const char *key, const char *value);

/* Watch a directory or file's modification time.  Records the current
   stamp; a source that does not exist yet is watched as absent, so its
   appearance is itself a change. */
extern int sugg_watch_path (const char *path);

extern int sugg_unwatch (const char *key);
extern int sugg_watch_count (void);
extern void sugg_unwatch_all (void);

/* Has this source moved since it was last checked?  Non-zero when it
   has, and the stored stamp is updated so the same change is not
   reported twice.  A source that is not watched is reported as
   changed once and then watched, so a caller need not register
   first.  A source that cannot be watched - the table is full, or the
   key is unusable - is reported as changed every time: "cannot tell"
   must cost a rebuild, never a stale answer kept for ever. */
extern int sugg_changed_string (const char *key, const char *value);
extern int sugg_changed_path (const char *path);

/* Check every watch.  Returns how many moved; CB is called once per
   change if it is not NULL.  String watches cannot be polled - their
   value has to come from the caller - so this covers path watches
   only. */
extern int sugg_change_poll (sugg_change_cb_t cb, void *arg);

/* Minimum seconds between re-stat'ing the same path watch.  Default
   SUGG_CHANGE_DEFAULT_INTERVAL; 0 checks every time.  This is what
   keeps "poll on every keystroke" from meaning "stat on every
   keystroke". */
#define SUGG_CHANGE_DEFAULT_INTERVAL	1L
extern void sugg_change_set_interval (long seconds);

/* ---- incremental updates -------------------------------------------

   Each of these runs the full sequence for one change and leaves the
   three components agreeing.  They are safe to call when any component
   is absent: a missing cache or index simply has nothing to
   invalidate. */

/* One command appeared or its description changed. */
extern int sugg_incr_command_add (const char *name, const char *desc,
				  int origin, int priority);

/* One command went. */
extern int sugg_incr_command_remove (const char *name);

/* One option of one command appeared or changed. */
extern int sugg_incr_option_add (const char *cmd, const char *opt,
				 const char *desc, unsigned int meta,
				 int priority);
extern int sugg_incr_option_remove (const char *cmd, const char *opt);

/* Everything known about one command's options is stale - its manual
   page changed, say.  Only that command is affected. */
extern int sugg_incr_options_changed (const char *cmd);

/* A directory's contents changed.  Drops what was cached about that
   directory and the index built over it, and nothing about any
   other. */
extern int sugg_incr_directory_changed (const char *dir);

/* Bring one provider's share of the command database into line with
   NAMES, applying only the differences: names here that the database
   does not hold at all are added under ORIGIN, records of ORIGIN that
   are not here are removed, and everything in both is left untouched.
   Records any other provider put there are never touched, even under a
   name that also appears here: a $PATH rescan neither deletes nor
   replaces the "cd" the shell registered.  Returns the number of
   records changed, or a negative code (including for an ORIGIN out of
   range).

   This is the shape a rescan takes - a provider produces the current
   list and hands it over, rather than the database being emptied and
   refilled, which would invalidate every cached answer and every index
   for the sake of one new command. */
extern int sugg_incr_sync_commands (const char *const *names, int n,
				    int origin);

/* ---- consistency ---------------------------------------------------

   The database is the authority; these check the derived views against
   it and repair what disagrees. */

/* Check one command: present in the index if and only if it is in the
   database, and pointing at the database's entry.  Repairs what it
   finds.  Returns SUGG_INCR_OK, SUGG_INCR_REPAIRED, or a negative
   code. */
extern int sugg_incr_verify_command (const char *name);

/* Check the whole command index against the database, rebuilding it if
   they disagree in count or content. */
extern int sugg_incr_verify_all (void);

extern void sugg_incr_stats (sugg_incr_stats_t *out);
extern void sugg_incr_reset_stats (void);

#endif /* _SUGG_INCREMENTAL_H_ */
