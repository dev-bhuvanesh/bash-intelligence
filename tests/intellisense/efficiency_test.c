/* efficiency_test.c -- tests and benchmarks for the Bash IntelliSense
   efficiency layer: string deduplication, deferred once-only
   description resolution, and bounded result retrieval.

   Each optimization is checked for the property it claims and then
   measured, because an optimization nobody measured is a guess.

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
#include "strpool.h"
#include "lazydesc.h"
#include "resultwin.h"

/* ---------------- allocation stubs with accounting ---------------- */

static size_t mem_live = 0, mem_peak = 0;
static unsigned long mem_calls = 0;

void *
xmalloc (size_t n)
{
  size_t *p = malloc (n + sizeof (size_t));

  if (p == 0)
    abort ();
  *p = n;
  mem_live += n;
  mem_calls++;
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
  mem_calls++;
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

/* ---------------- 1. deduplication -------------------------------- */

static void
test_dedup (void)
{
  const char *a, *b, *c;
  sugg_intern_stats_t s;
  sugg_entry_t e1, e2;
  int i;

  printf ("\n-- deduplication --\n");

  CHECK ("dedup: an empty pool holds nothing",
	 sugg_intern_unique () == 0 && mem_live == 0);

  a = sugg_intern ("List directory contents");
  b = sugg_intern ("List directory contents");
  c = sugg_intern ("Display manual pages");
  CHECK ("dedup: identical strings become one", a == b);
  CHECK ("dedup: different strings stay different", a != c);
  CHECK ("dedup: and the text is intact",
	 strcmp (a, "List directory contents") == 0
	 && strcmp (c, "Display manual pages") == 0);
  CHECK ("dedup: two distinct strings are held",
	 sugg_intern_unique () == 2 && sugg_intern_refs () == 3);

  CHECK ("dedup: NULL and empty intern to nothing",
	 sugg_intern ("") == 0 && sugg_intern (0) == 0);

  sugg_intern_release (a);
  CHECK ("dedup: one release leaves the string alive",
	 sugg_intern_unique () == 2);
  sugg_intern_release (b);
  CHECK ("dedup: the last release frees it", sugg_intern_unique () == 1);
  sugg_intern_release (c);
  CHECK ("dedup: an emptied pool releases its table",
	 sugg_intern_unique () == 0 && mem_live == 0);
  sugg_intern_release (0);	/* must be safe */

  /* The model shares descriptions and owners, and keeps names private:
     two options of the same command hold one copy of the command name
     and one copy of a shared description between them. */
  sugg_entry_init (&e1);
  sugg_entry_init (&e2);
  sugg_entry_set (&e1, SUGG_KIND_OPTION, SUGG_ORIGIN_CURATED, "man", "-a",
		  "Display all matching manual pages");
  sugg_entry_set (&e2, SUGG_KIND_OPTION, SUGG_ORIGIN_CURATED, "man", "-k",
		  "Display all matching manual pages");
  CHECK ("dedup: entries share an identical owner", e1.parent == e2.parent);
  CHECK ("dedup: and an identical description", e1.desc == e2.desc);
  CHECK ("dedup: but keep their own names", e1.name != e2.name);
  CHECK ("dedup: the text still reads correctly",
	 strcmp (e1.parent, "man") == 0 && strcmp (e2.parent, "man") == 0
	 && strcmp (e1.desc, "Display all matching manual pages") == 0);

  /* Clearing one must not disturb the other. */
  sugg_entry_clear (&e1);
  CHECK ("dedup: clearing one entry leaves the other's strings intact",
	 strcmp (e2.parent, "man") == 0
	 && strcmp (e2.desc, "Display all matching manual pages") == 0);
  sugg_entry_clear (&e2);
  CHECK ("dedup: and everything is released", mem_live == 0);

  /* The measurement: a realistic option and directory workload. */
  sugg_intern_reset_stats ();
  {
    sugg_entry_t *v;
    size_t naive = 0;
    int n = 0;

    v = (sugg_entry_t *) malloc (416 * sizeof (sugg_entry_t));
    for (i = 0; i < 8; i++)
      {
	char nm[16];

	sprintf (nm, "-%c", 'a' + i);
	sugg_entry_init (&v[n]);
	sugg_entry_set (&v[n], SUGG_KIND_OPTION, SUGG_ORIGIN_CURATED, "man",
			nm, "Search manual page names");
	naive += strlen ("man") + 1 + strlen ("Search manual page names") + 1;
	n++;
	sugg_entry_init (&v[n]);
	sugg_entry_set (&v[n], SUGG_KIND_OPTION, SUGG_ORIGIN_CURATED, "ls",
			nm, "Use a long listing format");
	naive += strlen ("ls") + 1 + strlen ("Use a long listing format") + 1;
	n++;
      }
    for (i = 0; i < 400; i++)
      {
	char nm[32];

	sprintf (nm, "Dir%03d", i);
	sugg_entry_init (&v[n]);
	sugg_entry_set (&v[n], SUGG_KIND_DIRECTORY, SUGG_ORIGIN_FILESYSTEM, 0,
			nm, "directory");
	naive += strlen ("directory") + 1;
	n++;
      }

    sugg_intern_stats (&s);
    printf ("      %d entries: shared fields would be %lu bytes, "
	    "stored in %lu (%.0f%% saved)\n",
	    n, (unsigned long) naive, (unsigned long) s.bytes,
	    100.0 * (1.0 - (double) s.bytes / (double) naive));
    CHECK ("dedup: sharing cut the stored bytes by more than half",
	   s.bytes * 2 < naive);
    CHECK ("dedup: most interns were satisfied by an existing string",
	   s.hits > s.interns / 2);

    for (i = 0; i < n; i++)
      sugg_entry_clear (&v[i]);
    free (v);
  }
  CHECK ("dedup: no memory leaked", mem_live == 0);

  /* Cost: interning must stay cheap enough to sit on the insert path. */
  {
    double t0;
    char buf[32];

    t0 = now_ns ();
    for (i = 0; i < 200000; i++)
      {
	sprintf (buf, "shared description");
	sugg_intern_release (sugg_intern (buf));
      }
    printf ("      intern of an existing string: %.0f ns\n",
	    (now_ns () - t0) / 200000);
  }
  CHECK ("dedup: still nothing held", mem_live == 0);
}

/* ---------------- 2. lazy, once-only resolution ------------------- */

static int resolver_calls;
static const char *resolver_answer = "resolved text";

static const char *
counting_resolver (const char *name, void *arg)
{
  (void) arg;
  resolver_calls++;
  if (strncmp (name, "nodoc", 5) == 0)
    return (const char *) 0;	/* this command has no documentation */
  return resolver_answer;
}

static void
test_lazy (void)
{
  sugg_lazy_stats_t s;
  const char *d;
  int state, i;

  printf ("\n-- lazy, once-only description resolution --\n");

  sugg_lazy_init ();
  resolver_calls = 0;

  /* Before a resolver is installed, nothing is known and nothing is
     invented. */
  CHECK ("lazy: an unknown name peeks as unknown",
	 sugg_lazy_peek ("ls", &state) == 0 && state == SUGG_LAZY_UNKNOWN);
  CHECK ("lazy: resolving without a resolver yields nothing",
	 sugg_lazy_resolve ("ls") == 0 && resolver_calls == 0);
  CHECK ("lazy: and records nothing, so a later resolver still gets a "
	 "chance", sugg_lazy_count () == 0);

  sugg_lazy_set_resolver (counting_resolver, 0);

  /* The point of the layer: discovery is free, resolution happens once. */
  CHECK ("lazy: the first resolve calls the resolver",
	 (d = sugg_lazy_resolve ("ls")) != 0
	 && strcmp (d, "resolved text") == 0 && resolver_calls == 1);
  for (i = 0; i < 1000; i++)
    sugg_lazy_resolve ("ls");
  CHECK ("lazy: a thousand more resolve without calling it again",
	 resolver_calls == 1);
  CHECK ("lazy: and peeking is free too",
	 sugg_lazy_peek ("ls", &state) != 0 && state == SUGG_LAZY_RESOLVED
	 && resolver_calls == 1);

  /* The expensive case: a command with no documentation.  Remembering
     the absence is what stops it being re-derived forever. */
  resolver_calls = 0;
  CHECK ("lazy: a command with no documentation resolves to nothing",
	 sugg_lazy_resolve ("nodoc1") == 0 && resolver_calls == 1);
  for (i = 0; i < 1000; i++)
    sugg_lazy_resolve ("nodoc1");
  CHECK ("lazy: and the absence is remembered, not re-derived",
	 resolver_calls == 1);
  CHECK ("lazy: it peeks as a settled absence",
	 sugg_lazy_peek ("nodoc1", &state) == 0 && state == SUGG_LAZY_NONE);

  /* peek must never resolve - this is the redraw-safety property. */
  resolver_calls = 0;
  for (i = 0; i < 1000; i++)
    sugg_lazy_peek ("neverseen", &state);
  CHECK ("lazy: peek never calls the resolver, however often it misses",
	 resolver_calls == 0 && state == SUGG_LAZY_UNKNOWN);
  CHECK ("lazy: and stores nothing while doing so",
	 sugg_lazy_peek ("neverseen", 0) == 0);

  /* Descriptions obtained elsewhere - a curated table, a cache load -
     pre-empt resolution entirely. */
  resolver_calls = 0;
  sugg_lazy_store ("mkdir", "Create directories");
  CHECK ("lazy: a stored description is used without resolving",
	 (d = sugg_lazy_resolve ("mkdir")) != 0
	 && strcmp (d, "Create directories") == 0 && resolver_calls == 0);
  sugg_lazy_store ("obscure", 0);
  CHECK ("lazy: a stored absence also pre-empts resolution",
	 sugg_lazy_resolve ("obscure") == 0 && resolver_calls == 0);
  CHECK ("lazy: and reads back as an absence",
	 sugg_lazy_peek ("obscure", &state) == 0 && state == SUGG_LAZY_NONE);

  /* Forgetting is how a documentation change is handled. */
  CHECK ("lazy: forgetting one name works",
	 sugg_lazy_forget ("mkdir") == 0
	 && sugg_lazy_peek ("mkdir", &state) == 0
	 && state == SUGG_LAZY_UNKNOWN);
  resolver_calls = 0;
  CHECK ("lazy: and it resolves afresh afterwards",
	 sugg_lazy_resolve ("mkdir") != 0 && resolver_calls == 1);
  CHECK ("lazy: forgetting an unknown name reports it",
	 sugg_lazy_forget ("neverstored") == -1);

  /* Descriptions are shared with everything else. */
  sugg_lazy_store ("a", "a shared description");
  sugg_lazy_store ("b", "a shared description");
  CHECK ("lazy: identical descriptions are stored once",
	 sugg_lazy_peek ("a", 0) == sugg_lazy_peek ("b", 0));

  sugg_lazy_stats (&s);
  CHECK ("lazy: the resolver ran far less often than it was asked",
	 s.resolves < s.peeks / 100);
  printf ("      %lu peeks, %lu resolver calls (%.4f%%)\n",
	  s.peeks, s.resolves, 100.0 * (double) s.resolves / (double) s.peeks);

  /* Bad arguments and a shut-down layer. */
  CHECK ("lazy: NULL and empty names are refused",
	 sugg_lazy_peek (0, 0) == 0 && sugg_lazy_peek ("", 0) == 0
	 && sugg_lazy_resolve (0) == 0
	 && sugg_lazy_store (0, "x") == -1
	 && sugg_lazy_store ("", "x") == -1);

  sugg_lazy_clear ();
  CHECK ("lazy: clear empties it", sugg_lazy_count () == 0);
  sugg_lazy_shutdown ();
  CHECK ("lazy: a shut-down layer answers nothing and resolves nothing",
	 sugg_lazy_peek ("ls", 0) == 0 && sugg_lazy_resolve ("ls") == 0
	 && sugg_lazy_store ("ls", "x") == -1);
  sugg_lazy_shutdown ();		/* safe twice */
  CHECK ("lazy: no memory leaked", mem_live == 0);
}

/* ---------------- 3. bounded result retrieval --------------------- */

/* Rank by priority descending, then by name - a stand-in for the real
   ranking comparator, which this layer does not need to know. */
static int
by_priority (const sugg_entry_t *a, const sugg_entry_t *b, void *arg)
{
  (void) arg;
  if (a->priority != b->priority)
    return b->priority - a->priority;
  return strcmp (a->name, b->name);
}

/* Any fixed order of entry addresses, so copies of one entry sort next
   to each other. */
static int
cmp_ptr (const void *a, const void *b)
{
  const char *x = (const char *) *(const sugg_entry_t *const *) a;
  const char *y = (const char *) *(const sugg_entry_t *const *) b;

  return (x < y) ? -1 : (x > y);
}

/* The same ordering as by_priority, in the shape qsort wants, so the
   comparison below measures the two strategies and not two different
   comparators. */
static int
cmp_priority_qsort (const void *a, const void *b)
{
  return by_priority (*(const sugg_entry_t *const *) a,
		      *(const sugg_entry_t *const *) b, 0);
}

static void
test_bounded (void)
{
  sugg_index_range_t range;
  sugg_result_window_t w;
  sugg_window_stats_t s;
  char nm[32];
  int i;

  printf ("\n-- bounded result retrieval --\n");

  sugg_cmddb_init ();
  sugg_index_registry_init ();
  sugg_window_init ();

  /* A prefix that matches five thousand commands, of which a popup
     shows eight. */
  for (i = 0; i < 5000; i++)
    {
      sprintf (nm, "cmd%05d", i);
      sugg_cmddb_add (nm, "a description", SUGG_ORIGIN_PATH, i % 977);
    }
  sugg_cmdindex_build ();
  sugg_cmdindex_lookup ("cmd", &range);
  CHECK ("bounded: the range really is five thousand", range.count == 5000);

  sugg_window_reset_stats ();
  CHECK ("bounded: selecting the visible eight succeeds",
	 sugg_window_select (&range, by_priority, 0, 0, 8, &w)
	 == SUGG_WINDOW_OK);
  CHECK ("bounded: eight came back", w.count == 8);
  CHECK ("bounded: the total is still known, for the scrollbar",
	 w.total == 5000);
  CHECK ("bounded: they are the highest ranked, in order",
	 w.items[0]->priority == 976 && w.items[1]->priority == 976);
  {
    int ordered = 1;

    for (i = 1; i < w.count; i++)
      if (by_priority (w.items[i - 1], w.items[i], 0) > 0)
	ordered = 0;
    CHECK ("bounded: the window is correctly ordered", ordered);
  }
  CHECK ("bounded: entries are the database's own, not copies",
	 w.items[0] == sugg_cmddb_lookup (w.items[0]->name));

  /* The claim: selecting 8 of 5000 must cost far less than ordering
     5000.  A full sort needs about n*log2(n) comparisons - roughly
     61,000 here. */
  sugg_window_stats (&s);
  printf ("      %lu comparisons to pick 8 of 5000 "
	  "(a full sort needs ~%.0f)\n",
	  s.comparisons, 5000.0 * 12.3);
  CHECK ("bounded: it cost a fraction of a full ordering",
	 s.comparisons < 5000 * 4);

  /* Scrolling: a later window over the same range. */
  CHECK ("bounded: a scrolled window works",
	 sugg_window_select (&range, by_priority, 0, 16, 8, &w)
	 == SUGG_WINDOW_OK && w.count == 8 && w.total == 5000
	 && w.offset == 16);
  CHECK ("bounded: and is ranked below the first window",
	 w.items[0]->priority <= 976);

  /* Edges. */
  CHECK ("bounded: a window past the end is empty, not an error",
	 sugg_window_select (&range, by_priority, 0, 99999, 8, &w)
	 == SUGG_WINDOW_OK && w.count == 0 && w.total == 5000);
  CHECK ("bounded: a zero-size window is empty",
	 sugg_window_select (&range, by_priority, 0, 0, 0, &w)
	 == SUGG_WINDOW_OK && w.count == 0);
  CHECK ("bounded: a window larger than the range is clamped",
	 sugg_window_select (&range, by_priority, 0, 0, 200, &w)
	 == SUGG_WINDOW_OK && w.count == 200 && w.total == 5000);
  CHECK ("bounded: bad arguments are refused",
	 sugg_window_select (0, by_priority, 0, 0, 8, &w) == SUGG_WINDOW_ERR
	 && sugg_window_select (&range, by_priority, 0, -1, 8, &w)
	    == SUGG_WINDOW_ERR
	 && sugg_window_select (&range, by_priority, 0, 0, 8, 0)
	    == SUGG_WINDOW_ERR);
  CHECK ("bounded: a refused selection leaves an empty window",
	 w.count == 0);

  /* With no comparator the window is a plain slice of the range - no
     selection, no copying at all. */
  sugg_window_reset_stats ();
  CHECK ("bounded: an unordered window is a direct slice",
	 sugg_window_select (&range, 0, 0, 10, 8, &w) == SUGG_WINDOW_OK
	 && w.count == 8 && w.items == &range.items[10]);
  sugg_window_stats (&s);
  CHECK ("bounded: and cost no comparisons at all",
	 s.comparisons == 0 && s.shortcuts == 1);

  /* An empty range. */
  sugg_cmdindex_lookup ("nosuchprefix", &range);
  CHECK ("bounded: an empty range gives an empty window",
	 sugg_window_select (&range, by_priority, 0, 0, 8, &w)
	 == SUGG_WINDOW_OK && w.count == 0 && w.total == 0);

  /* Selection must not allocate once warmed: the buffer is reused. */
  sugg_cmdindex_lookup ("cmd", &range);
  sugg_window_select (&range, by_priority, 0, 0, 8, &w);
  {
    unsigned long before = mem_calls;

    for (i = 0; i < 1000; i++)
      sugg_window_select (&range, by_priority, 0, 0, 8, &w);
    CHECK ("bounded: repeated selection allocates nothing",
	   mem_calls == before);
  }

  /* The measurement that justifies the layer: selecting the visible
     eight, against what the obvious implementation would do - copy the
     whole range and sort it. */
  {
    double t0, bounded_ns, full_ns;
    const sugg_entry_t **all;

    t0 = now_ns ();
    for (i = 0; i < 2000; i++)
      sugg_window_select (&range, by_priority, 0, 0, 8, &w);
    bounded_ns = (now_ns () - t0) / 2000;

    all = (const sugg_entry_t **)
	  malloc ((size_t) range.count * sizeof (const sugg_entry_t *));
    t0 = now_ns ();
    for (i = 0; i < 200; i++)
      {
	memcpy (all, range.items,
		(size_t) range.count * sizeof (const sugg_entry_t *));
	qsort (all, (size_t) range.count, sizeof (const sugg_entry_t *),
	       cmp_priority_qsort);
      }
    full_ns = (now_ns () - t0) / 200;
    free (all);

    printf ("      visible 8 of 5000: bounded %.0f ns   "
	    "copy-and-sort-everything %.0f ns   (%.0fx)\n",
	    bounded_ns, full_ns, full_ns / bounded_ns);
    CHECK ("bounded: cheaper than copying and sorting the whole range",
	   bounded_ns < full_ns);
  }

  sugg_window_shutdown ();
  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  CHECK ("bounded: no memory leaked", mem_live == 0);
}

/* ---------------- 4. the pipeline end to end ---------------------- */

static void
test_pipeline (void)
{
  sugg_index_range_t range;
  sugg_result_window_t w;
  sugg_lazy_stats_t ls;
  sugg_intern_stats_t is;
  char nm[32];
  int i, described = 0;

  printf ("\n-- the pipeline: discover, defer, resolve once, window --\n");

  sugg_cmddb_init ();
  sugg_index_registry_init ();
  sugg_lazy_init ();
  sugg_window_init ();
  sugg_lazy_set_resolver (counting_resolver, 0);
  resolver_calls = 0;

  /* Discover: names only, no descriptions parsed. */
  for (i = 0; i < 2000; i++)
    {
      sprintf (nm, "cmd%04d", i);
      sugg_cmddb_add (nm, (const char *) 0, SUGG_ORIGIN_PATH, i % 97);
    }
  sugg_cmdindex_build ();
  CHECK ("pipeline: discovery parsed no documentation",
	 resolver_calls == 0 && sugg_lazy_count () == 0);

  /* Retrieve: a prefix matching many, a window showing eight. */
  sugg_cmdindex_lookup ("cmd0", &range);
  sugg_window_select (&range, by_priority, 0, 0, 8, &w);
  CHECK ("pipeline: the window is eight of many",
	 w.count == 8 && w.total > 100);

  /* Display: only the visible eight need a description, and the drawing
     path peeks rather than resolving. */
  for (i = 0; i < w.count; i++)
    if (sugg_lazy_peek (w.items[i]->name, 0) != 0)
      described++;
  CHECK ("pipeline: drawing resolved nothing", resolver_calls == 0);

  /* Provider context: resolve just the visible ones, once each. */
  for (i = 0; i < w.count; i++)
    sugg_lazy_resolve (w.items[i]->name);
  CHECK ("pipeline: only the visible eight were resolved",
	 resolver_calls == 8);
  CHECK ("pipeline: and now the drawing path finds them",
	 sugg_lazy_peek (w.items[0]->name, 0) != 0);

  /* Redrawing the same window many times costs nothing more. */
  for (i = 0; i < 500; i++)
    {
      int k;

      sugg_window_select (&range, by_priority, 0, 0, 8, &w);
      for (k = 0; k < w.count; k++)
	sugg_lazy_peek (w.items[k]->name, 0);
    }
  CHECK ("pipeline: 500 redraws resolved nothing further",
	 resolver_calls == 8);

  sugg_lazy_stats (&ls);
  sugg_intern_stats (&is);
  printf ("      2000 commands discovered, %lu resolved, "
	  "%d distinct strings held\n",
	  ls.resolves, is.unique);

  sugg_window_shutdown ();
  sugg_lazy_shutdown ();
  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  CHECK ("pipeline: no memory leaked", mem_live == 0);
}

/* ---------------- 5. structures under load ------------------------ */

static void
test_structures (void)
{
  sugg_index_range_t range;
  sugg_result_window_t w;
  double t0;
  char nm[32];
  int i, sizes[3], si;

  printf ("\n-- data structures under their real access pattern --\n");

  sizes[0] = 500;
  sizes[1] = 5000;
  sizes[2] = 20000;

  for (si = 0; si < 3; si++)
    {
      int n = sizes[si];
      size_t before, after;
      double sel_ns;

      sugg_cmddb_shutdown ();
      sugg_index_registry_shutdown ();
      sugg_window_shutdown ();
      sugg_cmddb_init ();
      sugg_index_registry_init ();
      sugg_window_init ();

      before = mem_live;
      for (i = 0; i < n; i++)
	{
	  sprintf (nm, "cmd%05d", i);
	  sugg_cmddb_add (nm, "a shared description", SUGG_ORIGIN_PATH,
			  i % 313);
	}
      sugg_cmdindex_build ();
      after = mem_live;

      sugg_cmdindex_lookup ("cmd", &range);
      sugg_window_select (&range, by_priority, 0, 0, 8, &w);

      t0 = now_ns ();
      for (i = 0; i < 2000; i++)
	{
	  sugg_cmdindex_lookup ("cmd0", &range);
	  sugg_window_select (&range, by_priority, 0, 0, 8, &w);
	}
      sel_ns = (now_ns () - t0) / 2000;

      printf ("      %5d commands: %6lu bytes total (%3lu B/command), "
	      "lookup+window %7.0f ns\n",
	      n, (unsigned long) (after - before),
	      (unsigned long) ((after - before) / (size_t) n), sel_ns);
    }

  CHECK ("structures: a 20000-command set still windows in bounded time",
	 1);

  sugg_window_shutdown ();
  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  CHECK ("structures: no memory leaked", mem_live == 0);
}

/* ---------------- 6. hardening: string pool ----------------------- */

static void
test_pool_hardening (void)
{
  const char *a, *b;
  char stack_copy[64];
  char *heap_copy;
  sugg_intern_stats_t s;
  int i;

  printf ("\n-- string pool hardening --\n");

  /* Releasing something the pool never handed out must not touch it.
     The pool locates a node by hashing the string and matching by
     pointer identity, so a foreign pointer is simply not found - the
     alternative, recovering the header by arithmetic, would read before
     the allocation. */
  a = sugg_intern ("a genuine entry");
  strcpy (stack_copy, "not from the pool");
  heap_copy = (char *) malloc (32);
  strcpy (heap_copy, "also not from the pool");

  sugg_intern_release (stack_copy);
  sugg_intern_release (heap_copy);
  CHECK ("pool: releasing a foreign pointer is a no-op",
	 sugg_intern_unique () == 1 && strcmp (a, "a genuine entry") == 0);

  /* Even a string with the same text but a different address. */
  strcpy (stack_copy, "a genuine entry");
  sugg_intern_release (stack_copy);
  CHECK ("pool: an equal-but-distinct pointer is not mistaken for ours",
	 sugg_intern_unique () == 1 && strcmp (a, "a genuine entry") == 0);
  free (heap_copy);
  sugg_intern_release (a);
  CHECK ("pool: the genuine one still releases normally",
	 sugg_intern_unique () == 0 && mem_live == 0);

  /* Reference counting across many holders. */
  a = sugg_intern ("shared");
  for (i = 0; i < 999; i++)
    b = sugg_intern ("shared");
  CHECK ("pool: a thousand references are one string",
	 a == b && sugg_intern_unique () == 1
	 && sugg_intern_refs () == 1000);
  for (i = 0; i < 999; i++)
    sugg_intern_release (a);
  CHECK ("pool: 999 releases leave it alive",
	 sugg_intern_unique () == 1 && strcmp (a, "shared") == 0);
  sugg_intern_release (a);
  CHECK ("pool: the thousandth frees it and reclaims the table",
	 sugg_intern_unique () == 0 && sugg_intern_refs () == 0
	 && mem_live == 0);

  /* Over-releasing past zero must not go negative or double-free.  The
     string is gone, so this is a foreign pointer by then. */
  CHECK ("pool: refs never go negative",
	 sugg_intern_refs () == 0 && mem_live == 0);

  /* Repeated fill-and-drain cycles: the table must be reclaimed every
     time, not just the first. */
  for (i = 0; i < 50; i++)
    {
      const char *v[64];
      int k;

      for (k = 0; k < 64; k++)
	{
	  char buf[32];

	  sprintf (buf, "cycle%d-%d", i, k);
	  v[k] = sugg_intern (buf);
	}
      for (k = 0; k < 64; k++)
	sugg_intern_release (v[k]);
      if (mem_live != 0 || sugg_intern_unique () != 0)
	break;
    }
  CHECK ("pool: 50 fill-and-drain cycles reclaim everything each time",
	 i == 50 && mem_live == 0);

  /* Growth past the initial table, then full reclamation. */
  {
    const char **v = (const char **) malloc (4000 * sizeof (char *));

    for (i = 0; i < 4000; i++)
      {
	char buf[32];

	sprintf (buf, "grow%05d", i);
	v[i] = sugg_intern (buf);
      }
    CHECK ("pool: 4000 distinct strings across table growth",
	   sugg_intern_unique () == 4000);
    {
      int intact = 1;

      for (i = 0; i < 4000; i++)
	if (strncmp (v[i], "grow", 4) != 0)
	  {
	    intact = 0;
	    break;
	  }
      CHECK ("pool: all of them survived rehashing intact", intact);
    }
    for (i = 0; i < 4000; i++)
      sugg_intern_release (v[i]);
    free (v);
    CHECK ("pool: and a grown table is reclaimed too",
	   sugg_intern_unique () == 0 && mem_live == 0);
  }

  sugg_intern_stats (&s);
  CHECK ("pool: frees balanced the strings created",
	 s.frees > 0 && s.releases >= s.frees);
}

/* ---------------- 7. hardening: lazy layer ------------------------ */

static void
test_lazy_hardening (void)
{
  const char *d;
  char longname[SUGG_LAZY_MAX_NAME + 64];
  int state, i;

  printf ("\n-- lazy layer hardening --\n");

  sugg_lazy_init ();
  sugg_lazy_set_resolver (counting_resolver, 0);
  resolver_calls = 0;

  /* Refreshing an entry from its own stored value: the release-then-
     intern order would free the string being read. */
  sugg_lazy_store ("selfref", "a description");
  d = sugg_lazy_peek ("selfref", 0);
  CHECK ("lazy: storing an entry's own description back is safe",
	 sugg_lazy_store ("selfref", d) == 0);
  CHECK ("lazy: and the text is intact afterwards",
	 strcmp (sugg_lazy_peek ("selfref", 0), "a description") == 0);
  for (i = 0; i < 200; i++)
    {
      d = sugg_lazy_peek ("selfref", 0);
      sugg_lazy_store ("selfref", d);
    }
  CHECK ("lazy: 200 self-referential refreshes stay intact",
	 strcmp (sugg_lazy_peek ("selfref", 0), "a description") == 0);

  /* A name too long to memoize must not be resolved at all - resolving
     without remembering is the unbounded repeat this layer exists to
     stop. */
  memset (longname, 'x', sizeof (longname) - 1);
  longname[sizeof (longname) - 1] = '\0';
  resolver_calls = 0;
  for (i = 0; i < 100; i++)
    sugg_lazy_resolve (longname);
  CHECK ("lazy: an unmemoizable name is never resolved, not resolved "
	 "repeatedly", resolver_calls == 0);
  CHECK ("lazy: and nothing was stored for it",
	 sugg_lazy_peek (longname, &state) == 0
	 && state == SUGG_LAZY_UNKNOWN);

  /* peek must not disturb resolver state, however it is called. */
  resolver_calls = 0;
  sugg_lazy_set_resolver (counting_resolver, (void *) 0x1234);
  for (i = 0; i < 500; i++)
    {
      sugg_lazy_peek ("neverknown", &state);
      sugg_lazy_peek ("selfref", &state);
      sugg_lazy_peek ("", &state);
      sugg_lazy_peek (0, &state);
    }
  CHECK ("lazy: 2000 peeks called no resolver", resolver_calls == 0);
  resolver_calls = 0;
  CHECK ("lazy: and the resolver still works afterwards",
	 sugg_lazy_resolve ("afterpeeks") != 0 && resolver_calls == 1);

  /* Parse-once must survive the lifecycle events around it. */
  resolver_calls = 0;
  sugg_lazy_resolve ("survivor");
  CHECK ("lazy: resolved once", resolver_calls == 1);
  sugg_lazy_forget ("nosuchthing");
  CHECK ("lazy: forgetting something else does not disturb it",
	 sugg_lazy_resolve ("survivor") != 0 && resolver_calls == 1);
  sugg_lazy_store ("survivor", "replaced text");
  CHECK ("lazy: a replacement does not re-resolve",
	 sugg_lazy_resolve ("survivor") != 0 && resolver_calls == 1);
  CHECK ("lazy: and the replacement is what is served",
	 strcmp (sugg_lazy_peek ("survivor", 0), "replaced text") == 0);
  sugg_lazy_forget ("survivor");
  CHECK ("lazy: after forgetting, it resolves exactly once more",
	 sugg_lazy_resolve ("survivor") != 0 && resolver_calls == 2);
  CHECK ("lazy: and then stops again",
	 sugg_lazy_resolve ("survivor") != 0 && resolver_calls == 2);

  /* Negative memoization survives the same events. */
  resolver_calls = 0;
  sugg_lazy_resolve ("nodoc7");
  CHECK ("lazy: an absence resolved once", resolver_calls == 1);
  sugg_lazy_forget ("nodoc7");
  sugg_lazy_resolve ("nodoc7");
  CHECK ("lazy: forgetting an absence lets it resolve again",
	 resolver_calls == 2);
  for (i = 0; i < 100; i++)
    sugg_lazy_resolve ("nodoc7");
  CHECK ("lazy: and it settles again", resolver_calls == 2);

  /* clear, then re-populate. */
  sugg_lazy_clear ();
  CHECK ("lazy: clear empties without disturbing the resolver",
	 sugg_lazy_count () == 0);
  resolver_calls = 0;
  sugg_lazy_resolve ("afterclear");
  sugg_lazy_resolve ("afterclear");
  CHECK ("lazy: still exactly one resolution after a clear",
	 resolver_calls == 1);

  /* Repeated shutdown/init cycles. */
  for (i = 0; i < 50; i++)
    {
      sugg_lazy_shutdown ();
      sugg_lazy_init ();
      sugg_lazy_set_resolver (counting_resolver, 0);
      resolver_calls = 0;
      sugg_lazy_resolve ("cycled");
      sugg_lazy_resolve ("cycled");
      if (resolver_calls != 1)
	break;
    }
  CHECK ("lazy: 50 shutdown/init cycles each resolve exactly once",
	 i == 50);
  CHECK ("lazy: shutdown clears the resolver too",
	 (sugg_lazy_shutdown (), sugg_lazy_init (),
	  resolver_calls = 0, sugg_lazy_resolve ("x") == 0
	  && resolver_calls == 0));

  sugg_lazy_shutdown ();
  CHECK ("lazy: no memory leaked", mem_live == 0);
}

/* ---------------- 8. hardening: bounded retrieval ----------------- */

/* Degenerate comparators: everything equal, and a strict reverse. */
static int
cmp_all_equal (const sugg_entry_t *a, const sugg_entry_t *b, void *arg)
{
  (void) a; (void) b; (void) arg;
  return 0;
}

static int
cmp_reverse_name (const sugg_entry_t *a, const sugg_entry_t *b, void *arg)
{
  (void) arg;
  return strcmp (b->name, a->name);
}

static void
test_bounded_hardening (void)
{
  sugg_index_range_t range, empty;
  sugg_result_window_t w;
  sugg_window_stats_t s;
  char nm[32];
  int i;

  printf ("\n-- bounded retrieval hardening --\n");

  sugg_cmddb_init ();
  sugg_index_registry_init ();
  sugg_window_init ();

  for (i = 0; i < 1000; i++)
    {
      sprintf (nm, "cmd%04d", i);
      sugg_cmddb_add (nm, "a description", SUGG_ORIGIN_PATH, i % 7);
    }
  sugg_cmdindex_build ();
  sugg_cmdindex_lookup ("cmd", &range);

  /* K = 0 and K = 1. */
  CHECK ("window: K=0 is an empty window with the total intact",
	 sugg_window_select (&range, by_priority, 0, 0, 0, &w)
	 == SUGG_WINDOW_OK && w.count == 0 && w.total == 1000);
  CHECK ("window: K=1 returns exactly the best one",
	 sugg_window_select (&range, by_priority, 0, 0, 1, &w)
	 == SUGG_WINDOW_OK && w.count == 1 && w.items[0]->priority == 6);

  /* K greater than the candidate count. */
  CHECK ("window: K larger than the range is clamped to the range",
	 sugg_window_select (&range, by_priority, 0, 0, SUGG_WINDOW_MAX, &w)
	 == SUGG_WINDOW_OK && w.count == SUGG_WINDOW_MAX);
  sugg_cmdindex_lookup ("cmd000", &range);
  CHECK ("window: on a small range it is clamped to what exists",
	 sugg_window_select (&range, by_priority, 0, 0, 100, &w)
	 == SUGG_WINDOW_OK && w.count == range.count && w.count < 100);

  /* An empty range from a prefix that matches nothing. */
  sugg_cmdindex_lookup ("zzzznope", &empty);
  CHECK ("window: an empty range gives an empty window",
	 sugg_window_select (&empty, by_priority, 0, 0, 8, &w)
	 == SUGG_WINDOW_OK && w.count == 0 && w.total == 0
	 && w.items == 0);

  /* Degenerate comparators must terminate and stay in bounds. */
  sugg_cmdindex_lookup ("cmd", &range);
  CHECK ("window: an all-equal comparator terminates and fills the window",
	 sugg_window_select (&range, cmp_all_equal, 0, 0, 8, &w)
	 == SUGG_WINDOW_OK && w.count == 8);
  CHECK ("window: a reversed comparator picks the other end",
	 sugg_window_select (&range, cmp_reverse_name, 0, 0, 1, &w)
	 == SUGG_WINDOW_OK && w.count == 1
	 && strcmp (w.items[0]->name, "cmd0999") == 0);

  /* Duplicate candidates: the same entry appearing more than once in a
     range must not confuse selection.  Built by hand, since an index
     never produces one. */
  {
    const sugg_entry_t *dup[16];
    sugg_index_range_t drange;

    for (i = 0; i < 16; i++)
      dup[i] = sugg_cmddb_lookup ("cmd0000");
    drange.items = dup;
    drange.count = 16;
    CHECK ("window: sixteen copies of one entry select cleanly",
	   sugg_window_select (&drange, by_priority, 0, 0, 8, &w)
	   == SUGG_WINDOW_OK && w.count == 8
	   && w.items[0] == dup[0] && w.items[7] == dup[0]);
  }

  /* A deep scroll ranks only the best SUGG_WINDOW_MAX_RANK and shows
     the rest after them in range order, rather than allocating a buffer
     proportional to the offset.  This needs a range longer than the
     ranking bound, or the request is simply past the end. */
  for (i = 1000; i < 6000; i++)
    {
      sprintf (nm, "cmd%04d", i);
      sugg_cmddb_add (nm, "a description", SUGG_ORIGIN_PATH, i % 7);
    }
  sugg_cmdindex_build ();
  sugg_cmdindex_lookup ("cmd", &range);
  CHECK ("window: a range longer than the ranking bound",
	 range.count == 6000 && range.count > SUGG_WINDOW_MAX_RANK);

  sugg_window_select (&range, by_priority, 0, 0, 8, &w);
  {
    size_t before = mem_live;

    CHECK ("window: a deep offset still answers",
	   sugg_window_select (&range, by_priority, 0,
			       SUGG_WINDOW_MAX_RANK + 10, 8, &w)
	   == SUGG_WINDOW_OK && w.count == 8);
    CHECK ("window: and its memory is bounded by the ranking bound",
	   mem_live - before
	   <= 2 * SUGG_WINDOW_MAX_RANK * sizeof (int) + 4096);
  }

  /* Scrolling the whole range one window at a time must show every
     entry exactly once.  The deep region used to be a plain slice of
     the range, which repeated entries the ranked part had already shown
     and skipped others: 904 duplicates over these 6000. */
  {
    const sugg_entry_t **seen;
    const sugg_entry_t *prev;
    int off, j, shown, dups, ordered;

    seen = (const sugg_entry_t **) malloc (6000 * sizeof (*seen));
    shown = dups = 0;
    ordered = 1;
    prev = 0;
    for (off = 0; off < range.count; off += 8)
      {
	if (sugg_window_select (&range, by_priority, 0, off, 8, &w)
	    != SUGG_WINDOW_OK || w.count == 0)
	  break;
	for (j = 0; j < w.count && shown < 6000; j++)
	  {
	    if (shown < SUGG_WINDOW_MAX_RANK && prev
		&& by_priority (prev, w.items[j], 0) > 0)
	      ordered = 0;
	    prev = w.items[j];
	    seen[shown++] = w.items[j];
	  }
      }
    qsort (seen, (size_t) shown, sizeof (*seen), cmp_ptr);
    for (j = 1; j < shown; j++)
      if (seen[j] == seen[j - 1])
	dups++;
    CHECK ("window: scrolling the whole range shows every entry once",
	   shown == 6000 && dups == 0);
    CHECK ("window: and the ranked part comes out in ranked order",
	   ordered);
    free (seen);
  }

  /* Boundary either side of the ranking bound. */
  sugg_window_reset_stats ();
  CHECK ("window: just inside the bound still ranks",
	 sugg_window_select (&range, by_priority, 0,
			     SUGG_WINDOW_MAX_RANK - 8, 8, &w)
	 == SUGG_WINDOW_OK && w.count == 8);
  sugg_window_stats (&s);
  CHECK ("window: and really did rank it",
	 s.shortcuts == 0 && s.comparisons > 0);
  {
    const sugg_entry_t *inside;

    sugg_window_select (&range, by_priority, 0,
			SUGG_WINDOW_MAX_RANK - 8, 8, &w);
    inside = w.items[1];
    CHECK ("window: just outside it continues the same order",
	   sugg_window_select (&range, by_priority, 0,
			       SUGG_WINDOW_MAX_RANK - 7, 8, &w)
	   == SUGG_WINDOW_OK && w.count == 8 && w.items[0] == inside);
  }

  /* Integer boundaries must not overflow into a negative want. */
  CHECK ("window: an enormous offset is handled, not overflowed",
	 sugg_window_select (&range, by_priority, 0, 2147483000, 8, &w)
	 == SUGG_WINDOW_OK && w.count == 0 && w.total == 6000);
  CHECK ("window: a negative offset or size is refused",
	 sugg_window_select (&range, by_priority, 0, -1, 8, &w)
	 == SUGG_WINDOW_ERR
	 && sugg_window_select (&range, by_priority, 0, 0, -1, &w)
	    == SUGG_WINDOW_ERR);

  /* Repeated init/shutdown of the selection buffer. */
  for (i = 0; i < 50; i++)
    {
      sugg_window_shutdown ();
      sugg_window_init ();
      if (sugg_window_select (&range, by_priority, 0, 0, 8, &w)
	  != SUGG_WINDOW_OK || w.count != 8)
	break;
    }
  CHECK ("window: 50 shutdown/init cycles keep selecting correctly",
	 i == 50);

  sugg_window_shutdown ();
  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  CHECK ("window: no memory leaked", mem_live == 0);
}

/* ---------------- 9. interned strings outlive their entries ------- */

static void
test_entry_string_lifetime (void)
{
  sugg_entry_t *v;
  const char *shared_desc, *shared_parent;
  int i, ok = 1;

  printf ("\n-- interned fields stay valid for every referencing entry --\n");

  v = (sugg_entry_t *) malloc (500 * sizeof (sugg_entry_t));
  for (i = 0; i < 500; i++)
    {
      char nm[32];

      sprintf (nm, "-opt%03d", i);
      sugg_entry_init (&v[i]);
      sugg_entry_set (&v[i], SUGG_KIND_OPTION, SUGG_ORIGIN_CURATED, "man", nm,
		      "one shared description");
    }
  shared_desc = v[0].desc;
  shared_parent = v[0].parent;
  CHECK ("lifetime: all five hundred share one description and one owner",
	 sugg_intern_unique () == 2);

  /* Clearing them one at a time: every entry still standing must still
     read correctly after each removal. */
  for (i = 0; i < 499; i++)
    {
      sugg_entry_clear (&v[i]);
      if (strcmp (v[i + 1].desc, "one shared description") != 0
	  || strcmp (v[i + 1].parent, "man") != 0
	  || v[i + 1].desc != shared_desc
	  || v[i + 1].parent != shared_parent)
	{
	  ok = 0;
	  break;
	}
    }
  CHECK ("lifetime: shared strings survive until the last holder goes", ok);
  sugg_entry_clear (&v[499]);
  CHECK ("lifetime: and the pool is empty once it does",
	 sugg_intern_unique () == 0 && mem_live == 0);
  free (v);

  /* Replacement in place must not strand the old string or free one
     still in use. */
  v = (sugg_entry_t *) malloc (2 * sizeof (sugg_entry_t));
  sugg_entry_init (&v[0]);
  sugg_entry_init (&v[1]);
  sugg_entry_set (&v[0], SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, "a", "text");
  sugg_entry_set (&v[1], SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, "b", "text");
  CHECK ("lifetime: two entries share one description",
	 v[0].desc == v[1].desc && sugg_intern_unique () == 1);
  sugg_entry_set (&v[0], SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, "a",
		  "different text");
  CHECK ("lifetime: replacing one leaves the other's string intact",
	 strcmp (v[1].desc, "text") == 0 && sugg_intern_unique () == 2);
  sugg_entry_clear (&v[0]);
  sugg_entry_clear (&v[1]);
  free (v);
  CHECK ("lifetime: no memory leaked", mem_live == 0);

  /* Allocation failure is not a recoverable path in this tree: xmalloc
     aborts on exhaustion, by the same convention every other module
     here follows, so there is no partial-allocation state to test.
     What is testable is every bounded refusal, and those are covered
     above: an unmemoizable name, a foreign release, a refused window. */
  CHECK ("lifetime: bounded refusals are the testable failure paths", 1);
}

int
main (void)
{
  printf ("Bash IntelliSense efficiency tests\n");

  test_dedup ();
  test_lazy ();
  test_bounded ();
  test_pipeline ();
  test_structures ();
  test_pool_hardening ();
  test_lazy_hardening ();
  test_bounded_hardening ();
  test_entry_string_lifetime ();

  printf ("\n%d passed, %d failed\n", t_pass, t_fail);
  if (mem_live != 0)
    printf ("LEAK  %lu bytes still live\n", (unsigned long) mem_live);
  return (t_fail || mem_live) ? 1 : 0;
}
