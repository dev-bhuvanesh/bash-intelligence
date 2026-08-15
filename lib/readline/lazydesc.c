/* lazydesc.c -- Bash IntelliSense: deferred, once-only description
   resolution. */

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
#include "strpool.h"
#include "lazydesc.h"

/* A chained hash of name -> (state, description).

   The description is interned rather than copied: many commands share
   a description, and this table is one of the places that repetition
   shows up most.  The state is stored separately from the string
   because "resolved to nothing" and "not yet resolved" are different
   answers that would otherwise both look like a NULL description - and
   collapsing them is exactly the bug that makes a system re-derive an
   absence forever. */

#define LAZY_MIN_BUCKETS	256
#define LAZY_MAX_BUCKETS	(1 << 18)
#define LAZY_LOAD_NUM		2

typedef struct lazy_node
  {
    struct lazy_node *next;
    unsigned int hash;
    const char *desc;		/* interned, NULL when there is none */
    unsigned char state;
    char name[1];		/* flexible-array idiom, C89 compatible */
  }
lazy_node_t;

static lazy_node_t **buckets = 0;
static int nbuckets = 0;
static int nentries = 0;
static int lazy_up = 0;
static sugg_lazy_resolver_fn resolver = 0;
static void *resolver_arg = 0;
static sugg_lazy_stats_t stats;

static unsigned int
hash_name (const char *s)
{
  unsigned int h = 2166136261u;
  const unsigned char *p;

  for (p = (const unsigned char *) s; *p; p++)
    {
      h ^= (unsigned int) *p;
      h *= 16777619u;
    }
  return h;
}

static void
alloc_buckets (int n)
{
  int i;

  buckets = (lazy_node_t **) xmalloc ((size_t) n * sizeof (lazy_node_t *));
  for (i = 0; i < n; i++)
    buckets[i] = (lazy_node_t *) 0;
  nbuckets = n;
}

static void
grow_buckets (void)
{
  lazy_node_t **old = buckets;
  int oldn = nbuckets, i;

  if (oldn >= LAZY_MAX_BUCKETS)
    return;

  alloc_buckets (oldn * 2);
  for (i = 0; i < oldn; i++)
    {
      lazy_node_t *n = old[i], *nx;

      while (n != 0)
	{
	  unsigned int b = n->hash & (unsigned int) (nbuckets - 1);

	  nx = n->next;
	  n->next = buckets[b];
	  buckets[b] = n;
	  n = nx;
	}
    }
  xfree (old);
}

static lazy_node_t *
find_node (const char *name, unsigned int h)
{
  lazy_node_t *n;

  if (buckets == 0)
    return (lazy_node_t *) 0;
  for (n = buckets[h & (unsigned int) (nbuckets - 1)]; n != 0; n = n->next)
    if (n->hash == h && strcmp (n->name, name) == 0)
      return n;
  return (lazy_node_t *) 0;
}

/* Record NAME as STATE/DESC, replacing whatever was there. */
static int
put_node (const char *name, const char *desc, int state)
{
  lazy_node_t *n;
  unsigned int h, b;
  size_t len;

  if (name == 0 || *name == '\0')
    return -1;
  len = strlen (name);
  if (len > SUGG_LAZY_MAX_NAME)
    return -1;

  if (buckets == 0)
    alloc_buckets (LAZY_MIN_BUCKETS);

  h = hash_name (name);
  n = find_node (name, h);
  if (n != 0)
    {
      /* Take the new reference before dropping the old one.  Releasing
	 first looks harmless until DESC is the string already stored -
	 refreshing an entry from its own current value, say - where the
	 release drops the last reference and frees the very bytes the
	 intern is about to read.  Same hazard, same fix, as updating an
	 entry from its own fields in the model. */
      const char *nd = sugg_intern (desc);

      sugg_intern_release (n->desc);
      n->desc = nd;
      n->state = (unsigned char) state;
      return 0;
    }

  b = h & (unsigned int) (nbuckets - 1);
  n = (lazy_node_t *) xmalloc (sizeof (lazy_node_t) + len);
  memcpy (n->name, name, len + 1);
  n->hash = h;
  n->desc = sugg_intern (desc);
  n->state = (unsigned char) state;
  n->next = buckets[b];
  buckets[b] = n;
  nentries++;

  if (nentries > nbuckets * LAZY_LOAD_NUM)
    grow_buckets ();
  return 0;
}

int
sugg_lazy_init (void)
{
  if (lazy_up)
    return 0;
  buckets = (lazy_node_t **) 0;
  nbuckets = nentries = 0;
  resolver = 0;
  resolver_arg = 0;
  memset (&stats, 0, sizeof (stats));
  lazy_up = 1;
  return 0;
}

