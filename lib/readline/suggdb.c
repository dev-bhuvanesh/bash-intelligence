/* suggdb.c -- Bash IntelliSense: the command and option databases. */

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
#include "suggdb.h"

/* Both databases are process-wide singletons.  They are addressed by
   name from several places and there is exactly one of each, so passing
   a handle through every caller would buy nothing; the store handle is
   still available for anything that wants it. */
static sugg_store_t *cmd_store = 0;
static sugg_store_t *opt_store = 0;

/* The lifetime observers.  See the contract in suggdb.h: this is how a
   borrowed reference learns that what it points at is about to stop
   existing, and it is why callers no longer have an order to get
   wrong.

   There is the one slot sugg_db_set_event_hook has always offered, and
   a short list beside it.  The slot alone was not enough: the prefix
   index lived in it, so the next caller to install a handler replaced
   the index's without a word, the index stopped hearing about
   removals, and its next lookup read freed memory.  The index now
   registers in the list, where nothing else can displace it. */
static sugg_db_event_fn db_event = 0;
static sugg_db_event_fn observers[SUGG_DB_MAX_OBSERVERS];
static int nobservers = 0;

sugg_db_event_fn
sugg_db_set_event_hook (sugg_db_event_fn fn)
{
  sugg_db_event_fn prev = db_event;

  db_event = fn;
  return prev;
}

int
sugg_db_add_observer (sugg_db_event_fn fn)
{
  int i;

  if (fn == 0 || nobservers >= SUGG_DB_MAX_OBSERVERS)
    return -1;
  for (i = 0; i < nobservers; i++)
    if (observers[i] == fn)
      return -1;
  observers[nobservers++] = fn;
  return 0;
}

int
sugg_db_remove_observer (sugg_db_event_fn fn)
{
  int i;

  for (i = 0; i < nobservers; i++)
    if (observers[i] == fn)
      {
	for (; i + 1 < nobservers; i++)
	  observers[i] = observers[i + 1];
	observers[--nobservers] = 0;
	return 0;
      }
  return -1;
}

static int
anyone_listening (void)
{
  return nobservers > 0 || db_event != 0;
}

/* Tell every observer, the list in the order added and then the slot.
   From a copy, so an observer that adds or removes one changes the next
   announcement and not this one. */
static void
notify (int event, int kind, const char *scope, const char *name,
	const sugg_entry_t *e)
{
  sugg_db_event_fn to_call[SUGG_DB_MAX_OBSERVERS + 1];
  int i, n;

  for (n = 0; n < nobservers; n++)
    to_call[n] = observers[n];
  if (db_event)
    to_call[n++] = db_event;
  for (i = 0; i < n; i++)
    (*to_call[i]) (event, kind, scope, name, e);
}

/* Announce that KIND/SCOPE/NAME is about to be freed.  Looks the entry
   up so the observers receive it while it is still alive. */
static void
announce_removing (sugg_store_t *st, int kind, const char *scope,
		   const char *name)
{
  const sugg_entry_t *e;

  if (anyone_listening () == 0 || st == 0)
    return;
  e = sugg_store_lookup (st, kind, scope, name);
  if (e)
    notify (SUGG_DB_REMOVING, kind, scope, name, e);
}

static void
announce_clearing (int kind, const char *scope)
{
  if (anyone_listening ())
    notify (SUGG_DB_CLEARING, kind, scope, (const char *) 0,
	    (const sugg_entry_t *) 0);
}

static void
announce_added (sugg_store_t *st, int kind, const char *scope,
		const char *name)
{
  const sugg_entry_t *e;

  if (anyone_listening () == 0 || st == 0)
    return;
  e = sugg_store_lookup (st, kind, scope, name);
  if (e)
    notify (SUGG_DB_ADDED, kind, scope, name, e);
}

/* Open a store at the current schema and settle its version before any
   caller sees it: sugg_store_migrate leaves the store usable whichever
   verdict applied, so nothing downstream has to branch on compat. */
static sugg_store_t *
db_open (void)
{
  sugg_store_t *st;

  st = sugg_store_open (sugg_store_memory (), sugg_db_version_current ());
  if (st == 0)
    return (sugg_store_t *) 0;
  sugg_store_migrate (st);
  return st;
}

/* ---- command database --------------------------------------------- */

