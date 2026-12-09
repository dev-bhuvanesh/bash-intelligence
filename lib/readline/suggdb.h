/* suggdb.h -- Bash IntelliSense: the command and option databases. */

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

#ifndef _SUGG_DB_H_
#define _SUGG_DB_H_

#include "suggmodel.h"
#include "datastore.h"

/* Two typed views onto the data layer: one holding discovered commands
   with their normalized descriptions, one holding the options that
   belong to each command.

   They are separate stores rather than one, because their lifetimes
   differ - the command set is invalidated by a $PATH change, a
   command's options only by learning more about that command - and
   because keeping them apart means an option can never be returned
   where a command was asked for.

   Both are thin: they hold no logic of their own beyond fixing the kind
   and the owner, so the store interface stays the single place that
   knows how storage works.  Neither runs a subprocess, reads a manual
   page or touches the filesystem; they store what they are told. */

/* ---- ownership contract -------------------------------------------

   These databases own every entry they hold.  A borrowed
   const sugg_entry_t * - the prefix index holds one per indexed entry -
   is valid only while that entry is in its database, and the database
   is what decides when that stops being true.

   Relying on callers to detach before removing does not work.  The
   order is invisible at the call site, getting it wrong produces a
   use-after-free rather than an error, and the first thing written
   against the earlier contract got it backwards.  So the database
   announces the transition itself, immediately before the entry's
   storage is released, and every borrower is detached by then:

     add     -> SUGG_DB_ADDED     after the entry is in place
     remove  -> SUGG_DB_REMOVING  before the entry is freed
     clear   -> SUGG_DB_CLEARING  before anything is freed
     shutdown-> SUGG_DB_CLEARING  before the store is closed

   The consequence worth stating: sugg_cmddb_remove and its relatives
   are safe to call in any order relative to the index, because the
   index is unhooked from inside them.  There is no ordering left for a
   caller to get wrong.

   Replacing an entry does not fire REMOVING.  A replacement keeps the
   entry's address - only the strings inside it change - so a borrowed
   pointer stays valid across it and is expected to.  ADDED still fires,
   so an index that has not seen the name yet picks it up. */

#define SUGG_DB_ADDED		0	/* E is now stored             */
#define SUGG_DB_REMOVING	1	/* E is about to be freed      */
#define SUGG_DB_CLEARING	2	/* all of KIND/SCOPE is going  */

/* NAME and E are set for ADDED and REMOVING, and NULL for CLEARING.
   SCOPE is the owning command for options and NULL otherwise; for
   CLEARING a NULL scope means every scope of that kind. */
typedef void (*sugg_db_event_fn) (int event, int kind, const char *scope,
				  const char *name, const sugg_entry_t *e);

/* Install the observer in the single slot, or NULL to empty it.
   Returns the previous handler so a caller can chain or restore it. */
extern sugg_db_event_fn sugg_db_set_event_hook (sugg_db_event_fn fn);

/* Observers that nothing else can displace.  Each one hears every
   announcement, in the order added, before the slot above does.  The
   prefix index registers here while its registry is up: when it used
   the slot, the next handler installed there silently detached it.
   Returns 0, or -1 when FN is NULL, already added, or the list of
   SUGG_DB_MAX_OBSERVERS is full. */
#define SUGG_DB_MAX_OBSERVERS	8
extern int sugg_db_add_observer (sugg_db_event_fn fn);

/* Returns 0, or -1 when FN was not added. */
extern int sugg_db_remove_observer (sugg_db_event_fn fn);

/* ---- command database --------------------------------------------- */

/* Open the database.  Safe to call more than once; the second call is a
   no-op that reports success.  Returns 0, or -1 if it could not be
   opened, in which case every other call below fails cleanly. */
extern int sugg_cmddb_init (void);

/* Close it and free everything it holds. */
extern void sugg_cmddb_shutdown (void);

/* Non-zero when the database is open. */
extern int sugg_cmddb_ready (void);

/* Record NAME -> DESC, e.g. "mkdir" -> "Create directories".  DESC may
   be NULL when nothing is known, which is a real answer and not a gap
   to be filled in later with a placeholder.  An existing entry is
   replaced, so re-discovering a command refreshes it rather than
   failing.  Returns a SUGG_STORE_* code. */
extern int sugg_cmddb_add (const char *name, const char *desc, int origin,
			   int priority);

/* Look one up, or NULL.  Owned by the database and valid only until the
   next call that modifies it. */
extern const sugg_entry_t *sugg_cmddb_lookup (const char *name);

/* The description for NAME, or NULL when the command is unknown or has
   none.  The common case, without handing out an entry pointer. */
extern const char *sugg_cmddb_description (const char *name);

extern int sugg_cmddb_contains (const char *name);
extern int sugg_cmddb_remove (const char *name);
extern int sugg_cmddb_count (void);

/* Drop every command, leaving the database open. */
extern int sugg_cmddb_clear (void);

/* Visit every command.  This is the hook the later prefix index builds
   from: one pass over the names, no ordering promised, no allocation. */
extern int sugg_cmddb_walk (sugg_store_cb_t fn, void *arg);

/* The underlying store, for a later index that wants to attach to it
   directly.  NULL when the database is not open. */
extern sugg_store_t *sugg_cmddb_store (void);

/* ---- option database ---------------------------------------------- */

extern int sugg_optdb_init (void);
extern void sugg_optdb_shutdown (void);
extern int sugg_optdb_ready (void);

/* Record CMD's option OPT -> DESC, e.g. "man", "-k" -> "Search manual
   page names".  META carries SUGG_META_* bits such as
   SUGG_META_TAKES_ARG.  An existing entry is replaced.  CMD is
   required: an option with no owning command has nowhere to be
   answered from. */
extern int sugg_optdb_add (const char *cmd, const char *opt,
			   const char *desc, unsigned int meta, int priority);

extern const sugg_entry_t *sugg_optdb_lookup (const char *cmd,
					      const char *opt);
extern const char *sugg_optdb_description (const char *cmd, const char *opt);
extern int sugg_optdb_contains (const char *cmd, const char *opt);
extern int sugg_optdb_remove (const char *cmd, const char *opt);

/* Forget every option of CMD - what a refresh of one command's options
   needs, without disturbing any other command.  Returns how many were
   removed. */
extern int sugg_optdb_remove_command (const char *cmd);

extern int sugg_optdb_count (void);
extern int sugg_optdb_clear (void);

/* Visit the options of CMD and nothing else.  This is the query behind
   "man -": it is scoped by owner, so another command's options are not
   merely ranked lower, they are never seen. */
extern int sugg_optdb_walk_command (const char *cmd, sugg_store_cb_t fn,
				    void *arg);

/* How many options CMD has. */
extern int sugg_optdb_count_command (const char *cmd);

/* Visit every option of every command, for a later global index. */
extern int sugg_optdb_walk (sugg_store_cb_t fn, void *arg);

extern sugg_store_t *sugg_optdb_store (void);

#endif /* _SUGG_DB_H_ */