void
sugg_lazy_clear (void)
{
  int i;

  if (lazy_up == 0 || buckets == 0)
    return;
  for (i = 0; i < nbuckets; i++)
    {
      lazy_node_t *n = buckets[i], *nx;

      while (n != 0)
	{
	  nx = n->next;
	  sugg_intern_release (n->desc);
	  xfree (n);
	  n = nx;
	}
      buckets[i] = (lazy_node_t *) 0;
    }
  nentries = 0;
  xfree (buckets);
  buckets = (lazy_node_t **) 0;
  nbuckets = 0;
}

void
sugg_lazy_shutdown (void)
{
  if (lazy_up == 0)
    return;
  sugg_lazy_clear ();
  resolver = 0;
  resolver_arg = 0;
  lazy_up = 0;
}

int
sugg_lazy_ready (void)
{
  return lazy_up;
}

void
sugg_lazy_set_resolver (sugg_lazy_resolver_fn fn, void *arg)
{
  resolver = fn;
  resolver_arg = arg;
}

const char *
sugg_lazy_peek (const char *name, int *state)
{
  lazy_node_t *n;

  if (state)
    *state = SUGG_LAZY_UNKNOWN;
  if (lazy_up == 0 || name == 0 || *name == '\0')
    return (const char *) 0;

  stats.peeks++;
  n = find_node (name, hash_name (name));
  if (n == 0)
    {
      stats.misses++;
      return (const char *) 0;
    }

  stats.hits++;
  if (state)
    *state = (int) n->state;
  return n->desc;
}

const char *
sugg_lazy_resolve (const char *name)
{
  lazy_node_t *n;
  const char *got;
  unsigned int h;

  if (lazy_up == 0 || name == 0 || *name == '\0')
    return (const char *) 0;

  /* A name this layer cannot remember must not be resolved either.
     Resolving without being able to store the answer is precisely the
     unbounded-repeat behaviour the layer exists to prevent - it would
     run the expensive path again on every request, forever, for exactly
     the inputs already least worth it. */
  if (strlen (name) > SUGG_LAZY_MAX_NAME)
    return (const char *) 0;

  h = hash_name (name);
  n = find_node (name, h);
  if (n != 0)
    {
      /* Already settled, either way.  A remembered absence is as final
	 as a remembered description: this is the branch that stops the
	 expensive path from running twice, and it has to cover the
	 no-description case or nothing is gained for exactly the
	 commands that cost the most to give up on. */
      stats.peeks++;
      stats.hits++;
      return n->desc;
    }

  stats.peeks++;
  stats.misses++;

  if (resolver == 0)
    {
      /* Nothing to resolve with.  Not recorded as an absence: a
	 resolver installed later should still get its chance. */
      return (const char *) 0;
    }

  stats.resolves++;
  got = resolver (name, resolver_arg);
  if (got == 0 || *got == '\0')
    {
      put_node (name, (const char *) 0, SUGG_LAZY_NONE);
      stats.negative++;
      return (const char *) 0;
    }
  if (put_node (name, got, SUGG_LAZY_RESOLVED) != 0)
    return (const char *) 0;
  stats.stores++;

  /* Return the stored copy rather than the resolver's, and find it
     directly rather than through peek, which would count this
     resolution as a second lookup. */
  n = find_node (name, h);
  return n ? n->desc : (const char *) 0;
}

int
sugg_lazy_store (const char *name, const char *desc)
{
  int r;

  if (lazy_up == 0)
    return -1;
  r = put_node (name, desc,
		(desc && *desc) ? SUGG_LAZY_RESOLVED : SUGG_LAZY_NONE);
  if (r == 0)
    {
      stats.stores++;
      if (desc == 0 || *desc == '\0')
	stats.negative++;
    }
  return r;
}

int
sugg_lazy_forget (const char *name)
{
  lazy_node_t *n, *prev;
  unsigned int h, b;

  if (lazy_up == 0 || buckets == 0 || name == 0 || *name == '\0')
    return -1;

  h = hash_name (name);
  b = h & (unsigned int) (nbuckets - 1);
  prev = (lazy_node_t *) 0;
  for (n = buckets[b]; n != 0; prev = n, n = n->next)
    if (n->hash == h && strcmp (n->name, name) == 0)
      {
	if (prev)
	  prev->next = n->next;
	else
	  buckets[b] = n->next;
	sugg_intern_release (n->desc);
	xfree (n);
	nentries--;
	stats.forgotten++;
	if (nentries == 0)
	  {
	    xfree (buckets);
	    buckets = (lazy_node_t **) 0;
	    nbuckets = 0;
	  }
	return 0;
      }
  return -1;
}

int
sugg_lazy_count (void)
{
  return lazy_up ? nentries : 0;
}

void
sugg_lazy_stats (sugg_lazy_stats_t *out)
{
  if (out)
    *out = stats;
}

void
sugg_lazy_reset_stats (void)
{
  memset (&stats, 0, sizeof (stats));
}
