/* lifetime_test.c -- ownership and lifetime regression tests for the
   Bash IntelliSense data layer.

   These exist because the prefix index holds borrowed pointers into
   database entries, and the first code written against that design got
   the detach/free order backwards and read freed memory.  The fix moved
   the ordering guarantee inside the owners: a database announces a
   removal before it frees, and the index detaches from the
   announcement.  So the property under test here is not "the right
   order works" - it is "no order a caller can choose is wrong".

   Every test is written to *dereference* what it is checking rather
   than merely inspect a pointer value, because a stale pointer that is
   never followed proves nothing.  Run under AddressSanitizer: see
   tests/intellisense/run.sh, which builds this both plain and
   sanitized.                                                          */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "suggmodel.h"
#include "dbversion.h"
#include "datastore.h"
#include "suggdb.h"
#include "suggcache.h"
#include "prefixidx.h"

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

/* Walk a range and touch every string in it.  This is the operation
   that turns a stale pointer into an ASan report, so the tests below
   call it rather than trusting counts. */
static int
touch_range (const sugg_index_range_t *r)
{
  int i, n = 0;

  for (i = 0; i < r->count; i++)
    {
      const sugg_entry_t *e = r->items[i];

      if (e == 0 || e->name == 0)
	return -1;
      n += (int) strlen (e->name);
      if (e->desc)
	n += (int) strlen (e->desc);
      if (e->parent)
	n += (int) strlen (e->parent);
      if (e->kind <= SUGG_KIND_UNKNOWN || e->kind >= SUGG_KIND_MAX)
	return -1;
    }
  return n;
}

/* Touch every entry the command index can reach, across the alphabet. */
static int
sweep_command_index (void)
{
  sugg_index_range_t r;
  char pfx[2];
  int c, total = 0, t;

  sugg_cmdindex_lookup ("", &r);
  t = touch_range (&r);
  if (t < 0)
    return -1;
  total += t;
  for (c = 'a'; c <= 'z'; c++)
    {
      pfx[0] = (char) c;
      pfx[1] = '\0';
      sugg_cmdindex_lookup (pfx, &r);
      t = touch_range (&r);
      if (t < 0)
	return -1;
      total += t;
    }
  return total;
}

static void
fresh_all (void)
{
  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();
  sugg_cmddb_init ();
  sugg_optdb_init ();
  sugg_index_registry_init ();
}

/* ---------- 1. the original defect, reproduced verbatim ----------- */

