/* dirstamp.h -- Bash IntelliSense: what a directory looked like. */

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

#ifndef _SUGG_DIRSTAMP_H_
#define _SUGG_DIRSTAMP_H_

#include <sys/types.h>
#include <sys/stat.h>
#include <time.h>

/* Enough of a directory's stat to tell, without reading it, whether a
   listing taken earlier still describes it.  Every cache of directory
   contents in the engine - the directory listings, the command trie
   built from $PATH, the incremental watches - compares these.

   The identity is part of it: a path names a different directory after
   a cd (for "." and every relative name) or once a directory is removed
   and re-created, and a listing belongs to the directory, not the name.
   The change time catches an mtime put back by tar or touch -d, and the
   nanosecond parts catch what whole seconds miss.  Each of those gaps
   used to serve a stale listing: the stamps compared were the path
   string and a whole-second mtime. */
typedef struct sugg_dirstamp
{
  dev_t dev;
  ino_t ino;
  time_t mtime, ctime;
  long mtime_ns, ctime_ns;
  off_t size;
  int present;			/* the stat succeeded; all else 0 if not */
}
sugg_dirstamp_t;

/* A listing read this close (in seconds) to the directory's last change
   cannot be trusted on its stamp alone: timestamps are only as fine as
   the filesystem keeps them - whole seconds on some, two on FAT - so an
   entry created in the same tick as the read leaves the stamp exactly as
   it was. */
#define SUGG_DIRSTAMP_RACY_SECS	2

/* Fill *S from ST. */
extern void sugg_dirstamp_from_stat (const struct stat *st,
				     sugg_dirstamp_t *s);

/* Stamp PATH, following symbolic links.  Returns 0 on success; on
   failure returns -1 with errno set, and *S is zeroed (present == 0). */
extern int sugg_dirstamp_take (const char *path, sugg_dirstamp_t *s);

/* Non-zero when A and B are the same stamp. */
extern int sugg_dirstamp_equal (const sugg_dirstamp_t *a,
				const sugg_dirstamp_t *b);

/* Non-zero when a listing read at NOW, on a directory stamped S, may
   miss a change that leaves S as it is: the directory changed within
   SUGG_DIRSTAMP_RACY_SECS of NOW (or, by a clock ahead of ours, after
   it).  Such a listing is re-read at the next use, however its stamp
   compares. */
extern int sugg_dirstamp_racy (const sugg_dirstamp_t *s, time_t now);

#endif /* _SUGG_DIRSTAMP_H_ */
