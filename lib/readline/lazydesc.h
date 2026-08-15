/* lazydesc.h -- Bash IntelliSense: deferred, once-only description
   resolution. */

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

#ifndef _SUGG_LAZYDESC_H_
#define _SUGG_LAZYDESC_H_

#include <sys/types.h>

/* Descriptions are expensive to obtain and cheap to remember, so this
   layer separates knowing that a command exists from knowing what it
   does, and guarantees the expensive half happens at most once.

   Discovering ls should cost the name and nothing else.  The
   description is obtained only if something actually needs to show it,
   and once obtained it is stored, so a second request never repeats the
   work.  A command that turns out to have no description at all is
   remembered as such - the absence is a result, and re-deriving it on
   every keystroke would be the most expensive answer in the system.

   THE RESOLVER MUST NOT RUN DURING REDRAW.

   That is the load-bearing rule here.  This project forbids spawning a
   subprocess from the redisplay path: doing so caused a long-lived
   terminal-corruption bug, which is why the curated tables exist in the
   first place.  Resolving a description by running man or --help is
   exactly such a subprocess, so the two entry points below are
   deliberately different:

     sugg_lazy_peek     answers from what is already known and never
                        resolves.  This is the one the drawing path
                        uses, and it cannot block, fork or fail.

     sugg_lazy_resolve  may call the installed resolver.  It belongs in
                        provider context - a deliberate request, an
                        idle moment, a background phase - and never in
                        a redisplay hook.

   A blank description remains the correct answer for a command nothing
   is known about.  Neither call invents text. */

/* What is known about one name. */
#define SUGG_LAZY_UNKNOWN	0	/* never looked                    */
#define SUGG_LAZY_RESOLVED	1	/* looked, and there is a text     */
#define SUGG_LAZY_NONE		2	/* looked, and there is none       */

#define SUGG_LAZY_MAX_NAME	256

/* Produce a description for NAME, or NULL when there is none.  The
   returned string is copied by this layer, so the resolver keeps
   ownership of whatever it returns. */
typedef const char *(*sugg_lazy_resolver_fn) (const char *name, void *arg);

extern int sugg_lazy_init (void);
extern void sugg_lazy_shutdown (void);
extern int sugg_lazy_ready (void);

/* Install the resolver, or NULL to remove it.  With no resolver
   installed, sugg_lazy_resolve degrades to sugg_lazy_peek - which is
   the safe default, and what a build that has not wired up a
   documentation reader gets. */
extern void sugg_lazy_set_resolver (sugg_lazy_resolver_fn fn, void *arg);

/* What is known, without resolving anything.  Returns the description
   or NULL, and stores the SUGG_LAZY_* state through STATE when it is
   not NULL.  Safe to call from anywhere, including redisplay. */
extern const char *sugg_lazy_peek (const char *name, int *state);

/* What is known, resolving once if it is not known yet.  Returns the
   description or NULL.  Must not be called from redisplay - see the
   rule above. */
extern const char *sugg_lazy_resolve (const char *name);

/* Record a description obtained by other means - a curated table, a
   persistent cache load - so that no resolution is ever attempted for
   it.  DESC may be NULL to record that there is none.  Returns 0, or
   -1 if it could not be stored, which simply means the next request
   resolves again. */
extern int sugg_lazy_store (const char *name, const char *desc);

/* Forget one name, so the next request resolves afresh.  For use when
   the underlying documentation is known to have changed. */
extern int sugg_lazy_forget (const char *name);

/* Forget everything. */
extern void sugg_lazy_clear (void);

extern int sugg_lazy_count (void);

typedef struct sugg_lazy_stats
  {
    unsigned long peeks;
    unsigned long hits;		/* answered from what was stored     */
    unsigned long misses;	/* peeked at something not yet known */
    unsigned long resolves;	/* the resolver was actually called  */
    unsigned long stores;
    unsigned long negative;	/* absences remembered               */
    unsigned long forgotten;
  }
sugg_lazy_stats_t;

extern void sugg_lazy_stats (sugg_lazy_stats_t *out);
extern void sugg_lazy_reset_stats (void);

#endif /* _SUGG_LAZYDESC_H_ */
