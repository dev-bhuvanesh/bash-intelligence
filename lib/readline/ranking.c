/* ranking.c -- Bash IntelliSense: suggestion priority ranking. */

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

#include <string.h>

#if defined (HAVE_STDLIB_H)
#  include <stdlib.h>
#else
#  include "ansi_stdlib.h"
#endif

#include "rldefs.h"
#include "xmalloc.h"
#include "ranking.h"
#include "descriptions.h"

/* Open-addressed hash table mapping a command name to its use
   statistics, and a directory or a whole command line to theirs (see
   ns_key). */
typedef struct rank_ent
{
  char *name;			/* NULL means empty slot */
  unsigned int freq;		/* number of uses this session */
  unsigned int tick;		/* logical time of the last use */
}
rank_ent_t;

#define SUGG_RANK_LINES_MAX	256	/* promoted lines examined per query */

/* Names and lines remembered per session.  The table used to grow for as
   long as the shell ran: every distinct command line executed added an
   entry of up to a kilobyte, and sugg_rank_lines walks the whole table
   on every keystroke of a command word, so a long-lived shell paid for
   its whole past on each key.  Past this many, the less valuable half is
   forgotten (see rank_prune). */
#define SUGG_RANK_MAX_ENTRIES	4096

static rank_ent_t *rank_tab = 0;
static unsigned int rank_size = 0;	/* always a power of two */
static unsigned int rank_count = 0;
static unsigned int rank_clock = 0;	/* monotonically increasing */

/* FNV-1a string hash: cheap and good enough for short names. */
static unsigned int
rank_hash (const char *s)
{
  unsigned int h = 2166136261u;

  while (*s)
    {
      h ^= (unsigned char)*s++;
      h *= 16777619u;
    }
  return h;
}

/* Grow (or create) the table to NEWSIZE slots and rehash. */
static void
rank_grow (unsigned int newsize)
{
  rank_ent_t *nt;
  unsigned int i, j, mask;

  nt = (rank_ent_t *)xmalloc (newsize * sizeof (rank_ent_t));
  memset (nt, 0, newsize * sizeof (rank_ent_t));
  mask = newsize - 1;

  for (i = 0; i < rank_size; i++)
    if (rank_tab[i].name)
      {
	j = rank_hash (rank_tab[i].name) & mask;
	while (nt[j].name)
	  j = (j + 1) & mask;
	nt[j] = rank_tab[i];
      }
  xfree (rank_tab);
  rank_tab = nt;
  rank_size = newsize;
}

/* Survivors first: anything used more than once before one-offs, then
   the more recently used. */
static int
prune_cmp (const void *va, const void *vb)
{
  const rank_ent_t *a = (const rank_ent_t *)va;
  const rank_ent_t *b = (const rank_ent_t *)vb;
  int ra = a->freq > 1, rb = b->freq > 1;

  if (ra != rb)
    return rb - ra;
  if (a->tick != b->tick)
    return (b->tick > a->tick) ? 1 : -1;
  return 0;
}

/* Forget the less valuable half of the table: one-off names and lines
   before repeated ones, the least recently used first within each.  The
   cost is a sort of the table once every SUGG_RANK_MAX_ENTRIES / 2 new
   entries, not a scan per keystroke. */
static void
rank_prune (void)
{
  rank_ent_t *all;
  unsigned int i, n, keep, size;

  all = (rank_ent_t *)xmalloc (rank_count * sizeof (rank_ent_t));
  for (i = n = 0; i < rank_size; i++)
    if (rank_tab[i].name)
      all[n++] = rank_tab[i];
  qsort (all, (size_t)n, sizeof (rank_ent_t), prune_cmp);
  keep = SUGG_RANK_MAX_ENTRIES / 2;
  for (i = keep; i < n; i++)
    xfree (all[i].name);
  if (n > keep)
    n = keep;

  /* Rehash the survivors into an emptied table of the same size. */
  size = rank_size;
  memset (rank_tab, 0, size * sizeof (rank_ent_t));
  rank_count = 0;
  for (i = 0; i < n; i++)
    {
      unsigned int j = rank_hash (all[i].name) & (size - 1);

      while (rank_tab[j].name)
	j = (j + 1) & (size - 1);
      rank_tab[j] = all[i];
      rank_count++;
    }
  xfree (all);
}

