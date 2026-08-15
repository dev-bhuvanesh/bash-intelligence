/* datalayer_test.c -- unit tests for the Bash IntelliSense data layer:
   the suggestion data model, the data store interface and its in-memory
   backend, the command and option databases, and database versioning.

   Compiles the four modules standalone (no readline, no terminal) by
   providing the xmalloc family they import.  The stubs keep byte
   counters, so the suite also proves the layer frees everything it
   allocates - which matters more than usual here, because every entry
   owns three heap strings and the store copies each one.

   Build and run:  see tests/intellisense/run.sh                       */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "suggmodel.h"
#include "dbversion.h"
#include "datastore.h"
#include "suggdb.h"

/* ---------------- allocation stubs with accounting ---------------- */

static size_t mem_live = 0;

void *
xmalloc (size_t n)
{
  size_t *p = malloc (n + sizeof (size_t));

  if (p == 0)
    abort ();
  *p = n;
  mem_live += n;
  return p + 1;
}

void *
xrealloc (void *old, size_t n)
{
  size_t *p;

  if (old == 0)
    return xmalloc (n);
  p = (size_t *) old - 1;
  mem_live -= *p;
  p = realloc (p, n + sizeof (size_t));
  if (p == 0)
    abort ();
  *p = n;
  mem_live += n;
  return p + 1;
}

void
xfree (void *old)
{
  size_t *p;

  if (old == 0)
    return;
  p = (size_t *) old - 1;
  mem_live -= *p;
  free (p);
}

/* --------------------------- harness ------------------------------ */

static int t_pass = 0, t_fail = 0;

#define CHECK(name, cond)						\
  do {									\
    if (cond) { t_pass++; printf ("PASS  %s\n", (name)); }		\
    else      { t_fail++; printf ("FAIL  %s\n", (name)); }		\
  } while (0)

/* ---------------------- 1. data model ----------------------------- */