static void
test_original_sequence (void)
{
  sugg_index_range_t r;

  printf ("\n-- the original use-after-free sequence --\n");

  fresh_all ();
  sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("make", "Build from a makefile", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("make2", "A second make", SUGG_ORIGIN_PATH, 0);
  sugg_cmdindex_build ();

  /* This is the sequence that crashed: the database frees the entry
     first, and the index is left holding it.  Under the fix the removal
     detaches the index on the way through, so the lookup afterwards -
     which dereferences every name it finds - is safe. */
  sugg_cmddb_remove ("make2");

  sugg_cmdindex_lookup ("ma", &r);
  CHECK ("original: lookup after database-first removal is safe",
	 touch_range (&r) > 0);
  CHECK ("original: the removed entry is gone from the index",
	 r.count == 2);
  CHECK ("original: and the survivors are the right ones",
	 strcmp (r.items[0]->name, "make") == 0
	 && strcmp (r.items[1]->name, "man") == 0);
  CHECK ("original: the index count agrees", sugg_cmdindex_count () == 2);

  /* The old manual detach is now redundant, and must be harmless. */
  CHECK ("original: a redundant explicit detach is a no-op",
	 sugg_cmdindex_remove ("make2") == SUGG_INDEX_ABSENT);
  sugg_cmdindex_lookup ("ma", &r);
  CHECK ("original: still safe after the redundant detach",
	 touch_range (&r) > 0 && r.count == 2);

  /* And the other order - detach first, then remove - still works, so
     existing callers written against the old contract are not broken. */
  sugg_cmdindex_remove ("make");
  sugg_cmddb_remove ("make");
  sugg_cmdindex_lookup ("ma", &r);
  CHECK ("original: index-first removal still works",
	 touch_range (&r) >= 0 && r.count == 1);

  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();
  CHECK ("original: no memory leaked", mem_live == 0);
}

/* ---------- 2. every teardown order ------------------------------- */

static void
test_teardown_orders (void)
{
  sugg_index_range_t r;
  int i;

  printf ("\n-- no teardown order is wrong --\n");

  /* Database cleared while the index is live. */
  fresh_all ();
  for (i = 0; i < 200; i++)
    {
      char nm[32];

      sprintf (nm, "cmd%03d", i);
      sugg_cmddb_add (nm, "a description", SUGG_ORIGIN_PATH, 0);
    }
  sugg_cmdindex_build ();
  sugg_cmddb_clear ();
  sugg_cmdindex_lookup ("cmd", &r);
  CHECK ("teardown: clear detaches the index",
	 r.count == 0 && touch_range (&r) == 0);
  CHECK ("teardown: sweeping the emptied index is safe",
	 sweep_command_index () == 0);

  /* Database shut down before the registry. */
  fresh_all ();
  for (i = 0; i < 200; i++)
    {
      char nm[32];

      sprintf (nm, "cmd%03d", i);
      sugg_cmddb_add (nm, "a description", SUGG_ORIGIN_PATH, 0);
    }
  sugg_cmdindex_build ();
  sugg_cmddb_shutdown ();
  CHECK ("teardown: database-then-registry leaves nothing dangling",
	 sweep_command_index () == 0);
  sugg_index_registry_shutdown ();
  sugg_optdb_shutdown ();
  CHECK ("teardown: database-then-registry frees everything",
	 mem_live == 0);

  /* Registry shut down before the database - the announcement then
     arrives with nobody listening, which must also be safe. */
  fresh_all ();
  for (i = 0; i < 200; i++)
    {
      char nm[32];

      sprintf (nm, "cmd%03d", i);
      sugg_cmddb_add (nm, "a description", SUGG_ORIGIN_PATH, 0);
    }
  sugg_cmdindex_build ();
  sugg_index_registry_shutdown ();
  sugg_cmddb_remove ("cmd000");	/* announces into an empty slot */
  sugg_cmddb_clear ();
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();
  CHECK ("teardown: registry-then-database is safe too", mem_live == 0);

  /* Repeated init/shutdown cycles must not accumulate or double-free. */
  for (i = 0; i < 20; i++)
    {
      fresh_all ();
      sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED, 0);
      sugg_cmdindex_build ();
      sugg_cmdindex_lookup ("m", &r);
      if (touch_range (&r) <= 0)
	break;
      if (i % 2)
	{
	  sugg_cmddb_shutdown ();
	  sugg_index_registry_shutdown ();
	}
      else
	{
	  sugg_index_registry_shutdown ();
	  sugg_cmddb_shutdown ();
	}
      sugg_optdb_shutdown ();
    }
  CHECK ("teardown: 20 alternating init/shutdown cycles", i == 20);
  CHECK ("teardown: no memory leaked", mem_live == 0);
}

/* ---------- 3. replacement leaves no stale pointer ---------------- */

static void
test_replacement (void)
{
  sugg_index_range_t r;
  const sugg_entry_t *before, *after;
  int i;

  printf ("\n-- replacement --\n");

  fresh_all ();
  sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("make", "Build from a makefile", SUGG_ORIGIN_CURATED, 0);
  sugg_cmdindex_build ();

  before = sugg_cmddb_lookup ("man");

  /* A replacement keeps the entry's address and swaps the strings
     inside it.  The index pointer therefore stays valid - and must now
     see the new text, not the old, freed text. */
  sugg_cmddb_add ("man", "An interface to the system reference manuals",
		  SUGG_ORIGIN_CURATED, 7);
  after = sugg_cmddb_lookup ("man");

  CHECK ("replace: the entry keeps its address", before == after);
  sugg_cmdindex_lookup ("man", &r);
  CHECK ("replace: the index still resolves it", r.count == 1);
  CHECK ("replace: through the index, the new text is visible",
	 touch_range (&r) > 0
	 && strcmp (r.items[0]->desc,
		    "An interface to the system reference manuals") == 0
	 && r.items[0]->priority == 7);

  /* Repeated replacement, dereferencing after each one: this is where a
     freed-then-reread description would show up. */
  for (i = 0; i < 500; i++)
    {
      char desc[64];

      sprintf (desc, "description revision %d", i);
      sugg_cmddb_add ("man", desc, SUGG_ORIGIN_CURATED, i);
      sugg_cmdindex_lookup ("man", &r);
      if (touch_range (&r) <= 0 || r.count != 1)
	break;
      if (strcmp (r.items[0]->desc, desc) != 0)
	break;
    }
  CHECK ("replace: 500 replacements all visible through the index",
	 i == 500);
  CHECK ("replace: the index did not grow", sugg_cmdindex_count () == 2);

  /* Option replacement, same property. */
  sugg_optdb_add ("man", "-k", "Search manual page names", 0, 0);
  sugg_optindex_build ("man");
  sugg_optdb_add ("man", "-k", "Search the short descriptions",
		  SUGG_META_TAKES_ARG, 2);
  sugg_optindex_lookup ("man", "-k", &r);
  CHECK ("replace: an option replacement is visible through its index",
	 r.count == 1 && touch_range (&r) > 0
	 && strcmp (r.items[0]->desc, "Search the short descriptions") == 0);

  /* Self-referential update: change one field using the entry's own
     strings as input.  Copying before freeing is what makes this
     legal. */
  {
    sugg_entry_t e;

    sugg_entry_init (&e);
    sugg_entry_set (&e, SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, "self",
		    "original");
    CHECK ("replace: an entry can be updated from its own fields",
	   sugg_entry_set (&e, SUGG_KIND_COMMAND, SUGG_ORIGIN_CURATED,
			   e.parent, e.name, e.desc) == 0
	   && strcmp (e.name, "self") == 0
	   && strcmp (e.desc, "original") == 0);
    sugg_entry_clear (&e);
  }

  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();
  CHECK ("replace: no memory leaked", mem_live == 0);
}

