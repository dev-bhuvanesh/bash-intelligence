/* fuzzy.h -- Bash IntelliSense: typo-tolerant command matching. */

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

#ifndef _SUGG_FUZZY_H_
#define _SUGG_FUZZY_H_

/* Shortest query that is offered fuzzy matches.  One or two characters
   are far too ambiguous: every second command is within one edit of
   "ls", and the prefix matcher already answers those well. */
#define SUGG_FUZZY_MIN_QUERY	3

/* Fuzzy matching only runs when the exact-prefix matcher came back with
   fewer than this many results, so ordinary typing never pays for it
   and fuzzy hits can never push a real prefix match off the popup. */
#define SUGG_FUZZY_MIN_EXACT	5

/* Optimal string alignment distance (Levenshtein plus transposition of
   two adjacent characters, which covers the common "chmdo"/"grpe" slip)
   between A and B, giving up as soon as the distance is known to exceed
   MAXD - in which case MAXD + 1 is returned.  Allocation-free. */
extern int sugg_fuzzy_distance (const char *a, int alen,
				const char *b, int blen, int maxd);

/* Collect up to MAX commands that look like a typo of QUERY, best
   first.  The returned strings are malloc'd; the caller owns and frees
   them.  Returns the number written.  Returns 0 when the feature is
   disabled (BASH_INTELLISENSE_FUZZY=0) or QUERY is too short. */
extern int sugg_fuzzy_lookup (const char *query, int qlen,
			      char **out, int max);

#endif /* _SUGG_FUZZY_H_ */