static void
test_model (void)
{
  sugg_entry_t e, c;

  printf ("\n-- suggestion data model --\n");

  sugg_entry_init (&e);
  CHECK ("model: init leaves an empty entry",
	 e.name == 0 && e.desc == 0 && e.parent == 0
	 && e.kind == SUGG_KIND_UNKNOWN);
  CHECK ("model: an empty entry is not valid", sugg_entry_valid (&e) == 0);
  sugg_entry_clear (&e);	/* must be safe on an empty entry */

  CHECK ("model: set a command",
	 sugg_entry_set (&e, SUGG_KIND_COMMAND, SUGG_ORIGIN_CURATED, 0,
			 "ls", "List directory contents") == 0);
  CHECK ("model: name stored", strcmp (e.name, "ls") == 0);
  CHECK ("model: description stored",
	 strcmp (e.desc, "List directory contents") == 0);
  CHECK ("model: a command has no owner", e.parent == 0);
  CHECK ("model: kind stored", e.kind == SUGG_KIND_COMMAND);
  CHECK ("model: origin stored", e.origin == SUGG_ORIGIN_CURATED);
  CHECK ("model: a filled entry is valid", sugg_entry_valid (&e) != 0);

  /* Deep copy: the copy must survive the original being freed. */
  sugg_entry_init (&c);
  CHECK ("model: copy succeeds", sugg_entry_copy (&c, &e) == 0);
  CHECK ("model: copy is a distinct allocation", c.name != e.name);
  sugg_entry_clear (&e);
  CHECK ("model: copy outlives the original",
	 c.name && strcmp (c.name, "ls") == 0
	 && strcmp (c.desc, "List directory contents") == 0);
  sugg_entry_clear (&c);

  /* An option carries its owning command. */
  CHECK ("model: set an option",
	 sugg_entry_set (&e, SUGG_KIND_OPTION, SUGG_ORIGIN_CURATED, "ls",
			 "--all", "Do not ignore entries starting with .")
	 == 0);
  CHECK ("model: option remembers its command",
	 e.parent && strcmp (e.parent, "ls") == 0);

  /* Identity is (kind, parent, name); the description is not part of it. */
  CHECK ("model: key matches on the full triple",
	 sugg_entry_key_match (&e, SUGG_KIND_OPTION, "ls", "--all") != 0);
  CHECK ("model: a different owner is a different entry",
	 sugg_entry_key_match (&e, SUGG_KIND_OPTION, "man", "--all") == 0);
  CHECK ("model: a different kind is a different entry",
	 sugg_entry_key_match (&e, SUGG_KIND_COMMAND, "ls", "--all") == 0);
  CHECK ("model: a different name is a different entry",
	 sugg_entry_key_match (&e, SUGG_KIND_OPTION, "ls", "--almost") == 0);
  CHECK ("model: owned_by agrees with the key rule",
	 sugg_entry_owned_by (&e, "ls") != 0
	 && sugg_entry_owned_by (&e, "man") == 0);
  sugg_entry_clear (&e);

  /* NULL and "" are one absence, not two. */
  sugg_entry_set (&e, SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, "", "mv", 0);
  CHECK ("model: empty owner normalizes to none", e.parent == 0);
  CHECK ("model: NULL and \"\" owners match alike",
	 sugg_entry_key_match (&e, SUGG_KIND_COMMAND, 0, "mv") != 0
	 && sugg_entry_key_match (&e, SUGG_KIND_COMMAND, "", "mv") != 0);
  sugg_entry_clear (&e);

  /* A blank description is "nothing known", stored as NULL - never a
     placeholder, which is the project's rule about invented text. */
  sugg_entry_set (&e, SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, "obscure", "");
  CHECK ("model: empty description normalizes to none", e.desc == 0);
  CHECK ("model: an entry with no description is still valid",
	 sugg_entry_valid (&e) != 0);
  sugg_entry_clear (&e);

  /* Rejections leave the entry empty rather than half-written. */
  CHECK ("model: a nameless entry is refused",
	 sugg_entry_set (&e, SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, 0, "x")
	 != 0 && e.name == 0);
  CHECK ("model: an empty name is refused",
	 sugg_entry_set (&e, SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, "", "x")
	 != 0);
  CHECK ("model: an out-of-range kind is refused",
	 sugg_entry_set (&e, SUGG_KIND_MAX, SUGG_ORIGIN_PATH, 0, "x", 0) != 0);
  CHECK ("model: SUGG_KIND_UNKNOWN is refused",
	 sugg_entry_set (&e, SUGG_KIND_UNKNOWN, SUGG_ORIGIN_PATH, 0, "x", 0)
	 != 0);
  CHECK ("model: an unknown origin degrades, it does not fail",
	 sugg_entry_set (&e, SUGG_KIND_COMMAND, 999, 0, "x", 0) == 0
	 && e.origin == SUGG_ORIGIN_UNKNOWN);
  sugg_entry_clear (&e);

  /* set() on a live entry must free the old contents, not leak them. */
  sugg_entry_set (&e, SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, "one", "first");
  sugg_entry_set (&e, SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, "two", "second");
  CHECK ("model: set overwrites a live entry",
	 strcmp (e.name, "two") == 0 && strcmp (e.desc, "second") == 0);
  sugg_entry_clear (&e);

  /* Hashing is a function of the identity triple only. */
  CHECK ("model: the same key hashes the same",
	 sugg_entry_hash (SUGG_KIND_OPTION, "man", "-k")
	 == sugg_entry_hash (SUGG_KIND_OPTION, "man", "-k"));
  CHECK ("model: NULL and \"\" owners hash the same",
	 sugg_entry_hash (SUGG_KIND_COMMAND, 0, "ls")
	 == sugg_entry_hash (SUGG_KIND_COMMAND, "", "ls"));
  CHECK ("model: owner is mixed into the hash",
	 sugg_entry_hash (SUGG_KIND_OPTION, "man", "-k")
	 != sugg_entry_hash (SUGG_KIND_OPTION, "ls", "-k"));
  CHECK ("model: the join is unambiguous",
	 sugg_entry_hash (SUGG_KIND_OPTION, "ab", "c")
	 != sugg_entry_hash (SUGG_KIND_OPTION, "a", "bc"));

  CHECK ("model: enum names resolve",
	 strcmp (sugg_kind_name (SUGG_KIND_COMMAND), "command") == 0
	 && strcmp (sugg_origin_name (SUGG_ORIGIN_PATH), "path") == 0);
  CHECK ("model: out-of-range enum names are safe",
	 strcmp (sugg_kind_name (-1), "unknown") == 0
	 && strcmp (sugg_kind_name (999), "unknown") == 0
	 && strcmp (sugg_origin_name (999), "unknown") == 0);

  /* Nothing above should have survived. */
  CHECK ("model: no memory leaked", mem_live == 0);
}

