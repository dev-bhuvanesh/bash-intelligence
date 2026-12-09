/* suggcache.c -- Bash IntelliSense: in-memory suggestion result cache. */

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
#include "suggcache.h"

/* The structure is the textbook one for this job: a chained hash table
   for "is this request already answered", threaded through an intrusive
   doubly-linked list in recency order for "what should go when room is
   needed".  Every node sits in both at once, so a hit is a hash probe
   plus two pointer swaps and an eviction is a read of the list tail.

   The reason it is worth being this deliberate: the requirement that no
   operation scan the cache is not a performance nicety here, it is what
   makes the cache safe to call from the keystroke path at all.  A scan
   proportional to cache size would put a cost on every character typed
   that grows as the session goes on, which is the opposite of what a
   cache is for. */

#define CACHE_MIN_BUCKETS	64
#define CACHE_MAX_BUCKETS	(1 << 16)
#define CACHE_LOAD_NUM		2	/* grow when entries > 2x buckets */

typedef struct cache_node
  {
    struct cache_node *hnext;	/* hash chain                        */
    struct cache_node *older;	/* towards the least recently used   */
    struct cache_node *newer;	/* towards the most recently used    */
    unsigned int hash;
    int kind;
    char *scope;		/* owned, NULL when the request has none */
    char *query;		/* owned                             */
    sugg_entry_t *items;	/* owned, COUNT of them              */
    int count;
    sugg_cache_meta_t meta;
  }
cache_node_t;

static cache_node_t **buckets = 0;
static int nbuckets = 0;
static int nentries = 0;
static size_t nbytes = 0;

/* Most and least recently used.  New and just-hit nodes go to NEWEST;
   eviction always takes OLDEST. */
static cache_node_t *newest = 0;
static cache_node_t *oldest = 0;

static int cfg_max_entries = 0;
static size_t cfg_max_bytes = 0;
static int cache_up = 0;

/* Monotonic tick.  See the header: recency needs an order, not a time,
   and this costs an increment instead of a syscall. */
static unsigned long tick = 0;

static sugg_cache_stats_t stats;

/* The result handed back by a lookup.  One static object rather than an
   allocation per hit: a hit is the hot path and must not allocate, and
   the pointer is documented as valid only until the next call that
   changes the cache. */
static sugg_cache_result_t hit_result;

/* Lifetime observers.  See suggcache.h: an eviction is provoked by an
   unrelated store, so a holder of a borrowed result has no call site of
   its own at which to notice that its pointer just died.  The single
   slot is kept for its existing callers; the list beside it is where a
   holder registers when nothing may displace it (see suggdb.c, which
   has the same arrangement for the same reason). */
static sugg_cache_evict_fn evict_hook = 0;
static sugg_cache_evict_fn evict_observers[SUGG_CACHE_MAX_OBSERVERS];
static int nevict_observers = 0;

sugg_cache_evict_fn
sugg_cache_set_evict_hook (sugg_cache_evict_fn fn)
{
  sugg_cache_evict_fn prev = evict_hook;

  evict_hook = fn;
  return prev;
}

int
sugg_cache_add_evict_observer (sugg_cache_evict_fn fn)
{
  int i;

  if (fn == 0 || nevict_observers >= SUGG_CACHE_MAX_OBSERVERS)
    return -1;
  for (i = 0; i < nevict_observers; i++)
    if (evict_observers[i] == fn)
      return -1;
  evict_observers[nevict_observers++] = fn;
  return 0;
}

int
sugg_cache_remove_evict_observer (sugg_cache_evict_fn fn)
{
  int i;

  for (i = 0; i < nevict_observers; i++)
    if (evict_observers[i] == fn)
      {
	for (; i + 1 < nevict_observers; i++)
	  evict_observers[i] = evict_observers[i + 1];
	evict_observers[--nevict_observers] = 0;
	return 0;
      }
  return -1;
}

/* The list in the order added, then the slot; from a copy, so an
   observer that changes the list changes the next eviction only. */
