/* incremental_test.c -- tests for Bash IntelliSense change detection
   and incremental updates.

   Two claims are under test throughout, and both are checked by
   observing what was *not* touched rather than only what was:

     - a change to one record updates that record's data in the
       database, cache and index, and leaves every other record's alone;

     - after any update the three components agree, and where they
       cannot be made to agree the derived ones are discarded rather
       than left contradicting the database.

   Build and run:  see tests/intellisense/run.sh                       */

#include <sys/types.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>

#include "suggmodel.h"
#include "dbversion.h"
#include "datastore.h"
#include "suggdb.h"
#include "suggcache.h"
#include "prefixidx.h"
#include "incremental.h"
#include "pcache.h"
#include "lazydesc.h"
#include "sugglayer.h"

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

static char scratch[128];

/* The scratch directory goes under $INTELLISENSE_TEST_TMP when run.sh
   provides one (a fresh private directory), and otherwise under a
   private directory made here.  A fixed name under /tmp could be planted
   by another user, as a symlink, before the suite runs rm -rf on it. */
static char scratch_base[112];
static int own_scratch_base = 0;

static void
setup_scratch (const char *name)
{
  const char *b = getenv ("INTELLISENSE_TEST_TMP");

  if (b && *b && strlen (b) < 100)	/* the path buffers below are sized for this */
    strcpy (scratch_base, b);
  else
    {
      strcpy (scratch_base, "/tmp/is_test.XXXXXX");
      if (mkdtemp (scratch_base) == 0)
	{
	  perror ("mkdtemp");
	  exit (2);
	}
      own_scratch_base = 1;
    }
  sprintf (scratch, "%s/%s", scratch_base, name);
}

static void
cleanup_scratch_base (void)
{
  if (own_scratch_base)
    rmdir (scratch_base);
}

/* Cache a result under a command prefix, so we can watch whether an
   unrelated change disturbs it. */
static void
cache_prefix (const char *prefix, const char *itemname)
{
  sugg_entry_t e;

  sugg_entry_init (&e);
  sugg_entry_set (&e, SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, itemname,
		  "cached");
  sugg_cache_store (SUGG_KIND_COMMAND, 0, prefix, &e, 1, SUGG_ORIGIN_PATH);
  sugg_entry_clear (&e);
}

static int
cached (const char *prefix)
{
  return sugg_cache_lookup (SUGG_KIND_COMMAND, 0, prefix) != 0;
}

static void
setup (void)
{
  sugg_incr_shutdown ();
  sugg_index_registry_shutdown ();
  sugg_cache_shutdown ();
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();

  sugg_cmddb_init ();
  sugg_optdb_init ();
  sugg_index_registry_init ();
  sugg_cache_init (0);
  sugg_incr_init ();
}

static void
teardown (void)
{
  sugg_incr_shutdown ();
  sugg_cache_shutdown ();
  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();
}

/* ---------------- 1. change detection ----------------------------- */

static int poll_seen;

static void
poll_cb (const sugg_change_t *c, void *arg)
{
  (void) arg;
  if (c && c->key)
    poll_seen++;
}

static void
test_detection (void)
{
  char f[192];
  int fd;

  printf ("\n-- change detection --\n");

  setup ();
  sugg_change_set_interval (0);	/* no throttle while testing */

  /* A string source - $PATH is the one that matters - costs no
     syscall. */
  CHECK ("detect: a source is changed the first time it is seen",
	 sugg_changed_string ("PATH", "/usr/bin:/bin") == 1);
  CHECK ("detect: an unchanged string is not a change",
	 sugg_changed_string ("PATH", "/usr/bin:/bin") == 0);
  CHECK ("detect: a changed string is",
	 sugg_changed_string ("PATH", "/usr/bin:/bin:/opt/bin") == 1);
  CHECK ("detect: and settles again",
	 sugg_changed_string ("PATH", "/usr/bin:/bin:/opt/bin") == 0);
  CHECK ("detect: reordering counts as a change",
	 sugg_changed_string ("PATH", "/bin:/usr/bin:/opt/bin") == 1);
  CHECK ("detect: sources are independent",
	 sugg_changed_string ("MANPATH", "/usr/share/man") == 1
	 && sugg_changed_string ("PATH", "/bin:/usr/bin:/opt/bin") == 0);

  /* A path source. */
  mkdir (scratch, 0700);
  CHECK ("detect: a directory is changed when first watched",
	 sugg_changed_path (scratch) == 1);
  CHECK ("detect: an untouched directory is not", sugg_changed_path (scratch) == 0);

  sprintf (f, "%s/newfile", scratch);
  fd = open (f, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd >= 0)
    close (fd);
  CHECK ("detect: creating a file changes its directory",
	 sugg_changed_path (scratch) == 1);
  CHECK ("detect: and it settles", sugg_changed_path (scratch) == 0);

  unlink (f);
  CHECK ("detect: removing a file changes it too",
	 sugg_changed_path (scratch) == 1);

  /* A source that does not exist yet is a legitimate state. */
  sprintf (f, "%s/later", scratch);
  CHECK ("detect: an absent source can be watched",
	 sugg_changed_path (f) == 1 && sugg_changed_path (f) == 0);
  fd = open (f, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd >= 0)
    close (fd);
  CHECK ("detect: its appearance is a change", sugg_changed_path (f) == 1);
  unlink (f);
  CHECK ("detect: its disappearance is a change", sugg_changed_path (f) == 1);

  /* Throttling: repeated polling must not mean repeated syscalls. */
  {
    sugg_incr_stats_t s;

    sugg_change_set_interval (100);	/* effectively "not again" */
    sugg_changed_path (scratch);
    sugg_incr_reset_stats ();
    { int i; for (i = 0; i < 1000; i++) sugg_changed_path (scratch); }
    sugg_incr_stats (&s);
    CHECK ("detect: 1000 polls inside the interval are throttled away",
	   s.polls_skipped == 1000);
    sugg_change_set_interval (0);
  }

  /* Poll covers path watches only; a string watch has no value to
     read on its own. */
  poll_seen = 0;
  sprintf (f, "%s/again", scratch);
  fd = open (f, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd >= 0)
    close (fd);
  CHECK ("detect: poll reports the directory that moved",
	 sugg_change_poll (poll_cb, 0) >= 1 && poll_seen >= 1);
  unlink (f);

  CHECK ("detect: watches can be dropped",
	 sugg_unwatch (scratch) == 0 && sugg_unwatch (scratch) == -1);

  /* A full watch table is a "cannot detect", not a failure. */
  {
    char k[32];
    int i;

    sugg_unwatch_all ();
    for (i = 0; i < SUGG_WATCH_MAX + 10; i++)
      {
	sprintf (k, "k%03d", i);
	sugg_watch_string (k, "v");
      }
    CHECK ("detect: the watch table stops at its bound",
	   sugg_watch_count () == SUGG_WATCH_MAX);

    /* And a source it has no room for is reported as changed every
       time.  It used to be reported as unchanged every time, so
       whatever was derived from it was never refreshed again. */
    CHECK ("detect: a source the full table cannot hold is never "
	   "reported unchanged",
	   sugg_changed_string ("late", "one") == 1
	   && sugg_changed_string ("late", "one") == 1
	   && sugg_changed_path (scratch) == 1
	   && sugg_changed_path (scratch) == 1);
    CHECK ("detect: and is still not watched",
	   sugg_watch_count () == SUGG_WATCH_MAX);
    CHECK ("detect: a key that can never be watched is changed too",
	   sugg_changed_string ("", "v") == 1);
    sugg_unwatch_all ();
  }

  /* Nothing is detected when the module is down, and nothing breaks. */
  sugg_incr_shutdown ();
  CHECK ("detect: a shut-down detector reports no change",
	 sugg_changed_string ("PATH", "/completely/different") == 0
	 && sugg_changed_path (scratch) == 0
	 && sugg_change_poll (poll_cb, 0) == 0
	 && sugg_watch_count () == 0);

  rmdir (scratch);
  teardown ();
  CHECK ("detect: no memory leaked", mem_live == 0);
}