/* Find the slot for NAME, optionally creating it. */
static rank_ent_t *
rank_find (const char *name, int create)
{
  unsigned int i, mask;

  if (rank_size == 0)
    {
      if (create == 0)
	return 0;
      rank_grow (256);
    }
  else if (create && rank_count >= SUGG_RANK_MAX_ENTRIES)
    {
      /* Only when NAME is new: a known name keeps its slot as it is. */
      if (rank_find (name, 0) == 0)
	rank_prune ();
    }
  else if (create && rank_count * 4 >= rank_size * 3)
    rank_grow (rank_size * 2);

  mask = rank_size - 1;
  i = rank_hash (name) & mask;
  while (rank_tab[i].name)
    {
      if (strcmp (rank_tab[i].name, name) == 0)
	return &rank_tab[i];
      i = (i + 1) & mask;
    }
  if (create == 0)
    return 0;
  rank_tab[i].name = savestring (name);
  rank_tab[i].freq = 0;
  rank_tab[i].tick = 0;
  rank_count++;
  return &rank_tab[i];
}

/* Public: record one use of NAME. */
void
sugg_rank_note_use (const char *name)
{
  rank_ent_t *e;

  if (name == 0 || *name == '\0')
    return;
  e = rank_find (name, 1);
  e->freq++;
  e->tick = ++rank_clock;
}

/* Public: fetch NAME's use statistics (0/0 when unknown). */
void
sugg_rank_stats (const char *name, unsigned int *freq, unsigned int *tick)
{
  rank_ent_t *e;

  e = (name && *name) ? rank_find (name, 0) : 0;
  *freq = e ? e->freq : 0;
  *tick = e ? e->tick : 0;
}

/* Whole lines and directories have counters of their own in the same
   table, under a key that starts with a control character, which a
   command name never does.  Directories once shared the command names'
   counters: three "cd build" made a command called build rank as if it
   had been run three times, and running build reordered the directory
   list. */
#define RANK_NS_LINE	'\001'
#define RANK_NS_DIR	'\002'

static char *
ns_key (int ns, const char *s, size_t l, char *buf, size_t bufsize)
{
  if (l == 0 || l + 2 > bufsize)
    return 0;
  buf[0] = (char) ns;
  memcpy (buf + 1, s, l);
  buf[l + 1] = '\0';
  return buf;
}

/* Public: visit the command names with a recorded use under PREFIX. */
void
sugg_rank_foreach_used (const char *prefix, sugg_rank_name_cb_t fn,
			void *arg)
{
  unsigned int i;
  size_t plen;

  if (fn == 0 || rank_size == 0)
    return;
  if (prefix == 0)
    prefix = "";
  plen = strlen (prefix);
  for (i = 0; i < rank_size; i++)
    {
      const char *t;

      t = rank_tab[i].name;
      if (t == 0 || t[0] == RANK_NS_LINE || t[0] == RANK_NS_DIR)
	continue;
      if (rank_tab[i].freq == 0 && rank_tab[i].tick == 0)
	continue;		/* ranks as if never used */
      if (strncmp (t, prefix, plen) == 0)
	fn (t, arg);
    }
}

/* A line's key ignores the blanks around it. */
static char *
line_key (const char *line, char *buf, size_t bufsize)
{
  size_t l;

  while (*line == ' ' || *line == '\t')
    line++;
  l = strlen (line);
  while (l > 0 && (line[l - 1] == ' ' || line[l - 1] == '\t'))
    l--;
  return ns_key (RANK_NS_LINE, line, l, buf, bufsize);
}

/* Public: record one use of directory NAME. */
void
sugg_rank_note_dir (const char *name)
{
  char buf[1024], *k;
  rank_ent_t *e;

  k = name ? ns_key (RANK_NS_DIR, name, strlen (name), buf, sizeof (buf))
	   : 0;
  if (k == 0)
    return;
  e = rank_find (k, 1);
  e->freq++;
  e->tick = ++rank_clock;
}

