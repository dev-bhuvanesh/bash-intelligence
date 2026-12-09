/* suggcache.h -- Bash IntelliSense: in-memory suggestion result cache. */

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

#ifndef _SUGG_SUGGCACHE_H_
#define _SUGG_SUGGCACHE_H_

/* Note: the guard above is not _SUGG_CACHE_H_, which cache.h already
   owns.  That module caches directory listings and one small result
   LRU keyed by string; this one caches whole suggestion results keyed
   by the request that produced them, and is the general layer the
   engine will sit on. */

#include <sys/types.h>
#include "suggmodel.h"

/* A temporary store between the suggestion engine and the providers and
   databases behind it.  A request is identified by the same triple the
   data model uses for an entry - kind, scope, name - except that here
   the name is the text the user has typed:

     (SUGG_KIND_COMMAND, NULL,  "ma")   -> everything starting "ma"
     (SUGG_KIND_OPTION,  "man", "-")    -> man's options
     (SUGG_KIND_DIRECTORY, "/etc", "")  -> the listing of /etc

   A hit hands back the already-built list and copies nothing.  A miss
   returns NULL, which is the caller's signal to ask the provider as it
   always did and offer the result here afterwards.

   Every entry point is safe to call on an uninitialized, failed or
   full cache: a lookup answers "miss" and a store quietly declines, so
   a cache that is not working degrades into the behaviour of not
   having a cache at all.  Nothing here can make the shell fail.

   This layer is deliberately not clever.  There is no persistence, no
   automatic invalidation, no background refresh and no index; those
   are later phases.  What it does promise is that no operation walks
   the whole cache - lookup, store, eviction and removal are all
   constant-time. */

/* Return codes.  Anything other than SUGG_CACHE_OK means "not cached",
   never "the caller should stop". */
#define SUGG_CACHE_OK		0
#define SUGG_CACHE_ERR		(-1)	/* bad argument                  */
#define SUGG_CACHE_DISABLED	(-2)	/* not initialized               */
#define SUGG_CACHE_TOO_LARGE	(-3)	/* one result exceeds the budget */

/* Defaults, chosen to be small: this runs while the user is typing, and
   a cache that costs more memory than the shell is a bad trade.  Both
   are overridable through sugg_cache_init. */
#define SUGG_CACHE_DEFAULT_ENTRIES	256
#define SUGG_CACHE_DEFAULT_BYTES	(512u * 1024u)

/* Longest query string cached.  A line longer than this is not a
   realistic prefix and caching it would let a pathological edit buffer
   allocate without bound. */
#define SUGG_CACHE_MAX_QUERY		256

typedef struct sugg_cache_config
  {
    int max_entries;		/* 0 selects the default */
    size_t max_bytes;		/* 0 selects the default */
  }
sugg_cache_config_t;

/* What the cache tracks per entry, and nothing beyond it.

   The three timestamps are a monotonic tick, not a clock: ordering is
   all that recency needs, and reading a clock on the keystroke path
   would be a syscall per lookup for information nothing uses.  A later
   phase that wants wall-clock expiry can add it where it is needed. */
typedef struct sugg_cache_meta
  {
    unsigned short kind;	/* suggestion type this result answers   */
    unsigned short origin;	/* where the underlying data came from   */
    unsigned char valid;	/* zero once marked stale                */
    int count;			/* items in the cached result            */
    size_t size_bytes;		/* approximate footprint, key included   */
    unsigned long created;	/* tick when first stored                */
    unsigned long updated;	/* tick when last replaced               */
    unsigned long accessed;	/* tick of the most recent hit           */
    unsigned long hits;		/* times served from cache               */
  }
sugg_cache_meta_t;

/* A cached result.  ITEMS is owned by the cache and stays valid only
   until the next call that modifies the cache - copy an entry with
   sugg_entry_copy to keep it beyond that. */
typedef struct sugg_cache_result
  {
    const sugg_entry_t *items;
    int count;
  }
sugg_cache_result_t;

/* Running totals.  Cheap counters, kept so a later phase can show that
   the cache earns its memory instead of assuming it. */
typedef struct sugg_cache_stats
  {
    unsigned long hits;
    unsigned long misses;
    unsigned long stores;		/* results accepted            */
    unsigned long replacements;		/* stores over an existing key */
    unsigned long evictions;		/* dropped to stay in budget   */
    unsigned long rejected;		/* declined: too large         */
    int entries;
    size_t bytes;
    int max_entries;
    size_t max_bytes;
  }
sugg_cache_stats_t;

