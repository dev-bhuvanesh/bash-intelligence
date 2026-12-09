/* prefixidx_test.c -- unit tests and benchmarks for the Bash
   IntelliSense prefix indexes: range lookup, the command, option and
   directory indexes, and incremental updates.

   Compiles prefixidx.c against the data layer it indexes (model, store,
   databases, versioning) standalone, providing the xmalloc family.  The
   stubs keep byte counters, so the suite also proves the index adds no
   per-entry allocation of its own - it holds pointers, not copies, and
   the memory figures printed at the end are the evidence.

   Build and run:  see tests/intellisense/run.sh                       */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "suggmodel.h"
#include "dbversion.h"
#include "datastore.h"
#include "suggdb.h"
#include "prefixidx.h"

/* ---------------- allocation stubs with accounting ---------------- */

static size_t mem_live = 0, mem_peak = 0;

void *
xmalloc (size_t n)
{
  size_t *p = malloc (n + sizeof (size_t));

  if (p == 0)
    abort ();
  *p = n;
  mem_live += n;
  if (mem_live > mem_peak)
    mem_peak = mem_live;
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
  if (mem_live > mem_peak)
    mem_peak = mem_live;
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

static double
now_ns (void)
{
  struct timespec ts;

  clock_gettime (CLOCK_MONOTONIC, &ts);
  return (double) ts.tv_sec * 1e9 + (double) ts.tv_nsec;
}

/* Is RANGE exactly the listed names, in order?  NAMES is NULL-terminated. */
static int
range_is (const sugg_index_range_t *r, const char **names)
{
  int i;

  for (i = 0; names[i]; i++)
    {
      if (i >= r->count)
	return 0;
      if (strcmp (r->items[i]->name, names[i]) != 0)
	return 0;
    }
  return r->count == i;
}

static void
show_range (const char *label, const sugg_index_range_t *r)
{
  int i;

  printf ("      %-14s ->", label);
  for (i = 0; i < r->count; i++)
    printf (" %s", r->items[i]->name);
  printf ("%s\n", r->count ? "" : " (none)");
}

/* ------------------- 1. prefix ranges ------------------------------ */

/* The worked example from the brief, end to end. */
static void
test_ranges (void)
{
  sugg_index_range_t r;
  static const char *m_all[] = { "make", "man", "mkdir", "more", "mount",
				 "mv", 0 };
  static const char *ma[] = { "make", "man", 0 };
  static const char *man[] = { "man", 0 };
  static const char *all[] = { "ls", "make", "man", "mkdir", "more", "mount",
			       "mv", 0 };

  printf ("\n-- prefix ranges --\n");

  sugg_cmddb_init ();
  sugg_index_registry_init ();

  sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("make", "Build from a makefile", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("mkdir", "Create directories", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("mount", "Mount a filesystem", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("mv", "Move or rename files", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("more", "Page through a file", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("ls", "List directory contents", SUGG_ORIGIN_CURATED, 0);

  CHECK ("range: build indexes all seven", sugg_cmdindex_build () == 7);

  sugg_cmdindex_lookup ("m", &r);
  show_range ("m", &r);
  CHECK ("range: m selects the six m commands and not ls", range_is (&r, m_all));

  sugg_cmdindex_lookup ("ma", &r);
  show_range ("ma", &r);
  CHECK ("range: ma narrows to make and man", range_is (&r, ma));

  sugg_cmdindex_lookup ("man", &r);
  show_range ("man", &r);
  CHECK ("range: man locates man alone", range_is (&r, man));

  sugg_cmdindex_lookup ("", &r);
  CHECK ("range: an empty prefix is everything", range_is (&r, all));
  sugg_cmdindex_lookup (0, &r);
  CHECK ("range: a NULL prefix is everything too", range_is (&r, all));

  sugg_cmdindex_lookup ("mz", &r);
  CHECK ("range: an unmatched prefix is an empty range", r.count == 0);
  sugg_cmdindex_lookup ("zzz", &r);
  CHECK ("range: a prefix past the end is empty", r.count == 0);
  sugg_cmdindex_lookup ("manx", &r);
  CHECK ("range: a prefix longer than any name is empty", r.count == 0);

  /* Boundaries: first and last entries must be reachable. */
  sugg_cmdindex_lookup ("l", &r);
  CHECK ("range: the first entry is reachable",
	 r.count == 1 && strcmp (r.items[0]->name, "ls") == 0);
  sugg_cmdindex_lookup ("mv", &r);
  CHECK ("range: the last entry is reachable",
	 r.count == 1 && strcmp (r.items[0]->name, "mv") == 0);

  /* A range is a window onto the index, not a copy of anything. */
  sugg_cmdindex_lookup ("ma", &r);
  CHECK ("range: entries are the database's own, not copies",
	 r.items[0] == sugg_cmddb_lookup ("make")
	 && r.items[1] == sugg_cmddb_lookup ("man"));
  CHECK ("range: the descriptions come through the reference",
	 strcmp (r.items[1]->desc, "Display manual pages") == 0);

  /* Exact find. */
  CHECK ("range: exact find",
	 sugg_index_find (sugg_index_get (SUGG_KIND_COMMAND, 0, 0), "mkdir")
	 == sugg_cmddb_lookup ("mkdir"));
  CHECK ("range: exact find of an absent name",
	 sugg_index_find (sugg_index_get (SUGG_KIND_COMMAND, 0, 0), "nope")
	 == 0);

  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  CHECK ("range: no memory leaked", mem_live == 0);
}

/* ------------------- 2. incremental updates ------------------------ */

static void
test_incremental (void)
{
  sugg_index_range_t r;
  sugg_index_stats_t s;
  static const char *ma2[] = { "make", "make2", "man", 0 };
  static const char *ma_after[] = { "make2", "man", 0 };

  printf ("\n-- incremental updates --\n");

  sugg_cmddb_init ();
  sugg_index_registry_init ();
  sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("make", "Build from a makefile", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("ls", "List directory contents", SUGG_ORIGIN_CURATED, 0);
  sugg_cmdindex_build ();
  sugg_index_reset_stats ();

  /* One new command must cost one insertion, not a rebuild. */
  sugg_cmddb_add ("make2", "A second make", SUGG_ORIGIN_PATH, 0);
  CHECK ("incremental: add one command",
	 sugg_cmdindex_add ("make2") == SUGG_INDEX_OK);
  CHECK ("incremental: the index grew by one", sugg_cmdindex_count () == 4);
  sugg_cmdindex_lookup ("ma", &r);
  show_range ("ma", &r);
  CHECK ("incremental: it landed in sorted position", range_is (&r, ma2));

  sugg_index_stats (&s);
  CHECK ("incremental: adding did not rebuild anything", s.rebuilds == 0);
  CHECK ("incremental: it was one add", s.adds == 1);

  /* Removal is equally targeted. */
  CHECK ("incremental: remove one command",
	 sugg_cmdindex_remove ("make") == SUGG_INDEX_OK);
  sugg_cmdindex_lookup ("ma", &r);
  show_range ("ma after removing make", &r);
  CHECK ("incremental: only that one went", range_is (&r, ma_after));
  CHECK ("incremental: the rest of the index is intact",
	 sugg_cmdindex_count () == 3);
  sugg_cmdindex_lookup ("l", &r);
  CHECK ("incremental: an unrelated prefix is unaffected", r.count == 1);

  CHECK ("incremental: removing an absent name reports it",
	 sugg_cmdindex_remove ("make") == SUGG_INDEX_ABSENT);

  /* A rename is a remove plus an add, and must leave order intact.

     Note the order: the index is unhooked *before* the database frees
     the entry.  The index holds borrowed pointers and finds an entry by
     comparing the name it points at, so removing from the database
     first leaves it comparing against freed memory.  That is the price
     of a zero-copy index, and it is the contract sugg_index_remove
     documents; getting it backwards here is what the first run of this
     suite did, and ASan caught it. */
  sugg_cmdindex_remove ("make2");
  sugg_cmddb_remove ("make2");
  sugg_cmddb_add ("makefile2", "renamed", SUGG_ORIGIN_PATH, 0);
  sugg_cmdindex_add ("makefile2");
  sugg_cmdindex_lookup ("make", &r);
  CHECK ("incremental: a rename lands in the right place",
	 r.count == 1 && strcmp (r.items[0]->name, "makefile2") == 0);

  /* Lock the ordering in: index first, then database, repeatedly, with
     a lookup after each pair so a stale pointer would be dereferenced
     rather than merely stored. */
  {
    char nm[32];
    int i, ok = 1;

    for (i = 0; i < 50; i++)
      {
	sprintf (nm, "ord%03d", i);
	sugg_cmddb_add (nm, "d", SUGG_ORIGIN_PATH, 0);
	sugg_cmdindex_add (nm);
      }
    for (i = 0; i < 50; i++)
      {
	sprintf (nm, "ord%03d", i);
	sugg_cmdindex_remove (nm);	/* index first ... */
	sugg_cmddb_remove (nm);		/* ... then the owner frees */
	sugg_cmdindex_lookup ("ord", &r);
	if (r.count != 49 - i)
	  {
	    ok = 0;
	    break;
	  }
      }
    CHECK ("incremental: unhook-then-free keeps every lookup safe", ok);
    sugg_cmdindex_lookup ("ord", &r);
    CHECK ("incremental: all of them are gone", r.count == 0);
  }

  /* Re-adding an existing name updates the reference in place. */
  sugg_cmddb_add ("man", "Display manual pages (updated)",
		  SUGG_ORIGIN_CURATED, 3);
  CHECK ("incremental: re-adding refreshes rather than duplicating",
	 sugg_cmdindex_add ("man") == SUGG_INDEX_OK
	 && sugg_cmdindex_count () == 3);
  sugg_cmdindex_lookup ("man", &r);
  CHECK ("incremental: the refreshed data is visible through the index",
	 r.count == 1
	 && strcmp (r.items[0]->desc, "Display manual pages (updated)") == 0
	 && r.items[0]->priority == 3);

  /* Order must survive a long run of mixed operations. */
  {
    char nm[32];
    int i, ordered = 1;

    for (i = 0; i < 400; i++)
      {
	sprintf (nm, "gen%03d", (i * 37) % 400);	/* scattered order */
	sugg_cmddb_add (nm, "generated", SUGG_ORIGIN_PATH, 0);
	sugg_cmdindex_add (nm);
	if (i % 5 == 0)
	  {
	    sprintf (nm, "gen%03d", (i * 11) % 400);
	    sugg_cmdindex_remove (nm);
	    sugg_cmddb_remove (nm);
	  }
      }
    sugg_cmdindex_lookup ("", &r);
    for (i = 1; i < r.count; i++)
      if (strcmp (r.items[i - 1]->name, r.items[i]->name) >= 0)
	{
	  ordered = 0;
	  break;
	}
    CHECK ("incremental: sort order holds after 400 mixed operations",
	   ordered);
    CHECK ("incremental: and lookups still narrow correctly",
	   (sugg_cmdindex_lookup ("gen1", &r), r.count > 0 && r.count < 120));
  }

  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  CHECK ("incremental: no memory leaked", mem_live == 0);
}

/* ------------------- 3. option index -------------------------------- */

static void
test_option_index (void)
{
  sugg_index_range_t r;
  static const char *man_long[] = { "--all", "--apropos", 0 };

  printf ("\n-- option index is scoped to its command --\n");

  sugg_optdb_init ();
  sugg_index_registry_init ();

  sugg_optdb_add ("man", "-a", "Display all matching manual pages", 0, 0);
  sugg_optdb_add ("man", "-k", "Search manual page names",
		  SUGG_META_TAKES_ARG, 0);
  sugg_optdb_add ("man", "-w", "Show location of manual pages", 0, 0);
  sugg_optdb_add ("man", "--all", "Display all matching manual pages", 0, 0);
  sugg_optdb_add ("man", "--apropos", "Search descriptions", 0, 0);
  sugg_optdb_add ("ls", "-a", "Do not ignore entries starting with .", 0, 0);
  sugg_optdb_add ("ls", "-l", "Use a long listing format", 0, 0);
  sugg_optdb_add ("ls", "--author", "Print the author of each file", 0, 0);

  CHECK ("option: build man's index", sugg_optindex_build ("man") == 5);
  CHECK ("option: build ls's index", sugg_optindex_build ("ls") == 3);

  sugg_optindex_lookup ("man", "--", &r);
  show_range ("man --", &r);
  CHECK ("option: man -- finds man's long options", range_is (&r, man_long));

  sugg_optindex_lookup ("ls", "--", &r);
  show_range ("ls --", &r);
  CHECK ("option: ls -- finds ls's own, and only its own",
	 r.count == 1 && strcmp (r.items[0]->name, "--author") == 0);

  /* The isolation requirement, stated as a property of the structure:
     another command's options are not filtered out, they are absent. */
  sugg_optindex_lookup ("man", "-", &r);
  CHECK ("option: man - sees five options, none of them ls's", r.count == 5);
  {
    int i, leaked = 0;

    for (i = 0; i < r.count; i++)
      if (strcmp (r.items[i]->parent, "man") != 0)
	leaked = 1;
    CHECK ("option: every entry in man's range belongs to man", leaked == 0);
  }
  sugg_optindex_lookup ("man", "--author", &r);
  CHECK ("option: ls's option cannot be reached through man", r.count == 0);
  sugg_optindex_lookup ("ls", "-k", &r);
  CHECK ("option: man's option cannot be reached through ls", r.count == 0);

  CHECK ("option: an unindexed command yields nothing",
	 sugg_optindex_lookup ("git", "-", &r) != SUGG_INDEX_OK
	 || r.count == 0);
  CHECK ("option: a NULL command is refused",
	 sugg_optindex_lookup (0, "-", &r) == SUGG_INDEX_ERR
	 && r.count == 0);

  /* Incremental, per command. */
  sugg_optdb_add ("man", "--where", "Show location", 0, 0);
  CHECK ("option: add one option incrementally",
	 sugg_optindex_add ("man", "--where") == SUGG_INDEX_OK
	 && sugg_optindex_count ("man") == 6);
  CHECK ("option: ls's index was not touched",
	 sugg_optindex_count ("ls") == 3);
  sugg_optindex_lookup ("man", "--w", &r);
  CHECK ("option: the new option is findable by prefix",
	 r.count == 1 && strcmp (r.items[0]->name, "--where") == 0);

  CHECK ("option: drop one command's index",
	 sugg_optindex_drop ("man") == SUGG_INDEX_OK
	 && sugg_optindex_count ("man") == 0
	 && sugg_optindex_count ("ls") == 3);

  sugg_index_registry_shutdown ();
  sugg_optdb_shutdown ();
  CHECK ("option: no memory leaked", mem_live == 0);
}

/* ------------------- 4. directory index ----------------------------- */

static void
test_directory_index (void)
{
  sugg_index_range_t r;
  sugg_entry_t home[6], etc[3];
  int i;
  static const char *doc[] = { "Documents", "Downloads", 0 };

  printf ("\n-- directory index handles change --\n");

  sugg_index_registry_init ();

  {
    static const char *names[6] = { "Documents", "Downloads", "Desktop",
				    "Music", "Pictures", "Videos" };

    for (i = 0; i < 6; i++)
      {
	sugg_entry_init (&home[i]);
	sugg_entry_set (&home[i], SUGG_KIND_DIRECTORY, SUGG_ORIGIN_FILESYSTEM,
			0, names[i], "directory");
      }
  }
  for (i = 0; i < 3; i++)
    {
      char nm[32];

      sprintf (nm, "etcdir%d", i);
      sugg_entry_init (&etc[i]);
      sugg_entry_set (&etc[i], SUGG_KIND_DIRECTORY, SUGG_ORIGIN_FILESYSTEM, 0,
		      nm, "directory");
    }

  CHECK ("dir: build",
	 sugg_dirindex_build ("/home/pr", 1700000000L, home, 6) == 6);
  CHECK ("dir: build a second directory",
	 sugg_dirindex_build ("/etc", 1700000000L, etc, 3) == 3);

  sugg_dirindex_lookup ("/home/pr", "D", 1700000000L, &r);
  show_range ("cd D", &r);
  CHECK ("dir: D finds the three D directories", r.count == 3);
  sugg_dirindex_lookup ("/home/pr", "Do", 1700000000L, &r);
  show_range ("cd Do", &r);
  CHECK ("dir: Do narrows to two", range_is (&r, doc));
  sugg_dirindex_lookup ("/home/pr", "Doc", 1700000000L, &r);
  CHECK ("dir: Doc locates one",
	 r.count == 1 && strcmp (r.items[0]->name, "Documents") == 0);

  CHECK ("dir: entries are borrowed, not copied",
	 r.items[0] == &home[0]);

  /* The change-safety requirement: a directory whose mtime moved must
     not be answered from the old listing. */
  CHECK ("dir: a changed directory refuses to answer",
	 sugg_dirindex_lookup ("/home/pr", "D", 1800000000L, &r)
	 == SUGG_INDEX_STALE);
  CHECK ("dir: and yields no candidates when it refuses", r.count == 0);
  CHECK ("dir: another directory is unaffected by that",
	 sugg_dirindex_lookup ("/etc", "etc", 1700000000L, &r)
	 == SUGG_INDEX_OK && r.count == 3);

  /* Rebuilding just that directory restores it. */
  CHECK ("dir: rebuilding one directory fixes it",
	 sugg_dirindex_build ("/home/pr", 1800000000L, home, 5) == 5);
  CHECK ("dir: and it answers at the new stamp",
	 sugg_dirindex_lookup ("/home/pr", "D", 1800000000L, &r)
	 == SUGG_INDEX_OK && r.count == 3);
  CHECK ("dir: the shrunken listing is reflected",
	 (sugg_dirindex_lookup ("/home/pr", "V", 1800000000L, &r),
	  r.count == 0));

  CHECK ("dir: an unknown directory yields nothing",
	 sugg_dirindex_lookup ("/nowhere", "x", 0, &r) != SUGG_INDEX_OK
	 && r.count == 0);
  CHECK ("dir: drop one directory",
	 sugg_dirindex_drop ("/home/pr") == SUGG_INDEX_OK);
  CHECK ("dir: dropping it left /etc alone",
	 sugg_dirindex_lookup ("/etc", "etc", 1700000000L, &r)
	 == SUGG_INDEX_OK && r.count == 3);

  sugg_index_registry_shutdown ();
  for (i = 0; i < 6; i++)
    sugg_entry_clear (&home[i]);
  for (i = 0; i < 3; i++)
    sugg_entry_clear (&etc[i]);
  CHECK ("dir: no memory leaked", mem_live == 0);
}

/* ------------------- 5. registry and fallback ----------------------- */

static void
test_fallback (void)
{
  sugg_index_range_t r;
  int i;
  char nm[32];

  printf ("\n-- an unavailable index is a miss, never a failure --\n");

  sugg_index_registry_shutdown ();
  CHECK ("fallback: registry reports not ready",
	 sugg_index_registry_ready () == 0);
  CHECK ("fallback: lookup with no registry yields nothing",
	 sugg_cmdindex_lookup ("m", &r) != SUGG_INDEX_OK && r.count == 0);
  CHECK ("fallback: option lookup with no registry yields nothing",
	 sugg_optindex_lookup ("man", "-", &r) != SUGG_INDEX_OK
	 && r.count == 0);
  CHECK ("fallback: directory lookup with no registry yields nothing",
	 sugg_dirindex_lookup ("/tmp", "x", 0, &r) != SUGG_INDEX_OK
	 && r.count == 0);
  CHECK ("fallback: building with no database declines",
	 sugg_cmdindex_build () == SUGG_INDEX_ERR);

  sugg_index_registry_init ();
  sugg_cmddb_init ();
  CHECK ("fallback: an unbuilt index yields an empty range, not garbage",
	 sugg_cmdindex_lookup ("m", &r) != SUGG_INDEX_OK && r.count == 0);

  /* NULL out-parameter must not be written through. */
  CHECK ("fallback: a NULL result pointer is refused",
	 sugg_index_lookup (0, "m", 0) == SUGG_INDEX_ERR);

  /* A full registry is a miss, not a crash. */
  for (i = 0; i < SUGG_INDEX_MAX_REGISTERED + 20; i++)
    {
      sprintf (nm, "cmd%03d", i);
      sugg_index_get (SUGG_KIND_OPTION, nm, 1);
    }
  CHECK ("fallback: the registry stops at its bound",
	 sugg_index_registry_count () == SUGG_INDEX_MAX_REGISTERED);
  CHECK ("fallback: a lookup past the bound is an empty range",
	 sugg_optindex_lookup ("cmd200", "-", &r) != SUGG_INDEX_OK
	 || r.count == 0);

  /* Dropping is targeted even under pressure. */
  CHECK ("fallback: drop makes room again",
	 sugg_index_drop (SUGG_KIND_OPTION, "cmd000") == SUGG_INDEX_OK
	 && sugg_index_registry_count () == SUGG_INDEX_MAX_REGISTERED - 1);
  CHECK ("fallback: dropping an absent index reports it",
	 sugg_index_drop (SUGG_KIND_OPTION, "cmd000") == SUGG_INDEX_ABSENT);

  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  CHECK ("fallback: no memory leaked", mem_live == 0);
}

/* ------------------- 6. benchmarks ---------------------------------- */

/* What the index is for: the cost of finding the candidates must stop
   depending on how many candidates there are not.  The comparison is
   against the scan the suggestion engine would otherwise do - every
   entry, every keystroke. */
static int
linear_scan_count (sugg_store_t *st, const char *prefix);

static int scan_hits;
static const char *scan_prefix;

static int
scan_cb (const sugg_entry_t *e, void *arg)
{
  (void) arg;
  if (strncmp (e->name, scan_prefix, strlen (scan_prefix)) == 0)
    scan_hits++;
  return 0;
}

static int
linear_scan_count (sugg_store_t *st, const char *prefix)
{
  scan_hits = 0;
  scan_prefix = prefix;
  sugg_store_walk_scope (st, SUGG_KIND_COMMAND, 0, scan_cb, 0);
  return scan_hits;
}

static void
bench (void)
{
  sugg_index_range_t r;
  sugg_index_stats_t s;
  double t0, idx_ns, scan_ns, build_ns;
  int sizes[3];
  int si, i, reps = 20000;
  char nm[32];
  size_t before, after;

  printf ("\n-- benchmarks --\n");

  sizes[0] = 100;
  sizes[1] = 2000;
  sizes[2] = 20000;

  for (si = 0; si < 3; si++)
    {
      int n = sizes[si];

      sugg_cmddb_shutdown ();
      sugg_index_registry_shutdown ();
      sugg_cmddb_init ();
      sugg_index_registry_init ();

      for (i = 0; i < n; i++)
	{
	  sprintf (nm, "cmd%05d", i);
	  sugg_cmddb_add (nm, "a description", SUGG_ORIGIN_PATH, 0);
	}

      before = mem_live;
      t0 = now_ns ();
      sugg_cmdindex_build ();
      build_ns = now_ns () - t0;
      after = mem_live;

      t0 = now_ns ();
      for (i = 0; i < reps; i++)
	sugg_cmdindex_lookup ("cmd01", &r);
      idx_ns = (now_ns () - t0) / reps;

      t0 = now_ns ();
      for (i = 0; i < reps / 20; i++)
	linear_scan_count (sugg_cmddb_store (), "cmd01");
      scan_ns = (now_ns () - t0) / (reps / 20);

      printf ("      %5d entries: index %6.0f ns   scan %9.0f ns"
	      "   %6.0fx   build %.2f ms   index mem %lu KB (%lu B/entry)\n",
	      n, idx_ns, scan_ns, scan_ns / idx_ns, build_ns / 1e6,
	      (unsigned long) ((after - before) / 1024),
	      (unsigned long) ((after - before) / (size_t) n));
    }

  /* The index must not scale with the database. */
  sugg_cmdindex_lookup ("cmd01", &r);
  CHECK ("bench: a 20000-entry index still answers in a range",
	 r.count > 0);

  /* And the range really is a window, not a copy: asking for a prefix
     matching thousands of entries costs the same as one matching a
     handful, because nothing is materialized either way. */
  {
    double wide, narrow, t;
    int batch;

    /* Best of five batches each: a single sample compares two timings
       of a few dozen nanoseconds, and anything else running on the
       machine during one of them was enough to fail the ratio. */
    wide = narrow = 0;
    for (batch = 0; batch < 5; batch++)
      {
	t0 = now_ns ();
	for (i = 0; i < reps; i++)
	  sugg_cmdindex_lookup ("cmd0", &r);
	t = (now_ns () - t0) / reps;
	if (batch == 0 || t < wide)
	  wide = t;
      }
    printf ("      wide prefix  'cmd0'  -> %d candidates in %.0f ns\n",
	    r.count, wide);

    for (batch = 0; batch < 5; batch++)
      {
	t0 = now_ns ();
	for (i = 0; i < reps; i++)
	  sugg_cmdindex_lookup ("cmd01234", &r);
	t = (now_ns () - t0) / reps;
	if (batch == 0 || t < narrow)
	  narrow = t;
      }
    printf ("      narrow prefix'cmd01234'-> %d candidates in %.0f ns\n",
	    r.count, narrow);

    CHECK ("bench: lookup cost is independent of how many match",
	   wide < narrow * 4.0 && narrow < wide * 4.0);
  }

  /* Incremental add against the rebuild it replaces. */
  {
    double add_ns, rebuild_ns;

    t0 = now_ns ();
    for (i = 0; i < 2000; i++)
      {
	sprintf (nm, "new%05d", i);
	sugg_cmddb_add (nm, "d", SUGG_ORIGIN_PATH, 0);
	sugg_cmdindex_add (nm);
      }
    add_ns = (now_ns () - t0) / 2000;

    t0 = now_ns ();
    for (i = 0; i < 20; i++)
      sugg_cmdindex_build ();
    rebuild_ns = (now_ns () - t0) / 20;

    printf ("      incremental add %.0f ns   full rebuild %.0f ns"
	    "   (%.0fx)\n", add_ns, rebuild_ns, rebuild_ns / add_ns);
    CHECK ("bench: an incremental add beats a rebuild",
	   add_ns < rebuild_ns);
  }

  /* The small-dataset threshold: below it a walk is used, above it a
     bisect, and the counters prove which path ran. */
  sugg_index_reset_stats ();
  {
    sugg_index_t *small = sugg_index_create (SUGG_KIND_COMMAND, "small");
    sugg_entry_t few[8];

    for (i = 0; i < 8; i++)
      {
	sprintf (nm, "s%d", i);
	sugg_entry_init (&few[i]);
	sugg_entry_set (&few[i], SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, nm,
			"d");
	sugg_index_add (small, &few[i]);
      }
    sugg_index_lookup (small, "s", &r);
    sugg_index_stats (&s);
    CHECK ("bench: a small index is walked, not bisected",
	   s.scans == 1 && s.bisects == 0 && r.count == 8);

    sugg_cmdindex_lookup ("cmd01", &r);
    sugg_index_stats (&s);
    CHECK ("bench: a large index is bisected", s.bisects == 1);

    sugg_index_destroy (small);
    for (i = 0; i < 8; i++)
      sugg_entry_clear (&few[i]);
  }

  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  CHECK ("bench: no memory leaked", mem_live == 0);
}

int
main (void)
{
  printf ("Bash IntelliSense prefix index tests\n");

  test_ranges ();
  test_incremental ();
  test_option_index ();
  test_directory_index ();
  test_fallback ();
  bench ();

  printf ("\n%d passed, %d failed\n", t_pass, t_fail);
  if (mem_live != 0)
    printf ("LEAK  %lu bytes still live\n", (unsigned long) mem_live);
  return (t_fail || mem_live) ? 1 : 0;
}
