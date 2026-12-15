/* matcher.c -- Bash IntelliSense: trie-based command prefix matcher. */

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
#include "rlshell.h"
#include "xmalloc.h"
#include "dirstamp.h"
#include "matcher.h"

/* Upper bound on the number of names inserted into the trie; protects
   against pathological $PATH contents.  Sized for systems with more
   than 50,000 executables. */
#define MATCHER_MAX_NAMES	200000

/* Maximum length of a command name we index. */
#define MATCHER_MAX_NAMELEN	256

/* A trie node.  Children are kept as a singly-linked list sorted by
   character so that a depth-first walk enumerates words in ascending
   byte order without any post-sorting.  Using sibling lists instead of
   a 256-pointer fanout keeps memory usage low even with tens of
   thousands of commands (a node is 24 bytes on LP64). */
typedef struct trie_node
{
  struct trie_node *child;	/* first child (smallest character) */
  struct trie_node *sibling;	/* next sibling (larger character) */
  unsigned char ch;		/* character on the edge leading here */
  unsigned char terminal;	/* TERM_* bits: why a word ends here */
}
trie_node_t;

/* Why a word is in the trie.  A name can be a program on $PATH and a
   shell function at once; when the function goes, the program stays. */
#define TERM_FIXED	1	/* $PATH, or sugg_matcher_add */
#define TERM_SHELL	2	/* the shell's own names, replaced per line */

/* Nodes are carved out of large slabs to avoid one malloc per node and
   to make teardown (rebuild on $PATH change) a handful of frees. */
#define TRIE_SLAB_NODES	4096

typedef struct trie_slab
{
  struct trie_slab *next;
  int used;
  trie_node_t nodes[TRIE_SLAB_NODES];
}
trie_slab_t;

/* Extra names registered through sugg_matcher_add.  They are
   re-inserted after every rebuild. */
typedef struct extra_name
{
  struct extra_name *next;
  char name[1];			/* flexible-array idiom, C89 compatible */
}
extra_name_t;

static trie_node_t *trie_root = 0;
static trie_slab_t *trie_slabs = 0;
static int trie_names = 0;		/* number of words inserted */
static unsigned int trie_generation = 0;
static int trie_dirty = 1;		/* rebuild needed */
static char *trie_path_copy = 0;	/* $PATH value the trie was built from */
static extra_name_t *extra_names = 0;

/* The shell's own names (sugg_matcher_shell_*): each set is a run of
   NUL-terminated names, kept whole so the next line's set can be told
   apart from this one's with one comparison. */
typedef struct name_set
{
  char *s;
  size_t len, cap;
}
name_set_t;

static name_set_t shell_cur, shell_next;
static int shell_collecting = 0;

/* The $PATH directories the trie was built from, as they were then, so
   that sugg_matcher_revalidate can tell whether a program was installed
   or removed since.  Without them only a change to the value of $PATH
   caused a rebuild, and a program installed from this very shell was
   not offered until the next session. */
typedef struct path_dir
{
  char *dir;				/* the $PATH element; "" means "." */
  sugg_dirstamp_t stamp;
}
path_dir_t;

static path_dir_t *path_dirs = 0;
static int path_ndirs = 0, path_cap = 0;
static int path_racy = 0;		/* one changed too close to the build */

/* ---------------------------------------------------------------- */
/*		     Node allocation and teardown		    */
/* ---------------------------------------------------------------- */

/* Allocate one trie node from the slab allocator. */
static trie_node_t *
trie_node_alloc (void)
{
  trie_slab_t *s;

  s = trie_slabs;
  if (s == 0 || s->used == TRIE_SLAB_NODES)
    {
      s = (trie_slab_t *)xmalloc (sizeof (trie_slab_t));
      s->next = trie_slabs;
      s->used = 0;
      trie_slabs = s;
    }
  return &s->nodes[s->used++];
}

/* Free every slab, forgetting the whole trie at once. */
static void
trie_free_all (void)
{
  trie_slab_t *s, *n;

  for (s = trie_slabs; s; s = n)
    {
      n = s->next;
      xfree (s);
    }
  trie_slabs = 0;
  trie_root = 0;
  trie_names = 0;
}

/* ---------------------------------------------------------------- */
/*			    Insertion				    */
/* ---------------------------------------------------------------- */

/* Find or create the child of NODE reached with character C, keeping
   the sibling list sorted by character. */
