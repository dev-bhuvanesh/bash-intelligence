/* fuzzy.c -- Bash IntelliSense: typo-tolerant command matching. */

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

   Overview
   --------
   Recovers the intended command when the typed word is close but not
   right: "cet" -> cat, "mkdr" -> mkdir, "chmdo" -> chmod, "grpe" ->
   grep, "pwsd" -> passwd.

   This is strictly a fallback tier.  suggestion.c only calls it when
   the exact-prefix matcher came back nearly empty, so a fuzzy hit can
   never displace a real prefix match, and normal typing does no fuzzy
   work at all.

   Search space.  Candidates are drawn from the trie subtree of the
   query's first character rather than the whole command set: people
   very rarely mistype the first letter, and it cuts the work by more
   than an order of magnitude (~90 names instead of ~2300 here).  Each
   candidate is scored as it is visited and thrown away unless it makes
   the running top-N, so a lookup allocates only for the handful of
   names it finally returns.

   Scoring.  Edit distance alone is not enough: for "pwsd" the closest
   command is "pwd" (one insertion), but "passwd" is what was meant and
   sits three edits away, below noise like "pldd" and "pppd" that are
   only two.  Folding in the same global popularity tier the popup
   already uses for ordering separates them - among similar-looking
   candidates, the command people actually run is the better guess.  */

#define READLINE_LIBRARY

#if defined (HAVE_CONFIG_H)
#  include <config.h>
#endif

#include <string.h>
#include <stdlib.h>

#include "rldefs.h"
#include "rlshell.h"
#include "xmalloc.h"

#include "fuzzy.h"
#include "matcher.h"
#include "descriptions.h"

/* Names longer than this are not worth scoring against a typo. */
#define FUZZY_MAX_LEN		64

/* Hard ceiling on edit distance considered at all. */
#define FUZZY_MAX_DIST		4

/* A distance up to this is accepted on its own; beyond it a candidate
   must also contain every character of the query (see bag_subset_p),
   which is what lets "pwsd" reach "passwd" without also dragging in
   every other three-edit neighbour. */
#define FUZZY_NEAR_DIST		2

/* How far the candidate may differ in length from the query. */
#define FUZZY_MAX_LENDIFF	3

/* score = FUZZY_DIST_WEIGHT * distance + popularity tier (lower wins).
   At weight 3 a command one tier more popular outranks one that is
   one third of an edit closer, which is the balance that puts "passwd"
   above "pldd"/"pppd" for "pwsd" while leaving the unambiguous cases
   ("cet" -> cat, "grpe" -> grep) firmly in first place. */
#define FUZZY_DIST_WEIGHT	3

/* Top-N kept during the walk. */
#define FUZZY_MAX_KEEP		8

/* Upper bound on candidates examined in one lookup.  On a normal system
   the first-character subtree holds a hundred or so names and this never
   binds; it exists so a pathological $PATH (tens of thousands of commands
   sharing a first letter) cannot turn a keystroke into a visible pause. */
#define FUZZY_MAX_VISITS	4000

typedef struct fuzzy_hit
{
  char name[FUZZY_MAX_LEN + 1];
  int score;
  int dist;
  int len;
}
fuzzy_hit_t;

typedef struct fuzzy_ctx
{
  const char *q;
  int qlen;
  unsigned char qcount[256];	/* character multiset of the query */
  fuzzy_hit_t hits[FUZZY_MAX_KEEP];
  int nhits;
  int visits;			/* candidates examined so far */
}
fuzzy_ctx_t;

/* ---------------------------------------------------------------- */
/*			  Distance						*/
/* ---------------------------------------------------------------- */

/* Optimal string alignment distance with an early cutoff.  Three
   rolling rows are enough: the transposition rule looks back two rows.
   Rows are fixed-size stack buffers, so nothing is allocated. */
int
sugg_fuzzy_distance (const char *a, int alen, const char *b, int blen,
		     int maxd)
{
  int r0[FUZZY_MAX_LEN + 1];	/* row i-2 */
  int r1[FUZZY_MAX_LEN + 1];	/* row i-1 */
  int r2[FUZZY_MAX_LEN + 1];	/* row i   */
  int *prev2, *prev, *cur, *tmp;
  int i, j, best;

  if (alen > FUZZY_MAX_LEN || blen > FUZZY_MAX_LEN)
    return maxd + 1;
  if (alen - blen > maxd || blen - alen > maxd)
    return maxd + 1;

  prev2 = r0;
  prev = r1;
  cur = r2;

  for (j = 0; j <= blen; j++)
    prev[j] = j;

  for (i = 1; i <= alen; i++)
    {
      cur[0] = i;
      best = cur[0];
      for (j = 1; j <= blen; j++)
	{
	  int cost, v;

	  cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
	  v = prev[j] + 1;
	  if (cur[j - 1] + 1 < v)
	    v = cur[j - 1] + 1;
	  if (prev[j - 1] + cost < v)
	    v = prev[j - 1] + cost;
	  if (i > 1 && j > 1 &&
	      a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1] &&
	      prev2[j - 2] + 1 < v)
	    v = prev2[j - 2] + 1;
	  cur[j] = v;
	  if (v < best)
	    best = v;
	}
      /* Every cell of this row already exceeds the budget, and rows
	 never decrease going down: no need to finish the matrix. */
      if (best > maxd)
	return maxd + 1;

      tmp = prev2;
      prev2 = prev;
      prev = cur;
      cur = tmp;
    }
  return (prev[blen] > maxd) ? maxd + 1 : prev[blen];
}

/* ---------------------------------------------------------------- */
/*			  Candidate scoring				*/
/* ---------------------------------------------------------------- */