/* ---------- 4. option scopes ------------------------------------- */

static void
test_option_lifetimes (void)
{
  sugg_index_range_t r;
  int i;

  printf ("\n-- option index lifetimes --\n");

  fresh_all ();
  sugg_optdb_add ("man", "-a", "Display all matching manual pages", 0, 0);
  sugg_optdb_add ("man", "-k", "Search manual page names", 0, 0);
  sugg_optdb_add ("man", "-w", "Show location of manual pages", 0, 0);
  sugg_optdb_add ("ls", "-a", "Do not ignore entries starting with .", 0, 0);
  sugg_optdb_add ("ls", "-l", "Use a long listing format", 0, 0);
  sugg_optindex_build ("man");
  sugg_optindex_build ("ls");

  /* Database-first removal of a single option. */
  sugg_optdb_remove ("man", "-w");
  sugg_optindex_lookup ("man", "-", &r);
  CHECK ("option: database-first removal detaches the index",
	 r.count == 2 && touch_range (&r) > 0);
  sugg_optindex_lookup ("ls", "-", &r);
  CHECK ("option: the other command's index is untouched",
	 r.count == 2 && touch_range (&r) > 0);

  /* Removing a whole command's options detaches only that command. */
  sugg_optdb_remove_command ("man");
  sugg_optindex_lookup ("man", "-", &r);
  CHECK ("option: remove_command detaches that command's index",
	 r.count == 0 && touch_range (&r) == 0);
  sugg_optindex_lookup ("ls", "-", &r);
  CHECK ("option: and leaves the other's alone",
	 r.count == 2 && touch_range (&r) > 0);

  /* Clearing the option database detaches every option index. */
  sugg_optdb_add ("man", "-k", "Search manual page names", 0, 0);
  sugg_optindex_build ("man");
  sugg_optdb_clear ();
  sugg_optindex_lookup ("man", "-", &r);
  CHECK ("option: clear detaches every option index",
	 r.count == 0 && touch_range (&r) == 0);
  sugg_optindex_lookup ("ls", "-", &r);
  CHECK ("option: including the ones for other commands",
	 r.count == 0 && touch_range (&r) == 0);

  /* Churn across many commands with interleaved lookups. */
  for (i = 0; i < 300; i++)
    {
      char cmd[32], opt[32];

      sprintf (cmd, "c%02d", i % 20);
      sprintf (opt, "--o%03d", i);
      sugg_optdb_add (cmd, opt, "an option", 0, 0);
      sugg_optindex_build (cmd);
      sugg_optindex_lookup (cmd, "--", &r);
      if (touch_range (&r) < 0)
	break;
      if (i % 4 == 0)
	{
	  sugg_optdb_remove (cmd, opt);
	  sugg_optindex_lookup (cmd, "--", &r);
	  if (touch_range (&r) < 0)
	    break;
	}
      if (i % 11 == 0)
	{
	  sugg_optdb_remove_command (cmd);
	  sugg_optindex_lookup (cmd, "--", &r);
	  if (touch_range (&r) < 0)
	    break;
	}
    }
  CHECK ("option: 300 rounds of add/build/remove churn", i == 300);

  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();
  CHECK ("option: no memory leaked", mem_live == 0);
}

