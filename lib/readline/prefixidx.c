/* prefixidx.c -- Bash IntelliSense: prefix indexes over suggestion data. */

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
#include <stdio.h>
#include <string.h>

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

struct sugg_index
  {
    const sugg_entry_t **v;	/* borrowed pointers, sorted by name */
    int n;
    int cap;
    int kind;
    char *scope;		/* owned */
    long stamp;			/* 0 = unstamped */
  };

/* The registry.  A plain array searched linearly, because the set of
   live indexes is small by construction - one for commands, one per
   command whose options have been asked for, one per directory being
   browsed - and a hash table over a few dozen entries would be more
   machinery than the lookup it replaces.  The same reasoning the brief
   applies to small datasets applies here. */
static sugg_index_t *reg[SUGG_INDEX_MAX_REGISTERED];
static int reg_n = 0;
static int reg_up = 0;

static sugg_index_stats_t stats;

/* ---- ordering ------------------------------------------------------

   Plain byte order on the name.  Not locale-aware on purpose: the index
   only has to be *an* order that groups shared prefixes together, and a
   collation that varies with $LC_COLLATE would make the same index mean
   different things in different shells - and would make a prefix
   comparison and the sort disagree, which silently breaks the range. */

static int
cmp_entry (const void *a, const void *b)
{
  const sugg_entry_t *ea = *(const sugg_entry_t * const *) a;
  const sugg_entry_t *eb = *(const sugg_entry_t * const *) b;

  return strcmp (ea->name, eb->name);
}

/* First position whose name is not less than PREFIX for its first LEN
   bytes; that is, where an entry starting with PREFIX would begin. */
static int
lower_bound (const sugg_index_t *ix, const char *prefix, size_t len)
{
  int lo = 0, hi = ix->n;

  while (lo < hi)
    {
      int mid = lo + (hi - lo) / 2;

      if (strncmp (ix->v[mid]->name, prefix, len) < 0)
	lo = mid + 1;
      else
	hi = mid;
    }
  return lo;
}

/* First position past the entries starting with PREFIX. */
static int
upper_bound (const sugg_index_t *ix, const char *prefix, size_t len)
{
  int lo = 0, hi = ix->n;

  while (lo < hi)
    {
      int mid = lo + (hi - lo) / 2;

      if (strncmp (ix->v[mid]->name, prefix, len) <= 0)
	lo = mid + 1;
      else
	hi = mid;
    }
  return lo;
}

/* Exact position of NAME, or -1.  Also where an insertion would go:
   *POS receives the lower bound either way. */
static int
find_pos (const sugg_index_t *ix, const char *name, int *pos)
{
  int lo = 0, hi = ix->n, mid, c;

  while (lo < hi)
    {
      mid = lo + (hi - lo) / 2;
      c = strcmp (ix->v[mid]->name, name);
      if (c < 0)
	lo = mid + 1;
      else if (c > 0)
	hi = mid;
      else
	{
	  if (pos)
	    *pos = mid;
	  return mid;
	}
    }
  if (pos)
    *pos = lo;
  return -1;
}

static void
grow (sugg_index_t *ix, int need)
{
  if (need <= ix->cap)
    return;
  ix->cap = ix->cap ? ix->cap * 2 : 32;
  while (ix->cap < need)
    ix->cap *= 2;
  ix->v = (const sugg_entry_t **)
	  xrealloc (ix->v, (size_t) ix->cap * sizeof (const sugg_entry_t *));
}

/* ---- one index ----------------------------------------------------- */

sugg_index_t *
sugg_index_create (int kind, const char *scope)
{
  sugg_index_t *ix;

  if (scope && strlen (scope) > SUGG_INDEX_MAX_SCOPE)
    return (sugg_index_t *) 0;

  ix = (sugg_index_t *) xmalloc (sizeof (sugg_index_t));
  ix->v = (const sugg_entry_t **) 0;
  ix->n = ix->cap = 0;
  ix->kind = kind;
  ix->stamp = 0;
  if (scope && *scope)
    {
      size_t l = strlen (scope) + 1;

      ix->scope = (char *) xmalloc (l);
      memcpy (ix->scope, scope, l);
    }
  else
    ix->scope = (char *) 0;
  return ix;
}

void
sugg_index_destroy (sugg_index_t *ix)
{
  if (ix == 0)
    return;
  xfree (ix->v);
  xfree (ix->scope);
  xfree (ix);
}

