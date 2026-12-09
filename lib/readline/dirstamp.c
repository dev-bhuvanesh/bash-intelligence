/* dirstamp.c -- Bash IntelliSense: what a directory looked like. */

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
#include <sys/stat.h>
#include <string.h>
#include <time.h>

#include "dirstamp.h"

/* The nanosecond part of a timestamp, where struct stat has one. */
#if defined (HAVE_STRUCT_STAT_ST_ATIM_TV_NSEC)
#  define ST_MTIME_NS(st)	((long)(st)->st_mtim.tv_nsec)
#  define ST_CTIME_NS(st)	((long)(st)->st_ctim.tv_nsec)
#elif defined (HAVE_STRUCT_STAT_ST_ATIMESPEC_TV_NSEC)
#  define ST_MTIME_NS(st)	((long)(st)->st_mtimespec.tv_nsec)
#  define ST_CTIME_NS(st)	((long)(st)->st_ctimespec.tv_nsec)
#elif defined (HAVE_STRUCT_STAT_ST_ATIMENSEC)
#  define ST_MTIME_NS(st)	((long)(st)->st_mtimensec)
#  define ST_CTIME_NS(st)	((long)(st)->st_ctimensec)
#else
#  define ST_MTIME_NS(st)	0L
#  define ST_CTIME_NS(st)	0L
#endif

void
sugg_dirstamp_from_stat (const struct stat *st, sugg_dirstamp_t *s)
{
  memset (s, 0, sizeof (*s));
  s->dev = st->st_dev;
  s->ino = st->st_ino;
  s->mtime = st->st_mtime;
  s->mtime_ns = ST_MTIME_NS (st);
  s->ctime = st->st_ctime;
  s->ctime_ns = ST_CTIME_NS (st);
  s->size = st->st_size;
  s->present = 1;
}

int
sugg_dirstamp_take (const char *path, sugg_dirstamp_t *s)
{
  struct stat st;

  if (path == 0 || stat (path, &st) != 0)
    {
      memset (s, 0, sizeof (*s));
      return -1;
    }
  sugg_dirstamp_from_stat (&st, s);
  return 0;
}

int
sugg_dirstamp_equal (const sugg_dirstamp_t *a, const sugg_dirstamp_t *b)
{
  /* Field by field: memcmp would also compare structure padding. */
  return a->present == b->present &&
	 a->dev == b->dev && a->ino == b->ino &&
	 a->mtime == b->mtime && a->mtime_ns == b->mtime_ns &&
	 a->ctime == b->ctime && a->ctime_ns == b->ctime_ns &&
	 a->size == b->size;
}

int
sugg_dirstamp_racy (const sugg_dirstamp_t *s, time_t now)
{
  return s->present &&
	 (s->mtime >= now - SUGG_DIRSTAMP_RACY_SECS ||
	  s->ctime >= now - SUGG_DIRSTAMP_RACY_SECS);
}