/* ---------- 5. cache eviction detaches the directory index -------- */

static void
test_cache_eviction (void)
{
  sugg_cache_config_t cfg;
  sugg_index_range_t r;
  const sugg_cache_result_t *cr;
  sugg_entry_t listing[6];
  char nm[32];
  int i;

  printf ("\n-- cache eviction --\n");

  fresh_all ();
  cfg.max_entries = 4;
  cfg.max_bytes = 0;
  sugg_cache_init (&cfg);

  for (i = 0; i < 6; i++)
    {
      sprintf (nm, "Dir%d", i);
      sugg_entry_init (&listing[i]);
      sugg_entry_set (&listing[i], SUGG_KIND_DIRECTORY,
		      SUGG_ORIGIN_FILESYSTEM, 0, nm, "directory");
    }

  /* Put a listing in the cache, then index the cache's own copy - the
     arrangement in which an eviction would leave the index holding
     freed entries. */
  sugg_cache_store (SUGG_KIND_DIRECTORY, "/home/pr", "", listing, 6,
		    SUGG_ORIGIN_FILESYSTEM);
  cr = sugg_cache_lookup (SUGG_KIND_DIRECTORY, "/home/pr", "");
  CHECK ("evict: the cache holds the listing", cr != 0 && cr->count == 6);
  sugg_dirindex_build ("/home/pr", 1700000000L, cr->items, cr->count);
  sugg_dirindex_lookup ("/home/pr", "Dir", 1700000000L, &r);
  CHECK ("evict: the index resolves the cached listing",
	 r.count == 6 && touch_range (&r) > 0);

  /* Push it out of the cache with unrelated stores. */
  for (i = 0; i < 8; i++)
    {
      sprintf (nm, "/other%d", i);
      sugg_cache_store (SUGG_KIND_DIRECTORY, nm, "", listing, 2,
		        SUGG_ORIGIN_FILESYSTEM);
    }
  CHECK ("evict: the cached listing was evicted",
	 sugg_cache_lookup (SUGG_KIND_DIRECTORY, "/home/pr", "") == 0);
  CHECK ("evict: the eviction dropped the index that borrowed it",
	 sugg_dirindex_lookup ("/home/pr", "Dir", 1700000000L, &r)
	 != SUGG_INDEX_OK && r.count == 0 && touch_range (&r) == 0);

  /* Replacement in place frees the old items too. */
  sugg_cache_store (SUGG_KIND_DIRECTORY, "/var", "", listing, 6,
		    SUGG_ORIGIN_FILESYSTEM);
  cr = sugg_cache_lookup (SUGG_KIND_DIRECTORY, "/var", "");
  sugg_dirindex_build ("/var", 1700000000L, cr->items, cr->count);
  sugg_cache_store (SUGG_KIND_DIRECTORY, "/var", "", listing, 3,
		    SUGG_ORIGIN_FILESYSTEM);
  CHECK ("evict: replacing a cached result detaches the index",
	 sugg_dirindex_lookup ("/var", "Dir", 1700000000L, &r)
	 != SUGG_INDEX_OK && r.count == 0);

  /* Clear and shutdown must detach as well. */
  sugg_cache_store (SUGG_KIND_DIRECTORY, "/etc", "", listing, 4,
		    SUGG_ORIGIN_FILESYSTEM);
  cr = sugg_cache_lookup (SUGG_KIND_DIRECTORY, "/etc", "");
  sugg_dirindex_build ("/etc", 1700000000L, cr->items, cr->count);
  sugg_cache_clear ();
  CHECK ("evict: clearing the cache detaches the index",
	 sugg_dirindex_lookup ("/etc", "Dir", 1700000000L, &r)
	 != SUGG_INDEX_OK && r.count == 0);

  sugg_cache_store (SUGG_KIND_DIRECTORY, "/opt", "", listing, 4,
		    SUGG_ORIGIN_FILESYSTEM);
  cr = sugg_cache_lookup (SUGG_KIND_DIRECTORY, "/opt", "");
  sugg_dirindex_build ("/opt", 1700000000L, cr->items, cr->count);
  sugg_cache_shutdown ();
  CHECK ("evict: shutting the cache down detaches the index",
	 sugg_dirindex_lookup ("/opt", "Dir", 1700000000L, &r)
	 != SUGG_INDEX_OK && r.count == 0);

  /* Sustained: index every listing, let the LRU churn, dereference
     whatever survives after each round. */
  sugg_cache_init (&cfg);
  for (i = 0; i < 400; i++)
    {
      int k;

      sprintf (nm, "/d%03d", i);
      sugg_cache_store (SUGG_KIND_DIRECTORY, nm, "", listing, 6,
			SUGG_ORIGIN_FILESYSTEM);
      cr = sugg_cache_lookup (SUGG_KIND_DIRECTORY, nm, "");
      if (cr == 0)
	break;
      sugg_dirindex_build (nm, 1700000000L, cr->items, cr->count);
      for (k = 0; k <= i && k < 6; k++)
	{
	  char q[32];

	  sprintf (q, "/d%03d", i - k);
	  if (sugg_dirindex_lookup (q, "Dir", 1700000000L, &r)
	      == SUGG_INDEX_OK && touch_range (&r) < 0)
	    {
	      i = -1;
	      break;
	    }
	}
      if (i < 0)
	break;
    }
  CHECK ("evict: 400 rounds of cache churn under an index", i == 400);

  sugg_cache_shutdown ();
  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();
  for (i = 0; i < 6; i++)
    sugg_entry_clear (&listing[i]);
  CHECK ("evict: no memory leaked", mem_live == 0);
}

