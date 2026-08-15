/* datastore.c -- Bash IntelliSense: the suggestion data store interface
   and its in-memory backend. */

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
#include "dbversion.h"
#include "datastore.h"

/* ---- generic layer ------------------------------------------------ */

/* Everything public validates here and then delegates, so a backend can
   assume its arguments are sane and no backend has to repeat the
   checks.  A missing op is treated as "not supported" rather than
   dereferenced, so a partial backend degrades instead of crashing. */

static int
store_ok (const sugg_store_t *st)
{
  return st != 0 && st->ops != 0;
}

sugg_store_t *
sugg_store_open (const sugg_store_ops_t *ops, unsigned int version)
{
  sugg_store_t *st;

  if (ops == 0)
    return (sugg_store_t *) 0;

  st = (sugg_store_t *) xmalloc (sizeof (sugg_store_t));
  st->ops = ops;
  st->impl = (void *) 0;
  st->magic = SUGG_DB_MAGIC;
  st->version = version;
  st->compat = sugg_db_check (SUGG_DB_MAGIC, version);

  if (ops->open != 0 && ops->open (st) != SUGG_STORE_OK)
    {
      xfree (st);
      return (sugg_store_t *) 0;
    }
  return st;
}

void
sugg_store_close (sugg_store_t *st)
{
  if (store_ok (st) == 0)
    return;
  if (st->ops->close != 0)
    st->ops->close (st);
  xfree (st);
}

int
sugg_store_compat (const sugg_store_t *st)
{
  if (st == 0)
    return SUGG_DB_COMPAT_REBUILD;
  return st->compat;
}

int
sugg_store_migrate (sugg_store_t *st)
{
  int verdict;

  if (store_ok (st) == 0)
    return SUGG_DB_COMPAT_REBUILD;

  verdict = st->compat;
  if (verdict == SUGG_DB_COMPAT_REBUILD)
    sugg_store_clear (st);

  /* MIGRATE needs no field rewriting at schema 1.0 - there is only one
     minor version, so nothing older exists to carry forward yet.  The
     stamping below is the part that matters: whichever branch ran, the
     store now claims the current schema, so a second migrate is a
     no-op rather than a repeated rebuild. */
  st->version = sugg_db_version_current ();
  st->compat = SUGG_DB_COMPAT_OK;
  return verdict;
}

unsigned int
sugg_store_version (const sugg_store_t *st)
{
  return st ? st->version : 0u;
}

const char *
sugg_store_backend (const sugg_store_t *st)
{
  if (store_ok (st) == 0 || st->ops->name == 0)
    return "none";
  return st->ops->name;
}

int
sugg_store_insert (sugg_store_t *st, const sugg_entry_t *e)
{
  if (store_ok (st) == 0 || st->ops->put == 0 || sugg_entry_valid (e) == 0)
    return SUGG_STORE_ERR;
  return st->ops->put (st, e, 0);
}

int
sugg_store_update (sugg_store_t *st, const sugg_entry_t *e)
{
  if (store_ok (st) == 0 || st->ops->put == 0 || sugg_entry_valid (e) == 0)
    return SUGG_STORE_ERR;
  if (st->ops->get == 0
      || st->ops->get (st, (int) e->kind, e->parent, e->name) == 0)
    return SUGG_STORE_ABSENT;
  return st->ops->put (st, e, 1);
}

int
sugg_store_put (sugg_store_t *st, const sugg_entry_t *e)
{
  if (store_ok (st) == 0 || st->ops->put == 0 || sugg_entry_valid (e) == 0)
    return SUGG_STORE_ERR;
  return st->ops->put (st, e, 1);
}

const sugg_entry_t *
sugg_store_lookup (sugg_store_t *st, int kind, const char *parent,
		   const char *name)
{
  if (store_ok (st) == 0 || st->ops->get == 0 || name == 0 || *name == '\0')
    return (const sugg_entry_t *) 0;
  return st->ops->get (st, kind, parent, name);
}

int
sugg_store_exists (sugg_store_t *st, int kind, const char *parent,
		   const char *name)
{
  return sugg_store_lookup (st, kind, parent, name) != 0;
}

int
sugg_store_remove (sugg_store_t *st, int kind, const char *parent,
		   const char *name)
{
  if (store_ok (st) == 0 || st->ops->del == 0 || name == 0 || *name == '\0')
    return SUGG_STORE_ERR;
  return st->ops->del (st, kind, parent, name);
}

int
sugg_store_count (sugg_store_t *st)
{
  if (store_ok (st) == 0 || st->ops->count == 0)
    return 0;
  return st->ops->count (st);
}

