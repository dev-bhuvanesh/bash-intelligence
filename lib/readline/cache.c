/* cache.c -- Bash IntelliSense: directory cache and LRU query cache. */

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
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <dirent.h>

#if defined (HAVE_UNISTD_H)
#  include <unistd.h>
#endif
#if defined (HAVE_STDLIB_H)
#  include <stdlib.h>
#else
#  include "ansi_stdlib.h"
#endif

#include "rldefs.h"
#include "xmalloc.h"
#include "dirstamp.h"
#include "cache.h"

/* ---------------------------------------------------------------- */
/*			 Directory cache			    */
/* ---------------------------------------------------------------- */

#define DIRCACHE_SLOTS	16	/* directories cached simultaneously */
#define DIRCACHE_MAX	4096	/* max entries kept per directory */
#define GIT_PROBE_MAX	128	/* probe .git for at most this many entries */

/* A slot belongs to a directory, not to a name (see dirstamp.h).  It
   used to be found by the path string and trusted while the mtime matched
   to the second, so "." after a cd, or a directory removed and re-created
   under the same name, was served the other directory's listing whenever
   the two happened to share a modification second. */
typedef struct dircache_slot
{
  char *path;			/* path it was last loaded from; NULL when empty */
  sugg_dirstamp_t stamp;	/* the directory when it was loaded */
  int racy;			/* loaded too close to a change to trust */
  unsigned int lru;		/* last-use tick for replacement */
  sugg_dent_t *ents;
  int count;
}
dircache_slot_t;

static dircache_slot_t dslots[DIRCACHE_SLOTS];
static unsigned int dclock = 0;

/* Release the entry array owned by SLOT. */
static void
slot_free_entries (dircache_slot_t *s)
{
  int i;

  for (i = 0; i < s->count; i++)
    xfree (s->ents[i].name);
  xfree (s->ents);
  s->ents = 0;
  s->count = 0;
}

/* qsort comparator: visible entries first (alphabetical), hidden
   entries afterwards (alphabetical). */
static int
dent_cmp (const void *va, const void *vb)
{
  const sugg_dent_t *a = (const sugg_dent_t *)va;
  const sugg_dent_t *b = (const sugg_dent_t *)vb;

  if (a->is_hidden != b->is_hidden)
    return a->is_hidden - b->is_hidden;
  return strcmp (a->name, b->name);
}

/* (Re)load SLOT from directory PATH.  Returns 0 on success. */
static int
slot_load (dircache_slot_t *s, const char *path, const struct stat *dstp)
{
  DIR *d;
  struct dirent *e;
  char full[4096];
  size_t dl, nl;
  struct stat st;
  sugg_dent_t *v;
  int n, cap, i;

  d = opendir (path);
  if (d == 0)
    return -1;

  cap = 64;
  n = 0;
  v = (sugg_dent_t *)xmalloc (cap * sizeof (sugg_dent_t));
  dl = strlen (path);

  while ((e = readdir (d)) != 0 && n < DIRCACHE_MAX)
    {
      int is_dir, is_link;

      /* Skip "." and ".."; ".." is synthesized by the caller so that it
	 can always be shown first. */
      if (e->d_name[0] == '.' &&
	  (e->d_name[1] == '\0' ||
	   (e->d_name[1] == '.' && e->d_name[2] == '\0')))
	continue;

      nl = strlen (e->d_name);
      if (dl + 1 + nl + 8 > sizeof (full))
	continue;
      memcpy (full, path, dl);
      full[dl] = '/';
      memcpy (full + dl + 1, e->d_name, nl + 1);

      is_dir = is_link = 0;
#if defined (DT_DIR) && defined (DT_LNK) && defined (DT_UNKNOWN)
      if (e->d_type == DT_DIR)
	is_dir = 1;
      else if (e->d_type == DT_LNK || e->d_type == DT_UNKNOWN)
	{
	  if (stat (full, &st) == 0 && S_ISDIR (st.st_mode))
	    {
	      is_dir = 1;
	      is_link = (e->d_type == DT_LNK);
	    }
	}
#else
      {
	struct stat lst;

	if (lstat (full, &lst) == 0)
	  {
	    if (S_ISDIR (lst.st_mode))
	      is_dir = 1;
	    else if (S_ISLNK (lst.st_mode) &&
		     stat (full, &st) == 0 && S_ISDIR (st.st_mode))
	      is_dir = is_link = 1;
	  }
      }
#endif

      if (n == cap)
	{
	  cap *= 2;
	  v = (sugg_dent_t *)xrealloc (v, cap * sizeof (sugg_dent_t));
	}
      v[n].name = savestring (e->d_name);
      v[n].is_dir = (unsigned char)is_dir;
      v[n].is_hidden = (e->d_name[0] == '.');
      v[n].is_link = (unsigned char)is_link;
      v[n].is_git = 0;
      v[n].is_mount = 0;

      /* Mount-point detection: a subdirectory living on a different
	 device than its parent is a mount point. */
      if (is_dir && stat (full, &st) == 0 && st.st_dev != dstp->st_dev)
	v[n].is_mount = 1;
      n++;
    }
  closedir (d);

  qsort (v, (size_t)n, sizeof (sugg_dent_t), dent_cmp);

  /* Git-repository detection for the entries most likely to be shown.
     Bounded so huge directories stay cheap. */
  for (i = 0; i < n && i < GIT_PROBE_MAX; i++)
    {
      if (v[i].is_dir == 0)
	continue;
      nl = strlen (v[i].name);
      if (dl + 1 + nl + 6 < sizeof (full))
	{
	  memcpy (full, path, dl);
	  full[dl] = '/';
	  memcpy (full + dl + 1, v[i].name, nl);
	  memcpy (full + dl + 1 + nl, "/.git", 6);
	  if (stat (full, &st) == 0)
	    v[i].is_git = 1;
	}
    }

  slot_free_entries (s);
  xfree (s->path);
  s->path = savestring (path);
  sugg_dirstamp_from_stat (dstp, &s->stamp);
  s->racy = sugg_dirstamp_racy (&s->stamp, time ((time_t *)0));
  s->ents = v;
  s->count = n;
  return 0;
}