/* ---------- 6. rebuild and reload -------------------------------- */

static void
test_rebuild_and_reload (void)
{
  sugg_index_range_t r;
  int i;

  printf ("\n-- rebuild and persistent-cache reload --\n");

  fresh_all ();
  for (i = 0; i < 100; i++)
    {
      char nm[32];

      sprintf (nm, "cmd%03d", i);
      sugg_cmddb_add (nm, "a description", SUGG_ORIGIN_PATH, 0);
    }
  sugg_cmdindex_build ();

  /* Rebuilding over a live index replaces every pointer; the old array
     contents must not be read afterwards. */
  for (i = 0; i < 50; i++)
    {
      sugg_cmdindex_build ();
      sugg_cmdindex_lookup ("cmd0", &r);
      if (touch_range (&r) <= 0)
	break;
    }
  CHECK ("rebuild: 50 rebuilds with interleaved lookups", i == 50);

  /* Rebuild after the database shrank underneath it. */
  for (i = 0; i < 50; i++)
    {
      char nm[32];

      sprintf (nm, "cmd%03d", i);
      sugg_cmddb_remove (nm);
    }
  sugg_cmdindex_lookup ("cmd", &r);
  CHECK ("rebuild: the index tracked 50 removals",
	 r.count == 50 && touch_range (&r) > 0);
  sugg_cmdindex_build ();
  sugg_cmdindex_lookup ("cmd", &r);
  CHECK ("rebuild: an explicit rebuild agrees",
	 r.count == 50 && touch_range (&r) > 0);

  /* A persistent-cache reload is a run of ordinary adds, so the index
     has to end up describing what the database now holds - both the
     entries that were replaced and the ones that are new. */
  for (i = 0; i < 100; i++)
    {
      char nm[32], desc[48];

      sprintf (nm, "cmd%03d", i);
      sprintf (desc, "reloaded %d", i);
      sugg_cmddb_add (nm, desc, SUGG_ORIGIN_CURATED, 0);
    }
  sugg_cmdindex_lookup ("cmd", &r);
  CHECK ("reload: the index picked up every reloaded command",
	 r.count == 100 && touch_range (&r) > 0);
  CHECK ("reload: and shows the reloaded text",
	 strcmp (r.items[0]->desc, "reloaded 0") == 0);
  CHECK ("reload: the index matches the database",
	 sugg_cmdindex_count () == sugg_cmddb_count ());

  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();
  CHECK ("rebuild: no memory leaked", mem_live == 0);
}

/* ---------- 7. randomized stress --------------------------------- */

/* Mixed operations in an order chosen by a PRNG, with a full sweep of
   the index after every one.  The point is coverage of orderings a
   hand-written sequence would not think to try. */
