/* suggprov.c -- Bash IntelliSense: the suggestion providers. */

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

   What the popup offers, as a function of the line and the cursor and
   nothing else.  This file decides which command the cursor is in and
   which of its words, picks the provider for what that command takes -
   commands, directories, files or its flags - and builds the candidate
   list.  It never reads readline's state, draws, or touches a key
   binding: suggestion.c hands it the line and shows what comes back,
   and a test can call sugg_compute with any line it likes.  It used to
   live inside suggestion.c's glue, where the only way to exercise it
   was a shell on a pseudo-terminal. */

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

#include "rldefs.h"
#include "chardefs.h"
#include "rlshell.h"
#include "tilde.h"
#include "xmalloc.h"

#include "suggprov.h"
#include "ctxparse.h"
#include "matcher.h"
#include "histmatch.h"
#include "ranking.h"
#include "cache.h"
#include "fuzzy.h"
#include "descriptions.h"
#include "fileicons.h"

/* The longest argument a directory or file provider looks at. */
#define SUGG_ARG_MAX	2048

void
sugg_list_clear (sugg_list_t *list)
{
  int i;

  for (i = 0; i < list->count; i++)
    xfree (list->items[i].text);
  list->count = 0;
  list->mode = SUGG_MODE_NONE;
  list->region_start = list->anchor_cols = 0;
  xfree (list->dirpath);
  list->dirpath = 0;
  xfree (list->keep);
  list->keep = 0;
}

/* Append one item; the caller has checked there is room. */
static void
add_item (sugg_list_t *list, char *text, int icon, const char *desc)
{
  sugg_item_t *it;

  it = &list->items[list->count++];
  it->text = text;
  it->icon = icon;
  it->desc = desc;
}

int
sugg_prefix_cols (const char *s, int bytes)
{
  int i, cols;

  cols = 0;
  for (i = 0; i < bytes; i++)
    if (((unsigned char)s[i] & 0xc0) != 0x80)	/* skip UTF-8 tails */
      cols++;
  return cols;
}

/* ---------------------------------------------------------------- */
/*			   Commands				    */
/* ---------------------------------------------------------------- */

/* Append CAND[0..N) as commands, freeing each one a history line above
   already offers (HIST[0..H)) or that is noise.  Takes every string. */
static void
add_commands (sugg_list_t *list, char **cand, int n, char **hist, int h)
{
  int i, j;

  for (i = 0; i < n; i++)
    {
      /* A command identical to a history line above adds nothing. */
      for (j = 0; j < h; j++)
	if (strcmp (cand[i], hist[j]) == 0)
	  break;
      if (j < h || sugg_cmd_is_noise (cand[i]) ||
	  list->count >= SUGG_MAX_ITEMS)
	xfree (cand[i]);
      else
	add_item (list, cand[i], SUGG_ICON_CMD, 0);
    }
}

/* Choosing the best SUGG_MAX_ITEMS commands under a prefix.  The
   ranking policy orders by exact match, use, recency, curated
   popularity and then byte order; a name that is not the prefix, has
   no recorded use and is not in the popularity table ties with every
   other such name on all but the last, so among those the trie's own
   byte order decides.  The walk can therefore stop once it has seen a
   popup's worth: past that point only a used or a popular name could
   still make the list, and those are few and found directly.  Walking
   every match instead cost 4.7 ms per cache miss for a one-letter
   prefix on a 50,000-command $PATH. */
typedef struct cmd_walk
{
  sugg_rank_top_t *top;
  int seen;			/* names the trie walk has offered */
  char *last;			/* the last of them, once it stopped early */
}
cmd_walk_t;

/* sugg_matcher_foreach callback: the first SUGG_MAX_ITEMS names in byte
   order. */
static int
walk_name (const char *name, int len, void *arg)
{
  cmd_walk_t *w;

  (void)len;
  w = (cmd_walk_t *)arg;
  if (sugg_cmd_is_noise (name))
    return 0;			/* never shown, so it takes no place */
  sugg_rank_top_add (w->top, name);
  if (++w->seen < SUGG_MAX_ITEMS)
    return 0;
  w->last = savestring (name);
  return 1;
}

