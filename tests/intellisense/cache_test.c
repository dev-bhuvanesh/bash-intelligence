/* cache_test.c -- unit tests for the Bash IntelliSense in-memory
   suggestion result cache: lookup and hit/miss behaviour, entry
   metadata, size management, and LRU eviction.

   Compiles suggcache.c and the data model it stores standalone (no
   readline, no terminal) by providing the xmalloc family.  The stubs
   keep byte counters, so the suite also proves the cache frees
   everything it takes copies of - which is the failure that matters
   most here, since the whole point of the layer is to hold data that
   would otherwise be transient.

   Build and run:  see tests/intellisense/run.sh                       */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "suggmodel.h"
#include "suggcache.h"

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

/* Build a throwaway result list the cache can copy from. */
static sugg_entry_t *
make_items (int kind, const char *parent, const char *base, int n)
{
  sugg_entry_t *v;
  char name[64];
  int i;

  v = (sugg_entry_t *) malloc ((size_t) n * sizeof (sugg_entry_t));
  for (i = 0; i < n; i++)
    {
      sprintf (name, "%s%d", base, i);
      sugg_entry_init (&v[i]);
      sugg_entry_set (&v[i], kind, SUGG_ORIGIN_CURATED, parent, name,
		      "a description");
    }
  return v;
}

static void
drop_items (sugg_entry_t *v, int n)
{
  int i;

  for (i = 0; i < n; i++)
    sugg_entry_clear (&v[i]);
  free (v);
}

/* Store N generated items under a key, then forget the originals - the
   cache must be holding its own copies. */
static int
store_n (int kind, const char *scope, const char *query, int n)
{
  sugg_entry_t *v = make_items (kind, scope, "item", n);
  int r = sugg_cache_store (kind, scope, query, v, n, SUGG_ORIGIN_CURATED);

  drop_items (v, n);
  return r;
}

/* ---------------------- 1. lookup: hit and miss -------------------- */