static trie_node_t *
trie_child (trie_node_t *node, unsigned char c)
{
  trie_node_t *p, *prev, *nn;

  prev = 0;
  for (p = node->child; p && p->ch < c; prev = p, p = p->sibling)
    ;
  if (p && p->ch == c)
    return p;

  nn = trie_node_alloc ();
  nn->child = 0;
  nn->ch = c;
  nn->terminal = 0;
  nn->sibling = p;
  if (prev)
    prev->sibling = nn;
  else
    node->child = nn;
  return nn;
}

/* Insert NAME into the trie for the reason BIT (TERM_*).  Duplicate
   insertions are harmless. */
static void
trie_insert (const char *name, int bit)
{
  trie_node_t *n;
  const unsigned char *p;

  if (name == 0 || *name == '\0' || trie_names >= MATCHER_MAX_NAMES)
    return;
  if (strlen (name) >= MATCHER_MAX_NAMELEN)
    return;

  if (trie_root == 0)
    {
      trie_root = trie_node_alloc ();
      trie_root->child = trie_root->sibling = 0;
      trie_root->ch = 0;
      trie_root->terminal = 0;
    }

  n = trie_root;
  for (p = (const unsigned char *)name; *p; p++)
    n = trie_child (n, *p);
  if (n->terminal == 0)
    trie_names++;
  n->terminal |= (unsigned char) bit;
}

/* Withdraw the reason BIT for NAME.  The node stays, ending no word if
   no other reason is left; the next rebuild reclaims it. */
static void
trie_unmark (const char *name, int bit)
{
  trie_node_t *n, *c;
  const unsigned char *p;

  for (n = trie_root, p = (const unsigned char *)name; n && *p; p++)
    {
      for (c = n->child; c && c->ch < *p; c = c->sibling)
	;
      n = (c && c->ch == *p) ? c : 0;
    }
  if (n == 0 || n == trie_root || (n->terminal & bit) == 0)
    return;
  n->terminal &= (unsigned char) ~bit;
  if (n->terminal == 0)
    trie_names--;
}

/* Apply FN (NAME, BIT) to every name of SET. */
static void
set_apply (const name_set_t *set, void (*fn) (const char *, int), int bit)
{
  size_t i;

  for (i = 0; i < set->len; i += strlen (set->s + i) + 1)
    (*fn) (set->s + i, bit);
}

/* ---------------------------------------------------------------- */
/*			 Building from $PATH			    */
/* ---------------------------------------------------------------- */

/* Return non-zero if FULLPATH names a regular file with any execute
   bit set. */
static int
executable_file_p (const char *fullpath)
{
  struct stat st;

  if (stat (fullpath, &st) != 0)
    return 0;
  return (S_ISREG (st.st_mode) && (st.st_mode & (S_IXUSR|S_IXGRP|S_IXOTH)));
}

/* Scan one $PATH directory and insert every executable found. */
static void
trie_scan_dir (const char *dir)
{
  DIR *d;
  struct dirent *e;
  char full[4096];
  size_t dl, nl;

  d = opendir (*dir ? dir : ".");
  if (d == 0)
    return;

  dl = strlen (*dir ? dir : ".");
  while ((e = readdir (d)) != 0)
    {
      if (e->d_name[0] == '.' &&
	  (e->d_name[1] == '\0' ||
	   (e->d_name[1] == '.' && e->d_name[2] == '\0')))
	continue;
#if defined (DT_DIR)
      if (e->d_type == DT_DIR)
	continue;		/* fast path: skip obvious directories */
#endif
      nl = strlen (e->d_name);
      if (dl + 1 + nl + 1 > sizeof (full))
	continue;
      memcpy (full, *dir ? dir : ".", dl);
      full[dl] = '/';
      memcpy (full + dl + 1, e->d_name, nl + 1);
      if (executable_file_p (full))
	trie_insert (e->d_name, TERM_FIXED);
      if (trie_names >= MATCHER_MAX_NAMES)
	break;
    }
  closedir (d);
}

static void
path_dirs_clear (void)
{
  int i;

  for (i = 0; i < path_ndirs; i++)
    xfree (path_dirs[i].dir);
  path_ndirs = 0;
  path_racy = 0;
}

/* Remember DIR, a $PATH element about to be scanned, as it is now.  The
   stamp is taken before the scan, so a change made during it shows up
   as a difference later rather than being lost. */
static void
path_dirs_add (const char *dir, time_t now)
{
  path_dir_t *pd;

  if (path_ndirs == path_cap)
    {
      path_cap = path_cap ? path_cap * 2 : 16;
      path_dirs = (path_dir_t *)xrealloc (path_dirs,
					  path_cap * sizeof (path_dir_t));
    }
  pd = &path_dirs[path_ndirs++];
  pd->dir = savestring (dir);
  sugg_dirstamp_take (*dir ? dir : ".", &pd->stamp);
  if (sugg_dirstamp_racy (&pd->stamp, now))
    path_racy = 1;
}