/* A used or popular name past the walk's stopping point, if it is a
   command at all: the table of uses also holds names that were typed
   but never existed, and the popularity table names commands this
   system may not have. */
static int
beyond_walk (const cmd_walk_t *w, const char *name)
{
  return strcmp (name, w->last) > 0 && sugg_matcher_known (name) &&
	 sugg_cmd_is_noise (name) == 0;
}

static void
used_name (const char *name, void *arg)
{
  cmd_walk_t *w;

  w = (cmd_walk_t *)arg;
  if (beyond_walk (w, name))
    sugg_rank_top_add (w->top, name);
}

/* A popular name that also has a recorded use was offered already. */
static void
popular_name (const char *name, void *arg)
{
  cmd_walk_t *w;
  unsigned int freq, tick;

  w = (cmd_walk_t *)arg;
  sugg_rank_stats (name, &freq, &tick);
  if (freq == 0 && tick == 0 && beyond_walk (w, name))
    sugg_rank_top_add (w->top, name);
}

/* The selection must hold a whole popup. */
typedef char sugg_top_holds_popup[(SUGG_MAX_ITEMS <= SUGG_RANK_TOP_MAX)
				  ? 1 : -1];

/* Up to SUGG_MAX_ITEMS commands starting with PREFIX into OUT, best
   first; returns how many.  The caller owns them. */
static int
best_commands (const char *prefix, char **out)
{
  static sugg_rank_top_t top;	/* 128 entries: kept off the stack */
  cmd_walk_t w;

  sugg_rank_top_init (&top, prefix, SUGG_MAX_ITEMS);
  w.top = &top;
  w.seen = 0;
  w.last = 0;
  sugg_matcher_foreach (prefix, walk_name, &w);
  if (w.last)
    {
      sugg_rank_foreach_used (prefix, used_name, &w);
      sugg_popular_foreach (prefix, popular_name, &w);
      xfree (w.last);
    }
  return sugg_rank_top_take (&top, out);
}

/* Fill LIST with command-word suggestions for PREFIX (PLEN bytes).
   Uses the LRU result cache keyed on the prefix and the matcher
   generation, so repeated prefixes cost one hash probe. */
