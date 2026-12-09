/* incremental.c -- Bash IntelliSense: change detection and incremental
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

#define READLINE_LIBRARY

#if defined (HAVE_CONFIG_H)
#  include <config.h>
#endif

#include <sys/types.h>
#include <sys/stat.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <time.h>

#if defined (HAVE_UNISTD_H)
#  include <unistd.h>
#endif
#if defined (HAVE_STDLIB_H)
#  include <stdlib.h>
#else
#  include "ansi_stdlib.h"
#endif

#include "xmalloc.h"
#include "suggmodel.h"
#include "datastore.h"
#include "suggdb.h"
#include "suggcache.h"
#include "prefixidx.h"
#include "pcache.h"
#include "incremental.h"
#include "dirstamp.h"

/* Longest record name whose prefixes are invalidated one by one.  A
   name longer than this has its whole scope dropped instead: the point
   of the per-prefix walk is that it is cheaper than a scan, and past
   some length it stops being. */
#define INCR_MAX_PREFIX_WALK	128

/* A path watch remembers its source as a full stamp (see dirstamp.h).
   It used to be a single long, mtime XOR (size << 1): a change within
   the second went unseen, and an mtime two seconds later with a size one
   smaller cancelled out to the same value. */
typedef struct watch
  {
    char *key;			/* owned */
    char *value;		/* owned, string watches only        */
    sugg_dirstamp_t stamp;	/* path watches                      */
    long checked;		/* when this watch was last stat'd   */
    int is_path;
    int present;		/* did the path exist last time      */
  }
watch_t;

static watch_t watches[SUGG_WATCH_MAX];
static int nwatches = 0;
static int incr_up = 0;
static long poll_interval = SUGG_CHANGE_DEFAULT_INTERVAL;
static sugg_incr_stats_t stats;

/* ---- small helpers ------------------------------------------------- */

static char *
dup_str (const char *s)
{
  size_t n;
  char *p;

  if (s == 0)
    return (char *) 0;
  n = strlen (s) + 1;
  p = (char *) xmalloc (n);
  memcpy (p, s, n);
  return p;
}

static watch_t *
find_watch (const char *key)
{
  int i;

  if (key == 0)
    return (watch_t *) 0;
  for (i = 0; i < nwatches; i++)
    if (strcmp (watches[i].key, key) == 0)
      return &watches[i];
  return (watch_t *) 0;
}

static void
free_watch (watch_t *w)
{
  xfree (w->key);
  xfree (w->value);
  w->key = w->value = (char *) 0;
}

static watch_t *
new_watch (const char *key)
{
  watch_t *w;

  if (nwatches >= SUGG_WATCH_MAX)
    return (watch_t *) 0;
  if (key == 0 || *key == '\0' || strlen (key) > SUGG_WATCH_MAX_KEY)
    return (watch_t *) 0;

  w = &watches[nwatches++];
  w->key = dup_str (key);
  w->value = (char *) 0;
  memset (&w->stamp, 0, sizeof (w->stamp));
  w->checked = 0;
  w->is_path = 0;
  w->present = 0;
  return w;
}

/* Result of trying to stamp a path. */
#define STAMP_PRESENT	0
#define STAMP_ABSENT	1
#define STAMP_UNKNOWN	2

/* Read a path's modification stamp.

   The three outcomes are deliberately distinct.  A source that is
   absent is a legitimate state to remember, so that its later
   appearance registers as a change rather than as a first observation.
   A stat that fails for any other reason - a transient EACCES while
   permissions are being changed, an interrupted call, a full-blown
   ELOOP - says nothing about whether the source changed, and reporting
   it as a disappearance would invalidate a directory that is still
   sitting there unmodified.  Those are reported as UNKNOWN and the
   caller leaves the watch exactly as it found it. */
static int
path_stamp (const char *path, sugg_dirstamp_t *stamp)
{
  if (path == 0)
    {
      memset (stamp, 0, sizeof (*stamp));
      return STAMP_UNKNOWN;
    }

  /* The whole stamp participates, so that a rewrite within the same
     second, an mtime put back by tar or touch -d, or a directory
     re-created under the same name still registers.  This is a cache,
     so a missed change costs a wrong suggestion while a spurious one
     costs a rebuild. */
  if (sugg_dirstamp_take (path, stamp) == 0)
    return STAMP_PRESENT;

  if (errno == ENOENT || errno == ENOTDIR)
    return STAMP_ABSENT;
  return STAMP_UNKNOWN;
}

