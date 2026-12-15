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

/* How many distinct matches are surfaced in the popup. */
#define SUGG_HIST_SHOW	4
#define SUGG_HIST_MIN_USES	3	/* appear once used more than this */

/* Collect up to MAX distinct command lines run in this session that
   start with the PLEN bytes of PREFIX and were run more than
   SUGG_HIST_MIN_USES times, most used first, then most recent, into OUT
   as malloc'd strings the caller owns.  Lines equal to PREFIX itself
   are skipped (nothing to add), as are blank lines.  Returns the
   number of matches.  The lines come from the session table in
   ranking.c, never from the history file. */
extern int sugg_hist_lookup (const char *prefix, int plen,
			     char **out, int max);

/* Does nothing; kept for the engine's initialization call.  Lines from
   the history file are never suggested because only lines run in this
   session are ever recorded. */
extern void sugg_hist_mark_session_start (void);

#endif /* _SUGG_HISTMATCH_H_ */
