/* datastore.h -- Bash IntelliSense: the suggestion data store interface. */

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

#ifndef _SUGG_DATASTORE_H_
#define _SUGG_DATASTORE_H_

#include "suggmodel.h"

/* How everything above the data layer reaches stored suggestions.

   The point of the indirection is that callers state *what* they want -
   insert this, look that up, does this exist - and never where it
   lives.  A later phase can put a persistent cache or an mmap'd file
   behind the same operations without the suggestion engine changing at
   all; that is the whole reason this interface exists before there is
   more than one backend to put behind it.

   This phase ships exactly one backend, sugg_store_memory(), which
   keeps everything in RAM for the life of the process.  Nothing here
   writes to disk. */

/* Return codes.  Distinct values for the two ways a write can be
   refused, because "already there" and "not there" are the normal
   outcomes of insert and update respectively, not errors the caller
   should treat like a failed allocation. */
#define SUGG_STORE_OK		0
#define SUGG_STORE_ERR		(-1)	/* bad argument, or out of room  */
#define SUGG_STORE_EXISTS	(-2)	/* insert: key already present   */
#define SUGG_STORE_ABSENT	(-3)	/* update/remove: key not found  */

typedef struct sugg_store sugg_store_t;

/* Visitor for the walk functions.  E is owned by the store and is only
   valid for the duration of the call.  Return non-zero to stop the walk
   early, which is how a caller with a budget keeps its cost bounded. */
typedef int (*sugg_store_cb_t) (const sugg_entry_t *e, void *arg);

/* The backend contract.  A backend fills one of these; nothing outside
   datastore.c calls through it directly, so the public functions below
   stay the only entry point and can keep their argument checking in one
   place. */
typedef struct sugg_store_ops
  {
    const char *name;
    int  (*open)  (sugg_store_t *st);
    void (*close) (sugg_store_t *st);
    int  (*put)   (sugg_store_t *st, const sugg_entry_t *e, int replace);
    const sugg_entry_t *(*get) (sugg_store_t *st, int kind,
				const char *parent, const char *name);
    int  (*del)   (sugg_store_t *st, int kind, const char *parent,
		   const char *name);
    int  (*count) (sugg_store_t *st);
    int  (*walk)  (sugg_store_t *st, int kind, const char *parent,
		   int scoped, sugg_store_cb_t fn, void *arg);
    int  (*clear) (sugg_store_t *st);
  }
sugg_store_ops_t;

/* A store handle.  Public so a backend can reach its own IMPL; callers
   should use the functions below rather than touching the fields. */
struct sugg_store
  {
    const sugg_store_ops_t *ops;
    void *impl;			/* backend private state              */
    unsigned int magic;		/* SUGG_DB_MAGIC once opened          */
    unsigned int version;	/* schema version this store holds    */
    int compat;			/* verdict from the last open/migrate */
  };

/* Open a store on OPS holding data of schema VERSION.  Pass
   sugg_db_version_current() for a new store; pass the version read back
   from stored data when one day there is stored data to read.  The
   store is created empty and its compatibility verdict is recorded -
   see sugg_store_compat.  Returns NULL on failure. */
extern sugg_store_t *sugg_store_open (const sugg_store_ops_t *ops,
				      unsigned int version);

/* Close ST and free everything it owns, including every entry. */
extern void sugg_store_close (sugg_store_t *st);

/* The SUGG_DB_COMPAT_* verdict for the version ST was opened with. */
extern int sugg_store_compat (const sugg_store_t *st);

/* Act on that verdict: OK leaves the store alone, MIGRATE brings it up
   to the current schema, REBUILD empties it so it can be refilled from
   scratch.  Returns the verdict it acted on, and leaves ST at the
   current version in every case.  Callers do not need to know which
   happened - only that the store is usable afterwards. */
extern int sugg_store_migrate (sugg_store_t *st);

extern unsigned int sugg_store_version (const sugg_store_t *st);
extern const char *sugg_store_backend (const sugg_store_t *st);

/* Add E.  Refuses an existing key with SUGG_STORE_EXISTS.  The store
   takes a private copy, so the caller keeps ownership of E. */
extern int sugg_store_insert (sugg_store_t *st, const sugg_entry_t *e);

/* Replace an existing entry.  SUGG_STORE_ABSENT if the key is unknown. */
extern int sugg_store_update (sugg_store_t *st, const sugg_entry_t *e);

/* Insert or replace, whichever applies. */
extern int sugg_store_put (sugg_store_t *st, const sugg_entry_t *e);

/* Find an entry, or NULL.  The result is owned by the store and stays
   valid only until the next call that modifies it - copy it with
   sugg_entry_copy to keep it. */
extern const sugg_entry_t *sugg_store_lookup (sugg_store_t *st, int kind,
					      const char *parent,
					      const char *name);

/* Non-zero when the key is present.  Separate from lookup because the
   common question is existence, and answering it should not tempt a
   caller into holding a pointer it must not keep. */
extern int sugg_store_exists (sugg_store_t *st, int kind, const char *parent,
			      const char *name);

/* Remove one entry.  SUGG_STORE_ABSENT if it was not there. */
extern int sugg_store_remove (sugg_store_t *st, int kind, const char *parent,
			      const char *name);

/* Number of entries held. */
extern int sugg_store_count (sugg_store_t *st);

/* Drop every entry, keeping the store open. */
extern int sugg_store_clear (sugg_store_t *st);

/* Visit every entry, in unspecified order.  Returns the number visited,
   or -1 on a bad argument.  This is what the later prefix-index build
   consumes: one pass, no allocation, no ordering promised. */
extern int sugg_store_walk (sugg_store_t *st, sugg_store_cb_t fn, void *arg);

/* Visit only entries of KIND owned by PARENT.  PARENT is NULL for kinds
   that have no owner and the command name for options - which is what
   makes "man -" able to see man's options and nothing else.  KIND may
   be SUGG_KIND_ANY to select on owner alone. */
extern int sugg_store_walk_scope (sugg_store_t *st, int kind,
				  const char *parent, sugg_store_cb_t fn,
				  void *arg);

/* The in-memory backend: a chained hash table, alive for the life of
   the process, never touching the filesystem. */
extern const sugg_store_ops_t *sugg_store_memory (void);

#endif /* _SUGG_DATASTORE_H_ */