int
sugg_store_clear (sugg_store_t *st)
{
  if (store_ok (st) == 0 || st->ops->clear == 0)
    return SUGG_STORE_ERR;
  return st->ops->clear (st);
}

int
sugg_store_walk (sugg_store_t *st, sugg_store_cb_t fn, void *arg)
{
  if (store_ok (st) == 0 || st->ops->walk == 0 || fn == 0)
    return -1;
  return st->ops->walk (st, SUGG_KIND_ANY, (const char *) 0, 0, fn, arg);
}

int
sugg_store_walk_scope (sugg_store_t *st, int kind, const char *parent,
		       sugg_store_cb_t fn, void *arg)
{
  if (store_ok (st) == 0 || st->ops->walk == 0 || fn == 0)
    return -1;
  return st->ops->walk (st, kind, parent, 1, fn, arg);
}

/* ---- in-memory backend -------------------------------------------- */

/* A chained hash table on the identity triple.  Chaining rather than
   open addressing because deletion has to be cheap and exact: an option
   database is rebuilt per command, and tombstones would accumulate.

   This is the plain structure the interface was designed around, not a
   tuned one.  No prefix index, no LRU, no background work - those are
   later phases with their own measurements. */

#define MEM_MIN_BUCKETS		64
#define MEM_MAX_BUCKETS		(1 << 20)
#define MEM_LOAD_NUM		2	/* grow when count > 2x buckets */

typedef struct mem_node
  {
    struct mem_node *next;
    unsigned int hash;
    sugg_entry_t e;
  }
mem_node_t;

typedef struct mem_impl
  {
    mem_node_t **bucket;
    int nbuckets;
    int nentries;
  }
mem_impl_t;

static mem_impl_t *
mem_of (sugg_store_t *st)
{
  return (mem_impl_t *) st->impl;
}

static void
mem_alloc_buckets (mem_impl_t *m, int n)
{
  int i;

  m->bucket = (mem_node_t **) xmalloc ((size_t) n * sizeof (mem_node_t *));
  for (i = 0; i < n; i++)
    m->bucket[i] = (mem_node_t *) 0;
  m->nbuckets = n;
}

/* Double the table and re-link every node.  Nodes are moved, never
   reallocated, so any entry pointer a caller is holding across this
   call would still be valid - but the interface does not promise that,
   and later backends will not be able to. */
static void
mem_grow (mem_impl_t *m)
{
  mem_node_t **old = m->bucket;
  int oldn = m->nbuckets, i;

  if (oldn >= MEM_MAX_BUCKETS)
    return;

  mem_alloc_buckets (m, oldn * 2);
  for (i = 0; i < oldn; i++)
    {
      mem_node_t *n = old[i], *nx;

      while (n != 0)
	{
	  unsigned int b = n->hash & (unsigned int) (m->nbuckets - 1);

	  nx = n->next;
	  n->next = m->bucket[b];
	  m->bucket[b] = n;
	  n = nx;
	}
    }
  xfree (old);
}

static mem_node_t *
mem_find (mem_impl_t *m, unsigned int h, int kind, const char *parent,
	  const char *name)
{
  mem_node_t *n;

  for (n = m->bucket[h & (unsigned int) (m->nbuckets - 1)]; n != 0;
       n = n->next)
    if (n->hash == h && sugg_entry_key_match (&n->e, kind, parent, name))
      return n;
  return (mem_node_t *) 0;
}

static int
mem_open (sugg_store_t *st)
{
  mem_impl_t *m;

  m = (mem_impl_t *) xmalloc (sizeof (mem_impl_t));
  m->nentries = 0;
  mem_alloc_buckets (m, MEM_MIN_BUCKETS);
  st->impl = (void *) m;
  return SUGG_STORE_OK;
}

static int
mem_clear (sugg_store_t *st)
{
  mem_impl_t *m = mem_of (st);
  int i;

  if (m == 0)
    return SUGG_STORE_ERR;
  for (i = 0; i < m->nbuckets; i++)
    {
      mem_node_t *n = m->bucket[i], *nx;

      while (n != 0)
	{
	  nx = n->next;
	  sugg_entry_clear (&n->e);
	  xfree (n);
	  n = nx;
	}
      m->bucket[i] = (mem_node_t *) 0;
    }
  m->nentries = 0;
  return SUGG_STORE_OK;
}

static void
mem_close (sugg_store_t *st)
{
  mem_impl_t *m = mem_of (st);

  if (m == 0)
    return;
  mem_clear (st);
  xfree (m->bucket);
  xfree (m);
  st->impl = (void *) 0;
}

