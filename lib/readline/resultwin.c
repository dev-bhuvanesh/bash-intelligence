/* resultwin.c -- Bash IntelliSense: bounded retrieval of the visible
   part of a result set. */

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
#include "prefixidx.h"
#include "resultwin.h"

/* Selection works on positions in the range rather than on the entries
   themselves.  The order is CMP's, and where CMP calls two entries
   equal the one earlier in the range comes first.  That is a strict
   total order, so "the best K" is the first K of one fixed sequence for
   every K - which is what lets consecutive windows tile that sequence.
   Ties used to be left to the heap and to qsort, which are not stable,
   so two windows could disagree about the order of equal entries.

   Two buffers, grown to the largest request ever seen and then reused:
   the selected positions, and the window of entry pointers handed back.
   Both are bounded by SUGG_WINDOW_MAX_RANK, never by the range. */
static int *sel = 0;
static int sel_cap = 0;
static const sugg_entry_t **win = 0;
static int win_cap = 0;
static sugg_window_stats_t stats;

/* The comparator, its argument and the range for the current selection.
   Passing them through the sift helpers as parameters would mean
   threading three extra arguments through the inner loop for no
   benefit; the selection is not re-entrant and does not need to be. */
static sugg_window_cmp_fn cur_cmp = 0;
static void *cur_arg = 0;
static const sugg_entry_t * const *cur_items = 0;

/* Negative when position I sorts before position J. */
static int
order (int i, int j)
{
  int c;

  stats.comparisons++;
  c = cur_cmp (cur_items[i], cur_items[j], cur_arg);
  if (c != 0)
    return c;
  return (i < j) ? -1 : (i > j);
}

/* A max-heap on "sorts later", so the root is the worst position
   currently held - the one a better candidate displaces. */
static void
sift_up (int i)
{
  while (i > 0)
    {
      int parent = (i - 1) / 2, t;

      if (order (sel[i], sel[parent]) <= 0)
	break;
      t = sel[i];
      sel[i] = sel[parent];
      sel[parent] = t;
      i = parent;
    }
}

static void
sift_down (int i, int n)
{
  for (;;)
    {
      int l = 2 * i + 1, r = l + 1, big = i, t;

      if (l < n && order (sel[l], sel[big]) > 0)
	big = l;
      if (r < n && order (sel[r], sel[big]) > 0)
	big = r;
      if (big == i)
	break;
      t = sel[i];
      sel[i] = sel[big];
      sel[big] = t;
      i = big;
    }
}

static int
cmp_for_sort (const void *a, const void *b)
{
  return order (*(const int *) a, *(const int *) b);
}

static int
cmp_position (const void *a, const void *b)
{
  int x = *(const int *) a, y = *(const int *) b;

  return (x < y) ? -1 : (x > y);
}

static void
ensure_sel (int n)
{
  if (n <= sel_cap)
    return;
  sel_cap = sel_cap ? sel_cap : 32;
  while (sel_cap < n)
    sel_cap *= 2;
  sel = (int *) xrealloc (sel, (size_t) sel_cap * sizeof (int));
}

static void
ensure_win (int n)
{
  if (n <= win_cap)
    return;
  win_cap = win_cap ? win_cap : 32;
  while (win_cap < n)
    win_cap *= 2;
  win = (const sugg_entry_t **)
	xrealloc (win, (size_t) win_cap * sizeof (const sugg_entry_t *));
}

/* Leave the best WANT positions of the TOTAL in the range at the front
   of SEL, in order.  A candidate that loses to the worst one held costs
   exactly one comparison, which is why a large range stays cheap: most
   of it never moves. */
static void
select_best (int want, int total)
{
  int i;

  ensure_sel (want);
  for (i = 0; i < want; i++)
    {
      sel[i] = i;
      sift_up (i);
    }
  for (i = want; i < total; i++)
    if (order (i, sel[0]) < 0)
      {
	sel[0] = i;
	sift_down (0, want);
      }
  stats.candidates += (unsigned long) total;
  if (want > 1)
    qsort (sel, (size_t) want, sizeof (int), cmp_for_sort);
}