/* ---- ownership contract -------------------------------------------

   The cache owns the entries it holds: sugg_cache_store copies them, so
   the caller keeps its own.  What a lookup hands back is therefore
   borrowed from the cache, and stays valid only until the next call
   that changes that entry - a replacement, an eviction, an
   invalidation, a clear or a shutdown.

   Anything that keeps such a pointer past that point needs to be told,
   for the same reason the databases announce their removals: an
   eviction is triggered by an unrelated store, so the holder has no
   call site at which to notice.  The hook below fires immediately
   before the entry's items are freed. */

/* ITEMS/COUNT are the entries about to be released; they are still
   valid for the duration of the call. */
typedef void (*sugg_cache_evict_fn) (int kind, const char *scope,
				     const char *query,
				     const sugg_entry_t *items, int count);

/* Install the observer in the single slot, or NULL to empty it.
   Returns the previous handler. */
extern sugg_cache_evict_fn sugg_cache_set_evict_hook (sugg_cache_evict_fn fn);

/* Observers that nothing else can displace; each hears every eviction,
   in the order added, before the slot does.  The prefix index registers
   here for the listings it borrows.  Returns 0, or -1 when FN is NULL,
   already added, or the list is full. */
#define SUGG_CACHE_MAX_OBSERVERS	8
extern int sugg_cache_add_evict_observer (sugg_cache_evict_fn fn);

/* Returns 0, or -1 when FN was not added. */
extern int sugg_cache_remove_evict_observer (sugg_cache_evict_fn fn);

/* Start the cache.  CFG may be NULL for the defaults, and a zero field
   selects that field's default.  Calling this on a running cache
   re-applies the limits, evicting if they shrank, and keeps whatever
   still fits.  Returns 0, or -1 if the cache could not be started, in
   which case every lookup below simply misses. */
extern int sugg_cache_init (const sugg_cache_config_t *cfg);

/* Stop the cache and free everything it holds.  Safe to call twice. */
extern void sugg_cache_shutdown (void);

/* Non-zero while the cache is running. */
extern int sugg_cache_ready (void);

/* Look up the result for a request.  Returns NULL on a miss - which
   includes an uninitialized cache and an entry that has been marked
   invalid - and the caller then does exactly what it would have done
   without a cache.  A hit refreshes the entry's recency, so this is not
   a read-only operation even though it reads.

   SCOPE is the owning command for options, the directory for a file or
   directory listing, and NULL where the request has no owner.  QUERY is
   the typed text and may be "" for "everything of this kind". */
extern const sugg_cache_result_t *sugg_cache_lookup (int kind,
						     const char *scope,
						     const char *query);

/* Offer a computed result to the cache.  The cache takes its own copy
   of ITEMS, so the caller keeps ownership of what it passed.  Storing
   over an existing key replaces it in place.  ORIGIN records which
   provider produced the data.

   Returns SUGG_CACHE_OK when the result was taken, or one of the codes
   above when it was not.  Every one of them means "carry on"; none is
   an error the caller has to handle. */
extern int sugg_cache_store (int kind, const char *scope, const char *query,
			     const sugg_entry_t *items, int count, int origin);

/* Read an entry's metadata without counting as a hit or changing its
   recency, or NULL when the key is unknown.  For diagnostics and
   tests - the suggestion path has no reason to call it. */
extern const sugg_cache_meta_t *sugg_cache_meta (int kind, const char *scope,
						 const char *query);

/* Drop one entry.  Returns SUGG_CACHE_OK if it was there. */
extern int sugg_cache_drop (int kind, const char *scope, const char *query);

/* Mark one entry stale without freeing it: the next lookup misses and
   reclaims it.  This is the mechanism only - deciding *when* something
   has gone stale is a later phase, and nothing in this one marks an
   entry invalid on its own. */
extern int sugg_cache_mark_invalid (int kind, const char *scope,
				    const char *query);

/* Drop every entry of KIND belonging to SCOPE, whatever the query.
   Returns how many went.

   This is the one operation here that examines every entry, and it is
   deliberate: when a directory's contents change, every cached answer
   about that directory is wrong, and there is no way to enumerate which
   prefixes were asked about without looking.  It is bounded by the
   entry limit and is driven by a detected change, never by a keystroke,
   so it does not put the cost of a scan on the typing path - which is
   what the no-scan rule is protecting.

   Callers that know the exact key should use sugg_cache_drop, and
   callers invalidating a named record should drop that name's prefixes
   one by one; both are constant time per key. */
extern int sugg_cache_drop_scope (int kind, const char *scope);

/* Drop every entry, leaving the cache running. */
extern void sugg_cache_clear (void);

/* Copy the running totals into OUT.  Zeroed if the cache is not up. */
extern void sugg_cache_stats (sugg_cache_stats_t *out);

/* Reset the counters without touching the contents. */
extern void sugg_cache_reset_stats (void);

#endif /* _SUGG_SUGGCACHE_H_ */