int
sugg_index_clear (sugg_index_t *ix)
{
  if (ix == 0)
    return SUGG_INDEX_ERR;
  ix->n = 0;
  return SUGG_INDEX_OK;
}

int
sugg_index_count (const sugg_index_t *ix)
{
  return ix ? ix->n : 0;
}

int
sugg_index_add (sugg_index_t *ix, const sugg_entry_t *e)
{
  int at, pos;

  if (ix == 0 || sugg_entry_valid (e) == 0)
    return SUGG_INDEX_ERR;

  at = find_pos (ix, e->name, &pos);
  if (at >= 0)
    {
      /* Already indexed under this name: point at the new entry.  The
	 position cannot change, because the order is on the name and
	 the name is what matched. */
      ix->v[at] = e;
      stats.updates++;
      return SUGG_INDEX_OK;
    }

  grow (ix, ix->n + 1);
  if (pos < ix->n)
    memmove (&ix->v[pos + 1], &ix->v[pos],
	     (size_t) (ix->n - pos) * sizeof (const sugg_entry_t *));
  ix->v[pos] = e;
  ix->n++;
  stats.adds++;
  return SUGG_INDEX_OK;
}

int
sugg_index_remove (sugg_index_t *ix, const char *name)
{
  int at;

  if (ix == 0 || name == 0 || *name == '\0')
    return SUGG_INDEX_ERR;
  at = find_pos (ix, name, (int *) 0);
  if (at < 0)
    return SUGG_INDEX_ABSENT;
  if (at + 1 < ix->n)
    memmove (&ix->v[at], &ix->v[at + 1],
	     (size_t) (ix->n - at - 1) * sizeof (const sugg_entry_t *));
  ix->n--;
  stats.removes++;
  return SUGG_INDEX_OK;
}

int
sugg_index_update (sugg_index_t *ix, const sugg_entry_t *e)
{
  int at;

  if (ix == 0 || sugg_entry_valid (e) == 0)
    return SUGG_INDEX_ERR;
  at = find_pos (ix, e->name, (int *) 0);
  if (at < 0)
    return SUGG_INDEX_ABSENT;
  ix->v[at] = e;
  stats.updates++;
  return SUGG_INDEX_OK;
}

/* Bulk build.  Collecting then sorting once is O(n log n); adding one
   at a time would be O(n^2) in the tail moves, which is the difference
   between building a 5000-command index in a millisecond and in tens of
   them. */
static int
build_cb (const sugg_entry_t *e, void *arg)
{
  sugg_index_t *ix = (sugg_index_t *) arg;

  grow (ix, ix->n + 1);
  ix->v[ix->n++] = e;
  return 0;
}

int
sugg_index_build (sugg_index_t *ix, sugg_store_t *st)
{
  if (ix == 0 || st == 0)
    return SUGG_INDEX_ERR;

  ix->n = 0;
  sugg_store_walk_scope (st, ix->kind, ix->scope, build_cb, ix);
  if (ix->n > 1)
    qsort (ix->v, (size_t) ix->n, sizeof (const sugg_entry_t *), cmp_entry);
  stats.rebuilds++;
  return ix->n;
}

int
sugg_index_lookup (sugg_index_t *ix, const char *prefix,
		   sugg_index_range_t *out)
{
  size_t len;
  int lo, hi, i;

  if (out == 0)
    return SUGG_INDEX_ERR;
  out->items = (const sugg_entry_t * const *) 0;
  out->count = 0;

  if (ix == 0)
    return SUGG_INDEX_ERR;

  stats.lookups++;
  len = prefix ? strlen (prefix) : 0;

  if (len == 0)
    {
      /* The whole array, handed over as it stands.  Counted as neither
	 a scan nor a bisect because it is neither - keeping those two
	 counters meaning exactly what the benchmark reads them as. */
      out->items = ix->v;
      out->count = ix->n;
      return SUGG_INDEX_OK;
    }

  if (ix->n == 0)
    return SUGG_INDEX_OK;	/* an empty range is a valid answer */

  /* Small index: walk it.  Sorted order still holds, so the matches are
     contiguous - find the first and count on from there, and stop at
     the first non-match rather than examining the tail. */
  if (ix->n <= SUGG_INDEX_SCAN_MAX)
    {
      stats.scans++;
      for (i = 0; i < ix->n; i++)
	if (strncmp (ix->v[i]->name, prefix, len) == 0)
	  break;
      if (i == ix->n)
	return SUGG_INDEX_OK;
      lo = i;
      for (hi = lo; hi < ix->n; hi++)
	if (strncmp (ix->v[hi]->name, prefix, len) != 0)
	  break;
      out->items = &ix->v[lo];
      out->count = hi - lo;
      return SUGG_INDEX_OK;
    }

  stats.bisects++;
  lo = lower_bound (ix, prefix, len);
  hi = upper_bound (ix, prefix, len);
  if (hi > lo)
    {
      out->items = &ix->v[lo];
      out->count = hi - lo;
    }
  return SUGG_INDEX_OK;
}