static void
test_stress (void)
{
  sugg_index_range_t r;
  unsigned int seed = 20260815u;
  int i, ops = 20000, bad = 0;
  char nm[32];

  printf ("\n-- randomized stress --\n");

  fresh_all ();
  for (i = 0; i < 60; i++)
    {
      sprintf (nm, "cmd%02d", i);
      sugg_cmddb_add (nm, "a description", SUGG_ORIGIN_PATH, 0);
    }
  sugg_cmdindex_build ();

  for (i = 0; i < ops; i++)
    {
      int op, k;

      seed = seed * 1103515245u + 12345u;
      op = (int) ((seed >> 16) % 10u);
      k = (int) ((seed >> 8) % 80u);
      sprintf (nm, "cmd%02d", k);

      switch (op)
	{
	case 0: case 1: case 2:
	  sugg_cmddb_add (nm, "a description", SUGG_ORIGIN_PATH, k);
	  break;
	case 3: case 4:
	  sugg_cmddb_remove (nm);	/* database first, deliberately */
	  break;
	case 5:
	  sugg_cmdindex_remove (nm);	/* index first */
	  sugg_cmddb_remove (nm);
	  break;
	case 6:
	  sugg_cmdindex_add (nm);
	  break;
	case 7:
	  sugg_cmdindex_build ();
	  break;
	case 8:
	  sugg_cmddb_add (nm, "replaced", SUGG_ORIGIN_CURATED, k);
	  break;
	default:
	  break;
	}

      if (sweep_command_index () < 0)
	{
	  bad = 1;
	  break;
	}
      sugg_cmdindex_lookup ("cmd", &r);
      if (touch_range (&r) < 0)
	{
	  bad = 1;
	  break;
	}
    }
  CHECK ("stress: 20000 randomized operations with a full sweep after each",
	 bad == 0 && i == ops);
  CHECK ("stress: the index still agrees with the database",
	 sugg_cmdindex_count () == sugg_cmddb_count ());

  /* Tight add/remove cycles on one name, the pattern most likely to
     leave a stale slot behind. */
  for (i = 0; i < 5000; i++)
    {
      sugg_cmddb_add ("churn", "a description", SUGG_ORIGIN_PATH, 0);
      sugg_cmdindex_lookup ("chu", &r);
      if (touch_range (&r) < 0 || r.count != 1)
	break;
      sugg_cmddb_remove ("churn");
      sugg_cmdindex_lookup ("chu", &r);
      if (touch_range (&r) < 0 || r.count != 0)
	break;
    }
  CHECK ("stress: 5000 add/remove cycles on one name", i == 5000);

  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();
  CHECK ("stress: no memory leaked", mem_live == 0);
}

/* ---------- 8. the hook contract itself --------------------------- */

static int seen_added, seen_removing, seen_clearing;

static void
counting_hook (int ev, int kind, const char *scope, const char *name,
	       const sugg_entry_t *e)
{
  (void) kind;
  (void) scope;

  switch (ev)
    {
    case SUGG_DB_ADDED:
      /* The entry must be alive and complete when ADDED fires. */
      if (e && e->name && name && strcmp (e->name, name) == 0)
	seen_added++;
      break;
    case SUGG_DB_REMOVING:
      /* And still alive when REMOVING fires - that is the guarantee the
	 whole design rests on, so it is asserted rather than assumed. */
      if (e && e->name && name && strcmp (e->name, name) == 0)
	seen_removing++;
      break;
    case SUGG_DB_CLEARING:
      seen_clearing++;
      break;
    default:
      break;
    }
}

static void
test_hook_contract (void)
{
  sugg_db_event_fn prev;

  printf ("\n-- the announcement contract --\n");

  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();
  sugg_cmddb_init ();

  seen_added = seen_removing = seen_clearing = 0;
  prev = sugg_db_set_event_hook (counting_hook);

  sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED, 0);
  CHECK ("hook: ADDED fires with a live, complete entry", seen_added == 1);

  sugg_cmddb_add ("man", "Updated", SUGG_ORIGIN_CURATED, 0);
  CHECK ("hook: a replacement fires ADDED, not REMOVING",
	 seen_added == 2 && seen_removing == 0);

  sugg_cmddb_remove ("man");
  CHECK ("hook: REMOVING fires while the entry is still alive",
	 seen_removing == 1);

  sugg_cmddb_remove ("absent");
  CHECK ("hook: removing something absent announces nothing",
	 seen_removing == 1);

  sugg_cmddb_clear ();
  CHECK ("hook: CLEARING fires for a clear", seen_clearing == 1);
  sugg_cmddb_shutdown ();
  CHECK ("hook: CLEARING fires for a shutdown", seen_clearing == 2);

  sugg_db_set_event_hook (prev);
  CHECK ("hook: the previous handler is returned and restorable",
	 prev == 0);

  /* With no handler installed nothing should be announced anywhere. */
  sugg_cmddb_init ();
  sugg_cmddb_add ("ls", "List directory contents", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_remove ("ls");
  sugg_cmddb_shutdown ();
  CHECK ("hook: an uninstalled hook is simply not called",
	 seen_added == 2 && seen_removing == 1 && seen_clearing == 2);

  CHECK ("hook: no memory leaked", mem_live == 0);
}

