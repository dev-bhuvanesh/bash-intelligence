/* sugghash.h -- Bash IntelliSense: the one string hash. */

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

#ifndef _SUGG_HASH_H_
#define _SUGG_HASH_H_

#include <stddef.h>

/* FNV-1a, 32 bits: cheap, and good enough for the short names the
   engine and its data layer hash.  Five modules carried a copy each,
   and pcache.c's checksum is on disk, so they must never drift apart:
   this is the only one.

   Both functions continue from H, so a key made of several parts is
   hashed by feeding the parts in turn, starting from SUGG_HASH_INIT. */
#define SUGG_HASH_INIT	2166136261u

/* Mix the N bytes at P into H. */
extern unsigned int sugg_hash_bytes (unsigned int h, const void *p, size_t n);

/* Mix the bytes of the NUL-terminated string S into H. */
extern unsigned int sugg_hash_str (unsigned int h, const char *s);

#endif /* _SUGG_HASH_H_ */