static void
test_lookup (void)
{
  const sugg_cache_result_t *r;
  sugg_cache_stats_t s;
  sugg_entry_t *v;

  printf ("\n-- cache lookup --\n");

  /* Before init, everything degrades to "no cache". */
  CHECK ("lookup: a cold cache is not ready", sugg_cache_ready () == 0);
  CHECK ("lookup: a cold cache misses",
	 sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "ma") == 0);
  CHECK ("lookup: a cold cache declines to store",
	 store_n (SUGG_KIND_COMMAND, 0, "ma", 3) == SUGG_CACHE_DISABLED);

  CHECK ("lookup: init", sugg_cache_init (0) == 0 && sugg_cache_ready () != 0);
  CHECK ("lookup: starts empty",
	 sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "ma") == 0);

  /* Miss, then fill, then hit - the intended cycle. */
  v = make_items (SUGG_KIND_COMMAND, 0, "ma", 3);
  CHECK ("lookup: store a computed result",
	 sugg_cache_store (SUGG_KIND_COMMAND, 0, "ma", v, 3,
			   SUGG_ORIGIN_PATH) == SUGG_CACHE_OK);
  drop_items (v, 3);		/* the caller's copy goes away */

  r = sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "ma");
  CHECK ("lookup: hit", r != 0);
  CHECK ("lookup: hit carries the right count", r && r->count == 3);
  CHECK ("lookup: the cache holds its own copy",
	 r && r->items && strcmp (r->items[0].name, "ma0") == 0
	 && strcmp (r->items[0].desc, "a description") == 0);
  CHECK ("lookup: copies are real entries",
	 r && r->items[0].kind == SUGG_KIND_COMMAND);

  /* The key is the whole triple, exactly as in the data model. */
  CHECK ("lookup: a different query misses",
	 sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "mb") == 0);
  CHECK ("lookup: a different kind misses",
	 sugg_cache_lookup (SUGG_KIND_FILE, 0, "ma") == 0);
  CHECK ("lookup: a different scope misses",
	 sugg_cache_lookup (SUGG_KIND_COMMAND, "git", "ma") == 0);

  /* Scope is what keeps one command's options off another's. */
  store_n (SUGG_KIND_OPTION, "man", "-", 3);
  store_n (SUGG_KIND_OPTION, "ls", "-", 5);
  CHECK ("lookup: options are cached per command",
	 sugg_cache_lookup (SUGG_KIND_OPTION, "man", "-")->count == 3
	 && sugg_cache_lookup (SUGG_KIND_OPTION, "ls", "-")->count == 5);
  CHECK ("lookup: an uncached command's options miss",
	 sugg_cache_lookup (SUGG_KIND_OPTION, "git", "-") == 0);

  /* NULL and "" scope are the same absence, as in the model. */
  store_n (SUGG_KIND_DIRECTORY, "", "d", 2);
  CHECK ("lookup: NULL and \"\" scope are one key",
	 sugg_cache_lookup (SUGG_KIND_DIRECTORY, 0, "d") != 0);

  /* An empty query is a legitimate key: "everything of this kind". */
  store_n (SUGG_KIND_DIRECTORY, "/etc", "", 4);
  CHECK ("lookup: an empty query is a real key",
	 sugg_cache_lookup (SUGG_KIND_DIRECTORY, "/etc", "")->count == 4);

  /* An empty result is worth caching: "nothing matches" is exactly the
     answer that is expensive to recompute. */
  CHECK ("lookup: an empty result can be cached",
	 sugg_cache_store (SUGG_KIND_COMMAND, 0, "zzzz", 0, 0,
			   SUGG_ORIGIN_PATH) == SUGG_CACHE_OK);
  r = sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "zzzz");
  CHECK ("lookup: an empty result hits, it does not miss",
	 r != 0 && r->count == 0);

  sugg_cache_stats (&s);
  CHECK ("lookup: hits and misses are counted",
	 s.hits > 0 && s.misses > 0);
  CHECK ("lookup: stores are counted", s.stores == 6);

  /* Bad arguments are declined, never fatal. */
  CHECK ("lookup: a NULL query misses",
	 sugg_cache_lookup (SUGG_KIND_COMMAND, 0, 0) == 0);
  CHECK ("lookup: storing under a NULL query is refused",
	 sugg_cache_store (SUGG_KIND_COMMAND, 0, 0, 0, 0, 0)
	 == SUGG_CACHE_ERR);
  CHECK ("lookup: an out-of-range kind is refused",
	 sugg_cache_store (SUGG_KIND_MAX, 0, "x", 0, 0, 0) == SUGG_CACHE_ERR
	 && sugg_cache_store (SUGG_KIND_UNKNOWN, 0, "x", 0, 0, 0)
	    == SUGG_CACHE_ERR);
  CHECK ("lookup: a negative count is refused",
	 sugg_cache_store (SUGG_KIND_COMMAND, 0, "x", 0, -1, 0)
	 == SUGG_CACHE_ERR);
  CHECK ("lookup: a positive count with no items is refused",
	 sugg_cache_store (SUGG_KIND_COMMAND, 0, "x", 0, 3, 0)
	 == SUGG_CACHE_ERR);

  sugg_cache_shutdown ();
  CHECK ("lookup: shutdown frees everything", mem_live == 0);
  sugg_cache_shutdown ();	/* must be safe twice */
  CHECK ("lookup: not ready after shutdown", sugg_cache_ready () == 0);
}

/* ---------------------- 2. replacement ----------------------------- */

static void
test_replace (void)
{
  const sugg_cache_result_t *r;
  const sugg_cache_meta_t *m;
  sugg_cache_stats_t s;
  unsigned long created;

  printf ("\n-- storing over an existing key --\n");

  sugg_cache_init (0);
  store_n (SUGG_KIND_COMMAND, 0, "ma", 3);
  m = sugg_cache_meta (SUGG_KIND_COMMAND, 0, "ma");
  created = m->created;

  store_n (SUGG_KIND_COMMAND, 0, "ma", 7);
  r = sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "ma");
  CHECK ("replace: the new result is served", r && r->count == 7);

  sugg_cache_stats (&s);
  CHECK ("replace: it did not add a second entry", s.entries == 1);
  CHECK ("replace: replacements are counted", s.replacements == 1);

  m = sugg_cache_meta (SUGG_KIND_COMMAND, 0, "ma");
  CHECK ("replace: the creation tick is kept", m->created == created);
  CHECK ("replace: the update tick moves", m->updated > created);
  CHECK ("replace: the size is re-measured, not accumulated",
	 m->size_bytes == s.bytes);

  sugg_cache_shutdown ();
  CHECK ("replace: no memory leaked", mem_live == 0);
}