const sugg_entry_t *
sugg_index_find (sugg_index_t *ix, const char *name)
{
  int at;

  if (ix == 0 || name == 0 || *name == '\0')
    return (const sugg_entry_t *) 0;
  at = find_pos (ix, name, (int *) 0);
  return at < 0 ? (const sugg_entry_t *) 0 : ix->v[at];
}

void
sugg_index_set_stamp (sugg_index_t *ix, long stamp)
{
  if (ix)
    ix->stamp = stamp;
}

long
sugg_index_stamp (const sugg_index_t *ix)
{
  return ix ? ix->stamp : 0;
}

int
sugg_index_lookup_stamped (sugg_index_t *ix, const char *prefix, long stamp,
			   sugg_index_range_t *out)
{
  if (out)
    {
      out->items = (const sugg_entry_t * const *) 0;
      out->count = 0;
    }
  if (ix == 0 || out == 0)
    return SUGG_INDEX_ERR;
  if (ix->stamp != stamp)
    {
      stats.stale_hits++;
      return SUGG_INDEX_STALE;
    }
  return sugg_index_lookup (ix, prefix, out);
}

/* ---- registry ------------------------------------------------------ */

static int
scope_same (const char *a, const char *b)
{
  if (a == 0 || *a == '\0')
    return (b == 0 || *b == '\0');
  if (b == 0 || *b == '\0')
    return 0;
  return strcmp (a, b) == 0;
}

/* Empty every index of KIND, whatever its scope.  Used when a whole
   database goes: one announcement, every borrower of it detached. */
static void
clear_kind (int kind)
{
  int i;

  for (i = 0; i < reg_n; i++)
    if (reg[i]->kind == kind)
      reg[i]->n = 0;
}

/* The database's lifetime announcements.  This is what makes the index
   safe without making callers careful: every pointer the index holds is
   dropped while the entry it points at is still alive, because the
   database says so before it frees anything.

   Nothing here allocates on the removal paths, so an announcement
   cannot fail partway and leave the index half-detached. */
static void
on_db_event (int event, int kind, const char *scope, const char *name,
	     const sugg_entry_t *e)
{
  sugg_index_t *ix;

  if (reg_up == 0)
    return;

  switch (event)
    {
    case SUGG_DB_ADDED:
      /* Only indexes that already exist are kept in step - building one
	 is the caller's decision, and creating them here would index
	 kinds nobody has asked about.  This is also what keeps the
	 index correct after a persistent-cache reload, which is a run
	 of ordinary adds. */
      ix = sugg_index_get (kind, scope, 0);
      if (ix)
	sugg_index_add (ix, e);
      break;

    case SUGG_DB_REMOVING:
      ix = sugg_index_get (kind, scope, 0);
      if (ix)
	sugg_index_remove (ix, name);
      break;

    case SUGG_DB_CLEARING:
      if (scope && *scope)
	{
	  ix = sugg_index_get (kind, scope, 0);
	  if (ix)
	    ix->n = 0;
	}
      else
	clear_kind (kind);
      break;

    default:
      break;
    }
}

/* The cache's eviction announcement.  A directory index built over a
   cached listing borrows that listing, and an eviction is provoked by
   an unrelated store - so without this the index would be holding freed
   entries with no call of its own in between to notice. */
static void
on_cache_evict (int kind, const char *scope, const char *query,
		const sugg_entry_t *items, int count)
{
  (void) query;
  (void) items;
  (void) count;

  if (reg_up == 0 || kind != SUGG_KIND_DIRECTORY || scope == 0)
    return;
  sugg_index_drop (SUGG_KIND_DIRECTORY, scope);
}

/* Saved so shutdown restores whatever was installed before, rather than
   assuming the slots were free. */
static sugg_db_event_fn prev_db_hook = 0;
static sugg_cache_evict_fn prev_cache_hook = 0;

