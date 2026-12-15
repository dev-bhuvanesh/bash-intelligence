/* matcher.h -- Bash IntelliSense: trie-based command prefix matcher. */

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

#ifndef _SUGG_MATCHER_H_
#define _SUGG_MATCHER_H_

/* Register an additional command name for the rest of the session.
   These survive $PATH-triggered trie rebuilds. */
extern void sugg_matcher_add (const char *name);

/* The shell's own names - enabled builtins, reserved words, aliases,
   functions - replaced as a set: sugg_matcher_shell_begin, then
   sugg_matcher_shell_add once per name, then sugg_matcher_shell_end,
   which applies the set when it differs from the last one and returns
   non-zero then.  Meant for the start of every command line, so a
   function defined at one prompt is offered at the next and an unset
   one no longer is.  A set that has not changed costs one comparison;
   one that has patches the trie in place, without a rescan of $PATH.
   A name that is also a program on $PATH stays when the set drops it. */
extern void sugg_matcher_shell_begin (void);
extern void sugg_matcher_shell_add (const char *name);
extern int sugg_matcher_shell_end (void);

/* Collect up to MAX command names starting with PREFIX into OUT.  The
   returned strings are malloc'd; the caller owns and frees them.  The
   trie is built lazily on first use and rebuilt automatically whenever
   the value of $PATH changes, or sugg_matcher_revalidate finds that one
   of its directories did.  Returns the number of matches. */
extern int sugg_matcher_lookup (const char *prefix, char **out, int max);

/* Callback for sugg_matcher_foreach.  NAME is only valid for the
   duration of the call - copy it to keep it.  LEN is strlen(NAME).
   Return non-zero to stop the walk early, which is how a caller with a
   work budget keeps the cost bounded on a pathological $PATH. */
typedef int (*sugg_matcher_cb_t) (const char *name, int len, void *arg);

/* Enumerate every known command starting with PREFIX (0 or "" for all)
   without allocating anything.  Used by the fuzzy matcher, which scores
   each name as it is visited and keeps only its best few. */
extern void sugg_matcher_foreach (const char *prefix, sugg_matcher_cb_t fn,
				  void *arg);

/* Non-zero when NAME (exactly) is a known command: a $PATH executable,
   a registered builtin or a reserved word.  Used to filter history
   suggestions so mistyped lines do not resurface in the popup. */
extern int sugg_matcher_known (const char *name);

/* Generation counter, bumped every time the trie is (re)built.  Used by
   the LRU result cache to invalidate stale entries. */
extern unsigned int sugg_matcher_generation (void);

/* Force a rebuild on the next lookup. */
extern void sugg_matcher_invalidate (void);

/* Check whether any $PATH directory the trie was built from has changed
   since - a program installed or removed - and if so have the next
   lookup rebuild it.  Costs one stat per $PATH directory, so the engine
   calls it once per command line, never per keystroke.  Returns non-zero
   when a rebuild is due. */
extern int sugg_matcher_revalidate (void);

#endif /* _SUGG_MATCHER_H_ */