/* ---------------------- 2. store interface ------------------------ */

typedef struct
{
  int seen;
  int stop_after;
  char last[64];
}
walk_state_t;

static int
count_cb (const sugg_entry_t *e, void *arg)
{
  walk_state_t *w = (walk_state_t *) arg;

  w->seen++;
  strncpy (w->last, e->name, sizeof (w->last) - 1);
  w->last[sizeof (w->last) - 1] = '\0';
  if (w->stop_after > 0 && w->seen >= w->stop_after)
    return 1;			/* early stop */
  return 0;
}

static int
put (sugg_store_t *st, int kind, const char *parent, const char *name,
     const char *desc)
{
  sugg_entry_t e;
  int r;

  sugg_entry_init (&e);
  if (sugg_entry_set (&e, kind, SUGG_ORIGIN_CURATED, parent, name, desc) != 0)
    return SUGG_STORE_ERR;
  r = sugg_store_insert (st, &e);
  sugg_entry_clear (&e);
  return r;
}

static void
test_store (void)
{
  sugg_store_t *st;
  sugg_entry_t e;
  const sugg_entry_t *f;
  walk_state_t w;
  char buf[32];
  int i;

  printf ("\n-- data store interface (memory backend) --\n");

  st = sugg_store_open (sugg_store_memory (), sugg_db_version_current ());
  CHECK ("store: opens", st != 0);
  CHECK ("store: reports its backend",
	 strcmp (sugg_store_backend (st), "memory") == 0);
  CHECK ("store: starts empty", sugg_store_count (st) == 0);

  CHECK ("store: insert",
	 put (st, SUGG_KIND_COMMAND, 0, "ls", "List directory contents")
	 == SUGG_STORE_OK);
  CHECK ("store: count follows insert", sugg_store_count (st) == 1);
  CHECK ("store: exists finds it",
	 sugg_store_exists (st, SUGG_KIND_COMMAND, 0, "ls") != 0);
  CHECK ("store: exists is false for an absent key",
	 sugg_store_exists (st, SUGG_KIND_COMMAND, 0, "nope") == 0);

  f = sugg_store_lookup (st, SUGG_KIND_COMMAND, 0, "ls");
  CHECK ("store: lookup returns the entry",
	 f != 0 && strcmp (f->desc, "List directory contents") == 0);
  CHECK ("store: lookup misses cleanly",
	 sugg_store_lookup (st, SUGG_KIND_COMMAND, 0, "nope") == 0);

  /* insert refuses a duplicate; update requires one to exist. */
  CHECK ("store: insert refuses a duplicate key",
	 put (st, SUGG_KIND_COMMAND, 0, "ls", "other") == SUGG_STORE_EXISTS);
  CHECK ("store: the refused insert changed nothing",
	 strcmp (sugg_store_lookup (st, SUGG_KIND_COMMAND, 0, "ls")->desc,
		 "List directory contents") == 0);

  sugg_entry_init (&e);
  sugg_entry_set (&e, SUGG_KIND_COMMAND, SUGG_ORIGIN_CURATED, 0, "ls",
		  "List files");
  CHECK ("store: update replaces", sugg_store_update (st, &e) == SUGG_STORE_OK);
  CHECK ("store: update did replace",
	 strcmp (sugg_store_lookup (st, SUGG_KIND_COMMAND, 0, "ls")->desc,
		 "List files") == 0);
  CHECK ("store: update does not add", sugg_store_count (st) == 1);
  sugg_entry_clear (&e);

  sugg_entry_init (&e);
  sugg_entry_set (&e, SUGG_KIND_COMMAND, SUGG_ORIGIN_CURATED, 0, "absent", "x");
  CHECK ("store: update refuses an absent key",
	 sugg_store_update (st, &e) == SUGG_STORE_ABSENT);
  CHECK ("store: put inserts when absent",
	 sugg_store_put (st, &e) == SUGG_STORE_OK);
  CHECK ("store: put replaces when present",
	 sugg_store_put (st, &e) == SUGG_STORE_OK
	 && sugg_store_count (st) == 2);
  sugg_entry_clear (&e);

  CHECK ("store: remove",
	 sugg_store_remove (st, SUGG_KIND_COMMAND, 0, "absent")
	 == SUGG_STORE_OK);
  CHECK ("store: remove refuses an absent key",
	 sugg_store_remove (st, SUGG_KIND_COMMAND, 0, "absent")
	 == SUGG_STORE_ABSENT);
  CHECK ("store: count follows remove", sugg_store_count (st) == 1);

  /* Kind and owner are part of the key, so these three coexist. */
  put (st, SUGG_KIND_OPTION, "ls", "-a", "Show hidden entries");
  put (st, SUGG_KIND_OPTION, "man", "-a", "Show all matching pages");
  put (st, SUGG_KIND_FILE, 0, "ls", "a file that shares a command's name");
  CHECK ("store: same name under different keys coexists",
	 sugg_store_count (st) == 4);
  CHECK ("store: option is keyed by its command",
	 strcmp (sugg_store_lookup (st, SUGG_KIND_OPTION, "ls", "-a")->desc,
		 "Show hidden entries") == 0
	 && strcmp (sugg_store_lookup (st, SUGG_KIND_OPTION, "man", "-a")->desc,
		    "Show all matching pages") == 0);
  CHECK ("store: kind separates a file from a command",
	 sugg_store_lookup (st, SUGG_KIND_FILE, 0, "ls")
	 != sugg_store_lookup (st, SUGG_KIND_COMMAND, 0, "ls"));

  /* Walks. */
  w.seen = 0; w.stop_after = 0;
  CHECK ("store: walk visits everything",
	 sugg_store_walk (st, count_cb, &w) == 4 && w.seen == 4);

  w.seen = 0; w.stop_after = 0;
  CHECK ("store: scoped walk selects one command's options",
	 sugg_store_walk_scope (st, SUGG_KIND_OPTION, "ls", count_cb, &w) == 1
	 && w.seen == 1 && strcmp (w.last, "-a") == 0);

  w.seen = 0; w.stop_after = 0;
  CHECK ("store: scoped walk selects the unowned kinds",
	 sugg_store_walk_scope (st, SUGG_KIND_COMMAND, 0, count_cb, &w) == 1);

  w.seen = 0; w.stop_after = 0;
  CHECK ("store: scoped walk on an unknown owner finds nothing",
	 sugg_store_walk_scope (st, SUGG_KIND_OPTION, "git", count_cb, &w) == 0);

  w.seen = 0; w.stop_after = 2;
  CHECK ("store: a callback can stop the walk early",
	 sugg_store_walk (st, count_cb, &w) == 2);

  CHECK ("store: clear empties but keeps the store open",
	 sugg_store_clear (st) == SUGG_STORE_OK
	 && sugg_store_count (st) == 0
	 && sugg_store_exists (st, SUGG_KIND_COMMAND, 0, "ls") == 0);
  CHECK ("store: usable after clear",
	 put (st, SUGG_KIND_COMMAND, 0, "again", 0) == SUGG_STORE_OK);

  /* Growth: cross the rehash threshold and confirm nothing is lost. */
  sugg_store_clear (st);
  for (i = 0; i < 5000; i++)
    {
      sprintf (buf, "cmd%04d", i);
      put (st, SUGG_KIND_COMMAND, 0, buf, "generated");
    }
  CHECK ("store: holds 5000 entries across rehashes",
	 sugg_store_count (st) == 5000);
  for (i = 0; i < 5000; i++)
    {
      sprintf (buf, "cmd%04d", i);
      if (sugg_store_exists (st, SUGG_KIND_COMMAND, 0, buf) == 0)
	break;
    }
  CHECK ("store: every entry survives rehashing", i == 5000);

  for (i = 0; i < 5000; i += 2)
    {
      sprintf (buf, "cmd%04d", i);
      sugg_store_remove (st, SUGG_KIND_COMMAND, 0, buf);
    }
  CHECK ("store: half removed", sugg_store_count (st) == 2500);
  CHECK ("store: the right half remains",
	 sugg_store_exists (st, SUGG_KIND_COMMAND, 0, "cmd0001") != 0
	 && sugg_store_exists (st, SUGG_KIND_COMMAND, 0, "cmd0000") == 0);

  /* Bad arguments are refused, not dereferenced. */
  CHECK ("store: NULL store is handled",
	 sugg_store_insert (0, &e) == SUGG_STORE_ERR
	 && sugg_store_lookup (0, SUGG_KIND_COMMAND, 0, "x") == 0
	 && sugg_store_count (0) == 0
	 && sugg_store_walk (0, count_cb, 0) == -1);
  CHECK ("store: an invalid entry is refused",
	 sugg_store_insert (st, 0) == SUGG_STORE_ERR);
  CHECK ("store: an empty name is refused",
	 sugg_store_lookup (st, SUGG_KIND_COMMAND, 0, "") == 0);
  CHECK ("store: a NULL callback is refused",
	 sugg_store_walk (st, 0, 0) == -1);
  sugg_store_close (st);
  CHECK ("store: closing frees everything", mem_live == 0);
  sugg_store_close (0);		/* must be safe */
}