/* (Re)build the trie from the current $PATH plus the registered extra
   names.  This is the only place that reads the $PATH directories;
   ordinary keystroke lookups never do. */
static void
trie_build (void)
{
  char *path, *copy, *p, *q;
  extra_name_t *en;
  time_t now;

  trie_free_all ();
  path_dirs_clear ();
  now = time ((time_t *)0);

  path = sh_get_env_value ("PATH");
  if (path == 0)
    path = "";

  xfree (trie_path_copy);
  trie_path_copy = savestring (path);

  copy = savestring (path);
  for (p = copy; p && *p; p = q)
    {
      q = strchr (p, ':');
      if (q)
	*q++ = '\0';
      else
	q = p + strlen (p);
      path_dirs_add (p, now);
      trie_scan_dir (p);
    }
  xfree (copy);

  for (en = extra_names; en; en = en->next)
    trie_insert (en->name, TERM_FIXED);
  set_apply (&shell_cur, trie_insert, TERM_SHELL);

  trie_dirty = 0;
  trie_generation++;
}

/* Rebuild the trie if it has never been built or if $PATH changed
   since the last build.  Comparing the saved $PATH string is O(len)
   and performed at most once per lookup. */
static void
trie_ensure (void)
{
  char *path;

  if (trie_dirty || trie_root == 0)
    {
      trie_build ();
      return;
    }
  path = sh_get_env_value ("PATH");
  if (path == 0)
    path = "";
  if (trie_path_copy == 0 || strcmp (path, trie_path_copy) != 0)
    trie_build ();
}

/* ---------------------------------------------------------------- */
/*			     Lookup				    */
/* ---------------------------------------------------------------- */

/* Depth-first collection of words below NODE.  BUF holds the word
   accumulated so far (length DEPTH).  Appends malloc'd strings to
   OUT until MAX results are gathered.  Returns the updated count. */
static int
trie_collect (trie_node_t *node, char *buf, int depth, char **out,
	      int count, int max)
{
  trie_node_t *c;

  if (count >= max || depth >= MATCHER_MAX_NAMELEN - 1)
    return count;

  if (node->terminal)
    {
      buf[depth] = '\0';
      out[count++] = savestring (buf);
      if (count >= max)
	return count;
    }

  for (c = node->child; c && count < max; c = c->sibling)
    {
      buf[depth] = (char)c->ch;
      count = trie_collect (c, buf, depth + 1, out, count, max);
    }
  return count;
}

/* Public: collect up to MAX command names starting with PREFIX. */
int
sugg_matcher_lookup (const char *prefix, char **out, int max)
{
  trie_node_t *n;
  const unsigned char *p;
  char buf[MATCHER_MAX_NAMELEN];
  size_t plen;

  if (prefix == 0 || *prefix == '\0' || max <= 0)
    return 0;

  trie_ensure ();
  if (trie_root == 0)
    return 0;

  /* Walk down to the node representing PREFIX. */
  n = trie_root;
  for (p = (const unsigned char *)prefix; *p; p++)
    {
      trie_node_t *c;

      for (c = n->child; c && c->ch < *p; c = c->sibling)
	;
      if (c == 0 || c->ch != *p)
	return 0;
      n = c;
    }

  plen = strlen (prefix);
  if (plen >= sizeof (buf))
    return 0;
  memcpy (buf, prefix, plen);
  return trie_collect (n, buf, (int)plen, out, 0, max);
}

/* Depth-first walk below NODE handing every complete word to FN.
   Unlike trie_collect this allocates nothing: the callback sees BUF,
   which is reused, so a callback that wants to keep a name must copy
   it. */
static int
trie_walk (trie_node_t *node, char *buf, int depth,
	   sugg_matcher_cb_t fn, void *arg)
{
  trie_node_t *c;

  if (depth >= MATCHER_MAX_NAMELEN - 1)
    return 0;

  if (node->terminal)
    {
      buf[depth] = '\0';
      if ((*fn) (buf, depth, arg))
	return 1;
    }

  for (c = node->child; c; c = c->sibling)
    {
      buf[depth] = (char)c->ch;
      if (trie_walk (c, buf, depth + 1, fn, arg))
	return 1;
    }
  return 0;
}

/* Public: enumerate every known command starting with PREFIX (pass ""
   or 0 for all of them) without allocating.  Used by the fuzzy matcher,
   which scores names as it sees them and keeps only its top few. */