int
sugg_window_init (void)
{
  memset (&stats, 0, sizeof (stats));
  return 0;
}

void
sugg_window_shutdown (void)
{
  xfree (sel);
  sel = (int *) 0;
  sel_cap = 0;
  xfree (win);
  win = (const sugg_entry_t **) 0;
  win_cap = 0;
}

int
sugg_window_select (const sugg_index_range_t *range, sugg_window_cmp_fn cmp,
		    void *arg, int offset, int max,
		    sugg_result_window_t *out)
{
  int total, want, i, n, pos, k, skip;

  if (out == 0)
    return SUGG_WINDOW_ERR;
  out->items = (const sugg_entry_t **) 0;
  out->count = 0;
  out->total = 0;
  out->offset = 0;

  if (range == 0 || offset < 0 || max < 0)
    return SUGG_WINDOW_ERR;
  if (max > SUGG_WINDOW_MAX)
    max = SUGG_WINDOW_MAX;

  total = range->count;
  out->total = total;
  out->offset = offset;
  stats.selections++;

  if (total <= 0 || max == 0 || offset >= total)
    return SUGG_WINDOW_OK;	/* an empty window is a real answer */

  /* No ordering asked for: hand back a slice of the range as it stands.
     Nothing is selected, nothing is copied, and the caller reads
     straight out of the index. */
  if (cmp == 0)
    {
      n = total - offset;
      if (n > max)
	n = max;
      out->items = (const sugg_entry_t **) &range->items[offset];
      out->count = n;
      stats.shortcuts++;
      stats.emitted += (unsigned long) n;
      return SUGG_WINDOW_OK;
    }

  cur_cmp = cmp;
  cur_arg = arg;
  cur_items = range->items;
  ensure_win (max);

  /* Everything up to the end of the window has to be selected, because
     the window starts at OFFSET and the entries before it decide what
     lands in it.  The comparison is written so OFFSET+MAX is never
     evaluated past the bound, which is also what stops it overflowing. */
  if (offset <= SUGG_WINDOW_MAX_RANK - max)
    {
      want = offset + max;
      if (want > total)
	want = total;
      select_best (want, total);
      n = want - offset;
      for (i = 0; i < n; i++)
	win[i] = range->items[sel[offset + i]];
    }
  else
    {
      /* A deep scroll.  Ranking position 100000 would need the best
	 100008 entries held at once, which is neither bounded nor what a
	 popup showing eight rows is asking for.  So the order has two
	 parts: the best SUGG_WINDOW_MAX_RANK entries ranked, then every
	 other entry in range order.  The deep region used to be a plain
	 slice of the range, which repeats entries the ranked part already
	 showed and skips others: scrolling through 6000 commands showed
	 904 of them twice.  Finding "every other entry" needs the ranked
	 set, so this costs one bounded selection, never a buffer that
	 grows with OFFSET. */
      k = SUGG_WINDOW_MAX_RANK;
      if (k > total)
	k = total;
      select_best (k, total);
      n = 0;
      for (i = offset; i < k && n < max; i++)
	win[n++] = range->items[sel[i]];

      /* The rest of the window comes from the unranked part.  Sorting
	 the ranked positions lets one pass over the range skip them. */
      qsort (sel, (size_t) k, sizeof (int), cmp_position);
      skip = (offset > k) ? offset - k : 0;
      for (pos = 0, i = 0; pos < total && n < max; pos++)
	{
	  while (i < k && sel[i] < pos)
	    i++;
	  if (i < k && sel[i] == pos)
	    continue;		/* already shown in the ranked part */
	  if (skip > 0)
	    {
	      skip--;
	      continue;
	    }
	  win[n++] = range->items[pos];
	}
    }

  out->items = win;
  out->count = n;
  stats.emitted += (unsigned long) n;

  cur_cmp = 0;
  cur_arg = 0;
  cur_items = 0;
  return SUGG_WINDOW_OK;
}

void
sugg_window_stats (sugg_window_stats_t *out)
{
  if (out)
    *out = stats;
}

void
sugg_window_reset_stats (void)
{
  memset (&stats, 0, sizeof (stats));
}