static void
announce_evict (const cache_node_t *n)
{
  sugg_cache_evict_fn to_call[SUGG_CACHE_MAX_OBSERVERS + 1];
  int i, k;

  if (n == 0)
    return;
  for (k = 0; k < nevict_observers; k++)
    to_call[k] = evict_observers[k];
  if (evict_hook)
    to_call[k++] = evict_hook;
  for (i = 0; i < k; i++)
    (*to_call[i]) (n->kind, n->scope, n->query, n->items, n->count);
}

/* ---- small helpers ------------------------------------------------ */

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

/* Approximate footprint of one entry: its own node, its key, and every
   string the copied items own.  Approximate is the right target - this
   drives a budget, not an accounting ledger - but it has to count the
   item strings, because those are almost all of it and a budget that
   ignored them would not bound anything. */
static size_t
node_bytes (const char *scope, const char *query,
	    const sugg_entry_t *items, int count)
{
  size_t n;
  int i;

  n = sizeof (cache_node_t);
  if (scope)
    n += strlen (scope) + 1;
  if (query)
    n += strlen (query) + 1;
  n += (size_t) count * sizeof (sugg_entry_t);
  for (i = 0; i < count; i++)
    {
      if (items[i].name)
	n += strlen (items[i].name) + 1;
      if (items[i].desc)
	n += strlen (items[i].desc) + 1;
      if (items[i].parent)
	n += strlen (items[i].parent) + 1;
    }
  return n;
}

/* ---- LRU list ----------------------------------------------------- */

static void
lru_unlink (cache_node_t *n)
{
  if (n->newer)
    n->newer->older = n->older;
  else
    newest = n->older;
  if (n->older)
    n->older->newer = n->newer;
  else
    oldest = n->newer;
  n->newer = n->older = (cache_node_t *) 0;
}

static void
lru_push_newest (cache_node_t *n)
{
  n->newer = (cache_node_t *) 0;
  n->older = newest;
  if (newest)
    newest->newer = n;
  newest = n;
  if (oldest == 0)
    oldest = n;
}

/* Move an existing node to the front.  Skipped when it is already
   there, which is the common case while the user types into the same
   prefix and would otherwise be four redundant pointer writes. */
static void
lru_touch (cache_node_t *n)
{
  if (newest == n)
    return;
  lru_unlink (n);
  lru_push_newest (n);
}

/* ---- hash table --------------------------------------------------- */

static void
alloc_buckets (int n)
{
  int i;

  buckets = (cache_node_t **) xmalloc ((size_t) n * sizeof (cache_node_t *));
  for (i = 0; i < n; i++)
    buckets[i] = (cache_node_t *) 0;
  nbuckets = n;
}

static void
grow_buckets (void)
{
  cache_node_t **old = buckets;
  int oldn = nbuckets, i;

  if (oldn >= CACHE_MAX_BUCKETS)
    return;

  alloc_buckets (oldn * 2);
  for (i = 0; i < oldn; i++)
    {
      cache_node_t *n = old[i], *nx;

      while (n != 0)
	{
	  unsigned int b = n->hash & (unsigned int) (nbuckets - 1);

	  nx = n->hnext;
	  n->hnext = buckets[b];
	  buckets[b] = n;
	  n = nx;
	}
    }
  xfree (old);
}

/* The cache key is the data model's identity triple with the typed text
   in the name position, so the hash rule lives in one place and cannot
   drift away from the one the databases use. */
static cache_node_t *
find_node (int kind, const char *scope, const char *query, unsigned int h)
{
  cache_node_t *n;

  for (n = buckets[h & (unsigned int) (nbuckets - 1)]; n != 0; n = n->hnext)
    {
      if (n->hash != h || n->kind != kind)
	continue;
      if (strcmp (n->query, query) != 0)
	continue;
      if (n->scope == 0 || *n->scope == '\0')
	{
	  if (scope == 0 || *scope == '\0')
	    return n;
	  continue;
	}
      if (scope != 0 && strcmp (n->scope, scope) == 0)
	return n;
    }
  return (cache_node_t *) 0;
}