/* ---------------------- 3. versioning ----------------------------- */

static void
test_version (void)
{
  sugg_store_t *st;
  unsigned int cur = sugg_db_version_current ();

  printf ("\n-- database versioning --\n");

  CHECK ("version: current is major.minor packed",
	 SUGG_DB_VERSION_MAJOR_OF (cur) == SUGG_DB_VERSION_MAJOR
	 && SUGG_DB_VERSION_MINOR_OF (cur) == SUGG_DB_VERSION_MINOR);
  CHECK ("version: the current schema is accepted",
	 sugg_db_check (SUGG_DB_MAGIC, cur) == SUGG_DB_COMPAT_OK);
  CHECK ("version: a wrong magic forces a rebuild",
	 sugg_db_check (0xdeadbeefu, cur) == SUGG_DB_COMPAT_REBUILD);
  CHECK ("version: an older major forces a rebuild",
	 sugg_db_check (SUGG_DB_MAGIC, SUGG_DB_VERSION_MAKE (0, 9))
	 == SUGG_DB_COMPAT_REBUILD);
  CHECK ("version: a newer major forces a rebuild",
	 sugg_db_check (SUGG_DB_MAGIC, SUGG_DB_VERSION_MAKE (2, 0))
	 == SUGG_DB_COMPAT_REBUILD);
  CHECK ("version: a newer minor forces a rebuild, never a guess",
	 sugg_db_check (SUGG_DB_MAGIC,
			SUGG_DB_VERSION_MAKE (SUGG_DB_VERSION_MAJOR,
					      SUGG_DB_VERSION_MINOR + 1))
	 == SUGG_DB_COMPAT_REBUILD);
  CHECK ("version: compat verdicts have names",
	 strcmp (sugg_db_compat_name (SUGG_DB_COMPAT_OK), "ok") == 0
	 && strcmp (sugg_db_compat_name (SUGG_DB_COMPAT_MIGRATE),
		    "migrate") == 0
	 && strcmp (sugg_db_compat_name (SUGG_DB_COMPAT_REBUILD),
		    "rebuild") == 0
	 && strcmp (sugg_db_compat_name (42), "unknown") == 0);

  /* A store opened at the current schema needs nothing done to it. */
  st = sugg_store_open (sugg_store_memory (), cur);
  CHECK ("version: a current store opens clean",
	 sugg_store_compat (st) == SUGG_DB_COMPAT_OK);
  CHECK ("version: migrating a current store is a no-op",
	 sugg_store_migrate (st) == SUGG_DB_COMPAT_OK);
  sugg_store_close (st);

  /* Data written by a build this one cannot read is discarded, and the
     store comes back usable and stamped with the current schema. */
  st = sugg_store_open (sugg_store_memory (), SUGG_DB_VERSION_MAKE (2, 0));
  CHECK ("version: an incompatible store reports rebuild",
	 sugg_store_compat (st) == SUGG_DB_COMPAT_REBUILD);
  put (st, SUGG_KIND_COMMAND, 0, "stale", "written by an older schema");
  CHECK ("version: migrate discards unreadable data",
	 sugg_store_migrate (st) == SUGG_DB_COMPAT_REBUILD
	 && sugg_store_count (st) == 0);
  CHECK ("version: the store is stamped current afterwards",
	 sugg_store_version (st) == cur
	 && sugg_store_compat (st) == SUGG_DB_COMPAT_OK);
  CHECK ("version: migrating twice does not rebuild again",
	 put (st, SUGG_KIND_COMMAND, 0, "fresh", 0) == SUGG_STORE_OK
	 && sugg_store_migrate (st) == SUGG_DB_COMPAT_OK
	 && sugg_store_count (st) == 1);
  sugg_store_close (st);
  CHECK ("version: no memory leaked", mem_live == 0);
}