/* ---- lifecycle ------------------------------------------------------ */

int
sugg_incr_init (void)
{
  if (incr_up)
    return 0;
  nwatches = 0;
  memset (watches, 0, sizeof (watches));
  memset (&stats, 0, sizeof (stats));
  poll_interval = SUGG_CHANGE_DEFAULT_INTERVAL;
  incr_up = 1;
  return 0;
}

void
sugg_unwatch_all (void)
{
  int i;

  for (i = 0; i < nwatches; i++)
    free_watch (&watches[i]);
  nwatches = 0;
}

void
sugg_incr_shutdown (void)
{
  if (incr_up == 0)
    return;
  sugg_unwatch_all ();
  incr_up = 0;
}

int
sugg_incr_ready (void)
{
  return incr_up;
}

void
sugg_change_set_interval (long seconds)
{
  poll_interval = seconds < 0 ? 0 : seconds;
}

/* ---- change detection ----------------------------------------------- */

int
sugg_watch_string (const char *key, const char *value)
{
  watch_t *w;

  if (incr_up == 0)
    return -1;
  w = find_watch (key);
  if (w == 0)
    {
      w = new_watch (key);
      if (w == 0)
	return -1;
    }
  xfree (w->value);
  w->value = dup_str (value ? value : "");
  w->is_path = 0;
  return 0;
}

int
sugg_watch_path (const char *path)
{
  watch_t *w;

  if (incr_up == 0)
    return -1;
  w = find_watch (path);
  if (w == 0)
    {
      w = new_watch (path);
      if (w == 0)
	return -1;
    }
  w->is_path = 1;
  w->present = (path_stamp (path, &w->stamp) == STAMP_PRESENT);
  w->checked = (long) time ((time_t *) 0);
  return 0;
}

int
sugg_unwatch (const char *key)
{
  int i;

  if (incr_up == 0)
    return -1;
  for (i = 0; i < nwatches; i++)
    if (strcmp (watches[i].key, key) == 0)
      {
	free_watch (&watches[i]);
	watches[i] = watches[nwatches - 1];
	memset (&watches[nwatches - 1], 0, sizeof (watch_t));
	nwatches--;
	return 0;
      }
  return -1;
}

int
sugg_watch_count (void)
{
  return incr_up ? nwatches : 0;
}

int
sugg_changed_string (const char *key, const char *value)
{
  watch_t *w;
  const char *v = value ? value : "";

  if (incr_up == 0)
    return 0;

  w = find_watch (key);
  if (w == 0)
    {
      /* First sight of this source.  Recording it counts as a change,
	 because whatever was derived from it was derived before anyone
	 was watching.  So does failing to record it: a source that
	 cannot be watched cannot be said to be unchanged, and answering
	 "unchanged" meant whatever was derived from it was never
	 refreshed again. */
      sugg_watch_string (key, v);
      stats.changes++;
      return 1;
    }
  if (w->value && strcmp (w->value, v) == 0)
    return 0;

  xfree (w->value);
  w->value = dup_str (v);
  stats.changes++;
  return 1;
}

int
sugg_changed_path (const char *path)
{
  watch_t *w;
  long now;
  sugg_dirstamp_t stamp;
  int present, st;

  if (incr_up == 0 || path == 0)
    return 0;

  w = find_watch (path);
  if (w == 0)
    {
      /* As for a string: first sight, or no room to watch, is a change. */
      sugg_watch_path (path);
      stats.changes++;
      return 1;
    }

  now = (long) time ((time_t *) 0);

  /* Throttle, but only forwards.  A clock that jumps backwards - an NTP
     step, a container starting with a stale clock - would otherwise
     make now-checked negative and suppress every check until real time
     caught up, which is a stall rather than a throttle.  Treat a
     backwards jump as "check now" and re-anchor. */
  if (now < w->checked)
    w->checked = now;
  else if (poll_interval > 0 && now - w->checked < poll_interval)
    {
      /* Asked again too soon.  Reusing the previous answer is what
	 keeps a per-keystroke caller from turning into a per-keystroke
	 syscall.  Nothing is lost by it: the stored stamp is still the
	 one from before the change, so whatever happened inside the
	 interval is still there to be found on the next check that is
	 allowed through. */
      stats.polls_skipped++;
      return 0;
    }
  w->checked = now;

  st = path_stamp (path, &stamp);
  if (st == STAMP_UNKNOWN)
    {
      /* Could not tell.  Leaving the watch untouched means this is
	 neither reported as a change nor recorded as the new truth, so
	 a real change that happens to coincide with a transient failure
	 is still found on the next check. */
      return 0;
    }
  present = (st == STAMP_PRESENT);
  if (sugg_dirstamp_equal (&stamp, &w->stamp) && present == w->present)
    return 0;

  w->stamp = stamp;
  w->present = present;
  stats.changes++;
  return 1;
}

