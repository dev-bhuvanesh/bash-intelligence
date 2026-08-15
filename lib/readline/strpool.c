/* strpool.c -- Bash IntelliSense: shared storage for repeated strings. */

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

/* A chained hash table of reference-counted strings.  The string lives
   in the same allocation as its bookkeeping, so an interned string is
   one malloc rather than two, and recovering the header from the string
   is pointer arithmetic rather than a lookup. */

#define POOL_MIN_BUCKETS	256
#define POOL_MAX_BUCKETS	(1 << 20)
#define POOL_LOAD_NUM		2

typedef struct pool_node
  {
    struct pool_node *next;
    unsigned int hash;
    unsigned long refs;
    size_t len;
    char s[1];			/* flexible-array idiom, C89 compatible */
  }
pool_node_t;

static pool_node_t **buckets = 0;
static int nbuckets = 0;
static int nunique = 0;
static unsigned long nrefs = 0;
static size_t nbytes = 0;
static size_t nbytes_naive = 0;
static sugg_intern_stats_t stats;

/* FNV-1a, the same function the rest of the data layer hashes with. */
static unsigned int
hash_str (const char *s, size_t len)
{
  unsigned int h = 2166136261u;
  size_t i;

  for (i = 0; i < len; i++)
    {
      h ^= (unsigned int) (unsigned char) s[i];
      h *= 16777619u;
    }
  return h;
}

static void
alloc_buckets (int n)
{
  int i;

  buckets = (pool_node_t **) xmalloc ((size_t) n * sizeof (pool_node_t *));
  for (i = 0; i < n; i++)
    buckets[i] = (pool_node_t *) 0;
  nbuckets = n;
}

static void
grow_buckets (void)
{
  pool_node_t **old = buckets;
  int oldn = nbuckets, i;

  if (oldn >= POOL_MAX_BUCKETS)
    return;

  alloc_buckets (oldn * 2);
  for (i = 0; i < oldn; i++)
    {
      pool_node_t *n = old[i], *nx;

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

/* Give the bucket table back once nothing is held.  Without this a
   process that had populated and then torn everything down would still
   be holding the table, and every leak check in the test suite would
   have to learn about this module.  Growing it again costs one
   allocation the next time a string is interned. */
static void
release_buckets_if_empty (void)
{
  if (nunique != 0 || buckets == 0)
    return;
  xfree (buckets);
  buckets = (pool_node_t **) 0;
  nbuckets = 0;
}

const char *
sugg_intern (const char *s)
{
  pool_node_t *n;
  unsigned int h, b;
  size_t len;

  if (s == 0 || *s == '\0')
    return (const char *) 0;

  stats.interns++;
  len = strlen (s);
  nbytes_naive += len + 1;

  if (buckets == 0)
    alloc_buckets (POOL_MIN_BUCKETS);

  h = hash_str (s, len);
  b = h & (unsigned int) (nbuckets - 1);
  for (n = buckets[b]; n != 0; n = n->next)
    if (n->hash == h && n->len == len && memcmp (n->s, s, len) == 0)
      {
	n->refs++;
	nrefs++;
	stats.hits++;
	return n->s;
      }

  n = (pool_node_t *) xmalloc (sizeof (pool_node_t) + len);
  memcpy (n->s, s, len + 1);
  n->hash = h;
  n->len = len;
  n->refs = 1;
  n->next = buckets[b];
  buckets[b] = n;
  nunique++;
  nrefs++;
  nbytes += len + 1;

  if (nunique > nbuckets * POOL_LOAD_NUM)
    grow_buckets ();
  return n->s;
}

void
sugg_intern_release (const char *s)
{
  pool_node_t *c, *prev;
  unsigned int h, b;
  size_t len;

  if (s == 0 || buckets == 0)
    return;

  /* Find the node by hashing the string and walking its bucket,
     comparing by pointer identity.

     The obvious route is to recover the header by subtracting its
     offset from S - but that reads memory before the allocation for any
     pointer that did not come from this pool, which is a heap underflow
     rather than a mistake anything can detect.  Hashing the string
     first touches only bytes the caller vouched for, and finding the
     node in its own bucket is what proves the header is safe to read.
     A pointer that is not ours simply is not found, and the call
     becomes a no-op.

     The cost is one hash per release, paid where entries are built and
     destroyed, never on a lookup. */
  len = strlen (s);
  h = hash_str (s, len);
  b = h & (unsigned int) (nbuckets - 1);
  prev = (pool_node_t *) 0;
  for (c = buckets[b]; c != 0; prev = c, c = c->next)
    if (c->s == s)
      break;
  if (c == 0)
    return;

  stats.releases++;
  if (c->refs > 1)
    {
      c->refs--;
      nrefs--;
      return;
    }

  if (prev)
    prev->next = c->next;
  else
    buckets[b] = c->next;
  nbytes -= c->len + 1;
  nunique--;
  nrefs--;
  stats.frees++;
  xfree (c);
  release_buckets_if_empty ();
}

int
sugg_intern_unique (void)
{
  return nunique;
}

unsigned long
sugg_intern_refs (void)
{
  return nrefs;
}

size_t
sugg_intern_bytes (void)
{
  return nbytes;
}

size_t
sugg_intern_bytes_naive (void)
{
  return nbytes_naive;
}

void
sugg_intern_stats (sugg_intern_stats_t *out)
{
  if (out == 0)
    return;
  *out = stats;
  out->unique = nunique;
  out->refs = nrefs;
  out->bytes = nbytes;
  out->bytes_naive = nbytes_naive;
}

void
sugg_intern_reset_stats (void)
{
  memset (&stats, 0, sizeof (stats));
  nbytes_naive = nbytes;
}