/* ---------------------- 4. command database ----------------------- */

static void
test_cmddb (void)
{
  walk_state_t w;

  printf ("\n-- command database --\n");

  CHECK ("cmddb: init", sugg_cmddb_init () == 0);
  CHECK ("cmddb: ready", sugg_cmddb_ready () != 0);
  CHECK ("cmddb: init twice is a no-op", sugg_cmddb_init () == 0);
  CHECK ("cmddb: starts empty", sugg_cmddb_count () == 0);

  CHECK ("cmddb: add man",
	 sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED,
			 0) == SUGG_STORE_OK);
  CHECK ("cmddb: add mkdir",
	 sugg_cmddb_add ("mkdir", "Create directories", SUGG_ORIGIN_CURATED,
			 0) == SUGG_STORE_OK);
  CHECK ("cmddb: add mv",
	 sugg_cmddb_add ("mv", "Move or rename files", SUGG_ORIGIN_CURATED,
			 0) == SUGG_STORE_OK);
  CHECK ("cmddb: count", sugg_cmddb_count () == 3);

  CHECK ("cmddb: man -> Display manual pages",
	 strcmp (sugg_cmddb_description ("man"), "Display manual pages") == 0);
  CHECK ("cmddb: mkdir -> Create directories",
	 strcmp (sugg_cmddb_description ("mkdir"), "Create directories") == 0);
  CHECK ("cmddb: mv -> Move or rename files",
	 strcmp (sugg_cmddb_description ("mv"), "Move or rename files") == 0);

  CHECK ("cmddb: lookup returns a command entry",
	 sugg_cmddb_lookup ("man")->kind == SUGG_KIND_COMMAND);
  CHECK ("cmddb: a stored command has no owner",
	 sugg_cmddb_lookup ("man")->parent == 0);
  CHECK ("cmddb: contains", sugg_cmddb_contains ("mv") != 0);
  CHECK ("cmddb: does not contain an unknown command",
	 sugg_cmddb_contains ("nosuchcommand") == 0);
  CHECK ("cmddb: an unknown command has no description",
	 sugg_cmddb_description ("nosuchcommand") == 0);

  /* A command with nothing known keeps a NULL description rather than
     acquiring invented text. */
  sugg_cmddb_add ("obscure", 0, SUGG_ORIGIN_PATH, 0);
  CHECK ("cmddb: an undescribed command is stored with no description",
	 sugg_cmddb_contains ("obscure") != 0
	 && sugg_cmddb_description ("obscure") == 0);

  /* Re-adding refreshes rather than failing, so a rescan updates. */
  CHECK ("cmddb: re-adding refreshes",
	 sugg_cmddb_add ("mv", "Move or rename files or directories",
			 SUGG_ORIGIN_CURATED, 5) == SUGG_STORE_OK);
  CHECK ("cmddb: the refresh took effect",
	 strcmp (sugg_cmddb_description ("mv"),
		 "Move or rename files or directories") == 0
	 && sugg_cmddb_lookup ("mv")->priority == 5);
  CHECK ("cmddb: refreshing does not duplicate", sugg_cmddb_count () == 4);

  w.seen = 0; w.stop_after = 0;
  CHECK ("cmddb: walk visits every command",
	 sugg_cmddb_walk (count_cb, &w) == 4);

  CHECK ("cmddb: remove", sugg_cmddb_remove ("obscure") == SUGG_STORE_OK);
  CHECK ("cmddb: removed", sugg_cmddb_contains ("obscure") == 0
	 && sugg_cmddb_count () == 3);
  CHECK ("cmddb: a nameless add is refused",
	 sugg_cmddb_add (0, "x", SUGG_ORIGIN_PATH, 0) == SUGG_STORE_ERR
	 && sugg_cmddb_add ("", "x", SUGG_ORIGIN_PATH, 0) == SUGG_STORE_ERR);

  CHECK ("cmddb: clear", sugg_cmddb_clear () == SUGG_STORE_OK
	 && sugg_cmddb_count () == 0);

  sugg_cmddb_shutdown ();
  CHECK ("cmddb: not ready after shutdown", sugg_cmddb_ready () == 0);
  CHECK ("cmddb: calls after shutdown fail cleanly",
	 sugg_cmddb_lookup ("man") == 0
	 && sugg_cmddb_contains ("man") == 0
	 && sugg_cmddb_count () == 0
	 && sugg_cmddb_add ("man", "x", SUGG_ORIGIN_CURATED, 0)
	    == SUGG_STORE_ERR);
  sugg_cmddb_shutdown ();	/* must be safe twice */
  CHECK ("cmddb: no memory leaked", mem_live == 0);
}