int
sugg_change_poll (sugg_change_cb_t cb, void *arg)
{
  int i, changed = 0;

  if (incr_up == 0)
    return 0;

  stats.polls++;
  for (i = 0; i < nwatches; i++)
    {
      if (watches[i].is_path == 0)
	continue;		/* a string watch needs the caller's value */
      if (sugg_changed_path (watches[i].key) == 0)
	continue;

      changed++;
      if (cb)
	{
	  sugg_change_t c;

	  c.kind = SUGG_KIND_DIRECTORY;
	  c.action = watches[i].present ? SUGG_CHANGE_MODIFIED
				        : SUGG_CHANGE_REMOVED;
	  c.key = watches[i].key;
	  c.name = (const char *) 0;
	  cb (&c, arg);
	}
    }
  return changed;
}

/* ---- targeted cache invalidation ------------------------------------

   A cached result is keyed by the text that was typed, so the answers
   a record can appear in are exactly those keyed by its own prefixes.
   Dropping those is strlen(name)+1 constant-time removals and leaves
   every other command's cached answers in place - which is the whole
   difference between this and clearing the cache. */
static int
invalidate_prefixes (int kind, const char *scope, const char *name)
{
  char buf[INCR_MAX_PREFIX_WALK + 1];
  size_t i, len;
  int dropped = 0;

  if (name == 0)
    return 0;
  len = strlen (name);

  /* The empty query is a real key - it caches "everything of this
     kind" - and any record belongs to it. */
  if (sugg_cache_drop (kind, scope, "") == SUGG_CACHE_OK)
    dropped++;

  if (len > INCR_MAX_PREFIX_WALK)
    {
      /* Past this length the walk stops being cheaper than the scan it
	 was avoiding.  Both counters move: the empty-query drop above
	 was an individual key, the rest was a scope. */
      stats.cache_drops += (unsigned long) dropped;
      dropped += sugg_cache_drop_scope (kind, scope);
      stats.cache_scope_drops++;
      return dropped;
    }

  for (i = 1; i <= len; i++)
    {
      memcpy (buf, name, i);
      buf[i] = '\0';
      if (sugg_cache_drop (kind, scope, buf) == SUGG_CACHE_OK)
	dropped++;
    }
  stats.cache_drops += (unsigned long) dropped;
  return dropped;
}

/* Remove the persistent shard a change has invalidated.

   The on-disk copy is validated on load against the schema version and
   the source it was derived from, but a package installed into a
   directory already on $PATH changes the command set without changing
   $PATH - so the shard would still pass validation and put the old
   command list back on the next start.  Dropping the shard is one
   unlink, off the interactive path, and the data is rebuilt from the
   providers, which is what the persistent cache is for.

   Guarded on the layer being in use, so a shell that never turned
   persistence on pays nothing at all. */
static void
drop_persistent (int kind, const char *scope)
{
  if (sugg_pcache_ready () == 0)
    return;
  if (sugg_pcache_invalidate (kind, scope) == SUGG_PCACHE_OK)
    stats.pcache_drops++;
}

/* ---- incremental updates --------------------------------------------

   Each follows the same sequence, and the order is the point: the
   database moves first because it is the authority, the cache is
   invalidated next so nothing can serve the old answer, and the index
   is reconciled last.  The index is normally already correct by then -
   it is updated from the database's own announcement as the first step
   runs - so the last step is a verification rather than a second
   update, and the only case it has to handle is the one where that
   announcement did not take. */

