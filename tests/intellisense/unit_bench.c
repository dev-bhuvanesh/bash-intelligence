/* unit_bench.c -- unit tests, benchmarks and memory accounting for the
   Bash IntelliSense data modules (matcher, cache, ranking).

   Compiles the three modules standalone (no readline, no terminal) by
   providing the few symbols they import: the xmalloc family and
   sh_get_env_value.  The xmalloc stubs also keep byte counters so this
   harness doubles as the memory analysis for a 50,000-command $PATH.

   Build and run:  see tests/intellisense/run.sh                       */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "matcher.h"
#include "cache.h"
#include "ranking.h"
#include "fuzzy.h"
#include "fileicons.h"

/* ---------------- allocation stubs with accounting ---------------- */

static size_t mem_live = 0, mem_peak = 0;
static unsigned long mem_mallocs = 0;

/* Each block is prefixed with its size so free/realloc can account. */
void *
xmalloc (size_t n)
{
  size_t *p = malloc (n + sizeof (size_t));

  if (p == 0)
    abort ();
  *p = n;
  mem_live += n;
  mem_mallocs++;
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
  p = (size_t *)old - 1;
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
  p = (size_t *)old - 1;
  mem_live -= *p;
  free (p);
}

/* sh_get_env_value stub: the tests control $PATH through this. */
static const char *fake_path = "";
char *
sh_get_env_value (const char *name)
{
  if (strcmp (name, "PATH") == 0)
    return (char *)fake_path;
  return getenv (name);
}

/* --------------------------- helpers ------------------------------ */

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
  return ts.tv_sec * 1e9 + ts.tv_nsec;
}

static void
free_vec (char **v, int n)
{
  int i;

  for (i = 0; i < n; i++)
    xfree (v[i]);
}

/* ------------------------- unit tests ----------------------------- */

static void
test_matcher_basic (void)
{
  char *out[64];
  int n;

  fake_path = "";			/* no filesystem: extras only */
  sugg_matcher_invalidate ();
  sugg_matcher_add ("git");
  sugg_matcher_add ("gio");
  sugg_matcher_add ("git-shell");
  sugg_matcher_add ("grep");
  sugg_matcher_add ("git");		/* duplicate must be harmless */

  n = sugg_matcher_lookup ("gi", out, 64);
  CHECK ("matcher: 'gi' finds 3 names", n == 3);
  CHECK ("matcher: results alphabetical",
	 n == 3 && strcmp (out[0], "gio") == 0 &&
	 strcmp (out[1], "git") == 0 && strcmp (out[2], "git-shell") == 0);
  free_vec (out, n);

  n = sugg_matcher_lookup ("git", out, 64);
  CHECK ("matcher: 'git' finds git and git-shell", n == 2);
  free_vec (out, n);

  n = sugg_matcher_lookup ("xyzzy", out, 64);
  CHECK ("matcher: unknown prefix finds nothing", n == 0);

  n = sugg_matcher_lookup ("g", out, 2);
  CHECK ("matcher: result cap respected", n == 2);
  free_vec (out, n);
}

static void
test_matcher_path_rebuild (void)
{
  char *out[16];
  int n;
  unsigned int g1, g2;

  system ("rm -rf /tmp/is_unit/bin1 /tmp/is_unit/bin2 && "
	  "mkdir -p /tmp/is_unit/bin1 /tmp/is_unit/bin2 && "
	  "touch /tmp/is_unit/bin1/alpha1 /tmp/is_unit/bin2/beta1 && "
	  "chmod +x /tmp/is_unit/bin1/alpha1 /tmp/is_unit/bin2/beta1 && "
	  "touch /tmp/is_unit/bin1/notexec");

  fake_path = "/tmp/is_unit/bin1";
  sugg_matcher_invalidate ();
  n = sugg_matcher_lookup ("alpha", out, 16);
  CHECK ("matcher: $PATH executable indexed", n == 1);
  free_vec (out, n);
  n = sugg_matcher_lookup ("notexec", out, 16);
  CHECK ("matcher: non-executable file skipped", n == 0);
  g1 = sugg_matcher_generation ();

  /* Changing $PATH must trigger a rebuild on the next lookup. */
  fake_path = "/tmp/is_unit/bin1:/tmp/is_unit/bin2";
  n = sugg_matcher_lookup ("beta", out, 16);
  g2 = sugg_matcher_generation ();
  CHECK ("matcher: rebuild on $PATH change", n == 1 && g2 != g1);
  free_vec (out, n);
}