static void
command_items (sugg_list_t *list, const char *prefix, int plen)
{
  char key[300];
  char *raw[SUGG_MAX_ITEMS];
  char *hist[SUGG_HIST_SHOW];
  char **cached;
  char pbuf[280];
  int n, i, h, room;

  if (plen <= 0 || plen >= (int)sizeof (pbuf))
    return;
  memcpy (pbuf, prefix, (size_t)plen);
  pbuf[plen] = '\0';

  /* Command words containing a slash are paths; leave those to normal
     TAB completion. */
  if (strchr (pbuf, '/') || pbuf[0] == '$' || pbuf[0] == '"' ||
      pbuf[0] == '\'' || pbuf[0] == '-')
    return;

  /* History lines first, most used first.  These are recomputed on
     every keystroke (the table changes after each command, so they
     must not go through the LRU cache); the scan is bounded and runs
     in memory only.  Lines whose command word is not a known command
     (mistyped and failed commands, e.g. "gti stauts") are dropped so
     typos never resurface; words containing '/', '=' or '$' (paths,
     assignments, expansions) are kept, since the trie cannot vouch
     for those. */
  h = sugg_hist_lookup (pbuf, plen, hist, SUGG_HIST_SHOW);
  for (i = 0; i < h; i++)
    {
      const char *w, *e;
      char word[256];
      size_t wl;
      int keep;

      w = hist[i];
      while (*w == ' ' || *w == '\t')
	w++;
      e = w;
      while (*e && *e != ' ' && *e != '\t')
	e++;
      wl = (size_t)(e - w);

      keep = 1;
      if (wl == 0 || wl >= sizeof (word))
	keep = 0;
      else if (memchr (w, '/', wl) || memchr (w, '=', wl) ||
	       memchr (w, '$', wl))
	keep = 1;
      else
	{
	  memcpy (word, w, wl);
	  word[wl] = '\0';
	  /* "cd DIR" and "pushd DIR" lines are noise at the command
	     position: the directory popup after the command covers
	     them, ranked by use.  Decided by the argument type, so it
	     holds for every command that takes a directory; it used to
	     be "cd" by name, and pushd lines came back. */
	  keep = sugg_arg_type (word) != SUGG_ARG_DIR
		 && sugg_matcher_known (word);
	}

      if (keep)
	add_item (list, hist[i], SUGG_ICON_HIST, 0);
      else
	xfree (hist[i]);
    }
  /* The kept lines, for the dedupe check below. */
  h = 0;
  for (i = 0; i < list->count; i++)
    hist[h++] = list->items[i].text;

  /* The ranked list comes from the result cache, or from the trie, in
     which case it is ranked and stored for the next keystroke with the
     same prefix.  Either way it is the same list, and goes in the same
     way: these used to be two copies of the loop below.

     Every name the prefix matches is ranked (best_commands), and only
     the best are kept.  This used to rank the alphabetically first 512
     matches, so under a short prefix a command used every day but late
     in the alphabet could never reach the top.  The cache holds a full
     popup's worth, whatever the history lines above take this time:
     add_commands stops when the popup is full, and a list cut to this
     keystroke's room came back short on the next one. */
  sprintf (key, "C\037%s", pbuf);
  cached = sugg_lru_get (key, sugg_matcher_generation (), &n);
  if (cached)
    {
      add_commands (list, cached, n, hist, h);
      xfree (cached);
    }
  else
    {
      n = best_commands (pbuf, raw);
      /* The generation may have changed if the walk rebuilt the trie;
	 store under the current one. */
      sugg_lru_put (key, sugg_matcher_generation (), raw, n);
      add_commands (list, raw, n, hist, h);
    }

  /* Typo tolerance, strictly as a fallback: only when exact prefix
     matching came back nearly empty, so a fuzzy guess can never push a
     real prefix match off the popup and ordinary typing pays nothing
     for the feature.  "cet" reaches cat, "mkdr" reaches mkdir. */
  {
    int ncmd = 0;

    for (i = 0; i < list->count; i++)
      if (list->items[i].icon == SUGG_ICON_CMD)
	ncmd++;

    /* Nothing to recover from when the word is already a real command:
       typing "grep" in full should not also offer gzip and grog. */
    if (ncmd < SUGG_FUZZY_MIN_EXACT && list->count < SUGG_MAX_ITEMS &&
	sugg_matcher_known (pbuf) == 0)
      {
	char *fz[SUGG_FUZZY_MIN_EXACT + 3];
	int nf, j;

	room = SUGG_MAX_ITEMS - list->count;
	if (room > (int)(sizeof (fz) / sizeof (fz[0])))
	  room = (int)(sizeof (fz) / sizeof (fz[0]));
	nf = sugg_fuzzy_lookup (pbuf, plen, fz, room);
	for (i = 0; i < nf; i++)
	  {
	    /* Never duplicate something already offered. */
	    for (j = 0; j < list->count; j++)
	      if (strcmp (list->items[j].text, fz[i]) == 0)
		break;
	    if (j < list->count)
	      xfree (fz[i]);
	    else
	      add_item (list, fz[i], SUGG_ICON_CMD, 0);
	  }
      }
  }

  /* Every description is resolved here, once per candidate list.  The
     popup measures its description column over the whole list, and
     resolving only the visible window at draw time made the frame grow
     wider as the user scrolled onto longer descriptions. */
  for (i = 0; i < list->count; i++)
    if (list->items[i].icon == SUGG_ICON_CMD && list->items[i].desc == 0)
      list->items[i].desc = sugg_cmd_description (list->items[i].text);
}

/* ---------------------------------------------------------------- */
/*		     Directories and files			    */
/* ---------------------------------------------------------------- */

/* Pick the icon for a cached directory entry.  DIRPATH is the parent
   directory, HOME the user's home directory (may be NULL). */
static int
dir_icon (const char *dirpath, const sugg_dent_t *d, const char *home)
{
  char full[4096];

  if (d->is_link)
    return SUGG_ICON_LINK;
  if (d->is_git)
    return SUGG_ICON_GIT;
  if (d->is_mount)
    return sugg_mount_icon (dirpath);
  if (home && *home &&
      (size_t)snprintf (full, sizeof (full), "%s/%s", dirpath, d->name)
	< sizeof (full) &&
      strcmp (full, home) == 0)
    return SUGG_ICON_HOME;
  return SUGG_ICON_DIR;
}