static void
hash_unlink (cache_node_t *n)
{
  unsigned int b = n->hash & (unsigned int) (nbuckets - 1);
  cache_node_t *c, *prev = 0;

  for (c = buckets[b]; c != 0; prev = c, c = c->hnext)
    if (c == n)
      {
	if (prev)
	  prev->hnext = c->hnext;
	else
	  buckets[b] = c->hnext;
	return;
      }
}

/* ---- node lifetime ------------------------------------------------ */

static void
free_items (sugg_entry_t *items, int count)
{
  int i;

  if (items == 0)
    return;
  for (i = 0; i < count; i++)
    sugg_entry_clear (&items[i]);
  xfree (items);
}

/* Take a private copy of the caller's list.  Entries that fail to copy
   are skipped rather than failing the whole store: a result that is
   short by one bad item is still a useful cache entry, and the count
   written back reflects what was actually kept.

   An empty result allocates nothing.  "This prefix matches nothing" is
   worth caching - it is exactly the answer that is expensive to
   recompute - but it needs no array to say so. */
static sugg_entry_t *
copy_items (const sugg_entry_t *items, int count, int *kept)
{
  sugg_entry_t *v;
  int i, k = 0;

  *kept = 0;
  if (count <= 0)
    return (sugg_entry_t *) 0;

  v = (sugg_entry_t *) xmalloc ((size_t) count * sizeof (sugg_entry_t));
  for (i = 0; i < count; i++)
    {
      sugg_entry_init (&v[k]);
      if (sugg_entry_copy (&v[k], &items[i]) == 0)
	k++;
    }
  *kept = k;
  return v;
}

/* Single funnel for releasing a node.  node_remove, sugg_cache_clear and
   sugg_cache_shutdown all end here, so announcing in this one place
   covers eviction, explicit removal, invalidation reclaim, clear and
   shutdown alike - there is no teardown path that bypasses it. */
static void
node_free (cache_node_t *n)
{
  announce_evict (n);
  free_items (n->items, n->count);
  xfree (n->scope);
  xfree (n->query);
  xfree (n);
}

/* Detach a node from both structures and account for it. */
static void
node_remove (cache_node_t *n)
{
  hash_unlink (n);
  lru_unlink (n);
  nentries--;
  nbytes -= n->meta.size_bytes;
  node_free (n);
}

/* ---- size management and eviction --------------------------------- */

/* Bring the cache back inside both budgets by dropping from the cold
   end.  Bounded by construction: each pass frees one entry and both
   counters strictly decrease, and the list-empty guard stops it even if
   a budget were set below the size of a single entry. */
static void
evict_to_fit (void)
{
  while (oldest != 0
	 && (nentries > cfg_max_entries || nbytes > cfg_max_bytes))
    {
      node_remove (oldest);
      stats.evictions++;
    }
}

/* ---- public interface --------------------------------------------- */

int
sugg_cache_init (const sugg_cache_config_t *cfg)
{
  int want_entries;
  size_t want_bytes;

  want_entries = (cfg && cfg->max_entries > 0)
		 ? cfg->max_entries : SUGG_CACHE_DEFAULT_ENTRIES;
  want_bytes = (cfg && cfg->max_bytes > 0)
	       ? cfg->max_bytes : (size_t) SUGG_CACHE_DEFAULT_BYTES;

  if (cache_up)
    {
      /* Re-initializing is a reconfiguration, not a reset: whatever
	 still fits the new limits is worth keeping. */
      cfg_max_entries = want_entries;
      cfg_max_bytes = want_bytes;
      evict_to_fit ();
      return 0;
    }

  cfg_max_entries = want_entries;
  cfg_max_bytes = want_bytes;
  nentries = 0;
  nbytes = 0;
  newest = oldest = (cache_node_t *) 0;
  tick = 0;
  memset (&stats, 0, sizeof (stats));
  alloc_buckets (CACHE_MIN_BUCKETS);
  cache_up = 1;
  return 0;
}