/* ---------- 9. other observers do not displace the index -------- */

static int other_db_calls, other_evict_calls;

static void
other_db_hook (int ev, int kind, const char *scope, const char *name,
	       const sugg_entry_t *e)
{
  (void) ev;
  (void) kind;
  (void) scope;
  (void) name;
  (void) e;
  other_db_calls++;
}

static void
other_evict_hook (int kind, const char *scope, const char *query,
		  const sugg_entry_t *items, int count)
{
  (void) kind;
  (void) scope;
  (void) query;
  (void) items;
  (void) count;
  other_evict_calls++;
}

/* Distinct do-nothing observers, enough to fill either list.  Each
   list refuses a function it already holds, so filling one takes this
   many different functions. */
#define NOOP_OBSERVERS(n)						\
  static void								\
  noop_db##n (int ev, int kind, const char *scope, const char *name,	\
	      const sugg_entry_t *e)					\
  {									\
    (void) ev; (void) kind; (void) scope; (void) name; (void) e;	\
  }									\
  static void								\
  noop_evict##n (int kind, const char *scope, const char *query,	\
		 const sugg_entry_t *items, int count)			\
  {									\
    (void) kind; (void) scope; (void) query; (void) items; (void) count; \
  }
NOOP_OBSERVERS (0)
NOOP_OBSERVERS (1)
NOOP_OBSERVERS (2)
NOOP_OBSERVERS (3)
NOOP_OBSERVERS (4)
NOOP_OBSERVERS (5)
NOOP_OBSERVERS (6)
NOOP_OBSERVERS (7)

static sugg_db_event_fn noop_db[] =
  {
    noop_db0, noop_db1, noop_db2, noop_db3,
    noop_db4, noop_db5, noop_db6, noop_db7
  };
static sugg_cache_evict_fn noop_evict[] =
  {
    noop_evict0, noop_evict1, noop_evict2, noop_evict3,
    noop_evict4, noop_evict5, noop_evict6, noop_evict7
  };
#define NNOOP	((int) (sizeof (noop_db) / sizeof (noop_db[0])))

