/* histmatch.c -- Bash IntelliSense: history-based line suggestions. */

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

   The popup's history source: previously executed command lines whose
   text starts with what the user has typed so far.

   The lines come from the engine's own session table in ranking.c,
   which learns a line only once the shell has kept it in its history
   list (history_settle in suggestion.c): a line HISTCONTROL=ignorespace,
   HISTIGNORE or "set +o history" leaves out is never learnt, so it is
   never offered back.  The counting is the engine's own, though, so
   ignoredups or erasedups folding a repeat into an earlier entry still
   counts it as a use, HISTSIZE trimming the list forgets nothing, and a
   line loaded from the history file at startup is never suggested -
   only lines run in this shell are counted.  No filesystem access, no
   allocation beyond the returned matches. */

#define READLINE_LIBRARY

#if defined (HAVE_CONFIG_H)
#  include <config.h>
#endif

#include "ranking.h"
#include "histmatch.h"

/* Kept for the engine's initialization call.  Nothing to do: the
   promoted-line table lives in this process's memory only, so it
   starts empty in every new shell and is gone when it exits.  Lines
   loaded from the history file are never counted, because only lines
   run here are recorded. */
void
sugg_hist_mark_session_start (void)
{
}

/* Public: collect up to MAX promoted command lines starting with
   PREFIX (PLEN bytes), most used first. */
int
sugg_hist_lookup (const char *prefix, int plen, char **out, int max)
{
  if (plen <= 0 || max <= 0)
    return 0;
  /* The engine's own session table, not the shell's history list (see
     the top of this file).  It lives in RAM for the life of this shell
     only. */
  return sugg_rank_lines (prefix, plen,
			  (unsigned int)SUGG_HIST_MIN_USES, out, max);
}