int
sugg_cmddb_init (void)
{
  if (cmd_store != 0)
    return 0;
  cmd_store = db_open ();
  return cmd_store ? 0 : -1;
}

void
sugg_cmddb_shutdown (void)
{
  if (cmd_store)
    announce_clearing (SUGG_KIND_COMMAND, (const char *) 0);
  sugg_store_close (cmd_store);
  cmd_store = (sugg_store_t *) 0;
}

int
sugg_cmddb_ready (void)
{
  return cmd_store != 0;
}

int
sugg_cmddb_add (const char *name, const char *desc, int origin, int priority)
{
  sugg_entry_t e;
  int r;

  if (cmd_store == 0 || name == 0 || *name == '\0')
    return SUGG_STORE_ERR;

  sugg_entry_init (&e);
  if (sugg_entry_set (&e, SUGG_KIND_COMMAND, origin, (const char *) 0, name,
		      desc) != 0)
    return SUGG_STORE_ERR;
  e.priority = priority;

  /* Replace rather than refuse: re-scanning $PATH or learning a better
     description for a command already seen must update it, and a caller
     that had to remove-then-insert would leave a window where the
     command was absent. */
  r = sugg_store_put (cmd_store, &e);
  sugg_entry_clear (&e);
  if (r == SUGG_STORE_OK)
    announce_added (cmd_store, SUGG_KIND_COMMAND, (const char *) 0, name);
  return r;
}

const sugg_entry_t *
sugg_cmddb_lookup (const char *name)
{
  return sugg_store_lookup (cmd_store, SUGG_KIND_COMMAND,
			    (const char *) 0, name);
}

const char *
sugg_cmddb_description (const char *name)
{
  const sugg_entry_t *e = sugg_cmddb_lookup (name);

  return e ? e->desc : (const char *) 0;
}

int
sugg_cmddb_contains (const char *name)
{
  return sugg_store_exists (cmd_store, SUGG_KIND_COMMAND,
			    (const char *) 0, name);
}

int
sugg_cmddb_remove (const char *name)
{
  /* Detach borrowers first, then free.  This ordering is the whole
     point of the hook: it lives here so no caller has to remember
     it. */
  announce_removing (cmd_store, SUGG_KIND_COMMAND, (const char *) 0, name);
  return sugg_store_remove (cmd_store, SUGG_KIND_COMMAND,
			    (const char *) 0, name);
}

int
sugg_cmddb_count (void)
{
  return sugg_store_count (cmd_store);
}

int
sugg_cmddb_clear (void)
{
  announce_clearing (SUGG_KIND_COMMAND, (const char *) 0);
  return sugg_store_clear (cmd_store);
}

int
sugg_cmddb_walk (sugg_store_cb_t fn, void *arg)
{
  return sugg_store_walk_scope (cmd_store, SUGG_KIND_COMMAND,
				(const char *) 0, fn, arg);
}

sugg_store_t *
sugg_cmddb_store (void)
{
  return cmd_store;
}

/* ---- option database ---------------------------------------------- */

int
sugg_optdb_init (void)
{
  if (opt_store != 0)
    return 0;
  opt_store = db_open ();
  return opt_store ? 0 : -1;
}

void
sugg_optdb_shutdown (void)
{
  if (opt_store)
    announce_clearing (SUGG_KIND_OPTION, (const char *) 0);
  sugg_store_close (opt_store);
  opt_store = (sugg_store_t *) 0;
}

int
sugg_optdb_ready (void)
{
  return opt_store != 0;
}

int
sugg_optdb_add (const char *cmd, const char *opt, const char *desc,
		unsigned int meta, int priority)
{
  sugg_entry_t e;
  int r;

  /* The owning command is not optional.  An option stored without one
     could be found by a query for any command, which is precisely the
     mixing this database exists to prevent. */
  if (opt_store == 0 || cmd == 0 || *cmd == '\0' || opt == 0 || *opt == '\0')
    return SUGG_STORE_ERR;

  sugg_entry_init (&e);
  if (sugg_entry_set (&e, SUGG_KIND_OPTION, SUGG_ORIGIN_CURATED, cmd, opt,
		      desc) != 0)
    return SUGG_STORE_ERR;
  e.meta = meta;
  e.priority = priority;
  if (opt[0] == '-' && opt[1] == '-')
    e.meta |= SUGG_META_LONG_OPT;

  r = sugg_store_put (opt_store, &e);
  sugg_entry_clear (&e);
  if (r == SUGG_STORE_OK)
    announce_added (opt_store, SUGG_KIND_OPTION, cmd, opt);
  return r;
}