int
sugg_incr_command_add (const char *name, const char *desc, int origin,
		       int priority)
{
  int r;

  if (incr_up == 0)
    return SUGG_INCR_DISABLED;
  if (name == 0 || *name == '\0')
    return SUGG_INCR_ERR;

  /* 1. the database */
  if (sugg_cmddb_add (name, desc, origin, priority) != SUGG_STORE_OK)
    {
      stats.failures++;
      return SUGG_INCR_ERR;
    }
  stats.db_adds++;

  /* 2. the cache: only the prefixes this name can appear under */
  invalidate_prefixes (SUGG_KIND_COMMAND, (const char *) 0, name);
  drop_persistent (SUGG_KIND_COMMAND, (const char *) 0);

  /* 3./4. the index, and the check that it took */
  r = sugg_incr_verify_command (name);
  return r < 0 ? SUGG_INCR_ERR : r;
}

int
sugg_incr_command_remove (const char *name)
{
  int r;

  if (incr_up == 0)
    return SUGG_INCR_DISABLED;
  if (name == 0 || *name == '\0')
    return SUGG_INCR_ERR;

  /* 1. the database */
  if (sugg_cmddb_remove (name) == SUGG_STORE_OK)
    stats.db_removes++;

  /* 2. the cache, once.

     This used to run both before and after the database write, on the
     theory that the gap between them was a window in which a cached
     answer could still name a record the database had dropped.  It is
     not: nothing outside suggcache.c calls sugg_cache_store, and the
     only thing the database does on the way through is announce the
     removal to the prefix index, which touches no cache.  So nothing
     can put an entry back between the two, and the first pass was
     dropping keys the second pass then found already gone.

     The invalidation is unconditional rather than conditional on the
     removal having succeeded, which is what the earlier pass was
     really buying: being asked to remove something the database does
     not have usually means some view has drifted, and that is exactly
     when the cache most needs clearing of it. */
  invalidate_prefixes (SUGG_KIND_COMMAND, (const char *) 0, name);
  drop_persistent (SUGG_KIND_COMMAND, (const char *) 0);

  /* 3./4. the index, and the check that it took */
  r = sugg_incr_verify_command (name);
  return r < 0 ? SUGG_INCR_ERR : r;
}

int
sugg_incr_option_add (const char *cmd, const char *opt, const char *desc,
		      unsigned int meta, int priority)
{
  if (incr_up == 0)
    return SUGG_INCR_DISABLED;
  if (cmd == 0 || *cmd == '\0' || opt == 0 || *opt == '\0')
    return SUGG_INCR_ERR;

  if (sugg_optdb_add (cmd, opt, desc, meta, priority) != SUGG_STORE_OK)
    {
      stats.failures++;
      return SUGG_INCR_ERR;
    }
  stats.db_adds++;

  /* Scoped to the owning command, so another command's cached options
     are not touched. */
  invalidate_prefixes (SUGG_KIND_OPTION, cmd, opt);
  drop_persistent (SUGG_KIND_OPTION, cmd);
  return SUGG_INCR_OK;
}

int
sugg_incr_option_remove (const char *cmd, const char *opt)
{
  if (incr_up == 0)
    return SUGG_INCR_DISABLED;
  if (cmd == 0 || *cmd == '\0' || opt == 0 || *opt == '\0')
    return SUGG_INCR_ERR;

  /* One invalidation, after the database write and unconditional - see
     sugg_incr_command_remove for why the second pass was redundant. */
  if (sugg_optdb_remove (cmd, opt) == SUGG_STORE_OK)
    stats.db_removes++;
  invalidate_prefixes (SUGG_KIND_OPTION, cmd, opt);
  drop_persistent (SUGG_KIND_OPTION, cmd);
  return SUGG_INCR_OK;
}

int
sugg_incr_options_changed (const char *cmd)
{
  int dropped;

  if (incr_up == 0)
    return SUGG_INCR_DISABLED;
  if (cmd == 0 || *cmd == '\0')
    return SUGG_INCR_ERR;

  /* Everything known about this command's options is suspect, but only
     this command's: the database records, the cached answers and the
     index all go, and no other command is disturbed. */
  sugg_optdb_remove_command (cmd);
  dropped = sugg_cache_drop_scope (SUGG_KIND_OPTION, cmd);
  if (dropped > 0)
    stats.cache_scope_drops++;
  sugg_optindex_drop (cmd);
  drop_persistent (SUGG_KIND_OPTION, cmd);
  stats.index_rebuilds++;
  return SUGG_INCR_OK;
}