static void
test_dircache (void)
{
  sugg_dent_t *ents;
  int n, i, hid_seen, vis_after_hid;

  system ("rm -rf /tmp/is_unit/dir && mkdir -p /tmp/is_unit/dir/Zeta "
	  "/tmp/is_unit/dir/Alpha /tmp/is_unit/dir/.hid && "
	  "touch /tmp/is_unit/dir/file.txt && "
	  "ln -sfn Alpha /tmp/is_unit/dir/Link && "
	  "mkdir -p /tmp/is_unit/dir/Repo/.git");

  n = sugg_dircache_get ("/tmp/is_unit/dir", &ents);
  CHECK ("dircache: all entries cached (dirs + file)", n == 6);
  {
    int dirs = 0, files = 0;

    for (i = 0; i < n; i++)
      {
	if (ents[i].is_dir)
	  dirs++;
	else
	  files++;
      }
    CHECK ("dircache: is_dir flags correct", dirs == 5 && files == 1);
  }

  hid_seen = 0;
  vis_after_hid = 0;
  for (i = 0; i < n; i++)
    {
      if (ents[i].is_hidden)
	hid_seen = 1;
      else if (hid_seen)
	vis_after_hid = 1;
    }
  CHECK ("dircache: hidden entries sort last", vis_after_hid == 0);

  for (i = 0; i < n; i++)
    if (strcmp (ents[i].name, "Link") == 0)
      CHECK ("dircache: symlink flagged", ents[i].is_link);
  for (i = 0; i < n; i++)
    if (strcmp (ents[i].name, "Repo") == 0)
      CHECK ("dircache: git repository flagged", ents[i].is_git);

  /* mtime invalidation: adding a directory must be noticed. */
  system ("sleep 1 && mkdir /tmp/is_unit/dir/Newdir");
  n = sugg_dircache_get ("/tmp/is_unit/dir", &ents);
  CHECK ("dircache: refresh on mtime change", n == 7);

  n = sugg_dircache_get ("/tmp/is_unit/absent", &ents);
  CHECK ("dircache: missing directory reports -1", n == -1);
}

static void
test_lru (void)
{
  char *names[3];
  char **got;
  int n;

  names[0] = (char *)"one";
  names[1] = (char *)"two";
  names[2] = (char *)"three";

  sugg_lru_flush ();
  sugg_lru_put ("k1", 7, names, 3);
  got = sugg_lru_get ("k1", 7, &n);
  CHECK ("lru: hit returns stored vector",
	 got && n == 3 && strcmp (got[0], "one") == 0 &&
	 strcmp (got[2], "three") == 0);
  if (got)
    {
      free_vec (got, n);
      xfree (got);
    }

  got = sugg_lru_get ("k1", 8, &n);
  CHECK ("lru: generation mismatch is a miss", got == 0);
  got = sugg_lru_get ("nope", 7, &n);
  CHECK ("lru: unknown key is a miss", got == 0);
}

static void
test_fileicons (void)
{
  CHECK ("fileicons: .py -> python", sugg_file_icon ("a.py") == SUGG_ICON_PY);
  CHECK ("fileicons: .tar.gz -> archive",
	 sugg_file_icon ("b.tar.gz") == SUGG_ICON_ZIP);
  CHECK ("fileicons: case-insensitive ext",
	 sugg_file_icon ("PHOTO.JPG") == SUGG_ICON_IMG);
  CHECK ("fileicons: Makefile special-cased",
	 sugg_file_icon ("Makefile") == SUGG_ICON_MAKE);
  CHECK ("fileicons: unknown ext -> generic",
	 sugg_file_icon ("weird.qqq") == SUGG_ICON_FIL);
  CHECK ("fileicons: dotfile without ext -> generic",
	 sugg_file_icon ("profile") == SUGG_ICON_FIL);
  CHECK ("fileicons: .cs -> csharp",
	 sugg_file_icon ("Program.cs") == SUGG_ICON_CSHARP);
  CHECK ("fileicons: .tex -> text",
	 sugg_file_icon ("paper.tex") == SUGG_ICON_TXT);
  CHECK ("fileicons: .ps -> pdf class",
	 sugg_file_icon ("figure.ps") == SUGG_ICON_PDF);
}