void
sugg_cache_clear (void)
{
  int i;

  if (cache_up == 0)
    return;
  for (i = 0; i < nbuckets; i++)
    {
      cache_node_t *n = buckets[i], *nx;

      while (n != 0)
	{
	  nx = n->hnext;
	  node_free (n);
	  n = nx;
	}
      buckets[i] = (cache_node_t *) 0;
    }
  nentries = 0;
  nbytes = 0;
  newest = oldest = (cache_node_t *) 0;
}

void
sugg_cache_shutdown (void)
{
  if (cache_up == 0)
    return;
  sugg_cache_clear ();
  xfree (buckets);
  buckets = (cache_node_t **) 0;
  nbuckets = 0;
  cache_up = 0;
}

int
sugg_cache_ready (void)
{
  return cache_up;
}

const sugg_cache_result_t *
sugg_cache_lookup (int kind, const char *scope, const char *query)
{
  cache_node_t *n;

  /* Every reason to give up answers "miss", because that is the one
     answer the caller already knows how to handle. */
  if (cache_up == 0 || query == 0)
    return (const sugg_cache_result_t *) 0;

  n = find_node (kind, scope, query,
		 sugg_entry_hash (kind, scope, query));
  if (n == 0)
    {
      stats.misses++;
      return (const sugg_cache_result_t *) 0;
    }

  /* An entry marked stale is reclaimed on the way past rather than left
     to occupy budget until something evicts it.  This is the only place
     that has the node in hand at no extra cost, so cleaning up here
     keeps the promise that nothing ever scans for dead entries. */
  if (n->meta.valid == 0)
    {
      node_remove (n);
      stats.misses++;
      return (const sugg_cache_result_t *) 0;
    }

  tick++;
  n->meta.accessed = tick;
  n->meta.hits++;
  lru_touch (n);
  stats.hits++;

  hit_result.items = n->items;
  hit_result.count = n->count;
  return &hit_result;
}

int
sugg_cache_store (int kind, const char *scope, const char *query,
		  const sugg_entry_t *items, int count, int origin)
{
  cache_node_t *n;
  sugg_entry_t *copy;
  unsigned int h;
  size_t size;
  int kept;

  if (cache_up == 0)
    return SUGG_CACHE_DISABLED;
  if (query == 0 || count < 0 || (count > 0 && items == 0))
    return SUGG_CACHE_ERR;
  if (kind <= SUGG_KIND_UNKNOWN || kind >= SUGG_KIND_MAX)
    return SUGG_CACHE_ERR;
  if (strlen (query) > SUGG_CACHE_MAX_QUERY)
    return SUGG_CACHE_ERR;

  /* A single result larger than the whole budget is refused outright.
     Accepting it would evict everything else and still leave the cache
     over its limit, so the one entry would cost the cache its entire
     contents and then be evicted itself on the next store. */
  size = node_bytes (scope, query, items, count);
  if (size > cfg_max_bytes)
    {
      stats.rejected++;
      return SUGG_CACHE_TOO_LARGE;
    }

  /* Copy before touching the cache, so a list that turns out to be
     unusable costs nothing and leaves what is already cached alone.
     If every item failed to copy, the caller handed over a list of
     invalid entries; caching the empty result would then answer a
     later lookup with "nothing matches", which is a different and
     wrong answer rather than a smaller one. */
  copy = copy_items (items, count, &kept);
  if (count > 0 && kept == 0)
    {
      free_items (copy, kept);
      return SUGG_CACHE_ERR;
    }

  tick++;
  h = sugg_entry_hash (kind, scope, query);
  n = find_node (kind, scope, query, h);

  if (n != 0)
    {
      /* Replace in place: the key is unchanged, so the node keeps its
	 bucket and its creation tick and only the payload moves.

	 The node survives but its items do not, so a borrower has to
	 hear about this exactly as it would an eviction.  node_free is
	 not on this path - the node is not being freed - which is why
	 the announcement is repeated here rather than left to it. */
      announce_evict (n);
      free_items (n->items, n->count);
      n->items = copy;
      n->count = kept;
      nbytes -= n->meta.size_bytes;
      n->meta.size_bytes = size;
      n->meta.count = kept;
      n->meta.origin = (unsigned short) origin;
      n->meta.updated = tick;
      n->meta.valid = 1;
      nbytes += size;
      lru_touch (n);
      stats.stores++;
      stats.replacements++;
      evict_to_fit ();
      return SUGG_CACHE_OK;
    }

  n = (cache_node_t *) xmalloc (sizeof (cache_node_t));
  n->hnext = n->older = n->newer = (cache_node_t *) 0;
  n->hash = h;
  n->kind = kind;
  n->scope = dup_str (scope);
  n->query = dup_str (query);
  n->items = copy;
  n->count = kept;

  n->meta.kind = (unsigned short) kind;
  n->meta.origin = (unsigned short) origin;
  n->meta.valid = 1;
  n->meta.count = kept;
  n->meta.size_bytes = size;
  n->meta.created = tick;
  n->meta.updated = tick;
  n->meta.accessed = tick;
  n->meta.hits = 0;

  n->hnext = buckets[h & (unsigned int) (nbuckets - 1)];
  buckets[h & (unsigned int) (nbuckets - 1)] = n;
  lru_push_newest (n);
  nentries++;
  nbytes += size;
  stats.stores++;

  if (nentries > nbuckets * CACHE_LOAD_NUM)
    grow_buckets ();

  /* After the insert, not before: evicting first could drop the entry
     that is about to be replaced, and the new one has to be accounted
     for before the budget can be judged. */
  evict_to_fit ();
  return SUGG_CACHE_OK;
}