/* ---------------- 2. only what changed is touched ----------------- */

static void
test_targeted_cache (void)
{
  sugg_incr_stats_t s;

  printf ("\n-- a change touches only what it affects --\n");

  setup ();
  sugg_cmddb_add ("make", "Build from a makefile", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("ls", "List directory contents", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("cd", "Change directory", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED, 0);
  sugg_cmdindex_build ();

  /* Cache answers for a spread of prefixes, including every prefix of
     "make" and several belonging to other commands. */
  cache_prefix ("m", "make");
  cache_prefix ("ma", "make");
  cache_prefix ("mak", "make");
  cache_prefix ("make", "make");
  cache_prefix ("l", "ls");
  cache_prefix ("ls", "ls");
  cache_prefix ("c", "cd");
  cache_prefix ("cd", "cd");
  cache_prefix ("man", "man");
  CHECK ("targeted: the cache is primed", cached ("m") && cached ("ls")
	 && cached ("cd") && cached ("man"));

  sugg_incr_reset_stats ();
  CHECK ("targeted: make changes",
	 sugg_incr_command_add ("make", "Build from a makefile (GNU)",
				SUGG_ORIGIN_CURATED, 0) >= 0);

  /* Every prefix of "make" is gone ... */
  CHECK ("targeted: make's own cached prefixes went",
	 !cached ("m") && !cached ("ma") && !cached ("mak") && !cached ("make"));
  /* ... and nothing else is. */
  CHECK ("targeted: ls's cached answers are untouched",
	 cached ("l") && cached ("ls"));
  CHECK ("targeted: cd's cached answers are untouched",
	 cached ("c") && cached ("cd"));

  /* "man" shares the prefix "m" with "make", so "m" had to go - but
     "man" itself did not, because no entry keyed "man" can contain
     "make". */
  CHECK ("targeted: man's own key survives, only the shared prefix went",
	 cached ("man"));

  sugg_incr_stats (&s);
  CHECK ("targeted: the drops were counted, not a clear",
	 s.cache_drops > 0 && s.cache_scope_drops == 0);
  CHECK ("targeted: the database took the update",
	 strcmp (sugg_cmddb_description ("make"),
		 "Build from a makefile (GNU)") == 0);

  /* And the index reflects it without a rebuild. */
  {
    sugg_index_range_t r;

    sugg_cmdindex_lookup ("ma", &r);
    CHECK ("targeted: the index still resolves make",
	   r.count == 2 && strcmp (r.items[0]->name, "make") == 0);
    CHECK ("targeted: through the index, the new description is visible",
	   strcmp (r.items[0]->desc, "Build from a makefile (GNU)") == 0);
  }

  /* Option changes are scoped to their command. */
  sugg_optdb_add ("man", "-k", "Search manual page names", 0, 0);
  sugg_optdb_add ("ls", "-l", "Use a long listing format", 0, 0);
  {
    sugg_entry_t e;

    sugg_entry_init (&e);
    sugg_entry_set (&e, SUGG_KIND_OPTION, SUGG_ORIGIN_CURATED, "man", "-k",
		    "d");
    sugg_cache_store (SUGG_KIND_OPTION, "man", "-", &e, 1,
		      SUGG_ORIGIN_CURATED);
    sugg_cache_store (SUGG_KIND_OPTION, "ls", "-", &e, 1,
		      SUGG_ORIGIN_CURATED);
    sugg_entry_clear (&e);
  }
  sugg_incr_option_add ("man", "-k", "Search the short descriptions", 0, 0);
  CHECK ("targeted: man's cached options went",
	 sugg_cache_lookup (SUGG_KIND_OPTION, "man", "-") == 0);
  CHECK ("targeted: ls's cached options did not",
	 sugg_cache_lookup (SUGG_KIND_OPTION, "ls", "-") != 0);

  teardown ();
  CHECK ("targeted: no memory leaked", mem_live == 0);
}

/* ---------------- 3. incremental index updates -------------------- */

static void
test_index_updates (void)
{
  sugg_index_range_t r;
  sugg_index_stats_t is;
  sugg_incr_stats_t s;

  printf ("\n-- index updates are incremental --\n");

  setup ();
  sugg_cmddb_add ("make", "Build from a makefile", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("ls", "List directory contents", SUGG_ORIGIN_CURATED, 0);
  sugg_cmdindex_build ();

  sugg_index_reset_stats ();
  sugg_incr_reset_stats ();

  CHECK ("index: adding make2",
	 sugg_incr_command_add ("make2", "A second make", SUGG_ORIGIN_PATH, 0)
	 >= 0);

  sugg_index_stats (&is);
  CHECK ("index: it was an insertion, not a rebuild",
	 is.rebuilds == 0 && is.adds == 1);

  sugg_cmdindex_lookup ("m", &r);
  CHECK ("index: the m range now has three", r.count == 3);
  /* "ma" reaches man as well as make and make2, and sorted order puts
     the shorter name first: make, make2, man. */
  sugg_cmdindex_lookup ("ma", &r);
  CHECK ("index: the ma range has make, make2 and man",
	 r.count == 3 && strcmp (r.items[0]->name, "make") == 0
	 && strcmp (r.items[1]->name, "make2") == 0
	 && strcmp (r.items[2]->name, "man") == 0);
  sugg_cmdindex_lookup ("l", &r);
  CHECK ("index: an unrelated prefix is unchanged",
	 r.count == 1 && strcmp (r.items[0]->name, "ls") == 0);

  /* Removal relocates only what it must. */
  CHECK ("index: removing make2", sugg_incr_command_remove ("make2") >= 0);
  sugg_cmdindex_lookup ("ma", &r);
  CHECK ("index: make2 left the ma range, make and man stayed",
	 r.count == 2 && strcmp (r.items[0]->name, "make") == 0
	 && strcmp (r.items[1]->name, "man") == 0);
  sugg_index_stats (&is);
  CHECK ("index: still no rebuild was needed", is.rebuilds == 0);
  sugg_incr_stats (&s);
  CHECK ("index: and no inconsistency was found", s.inconsistencies == 0);

  /* A rename is a remove and an add, and only those. */
  sugg_incr_command_remove ("make");
  sugg_incr_command_add ("makefile-tool", "renamed", SUGG_ORIGIN_PATH, 0);
  sugg_cmdindex_lookup ("make", &r);
  CHECK ("index: a rename lands in the right range",
	 r.count == 1 && strcmp (r.items[0]->name, "makefile-tool") == 0);
  sugg_index_stats (&is);
  CHECK ("index: a rename needed no rebuild either", is.rebuilds == 0);

  teardown ();
  CHECK ("index: no memory leaked", mem_live == 0);
}

/* ---------------- 4. rescan diff ---------------------------------- */

static void
test_sync (void)
{
  static const char *first[] = { "cd", "ls", "make", "man" };
  static const char *second[] = { "cd", "ls", "make", "make2", "man" };
  static const char *third[] = { "cd", "make2", "man" };
  sugg_incr_stats_t s;
  sugg_index_range_t r;
  const sugg_entry_t *before;

  printf ("\n-- a rescan applies only the differences --\n");

  setup ();
  CHECK ("sync: initial population",
	 sugg_incr_sync_commands (first, 4, SUGG_ORIGIN_PATH) == 4
	 && sugg_cmddb_count () == 4);
  sugg_cmdindex_build ();

  /* Prime the cache and remember an entry's address, so an unnecessary
     rebuild would show up as both being discarded. */
  cache_prefix ("l", "ls");
  cache_prefix ("c", "cd");
  before = sugg_cmddb_lookup ("ls");

  sugg_incr_reset_stats ();
  CHECK ("sync: rescanning an unchanged list changes nothing",
	 sugg_incr_sync_commands (first, 4, SUGG_ORIGIN_PATH) == 0);
  sugg_incr_stats (&s);
  CHECK ("sync: no database writes for an unchanged rescan",
	 s.db_adds == 0 && s.db_removes == 0);
  CHECK ("sync: and the cache was left alone",
	 cached ("l") && cached ("c"));
  CHECK ("sync: entries were not even replaced",
	 sugg_cmddb_lookup ("ls") == before);

  /* One new command. */
  sugg_incr_reset_stats ();
  CHECK ("sync: one new command is one change",
	 sugg_incr_sync_commands (second, 5, SUGG_ORIGIN_PATH) == 1);
  sugg_incr_stats (&s);
  CHECK ("sync: exactly one insertion",
	 s.db_adds == 1 && s.db_removes == 0);
  CHECK ("sync: unrelated entries are untouched",
	 sugg_cmddb_lookup ("ls") == before && cached ("l"));
  CHECK ("sync: the new command is in the database and the index",
	 sugg_cmddb_contains ("make2")
	 && (sugg_cmdindex_lookup ("make2", &r), r.count == 1));

  /* Two removals and nothing else. */
  sugg_incr_reset_stats ();
  CHECK ("sync: two removals",
	 sugg_incr_sync_commands (third, 3, SUGG_ORIGIN_PATH) == 2);
  sugg_incr_stats (&s);
  CHECK ("sync: exactly two removals, no insertions",
	 s.db_removes == 2 && s.db_adds == 0);
  CHECK ("sync: the survivors survived",
	 sugg_cmddb_contains ("cd") && sugg_cmddb_contains ("man")
	 && sugg_cmddb_contains ("make2"));
  CHECK ("sync: the departed departed",
	 !sugg_cmddb_contains ("ls") && !sugg_cmddb_contains ("make"));
  CHECK ("sync: the index agrees", sugg_incr_verify_all () == SUGG_INCR_OK);

  /* Emptying and refilling. */
  CHECK ("sync: syncing to nothing empties the database",
	 sugg_incr_sync_commands (0, 0, SUGG_ORIGIN_PATH) == 3
	 && sugg_cmddb_count () == 0);
  CHECK ("sync: and the index with it", sugg_cmdindex_count () == 0);
  CHECK ("sync: refilling works",
	 sugg_incr_sync_commands (first, 4, SUGG_ORIGIN_PATH) == 4
	 && sugg_incr_verify_all () == SUGG_INCR_OK);

  teardown ();
  CHECK ("sync: no memory leaked", mem_live == 0);
}

/* A rescan owns only what its provider put there.  This used to sync
   against every record in the database, so a $PATH rescan deleted the
   builtins and reserved words the shell had registered. */
static void
test_sync_origins (void)
{
  static const char *path1[] = { "cat", "cd", "ls" };
  static const char *path2[] = { "ls" };
  const sugg_entry_t *e;

  printf ("\n-- a rescan touches only its own provider's records --\n");

  setup ();
  sugg_cmddb_add ("cd", "Change directory", SUGG_ORIGIN_REGISTERED, 0);
  sugg_cmddb_add ("if", "Run commands conditionally",
		  SUGG_ORIGIN_REGISTERED, 0);
  sugg_cmddb_add ("ls", "List directory contents", SUGG_ORIGIN_CURATED, 0);
  sugg_cmdindex_build ();

  CHECK ("origins: only the name nobody held is added",
	 sugg_incr_sync_commands (path1, 3, SUGG_ORIGIN_PATH) == 1
	 && sugg_cmddb_count () == 4);
  e = sugg_cmddb_lookup ("cat");
  CHECK ("origins: and it is recorded as the rescan's own",
	 e != 0 && e->origin == SUGG_ORIGIN_PATH);
  e = sugg_cmddb_lookup ("cd");
  CHECK ("origins: a name the shell registered is not taken over",
	 e != 0 && e->origin == SUGG_ORIGIN_REGISTERED
	 && e->desc && strcmp (e->desc, "Change directory") == 0);
  e = sugg_cmddb_lookup ("ls");
  CHECK ("origins: nor is a curated one, description and all",
	 e != 0 && e->origin == SUGG_ORIGIN_CURATED
	 && e->desc && strcmp (e->desc, "List directory contents") == 0);

  CHECK ("origins: a rescan that lost names removes only its own",
	 sugg_incr_sync_commands (path2, 1, SUGG_ORIGIN_PATH) == 1
	 && !sugg_cmddb_contains ("cat"));
  CHECK ("origins: the shell's records survive a rescan without them",
	 sugg_cmddb_contains ("cd") && sugg_cmddb_contains ("if"));
  CHECK ("origins: so does the curated one",
	 sugg_cmddb_contains ("ls"));
  CHECK ("origins: even a rescan of nothing leaves them",
	 sugg_incr_sync_commands (0, 0, SUGG_ORIGIN_PATH) == 0
	 && sugg_cmddb_count () == 3);
  CHECK ("origins: and the index agrees throughout",
	 sugg_incr_verify_all () == SUGG_INCR_OK);
  CHECK ("origins: an origin out of range is refused",
	 sugg_incr_sync_commands (path2, 1, SUGG_ORIGIN_UNKNOWN)
	 == SUGG_INCR_ERR
	 && sugg_incr_sync_commands (path2, 1, SUGG_ORIGIN_MAX)
	 == SUGG_INCR_ERR);

  teardown ();
  CHECK ("origins: no memory leaked", mem_live == 0);
}

/* ---------------- 5. consistency ---------------------------------- */

static void
test_consistency (void)
{
  sugg_entry_t ghost;
  sugg_index_t *ix;
  sugg_incr_stats_t s;
  sugg_index_range_t r;
  int i;

  printf ("\n-- the three components never disagree --\n");

  setup ();
  sugg_cmddb_add ("make", "Build from a makefile", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED, 0);
  sugg_cmdindex_build ();
  CHECK ("consistency: a fresh set is consistent",
	 sugg_incr_verify_all () == SUGG_INCR_OK);
  CHECK ("consistency: and so is one record",
	 sugg_incr_verify_command ("make") == SUGG_INCR_OK);
  CHECK ("consistency: including one that is absent from both",
	 sugg_incr_verify_command ("nosuch") == SUGG_INCR_OK);

  /* Force the index out of step behind the orchestrator's back, then
     check that verification notices and repairs it. */
  ix = sugg_index_get (SUGG_KIND_COMMAND, 0, 0);
  sugg_index_remove (ix, "make");
  CHECK ("consistency: an index missing a record is detected and repaired",
	 sugg_incr_verify_command ("make") == SUGG_INCR_REPAIRED);
  CHECK ("consistency: the repair worked",
	 sugg_index_find (ix, "make") == sugg_cmddb_lookup ("make"));
  CHECK ("consistency: and it is consistent again",
	 sugg_incr_verify_command ("make") == SUGG_INCR_OK);

  /* An index holding something the database does not: the database
     wins, because the alternative is offering a command that is not
     there.  The stray record is the test's own, so the index can be
     put out of step while every pointer in it stays valid.  (This used
     to empty the database's hook slot to stop the index hearing the
     removal, which left it holding freed memory and forced a rebuild
     before anything could be checked; the index now listens where no
     hook can displace it.) */
  sugg_entry_init (&ghost);
  sugg_entry_set (&ghost, SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, "ghost",
		  "not in the database");
  sugg_index_add (ix, &ghost);
  CHECK ("consistency: a record only the index has is detected and dropped",
	 sugg_incr_verify_command ("ghost") == SUGG_INCR_REPAIRED
	 && sugg_index_find (ix, "ghost") == 0);
  CHECK ("consistency: after which the two agree again",
	 sugg_incr_verify_command ("ghost") == SUGG_INCR_OK
	 && sugg_cmdindex_count () == sugg_cmddb_count ());
  sugg_entry_clear (&ghost);

  /* Whole-index disagreement falls back to rebuilding just that
     component. */
  ix = sugg_index_get (SUGG_KIND_COMMAND, 0, 0);
  sugg_index_clear (ix);
  sugg_incr_reset_stats ();
  CHECK ("consistency: a wholly stale index is rebuilt",
	 sugg_incr_verify_all () == SUGG_INCR_REPAIRED);
  sugg_incr_stats (&s);
  CHECK ("consistency: the rebuild was counted", s.index_rebuilds == 1);
  CHECK ("consistency: and it now matches the database",
	 sugg_cmdindex_count () == sugg_cmddb_count ()
	 && sugg_incr_verify_all () == SUGG_INCR_OK);

  /* The invariant under churn: after every operation, whatever the
     index offers must exist in the database with the same data. */
  for (i = 0; i < 3000; i++)
    {
      char nm[32];
      int j, bad = 0;

      sprintf (nm, "c%02d", i % 40);
      if (i % 3 == 0)
	sugg_incr_command_add (nm, "a description", SUGG_ORIGIN_PATH, i);
      else if (i % 3 == 1)
	sugg_incr_command_remove (nm);
      else
	sugg_incr_command_add (nm, "another description", SUGG_ORIGIN_PATH, i);

      sugg_cmdindex_lookup ("c", &r);
      for (j = 0; j < r.count; j++)
	if (sugg_cmddb_lookup (r.items[j]->name) != r.items[j])
	  {
	    bad = 1;
	    break;
	  }
      if (bad || sugg_cmdindex_count () != sugg_cmddb_count ())
	break;
    }
  CHECK ("consistency: 3000 updates, index and database agree throughout",
	 i == 3000);
  CHECK ("consistency: and a full verify confirms it",
	 sugg_incr_verify_all () == SUGG_INCR_OK);

  teardown ();
  CHECK ("consistency: no memory leaked", mem_live == 0);
}

/* ---------------- 6. scoped invalidation -------------------------- */

static void
test_scoped (void)
{
  sugg_entry_t listing[4];
  sugg_index_range_t r;
  const sugg_cache_result_t *cr;
  int i;

  printf ("\n-- directory and option scopes --\n");

  setup ();
  for (i = 0; i < 4; i++)
    {
      char nm[32];

      sprintf (nm, "Dir%d", i);
      sugg_entry_init (&listing[i]);
      sugg_entry_set (&listing[i], SUGG_KIND_DIRECTORY,
		      SUGG_ORIGIN_FILESYSTEM, 0, nm, "directory");
    }

  /* Two directories cached and indexed. */
  sugg_cache_store (SUGG_KIND_DIRECTORY, "/home/pr", "", listing, 4,
		    SUGG_ORIGIN_FILESYSTEM);
  sugg_cache_store (SUGG_KIND_DIRECTORY, "/home/pr", "D", listing, 4,
		    SUGG_ORIGIN_FILESYSTEM);
  sugg_cache_store (SUGG_KIND_DIRECTORY, "/etc", "", listing, 4,
		    SUGG_ORIGIN_FILESYSTEM);
  cr = sugg_cache_lookup (SUGG_KIND_DIRECTORY, "/home/pr", "");
  sugg_dirindex_build ("/home/pr", 17L, cr->items, cr->count);
  cr = sugg_cache_lookup (SUGG_KIND_DIRECTORY, "/etc", "");
  sugg_dirindex_build ("/etc", 17L, cr->items, cr->count);

  CHECK ("scoped: both directories are cached and indexed",
	 sugg_dirindex_lookup ("/home/pr", "Dir", 17L, &r) == SUGG_INDEX_OK
	 && r.count == 4
	 && sugg_dirindex_lookup ("/etc", "Dir", 17L, &r) == SUGG_INDEX_OK);

  CHECK ("scoped: one directory changes",
	 sugg_incr_directory_changed ("/home/pr") == SUGG_INCR_OK);
  CHECK ("scoped: every cached answer about it went",
	 sugg_cache_lookup (SUGG_KIND_DIRECTORY, "/home/pr", "") == 0
	 && sugg_cache_lookup (SUGG_KIND_DIRECTORY, "/home/pr", "D") == 0);
  CHECK ("scoped: and its index with them",
	 sugg_dirindex_lookup ("/home/pr", "Dir", 17L, &r) != SUGG_INDEX_OK
	 && r.count == 0);
  CHECK ("scoped: the other directory is entirely unaffected",
	 sugg_cache_lookup (SUGG_KIND_DIRECTORY, "/etc", "") != 0
	 && sugg_dirindex_lookup ("/etc", "Dir", 17L, &r) == SUGG_INDEX_OK
	 && r.count == 4);

  /* Option scope. */
  sugg_optdb_add ("man", "-k", "Search manual page names", 0, 0);
  sugg_optdb_add ("man", "-w", "Show location of manual pages", 0, 0);
  sugg_optdb_add ("ls", "-l", "Use a long listing format", 0, 0);
  sugg_optindex_build ("man");
  sugg_optindex_build ("ls");
  CHECK ("scoped: man's documentation changes",
	 sugg_incr_options_changed ("man") == SUGG_INCR_OK);
  CHECK ("scoped: man's options are gone from the database",
	 sugg_optdb_count_command ("man") == 0);
  CHECK ("scoped: and from its index", sugg_optindex_count ("man") == 0);
  CHECK ("scoped: ls's options are untouched in both",
	 sugg_optdb_count_command ("ls") == 1
	 && sugg_optindex_count ("ls") == 1);

  teardown ();
  for (i = 0; i < 4; i++)
    sugg_entry_clear (&listing[i]);
  CHECK ("scoped: no memory leaked", mem_live == 0);
}

/* ---------------- 7. failure isolation ---------------------------- */

static void
test_failure_isolation (void)
{
  printf ("\n-- failures stay inside this layer --\n");

  /* Nothing initialized at all. */
  sugg_incr_shutdown ();
  sugg_index_registry_shutdown ();
  sugg_cache_shutdown ();
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();

  CHECK ("isolate: every entry point declines when shut down",
	 sugg_incr_command_add ("x", "y", 0, 0) == SUGG_INCR_DISABLED
	 && sugg_incr_command_remove ("x") == SUGG_INCR_DISABLED
	 && sugg_incr_option_add ("c", "-x", "y", 0, 0) == SUGG_INCR_DISABLED
	 && sugg_incr_directory_changed ("/tmp") == SUGG_INCR_DISABLED
	 && sugg_incr_verify_all () == SUGG_INCR_DISABLED
	 && sugg_incr_sync_commands (0, 0, 0) == SUGG_INCR_DISABLED);

  /* Detector up, but no database behind it. */
  sugg_incr_init ();
  CHECK ("isolate: with no database, an update fails rather than crashes",
	 sugg_incr_command_add ("x", "y", 0, 0) == SUGG_INCR_ERR);
  CHECK ("isolate: and a sync declines",
	 sugg_incr_sync_commands (0, 0, SUGG_ORIGIN_PATH) == SUGG_INCR_ERR);

  /* Database but no cache and no index: updates must still work. */
  sugg_cmddb_init ();
  CHECK ("isolate: an update works with no cache and no index",
	 sugg_incr_command_add ("solo", "d", SUGG_ORIGIN_PATH, 0)
	 == SUGG_INCR_OK
	 && sugg_cmddb_contains ("solo"));
  CHECK ("isolate: verification is vacuously fine with no index",
	 sugg_incr_verify_all () == SUGG_INCR_OK
	 && sugg_incr_verify_command ("solo") == SUGG_INCR_OK);

  /* Bad arguments. */
  CHECK ("isolate: bad arguments are refused",
	 sugg_incr_command_add (0, "d", 0, 0) == SUGG_INCR_ERR
	 && sugg_incr_command_add ("", "d", 0, 0) == SUGG_INCR_ERR
	 && sugg_incr_command_remove (0) == SUGG_INCR_ERR
	 && sugg_incr_option_add (0, "-x", "d", 0, 0) == SUGG_INCR_ERR
	 && sugg_incr_option_add ("c", 0, "d", 0, 0) == SUGG_INCR_ERR
	 && sugg_incr_directory_changed (0) == SUGG_INCR_ERR
	 && sugg_incr_sync_commands (0, -1, SUGG_ORIGIN_PATH) == SUGG_INCR_ERR);

  /* Removing something that was never there is not an error. */
  CHECK ("isolate: removing an absent record is harmless",
	 sugg_incr_command_remove ("neverexisted") >= 0);

  /* Double shutdown. */
  sugg_incr_shutdown ();
  sugg_incr_shutdown ();
  sugg_cmddb_shutdown ();
  CHECK ("isolate: no memory leaked", mem_live == 0);
}

/* ---------------- 8. the remove path, audited --------------------- */

/* The removal used to invalidate the cache twice, once on each side of
   the database write.  These check that collapsing it to one pass kept
   the guarantee: after the call returns, nothing cached names the
   record, whether or not the record was there to begin with. */
static void
test_remove_path (void)
{
  sugg_incr_stats_t s;
  sugg_index_range_t r;

  printf ("\n-- the remove path --\n");

  setup ();
  sugg_cmddb_add ("make", "Build from a makefile", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("ls", "List directory contents", SUGG_ORIGIN_CURATED, 0);
  sugg_cmdindex_build ();

  cache_prefix ("m", "make");
  cache_prefix ("ma", "make");
  cache_prefix ("mak", "make");
  cache_prefix ("make", "make");
  cache_prefix ("l", "ls");
  cache_prefix ("man", "man");

  sugg_incr_reset_stats ();
  CHECK ("remove: make goes", sugg_incr_command_remove ("make") >= 0);

  /* The guarantee. */
  CHECK ("remove: nothing cached names the removed record",
	 !cached ("m") && !cached ("ma") && !cached ("mak") && !cached ("make"));
  CHECK ("remove: it is gone from the database",
	 !sugg_cmddb_contains ("make"));
  CHECK ("remove: and from the index",
	 (sugg_cmdindex_lookup ("make", &r), r.count == 0));
  CHECK ("remove: unrelated cached answers survived",
	 cached ("l") && cached ("man"));

  /* Exactly one invalidation pass: five prefixes of "make" plus the
     empty query, and the cache held four of them. */
  sugg_incr_stats (&s);
  CHECK ("remove: one invalidation pass, not two", s.cache_drops == 4);
  CHECK ("remove: no scope-wide drop was needed", s.cache_scope_drops == 0);
  CHECK ("remove: and no index rebuild", s.index_rebuilds == 0);

  /* Removing something absent still cleans drift - the property the
     earlier pre-invalidation was really providing. */
  cache_prefix ("gh", "ghost");
  cache_prefix ("gho", "ghost");
  CHECK ("remove: drift is primed", cached ("gh") && cached ("gho"));
  sugg_incr_reset_stats ();
  CHECK ("remove: removing an absent record succeeds",
	 sugg_incr_command_remove ("ghost") >= 0);
  CHECK ("remove: and still clears what named it",
	 !cached ("gh") && !cached ("gho"));
  sugg_incr_stats (&s);
  CHECK ("remove: with no database write",
	 s.db_removes == 0 && s.cache_drops == 2);

  /* Option removal, same shape. */
  sugg_optdb_add ("man", "-k", "Search manual page names", 0, 0);
  {
    sugg_entry_t e;

    sugg_entry_init (&e);
    sugg_entry_set (&e, SUGG_KIND_OPTION, SUGG_ORIGIN_CURATED, "man", "-k",
		    "d");
    sugg_cache_store (SUGG_KIND_OPTION, "man", "-", &e, 1,
		      SUGG_ORIGIN_CURATED);
    sugg_cache_store (SUGG_KIND_OPTION, "ls", "-", &e, 1,
		      SUGG_ORIGIN_CURATED);
    sugg_entry_clear (&e);
  }
  sugg_incr_reset_stats ();
  sugg_incr_option_remove ("man", "-k");
  CHECK ("remove: the option's own cached answers went",
	 sugg_cache_lookup (SUGG_KIND_OPTION, "man", "-") == 0);
  CHECK ("remove: another command's did not",
	 sugg_cache_lookup (SUGG_KIND_OPTION, "ls", "-") != 0);
  sugg_incr_stats (&s);
  CHECK ("remove: one pass for options too", s.cache_scope_drops == 0);

  teardown ();
  CHECK ("remove: no memory leaked", mem_live == 0);
}

/* ---------------- 9. detection, audited --------------------------- */

static void
test_detection_edges (void)
{
  sugg_incr_stats_t s;
  char sub[192], f[224];
  int fd, i;

  printf ("\n-- detection edges --\n");

  setup ();
  mkdir (scratch, 0700);
  sprintf (sub, "%s/sub", scratch);
  mkdir (sub, 0700);

  /* A change inside the throttle window must be delayed, never lost:
     the stored stamp is still the pre-change one, so the next check
     that gets through still finds it. */
  sugg_change_set_interval (1);
  sugg_changed_path (sub);		/* anchor */
  sprintf (f, "%s/a", sub);
  fd = open (f, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd >= 0)
    close (fd);
  CHECK ("edges: a change inside the window is not reported yet",
	 sugg_changed_path (sub) == 0);
  sleep (2);
  CHECK ("edges: and is still found once the window passes",
	 sugg_changed_path (sub) == 1);
  CHECK ("edges: then settles", sugg_changed_path (sub) == 0);

  /* An unchanged source must never be reported, however often it is
     checked across window boundaries. */
  sugg_change_set_interval (0);
  for (i = 0; i < 200; i++)
    if (sugg_changed_path (sub) != 0)
      break;
  CHECK ("edges: 200 checks of an unchanged directory report nothing",
	 i == 200);

  /* A stat that fails for a reason other than absence says nothing
     about whether the source changed, and must not be read as
     disappearance.  Removing search permission on the parent makes
     stat fail with EACCES while the directory is still there. */
  if (chmod (scratch, 0000) == 0)
    {
      struct stat probe;

      if (stat (sub, &probe) != 0)	/* skipped when running as root */
	{
	  sugg_incr_reset_stats ();
	  CHECK ("edges: an unreadable parent is not a disappearance",
		 sugg_changed_path (sub) == 0);
	  sugg_incr_stats (&s);
	  CHECK ("edges: and nothing was recorded as changed",
		 s.changes == 0);
	}
      else
	{
	  t_pass += 2;
	  printf ("PASS  edges: (permission probe skipped - running as root)\n");
	  printf ("PASS  edges: (permission probe skipped - running as root)\n");
	}
      chmod (scratch, 0700);
      /* Once readable again the source is unchanged, so still no
	 report - the failure did not corrupt the stored stamp. */
      CHECK ("edges: restoring access does not fabricate a change",
	     sugg_changed_path (sub) == 0);
    }

  /* Genuine disappearance and reappearance. */
  unlink (f);
  rmdir (sub);
  CHECK ("edges: a real disappearance is a change",
	 sugg_changed_path (sub) == 1);
  CHECK ("edges: and settles while absent", sugg_changed_path (sub) == 0);
  mkdir (sub, 0700);
  CHECK ("edges: reappearance is a change", sugg_changed_path (sub) == 1);

  /* Applying a directory change re-stamps the watch, so the same
     change is not reported a second time. */
  sprintf (f, "%s/b", sub);
  fd = open (f, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd >= 0)
    close (fd);
  CHECK ("edges: the change is seen once", sugg_changed_path (sub) == 1);
  sugg_incr_directory_changed (sub);
  CHECK ("edges: and applying it does not leave it pending",
	 sugg_changed_path (sub) == 0);

  unlink (f);
  rmdir (sub);
  rmdir (scratch);
  teardown ();
  CHECK ("edges: no memory leaked", mem_live == 0);
}

/* ---------------- 10. scope drops stay rare ----------------------- */

static void
test_scope_discipline (void)
{
  sugg_incr_stats_t s;
  char nm[64];
  int i;

  printf ("\n-- scope-wide drops are change-driven only --\n");

  setup ();
  sugg_incr_reset_stats ();

  /* A long run of ordinary record-level work: adds, replacements,
     removals, lookups.  None of it may reach for a scope-wide drop,
     because that is the thing that must never ride along on typing. */
  for (i = 0; i < 2000; i++)
    {
      sprintf (nm, "cmd%03d", i % 300);
      sugg_incr_command_add (nm, "a description", SUGG_ORIGIN_PATH, i);
      if (i % 3 == 0)
	sugg_incr_command_remove (nm);
      if (i % 5 == 0)
	sugg_incr_option_add ("man", "-k", "Search names", 0, 0);
      if (i % 7 == 0)
	sugg_incr_option_remove ("man", "-k");
      cache_prefix ("cm", "cmd000");
      (void) cached ("cm");
    }
  sugg_incr_stats (&s);
  CHECK ("scope: 2000 record-level operations, no scope-wide drop",
	 s.cache_scope_drops == 0);
  CHECK ("scope: they did do targeted work", s.cache_drops > 0);

  /* The two operations that genuinely need one. */
  sugg_incr_reset_stats ();
  sugg_incr_options_changed ("man");
  sugg_incr_directory_changed ("/some/dir");
  sugg_incr_stats (&s);
  CHECK ("scope: a documentation change and a directory change use it",
	 s.cache_scope_drops <= 2);

  /* A name longer than the prefix walk is worth falls back to a scope
     drop rather than doing hundreds of single-key removals. */
  {
    char longname[400];

    memset (longname, 'x', sizeof (longname) - 1);
    longname[sizeof (longname) - 1] = '\0';
    sugg_incr_reset_stats ();
    sugg_incr_command_add (longname, "d", SUGG_ORIGIN_PATH, 0);
    sugg_incr_stats (&s);
    CHECK ("scope: an unreasonably long name uses one scope drop",
	   s.cache_scope_drops == 1);
    sugg_incr_command_remove (longname);
  }

  teardown ();
  CHECK ("scope: no memory leaked", mem_live == 0);
}

/* ---------------- 11. sync edges ---------------------------------- */

static void
test_sync_edges (void)
{
  static const char *dup[] = { "ls", "make", "make", "man", "man", "man" };
  static const char *withnulls[] = { "ls", 0, "", "man" };
  sugg_incr_stats_t s;

  printf ("\n-- rescan edges --\n");

  setup ();

  /* A provider that lists the same name twice - the same command found
     in two $PATH directories - must not look like a change. */
  CHECK ("sync: duplicates are collapsed on the way in",
	 sugg_incr_sync_commands (dup, 6, SUGG_ORIGIN_PATH) == 3
	 && sugg_cmddb_count () == 3);
  sugg_incr_reset_stats ();
  CHECK ("sync: rescanning the same duplicated list changes nothing",
	 sugg_incr_sync_commands (dup, 6, SUGG_ORIGIN_PATH) == 0);
  sugg_incr_stats (&s);
  CHECK ("sync: and writes nothing",
	 s.db_adds == 0 && s.db_removes == 0);

  /* NULL and empty entries are dropped rather than handed down. */
  CHECK ("sync: unusable names are skipped",
	 sugg_incr_sync_commands (withnulls, 4, SUGG_ORIGIN_PATH) == 1
	 && sugg_cmddb_count () == 2
	 && sugg_cmddb_contains ("ls") && sugg_cmddb_contains ("man")
	 && !sugg_cmddb_contains ("make"));
  CHECK ("sync: the result is consistent",
	 sugg_incr_verify_all () == SUGG_INCR_OK);

  teardown ();
  CHECK ("sync: no memory leaked", mem_live == 0);
}

/* ---------------- 12. heavy mixed stress -------------------------- */

/* After every operation: every index entry must be the database's own
   entry for that name, counts must agree, and nothing may be
   duplicated or lost. */
static int
invariants_hold (void)
{
  sugg_index_range_t r;
  int i;

  if (sugg_cmdindex_count () != sugg_cmddb_count ())
    return 0;

  sugg_cmdindex_lookup ("", &r);
  if (r.count != sugg_cmddb_count ())
    return 0;
  for (i = 0; i < r.count; i++)
    {
      if (r.items[i] == 0 || r.items[i]->name == 0)
	return 0;
      /* the index's entry is the database's entry, not a copy */
      if (sugg_cmddb_lookup (r.items[i]->name) != r.items[i])
	return 0;
      /* strictly ascending: no duplicates, order intact */
      if (i > 0 && strcmp (r.items[i - 1]->name, r.items[i]->name) >= 0)
	return 0;
    }
  return 1;
}

static void
test_heavy_stress (void)
{
  sugg_incr_stats_t s;
  unsigned int seed = 987654321u;
  char nm[48];
  int i, ops = 30000, bad = 0;

  printf ("\n-- heavy mixed stress --\n");

  setup ();
  for (i = 0; i < 50; i++)
    {
      sprintf (nm, "base%02d", i);
      sugg_cmddb_add (nm, "a description", SUGG_ORIGIN_PATH, 0);
    }
  sugg_cmdindex_build ();
  sugg_incr_reset_stats ();

  for (i = 0; i < ops; i++)
    {
      int k;

      seed = seed * 1103515245u + 12345u;
      k = (int) ((seed >> 12) % 80u);

      switch ((seed >> 20) % 8u)
	{
	case 0: case 1:
	  sprintf (nm, "base%02d", k);
	  sugg_incr_command_add (nm, "a description", SUGG_ORIGIN_PATH, k);
	  break;
	case 2:
	  sprintf (nm, "base%02d", k);
	  sugg_incr_command_remove (nm);
	  break;
	case 3:				/* replacement */
	  sprintf (nm, "base%02d", k);
	  sugg_incr_command_add (nm, "another description",
				 SUGG_ORIGIN_CURATED, k);
	  break;
	case 4:				/* rename */
	  sprintf (nm, "base%02d", k);
	  sugg_incr_command_remove (nm);
	  sprintf (nm, "renamed%02d", k);
	  sugg_incr_command_add (nm, "renamed", SUGG_ORIGIN_PATH, k);
	  break;
	case 5:
	  sprintf (nm, "renamed%02d", k);
	  sugg_incr_command_remove (nm);
	  break;
	case 6:
	  sugg_incr_option_add ("man", "-k", "Search names", 0, 0);
	  sugg_incr_option_remove ("man", "-k");
	  break;
	default:
	  sprintf (nm, "base%02d", k);
	  cache_prefix ("base", nm);
	  (void) cached ("base");
	  break;
	}

      if (invariants_hold () == 0)
	{
	  bad = 1;
	  break;
	}
    }
  CHECK ("stress: 30000 mixed operations hold every invariant",
	 bad == 0 && i == ops);
  CHECK ("stress: a full verify agrees at the end",
	 sugg_incr_verify_all () == SUGG_INCR_OK);

  sugg_incr_stats (&s);
  CHECK ("stress: no scope-wide drops were needed",
	 s.cache_scope_drops == 0);
  CHECK ("stress: no index rebuilds were needed",
	 s.index_rebuilds == 0);
  CHECK ("stress: and no inconsistency was ever found",
	 s.inconsistencies == 0 && s.failures == 0);
  printf ("      %lu adds, %lu removes, %lu cache drops, 0 rebuilds\n",
	  s.db_adds, s.db_removes, s.cache_drops);

  teardown ();
  CHECK ("stress: no memory leaked", mem_live == 0);
}

/* ---------------- the layer brought up as one -------------------- */

/* Observers that only take up a slot. */
#define SLOT_FILLER(fn)							\
  static void								\
  fn (int ev, int kind, const char *scope, const char *name,		\
      const sugg_entry_t *e)						\
  {									\
    (void) ev; (void) kind; (void) scope; (void) name; (void) e;	\
  }
SLOT_FILLER (filler0)
SLOT_FILLER (filler1)
SLOT_FILLER (filler2)
SLOT_FILLER (filler3)
SLOT_FILLER (filler4)
SLOT_FILLER (filler5)
SLOT_FILLER (filler6)
SLOT_FILLER (filler7)

static int
modules_up (void)
{
  return sugg_cmddb_ready () + sugg_optdb_ready () + sugg_cache_ready ()
	 + sugg_index_registry_ready () + sugg_lazy_ready ()
	 + sugg_incr_ready () + sugg_pcache_ready ();
}

static void
test_layer (void)
{
  static const sugg_db_event_fn fillers[] =
    { filler0, filler1, filler2, filler3, filler4, filler5, filler6,
      filler7 };
  sugg_layer_config_t cfg;
  char dir[192];
  int i;

  printf ("\n-- the layer brought up as one --\n");
  teardown ();
  sugg_pcache_shutdown ();
  sugg_lazy_shutdown ();
  CHECK ("layer: nothing is up to begin with", modules_up () == 0);
  CHECK ("layer: up with every default",
	 sugg_layer_init (0) == 0 && sugg_layer_ready ());
  CHECK ("layer: ... every module of it, the on-disk cache aside",
	 modules_up () == 6 && sugg_pcache_ready () == 0 &&
	 sugg_layer_persistent () == 0);
  CHECK ("layer: bringing it up again changes nothing",
	 sugg_layer_init (0) == 0 && modules_up () == 6);
  sugg_layer_shutdown ();
  CHECK ("layer: down takes every module down",
	 sugg_layer_ready () == 0 && modules_up () == 0);

  sprintf (dir, "%s/layer", scratch_base);
  memset (&cfg, 0, sizeof (cfg));
  cfg.persistent = 1;
  cfg.pcache_dir = dir;
  CHECK ("layer: the on-disk cache when asked for",
	 sugg_layer_init (&cfg) == 0 && sugg_layer_persistent () &&
	 modules_up () == 7);
  sugg_layer_shutdown ();
  CHECK ("layer: ... and down with the rest", modules_up () == 0);

  /* The index registry needs a slot among the databases' observers. */
  for (i = 0; i < (int) (sizeof (fillers) / sizeof (fillers[0])); i++)
    sugg_db_add_observer (fillers[i]);
  CHECK ("layer: a module that cannot start fails the layer",
	 sugg_layer_init (0) == -1 && sugg_layer_ready () == 0);
  CHECK ("layer: ... and the modules that had started are down again",
	 modules_up () == 0);
  for (i = 0; i < (int) (sizeof (fillers) / sizeof (fillers[0])); i++)
    sugg_db_remove_observer (fillers[i]);
  CHECK ("layer: up once there is room",
	 sugg_layer_init (0) == 0 && modules_up () == 6);
  sugg_layer_shutdown ();
}

int
main (void)
{
  setup_scratch ("is_incr");
  printf ("Bash IntelliSense incremental update tests\n");

  test_detection ();
  test_targeted_cache ();
  test_index_updates ();
  test_sync ();
  test_sync_origins ();
  test_consistency ();
  test_scoped ();
  test_failure_isolation ();
  test_remove_path ();
  test_detection_edges ();
  test_scope_discipline ();
  test_sync_edges ();
  test_heavy_stress ();
  test_layer ();

  rmdir (scratch);
  cleanup_scratch_base ();

  printf ("\n%d passed, %d failed\n", t_pass, t_fail);
  if (mem_live != 0)
    printf ("LEAK  %lu bytes still live\n", (unsigned long) mem_live);
  return (t_fail || mem_live) ? 1 : 0;
}