static void
test_ranking (void)
{
  char *v[4];

  v[0] = (char *)"gio";
  v[1] = (char *)"git-shell";
  v[2] = (char *)"git";
  v[3] = (char *)"gimp";

  /* Frequency: gimp used twice, git-shell once. */
  sugg_rank_note_use ("gimp");
  sugg_rank_note_use ("gimp");
  sugg_rank_note_use ("git-shell");

  sugg_rank_sort (v, 4, "git");
  CHECK ("ranking: exact prefix match first", strcmp (v[0], "git") == 0);
  CHECK ("ranking: higher frequency next", strcmp (v[1], "gimp") == 0);
  CHECK ("ranking: recency before alphabetical",
	 strcmp (v[2], "git-shell") == 0 && strcmp (v[3], "gio") == 0);
}

/* ---------------------- fuzzy distance --------------------------- */

#define FD(a, b) sugg_fuzzy_distance ((a), (int)strlen (a), \
				      (b), (int)strlen (b), 4)

static void
test_fuzzy_distance (void)
{
  CHECK ("fuzzy: identical strings are distance 0", FD ("cat", "cat") == 0);
  CHECK ("fuzzy: substitution (cet/cat)", FD ("cet", "cat") == 1);
  CHECK ("fuzzy: deletion (mkdr/mkdir)", FD ("mkdr", "mkdir") == 1);
  /* Plain Levenshtein would call these 2; the transposition rule is
     what makes them a single edit, and it is the common typing slip. */
  CHECK ("fuzzy: transposition (chmdo/chmod)", FD ("chmdo", "chmod") == 1);
  CHECK ("fuzzy: transposition (grpe/grep)", FD ("grpe", "grep") == 1);
  CHECK ("fuzzy: unrelated words exceed the cutoff",
	 FD ("xyzzy", "mkdir") > 4);
  /* The cutoff must be honored rather than the true distance returned. */
  CHECK ("fuzzy: cutoff caps the answer",
	 sugg_fuzzy_distance ("aaaaaaaa", 8, "bbbbbbbb", 8, 2) == 3);
  CHECK ("fuzzy: length gap beyond cutoff rejected early",
	 sugg_fuzzy_distance ("ab", 2, "abcdefghij", 10, 2) == 3);
}

static void
test_fuzzy_lookup (void)
{
  char *out[8];
  int n, i, found;

  /* The trie here holds only what the earlier tests registered plus
     $PATH, so this checks the plumbing (query too short, disabled) that
     does not depend on which commands exist. */
  n = sugg_fuzzy_lookup ("ab", 2, out, 8);
  CHECK ("fuzzy: queries under 3 chars are not fuzzy-matched", n == 0);

  sugg_matcher_add ("mkdir");
  n = sugg_fuzzy_lookup ("mkdr", 4, out, 8);
  found = 0;
  for (i = 0; i < n; i++)
    {
      if (strcmp (out[i], "mkdir") == 0)
	found = 1;
      xfree (out[i]);
    }
  CHECK ("fuzzy: lookup recovers mkdir from mkdr", found);

  /* An exact prefix is the prefix matcher's job, not the typo tier. */
  sugg_matcher_add ("mkdirfoo");
  n = sugg_fuzzy_lookup ("mkdi", 4, out, 8);
  found = 0;
  for (i = 0; i < n; i++)
    {
      if (strcmp (out[i], "mkdir") == 0 || strcmp (out[i], "mkdirfoo") == 0)
	found = 1;
      xfree (out[i]);
    }
  CHECK ("fuzzy: exact prefixes are not re-offered as typos", found == 0);
}