int
sugg_incr_directory_changed (const char *dir)
{
  int dropped;

  if (incr_up == 0)
    return SUGG_INCR_DISABLED;
  if (dir == 0 || *dir == '\0')
    return SUGG_INCR_ERR;

  /* A directory listing is not stored record by record, so there is
     nothing to update incrementally inside it - the whole listing is
     stale together.  What stays incremental is the blast radius: this
     directory only. */
  dropped = sugg_cache_drop_scope (SUGG_KIND_DIRECTORY, dir);
  if (dropped > 0)
    stats.cache_scope_drops++;
  sugg_dirindex_drop (dir);
  stats.index_rebuilds++;

  /* Re-stamp the watch so the same change is not reported again.  A
     stamp that cannot be read is left alone rather than zeroed, so the
     next poll re-examines it instead of treating it as vanished. */
  {
    watch_t *w = find_watch (dir);
    sugg_dirstamp_t stamp;
    int st;

    if (w)
      {
	st = path_stamp (dir, &stamp);
	if (st != STAMP_UNKNOWN)
	  {
	    w->stamp = stamp;
	    w->present = (st == STAMP_PRESENT);
	  }
	w->checked = (long) time ((time_t *) 0);
      }
  }
  return SUGG_INCR_OK;
}

/* ---- rescan diff ----------------------------------------------------- */

typedef struct namelist
  {
    char **v;
    int n, cap;
  }
namelist_t;

static int
collect_name (const sugg_entry_t *e, void *arg)
{
  namelist_t *l = (namelist_t *) arg;

  if (l->n == l->cap)
    {
      l->cap = l->cap ? l->cap * 2 : 128;
      l->v = (char **) xrealloc (l->v, (size_t) l->cap * sizeof (char *));
    }
  l->v[l->n++] = dup_str (e->name);
  return 0;
}

/* A rescan's view of the database is only the records its own provider
   put there.  Seeing everything, a $PATH rescan found the builtins and
   reserved words the shell had registered - "cd", "if" - missing from
   its list and deleted them. */
typedef struct originlist
  {
    namelist_t *l;
    int origin;
  }
originlist_t;

static int
collect_origin (const sugg_entry_t *e, void *arg)
{
  originlist_t *o = (originlist_t *) arg;

  if ((int) e->origin != o->origin)
    return 0;
  return collect_name (e, o->l);
}

static void
free_namelist (namelist_t *l)
{
  int i;

  for (i = 0; i < l->n; i++)
    xfree (l->v[i]);
  xfree (l->v);
  l->v = 0;
  l->n = l->cap = 0;
}

static int
cmp_str (const void *a, const void *b)
{
  return strcmp (*(const char *const *) a, *(const char *const *) b);
}

int
sugg_incr_sync_commands (const char *const *names, int n, int origin)
{
  namelist_t have;
  originlist_t mine;
  const char **want;
  int i, j, nwant = 0, changed = 0;

  if (incr_up == 0)
    return SUGG_INCR_DISABLED;
  if (n < 0 || (n > 0 && names == 0))
    return SUGG_INCR_ERR;
  if (origin <= SUGG_ORIGIN_UNKNOWN || origin >= SUGG_ORIGIN_MAX)
    return SUGG_INCR_ERR;
  if (sugg_cmddb_ready () == 0)
    return SUGG_INCR_ERR;

  /* Both sides sorted, then walked in step.  The alternative - emptying
     the database and refilling it - would be simpler and would throw
     away every cached answer and every index to discover that nothing
     had changed. */
  have.v = 0;
  have.n = have.cap = 0;
  mine.l = &have;
  mine.origin = origin;
  sugg_cmddb_walk (collect_origin, &mine);
  if (have.n > 1)
    qsort (have.v, (size_t) have.n, sizeof (char *), cmp_str);

  /* Copy out the usable names, keeping the caller's array const: this
     sorts the pointers, not the strings, and the strings belong to the
     caller throughout.  Entries that are NULL or empty are dropped
     here rather than being handed to the database to reject one at a
     time. */
  want = (const char **) xmalloc ((size_t) (n ? n : 1)
				  * sizeof (const char *));
  for (i = 0; i < n; i++)
    if (names[i] && names[i][0])
      want[nwant++] = names[i];
  if (nwant > 1)
    qsort (want, (size_t) nwant, sizeof (const char *), cmp_str);

  i = j = 0;
  while (i < have.n || j < nwant)
    {
      int c;

      if (i >= have.n)
	c = 1;			/* only in the new list: added   */
      else if (j >= nwant)
	c = -1;			/* only in the database: removed */
      else
	c = strcmp (have.v[i], want[j]);

      if (c == 0)
	{
	  /* In both.  Left alone - this is the case that makes the diff
	     worth doing, and it is the overwhelming majority. */
	  i++;
	  j++;
	}
      else if (c < 0)
	{
	  if (sugg_incr_command_remove (have.v[i]) >= 0)
	    changed++;
	  i++;
	}
      else
	{
	  /* New to this provider.  If another provider already holds the
	     name its record stands: a $PATH copy of "cd" must not replace
	     the shell's own, and a bare $PATH record must not replace a
	     curated one that carries a description. */
	  if (sugg_cmddb_lookup (want[j]) == 0
	      && sugg_incr_command_add (want[j], (const char *) 0, origin,
					SUGG_PRIORITY_DEFAULT) >= 0)
	    changed++;
	  j++;
	}

      /* A provider that lists the same name twice - two directories on
	 $PATH holding it, most obviously - must not make that look like
	 a change.  Skipping the repeats here keeps the walk in step and
	 the reported count honest. */
      while (j > 0 && j < nwant && strcmp (want[j], want[j - 1]) == 0)
	j++;
    }

  xfree (want);
  free_namelist (&have);
  return changed;
}