int
sugg_index_registry_init (void)
{
  if (reg_up)
    return 0;
  reg_n = 0;
  memset (reg, 0, sizeof (reg));
  memset (&stats, 0, sizeof (stats));
  reg_up = 1;

  /* Claim the observer slots for as long as the registry is up.  The
     ordering guarantee the index depends on is enforced from inside the
     owners, so it holds no matter which order a caller uses. */
  prev_db_hook = sugg_db_set_event_hook (on_db_event);
  prev_cache_hook = sugg_cache_set_evict_hook (on_cache_evict);
  return 0;
}

void
sugg_index_registry_shutdown (void)
{
  int i;

  if (reg_up == 0)
    return;

  /* Stop listening before tearing down, so nothing announces into a
     registry that is halfway gone. */
  sugg_db_set_event_hook (prev_db_hook);
  sugg_cache_set_evict_hook (prev_cache_hook);
  prev_db_hook = 0;
  prev_cache_hook = 0;

  for (i = 0; i < reg_n; i++)
    sugg_index_destroy (reg[i]);
  reg_n = 0;
  memset (reg, 0, sizeof (reg));
  reg_up = 0;
}

int
sugg_index_registry_ready (void)
{
  return reg_up;
}

int
sugg_index_registry_count (void)
{
  return reg_up ? reg_n : 0;
}

sugg_index_t *
sugg_index_get (int kind, const char *scope, int create)
{
  sugg_index_t *ix;
  int i;

  if (reg_up == 0)
    return (sugg_index_t *) 0;

  for (i = 0; i < reg_n; i++)
    if (reg[i]->kind == kind && scope_same (reg[i]->scope, scope))
      return reg[i];

  if (create == 0)
    return (sugg_index_t *) 0;

  /* Full is a miss, not a failure: the caller falls back to the
     database, which is what it would do for any other absent index. */
  if (reg_n >= SUGG_INDEX_MAX_REGISTERED)
    return (sugg_index_t *) 0;

  ix = sugg_index_create (kind, scope);
  if (ix == 0)
    return (sugg_index_t *) 0;
  reg[reg_n++] = ix;
  return ix;
}

int
sugg_index_drop (int kind, const char *scope)
{
  int i;

  if (reg_up == 0)
    return SUGG_INDEX_ERR;
  for (i = 0; i < reg_n; i++)
    if (reg[i]->kind == kind && scope_same (reg[i]->scope, scope))
      {
	sugg_index_destroy (reg[i]);
	reg[i] = reg[reg_n - 1];	/* order here carries no meaning */
	reg[reg_n - 1] = (sugg_index_t *) 0;
	reg_n--;
	return SUGG_INDEX_OK;
      }
  return SUGG_INDEX_ABSENT;
}

/* ---- command index -------------------------------------------------- */

int
sugg_cmdindex_build (void)
{
  sugg_index_t *ix;

  if (sugg_cmddb_ready () == 0)
    return SUGG_INDEX_ERR;
  ix = sugg_index_get (SUGG_KIND_COMMAND, (const char *) 0, 1);
  if (ix == 0)
    return SUGG_INDEX_ERR;
  return sugg_index_build (ix, sugg_cmddb_store ());
}

int
sugg_cmdindex_lookup (const char *prefix, sugg_index_range_t *out)
{
  return sugg_index_lookup (sugg_index_get (SUGG_KIND_COMMAND,
					    (const char *) 0, 0),
			    prefix, out);
}

/* Incremental: index the entry the database now holds under NAME.  The
   pointer comes from the database rather than from the caller, so the
   index can only ever reference something the database owns. */
int
sugg_cmdindex_add (const char *name)
{
  const sugg_entry_t *e;
  sugg_index_t *ix;

  e = sugg_cmddb_lookup (name);
  if (e == 0)
    return SUGG_INDEX_ABSENT;
  ix = sugg_index_get (SUGG_KIND_COMMAND, (const char *) 0, 1);
  if (ix == 0)
    return SUGG_INDEX_ERR;
  return sugg_index_add (ix, e);
}

int
sugg_cmdindex_remove (const char *name)
{
  return sugg_index_remove (sugg_index_get (SUGG_KIND_COMMAND,
					    (const char *) 0, 0), name);
}

int
sugg_cmdindex_count (void)
{
  return sugg_index_count (sugg_index_get (SUGG_KIND_COMMAND,
					   (const char *) 0, 0));
}

/* ---- option index ---------------------------------------------------

   Keyed by the owning command, so there is no filtering step in which
   another command's options could survive: they are not in this index
   at all. */