/* Comparator for directory entries: visible before hidden, then higher
   use frequency, then more recent use, then byte order.  This floats
   the directories the user actually goes to to the top. */
static int
dir_item_cmp (const void *va, const void *vb)
{
  const sugg_item_t *a = (const sugg_item_t *)va;
  const sugg_item_t *b = (const sugg_item_t *)vb;
  int ha, hb;
  unsigned int fa, fb, ta, tb;

  ha = a->text[0] == '.';
  hb = b->text[0] == '.';
  if (ha != hb)
    return ha - hb;

  sugg_rank_dir_stats (a->text, &fa, &ta);
  sugg_rank_dir_stats (b->text, &fb, &tb);
  if (fa != fb)
    return (fb > fa) ? 1 : -1;
  if (ta != tb)
    return (tb > ta) ? 1 : -1;
  return strcmp (a->text, b->text);
}

/* A name to offer for BASE (BLEN bytes) typed: it starts with BASE, and
   a hidden one only once a dot has been typed.  The listing never holds
   "." or ".." (cache.c leaves them out); sugg_list_dirs adds ".." where
   it belongs. */
static int
entry_matches (const sugg_dent_t *d, const char *base, int blen)
{
  if (blen == 0 && d->is_hidden)
    return 0;
  return strncmp (d->name, base, (size_t)blen) == 0;
}

void
sugg_list_dirs (sugg_list_t *list, const char *dirpath, const char *base,
		int blen)
{
  sugg_dent_t *ents;
  char *home;
  int n, i, dstart;

  /* Replace what the list holds: the browser lists each level it
     enters into the same list. */
  for (i = 0; i < list->count; i++)
    xfree (list->items[i].text);
  list->count = 0;

  /* ".." always comes first when it matches what has been typed. */
  if (strncmp ("..", base, (size_t)blen) == 0)
    add_item (list, savestring (".."), SUGG_ICON_PARENT, 0);

  home = sh_get_env_value ("HOME");
  n = sugg_dircache_get (dirpath, &ents);
  dstart = list->count;
  for (i = 0; i < n && list->count < SUGG_MAX_ITEMS; i++)
    if (ents[i].is_dir && entry_matches (&ents[i], base, blen))
      add_item (list, savestring (ents[i].name),
		dir_icon (dirpath, &ents[i], home), 0);

  /* Frequently and recently visited directories first (".." stays
     pinned above this region). */
  if (list->count - dstart > 1)
    qsort (list->items + dstart, (size_t)(list->count - dstart),
	   sizeof (sugg_item_t), dir_item_cmp);
}

/* Fill LIST with the entries of DIRPATH matching BASE (BLEN bytes) for a
   file argument: directories first (they can be drilled into), then
   files classified by type. */
static void
file_items (sugg_list_t *list, const char *dirpath, const char *base,
	    int blen)
{
  sugg_dent_t *ents;
  char *home;
  int n, i, pass, ndirs;

  home = sh_get_env_value ("HOME");
  n = sugg_dircache_get (dirpath, &ents);

  /* Pass 0 collects directories, pass 1 files, so directories always
     lead; the rank comparator then orders within the directory group
     (files keep the cache's visible-then-hidden alpha order). */
  ndirs = 0;
  for (pass = 0; pass < 2; pass++)
    {
      for (i = 0; i < n && list->count < SUGG_MAX_ITEMS; i++)
	{
	  if ((pass == 0) != (ents[i].is_dir != 0) ||
	      entry_matches (&ents[i], base, blen) == 0)
	    continue;
	  add_item (list, savestring (ents[i].name),
		    ents[i].is_dir ? dir_icon (dirpath, &ents[i], home)
				   : sugg_file_icon (ents[i].name), 0);
	}
      if (pass == 0)
	ndirs = list->count;
    }

  if (ndirs > 1)
    qsort (list->items, (size_t)ndirs, sizeof (sugg_item_t), dir_item_cmp);
}