/* Public: fetch directory NAME's use statistics (0/0 when unknown). */
void
sugg_rank_dir_stats (const char *name, unsigned int *freq,
		     unsigned int *tick)
{
  char buf[1024], *k;
  rank_ent_t *e;

  k = name ? ns_key (RANK_NS_DIR, name, strlen (name), buf, sizeof (buf))
	   : 0;
  e = k ? rank_find (k, 0) : 0;
  *freq = e ? e->freq : 0;
  *tick = e ? e->tick : 0;
}

/* Public: record one execution of LINE. */
void
sugg_rank_note_line (const char *line)
{
  char buf[1024], *k;
  rank_ent_t *e;

  if (line == 0)
    return;
  k = line_key (line, buf, sizeof (buf));
  if (k == 0)
    return;
  e = rank_find (k, 1);
  e->freq++;
  e->tick = ++rank_clock;
}

/* Public: how many times LINE has been executed this session. */
unsigned int
sugg_rank_line_uses (const char *line)
{
  char buf[1024], *k;
  rank_ent_t *e;

  if (line == 0)
    return 0;
  k = line_key (line, buf, sizeof (buf));
  if (k == 0)
    return 0;
  e = rank_find (k, 0);
  return e ? e->freq : 0;
}

/* Ordering for promoted lines: most used first, then most recently
   used, then byte order. */
typedef struct line_hit
{
  const char *text;
  unsigned int freq;
  unsigned int tick;
}
line_hit_t;

static int
line_hit_cmp (const void *va, const void *vb)
{
  const line_hit_t *a = (const line_hit_t *)va;
  const line_hit_t *b = (const line_hit_t *)vb;

  if (a->freq != b->freq)
    return (b->freq > a->freq) ? 1 : -1;
  if (a->tick != b->tick)
    return (b->tick > a->tick) ? 1 : -1;
  return strcmp (a->text, b->text);
}

/* Public: promoted lines starting with PREFIX. */
int
sugg_rank_lines (const char *prefix, int plen, unsigned int min_uses,
		 char **out, int max)
{
  line_hit_t hits[SUGG_RANK_LINES_MAX];
  unsigned int i;
  int n, k;

  if (prefix == 0 || plen <= 0 || max <= 0 || rank_size == 0)
    return 0;

  n = 0;
  for (i = 0; i < rank_size && n < SUGG_RANK_LINES_MAX; i++)
    {
      const char *t;

      if (rank_tab[i].name == 0 || rank_tab[i].name[0] != RANK_NS_LINE)
	continue;			/* not a whole-line entry */
      if (rank_tab[i].freq <= min_uses)
	continue;
      t = rank_tab[i].name + 1;
      if (strncmp (t, prefix, (size_t)plen) != 0)
	continue;
      if (t[plen] == '\0')
	continue;			/* identical to what is typed */
      hits[n].text = t;
      hits[n].freq = rank_tab[i].freq;
      hits[n].tick = rank_tab[i].tick;
      n++;
    }

  if (n > 1)
    qsort (hits, (size_t)n, sizeof (line_hit_t), line_hit_cmp);
  if (n > max)
    n = max;
  for (k = 0; k < n; k++)
    out[k] = savestring (hits[k].text);
  return n;
}

/* Comparator context: qsort(3) has no user argument, so the prefix in
   effect for the current sort is stored here. */
static const char *cmp_prefix = "";

/* Ranking comparator implementing the policy described in ranking.h. */
static int
rank_cmp (const void *va, const void *vb)
{
  const char *a = *(char * const *)va;
  const char *b = *(char * const *)vb;
  rank_ent_t *ea, *eb;
  int xa, xb;
  unsigned int fa, fb, ta, tb;

  /* 1. Exact prefix match first. */
  xa = strcmp (a, cmp_prefix) == 0;
  xb = strcmp (b, cmp_prefix) == 0;
  if (xa != xb)
    return xb - xa;

  ea = rank_find (a, 0);
  eb = rank_find (b, 0);
  fa = ea ? ea->freq : 0;
  fb = eb ? eb->freq : 0;

  /* 2. Frequently used first. */
  if (fa != fb)
    return (fb > fa) ? 1 : -1;

  ta = ea ? ea->tick : 0;
  tb = eb ? eb->tick : 0;

  /* 3. Recently used first. */
  if (ta != tb)
    return (tb > ta) ? 1 : -1;

  /* 4. More commonly used across Linux systems generally, for names
     neither side has a personal history with yet - "ls" ahead of
     "lsb_release" the first time either is ever typed. */
  {
    int pa, pb;

    pa = sugg_cmd_popularity (a);
    pb = sugg_cmd_popularity (b);
    if (pa != pb)
      return pa - pb;
  }

  /* 5. Alphabetical. */
  return strcmp (a, b);
}