/* ---------------------- 3. entry metadata -------------------------- */

static void
test_metadata (void)
{
  const sugg_cache_meta_t *m;

  printf ("\n-- cache entry metadata --\n");

  sugg_cache_init (0);
  store_n (SUGG_KIND_OPTION, "man", "-", 3);

  m = sugg_cache_meta (SUGG_KIND_OPTION, "man", "-");
  CHECK ("meta: found", m != 0);
  CHECK ("meta: records the suggestion type", m->kind == SUGG_KIND_OPTION);
  CHECK ("meta: records the source", m->origin == SUGG_ORIGIN_CURATED);
  CHECK ("meta: records the item count", m->count == 3);
  CHECK ("meta: records an approximate size", m->size_bytes > 0);
  CHECK ("meta: starts valid", m->valid != 0);
  CHECK ("meta: created and updated agree on a fresh entry",
	 m->created == m->updated);
  CHECK ("meta: starts with no hits", m->hits == 0);

  /* Reading metadata must not look like use. */
  CHECK ("meta: reading metadata is not a hit",
	 sugg_cache_meta (SUGG_KIND_OPTION, "man", "-")->hits == 0);

  sugg_cache_lookup (SUGG_KIND_OPTION, "man", "-");
  sugg_cache_lookup (SUGG_KIND_OPTION, "man", "-");
  m = sugg_cache_meta (SUGG_KIND_OPTION, "man", "-");
  CHECK ("meta: hits are counted", m->hits == 2);
  CHECK ("meta: last access moves with use", m->accessed > m->created);

  CHECK ("meta: an unknown key has no metadata",
	 sugg_cache_meta (SUGG_KIND_OPTION, "git", "-") == 0);

  /* Validity: the mechanism, not a policy.  Nothing marks an entry
     invalid on its own in this phase. */
  CHECK ("meta: mark invalid",
	 sugg_cache_mark_invalid (SUGG_KIND_OPTION, "man", "-")
	 == SUGG_CACHE_OK);
  CHECK ("meta: the entry is flagged",
	 sugg_cache_meta (SUGG_KIND_OPTION, "man", "-")->valid == 0);
  CHECK ("meta: an invalid entry misses",
	 sugg_cache_lookup (SUGG_KIND_OPTION, "man", "-") == 0);
  CHECK ("meta: the miss reclaimed it rather than leaving it to rot",
	 sugg_cache_meta (SUGG_KIND_OPTION, "man", "-") == 0);
  CHECK ("meta: marking an unknown key is refused",
	 sugg_cache_mark_invalid (SUGG_KIND_OPTION, "git", "-")
	 == SUGG_CACHE_ERR);

  /* Explicit removal. */
  store_n (SUGG_KIND_COMMAND, 0, "ma", 2);
  CHECK ("meta: drop",
	 sugg_cache_drop (SUGG_KIND_COMMAND, 0, "ma") == SUGG_CACHE_OK);
  CHECK ("meta: dropped", sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "ma") == 0);
  CHECK ("meta: dropping an unknown key is refused",
	 sugg_cache_drop (SUGG_KIND_COMMAND, 0, "ma") == SUGG_CACHE_ERR);

  sugg_cache_shutdown ();
  CHECK ("meta: no memory leaked", mem_live == 0);
}

/* ---------------------- 4. size management ------------------------- */