const sugg_cache_meta_t *
sugg_cache_meta (int kind, const char *scope, const char *query)
{
  cache_node_t *n;

  if (cache_up == 0 || query == 0)
    return (const sugg_cache_meta_t *) 0;
  n = find_node (kind, scope, query, sugg_entry_hash (kind, scope, query));
  return n ? &n->meta : (const sugg_cache_meta_t *) 0;
}

int
sugg_cache_drop (int kind, const char *scope, const char *query)
{
  cache_node_t *n;

  if (cache_up == 0)
    return SUGG_CACHE_DISABLED;
  if (query == 0)
    return SUGG_CACHE_ERR;
  n = find_node (kind, scope, query, sugg_entry_hash (kind, scope, query));
  if (n == 0)
    return SUGG_CACHE_ERR;
  node_remove (n);
  return SUGG_CACHE_OK;
}

int
sugg_cache_drop_scope (int kind, const char *scope)
{
  int i, dropped = 0;

  if (cache_up == 0)
    return 0;

  for (i = 0; i < nbuckets; i++)
    {
      cache_node_t *n = buckets[i], *nx;

      /* Step to the next link before removing, since node_remove
	 unlinks and frees the one in hand. */
      while (n != 0)
	{
	  nx = n->hnext;
	  if (n->kind == kind
	      && ((scope == 0 || *scope == '\0')
		  ? (n->scope == 0 || *n->scope == '\0')
		  : (n->scope != 0 && strcmp (n->scope, scope) == 0)))
	    {
	      node_remove (n);
	      dropped++;
	    }
	  n = nx;
	}
    }
  return dropped;
}

int
sugg_cache_mark_invalid (int kind, const char *scope, const char *query)
{
  cache_node_t *n;

  if (cache_up == 0)
    return SUGG_CACHE_DISABLED;
  if (query == 0)
    return SUGG_CACHE_ERR;
  n = find_node (kind, scope, query, sugg_entry_hash (kind, scope, query));
  if (n == 0)
    return SUGG_CACHE_ERR;
  n->meta.valid = 0;
  return SUGG_CACHE_OK;
}

void
sugg_cache_stats (sugg_cache_stats_t *out)
{
  if (out == 0)
    return;
  if (cache_up == 0)
    {
      memset (out, 0, sizeof (*out));
      return;
    }
  *out = stats;
  out->entries = nentries;
  out->bytes = nbytes;
  out->max_entries = cfg_max_entries;
  out->max_bytes = cfg_max_bytes;
}

void
sugg_cache_reset_stats (void)
{
  memset (&stats, 0, sizeof (stats));
}