/* Public: how many names and lines are remembered; bounded by
   SUGG_RANK_MAX_ENTRIES. */
unsigned int
sugg_rank_count (void)
{
  return rank_count;
}

/* Public: sort NAMES by the ranking policy. */
void
sugg_rank_sort (char **names, int n, const char *prefix)
{
  if (n <= 1)
    return;
  cmp_prefix = prefix ? prefix : "";
  qsort (names, (size_t)n, sizeof (char *), rank_cmp);
  cmp_prefix = "";
}

/* ---------------------------------------------------------------- */
/*		       Bounded selection			    */
/* ---------------------------------------------------------------- */

/* Negative when A ranks before B: rank_cmp's policy, over keys worked
   out once per name rather than on every comparison. */
static int
top_cmp (const sugg_rank_top_ent_t *a, const sugg_rank_top_ent_t *b)
{
  if (a->exact != b->exact)
    return b->exact - a->exact;
  if (a->freq != b->freq)
    return (a->freq > b->freq) ? -1 : 1;
  if (a->tick != b->tick)
    return (a->tick > b->tick) ? -1 : 1;
  if (a->pop != b->pop)
    return a->pop - b->pop;
  return strcmp (a->name, b->name);
}

/* Restore the heap below I: the worst-ranked kept name at the root, so
   a candidate is judged against it alone. */
static void
top_sift_down (sugg_rank_top_t *top, int i)
{
  sugg_rank_top_ent_t t;
  int c;

  for (;;)
    {
      c = 2 * i + 1;
      if (c >= top->count)
	return;
      if (c + 1 < top->count && top_cmp (&top->ent[c + 1], &top->ent[c]) > 0)
	c++;
      if (top_cmp (&top->ent[c], &top->ent[i]) <= 0)
	return;
      t = top->ent[i];
      top->ent[i] = top->ent[c];
      top->ent[c] = t;
      i = c;
    }
}

void
sugg_rank_top_init (sugg_rank_top_t *top, const char *prefix, int max)
{
  top->count = 0;
  top->max = (max < 0) ? 0 : (max > SUGG_RANK_TOP_MAX) ? SUGG_RANK_TOP_MAX
							: max;
  top->prefix = prefix ? prefix : "";
}

void
sugg_rank_top_add (sugg_rank_top_t *top, const char *name)
{
  sugg_rank_top_ent_t c, t;
  rank_ent_t *e;
  int i, p;

  if (top->max == 0 || name == 0)
    return;
  c.name = (char *)name;
  c.exact = strcmp (name, top->prefix) == 0;
  e = rank_find (name, 0);
  c.freq = e ? e->freq : 0;
  c.tick = e ? e->tick : 0;
  c.pop = sugg_cmd_popularity (name);

  if (top->count == top->max)
    {
      /* Full: only a name that beats the worst kept one gets in.  The
	 trie hands names over in byte order, so a name tied with the
	 worst on everything else loses on the name, and costs nothing. */
      if (top_cmp (&c, &top->ent[0]) >= 0)
	return;
      xfree (top->ent[0].name);
      c.name = savestring (name);
      top->ent[0] = c;
      top_sift_down (top, 0);
      return;
    }

  c.name = savestring (name);
  i = top->count++;
  top->ent[i] = c;
  while (i > 0)
    {
      p = (i - 1) / 2;
      if (top_cmp (&top->ent[i], &top->ent[p]) <= 0)
	break;
      t = top->ent[i];
      top->ent[i] = top->ent[p];
      top->ent[p] = t;
      i = p;
    }
}

int
sugg_rank_top_take (sugg_rank_top_t *top, char **out)
{
  int n, k;

  /* Pop the worst into the last free slot until the heap is empty: OUT
     ends up best first. */
  n = top->count;
  for (k = n - 1; k >= 0; k--)
    {
      out[k] = top->ent[0].name;
      top->ent[0] = top->ent[--top->count];
      top_sift_down (top, 0);
    }
  return n;
}
