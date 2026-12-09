/* resultwin.h -- Bash IntelliSense: bounded retrieval of the visible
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

#ifndef _SUGG_RESULTWIN_H_
#define _SUGG_RESULTWIN_H_

#include "suggmodel.h"
#include "prefixidx.h"

/* The popup shows eight rows.  A prefix can match five thousand
   commands.  Ranking all five thousand to display eight of them is the
   work this layer exists to avoid.

   Selecting the best K of N is O(N log K) with a bounded heap, against
   O(N log N) to sort everything - but the constant factor matters more
   than the exponent here: the heap touches each candidate once and
   writes only when one displaces the current worst, so for K=8 and
   N=5000 the comparisons stay in the thousands rather than the tens of
   thousands, and nothing beyond the window is ever moved, copied or
   materialized.

   The total is still reported, because the scrollbar needs it: the
   thumb's size and position come from how many results exist, not from
   how many are on screen.  Counting them costs nothing - the prefix
   index already produced the range as a pair of bounds.

   The window borrows.  Entries in it are the database's own, exactly as
   in the index range it came from, so nothing here copies a suggestion
   object.

   How long the window itself stays usable depends on which path
   produced it.  An unranked window points straight into the range and
   lasts as long as the range does.  A ranked one points into this
   layer's selection buffer, which the next selection reuses - so read
   it, or copy out of it, before selecting again.  Selection is not
   re-entrant: a comparator must not call back into it. */

#define SUGG_WINDOW_OK		0
#define SUGG_WINDOW_ERR		(-1)
#define SUGG_WINDOW_MAX		256	/* largest window worth selecting */

/* Ranking [OFFSET, OFFSET+MAX) requires knowing the best OFFSET+MAX
   entries, so the selection buffer scales with how far down the window
   sits, not with the window.  This bound caps it: only the best
   SUGG_WINDOW_MAX_RANK entries are ranked, and every other entry follows
   them in the range's own order.  Windows at any offset are slices of
   that one sequence, so scrolling shows each entry exactly once, and the
   memory stays flat.  This is also the overflow guard on OFFSET+MAX.

   Where CMP calls two entries equal, the one earlier in the range comes
   first, so every window agrees on the order of equal entries. */
#define SUGG_WINDOW_MAX_RANK	4096

/* Ordering for selection: negative when A should appear before B.
   This is where ranking plugs in; the layer itself takes no view. */
typedef int (*sugg_window_cmp_fn) (const sugg_entry_t *a,
				   const sugg_entry_t *b, void *arg);

typedef struct sugg_result_window
  {
    const sugg_entry_t **items;	/* borrowed; the visible slice only  */
    int count;			/* how many are in the slice         */
    int total;			/* how many matched altogether       */
    int offset;			/* where the slice starts            */
  }
sugg_result_window_t;

typedef struct sugg_window_stats
  {
    unsigned long selections;
    unsigned long comparisons;	/* what the bounded selection cost   */
    unsigned long candidates;	/* how many were examined            */
    unsigned long emitted;	/* how many ended up in a window     */
    unsigned long shortcuts;	/* ranges small enough to skip work  */
  }
sugg_window_stats_t;

extern int sugg_window_init (void);
extern void sugg_window_shutdown (void);

/* Fill OUT with the entries of RANGE that belong at [OFFSET, OFFSET+MAX)
   once ordered by CMP, and with the total size of RANGE.

   CMP may be NULL, in which case the range's own order is used and the
   window is a plain slice - no selection happens at all, which is the
   cheapest path and the right one when the index order is already the
   display order.

   Returns SUGG_WINDOW_OK, or SUGG_WINDOW_ERR on a bad argument with
   OUT emptied.  An empty window is a valid answer, not an error. */
extern int sugg_window_select (const sugg_index_range_t *range,
			       sugg_window_cmp_fn cmp, void *arg,
			       int offset, int max,
			       sugg_result_window_t *out);

extern void sugg_window_stats (sugg_window_stats_t *out);
extern void sugg_window_reset_stats (void);

#endif /* _SUGG_RESULTWIN_H_ */
