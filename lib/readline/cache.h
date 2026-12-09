/* cache.h -- Bash IntelliSense: directory cache and LRU query cache. */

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

#ifndef _SUGG_CACHE_H_
#define _SUGG_CACHE_H_

/* One cached directory entry. */
typedef struct sugg_dent
{
  char *name;			/* entry name, no trailing slash */
  unsigned char is_dir;		/* directory (or symlink to one) */
  unsigned char is_hidden;	/* name begins with '.' */
  unsigned char is_link;	/* symbolic link to a directory */
  unsigned char is_git;		/* contains a .git subdirectory */
  unsigned char is_mount;	/* st_dev differs from the parent */
}
sugg_dent_t;

/* Return the cached listing of directory DIR (all entries, sorted:
   visible entries alphabetically, then hidden entries alphabetically).
   A listing belongs to the directory's device and inode, whatever path
   named it, and is re-read when the directory's modification or change
   time (to the nanosecond where available) or size differs, or when it
   was read too soon after a change for those to be trusted.  On success
   stores the entry array in
   *ENTS and returns the entry count; returns -1 if DIR cannot be
   read.  The returned array is owned by the cache; do not free it and
   do not use it across another sugg_dircache_get call. */
extern int sugg_dircache_get (const char *dir, sugg_dent_t **ents);

/* LRU cache of complete popup query results, keyed by an arbitrary
   string.  GEN is a caller-supplied generation number; a stored entry
   whose generation differs from the one presented at lookup time is
   treated as a miss.  Values are NULL-terminated arrays of strings.
   The cache stores private copies; the caller keeps ownership of the
   arrays it passes in and receives ownership of the array returned by
   sugg_lru_get. */
extern char **sugg_lru_get (const char *key, unsigned int gen, int *count);
extern void sugg_lru_put (const char *key, unsigned int gen,
			  char * const *names, int count);
extern void sugg_lru_flush (void);

#endif /* _SUGG_CACHE_H_ */