/* ---------------------------------------------------------------- */
/*			   Arguments				    */
/* ---------------------------------------------------------------- */

/* Where the argument word the cursor at POINT is in starts, reading the
   words after the command word (which ends at WE) as the shell reads
   them: a quoted or escaped blank is part of a word.  Walking back from
   the cursor to the last blank, as this used to, put the start of
   "my\ fi" at "fi", so the popup offered the current directory's f*
   files for it, and accepting one wrote "my\ foo.txt".

   The word at the cursor may be empty (the cursor follows a blank).
   *NPOS is the number of words before it that are not options. */
static int
arg_start (const char *line, int we, int point, int *npos)
{
  char probe[2];
  int p, next;

  *npos = 0;
  p = we;
  for (;;)
    {
      while (p < point && whitespace (line[p]))
	p++;
      if (p >= point)
	return point;
      /* Only the word's end is wanted; a value too long for PROBE
	 still reports it. */
      (void) sugg_word_value (line, point, p, 1, probe, (int) sizeof (probe),
			      &next);
      if (next >= point)
	return p;
      if (next == p)
	{
	  p++;			/* a redirection operator: "cat >out" */
	  continue;
	}
      if (line[p] != '-')
	(*npos)++;
      p = next;
    }
}

/* Split the argument LINE[AS..POINT) for a directory or file provider:
   set the list's replaced region, the directory to list and KEEP, and
   copy the part of the name typed so far into BASE (BASESZ bytes).
   Returns its length, or -1 when the argument is not one to offer
   names for.

   A plain argument is replaced from its last '/', so accepting under
   "cat docs/re" keeps "docs/" as typed.  One with quotes or backslashes
   in it is read as the shell reads it and replaced whole, its directory
   part (KEEP) quoted again with the name accepted after it: "my\ d"
   becomes 'my dir'/.  Only the shell knows what a word with $, ` or an
   unquoted pattern character names, and the tilde of a quoted word
   cannot be written back as one, so those are left to TAB. */
static int
split_arg (const char *line, int end, int as, int point, sugg_list_t *list,
	   char *base, int basesz)
{
  char val[SUGG_ARG_MAX], *dirstr;
  const char *slash;
  int n, i, quoted, dlen, next;

  quoted = 0;
  for (i = as; i < point; i++)
    if (line[i] == '"' || line[i] == '\'' || line[i] == '\\')
      quoted = 1;

  list->region_start = as;
  if (quoted)
    {
      /* Replaced whole, so the word must end at the cursor: what
	 followed it would be left dangling after the new text. */
      if (point < end && whitespace (line[point]) == 0)
	return -1;
      n = sugg_word_value (line, point, as, 1, val, (int) sizeof (val),
			   &next);
      if (n < 0 || val[0] == '~')
	return -1;
    }
  else
    {
      n = point - as;
      if (n >= (int) sizeof (val))
	return -1;
      memcpy (val, line + as, (size_t)n);
      val[n] = '\0';
      if (strpbrk (val, "`$*?["))
	return -1;
      for (i = point - 1; i >= as; i--)
	if (line[i] == '/')
	  {
	    list->region_start = i + 1;
	    break;
	  }
    }

  slash = strrchr (val, '/');
  dlen = slash ? (int)(slash - val) + 1 : 0;	/* keep the slash */
  if (n - dlen >= basesz)
    return -1;
  memcpy (base, val + dlen, (size_t)(n - dlen + 1));

  dirstr = (char *)xmalloc ((size_t)dlen + 1);
  memcpy (dirstr, val, (size_t)dlen);
  dirstr[dlen] = '\0';
  /* "~..." through tilde_expand, "" means the current directory. */
  if (dirstr[0] == '~')
    list->dirpath = tilde_expand (dirstr);
  else
    list->dirpath = savestring (dlen ? dirstr : ".");
  list->keep = quoted ? dirstr : savestring ("");
  if (quoted == 0)
    xfree (dirstr);

  list->anchor_cols = sugg_prefix_cols (line + list->region_start,
					point - list->region_start);
  return n - dlen;
}

/* Cheat-sheet hints for the argument LINE[AS..POINT) of CMD: its common
   flags and subcommands from the descriptions tables, or, for a command
   with none, the universal option set once a '-' is typed.  Quoted or
   path-like words are left to normal TAB completion. */