/* ----------------- benchmark: 50,000 commands -------------------- */

static void
bench_50k (void)
{
  static const char *prefixes[] =
    { "cm", "cmd0", "cmd01", "cmd012", "cmd0123", "cmd04999", "zz", "c" };
  char *out[512];
  double t0, t1, per;
  size_t before;
  int i, r, n, total;
  FILE *f;

  printf ("\n-- benchmark: trie over a 50,000-executable $PATH --\n");

  /* Build the synthetic bin directory once. */
  f = fopen ("/tmp/is_unit/mk50k.sh", "w");
  fputs ("#!/bin/sh\n"
	 "d=/tmp/is_unit/bin50k\n"
	 "[ -f $d/cmd049999 ] && exit 0\n"
	 "rm -rf $d; mkdir -p $d; cd $d\n"
	 "i=0; while [ $i -lt 50000 ]; do : > cmd0$i; i=$((i+1)); done\n"
	 "chmod +x cmd0*\n", f);
  fclose (f);
  system ("sh /tmp/is_unit/mk50k.sh");

  before = mem_live;
  fake_path = "/tmp/is_unit/bin50k";
  sugg_matcher_invalidate ();

  t0 = now_ns ();
  n = sugg_matcher_lookup ("cmd042", out, 512);	/* triggers the build */
  t1 = now_ns ();
  free_vec (out, n);
  printf ("one-time trie build (50,000 names): %.1f ms\n", (t1 - t0) / 1e6);
  printf ("trie memory for 50,000 names: %.2f MiB "
	  "(live allocations: %.2f MiB total, %lu mallocs)\n",
	  (mem_live - before) / 1048576.0, mem_live / 1048576.0,
	  mem_mallocs);

  /* Steady-state lookups: this is the per-keystroke cost. */
  total = 0;
  t0 = now_ns ();
  for (r = 0; r < 20000; r++)
    for (i = 0; i < (int)(sizeof (prefixes) / sizeof (*prefixes)); i++)
      {
	n = sugg_matcher_lookup (prefixes[i], out, 128);
	total += n;
	free_vec (out, n);
      }
  t1 = now_ns ();
  per = (t1 - t0) / (20000.0 * 8.0);
  printf ("steady-state lookup (avg over 160,000 calls): %.0f ns "
	  "(%.4f ms) per keystroke [%d results total]\n",
	  per, per / 1e6, total);
  CHECK ("bench: lookup under 1 ms per keystroke", per < 1e6);

  /* Directory-cache hit cost. */
  {
    sugg_dent_t *ents;

    sugg_dircache_get ("/tmp/is_unit/dir", &ents);
    t0 = now_ns ();
    for (r = 0; r < 100000; r++)
      sugg_dircache_get ("/tmp/is_unit/dir", &ents);
    t1 = now_ns ();
    per = (t1 - t0) / 100000.0;
    printf ("directory cache hit: %.0f ns per query "
	    "(one stat(2) for mtime validation)\n", per);
    CHECK ("bench: dircache hit under 1 ms", per < 1e6);
  }

  /* LRU result-cache hit cost. */
  {
    char **got;
    int m;

    sugg_lru_put ("bench", 1, out, 0);
    t0 = now_ns ();
    for (r = 0; r < 100000; r++)
      {
	got = sugg_lru_get ("bench", 1, &m);
	if (got)
	  xfree (got);
      }
    t1 = now_ns ();
    printf ("LRU cache hit: %.0f ns per query\n", (t1 - t0) / 100000.0);
  }
}

int
main (void)
{
  system ("mkdir -p /tmp/is_unit");

  test_matcher_basic ();
  test_matcher_path_rebuild ();
  test_dircache ();
  test_lru ();
  test_fileicons ();
  test_ranking ();
  test_fuzzy_distance ();
  test_fuzzy_lookup ();
  bench_50k ();

  printf ("\n%d passed, %d failed\n", t_pass, t_fail);
  printf ("memory at exit: %.2f MiB live, peak %.2f MiB\n",
	  mem_live / 1048576.0, mem_peak / 1048576.0);
  return t_fail ? 1 : 0;
}
