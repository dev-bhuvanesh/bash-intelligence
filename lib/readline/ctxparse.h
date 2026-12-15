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

/* What sugg_command_words calls for each word it finds: WORD points
   into the line and is LEN bytes long, with no terminating NUL. */
typedef void sugg_cmdword_fn (const char *word, int len, void *arg);

/* Call FN, in no particular order, for every word of LINE[0..END) that
   stands in command position: the command word of each simple command,
   and before it any word sugg_parse_context passes over to reach that
   word (sudo, env, time, the reserved words that introduce a list, ...).
   So "sudo apt update | grep -c x" gives sudo, apt and grep, and
   "make # rebuild" gives make.  Assignments are skipped, and the same
   rules decide where commands start as at the cursor.

   Meant for a whole line the shell has accepted; for one still being
   typed, sugg_parse_context says which command the cursor is in.  It
   takes time linear in END (a subshell is stepped over once by each
   enclosing command, and no more than CTX_MAX_DEPTH are tracked), never
   allocates, and returns how many words it reported. */
extern int sugg_command_words (const char *line, int end,
			       sugg_cmdword_fn *fn, void *arg);

/* Copy the value of the shell word that starts at P in LINE[0..END)
   into OUT, OUTSIZE bytes with the terminating NUL, quoting removed:
   'single' and "double" quotes and backslash escapes, as the shell
   would remove them.  *NEXT, when NEXT is set, is where the word ends
   (an unquoted blank or metacharacter, or END).

   Returns the value's length, or -1 when the value is not known from
   the text alone - the word holds an expansion ($, `) or an unquoted
   pattern character (*, ?, [) - or it does not fit in OUT.  An open
   quote or a trailing backslash is -1 too, unless PARTIAL is set: then
   the word is one still being typed, and runs to END.  A leading ~ is
   left as it is; what it stands for is the caller's business.  Like
   the rest of this file, it never allocates. */
extern int sugg_word_value (const char *line, int end, int p, int partial,
			    char *out, int outsize, int *next);

#endif /* _SUGG_CTXPARSE_H_ */