static void
test_size (void)
{
  sugg_cache_config_t cfg;
  sugg_cache_stats_t s;
  sugg_entry_t *v;
  char q[32];
  int i;

  printf ("\n-- cache size management --\n");

  cfg.max_entries = 10;
  cfg.max_bytes = 0;		/* take the default */
  sugg_cache_init (&cfg);
  sugg_cache_stats (&s);
  CHECK ("size: the configured entry limit is used", s.max_entries == 10);
  CHECK ("size: a zero field takes the default",
	 s.max_bytes == SUGG_CACHE_DEFAULT_BYTES);

  for (i = 0; i < 25; i++)
    {
      sprintf (q, "q%02d", i);
      store_n (SUGG_KIND_COMMAND, 0, q, 3);
    }
  sugg_cache_stats (&s);
  CHECK ("size: the entry limit is never exceeded", s.entries == 10);
  CHECK ("size: the overflow was evicted", s.evictions == 15);

  /* Byte budget. */
  sugg_cache_shutdown ();
  cfg.max_entries = 100000;
  cfg.max_bytes = 8192;
  sugg_cache_init (&cfg);
  for (i = 0; i < 200; i++)
    {
      sprintf (q, "b%03d", i);
      store_n (SUGG_KIND_COMMAND, 0, q, 4);
    }
  sugg_cache_stats (&s);
  CHECK ("size: the byte budget is honoured", s.bytes <= 8192);
  CHECK ("size: the byte budget bit before the entry limit",
	 s.entries < 200 && s.entries > 0);
  CHECK ("size: accounting stays consistent with the contents",
	 s.bytes > 0 && s.entries > 0);

  /* A result too big for the whole budget is refused rather than
     allowed to flush everything else out. */
  v = make_items (SUGG_KIND_COMMAND, 0, "huge", 4000);
  CHECK ("size: an oversized result is refused",
	 sugg_cache_store (SUGG_KIND_COMMAND, 0, "huge", v, 4000,
			   SUGG_ORIGIN_PATH) == SUGG_CACHE_TOO_LARGE);
  drop_items (v, 4000);
  sugg_cache_stats (&s);
  CHECK ("size: the refusal is counted", s.rejected == 1);
  CHECK ("size: refusing it did not empty the cache", s.entries > 0);
  CHECK ("size: the oversized result was not cached",
	 sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "huge") == 0);

  /* An over-long query is refused: a pathological edit buffer must not
     be able to allocate without bound. */
  {
    char big[SUGG_CACHE_MAX_QUERY + 64];

    memset (big, 'x', sizeof (big) - 1);
    big[sizeof (big) - 1] = '\0';
    CHECK ("size: an over-long query is refused",
	   store_n (SUGG_KIND_COMMAND, 0, big, 1) == SUGG_CACHE_ERR);
  }

  /* Re-initializing tightens the limits on what is already held. */
  cfg.max_entries = 3;
  cfg.max_bytes = 0;
  sugg_cache_init (&cfg);
  sugg_cache_stats (&s);
  CHECK ("size: re-init applies a tighter limit immediately",
	 s.entries == 3 && s.max_entries == 3);

  sugg_cache_clear ();
  sugg_cache_stats (&s);
  CHECK ("size: clear empties the cache",
	 s.entries == 0 && s.bytes == 0);
  CHECK ("size: the cache still runs after clear",
	 sugg_cache_ready () != 0
	 && store_n (SUGG_KIND_COMMAND, 0, "after", 2) == SUGG_CACHE_OK);

  sugg_cache_shutdown ();
  CHECK ("size: no memory leaked", mem_live == 0);
}

/* ---------------------- 5. LRU eviction ---------------------------- */