/* ---------------------- 5. option database ------------------------ */

static void
test_optdb (void)
{
  walk_state_t w;

  printf ("\n-- option database --\n");

  CHECK ("optdb: init", sugg_optdb_init () == 0);
  CHECK ("optdb: starts empty", sugg_optdb_count () == 0);

  /* man's options, from the brief. */
  CHECK ("optdb: man -a",
	 sugg_optdb_add ("man", "-a", "Display all matching manual pages",
			 SUGG_META_NONE, 0) == SUGG_STORE_OK);
  CHECK ("optdb: man -k",
	 sugg_optdb_add ("man", "-k", "Search manual page names",
			 SUGG_META_TAKES_ARG, 0) == SUGG_STORE_OK);
  CHECK ("optdb: man -w",
	 sugg_optdb_add ("man", "-w", "Show location of manual pages",
			 SUGG_META_NONE, 0) == SUGG_STORE_OK);

  /* A different command with a colliding option name. */
  sugg_optdb_add ("ls", "-a", "Do not ignore entries starting with .",
		  SUGG_META_NONE, 0);
  sugg_optdb_add ("ls", "-l", "Use a long listing format",
		  SUGG_META_NONE, 0);
  sugg_optdb_add ("ls", "--all", "Do not ignore entries starting with .",
		  SUGG_META_NONE, 0);

  CHECK ("optdb: total count", sugg_optdb_count () == 6);

  CHECK ("optdb: man -k -> Search manual page names",
	 strcmp (sugg_optdb_description ("man", "-k"),
		 "Search manual page names") == 0);
  CHECK ("optdb: an option records its command",
	 strcmp (sugg_optdb_lookup ("man", "-k")->parent, "man") == 0);
  CHECK ("optdb: metadata is kept",
	 (sugg_optdb_lookup ("man", "-k")->meta & SUGG_META_TAKES_ARG) != 0);
  CHECK ("optdb: a long option is recognized as one",
	 (sugg_optdb_lookup ("ls", "--all")->meta & SUGG_META_LONG_OPT) != 0
	 && (sugg_optdb_lookup ("ls", "-l")->meta & SUGG_META_LONG_OPT) == 0);

  /* The isolation requirement: -a means different things to man and ls,
     and asking one must never answer with the other's. */
  CHECK ("optdb: -a resolves per command",
	 strcmp (sugg_optdb_description ("man", "-a"),
		 "Display all matching manual pages") == 0
	 && strcmp (sugg_optdb_description ("ls", "-a"),
		    "Do not ignore entries starting with .") == 0);
  CHECK ("optdb: an option of another command is not found",
	 sugg_optdb_contains ("man", "-l") == 0
	 && sugg_optdb_contains ("ls", "-k") == 0);
  CHECK ("optdb: an unknown command has no options",
	 sugg_optdb_contains ("git", "-a") == 0
	 && sugg_optdb_count_command ("git") == 0);

  /* "man -" sees man's options and nothing else. */
  CHECK ("optdb: man has exactly its own three options",
	 sugg_optdb_count_command ("man") == 3);
  CHECK ("optdb: ls has exactly its own three options",
	 sugg_optdb_count_command ("ls") == 3);

  w.seen = 0; w.stop_after = 0;
  CHECK ("optdb: a scoped walk yields one command's options",
	 sugg_optdb_walk_command ("man", count_cb, &w) == 3 && w.seen == 3);

  w.seen = 0; w.stop_after = 0;
  CHECK ("optdb: a global walk yields every option",
	 sugg_optdb_walk (count_cb, &w) == 6);

  CHECK ("optdb: remove one option",
	 sugg_optdb_remove ("man", "-w") == SUGG_STORE_OK
	 && sugg_optdb_count_command ("man") == 2
	 && sugg_optdb_count_command ("ls") == 3);
  CHECK ("optdb: removing another command's option is refused",
	 sugg_optdb_remove ("man", "-l") == SUGG_STORE_ABSENT);

  /* Refreshing one command's options must not disturb another's. */
  CHECK ("optdb: remove a whole command's options",
	 sugg_optdb_remove_command ("man") == 2);
  CHECK ("optdb: only that command was affected",
	 sugg_optdb_count_command ("man") == 0
	 && sugg_optdb_count_command ("ls") == 3
	 && sugg_optdb_count () == 3);
  CHECK ("optdb: removing an unknown command's options is harmless",
	 sugg_optdb_remove_command ("git") == 0
	 && sugg_optdb_count () == 3);

  CHECK ("optdb: an option with no command is refused",
	 sugg_optdb_add (0, "-a", "x", SUGG_META_NONE, 0) == SUGG_STORE_ERR
	 && sugg_optdb_add ("", "-a", "x", SUGG_META_NONE, 0)
	    == SUGG_STORE_ERR);
  CHECK ("optdb: a nameless option is refused",
	 sugg_optdb_add ("man", 0, "x", SUGG_META_NONE, 0) == SUGG_STORE_ERR
	 && sugg_optdb_add ("man", "", "x", SUGG_META_NONE, 0)
	    == SUGG_STORE_ERR);
  CHECK ("optdb: a lookup with no command is refused",
	 sugg_optdb_lookup (0, "-a") == 0);

  sugg_optdb_shutdown ();
  CHECK ("optdb: no memory leaked", mem_live == 0);
}