int
sugg_optindex_build (const char *cmd)
{
  sugg_index_t *ix;

  if (cmd == 0 || *cmd == '\0')
    return SUGG_INDEX_ERR;
  if (sugg_optdb_ready () == 0)
    return SUGG_INDEX_ERR;
  ix = sugg_index_get (SUGG_KIND_OPTION, cmd, 1);
  if (ix == 0)
    return SUGG_INDEX_ERR;
  return sugg_index_build (ix, sugg_optdb_store ());
}

int
sugg_optindex_lookup (const char *cmd, const char *prefix,
		      sugg_index_range_t *out)
{
  if (cmd == 0 || *cmd == '\0')
    {
      if (out)
	{
	  out->items = (const sugg_entry_t * const *) 0;
	  out->count = 0;
	}
      return SUGG_INDEX_ERR;
    }
  return sugg_index_lookup (sugg_index_get (SUGG_KIND_OPTION, cmd, 0),
			    prefix, out);
}

int
sugg_optindex_add (const char *cmd, const char *opt)
{
  const sugg_entry_t *e;
  sugg_index_t *ix;

  if (cmd == 0 || *cmd == '\0')
    return SUGG_INDEX_ERR;
  e = sugg_optdb_lookup (cmd, opt);
  if (e == 0)
    return SUGG_INDEX_ABSENT;
  ix = sugg_index_get (SUGG_KIND_OPTION, cmd, 1);
  if (ix == 0)
    return SUGG_INDEX_ERR;
  return sugg_index_add (ix, e);
}

int
sugg_optindex_remove (const char *cmd, const char *opt)
{
  if (cmd == 0 || *cmd == '\0')
    return SUGG_INDEX_ERR;
  return sugg_index_remove (sugg_index_get (SUGG_KIND_OPTION, cmd, 0), opt);
}

int
sugg_optindex_drop (const char *cmd)
{
  if (cmd == 0 || *cmd == '\0')
    return SUGG_INDEX_ERR;
  return sugg_index_drop (SUGG_KIND_OPTION, cmd);
}

int
sugg_optindex_count (const char *cmd)
{
  if (cmd == 0 || *cmd == '\0')
    return 0;
  return sugg_index_count (sugg_index_get (SUGG_KIND_OPTION, cmd, 0));
}

/* ---- directory index ------------------------------------------------

   Directories change under the shell in a way $PATH does not, so this
   index is stamped with the modification time it was built from and a
   lookup has to present the same one.  A directory that has changed
   therefore costs one refused lookup and one rebuild of that
   directory - not of anything else. */

int
sugg_dirindex_build (const char *dir, long mtime, const sugg_entry_t *items,
		     int count)
{
  sugg_index_t *ix;
  int i;

  if (dir == 0 || *dir == '\0' || count < 0)
    return SUGG_INDEX_ERR;
  if (count > 0 && items == 0)
    return SUGG_INDEX_ERR;

  ix = sugg_index_get (SUGG_KIND_DIRECTORY, dir, 1);
  if (ix == 0)
    return SUGG_INDEX_ERR;

  ix->n = 0;
  grow (ix, count ? count : 1);
  for (i = 0; i < count; i++)
    if (sugg_entry_valid (&items[i]))
      ix->v[ix->n++] = &items[i];
  if (ix->n > 1)
    qsort (ix->v, (size_t) ix->n, sizeof (const sugg_entry_t *), cmp_entry);
  ix->stamp = mtime;
  stats.rebuilds++;
  return ix->n;
}

int
sugg_dirindex_lookup (const char *dir, const char *prefix, long mtime,
		      sugg_index_range_t *out)
{
  if (out)
    {
      out->items = (const sugg_entry_t * const *) 0;
      out->count = 0;
    }
  if (dir == 0 || *dir == '\0' || out == 0)
    return SUGG_INDEX_ERR;
  return sugg_index_lookup_stamped (sugg_index_get (SUGG_KIND_DIRECTORY, dir,
						    0),
				    prefix, mtime, out);
}

int
sugg_dirindex_drop (const char *dir)
{
  if (dir == 0 || *dir == '\0')
    return SUGG_INDEX_ERR;
  return sugg_index_drop (SUGG_KIND_DIRECTORY, dir);
}

void
sugg_index_stats (sugg_index_stats_t *out)
{
  if (out)
    *out = stats;
}

void
sugg_index_reset_stats (void)
{
  memset (&stats, 0, sizeof (stats));
}