static int
mem_put (sugg_store_t *st, const sugg_entry_t *e, int replace)
{
  mem_impl_t *m = mem_of (st);
  mem_node_t *n;
  unsigned int h;

  if (m == 0)
    return SUGG_STORE_ERR;

  h = sugg_entry_hash ((int) e->kind, e->parent, e->name);
  n = mem_find (m, h, (int) e->kind, e->parent, e->name);
  if (n != 0)
    {
      if (replace == 0)
	return SUGG_STORE_EXISTS;

      /* Overwrite in place: the key is identical by definition, so the
	 node keeps its bucket and its address, and only the payload
	 changes.  Holding that address stable is what lets the prefix
	 index keep a borrowed pointer across a replacement.

	 Build the replacement in a temporary and swap it in, rather than
	 copying straight over N->e.  A copy that fails partway would
	 otherwise leave a node that is still in the bucket, still
	 pointed at by the index, and no longer has a name - and the next
	 index lookup would compare against that NULL.  Swapping means
	 the node is only ever fully the old value or fully the new
	 one. */
      {
	sugg_entry_t tmp;

	sugg_entry_init (&tmp);
	if (sugg_entry_copy (&tmp, e) != 0)
	  {
	    sugg_entry_clear (&tmp);
	    return SUGG_STORE_ERR;
	  }
	sugg_entry_clear (&n->e);
	n->e = tmp;
      }
      return SUGG_STORE_OK;
    }

  n = (mem_node_t *) xmalloc (sizeof (mem_node_t));
  sugg_entry_init (&n->e);
  if (sugg_entry_copy (&n->e, e) != 0)
    {
      xfree (n);
      return SUGG_STORE_ERR;
    }
  n->hash = h;
  n->next = m->bucket[h & (unsigned int) (m->nbuckets - 1)];
  m->bucket[h & (unsigned int) (m->nbuckets - 1)] = n;
  m->nentries++;

  if (m->nentries > m->nbuckets * MEM_LOAD_NUM)
    mem_grow (m);
  return SUGG_STORE_OK;
}

static const sugg_entry_t *
mem_get (sugg_store_t *st, int kind, const char *parent, const char *name)
{
  mem_impl_t *m = mem_of (st);
  mem_node_t *n;

  if (m == 0)
    return (const sugg_entry_t *) 0;
  n = mem_find (m, sugg_entry_hash (kind, parent, name), kind, parent, name);
  return n ? &n->e : (const sugg_entry_t *) 0;
}

static int
mem_del (sugg_store_t *st, int kind, const char *parent, const char *name)
{
  mem_impl_t *m = mem_of (st);
  mem_node_t *n, *prev;
  unsigned int h, b;

  if (m == 0)
    return SUGG_STORE_ERR;

  h = sugg_entry_hash (kind, parent, name);
  b = h & (unsigned int) (m->nbuckets - 1);
  prev = (mem_node_t *) 0;
  for (n = m->bucket[b]; n != 0; prev = n, n = n->next)
    {
      if (n->hash != h || sugg_entry_key_match (&n->e, kind, parent, name) == 0)
	continue;
      if (prev == 0)
	m->bucket[b] = n->next;
      else
	prev->next = n->next;
      sugg_entry_clear (&n->e);
      xfree (n);
      m->nentries--;
      return SUGG_STORE_OK;
    }
  return SUGG_STORE_ABSENT;
}

static int
mem_count (sugg_store_t *st)
{
  mem_impl_t *m = mem_of (st);

  return m ? m->nentries : 0;
}

/* Walk every bucket, optionally filtering.  SCOPED distinguishes "any
   owner" from "no owner": without it a NULL parent would be
   indistinguishable from an unfiltered walk, and options would leak
   into a query for commands. */
static int
mem_walk (sugg_store_t *st, int kind, const char *parent, int scoped,
	  sugg_store_cb_t fn, void *arg)
{
  mem_impl_t *m = mem_of (st);
  int i, seen = 0;

  if (m == 0)
    return -1;

  for (i = 0; i < m->nbuckets; i++)
    {
      mem_node_t *n;

      for (n = m->bucket[i]; n != 0; n = n->next)
	{
	  if (scoped)
	    {
	      if (kind != SUGG_KIND_ANY && (int) n->e.kind != kind)
		continue;
	      if (sugg_entry_owned_by (&n->e, parent) == 0)
		continue;
	    }
	  seen++;
	  if (fn (&n->e, arg) != 0)
	    return seen;
	}
    }
  return seen;
}

static const sugg_store_ops_t memory_ops =
{
  "memory",
  mem_open,
  mem_close,
  mem_put,
  mem_get,
  mem_del,
  mem_count,
  mem_walk,
  mem_clear
};

const sugg_store_ops_t *
sugg_store_memory (void)
{
  return &memory_ops;
}
