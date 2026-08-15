/* histmatch.h -- Bash IntelliSense: history-based line suggestions. */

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

#ifndef _SUGG_HISTMATCH_H_
#define _SUGG_HISTMATCH_H_

/* How many history entries are scanned (most recent first) and how
   many distinct matches are surfaced in the popup. */
#define SUGG_HIST_SCAN	2000
#define SUGG_HIST_SHOW	4
#define SUGG_HIST_MIN_USES	3	/* appear only after this many uses */

/* Collect up to MAX distinct history lines that start with the PLEN
   bytes of PREFIX, most recent first, into OUT as malloc'd strings the
   caller owns.  Lines equal to PREFIX itself are skipped (nothing to
   add), as are blank lines.  Returns the number of matches.  The scan
   runs over the in-memory history list only; it never touches the
   history file. */
extern int sugg_hist_lookup (const char *prefix, int plen,
			     char **out, int max);

/* Record where this session's history begins; earlier (file-loaded)
   entries are never suggested. */
extern void sugg_hist_mark_session_start (void);

#endif /* _SUGG_HISTMATCH_H_ */