const sugg_entry_t *
sugg_optdb_lookup (const char *cmd, const char *opt)
{
  if (cmd == 0 || *cmd == '\0')
    return (const sugg_entry_t *) 0;
  return sugg_store_lookup (opt_store, SUGG_KIND_OPTION, cmd, opt);
}

const char *
sugg_optdb_description (const char *cmd, const char *opt)
{
  const sugg_entry_t *e = sugg_optdb_lookup (cmd, opt);

  return e ? e->desc : (const char *) 0;
}

int
sugg_optdb_contains (const char *cmd, const char *opt)
{
  return sugg_optdb_lookup (cmd, opt) != 0;
}

int
sugg_optdb_remove (const char *cmd, const char *opt)
{
  if (cmd == 0 || *cmd == '\0')
    return SUGG_STORE_ERR;
  announce_removing (opt_store, SUGG_KIND_OPTION, cmd, opt);
  return sugg_store_remove (opt_store, SUGG_KIND_OPTION, cmd, opt);
}

int
sugg_optdb_count (void)
{
  return sugg_store_count (opt_store);
}

int
sugg_optdb_clear (void)
{
  announce_clearing (SUGG_KIND_OPTION, (const char *) 0);
  return sugg_store_clear (opt_store);
}

/* Collect the option names of one command so they can be removed after
   the walk: deleting during a walk would unlink the node the walk is
   standing on. */
typedef struct opt_collect
  {
    char **name;
    int count;
    int cap;
  }
opt_collect_t;

static int
collect_cb (const sugg_entry_t *e, void *arg)
{
  opt_collect_t *c = (opt_collect_t *) arg;
  size_t n;

  if (c->count == c->cap)
    {
      c->cap = c->cap ? c->cap * 2 : 16;
      c->name = (char **) xrealloc (c->name,
				    (size_t) c->cap * sizeof (char *));
    }
  n = strlen (e->name) + 1;
  c->name[c->count] = (char *) xmalloc (n);
  memcpy (c->name[c->count], e->name, n);
  c->count++;
  return 0;
}

int
sugg_optdb_remove_command (const char *cmd)
{
  opt_collect_t c;
  int i, removed = 0;

  if (opt_store == 0 || cmd == 0 || *cmd == '\0')
    return 0;

  c.name = (char **) 0;
  c.count = c.cap = 0;
  sugg_store_walk_scope (opt_store, SUGG_KIND_OPTION, cmd, collect_cb, &c);

  /* One announcement for the whole command rather than one per option:
     the borrower drops that command's index in a single step, and the
     removals below then free entries nothing points at any more. */
  announce_clearing (SUGG_KIND_OPTION, cmd);

  for (i = 0; i < c.count; i++)
    {
      if (sugg_store_remove (opt_store, SUGG_KIND_OPTION, cmd,
			     c.name[i]) == SUGG_STORE_OK)
	removed++;
      xfree (c.name[i]);
    }
  xfree (c.name);
  return removed;
}

static int
count_cb (const sugg_entry_t *e, void *arg)
{
  (void) e;
  (*(int *) arg)++;
  return 0;
}

int
sugg_optdb_count_command (const char *cmd)
{
  int n = 0;

  if (cmd == 0 || *cmd == '\0')
    return 0;
  sugg_store_walk_scope (opt_store, SUGG_KIND_OPTION, cmd, count_cb, &n);
  return n;
}

int
sugg_optdb_walk_command (const char *cmd, sugg_store_cb_t fn, void *arg)
{
  if (cmd == 0 || *cmd == '\0')
    return -1;
  return sugg_store_walk_scope (opt_store, SUGG_KIND_OPTION, cmd, fn, arg);
}

int
sugg_optdb_walk (sugg_store_cb_t fn, void *arg)
{
  return sugg_store_walk (opt_store, fn, arg);
}

sugg_store_t *
sugg_optdb_store (void)
{
  return opt_store;
}