static void
test_eviction (void)
{
  sugg_cache_config_t cfg;
  sugg_cache_stats_t s;
  char q[32];
  int i, survivors;

  printf ("\n-- LRU eviction --\n");

  cfg.max_entries = 4;
  cfg.max_bytes = 0;
  sugg_cache_init (&cfg);

  store_n (SUGG_KIND_COMMAND, 0, "a", 1);
  store_n (SUGG_KIND_COMMAND, 0, "b", 1);
  store_n (SUGG_KIND_COMMAND, 0, "c", 1);
  store_n (SUGG_KIND_COMMAND, 0, "d", 1);
  CHECK ("evict: the cache is full but nothing has gone",
	 sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "a") != 0);

  /* "a" was just touched by that lookup, so "b" is now the coldest and
     is what a fifth entry must displace. */
  store_n (SUGG_KIND_COMMAND, 0, "e", 1);
  CHECK ("evict: the least recently used entry went",
	 sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "b") == 0);
  CHECK ("evict: the recently used entry stayed",
	 sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "a") != 0);
  CHECK ("evict: the newcomer is present",
	 sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "e") != 0);
  CHECK ("evict: untouched entries survive",
	 sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "c") != 0
	 && sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "d") != 0);

  /* A repeatedly used entry must survive a flood of one-off requests -
     the property that makes an LRU worth having here. */
  sugg_cache_shutdown ();
  cfg.max_entries = 8;
  sugg_cache_init (&cfg);
  store_n (SUGG_KIND_COMMAND, 0, "hot", 2);
  for (i = 0; i < 200; i++)
    {
      sprintf (q, "cold%03d", i);
      store_n (SUGG_KIND_COMMAND, 0, q, 2);
      sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "hot");
    }
  CHECK ("evict: a frequently used entry survives 200 one-off requests",
	 sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "hot") != 0);
  sugg_cache_stats (&s);
  CHECK ("evict: the cache stayed at its limit throughout",
	 s.entries == 8);

  /* And the converse: without use, it ages out like anything else. */
  sugg_cache_shutdown ();
  sugg_cache_init (&cfg);
  store_n (SUGG_KIND_COMMAND, 0, "hot", 2);
  for (i = 0; i < 200; i++)
    {
      sprintf (q, "cold%03d", i);
      store_n (SUGG_KIND_COMMAND, 0, q, 2);
    }
  CHECK ("evict: an unused entry does age out",
	 sugg_cache_lookup (SUGG_KIND_COMMAND, 0, "hot") == 0);

  /* The most recent 8 should be exactly what remains. */
  survivors = 0;
  for (i = 192; i < 200; i++)
    {
      sprintf (q, "cold%03d", i);
      if (sugg_cache_lookup (SUGG_KIND_COMMAND, 0, q) != 0)
	survivors++;
    }
  CHECK ("evict: the survivors are the most recent entries",
	 survivors == 8);

  sugg_cache_shutdown ();
  CHECK ("evict: no memory leaked", mem_live == 0);
}

/* ---------------------- 6. churn and integrity --------------------- */

static void
test_churn (void)
{
  sugg_cache_config_t cfg;
  sugg_cache_stats_t s;
  const sugg_cache_result_t *r;
  char q[32];
  int i, round, ok = 1;

  printf ("\n-- sustained churn --\n");

  cfg.max_entries = 64;
  cfg.max_bytes = 256u * 1024u;
  sugg_cache_init (&cfg);

  /* Drive it hard: repeated fill, hit, replace and evict cycles, with
     the invariants checked throughout.  This is the pattern that shakes
     out list corruption, which is the failure mode an intrusive LRU is
     exposed to and which a single-pass test will not show. */
  for (round = 0; round < 40; round++)
    {
      for (i = 0; i < 100; i++)
	{
	  sprintf (q, "k%03d", i);
	  store_n (SUGG_KIND_COMMAND, 0, q, (i % 5) + 1);
	  if (i % 3 == 0)
	    {
	      sprintf (q, "k%03d", i / 2);
	      sugg_cache_lookup (SUGG_KIND_COMMAND, 0, q);
	    }
	  if (i % 7 == 0)
	    {
	      sprintf (q, "k%03d", i / 3);
	      sugg_cache_drop (SUGG_KIND_COMMAND, 0, q);
	    }
	}
      sugg_cache_stats (&s);
      if (s.entries > 64 || s.bytes > 256u * 1024u || s.entries < 0)
	{
	  ok = 0;
	  break;
	}
    }
  CHECK ("churn: limits held across 40 rounds of 100 operations", ok);

  sugg_cache_stats (&s);
  CHECK ("churn: the cache is still coherent",
	 s.entries > 0 && s.entries <= 64);

  /* Everything still reachable must still be intact, not just present. */
  ok = 1;
  for (i = 0; i < 100; i++)
    {
      sprintf (q, "k%03d", i);
      r = sugg_cache_lookup (SUGG_KIND_COMMAND, 0, q);
      if (r == 0)
	continue;
      if (r->count < 1 || r->count > 5 || r->items == 0
	  || r->items[0].name == 0
	  || strncmp (r->items[0].name, "item", 4) != 0)
	{
	  ok = 0;
	  break;
	}
    }
  CHECK ("churn: every surviving entry is intact", ok);

  sugg_cache_reset_stats ();
  sugg_cache_stats (&s);
  CHECK ("churn: stats reset, contents kept",
	 s.hits == 0 && s.misses == 0 && s.entries > 0);

  sugg_cache_shutdown ();
  CHECK ("churn: no memory leaked after heavy churn", mem_live == 0);
  printf ("      peak cache memory during churn: %lu bytes\n",
	  (unsigned long) mem_peak);
}

