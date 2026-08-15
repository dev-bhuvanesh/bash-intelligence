/* strpool.h -- Bash IntelliSense: shared storage for repeated strings. */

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

#ifndef _SUGG_STRPOOL_H_
#define _SUGG_STRPOOL_H_

#include <sys/types.h>

/* One copy of each distinct string, shared by everything that needs it.

   The data this layer stores repeats heavily in exactly the places it
   is largest: every option of a command carries that command's name as
   its owner, and every entry in a directory listing carries the same
   one-word description.  Measured over a representative mix of options
   and directory entries, about two thirds of the string bytes stored
   were repeats of a string already held.

   Interning happens where data enters the model, not where it is read,
   so the cost is a hash of the string once at insertion and nothing at
   all on the lookup path: an interned string is an ordinary
   NUL-terminated char *, and every consumer keeps reading it exactly as
   before.

   Strings are reference counted.  The pool releases its bucket table
   as soon as the last reference goes, so a system that has torn
   everything down holds no memory here - which is what lets the
   existing leak checks keep working unchanged.

   Interned strings are immutable.  Nothing in this tree writes through
   an entry's string pointers, which is what makes sharing them safe;
   anything that starts wanting to must copy first. */

/* Take a reference to S, returning the shared copy.  NULL and "" are
   returned as NULL, matching the model's rule that both mean "nothing
   here".  The result is owned by the pool: release it with
   sugg_intern_release, never with xfree. */
extern const char *sugg_intern (const char *s);

/* Drop a reference taken by sugg_intern.  Safe on NULL.  Passing a
   pointer the pool did not hand out is a programming error, so the
   pool checks its own bookkeeping rather than trusting the caller. */
extern void sugg_intern_release (const char *s);

/* Number of distinct strings currently held, and how many references
   exist to them. */
extern int sugg_intern_unique (void);
extern unsigned long sugg_intern_refs (void);

/* Bytes actually stored, and bytes that would have been stored without
   sharing - the difference is what interning saved. */
extern size_t sugg_intern_bytes (void);
extern size_t sugg_intern_bytes_naive (void);

typedef struct sugg_intern_stats
  {
    unsigned long interns;	/* calls                            */
    unsigned long hits;		/* satisfied by an existing string  */
    unsigned long releases;
    unsigned long frees;	/* strings whose last reference went */
    int unique;
    unsigned long refs;
    size_t bytes;
    size_t bytes_naive;
  }
sugg_intern_stats_t;

extern void sugg_intern_stats (sugg_intern_stats_t *out);
extern void sugg_intern_reset_stats (void);

#endif /* _SUGG_STRPOOL_H_ */