/* Nonzero when S's listing still describes the directory whose stat is
   ST.  Only called for the slot whose identity matches. */
static int
slot_fresh (const dircache_slot_t *s, const struct stat *st)
{
  sugg_dirstamp_t now;

  if (s->racy)
    return 0;
  sugg_dirstamp_from_stat (st, &now);
  return sugg_dirstamp_equal (&s->stamp, &now);
}

/* Public: get the (possibly cached) listing of DIR. */
int
sugg_dircache_get (const char *dir, sugg_dent_t **ents)
{
  struct stat st;
  dircache_slot_t *s, *victim;
  int i;

  if (dir == 0 || *dir == '\0')
    dir = ".";
  if (stat (dir, &st) != 0 || S_ISDIR (st.st_mode) == 0)
    return -1;

  /* Cache hit: the same directory, its stamps unchanged. */
  victim = &dslots[0];
  for (i = 0; i < DIRCACHE_SLOTS; i++)
    {
      s = &dslots[i];
      if (s->path && s->stamp.dev == st.st_dev && s->stamp.ino == st.st_ino)
	{
	  if (slot_fresh (s, &st) == 0 && slot_load (s, dir, &st) != 0)
	    return -1;
	  s->lru = ++dclock;
	  *ents = s->ents;
	  return s->count;
	}
      if (s->path == 0)
	victim = s;			/* prefer empty slots */
      else if (victim->path && s->lru < victim->lru)
	victim = s;			/* else least recently used */
    }

  if (slot_load (victim, dir, &st) != 0)
    return -1;
  victim->lru = ++dclock;
  *ents = victim->ents;
  return victim->count;
}

/* ---------------------------------------------------------------- */
/*			   LRU query cache			    */
/* ---------------------------------------------------------------- */

#define LRU_SLOTS	32

typedef struct lru_slot
{
  char *key;			/* NULL when empty */
  unsigned int gen;		/* generation at store time */
  unsigned int lru;		/* last-use tick */
  char **names;			/* stored copies */
  int count;
}
lru_slot_t;

static lru_slot_t lslots[LRU_SLOTS];
static unsigned int lclock = 0;

/* Free the payload of SLOT. */
static void
lru_slot_free (lru_slot_t *s)
{
  int i;

  for (i = 0; i < s->count; i++)
    xfree (s->names[i]);
  xfree (s->names);
  xfree (s->key);
  memset (s, 0, sizeof (*s));
}

/* Duplicate a string vector of COUNT entries. */
static char **
vec_copy (char * const *names, int count)
{
  char **v;
  int i;

  v = (char **)xmalloc ((count + 1) * sizeof (char *));
  for (i = 0; i < count; i++)
    v[i] = savestring (names[i]);
  v[count] = 0;
  return v;
}

/* Public: look KEY up; returns a fresh copy the caller owns, or NULL. */
char **
sugg_lru_get (const char *key, unsigned int gen, int *count)
{
  int i;

  for (i = 0; i < LRU_SLOTS; i++)
    if (lslots[i].key && strcmp (lslots[i].key, key) == 0)
      {
	if (lslots[i].gen != gen)
	  {
	    lru_slot_free (&lslots[i]);	/* stale generation */
	    return 0;
	  }
	lslots[i].lru = ++lclock;
	*count = lslots[i].count;
	return vec_copy (lslots[i].names, lslots[i].count);
      }
  return 0;
}

/* Public: store a result set under KEY. */
void
sugg_lru_put (const char *key, unsigned int gen, char * const *names,
	      int count)
{
  int i;
  lru_slot_t *victim;

  victim = &lslots[0];
  for (i = 0; i < LRU_SLOTS; i++)
    {
      if (lslots[i].key && strcmp (lslots[i].key, key) == 0)
	{
	  victim = &lslots[i];
	  break;
	}
      if (lslots[i].key == 0)
	victim = &lslots[i];
      else if (victim->key && lslots[i].lru < victim->lru)
	victim = &lslots[i];
    }
  lru_slot_free (victim);
  victim->key = savestring (key);
  victim->gen = gen;
  victim->lru = ++lclock;
  victim->names = vec_copy (names, count);
  victim->count = count;
}

/* Public: drop every cached query result. */
void
sugg_lru_flush (void)
{
  int i;

  for (i = 0; i < LRU_SLOTS; i++)
    if (lslots[i].key)
      lru_slot_free (&lslots[i]);
}