static void
test_observers_coexist (void)
{
  sugg_cache_config_t cfg;
  sugg_index_range_t r;
  const sugg_cache_result_t *cr;
  sugg_db_event_fn prev_db;
  sugg_cache_evict_fn prev_evict;
  sugg_entry_t listing[3];
  char nm[32];
  int i;

  printf ("\n-- other observers do not displace the index --\n");

  /* The registry used to listen in the owners' single hook slots, so
     the next handler installed there - by anything - silently detached
     it, and the next removal left the index holding freed entries. */
  fresh_all ();
  sugg_cmddb_add ("make", "Build from a makefile", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED, 0);
  sugg_cmdindex_build ();

  other_db_calls = 0;
  prev_db = sugg_db_set_event_hook (other_db_hook);
  CHECK ("observers: the registry no longer occupies the database slot",
	 prev_db == 0);
  sugg_cmddb_remove ("make");
  sugg_cmdindex_lookup ("ma", &r);
  CHECK ("observers: a later database hook does not detach the index",
	 r.count == 1 && touch_range (&r) > 0);
  CHECK ("observers: and the later hook hears the removal as well",
	 other_db_calls == 1);
  sugg_db_set_event_hook (prev_db);

  CHECK ("observers: an observer cannot be added twice",
	 sugg_db_add_observer (other_db_hook) == 0
	 && sugg_db_add_observer (other_db_hook) == -1);
  CHECK ("observers: removing it works once",
	 sugg_db_remove_observer (other_db_hook) == 0
	 && sugg_db_remove_observer (other_db_hook) == -1);
  CHECK ("observers: a null observer is refused",
	 sugg_db_add_observer ((sugg_db_event_fn) 0) == -1);

  /* The same for the result cache: a second eviction hook must not
     take the index's place. */
  cfg.max_entries = 2;
  cfg.max_bytes = 0;
  sugg_cache_init (&cfg);
  for (i = 0; i < 3; i++)
    {
      sprintf (nm, "Dir%d", i);
      sugg_entry_init (&listing[i]);
      sugg_entry_set (&listing[i], SUGG_KIND_DIRECTORY,
		      SUGG_ORIGIN_FILESYSTEM, 0, nm, "directory");
    }
  sugg_cache_store (SUGG_KIND_DIRECTORY, "/srv", "", listing, 3,
		    SUGG_ORIGIN_FILESYSTEM);
  cr = sugg_cache_lookup (SUGG_KIND_DIRECTORY, "/srv", "");
  sugg_dirindex_build ("/srv", 1700000000L, cr->items, cr->count);

  other_evict_calls = 0;
  prev_evict = sugg_cache_set_evict_hook (other_evict_hook);
  CHECK ("observers: the registry no longer occupies the cache slot",
	 prev_evict == 0);
  for (i = 0; i < 3; i++)
    {
      sprintf (nm, "/elsewhere%d", i);
      sugg_cache_store (SUGG_KIND_DIRECTORY, nm, "", listing, 1,
			SUGG_ORIGIN_FILESYSTEM);
    }
  CHECK ("observers: the borrowed listing was evicted",
	 sugg_cache_lookup (SUGG_KIND_DIRECTORY, "/srv", "") == 0);
  CHECK ("observers: a later eviction hook does not detach the index",
	 sugg_dirindex_lookup ("/srv", "Dir", 1700000000L, &r)
	 != SUGG_INDEX_OK && r.count == 0);
  CHECK ("observers: and the later hook hears the evictions as well",
	 other_evict_calls >= 1);
  sugg_cache_set_evict_hook (prev_evict);

  /* A registry that cannot listen must not come up deaf: an index
     nobody tells about removals is the use-after-free this replaced. */
  sugg_index_registry_shutdown ();
  CHECK ("observers: there are enough distinct observers to fill a list",
	 NNOOP >= SUGG_DB_MAX_OBSERVERS && NNOOP >= SUGG_CACHE_MAX_OBSERVERS);
  for (i = 0; i < SUGG_DB_MAX_OBSERVERS && i < NNOOP; i++)
    sugg_db_add_observer (noop_db[i]);
  CHECK ("observers: the registry refuses to start when the database "
	 "cannot take another observer",
	 sugg_index_registry_init () == -1
	 && sugg_index_registry_ready () == 0);
  for (i = 0; i < NNOOP; i++)
    sugg_db_remove_observer (noop_db[i]);

  for (i = 0; i < SUGG_CACHE_MAX_OBSERVERS && i < NNOOP; i++)
    sugg_cache_add_evict_observer (noop_evict[i]);
  CHECK ("observers: and when the cache cannot",
	 sugg_index_registry_init () == -1
	 && sugg_index_registry_ready () == 0);
  for (i = 0; i < NNOOP; i++)
    sugg_cache_remove_evict_observer (noop_evict[i]);

  /* This also shows the failed start above gave back the database
     observer it had already taken: had it not, adding it again would
     be refused as a duplicate. */
  CHECK ("observers: and starts once there is room",
	 sugg_index_registry_init () == 0 && sugg_index_registry_ready ());

  for (i = 0; i < 3; i++)
    sugg_entry_clear (&listing[i]);
  sugg_cache_shutdown ();
  sugg_index_registry_shutdown ();
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();
  CHECK ("observers: no memory leaked", mem_live == 0);
}

int
main (void)
{
  printf ("Bash IntelliSense lifetime and ownership tests\n");

  test_original_sequence ();
  test_teardown_orders ();
  test_replacement ();
  test_option_lifetimes ();
  test_cache_eviction ();
  test_rebuild_and_reload ();
  test_stress ();
  test_hook_contract ();
  test_observers_coexist ();

  printf ("\n%d passed, %d failed\n", t_pass, t_fail);
  if (mem_live != 0)
    printf ("LEAK  %lu bytes still live\n", (unsigned long) mem_live);
  return (t_fail || mem_live) ? 1 : 0;
}