/* ---- the two databases are independent of one another ------------- */

static void
test_separation (void)
{
  printf ("\n-- command and option databases are separate --\n");

  sugg_cmddb_init ();
  sugg_optdb_init ();

  sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED, 0);
  sugg_optdb_add ("man", "-k", "Search manual page names", SUGG_META_NONE, 0);

  CHECK ("separation: counts are independent",
	 sugg_cmddb_count () == 1 && sugg_optdb_count () == 1);
  CHECK ("separation: an option is not a command",
	 sugg_cmddb_contains ("-k") == 0);
  CHECK ("separation: a command is not an option",
	 sugg_optdb_contains ("man", "man") == 0);
  CHECK ("separation: clearing one leaves the other",
	 sugg_cmddb_clear () == SUGG_STORE_OK
	 && sugg_cmddb_count () == 0 && sugg_optdb_count () == 1);

  sugg_cmddb_shutdown ();
  CHECK ("separation: shutting one down leaves the other",
	 sugg_optdb_ready () != 0 && sugg_optdb_count () == 1);
  sugg_optdb_shutdown ();
  CHECK ("separation: no memory leaked", mem_live == 0);
}

int
main (void)
{
  printf ("Bash IntelliSense data layer tests\n");

  test_model ();
  test_store ();
  test_version ();
  test_cmddb ();
  test_optdb ();
  test_separation ();

  printf ("\n%d passed, %d failed\n", t_pass, t_fail);
  if (mem_live != 0)
    printf ("LEAK  %lu bytes still live\n", (unsigned long) mem_live);
  return (t_fail || mem_live) ? 1 : 0;
}
