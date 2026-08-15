/* suggmodel.c -- Bash IntelliSense: the suggestion data model. */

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

#define READLINE_LIBRARY

#if defined (HAVE_CONFIG_H)
#  include <config.h>
#endif

#include <sys/types.h>
#include <stdio.h>
#include <string.h>

#if defined (HAVE_STDLIB_H)
#  include <stdlib.h>
#else
#  include "ansi_stdlib.h"
#endif

#include "xmalloc.h"
#include "strpool.h"
#include "suggmodel.h"

/* Copy S, mapping both NULL and "" to NULL: the two mean the same thing
   ("nothing known") and keeping one representation means every consumer
   has a single case to test rather than two. */
static char *
dup_or_null (const char *s)
{
  size_t n;
  char *p;

  if (s == 0 || *s == '\0')
    return (char *)0;
  n = strlen (s);
  p = (char *)xmalloc (n + 1);
  memcpy (p, s, n + 1);
  return p;
}

/* Descriptions and owners are shared through the string pool rather
   than copied per entry.  These two fields are where the repetition
   actually is - every option of a command repeats that command's name,
   every entry of a directory listing repeats one description - while a
   name is close to unique and is the key everything hashes and sorts
   on, so it stays a plain private copy.

   The split is why interning costs nothing to read: an interned string
   is an ordinary char *, and the hash is paid once, here, when the
   entry is built. */
static char *
share_or_null (const char *s)
{
  return (char *) sugg_intern (s);
}

static void
unshare (char *s)
{
  sugg_intern_release (s);
}

/* Treat NULL and "" alike when comparing an owner. */
static int
same_parent (const char *a, const char *b)
{
  if (a == 0 || *a == '\0')
    return (b == 0 || *b == '\0');
  if (b == 0 || *b == '\0')
    return 0;
  return strcmp (a, b) == 0;
}

void
sugg_entry_init (sugg_entry_t *e)
{
  if (e == 0)
    return;
  e->name = e->desc = e->parent = (char *)0;
  e->kind = SUGG_KIND_UNKNOWN;
  e->origin = SUGG_ORIGIN_UNKNOWN;
  e->meta = SUGG_META_NONE;
  e->priority = SUGG_PRIORITY_DEFAULT;
}

void
sugg_entry_clear (sugg_entry_t *e)
{
  if (e == 0)
    return;
  xfree (e->name);
  unshare (e->desc);
  unshare (e->parent);
  sugg_entry_init (e);
}

int
sugg_entry_set (sugg_entry_t *e, int kind, int origin, const char *parent,
		const char *name, const char *desc)
{
  char *nn, *nd, *np;

  if (e == 0)
    return -1;

  if (name == 0 || *name == '\0')
    {
      sugg_entry_clear (e);
      return -1;
    }
  if (kind <= SUGG_KIND_UNKNOWN || kind >= SUGG_KIND_MAX)
    {
      sugg_entry_clear (e);
      return -1;
    }
  if (origin < 0 || origin >= SUGG_ORIGIN_MAX)
    origin = SUGG_ORIGIN_UNKNOWN;

  /* Copy the incoming strings before releasing the outgoing ones.  The
     obvious order - clear, then copy - reads freed memory the moment a
     caller updates an entry from its own fields, as in

       sugg_entry_set (&e, kind, origin, e.parent, e.name, "new text");

     which is a natural way to write "change one field" and would have
     been a use-after-free.  Copying first also means a failure here
     cannot leave E half-written: it is either fully the old value or
     fully the new one. */
  nn = dup_or_null (name);
  nd = share_or_null (desc);
  np = share_or_null (parent);

  sugg_entry_clear (e);

  e->name = nn;
  e->desc = nd;
  e->parent = np;
  e->kind = (unsigned short) kind;
  e->origin = (unsigned short) origin;
  return 0;
}

int
sugg_entry_copy (sugg_entry_t *dst, const sugg_entry_t *src)
{
  if (dst == 0)
    return -1;
  if (sugg_entry_valid (src) == 0)
    {
      sugg_entry_clear (dst);
      return -1;
    }
  if (dst == src)
    return 0;

  if (sugg_entry_set (dst, (int) src->kind, (int) src->origin, src->parent,
		      src->name, src->desc) != 0)
    return -1;
  dst->meta = src->meta;
  dst->priority = src->priority;
  return 0;
}

int
sugg_entry_valid (const sugg_entry_t *e)
{
  if (e == 0 || e->name == 0 || *e->name == '\0')
    return 0;
  return e->kind > SUGG_KIND_UNKNOWN && e->kind < SUGG_KIND_MAX;
}

int
sugg_entry_key_match (const sugg_entry_t *e, int kind, const char *parent,
		      const char *name)
{
  if (e == 0 || e->name == 0 || name == 0)
    return 0;
  if ((int) e->kind != kind)
    return 0;
  if (strcmp (e->name, name) != 0)
    return 0;
  return same_parent (e->parent, parent);
}

int
sugg_entry_same (const sugg_entry_t *a, const sugg_entry_t *b)
{
  if (a == 0 || b == 0)
    return 0;
  return sugg_entry_key_match (a, (int) b->kind, b->parent, b->name);
}

int
sugg_entry_owned_by (const sugg_entry_t *e, const char *parent)
{
  if (e == 0)
    return 0;
  return same_parent (e->parent, parent);
}

/* FNV-1a over the identity triple.  The kind and a separator are mixed
   in so that a command named "x" and an option named "x" - and an
   option "x" of two different commands - land in different buckets
   instead of colliding on every lookup. */
unsigned int
sugg_entry_hash (int kind, const char *parent, const char *name)
{
  unsigned int h = 2166136261u;
  const unsigned char *p;

  h ^= (unsigned int) (kind & 0xff);
  h *= 16777619u;

  if (parent != 0 && *parent != '\0')
    for (p = (const unsigned char *) parent; *p; p++)
      {
	h ^= (unsigned int) *p;
	h *= 16777619u;
      }
  h ^= 0xffu;			/* separator: "ab"+"c" != "a"+"bc" */
  h *= 16777619u;

  if (name != 0)
    for (p = (const unsigned char *) name; *p; p++)
      {
	h ^= (unsigned int) *p;
	h *= 16777619u;
      }
  return h;
}

static const char * const kind_names[SUGG_KIND_MAX] =
{
  "unknown", "command", "option", "file", "directory"
};

static const char * const origin_names[SUGG_ORIGIN_MAX] =
{
  "unknown", "curated", "path", "filesystem", "history", "registered"
};

const char *
sugg_kind_name (int kind)
{
  if (kind < 0 || kind >= SUGG_KIND_MAX)
    return "unknown";
  return kind_names[kind];
}

const char *
sugg_origin_name (int origin)
{
  if (origin < 0 || origin >= SUGG_ORIGIN_MAX)
    return "unknown";
  return origin_names[origin];
}