/* Non-zero when NAME contains at least as many of each character as
   the query does - "pwsd" against "passwd".  Cheap: one pass over the
   candidate plus one over the query's distinct characters. */
static int
bag_subset_p (fuzzy_ctx_t *cx, const char *name, int len)
{
  unsigned char seen[256];
  int i;

  memset (seen, 0, sizeof (seen));
  for (i = 0; i < len; i++)
    {
      unsigned char c = (unsigned char)name[i];

      if (seen[c] < 255)
	seen[c]++;
    }
  for (i = 0; i < cx->qlen; i++)
    {
      unsigned char c = (unsigned char)cx->q[i];

      if (seen[c] < cx->qcount[c])
	return 0;
    }
  return 1;
}

/* Insert NAME into the running top-N if it scores well enough. */
static void
keep_hit (fuzzy_ctx_t *cx, const char *name, int len, int dist, int score)
{
  int i, worst_i;

  if (cx->nhits < FUZZY_MAX_KEEP)
    {
      i = cx->nhits++;
    }
  else
    {
      /* Replace the weakest entry, if this one beats it. */
      worst_i = 0;
      for (i = 1; i < cx->nhits; i++)
	if (cx->hits[i].score > cx->hits[worst_i].score)
	  worst_i = i;
      if (score >= cx->hits[worst_i].score)
	return;
      i = worst_i;
    }

  memcpy (cx->hits[i].name, name, (size_t)len);
  cx->hits[i].name[len] = '\0';
  cx->hits[i].score = score;
  cx->hits[i].dist = dist;
  cx->hits[i].len = len;
}

/* Trie callback: score one candidate. */
static int
fuzzy_visit (const char *name, int len, void *arg)
{
  fuzzy_ctx_t *cx = (fuzzy_ctx_t *)arg;
  int d, diff, score;

  if (++cx->visits > FUZZY_MAX_VISITS)
    return 1;			/* budget spent: stop the walk */

  if (len <= 0 || len > FUZZY_MAX_LEN)
    return 0;

  diff = len - cx->qlen;
  if (diff < 0)
    diff = -diff;
  if (diff > FUZZY_MAX_LENDIFF)
    return 0;

  /* An exact prefix match is not a typo - the prefix matcher has
     already offered it, and re-offering it here would duplicate. */
  if (len >= cx->qlen && memcmp (name, cx->q, (size_t)cx->qlen) == 0)
    return 0;

  d = sugg_fuzzy_distance (cx->q, cx->qlen, name, len, FUZZY_MAX_DIST);
  if (d > FUZZY_MAX_DIST)
    return 0;
  if (d > FUZZY_NEAR_DIST && bag_subset_p (cx, name, len) == 0)
    return 0;

  if (sugg_cmd_is_noise (name))
    return 0;

  score = FUZZY_DIST_WEIGHT * d + sugg_cmd_popularity (name);
  keep_hit (cx, name, len, d, score);
  return 0;
}

/* ---------------------------------------------------------------- */
/*			     Public					*/
/* ---------------------------------------------------------------- */

static int
fuzzy_enabled_p (void)
{
  char *v;

  v = sh_get_env_value ("BASH_INTELLISENSE_FUZZY");
  if (v == 0)
    return 1;
  if (v[0] == '0' || v[0] == 'n' || v[0] == 'N' ||
      v[0] == 'f' || v[0] == 'F' || v[0] == 'o' || v[0] == 'O')
    return (strcmp (v, "on") == 0 || strcmp (v, "ON") == 0) ? 1 : 0;
  return 1;
}

int
sugg_fuzzy_lookup (const char *query, int qlen, char **out, int max)
{
  fuzzy_ctx_t cx;
  char first[2];
  int i, j, n;

  if (query == 0 || out == 0 || max <= 0)
    return 0;
  if (qlen < SUGG_FUZZY_MIN_QUERY || qlen > FUZZY_MAX_LEN)
    return 0;
  if (fuzzy_enabled_p () == 0)
    return 0;

  memset (&cx, 0, sizeof (cx));
  cx.q = query;
  cx.qlen = qlen;
  for (i = 0; i < qlen; i++)
    {
      unsigned char c = (unsigned char)query[i];

      if (cx.qcount[c] < 255)
	cx.qcount[c]++;
    }

  /* Same first character: people mistype the middle of a word, not its
     start, and this is what keeps the scan small. */
  first[0] = query[0];
  first[1] = '\0';
  sugg_matcher_foreach (first, fuzzy_visit, &cx);

  /* Selection sort over at most FUZZY_MAX_KEEP entries: best score
     first, then closer edit distance, then shorter, then name order. */
  n = cx.nhits;
  for (i = 0; i < n; i++)
    {
      int best = i;

      for (j = i + 1; j < n; j++)
	{
	  fuzzy_hit_t *a = &cx.hits[j];
	  fuzzy_hit_t *b = &cx.hits[best];

	  if (a->score != b->score)
	    {
	      if (a->score < b->score)
		best = j;
	      continue;
	    }
	  if (a->dist != b->dist)
	    {
	      if (a->dist < b->dist)
		best = j;
	      continue;
	    }
	  if (a->len != b->len)
	    {
	      if (a->len < b->len)
		best = j;
	      continue;
	    }
	  if (strcmp (a->name, b->name) < 0)
	    best = j;
	}
      if (best != i)
	{
	  fuzzy_hit_t t = cx.hits[i];

	  cx.hits[i] = cx.hits[best];
	  cx.hits[best] = t;
	}
    }

  if (n > max)
    n = max;
  for (i = 0; i < n; i++)
    out[i] = savestring (cx.hits[i].name);
  return n;
}
