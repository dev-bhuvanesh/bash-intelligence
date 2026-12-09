/* ctxparse.h -- Bash IntelliSense: which command is the cursor in? */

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

#ifndef _SUGG_CTXPARSE_H_
#define _SUGG_CTXPARSE_H_

/* What sugg_parse_context found at the cursor. */
#define SUGG_CTX_NONE	0	/* nothing to suggest for: inside quotes,
				   a comment, an arithmetic expression or
				   an assignment being typed */
#define SUGG_CTX_CMD	1	/* *WS..*WE is the command word in force */

/* Work out which simple command the cursor at POINT is in, looking only
   at LINE[0..END).  On SUGG_CTX_CMD, *WS and *WE bound that command's
   word: the word being typed when the cursor is in it (*WE may lie past
   POINT), or the command whose arguments the cursor is among.  They are
   equal when no command word has been typed yet.

   A new simple command starts after an unquoted |, ;, &, newline, ( or
   ), and inside $( ) and ` `, so && || |& ;; and subshells are covered.
   Leading assignments (NAME=value) are skipped, and so are words that
   run the command after them - sudo, env, time, the reserved words that
   introduce a list, and a few more - unless an option follows one, in
   which case that word is the command and its options are what is
   being typed.

   A heuristic over a line still being typed, not a parser: it never
   fails, never allocates and touches nothing but its arguments, and
   when in doubt it answers SUGG_CTX_NONE rather than guess. */
extern int sugg_parse_context (const char *line, int end, int point,
			       int *ws, int *we);

#endif /* _SUGG_CTXPARSE_H_ */
