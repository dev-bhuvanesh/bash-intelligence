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

/* One buffer, grown to the largest window ever asked for and then
   reused.  A selection on the keystroke path must not allocate, and the
   window is bounded by what a popup can show, so a single buffer of a
   couple of hundred pointers covers every request this will ever
   see. */
static const sugg_entry_t **heap = 0;
static int heap_cap = 0;
static sugg_window_stats_t stats;

/* The comparator and its argument for the current selection.  Passing
   them through the sift helpers as parameters would mean threading two
   extra arguments through the inner loop for no benefit; the selection
   is not re-entrant and does not need to be. */
static sugg_window_cmp_fn cur_cmp = 0;
static void *cur_arg = 0;

static int
worse (const sugg_entry_t *a, const sugg_entry_t *b)
{
  stats.comparisons++;
  return cur_cmp (a, b, cur_arg) > 0;	/* a sorts after b */
}

/* A max-heap on "sorts later", so the root is the worst entry currently
   held - the one a better candidate displaces. */
static void
sift_up (int i)
{
  while (i > 0)
    {
      int parent = (i - 1) / 2;

      if (worse (heap[i], heap[parent]) == 0)
	break;
      {
	const sugg_entry_t *t = heap[i];

	heap[i] = heap[parent];
	heap[parent] = t;
      }
      i = parent;
    }
}

static void
sift_down (int i, int n)
{
  for (;;)
    {
      int l = 2 * i + 1, r = l + 1, big = i;

      if (l < n && worse (heap[l], heap[big]))
	big = l;
      if (r < n && worse (heap[r], heap[big]))
	big = r;
      if (big == i)
	break;
      {
	const sugg_entry_t *t = heap[i];

	heap[i] = heap[big];
	heap[big] = t;
      }
      i = big;
    }
}

static int
cmp_for_sort (const void *a, const void *b)
{
  const sugg_entry_t *ea = *(const sugg_entry_t *const *) a;
  const sugg_entry_t *eb = *(const sugg_entry_t *const *) b;

  stats.comparisons++;
  return cur_cmp (ea, eb, cur_arg);
}

static void
ensure_cap (int n)
{
  if (n <= heap_cap)
    return;
  heap_cap = heap_cap ? heap_cap : 32;
  while (heap_cap < n)
    heap_cap *= 2;
  heap = (const sugg_entry_t **)
	 xrealloc (heap, (size_t) heap_cap * sizeof (const sugg_entry_t *));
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
  xfree (heap);
  heap = (const sugg_entry_t **) 0;
  heap_cap = 0;
}

int
sugg_window_select (const sugg_index_range_t *range, sugg_window_cmp_fn cmp,
		    void *arg, int offset, int max,
		    sugg_result_window_t *out)
{
  int total, want, i, n;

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

  /* No ordering asked for, or an ordering that cannot be produced
     within a bounded buffer: hand back a slice of the range as it
     stands.  Nothing is selected, nothing is copied, and the caller
     reads straight out of the index.

     The second case is a deep scroll.  Ranking position 100000 would
     need the best 100008 entries held at once, which is neither bounded
     nor what a popup showing eight rows is asking for; falling back
     keeps the promise in the name of this file.  The comparison is
     written so OFFSET+MAX is never evaluated, which is also what stops
     it overflowing. */
  if (cmp == 0 || offset > SUGG_WINDOW_MAX_RANK - max)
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

  /* Everything up to the end of the window has to be selected, because
     the window starts at OFFSET and the entries before it decide what
     lands in it. */
  want = offset + max;
  if (want > total)
    want = total;

  cur_cmp = cmp;
  cur_arg = arg;
  ensure_cap (want);

  /* Fill the heap with the first WANT, then let each remaining
     candidate displace the current worst only if it beats it.  A
     candidate that loses costs exactly one comparison, which is why a
     large range stays cheap: most of it never moves. */
  for (i = 0; i < want; i++)
    {
      heap[i] = range->items[i];
      sift_up (i);
    }
  for (i = want; i < total; i++)
    {
      stats.comparisons++;
      if (cur_cmp (range->items[i], heap[0], cur_arg) < 0)
	{
	  heap[0] = range->items[i];
	  sift_down (0, want);
	}
    }
  stats.candidates += (unsigned long) total;

  /* WANT entries, unordered among themselves.  Sorting them is over the
     window, not the range. */
  if (want > 1)
    qsort (heap, (size_t) want, sizeof (const sugg_entry_t *), cmp_for_sort);

  n = want - offset;
  if (n < 0)
    n = 0;
  if (n > max)
    n = max;
  out->items = &heap[offset];
  out->count = n;
  stats.emitted += (unsigned long) n;

  cur_cmp = 0;
  cur_arg = 0;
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