static void
flag_items (sugg_list_t *list, const char *cmd, const char *line, int as,
	    int point)
{
  const char * const *list_of;
  const char *d;
  int blen, i, k, universal;

  blen = point - as;
  for (i = as; i < point; i++)
    if (line[i] == '"' || line[i] == '\'' || line[i] == '`' ||
	line[i] == '\\' || line[i] == '/')
      return;

  /* The descriptions module is authoritative for both the flag list and
     its wording: a flag can only appear here if it also has a real,
     human-readable description, so this popup mode can never fall back
     to a placeholder like "hint". */
  list_of = sugg_desc_flag_list (cmd);
  universal = 0;
  if (list_of == 0)
    {
      if (blen > 0 && line[as] == '-')
	{
	  list_of = sugg_universal_flags ();
	  universal = 1;
	}
      else
	return;
    }

  list->region_start = as;
  list->anchor_cols = sugg_prefix_cols (line + as, blen);
  for (k = 0; list_of[k] && list->count < SUGG_MAX_ITEMS; k++)
    {
      if (blen > 0 && strncmp (list_of[k], line + as, (size_t)blen) != 0)
	continue;
      if ((int)strlen (list_of[k]) == blen)
	continue;			/* already fully typed */
      d = universal ? sugg_universal_flag_description (list_of[k])
		    : sugg_flag_description (cmd, list_of[k]);
      if (d == 0)
	continue;			/* no real description: not offered */
      add_item (list, savestring (list_of[k]), SUGG_ICON_TIP, d);
    }
  if (list->count)
    list->mode = SUGG_MODE_ARG;
}

/* ---------------------------------------------------------------- */
/*			  Dispatch				    */
/* ---------------------------------------------------------------- */

void
sugg_compute (const char *line, int end, int point, sugg_list_t *list)
{
  char cmd[64], base[SUGG_ARG_MAX];
  int ws, we, as, npos, blen, type;

  if (line == 0 || end <= 0 || point <= 0 || point > end)
    return;

  /* Which command is the cursor in?  Not simply the line's first word:
     in "cat notes.txt | grep -" it is grep, in "sudo vim no" it is vim,
     and inside a quoted string or a comment there is none at all.
     WS..WE is that command's word from here on. */
  if (sugg_parse_context (line, end, point, &ws, &we) != SUGG_CTX_CMD)
    return;

  /* The cursor is inside the command word: commands. */
  if (point > ws && point <= we)
    {
      list->region_start = ws;
      list->anchor_cols = sugg_prefix_cols (line + ws, point - ws);
      command_items (list, line + ws, point - ws);
      if (list->count)
	list->mode = SUGG_MODE_CMD;
      return;
    }

  /* The cursor is among the command's arguments: what the command
     takes decides the provider. */
  if (point <= we || we <= ws || we - ws >= (int) sizeof (cmd))
    return;
  memcpy (cmd, line + ws, (size_t)(we - ws));
  cmd[we - ws] = '\0';
  as = arg_start (line, we, point, &npos);
  type = sugg_arg_type (cmd);

  if (type == SUGG_ARG_DIR)
    {
      /* One directory, so nothing once a second argument has started,
	 nor with the cursor in the blanks before one; options before it
	 ("cd -P ") are no argument. */
      if (npos > 0 || (as == point && point < end && whitespace (line[point])))
	return;
      blen = split_arg (line, end, as, point, list, base, (int) sizeof (base));
      if (blen < 0)
	return;
      sugg_list_dirs (list, list->dirpath, base, blen);
      if (list->count)
	list->mode = SUGG_MODE_CD;
      return;
    }

  /* A file argument; an option word goes on to the cheat sheet. */
  if (type == SUGG_ARG_FILE && (point == as || line[as] != '-'))
    {
      blen = split_arg (line, end, as, point, list, base, (int) sizeof (base));
      if (blen < 0)
	return;
      file_items (list, list->dirpath, base, blen);
      if (list->count)
	list->mode = SUGG_MODE_FILE;
      return;
    }

  flag_items (list, cmd, line, as, point);
}