void
sugg_matcher_foreach (const char *prefix, sugg_matcher_cb_t fn, void *arg)
{
  trie_node_t *n;
  const unsigned char *p;
  char buf[MATCHER_MAX_NAMELEN];
  size_t plen;

  if (fn == 0)
    return;

  trie_ensure ();
  if (trie_root == 0)
    return;

  n = trie_root;
  plen = 0;
  if (prefix && *prefix)
    {
      for (p = (const unsigned char *)prefix; *p; p++)
	{
	  trie_node_t *c;

	  for (c = n->child; c && c->ch < *p; c = c->sibling)
	    ;
	  if (c == 0 || c->ch != *p)
	    return;
	  n = c;
	}
      plen = strlen (prefix);
      if (plen >= sizeof (buf))
	return;
      memcpy (buf, prefix, plen);
    }
  trie_walk (n, buf, (int)plen, fn, arg);
}

/* Public: exact membership test.  Walks the trie for NAME and checks
   the terminal bits; O(strlen) with no allocation. */
int
sugg_matcher_known (const char *name)
{
  trie_node_t *n, *c;
  const unsigned char *p;

  if (name == 0 || *name == '\0')
    return 0;

  trie_ensure ();
  if (trie_root == 0)
    return 0;

  n = trie_root;
  for (p = (const unsigned char *)name; *p; p++)
    {
      for (c = n->child; c && c->ch < *p; c = c->sibling)
	;
      if (c == 0 || c->ch != *p)
	return 0;
      n = c;
    }
  return n->terminal != 0;
}

/* Public: register an always-available command name. */
void
sugg_matcher_add (const char *name)
{
  extra_name_t *en;
  size_t l;

  if (name == 0 || *name == '\0')
    return;
  l = strlen (name);
  en = (extra_name_t *)xmalloc (sizeof (extra_name_t) + l);
  memcpy (en->name, name, l + 1);
  en->next = extra_names;
  extra_names = en;
  if (trie_root)
    trie_insert (name, TERM_FIXED);	/* already built: insert now */
}

/* Public: see matcher.h. */
void
sugg_matcher_shell_begin (void)
{
  shell_next.len = 0;
  shell_collecting = 1;
}

void
sugg_matcher_shell_add (const char *name)
{
  size_t l;

  if (shell_collecting == 0 || name == 0 || *name == '\0')
    return;
  l = strlen (name);
  if (l >= MATCHER_MAX_NAMELEN)
    return;
  if (shell_next.len + l + 1 > shell_next.cap)
    {
      shell_next.cap = (shell_next.len + l + 1) * 2 + 256;
      shell_next.s = (char *)xrealloc (shell_next.s, shell_next.cap);
    }
  memcpy (shell_next.s + shell_next.len, name, l + 1);
  shell_next.len += l + 1;
}

int
sugg_matcher_shell_end (void)
{
  name_set_t t;

  if (shell_collecting == 0)
    return 0;
  shell_collecting = 0;
  if (shell_next.len == shell_cur.len &&
      (shell_cur.len == 0 ||
       memcmp (shell_next.s, shell_cur.s, shell_cur.len) == 0))
    return 0;			/* the usual case: nothing changed */

  /* A built trie is patched in place - this costs the names, not a
     rescan of $PATH.  An unbuilt one takes the set when it is built. */
  if (trie_root && trie_dirty == 0)
    {
      set_apply (&shell_cur, trie_unmark, TERM_SHELL);
      set_apply (&shell_next, trie_insert, TERM_SHELL);
    }
  t = shell_cur;
  shell_cur = shell_next;
  shell_next = t;
  trie_generation++;		/* cached results are stale */
  return 1;
}

/* Public: current build generation. */
unsigned int
sugg_matcher_generation (void)
{
  return trie_generation;
}

/* Public: force a rebuild on next lookup. */
void
sugg_matcher_invalidate (void)
{
  trie_dirty = 1;
}

/* Public: see matcher.h. */
int
sugg_matcher_revalidate (void)
{
  sugg_dirstamp_t now;
  int i;

  if (trie_root == 0 || trie_dirty)
    return 0;			/* the next lookup builds it anyway */
  for (i = 0; i < path_ndirs; i++)
    {
      if (path_racy == 0)
	{
	  sugg_dirstamp_take (*path_dirs[i].dir ? path_dirs[i].dir : ".",
			      &now);
	  if (sugg_dirstamp_equal (&now, &path_dirs[i].stamp))
	    continue;
	}
      trie_dirty = 1;
      return 1;
    }
  return 0;
}
