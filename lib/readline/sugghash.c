/* sugghash.c -- Bash IntelliSense: the one string hash. */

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

#include "sugghash.h"

#define SUGG_HASH_PRIME	16777619u

unsigned int
sugg_hash_bytes (unsigned int h, const void *p, size_t n)
{
  const unsigned char *b;
  size_t i;

  b = (const unsigned char *) p;
  for (i = 0; i < n; i++)
    {
      h ^= (unsigned int) b[i];
      h *= SUGG_HASH_PRIME;
    }
  return h;
}

unsigned int
sugg_hash_str (unsigned int h, const char *s)
{
  const unsigned char *b;

  for (b = (const unsigned char *) s; *b; b++)
    {
      h ^= (unsigned int) *b;
      h *= SUGG_HASH_PRIME;
    }
  return h;
}