/* ---- consistency ------------------------------------------------------ */

int
sugg_incr_verify_command (const char *name)
{
  const sugg_entry_t *dbe, *ixe;
  sugg_index_t *ix;

  if (incr_up == 0)
    return SUGG_INCR_DISABLED;
  if (name == 0 || *name == '\0')
    return SUGG_INCR_ERR;

  stats.verifies++;

  ix = sugg_index_get (SUGG_KIND_COMMAND, (const char *) 0, 0);
  if (ix == 0)
    return SUGG_INCR_OK;	/* no index to disagree with */

  dbe = sugg_cmddb_lookup (name);
  ixe = sugg_index_find (ix, name);

  if (dbe == ixe)
    return SUGG_INCR_OK;	/* including both absent */

  /* They disagree.  The database wins, and the index is corrected
     rather than trusted: an index entry the database does not have
     would offer the user a command that is not there. */
  stats.inconsistencies++;
  if (dbe == 0)
    sugg_index_remove (ix, name);
  else
    sugg_index_add (ix, dbe);

  /* Confirm the repair took; if it did not, discard the index rather
     than leave it disagreeing.  A rebuilt index costs microseconds. */
  if (sugg_index_find (ix, name) != dbe)
    {
      sugg_index_build (ix, sugg_cmddb_store ());
      stats.index_rebuilds++;
      if (sugg_index_find (ix, name) != dbe)
	{
	  stats.failures++;
	  return SUGG_INCR_ERR;
	}
    }
  return SUGG_INCR_REPAIRED;
}

int
sugg_incr_verify_all (void)
{
  sugg_index_t *ix;
  namelist_t have;
  int i, ok = 1;

  if (incr_up == 0)
    return SUGG_INCR_DISABLED;
  if (sugg_cmddb_ready () == 0)
    return SUGG_INCR_ERR;

  stats.verifies++;
  ix = sugg_index_get (SUGG_KIND_COMMAND, (const char *) 0, 0);
  if (ix == 0)
    return SUGG_INCR_OK;

  if (sugg_index_count (ix) != sugg_cmddb_count ())
    ok = 0;

  if (ok)
    {
      have.v = 0;
      have.n = have.cap = 0;
      sugg_cmddb_walk (collect_name, &have);
      for (i = 0; i < have.n; i++)
	if (sugg_index_find (ix, have.v[i]) != sugg_cmddb_lookup (have.v[i]))
	  {
	    ok = 0;
	    break;
	  }
      free_namelist (&have);
    }

  if (ok)
    return SUGG_INCR_OK;

  stats.inconsistencies++;
  sugg_index_build (ix, sugg_cmddb_store ());
  stats.index_rebuilds++;
  return sugg_index_count (ix) == sugg_cmddb_count () ? SUGG_INCR_REPAIRED
						      : SUGG_INCR_ERR;
}

void
sugg_incr_stats (sugg_incr_stats_t *out)
{
  if (out)
    *out = stats;
}

void
sugg_incr_reset_stats (void)
{
  memset (&stats, 0, sizeof (stats));
}