/* ---------------------- 7. cost does not scale --------------------- */

static double
now_ns (void)
{
  struct timespec ts;

  clock_gettime (CLOCK_MONOTONIC, &ts);
  return (double) ts.tv_sec * 1e9 + (double) ts.tv_nsec;
}

/* The cache sits on the keystroke path, so "no operation scans the
   cache" is a correctness requirement, not a preference: a scan would
   make every character typed cost more as the session went on.  Timing
   the same operation against caches of very different sizes is what
   actually distinguishes a hash-plus-list from a scan - a linear
   implementation would show the ratio below tracking the size ratio. */
static void
test_scaling (void)
{
  sugg_cache_config_t cfg;
  double t[3], start;
  int sizes[3];
  int i, s, reps = 20000;
  char q[32];

  printf ("\n-- cost does not scale with cache size --\n");

  sizes[0] = 64;
  sizes[1] = 512;
  sizes[2] = 4096;

  for (s = 0; s < 3; s++)
    {
      cfg.max_entries = sizes[s];
      cfg.max_bytes = 64u * 1024u * 1024u;	/* entry-limited, not byte */
      sugg_cache_shutdown ();
      sugg_cache_init (&cfg);

      for (i = 0; i < sizes[s]; i++)
	{
	  sprintf (q, "key%05d", i);
	  store_n (SUGG_KIND_COMMAND, 0, q, 4);
	}

      /* Hit a spread of keys so no single bucket is being favoured. */
      start = now_ns ();
      for (i = 0; i < reps; i++)
	{
	  sprintf (q, "key%05d", (i * 7) % sizes[s]);
	  sugg_cache_lookup (SUGG_KIND_COMMAND, 0, q);
	}
      t[s] = (now_ns () - start) / reps;
      printf ("      %5d entries: %6.0f ns per lookup\n", sizes[s], t[s]);
    }

  /* 64x the entries.  A scan would cost roughly 64x more; anything
     near flat is the structure doing its job.  The bound is loose on
     purpose - this has to separate O(1) from O(n), not police jitter
     on a loaded machine. */
  CHECK ("scaling: 64x the entries does not cost 64x the time",
	 t[2] < t[0] * 4.0);
  printf ("      ratio 4096/64 entries: %.2fx (a scan would be ~64x)\n",
	  t[2] / t[0]);

  /* Storing under pressure evicts, which must also not scan. */
  cfg.max_entries = 4096;
  cfg.max_bytes = 64u * 1024u * 1024u;
  sugg_cache_shutdown ();
  sugg_cache_init (&cfg);
  for (i = 0; i < 4096; i++)
    {
      sprintf (q, "key%05d", i);
      store_n (SUGG_KIND_COMMAND, 0, q, 4);
    }
  start = now_ns ();
  for (i = 0; i < 20000; i++)
    {
      sprintf (q, "new%05d", i);
      store_n (SUGG_KIND_COMMAND, 0, q, 4);
    }
  printf ("      store+evict on a full cache: %.0f ns\n",
	  (now_ns () - start) / 20000);

  sugg_cache_shutdown ();
  CHECK ("scaling: no memory leaked", mem_live == 0);
}

int
main (void)
{
  printf ("Bash IntelliSense in-memory cache tests\n");

  test_lookup ();
  test_replace ();
  test_metadata ();
  test_size ();
  test_eviction ();
  test_churn ();
  test_scaling ();

  printf ("\n%d passed, %d failed\n", t_pass, t_fail);
  if (mem_live != 0)
    printf ("LEAK  %lu bytes still live\n", (unsigned long) mem_live);
  return (t_fail || mem_live) ? 1 : 0;
}
