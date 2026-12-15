/* suggestion.c -- Bash IntelliSense: suggestion engine and readline glue. */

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

   Overview
   --------
   The engine hooks rl_redisplay_function.  After readline repaints the
   edit line, the hook inspects rl_line_buffer/rl_point, computes the
   candidate list (commands for the command word of the simple command
   under the cursor, as ctxparse.c finds it; directories after "cd "),
   and paints the popup.  All lookups run against in-memory
   caches (trie over $PATH, mtime-validated directory cache, LRU result
   cache); a keystroke never triggers a $PATH scan.

   Key handling is done with ordinary readline bindings installed by
   sugg_initialize(); every binding falls through to the stock readline
   command when no popup is visible, so non-interactive shells, scripts
   and users who disable the feature see byte-for-byte identical
   behavior. */

#define READLINE_LIBRARY

#if defined (HAVE_CONFIG_H)
#  include <config.h>
#endif

#include <sys/types.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>

#if defined (HAVE_UNISTD_H)
#  include <unistd.h>
#endif
#if defined (HAVE_STDLIB_H)
#  include <stdlib.h>
#else
#  include "ansi_stdlib.h"
#endif

#include "posixselect.h"
#include "rldefs.h"
#include "readline.h"
#include "rlshell.h"
#include "rlprivate.h"
#include "history.h"
#include "tilde.h"
#include "xmalloc.h"

#include "suggestion.h"
#include "histmatch.h"
#include "fuzzy.h"
#include "fileicons.h"
#include "descriptions.h"
#include "matcher.h"
#include "cache.h"
#include "ranking.h"
#include "popup.h"
#include "ctxparse.h"

/* Raw candidates gathered before ranking truncates the list. */
#define SUGG_RAW_MAX	512

/* Modes the engine can be in for the current line. */
#define SUGG_MODE_NONE	0
#define SUGG_MODE_CMD	1	/* completing the command word */
#define SUGG_MODE_CD	2	/* completing a directory after "cd" */
#define SUGG_MODE_ARG	3	/* cheat-sheet hints for an argument */
#define SUGG_MODE_FILE	4	/* completing a file argument */

/* What a command expects as its argument, from cmd_arg_types[]. */
#define SUGG_ARG_NONE	0	/* nothing special: cheat-sheet flags */
#define SUGG_ARG_DIR	1	/* directories only */
#define SUGG_ARG_FILE	2	/* directories first, then files */

static int sugg_session_enabled = 0;	/* set by sugg_initialize */

static sugg_item_t items[SUGG_MAX_ITEMS];
static int item_count = 0;
static int item_sel = -1;		/* -1: nothing highlighted yet */
static int sel_explicit = 0;		/* user moved the highlight */

static int cur_mode = SUGG_MODE_NONE;
static int region_start = 0;		/* byte offset of the word start */
static int anchor_cols = 0;		/* display width of the typed word */

static char *cur_sig = 0;		/* "point:line" of last computation */
static char *suppress_sig = 0;		/* don't pop up for this state */
static int pending_suppress = 0;	/* set right after an accept/close */

static rl_voidfunc_t *orig_redisplay = 0;
static int in_hook = 0;
static int hist_browsing = 0;		/* the line was recalled from history */
static int hist_pos_seen = 0;		/* where_history () at the last look */

/* Per-line state.  The application's context hook is asked once per
   line, at the first redisplay after readline has started reading it;
   LINE_PENDING_BEGIN is raised whenever readline stops reading (the
   terminal-teardown wrapper below), which happens on every exit path:
   accept-line, EOF, Ctrl-C and the rest. */
static sugg_context_func_t *context_hook = 0;
static int line_ctx = SUGG_CTX_ACTIVE;
static int line_pending_begin = 1;
static rl_voidfunc_t *orig_deprep = 0;

/* The last command line the user accepted, held until the next line
   starts and the shell has had its chance to put it in the history
   list.  ACCEPTED_END is history_base + history_length at the moment it
   was accepted. */
static char *accepted_line = 0;
static int accepted_end = 0;

/* A cd popup is a logical browser over the completion region.  PATH is
   used for cache lookups; REL is the raw path below the region start. */
#define SUGG_DIR_BROWSER_MAX	64
typedef struct dir_browser_frame
{
  char *path;
  char *rel;
  char *selected;
}
dir_browser_frame_t;

static dir_browser_frame_t dir_browser[SUGG_DIR_BROWSER_MAX];
static int dir_browser_depth = 0;
static int dir_browser_active = 0;
static int dir_browser_redraw_pending = 0;

/* ---------------------------------------------------------------- */
/*			     Helpers				    */
/* ---------------------------------------------------------------- */

/* Defined with the rest of the inline-preview code further down. */
static void preview_forget (void);
static int own_command_p (rl_command_func_t *);
static void preview_put (const char *);
static void free_items (void);
static void compute_cd_listing (const char *, const char *, int);
static int sugg_arg_type (const char *);

static void
dir_browser_frame_free (dir_browser_frame_t *f)
{
  xfree (f->path);
  xfree (f->rel);
  xfree (f->selected);
  f->path = 0;
  f->rel = 0;
  f->selected = 0;
}

static void
dir_browser_reset (void)
{
  int i;

  for (i = 0; i < dir_browser_depth; i++)
    dir_browser_frame_free (&dir_browser[i]);
  dir_browser_depth = 0;
  dir_browser_active = 0;
  dir_browser_redraw_pending = 0;
}

static dir_browser_frame_t *
dir_browser_current (void)
{
  if (dir_browser_active == 0 || dir_browser_depth <= 0)
    return 0;
  return &dir_browser[dir_browser_depth - 1];
}

static void
dir_browser_start (const char *path)
{
  dir_browser_reset ();
  if (path == 0 || *path == '\0')
    path = ".";
  dir_browser[0].path = savestring (path);
  dir_browser[0].rel = savestring ("");
  dir_browser[0].selected = 0;
  dir_browser_depth = 1;
  dir_browser_active = 1;
}

static char *
dir_browser_child_path (const char *path, const char *name)
{
  size_t pl, nl, need;
  char *s;

  pl = strlen (path);
  nl = strlen (name);
  need = pl + (pl > 0 && path[pl - 1] == '/' ? 0 : 1) + nl + 1;
  s = (char *)xmalloc (need);
  memcpy (s, path, pl);
  if (pl > 0 && path[pl - 1] != '/')
    s[pl++] = '/';
  memcpy (s + pl, name, nl + 1);
  return s;
}

/* Characters that make a file name unsafe to insert bare: the
   application's own list (Bash sets the one its completion uses), else
   readline-style defaults. */
static int
file_quote_p (int c)
{
  const char *chars;

  chars = rl_filename_quote_characters;
  if (chars == 0)
    chars = " \t\n\\\"'@<>=;|&()#$`?*[!:{~";
  return strchr (chars, c) != 0;
}

/* Characters that make a command name unsafe to insert bare.  Narrower
   than the file-name set on purpose: "[", "[[", "{" and "!" are real
   command words, and a quoted reserved word is no longer reserved. */
static int
command_quote_p (int c)
{
  return strchr (" \t\n\\\"'<>;|&()$`*?", c) != 0;
}

/* S (LEN bytes) as one shell word: unchanged when nothing in it is
   special to QUOTE_P, otherwise single-quoted.  A name inserted
   verbatim used to be executed in pieces: a file called "x;id" ran
   id. */
static char *
quote_word (const char *s, size_t len, int (*quote_p) (int))
{
  char *raw, *quoted;
  size_t i;

  raw = (char *)xmalloc (len + 1);
  memcpy (raw, s, len);
  raw[len] = '\0';
  for (i = 0; i < len; i++)
    if ((*quote_p) ((unsigned char)raw[i]))
      break;
  /* A leading '#' starts a comment and a leading '~' a tilde expansion,
     but both are ordinary inside a word, where the lists above do not
     need to treat them as special. */
  if (i == len && len > 0 && (raw[0] == '#' || raw[0] == '~'))
    i = 0;
  if (i == len)
    return raw;
  quoted = sh_single_quote (raw);
  xfree (raw);
  return quoted;
}

/* Append the quoted form of one path component to OUT at USED. */
static size_t
dir_browser_append_component (char *out, size_t used, const char *s,
			      size_t len)
{
  char *q;
  size_t ql;

  if (len == 0)
    return used;
  q = quote_word (s, len, file_quote_p);
  ql = strlen (q);
  memcpy (out + used, q, ql);
  xfree (q);
  return used + ql;
}

/* Return the path inserted at REGION_START.  LEAF is the selected entry;
   a NULL leaf previews the directory currently being browsed. */
static char *
dir_browser_insert_text (const char *leaf)
{
  dir_browser_frame_t *f;
  const char *p, *q;
  size_t rl, ll, cap, used;
  char *out;

  f = dir_browser_current ();
  if (f == 0)
    return leaf ? savestring (leaf) : savestring ("");
  rl = strlen (f->rel);
  ll = leaf ? strlen (leaf) : 0;
  cap = (rl + ll + 1) * 8 + 16;
  out = (char *)xmalloc (cap);
  used = 0;
  p = f->rel;
  while (*p)
    {
      q = strchr (p, '/');
      if (q == 0)
	q = p + strlen (p);
      used = dir_browser_append_component (out, used, p,
					     (size_t)(q - p));
      if (*q == '/')
	out[used++] = '/';
      p = *q ? q + 1 : q;
    }
  if (leaf)
    {
      used = dir_browser_append_component (out, used, leaf, ll);
      out[used++] = '/';
    }
  out[used] = '\0';
  return out;
}

static void
dir_browser_restore_selection (const char *name)
{
  int i;

  item_sel = -1;
  if (name == 0)
    return;
  for (i = 0; i < item_count; i++)
    if (strcmp (items[i].text, name) == 0)
      {
	item_sel = i;
	sel_explicit = 1;
	return;
      }
}

static void
dir_browser_redraw (const char *restore_name)
{
  dir_browser_frame_t *f;

  f = dir_browser_current ();
  if (f == 0)
    return;
  free_items ();
  compute_cd_listing (f->path, "", 0);
  dir_browser_restore_selection (restore_name);
  dir_browser_redraw_pending = 1;
}

static int
dir_browser_live_p (void)
{
  return dir_browser_active && cur_mode == SUGG_MODE_CD &&
	 sugg_popup_visible ();
}

/* Enter a highlighted directory without changing the shell's cwd. */
static int
dir_browser_enter (void)
{
  dir_browser_frame_t *parent, *child;
  const sugg_item_t *it;
  sugg_dent_t *ents;
  char *path, *rel, *text;
  size_t rl, nl, need;
  int n;

  if (dir_browser_live_p () == 0 || item_sel < 0 ||
      item_sel >= item_count || dir_browser_depth >= SUGG_DIR_BROWSER_MAX)
    return 0;
  parent = dir_browser_current ();
  it = &items[item_sel];
  path = dir_browser_child_path (parent->path, it->text);
  n = sugg_dircache_get (path, &ents);
  if (n < 0)
    {
      xfree (path);
      return 0;
    }

  xfree (parent->selected);
  parent->selected = savestring (it->text);
  rl = strlen (parent->rel);
  nl = strlen (it->text);
  need = rl + nl + 2;
  rel = (char *)xmalloc (need);
  memcpy (rel, parent->rel, rl);
  memcpy (rel + rl, it->text, nl);
  rel[rl + nl] = '/';
  rel[rl + nl + 1] = '\0';

  child = &dir_browser[dir_browser_depth++];
  child->path = path;
  child->rel = rel;
  child->selected = 0;
  item_sel = -1;
  sel_explicit = 0;
  dir_browser_redraw (0);
  text = dir_browser_insert_text (0);
  preview_put (text);
  xfree (text);
  return 1;
}

static int
dir_browser_back (void)
{
  dir_browser_frame_t *child, *parent;
  char *text;

  if (dir_browser_live_p () == 0 || dir_browser_depth <= 1)
    return 0;
  child = dir_browser_current ();
  dir_browser_frame_free (child);
  dir_browser_depth--;
  parent = dir_browser_current ();
  dir_browser_redraw (parent->selected);
  text = dir_browser_insert_text (0);
  preview_put (text);
  xfree (text);
  return 1;
}

/* Free the current candidate list. */
static void
free_items (void)
{
  int i;

  for (i = 0; i < item_count; i++)
    xfree (items[i].text);
  item_count = 0;
}

/* Build the "point:line" signature of the current edit state. */
static char *
make_sig (void)
{
  char *s;
  size_t l;

  l = (size_t)rl_end + 32;
  s = (char *)xmalloc (l);
  sprintf (s, "%d:", rl_point);
  strncat (s, rl_line_buffer ? rl_line_buffer : "", (size_t)rl_end);
  return s;
}

/* Display width of the BYTES first bytes of S; used to left-align the
   popup with the word being completed.  ASCII fast path is exact; for
   multibyte text the byte count is a safe upper bound. */
static int
prefix_cols (const char *s, int bytes)
{
  int i, cols;

  cols = 0;
  for (i = 0; i < bytes; i++)
    if (((unsigned char)s[i] & 0xc0) != 0x80)	/* skip UTF-8 tails */
      cols++;
  return cols;
}

/* ---------------------------------------------------------------- */
/*		     Candidate computation			    */
/* ---------------------------------------------------------------- */

/* Fill ITEMS with command-word suggestions for PREFIX (PLEN bytes).
   Uses the LRU result cache keyed on the prefix and the matcher
   generation, so repeated prefixes cost one hash probe. */
static void
compute_command_items (const char *prefix, int plen)
{
  char key[300];
  char *raw[SUGG_RAW_MAX];
  char *hist[SUGG_HIST_SHOW];
  char **cached;
  char pbuf[280];
  int n, i, j, h;
  unsigned int gen;

  if (plen <= 0 || plen >= (int)sizeof (pbuf))
    return;
  memcpy (pbuf, prefix, (size_t)plen);
  pbuf[plen] = '\0';

  /* Command words containing a slash are paths; leave those to normal
     TAB completion. */
  if (strchr (pbuf, '/') || pbuf[0] == '$' || pbuf[0] == '"' ||
      pbuf[0] == '\'' || pbuf[0] == '-')
    return;

  /* History lines first, most recent first.  These are recomputed on
     every keystroke (the history changes after each command, so they
     must not go through the LRU cache); the scan is bounded and runs
     in-memory only.  Lines whose command word is not a known command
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
	{
	  items[item_count].text = hist[i];
	  items[item_count].icon = SUGG_ICON_HIST;
	  items[item_count].desc = 0;
	  item_count++;
	}
      else
	xfree (hist[i]);
      hist[i] = 0;
    }
  /* Compact the kept lines back into HIST for the dedupe checks below. */
  h = 0;
  for (i = 0; i < item_count; i++)
    if (items[i].icon == SUGG_ICON_HIST)
      hist[h++] = items[i].text;

  gen = sugg_matcher_generation ();
  sprintf (key, "C\037%s", pbuf);
  cached = sugg_lru_get (key, gen, &n);
  if (cached == 0)
    {
      n = sugg_matcher_lookup (pbuf, raw, SUGG_RAW_MAX);
      /* Ranking may reorder in place; then keep the best. */
      sugg_rank_sort (raw, n, pbuf);
      if (n > SUGG_MAX_ITEMS - item_count)
	{
	  for (i = SUGG_MAX_ITEMS - item_count; i < n; i++)
	    xfree (raw[i]);
	  n = SUGG_MAX_ITEMS - item_count;
	}
      /* The generation may have changed if the lookup rebuilt the
	 trie; store under the current one. */
      sugg_lru_put (key, sugg_matcher_generation (), raw, n);
      for (i = 0; i < n; i++)
	{
	  /* A command identical to a history line above adds nothing. */
	  for (j = 0; j < h; j++)
	    if (strcmp (raw[i], hist[j]) == 0)
	      break;
	  if (j < h || sugg_cmd_is_noise (raw[i]))
	    {
	      xfree (raw[i]);
	      continue;
	    }
	  items[item_count].text = raw[i];
	  items[item_count].icon = SUGG_ICON_CMD;
	  items[item_count].desc = 0;
	  item_count++;
	}
    }
  else
    {
      if (n > SUGG_MAX_ITEMS - item_count)
	n = SUGG_MAX_ITEMS - item_count;
      for (i = 0; i < n; i++)
	{
	  for (j = 0; j < h; j++)
	    if (strcmp (cached[i], hist[j]) == 0)
	      break;
	  if (j < h || sugg_cmd_is_noise (cached[i]))
	    {
	      xfree (cached[i]);
	      continue;
	    }
	  items[item_count].text = cached[i];
	  items[item_count].icon = SUGG_ICON_CMD;
	  items[item_count].desc = 0;
	  item_count++;
	}
      for (i = n; cached[i]; i++)
	xfree (cached[i]);
      xfree (cached);
    }

  /* Typo tolerance, strictly as a fallback: only when exact prefix
     matching came back nearly empty, so a fuzzy guess can never push a
     real prefix match off the popup and ordinary typing pays nothing
     for the feature.  "cet" reaches cat, "mkdr" reaches mkdir. */
  {
    int ncmd = 0;

    for (i = 0; i < item_count; i++)
      if (items[i].icon == SUGG_ICON_CMD)
	ncmd++;

    /* Nothing to recover from when the word is already a real command:
       typing "grep" in full should not also offer gzip and grog. */
    if (ncmd < SUGG_FUZZY_MIN_EXACT && item_count < SUGG_MAX_ITEMS &&
	sugg_matcher_known (pbuf) == 0)
      {
	char *fz[SUGG_FUZZY_MIN_EXACT + 3];
	int room, nf;

	room = SUGG_MAX_ITEMS - item_count;
	if (room > (int)(sizeof (fz) / sizeof (fz[0])))
	  room = (int)(sizeof (fz) / sizeof (fz[0]));
	nf = sugg_fuzzy_lookup (pbuf, plen, fz, room);
	for (i = 0; i < nf; i++)
	  {
	    /* Never duplicate something already offered. */
	    for (j = 0; j < item_count; j++)
	      if (strcmp (items[j].text, fz[i]) == 0)
		break;
	    if (j < item_count)
	      {
		xfree (fz[i]);
		continue;
	      }
	    items[item_count].text = fz[i];
	    items[item_count].icon = SUGG_ICON_CMD;
	    items[item_count].desc = 0;
	    item_count++;
	  }
      }
  }

  /* Every description is resolved here, once per candidate list.  The
     popup measures its description column over the whole list, and
     resolving only the visible window at draw time made the frame grow
     wider as the user scrolled onto longer descriptions. */
  for (i = 0; i < item_count; i++)
    if (items[i].icon == SUGG_ICON_CMD && items[i].desc == 0)
      items[i].desc = sugg_cmd_description (items[i].text);
}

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

/* What a command expects in its argument position.  This table is the
   single place the popup learns that "cd" takes a directory and "vim"
   takes a file; it drives two things at once:

     - context detection, so typing "cd " opens a directory listing
       rather than the cheat sheet, and

     - completion chaining, so accepting a command from the popup
       inserts the command plus one separating space and immediately
       re-enters detection in the new context
       (COMMAND -> insert + separator -> DETECT -> DIRECTORY -> popup).

   Adding a command here is all that is needed to teach the popup about
   it; SUGG_ARG_* can grow (options, hosts, signals, ...) without any
   caller changing, since everything downstream switches on the type
   rather than on the command name. */
typedef struct cmd_arg_ent
{
  const char *cmd;
  int type;
}
cmd_arg_ent_t;

static const cmd_arg_ent_t cmd_arg_types[] =
{
  { "cd", SUGG_ARG_DIR },
  { "pushd", SUGG_ARG_DIR },
  { "rmdir", SUGG_ARG_DIR },

  { "vim", SUGG_ARG_FILE }, { "vi", SUGG_ARG_FILE },
  { "nvim", SUGG_ARG_FILE }, { "nano", SUGG_ARG_FILE },
  { "emacs", SUGG_ARG_FILE }, { "gedit", SUGG_ARG_FILE },
  { "code", SUGG_ARG_FILE }, { "cat", SUGG_ARG_FILE },
  { "less", SUGG_ARG_FILE }, { "more", SUGG_ARG_FILE },
  { "head", SUGG_ARG_FILE }, { "tail", SUGG_ARG_FILE },
  { "cp", SUGG_ARG_FILE }, { "mv", SUGG_ARG_FILE },
  { "rm", SUGG_ARG_FILE }, { "stat", SUGG_ARG_FILE },
  { "file", SUGG_ARG_FILE }, { "wc", SUGG_ARG_FILE },
  { "diff", SUGG_ARG_FILE }, { "touch", SUGG_ARG_FILE },
  { "chmod", SUGG_ARG_FILE }, { "chown", SUGG_ARG_FILE },
  { "source", SUGG_ARG_FILE }, { "sh", SUGG_ARG_FILE },
  { "bash", SUGG_ARG_FILE }, { "python", SUGG_ARG_FILE },
  { "python3", SUGG_ARG_FILE }, { "node", SUGG_ARG_FILE },
  { "xdg-open", SUGG_ARG_FILE }, { "open", SUGG_ARG_FILE },
  { "unzip", SUGG_ARG_FILE }, { "tar", SUGG_ARG_FILE },
  { 0, 0 }
};

/* The argument type CMD declares, or SUGG_ARG_NONE when it declares
   nothing (the overwhelmingly common case, so this stays a short
   linear scan over a small table). */
static int
sugg_arg_type (const char *cmd)
{
  int i;

  if (cmd == 0 || *cmd == '\0')
    return SUGG_ARG_NONE;
  for (i = 0; cmd_arg_types[i].cmd; i++)
    if (strcmp (cmd, cmd_arg_types[i].cmd) == 0)
      return cmd_arg_types[i].type;
  return SUGG_ARG_NONE;
}

/* Directory-like icon classes get a trailing '/' when accepted. */
static int
dir_icon_p (int icon)
{
  return icon == SUGG_ICON_DIR || icon == SUGG_ICON_PARENT ||
	 icon == SUGG_ICON_HOME || icon == SUGG_ICON_LINK ||
	 icon == SUGG_ICON_GIT || icon == SUGG_ICON_MOUNT ||
	 icon == SUGG_ICON_USB;
}

/* Copy LINE[WS..WE), the command word, into BUF.  Returns 0 on
   success, -1 when there is no word or it does not fit. */
static int
command_word (const char *line, int ws, int we, char *buf, size_t bufsz)
{
  size_t cl;

  if (we <= ws)
    return -1;
  cl = (size_t)(we - ws);
  if (cl >= bufsz)
    return -1;
  memcpy (buf, line + ws, cl);
  buf[cl] = '\0';
  return 0;
}

/* Comparator for cd directory entries: visible before hidden, then
   higher use frequency, then more recent use, then byte order.  This
   floats the directories the user actually cds into to the top. */
static int
cd_item_cmp (const void *va, const void *vb)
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

/* Fill ITEMS with directory suggestions for the "cd" argument.
   ARG/ALEN is the argument text up to the cursor. */
static void
compute_cd_items (const char *arg, int alen)
{
  char abuf[2048];
  char *slash, *dirstr, *dirpath, *home;
  const char *base;
  sugg_dent_t *ents;
  int n, i, blen;

  if (alen < 0 || alen >= (int)sizeof (abuf))
    return;
  memcpy (abuf, arg, (size_t)alen);
  abuf[alen] = '\0';

  /* Arguments with quoting or expansion are left to TAB completion. */
  if (strpbrk (abuf, "\"'`$\\*?["))
    return;

  slash = strrchr (abuf, '/');
  if (slash)
    {
      dirstr = (char *)xmalloc ((size_t)(slash - abuf) + 2);
      memcpy (dirstr, abuf, (size_t)(slash - abuf) + 1);
      dirstr[slash - abuf + 1] = '\0';		/* keep the slash */
      base = slash + 1;
    }
  else
    {
      dirstr = savestring ("");
      base = abuf;
    }
  blen = (int)strlen (base);

  /* Expand the directory part: "~..." through tilde_expand, "" means
     the current directory. */
  if (dirstr[0] == '~')
    dirpath = tilde_expand (dirstr);
  else if (dirstr[0] == '\0')
    dirpath = savestring (".");
  else
    dirpath = savestring (dirstr);

  dir_browser_start (dirpath);
  home = sh_get_env_value ("HOME");

  /* ".." always comes first when it matches what has been typed. */
  if (strncmp ("..", base, (size_t)blen) == 0 && item_count < SUGG_MAX_ITEMS)
    {
      items[item_count].text = savestring ("..");
      items[item_count].icon = SUGG_ICON_PARENT;
      items[item_count].desc = 0;
      item_count++;
    }

  n = sugg_dircache_get (dirpath, &ents);
  {
    int dstart = item_count;		/* first plain directory entry */

    for (i = 0; i < n && item_count < SUGG_MAX_ITEMS; i++)
      {
	/* Directories only for cd; the cache now carries files too. */
	if (ents[i].is_dir == 0)
	  continue;
	/* Prefix filter; hidden directories are suggested only when the
	   user has started typing a dot (they still sort last thanks to
	   the comparator below). */
	if (blen == 0 && ents[i].is_hidden)
	  continue;
	if (strncmp (ents[i].name, base, (size_t)blen) != 0)
	  continue;
	if (blen == 0 || (blen == 1 && base[0] == '.'))
	  {
	    if (strcmp (ents[i].name, "..") == 0)
	      continue;			/* already synthesized above */
	  }
	items[item_count].text = savestring (ents[i].name);
	items[item_count].icon = dir_icon (dirpath, &ents[i], home);
	items[item_count].desc = 0;
	item_count++;
      }

    /* Frequently and recently visited directories first (".." stays
       pinned above this region). */
    if (item_count - dstart > 1)
      qsort (items + dstart, (size_t)(item_count - dstart),
	     sizeof (sugg_item_t), cd_item_cmp);
  }

  xfree (dirpath);
  xfree (dirstr);
}

/* Fill ITEMS for a browser frame.  The ordinary provider above retains
   its original argument parsing; this path reuses the same cache and
   ordering rules for an already-resolved directory. */
static void
compute_cd_listing (const char *dirpath, const char *base, int blen)
{
  char *home;
  sugg_dent_t *ents;
  int n, i;

  home = sh_get_env_value ("HOME");
  if (strncmp ("..", base, (size_t)blen) == 0 && item_count < SUGG_MAX_ITEMS)
    {
      items[item_count].text = savestring ("..");
      items[item_count].icon = SUGG_ICON_PARENT;
      items[item_count].desc = 0;
      item_count++;
    }

  n = sugg_dircache_get (dirpath, &ents);
  {
    int dstart = item_count;

    for (i = 0; i < n && item_count < SUGG_MAX_ITEMS; i++)
      {
	if (ents[i].is_dir == 0)
	  continue;
	if (blen == 0 && ents[i].is_hidden)
	  continue;
	if (strncmp (ents[i].name, base, (size_t)blen) != 0)
	  continue;
	if (blen == 0 || (blen == 1 && base[0] == '.'))
	  {
	    if (strcmp (ents[i].name, "..") == 0)
	      continue;
	  }
	items[item_count].text = savestring (ents[i].name);
	items[item_count].icon = dir_icon (dirpath, &ents[i], home);
	items[item_count].desc = 0;
	item_count++;
      }
    if (item_count - dstart > 1)
      qsort (items + dstart, (size_t)(item_count - dstart),
	     sizeof (sugg_item_t), cd_item_cmp);
  }
}

/* Fill ITEMS with directory contents for a file argument: matching
   directories first (they can be drilled into), then files classified
   by type.  Path handling mirrors compute_cd_items. */
static void
compute_file_items (const char *arg, int alen)
{
  char abuf[2048];
  char *slash, *dirstr, *dirpath, *home;
  const char *base;
  sugg_dent_t *ents;
  int n, i, blen, dstart, pass;

  if (alen < 0 || alen >= (int)sizeof (abuf))
    return;
  memcpy (abuf, arg, (size_t)alen);
  abuf[alen] = '\0';

  if (strpbrk (abuf, "\"'`$\\*?["))
    return;

  slash = strrchr (abuf, '/');
  if (slash)
    {
      dirstr = (char *)xmalloc ((size_t)(slash - abuf) + 2);
      memcpy (dirstr, abuf, (size_t)(slash - abuf) + 1);
      dirstr[slash - abuf + 1] = '\0';
      base = slash + 1;
    }
  else
    {
      dirstr = savestring ("");
      base = abuf;
    }
  blen = (int)strlen (base);

  if (dirstr[0] == '~')
    dirpath = tilde_expand (dirstr);
  else if (dirstr[0] == '\0')
    dirpath = savestring (".");
  else
    dirpath = savestring (dirstr);

  home = sh_get_env_value ("HOME");
  n = sugg_dircache_get (dirpath, &ents);

  /* Pass 0 collects directories, pass 1 files, so directories always
     lead; the rank comparator then orders within the directory group
     (files keep the cache's visible-then-hidden alpha order). */
  dstart = item_count;
  for (pass = 0; pass < 2; pass++)
    for (i = 0; i < n && item_count < SUGG_MAX_ITEMS; i++)
      {
	if ((pass == 0) != (ents[i].is_dir != 0))
	  continue;
	if (blen == 0 && ents[i].is_hidden)
	  continue;
	if (strncmp (ents[i].name, base, (size_t)blen) != 0)
	  continue;
	if (strcmp (ents[i].name, "..") == 0 ||
	    strcmp (ents[i].name, ".") == 0)
	  continue;
	items[item_count].text = savestring (ents[i].name);
	items[item_count].icon = ents[i].is_dir
	  ? dir_icon (dirpath, &ents[i], home)
	  : sugg_file_icon (ents[i].name);
	items[item_count].desc = 0;
	item_count++;
	if (pass == 0)
	  dstart = item_count;	/* directories end here */
      }

  /* Frequently used directories float within the directory group,
     which starts at index 0 in this mode and ends at DSTART. */
  if (dstart > 1)
    qsort (items, (size_t)dstart, sizeof (sugg_item_t), cd_item_cmp);

  xfree (dirpath);
  xfree (dirstr);
}

/* Analyze the current line and rebuild the candidate list.  Sets
   cur_mode, region_start and anchor_cols as side effects. */
static void
compute_items (void)
{
  char *line;
  char cmdbuf[64];
  int end, point, ws, we, as;

  /* A genuine edit: whatever the user typed is now the line itself,
     so the saved pre-preview text is stale. */
  dir_browser_reset ();
  preview_forget ();

  free_items ();
  cur_mode = SUGG_MODE_NONE;
  region_start = 0;
  anchor_cols = 0;

  line = rl_line_buffer;
  end = rl_end;
  point = rl_point;
  if (line == 0 || end == 0 || point == 0)
    return;

  /* Which command is the cursor in?  Not simply the line's first word:
     in "cat notes.txt | grep -" it is grep, in "sudo vim no" it is vim,
     and inside a quoted string or a comment there is none at all.
     WS..WE is that command's word from here on. */
  if (sugg_parse_context (line, end, point, &ws, &we) != SUGG_CTX_CMD)
    return;

  /* Case 1: cursor inside the command word -> command suggestions. */
  if (point > ws && point <= we)
    {
      cur_mode = SUGG_MODE_CMD;
      region_start = ws;
      anchor_cols = prefix_cols (line + ws, point - ws);
      compute_command_items (line + ws, point - ws);
      if (item_count == 0)
	cur_mode = SUGG_MODE_NONE;
      return;
    }

  /* Case 2: the command declares that it takes a directory and the
     cursor is in the argument -> DIRECTORY context. */
  if (point > we && we > ws && command_word (line, ws, we, cmdbuf,
					     sizeof (cmdbuf)) == 0 &&
      sugg_arg_type (cmdbuf) == SUGG_ARG_DIR)
    {
      as = we;
      while (as < end && whitespace (line[as]))
	as++;
      if (point < as)
	return;
      /* No suggestions once a second argument is started. */
      {
	int i;

	for (i = as; i < point; i++)
	  if (whitespace (line[i]))
	    return;
      }
      cur_mode = SUGG_MODE_CD;
      {
	const char *sl;
	int blen;

	/* The replaceable region is the basename part of the arg. */
	sl = 0;
	{
	  int i;

	  for (i = point - 1; i >= as; i--)
	    if (line[i] == '/')
	      {
		sl = line + i;
		break;
	      }
	}
	region_start = sl ? (int)(sl - line) + 1 : as;
	blen = point - region_start;
	anchor_cols = prefix_cols (line + region_start, blen);
      }
      compute_cd_items (line + as, point - as);
      if (item_count == 0)
	{
	  cur_mode = SUGG_MODE_NONE;
	  dir_browser_reset ();
	}
      return;
    }

  /* Case 3a: the command declares that it takes a file -> FILE
     context, directory contents with file-type icons.  Option words
     (leading '-') fall through to the cheat sheet below. */
  if (point > we && we > ws)
    {
      char cmd[64];
      int as;

      if (command_word (line, ws, we, cmd, sizeof (cmd)) == 0)
	{
	  as = point;
	  while (as > we && whitespace (line[as - 1]) == 0)
	    as--;
	  if (as >= we + 1 && (point == as || line[as] != '-') &&
	      sugg_arg_type (cmd) == SUGG_ARG_FILE)
	    {
	      int i;

	      cur_mode = SUGG_MODE_FILE;
	      /* The candidates are names inside the argument's directory
		 part, so only what follows its last '/' is replaced:
		 accepting under "cat docs/re" keeps "docs/".  Replacing
		 the whole argument dropped it. */
	      region_start = as;
	      for (i = point - 1; i >= as; i--)
		if (line[i] == '/')
		  {
		    region_start = i + 1;
		    break;
		  }
	      anchor_cols = prefix_cols (line + region_start,
					 point - region_start);
	      compute_file_items (line + as, point - as);
	      if (item_count == 0)
		cur_mode = SUGG_MODE_NONE;
	      return;
	    }
	}
    }

  /* Case 3: the command word is complete -> cheat-sheet argument
     hints.  For commands in the built-in table this offers their
     common flags and subcommands; for unknown commands, typing '-'
     offers the universal option set.  Quoted or path-like words are
     left to normal TAB completion. */
  if (point > we && we > ws)
    {
      const char * const *list;
      char cmd[64];
      size_t cl;
      int as, blen, i, k, universal;

      cl = (size_t)(we - ws);
      if (cl >= sizeof (cmd))
	return;
      memcpy (cmd, line + ws, cl);
      cmd[cl] = '\0';

      /* Start of the argument word under the cursor. */
      as = point;
      while (as > we && whitespace (line[as - 1]) == 0)
	as--;
      if (as < we + 1)
	return;
      blen = point - as;

      for (i = as; i < point; i++)
	if (line[i] == '"' || line[i] == '\'' || line[i] == '`' ||
	    line[i] == '\\' || line[i] == '/')
	  return;

      /* The descriptions module is authoritative for both the flag
	 list and its wording: a flag can only appear here if it also
	 has a real, human-readable description, so this popup mode
	 can never fall back to a placeholder like "hint". */
      list = sugg_desc_flag_list (cmd);
      universal = 0;
      if (list == 0)
	{
	  if (blen > 0 && line[as] == '-')
	    {
	      list = sugg_universal_flags ();
	      universal = 1;
	    }
	  else
	    return;
	}

      cur_mode = SUGG_MODE_ARG;
      region_start = as;
      anchor_cols = prefix_cols (line + as, blen);
      for (k = 0; list[k] && item_count < SUGG_MAX_ITEMS; k++)
	{
	  const char *d;

	  if (blen > 0 && strncmp (list[k], line + as, (size_t)blen) != 0)
	    continue;
	  if ((int)strlen (list[k]) == blen)
	    continue;			/* already fully typed */
	  d = universal ? sugg_universal_flag_description (list[k])
			: sugg_flag_description (cmd, list[k]);
	  if (d == 0)
	    continue;			/* no real description: do not offer it */
	  items[item_count].text = savestring (list[k]);
	  items[item_count].icon = SUGG_ICON_TIP;
	  items[item_count].desc = d;
	  item_count++;
	}
      if (item_count == 0)
	cur_mode = SUGG_MODE_NONE;
      return;
    }
}

/* ---------------------------------------------------------------- */
/*		       Redisplay hook				    */
/* ---------------------------------------------------------------- */

/* Non-zero when readline is in a state where a popup makes no sense.
   Vi command mode is one: ESC there means "leave insert mode", and a
   menu hanging under the line would swallow none of the keys that
   follow. */
static int
blocked_state_p (void)
{
  return (RL_ISSTATE (RL_STATE_DONE) ||
	  RL_ISSTATE (RL_STATE_ISEARCH) ||
	  RL_ISSTATE (RL_STATE_NSEARCH) ||
	  RL_ISSTATE (RL_STATE_NUMERICARG) ||
	  RL_ISSTATE (RL_STATE_MACRODEF) ||
	  RL_ISSTATE (RL_STATE_VIMOTION) ||
	  RL_ISSTATE (RL_STATE_COMPLETING) ||
	  RL_ISSTATE (RL_STATE_SIGHANDLER) ||
	  VI_COMMAND_MODE ());
}

/* ---------------------------------------------------------------- */
/*			   Line lifecycle			    */
/* ---------------------------------------------------------------- */

/* Record W, LEN bytes of a kept line that stood in command position.
   For a command that takes a directory ("cd DIR", "pushd DIR"), also
   the directory, by its basename, so the directory popup can float the
   directories used most.  The argument is read as the shell reads a
   word - quotes removed, ending at a blank or at the operator that ends
   the command - so "cd 'my dir'" records "my dir" and "cd src;make"
   records "src".  Options before it are passed over; an argument whose
   value only the shell knows ($HOME, a pattern) records nothing. */
static void
note_command_word (const char *w, int len, void *arg)
{
  const char *line;
  char word[256];
  int p, end, next, n;

  line = (const char *)arg;
  if (len <= 0 || len >= (int) sizeof (word))
    return;
  memcpy (word, w, (size_t) len);
  word[len] = '\0';
  sugg_rank_note_use (word);

  if (sugg_arg_type (word) != SUGG_ARG_DIR)
    return;
  end = (int) strlen (line);
  p = (int)(w - line) + len;
  for (;;)
    {
      while (p < end && whitespace (line[p]))
	p++;
      if (p >= end || line[p] == '#')	/* "cd # back home" */
	return;
      n = sugg_word_value (line, end, p, 0, word, (int) sizeof (word),
			   &next);
      if (n < 0)
	return;
      if (word[0] != '-' || n == 1)	/* "cd -" is the old directory */
	break;
      p = next;
      if (strcmp (word, "--") == 0)
	{
	  while (p < end && whitespace (line[p]))
	    p++;
	  n = sugg_word_value (line, end, p, 0, word, (int) sizeof (word),
			       &next);
	  if (n < 0)
	    return;
	  break;
	}
    }
  while (n > 0 && word[n - 1] == '/')
    word[--n] = '\0';
  for (p = n; p > 0 && word[p - 1] != '/'; p--)
    ;
  if (p == n || strcmp (word + p, "-") == 0 || strcmp (word + p, ".") == 0 ||
      strcmp (word + p, "..") == 0)
    return;
  sugg_rank_note_dir (word + p);
}

/* Record LINE, a command line the shell has put in its history list,
   in the session tables behind history suggestions and ranking: the
   line itself, and every word in it that stood in command position -
   "sudo apt update | grep -c x" is a use of sudo, apt and grep, where
   only the first word used to count.  Session-only and RAM-only.  A
   line too long for a popup row is not worth offering back, and is
   never stored cut short.

   This is the one place a use is counted.  Accepting a suggestion
   counted it as well, so a command picked from the popup and then run
   scored two uses, and one picked and then abandoned scored one; and
   the result cache, which holds command lists already ranked, is
   emptied here so a prefix typed earlier in the session does not keep
   its old order. */
static void
note_command_line (const char *line)
{
  size_t len;

  len = strlen (line);
  if (len < 1024)
    sugg_rank_note_line (line);
  if (len < (size_t) INT_MAX)
    (void) sugg_command_words (line, (int) len, note_command_word,
			       (void *) line);
  sugg_lru_flush ();
}

/* The command the last key wrapper ran on the user's behalf.  Readline
   records the function it dispatched in rl_last_func once it returns,
   and several commands compare against that to recognise a repeated
   key: a second TAB lists the matches, menu-complete moves on to the
   next one, history-search-backward continues from the last match.
   With the engine's wrapper recorded there instead, each of them starts
   over every time - TAB TAB never listed anything and three TABs bound
   to menu-complete inserted the first match three times.  So once the
   command has returned, the function that really ran takes the
   wrapper's place. */
static rl_command_func_t *delegated = 0;

/* Called after every command: by the redisplay hook, which readline
   runs once a command returns unless the line is done, and by the
   deprep hook, which runs when it is. */
static void
note_delegate (void)
{
  if (delegated && own_command_p (rl_last_func))
    rl_last_func = delegated;
  delegated = 0;
}

/* Settle the last accepted line against the shell's history list.  The
   engine learns from a line only if the shell kept it: a line left out
   by HISTCONTROL=ignorespace, HISTIGNORE or "set +o history" leaves no
   trace here either.  Recording every line at RETURN, as before, meant
   a command typed with a leading space to keep it out of the history -
   a password on a command line, say - came back as a suggestion.

   The list grew by one: that entry is the line as the shell stored it
   (after history expansion).  It did not grow but its last entry is the
   line: ignoredups or erasedups folded it into an existing entry.
   Anything else: the shell did not keep it. */
static void
history_settle (void)
{
  HIST_ENTRY *h;
  int end;

  end = history_base + history_length;
  h = (history_length > 0) ? history_get (end - 1) : (HIST_ENTRY *)0;
  if (h == 0 || h->line == 0)
    return;
  if (end == accepted_end + 1 ||
      (end == accepted_end && strcmp (h->line, accepted_line) == 0))
    note_command_line (h->line);
}

/* The application has started reading a new line: ask what it is,
   settle the line accepted before it, and drop everything that belonged
   to that earlier line.  The screen rows below the prompt now hold
   whatever the last command printed, so no popup is assumed there. */
static void
line_begin (void)
{
  int ctx;

  line_pending_begin = 0;
  ctx = context_hook ? (*context_hook) () : SUGG_CTX_ACTIVE;

  /* A line that turns out to be the first of a multi-line command (the
     next one is a continuation) is not complete in the history yet, and
     is not learned from. */
  if (accepted_line)
    {
      if ((ctx & SUGG_CTX_CONTINUED) == 0)
	history_settle ();
      xfree (accepted_line);
      accepted_line = 0;
    }

  line_ctx = ctx;

  /* Once per line, never per keystroke: a program the last command
     installed or removed is offered, or no longer offered, from here on.
     One stat per $PATH directory. */
  if (ctx & SUGG_CTX_ACTIVE)
    sugg_matcher_revalidate ();

  sugg_popup_forget ();
  free_items ();
  item_sel = -1;
  sel_explicit = 0;
  cur_mode = SUGG_MODE_NONE;
  region_start = anchor_cols = 0;
  xfree (cur_sig);
  cur_sig = 0;
  xfree (suppress_sig);
  suppress_sig = 0;
  pending_suppress = 0;
  hist_browsing = 0;
  /* Readline starts every line at the end of the history list.  Measured
     from there, not from where it stands now, so a line that a startup
     hook has already recalled - operate-and-get-next's - counts as one. */
  hist_pos_seen = history_length;
  dir_browser_reset ();
  preview_forget ();
}

/* Wrapper around readline's terminal teardown, which runs at the end of
   every readline call and when a signal interrupts one.  It is the one
   point every way out of a line passes: accept-line and its relatives,
   EOF, Ctrl-C, and Bash's edit-and-execute-command, so the popup is
   erased here rather than in the RETURN binding alone, which left it on
   the screen under the output of a line accepted any other way. */
static void
sugg_deprep_hook (void)
{
  int accepted, below;

  note_delegate ();
  if (sugg_session_enabled)
    {
      accepted = RL_ISSTATE (RL_STATE_DONE) &&
		 RL_ISSTATE (RL_STATE_SIGHANDLER) == 0 && rl_eof_found == 0;
      /* accept-line leaves the cursor on the row below the edit area,
	 unless it erased an empty line instead; every other exit leaves
	 it on the last edit row. */
      below = accepted && _rl_echoing_p &&
	      (rl_erase_empty_line == 0 || rl_point != 0 || rl_end != 0);
      sugg_popup_end_line (below);

      if (accepted && (line_ctx & SUGG_CTX_ACTIVE) &&
	  (line_ctx & SUGG_CTX_CONTINUED) == 0 &&
	  rl_line_buffer && rl_end > 0)
	{
	  xfree (accepted_line);
	  accepted_line = (char *)xmalloc ((size_t)rl_end + 1);
	  memcpy (accepted_line, rl_line_buffer, (size_t)rl_end);
	  accepted_line[rl_end] = '\0';
	  accepted_end = history_base + history_length;
	}
      xfree (cur_sig);
      cur_sig = 0;
      line_pending_begin = 1;
    }
  if (orig_deprep)
    (*orig_deprep) ();
}

/* Readline has just repainted the line.  When the line wrapped into rows
   the popup occupied, readline believed those rows were blank and left
   the popup's tail to the right of its text on the last row: erase it
   from the end of the text, then hand those rows to the edit area. */
static void
sync_popup (void)
{
  int save;

  if (sugg_popup_overlap ())
    {
      if (rl_point == rl_end)
	sugg_popup_erase_eol ();
      else
	{
	  /* Let readline itself put the cursor after the last character,
	     wherever tabs, control characters and wide characters have
	     put that, then put it back. */
	  save = rl_point;
	  rl_point = rl_end;
	  (*orig_redisplay) ();
	  sugg_popup_erase_eol ();
	  rl_point = save;
	  (*orig_redisplay) ();
	}
    }
  sugg_popup_trim ();
}

/* ---------------------------------------------------------------- */
/*		     Debounce (suggestions only)		    */
/* ---------------------------------------------------------------- */

/* Rebuilding the candidate list is the expensive part of a keystroke:
   trie lookup, ranking, description resolution, layout, redraw.  While
   someone is typing quickly, every one of those frames but the last is
   thrown away as soon as the next character arrives, so this defers the
   work until the input settles and then does it once, for the final
   state.

   Nothing the user types is delayed by this.  The debounce lives in the
   redisplay hook *after* readline has already repainted the edit line,
   and it only ever waits when there is no input to process - so the
   characters appear immediately and only the popup lags.  Cursor
   movement, backspace, RETURN and every other readline command run at
   full speed; the highlight-move path is the cheap branch below and is
   never debounced, so arrow keys stay instant.

   The mechanism is self-terminating: the last keystroke of a burst is
   by definition the one with nothing queued behind it, so it is always
   the one that gets computed. */

#define SUGG_DEBOUNCE_DEFAULT_MS	50
#define SUGG_DEBOUNCE_MAX_MS		1000

/* Settle interval in milliseconds; 0 disables debouncing entirely. */
static int
debounce_interval (void)
{
  char *v;
  long n;

  v = sh_get_env_value ("BASH_INTELLISENSE_DEBOUNCE_MS");
  if (v == 0 || *v == '\0')
    return SUGG_DEBOUNCE_DEFAULT_MS;
  n = strtol (v, (char **)0, 10);
  if (n < 0 || n > SUGG_DEBOUNCE_MAX_MS)
    return SUGG_DEBOUNCE_DEFAULT_MS;
  return (int)n;
}

/* Wait up to MS for a keystroke.  Non-zero when one arrived, which
   means the suggestion request in flight is already obsolete. */
static int
debounce_wait (int ms)
{
  fd_set rfd;
  struct timeval tv;
  int fd, r;

  fd = rl_instream ? fileno (rl_instream) : 0;
  if (fd < 0)
    return 0;

  FD_ZERO (&rfd);
  FD_SET (fd, &rfd);
  tv.tv_sec = ms / 1000;
  tv.tv_usec = (ms % 1000) * 1000;
  r = select (fd + 1, &rfd, (fd_set *)0, (fd_set *)0, &tv);
  /* A signal (SIGWINCH, SIGCHLD) cut the wait short: treat the line as
     settled rather than dropping the suggestion for this frame. */
  return (r > 0);
}

/* Non-zero when this frame's suggestion work should be skipped because
   more input is on the way. */
static int
debounce_defer_p (void)
{
  int ms;

  ms = debounce_interval ();
  if (ms <= 0)
    return 0;			/* debouncing turned off */

  /* Already-queued input - a fast typist, an autorepeat, or a paste -
     means this frame is stale before it is drawn.  Both queues matter:
     readline's own pushback and the terminal's.  The terminal is polled
     with a zero timeout: _rl_input_available waits up to
     _keyboard_input_timeout (100 ms), because it exists to tell a bare
     ESC from the start of an escape sequence, and calling it here made
     the effective settle interval three times the configured one.
     rl_pending_input is the third place a key can wait: rl_insert reads
     typed-ahead text in one go and hands the first key that is not
     plain text - the SPC of "cd ", say - back through it, so the frame
     for "cd" is already stale too. */
  if (rl_pending_input || _rl_pushed_input_available () ||
      _rl_input_queued (0))
    return 1;

  /* A keyboard macro feeds readline from memory, so nothing arrives on
     the terminal and the settle wait below would stall every key of the
     macro by the full interval.  Skip frames while keys remain; the
     macro's last key draws. */
  if (RL_ISSTATE (RL_STATE_MACROINPUT))
    return (_rl_peek_macro_key () != 0);

  /* Input has stopped for the moment; give it the settle interval to
     stay stopped before paying for a redraw. */
  return debounce_wait (ms);
}

/* The engine's redisplay hook: let readline paint the line, then
   update the popup. */
/* Last screen size we saw, for resize detection below. */
static int last_screen_rows = 0, last_screen_cols = 0;

/* Installing rl_redisplay_function makes readline treat this as an
   application with a custom display: on SIGWINCH, rl_resize_terminal
   takes the CUSTOM_REDISPLAY_FUNC branch and calls
   rl_forced_update_display directly, skipping
   _rl_redisplay_after_sigwinch - and with it the
   rl_clear_visible_line/_rl_move_vert(0) that normally wipes the old
   line first.  The prompt is then reprinted wherever the cursor
   happened to be, which is why resizing produced
   "bash-5.3$ bash-5.3$ bash-5.3$".  Do that clearing ourselves, once
   per actual size change, so the resize behaves as it does without the
   popup installed. */
static void
handle_resize (void)
{
  int rows, cols, had_popup;

  rl_get_screen_size (&rows, &cols);
  if (rows == last_screen_rows && cols == last_screen_cols)
    return;

  if (last_screen_rows != 0)		/* not the first redisplay */
    {
      /* The rows the popup occupied have been reflowed by the terminal,
	 so their old coordinates mean nothing.  rl_clear_visible_line
	 leaves the cursor at the start of the edit area, which readline
	 is about to repaint; everything below it is what the terminal
	 made of the popup, and goes. */
      had_popup = sugg_popup_visible ();
      sugg_popup_forget ();
      rl_clear_visible_line ();
      if (had_popup)
	sugg_popup_erase_below ();
      /* The candidate list is still valid, but its frame is not: force
	 a fresh draw rather than a cheap repaint. */
      xfree (cur_sig);
      cur_sig = 0;
    }
  last_screen_rows = rows;
  last_screen_cols = cols;
}

static void
sugg_redisplay_hook (void)
{
  char *sig;

  note_delegate ();
  if (sugg_session_enabled && in_hook == 0)
    handle_resize ();

  (*orig_redisplay) ();

  if (in_hook || sugg_session_enabled == 0 || sugg_popup_usable () == 0)
    return;
  in_hook = 1;

  if (line_pending_begin)
    line_begin ();
  sync_popup ();

  /* Not a command line (a `read -e' reply, a here-document body), or a
     state in which a popup makes no sense. */
  if ((line_ctx & SUGG_CTX_ACTIVE) == 0 || blocked_state_p ())
    {
      sugg_popup_clear ();
      in_hook = 0;
      return;
    }

  /* Walking the command history should not throw a popup over the line
     being recalled: the next Up would move the highlight and preview a
     suggestion over the recalled command, instead of stepping further
     back.  The arrows say so when they fall through to history; every
     other way back - C-p and C-n, M-< and M->, the searches, vi's k,
     operate-and-get-next - moves readline's history position, so a move
     since the last look means the same.  An aborted search never moves
     it, so what was typed gets its popup back.  Looked at only here,
     after the blocked states: a move made while one lasted (vi command
     mode, a search) is seen once it ends.  The popup stays hidden until
     the user edits the recalled line with SPC or BACKSPACE, empties it,
     or runs it.

     BACKSPACE is known by the command it ran, not by the engine's
     binding: readline binds the terminal's erase character to
     backward-delete-char afresh for every line (bind-tty-special-chars),
     over that binding, so on most terminals the key never reaches
     sugg_cmd_backspace.  An empty line has nothing recalled left to
     protect, and Down back to it, or C-u, is where a new command
     starts. */
  if (where_history () != hist_pos_seen)
    {
      hist_pos_seen = where_history ();
      hist_browsing = 1;
    }
  else if (rl_last_func == rl_rubout)
    hist_browsing = 0;
  if (rl_end == 0)
    hist_browsing = 0;
  if (hist_browsing)
    {
      sugg_popup_clear ();
      in_hook = 0;
      return;
    }

  sig = make_sig ();

  if (pending_suppress)
    {
      /* The state right after an accept or an explicit close: remember
	 it and keep the popup hidden until the line changes again. */
      pending_suppress = 0;
      xfree (suppress_sig);
      suppress_sig = savestring (sig);
    }

  if (suppress_sig)
    {
      if (strcmp (suppress_sig, sig) == 0)
	{
	  /* Still in the state the user just accepted or closed the
	     popup for: keep it hidden. */
	  sugg_popup_clear ();
	  xfree (sig);
	  in_hook = 0;
	  return;
	}
      /* The edit state moved on: forget the suppression, so typing
	 back to the same text later shows the popup again. */
      xfree (suppress_sig);
      suppress_sig = 0;
    }

  if (cur_sig == 0 || strcmp (cur_sig, sig) != 0)
    {
      /* The line changed, so this frame needs the expensive path:
	 match, rank, resolve descriptions, lay out, redraw.  Do it only
	 once the typing has settled - see debounce_defer_p.  Note the
	 edit line itself was already repainted by orig_redisplay above,
	 so nothing the user sees is delayed by this; only the popup
	 waits.  Returning without touching cur_sig leaves the request
	 outstanding, so the next redisplay retries it. */
      if (debounce_defer_p ())
	{
	  xfree (sig);
	  in_hook = 0;
	  return;
	}

      xfree (cur_sig);
      cur_sig = sig;
      item_sel = -1;		/* no default highlight: arrows opt in */
      sel_explicit = 0;
      compute_items ();
      if (item_count > 0)
	sugg_popup_draw (items, item_count, item_sel, anchor_cols, 1);
      else
	sugg_popup_clear ();
    }
  else
    {
      /* Same state (e.g. selection moved): repaint with current sel. */
      xfree (sig);
      if (item_count > 0)
	sugg_popup_draw (items, item_count, item_sel, anchor_cols,
			 dir_browser_redraw_pending ? 1 : 0);
      else
	sugg_popup_clear ();
      dir_browser_redraw_pending = 0;
    }

  in_hook = 0;
}

/* ---------------------------------------------------------------- */
/*			  Key commands				    */
/* ---------------------------------------------------------------- */

/* What each key the engine binds did before it was bound, captured
   from the keymap once, after the init file has been read.  With no
   popup on the screen a key does exactly what the user configured: Up
   still runs history-search-backward, SPC magic-space, TAB
   menu-complete.  Falling through to hard-coded readline functions
   overrode all of those. */
typedef struct sugg_prior_binding
{
  Keymap map;			/* top-level keymap it was bound in */
  const char *seq;		/* the key sequence, a static string */
  int type;			/* ISFUNC or ISMACR */
  rl_command_func_t *func;	/* ISFUNC: the command, NULL if unbound */
  char *macro;			/* ISMACR: a copy of the macro text */
}
sugg_prior_binding_t;

#define SUGG_PRIOR_MAX	40
static sugg_prior_binding_t prior[SUGG_PRIOR_MAX];
static int nprior = 0;

static const sugg_prior_binding_t *
prior_lookup (Keymap map, const char *seq, int len)
{
  int i;

  for (i = 0; i < nprior; i++)
    if (prior[i].map == map && (int)strlen (prior[i].seq) == len &&
	memcmp (prior[i].seq, seq, (size_t)len) == 0)
      return &prior[i];
  return 0;
}

/* Run what the key that invoked us did before the engine bound it.
   DFLT is used when the engine was reached some other way - a key the
   user bound to one of its commands by name. */
static int
fall_through (rl_command_func_t *dflt, int count, int key)
{
  const sugg_prior_binding_t *p;
  rl_command_func_t *f;
  int off, r;

  p = 0;
  if (rl_executing_keyseq && rl_key_sequence_length > 0)
    {
      p = prior_lookup (_rl_keymap, rl_executing_keyseq,
			rl_key_sequence_length);
      /* A numeric argument typed first (M-3 Up) is recorded as part of
	 the sequence; look again without it. */
      if (p == 0 && rl_explicit_arg)
	{
	  off = rl_trim_arg_from_keyseq (rl_executing_keyseq,
					 (size_t)rl_key_sequence_length,
					 _rl_keymap);
	  if (off > 0 && off < rl_key_sequence_length)
	    p = prior_lookup (_rl_keymap, rl_executing_keyseq + off,
			      rl_key_sequence_length - off);
	}
    }
  if (p && p->type == ISMACR)
    {
      /* The macro's keys are dispatched one by one later, each setting
	 rl_last_func the ordinary way. */
      if (p->macro)
	_rl_with_macro_input (savestring (p->macro));
      return 0;
    }
  f = p ? p->func : dflt;
  if (f == 0)
    return p ? rl_ding () : 0;	/* the key was unbound */
  r = (*f) (count, key);
  delegated = f;		/* see note_delegate */
  return r;
}

/* Non-zero when the popup is live and key commands should act on it. */
static int
popup_hot_p (void)
{
  return (sugg_session_enabled && sugg_popup_visible () && item_count > 0);
}

/* The text that accepting IT writes over the completion region, built
   in one place so that committing a previewed candidate changes
   nothing.  Names from the file system and the command search path are
   quoted when they would not survive as one shell word; curated flags
   go in as they are.  Directories get a trailing slash, and CHAIN
   appends the space that hands over to the command's argument
   context. */
static char *
item_insert_text (const sugg_item_t *it, int chain)
{
  char *q, *ins;
  size_t ql;

  if (cur_mode == SUGG_MODE_CD && dir_browser_active)
    return dir_browser_insert_text (it->text);

  if (cur_mode == SUGG_MODE_CD || cur_mode == SUGG_MODE_FILE)
    q = quote_word (it->text, strlen (it->text), file_quote_p);
  else if (cur_mode == SUGG_MODE_CMD)
    q = quote_word (it->text, strlen (it->text), command_quote_p);
  else
    q = savestring (it->text);

  ql = strlen (q);
  ins = (char *)xmalloc (ql + 2);
  memcpy (ins, q, ql);
  xfree (q);
  if (cur_mode == SUGG_MODE_CD ||
      (cur_mode == SUGG_MODE_FILE && dir_icon_p (it->icon)))
    ins[ql++] = '/';
  else if (chain)
    ins[ql++] = ' ';
  ins[ql] = '\0';
  return ins;
}

/* Insert the highlighted suggestion into the line, replacing the word
   (or basename) being completed.  Directories get a trailing slash. */
static void
accept_selection (void)
{
  const sugg_item_t *it;
  char *ins;
  int chain;

  if (item_sel < 0 || item_sel >= item_count)
    return;
  it = &items[item_sel];

  /* A history suggestion is a complete command line: it replaces the
     whole edit line, not just the word being completed. */
  if (it->icon == SUGG_ICON_HIST)
    {
      rl_begin_undo_group ();
      rl_delete_text (0, rl_end);
      rl_point = 0;
      rl_insert_text (it->text);
      rl_end_undo_group ();

      pending_suppress = 1;
      return;
    }

  /* Accepting a command that declares an argument type does not end
     the interaction: the command is inserted with one separating
     space, and the popup is deliberately left un-suppressed so the
     redisplay hook re-runs context detection on the new line and the
     matching provider takes over
     (COMMAND -> insert + separator -> DETECT -> DIRECTORY -> popup).
     Only the edit buffer is touched; nothing is executed here. */
  chain = (cur_mode == SUGG_MODE_CMD &&
	   sugg_arg_type (it->text) != SUGG_ARG_NONE);
  ins = item_insert_text (it, chain);

  rl_begin_undo_group ();
  rl_delete_text (region_start, rl_point);
  rl_point = region_start;
  rl_insert_text (ins);
  rl_end_undo_group ();
  xfree (ins);

  if (cur_mode == SUGG_MODE_CD)
    dir_browser_reset ();

  if (chain)
    {
      /* Clear any standing suppression as well, or the very next
	 redisplay would hide the popup we are trying to hand over to. */
      xfree (suppress_sig);
      suppress_sig = 0;
      pending_suppress = 0;
      return;
    }

  /* Hide the popup until the user types again. */
  pending_suppress = 1;
}

/* ---------------------------------------------------------------- */
/*		     Inline preview of the highlight		    */
/* ---------------------------------------------------------------- */

/* Moving the highlight writes the highlighted candidate into the edit
   line straight away, so arrowing down the directory list under "cd "
   shows "cd doc/", "cd examples/", ... as it goes.  PREVIEW_SAVED
   holds what the user actually typed, so backing out (ESC ESC, TAB) or
   moving on restores it exactly.

   This is a display convenience only: the line is never run here.  The
   accept keys keep their meaning - RETURN commits the previewed text
   and closes the popup, and a second RETURN executes, exactly as when
   the text had been inserted by RETURN in the first place. */
static int preview_active = 0;
static char *preview_saved = 0;		/* the user's own text */

static void
preview_forget (void)
{
  xfree (preview_saved);
  preview_saved = 0;
  preview_active = 0;
}

/* Replace the completion region with TEXT and re-anchor the popup.
   Also re-syncs cur_sig, so the redisplay hook treats this as "same
   state, selection moved" and repaints rather than recomputing the
   candidate list against the text we just wrote. */
static void
preview_put (const char *text)
{
  anchor_cols = 0;

  rl_begin_undo_group ();
  if (rl_point > region_start)
    rl_delete_text (region_start, rl_point);
  rl_point = region_start;
  if (text && *text)
    rl_insert_text ((char *)text);
  rl_end_undo_group ();

  /* Keep the popup pinned to the start of the word being completed:
     the cursor has moved, so the anchor has to grow with it. */
  if (rl_line_buffer && rl_point >= region_start)
    anchor_cols = prefix_cols (rl_line_buffer + region_start,
			       rl_point - region_start);
  xfree (cur_sig);
  cur_sig = make_sig ();
}

/* Show the currently highlighted candidate in the line. */
static void
preview_show (void)
{
  const sugg_item_t *it;
  char *ins;

  if (item_sel < 0 || item_sel >= item_count)
    return;
  if (cur_mode == SUGG_MODE_NONE || rl_line_buffer == 0)
    return;
  if (region_start < 0 || region_start > rl_point || region_start > rl_end)
    return;

  it = &items[item_sel];

  /* History entries replace the whole line rather than one word;
     rewriting everything the user typed just to browse would be more
     destructive than helpful, so they are accepted explicitly. */
  if (it->icon == SUGG_ICON_HIST)
    return;

  if (preview_active == 0)
    {
      int n = rl_point - region_start;

      preview_saved = (char *)xmalloc ((size_t)n + 1);
      memcpy (preview_saved, rl_line_buffer + region_start, (size_t)n);
      preview_saved[n] = '\0';
      preview_active = 1;
    }

  /* Same shape the accept path produces, so committing is a no-op. */
  ins = item_insert_text (it, 0);
  preview_put (ins);
  xfree (ins);
}

/* Put back what the user typed, discarding the preview. */
static void
preview_revert (void)
{
  if (preview_active == 0)
    return;
  preview_put (preview_saved);
  preview_forget ();
}

/* Up arrow: highlight the last entry when nothing is highlighted
   yet, move the highlight otherwise; falls back to previous-history
   when no popup is visible. */
static int
sugg_cmd_prev (int count, int key)
{
  if (popup_hot_p ())
    {
      if (item_sel < 0)
	item_sel = item_count - 1;
      else
	item_sel = (item_sel - 1 + item_count) % item_count;
      sel_explicit = 1;
      preview_show ();
      return 0;
    }
  hist_browsing = 1;
  return fall_through (rl_get_previous_history, count, key);
}

/* Down arrow: highlight the first entry when nothing is highlighted
   yet, move the highlight otherwise; falls back to next-history when
   no popup is visible. */
static int
sugg_cmd_next (int count, int key)
{
  if (popup_hot_p ())
    {
      if (item_sel < 0)
	item_sel = 0;
      else
	item_sel = (item_sel + 1) % item_count;
      sel_explicit = 1;
      preview_show ();
      return 0;
    }
  hist_browsing = 1;
  return fall_through (rl_get_next_history, count, key);
}

/* SPC and BACKSPACE resume suggestions after history browsing: they
   are the first real edit of a recalled line, and the point at which
   the user wants to see candidates again.  Both otherwise do exactly
   what the keys did before.  The terminal's erase key usually ends up
   bound to rl_rubout by readline itself instead; the redisplay hook
   recognises that one. */
static int
sugg_cmd_space (int count, int key)
{
  hist_browsing = 0;
  return fall_through (rl_insert, count, key);
}

static int
sugg_cmd_backspace (int count, int key)
{
  hist_browsing = 0;
  return fall_through (rl_rubout, count, key);
}

/* Right arrow enters a highlighted cd directory; other popup modes keep
   their existing accept behavior. */
static int
sugg_cmd_right (int count, int key)
{
  if (dir_browser_live_p () && item_sel >= 0)
    {
      dir_browser_enter ();
      return 0;
    }
  if (popup_hot_p () && item_sel >= 0)
    {
      accept_selection ();
      return 0;
    }
  return fall_through (rl_forward_char, count, key);
}

/* Left arrow returns to the previous cd browsing frame. */
static int
sugg_cmd_left (int count, int key)
{
  if (dir_browser_live_p () && dir_browser_depth > 1)
    {
      dir_browser_back ();
      return 0;
    }
  return fall_through (rl_backward_char, count, key);
}

/* TAB: close the popup and run normal readline completion.  Accepting
   is done with RETURN or the right arrow. */
static int
sugg_cmd_tab (int count, int key)
{
  if (popup_hot_p () || dir_browser_live_p ())
    {
      preview_revert ();
      sugg_popup_clear ();
      dir_browser_reset ();
      pending_suppress = 1;
      xfree (cur_sig);
      cur_sig = 0;
    }
  return fall_through (rl_complete, count, key);
}

/* Non-zero when accepting the highlighted item would actually change
   the edit line.  When the top suggestion is exactly what has already
   been typed (e.g. the line is "ls" and the highlighted entry is
   "ls"), RETURN should execute rather than pointlessly re-insert. */
static int
accept_would_change_p (void)
{
  const sugg_item_t *it;
  size_t l;

  if (item_sel < 0 || item_sel >= item_count)
    return 0;

  /* The highlight is already showing in the line.  RETURN still has to
     commit it - close the popup, record the use, add the separator for
     a command that takes an argument - rather than execute, so the
     "arrows preview, RETURN commits, RETURN again runs" sequence is
     the same whether or not the preview drew it first. */
  if (preview_active)
    return 1;

  it = &items[item_sel];
  l = strlen (it->text);

  if (it->icon == SUGG_ICON_HIST)
    return (rl_end != (int)l ||
	    strncmp (rl_line_buffer, it->text, l) != 0);

  /* File-mode directories drill deeper (a '/' is appended), so a
     fully typed name still changes the line and RETURN completes. */
  if (cur_mode == SUGG_MODE_FILE && dir_icon_p (it->icon))
    return 1;

  /* An explicitly highlighted command that takes an argument gains a
     separating space and hands over to the next context, so accepting
     it changes the line even when the name is already fully typed:
     highlighting "cd" and pressing RETURN opens the directory list
     instead of running a bare "cd".  Reaching here at all means
     something is highlighted - RETURN with no selection returned 0
     above and still executes immediately. */
  if (cur_mode == SUGG_MODE_CMD && sugg_arg_type (it->text) != SUGG_ARG_NONE)
    return 1;

  /* For both command and cd entries: RETURN only completes when the
     typed region differs from the suggestion.  Typing a directory
     name in full and pressing RETURN must run the cd, not append a
     slash. */
  return ((int)l != rl_point - region_start ||
	  strncmp (rl_line_buffer + region_start, it->text, l) != 0);
}

/* RETURN: accept the highlighted suggestion into the line when that
   would change it; a second RETURN (popup now suppressed) executes.
   When the suggestion equals what is already typed, execute at once.
   What the line teaches the ranking is learned later, once the shell
   has decided whether to keep it (see history_settle). */
static int
sugg_cmd_return (int count, int key)
{
  if (popup_hot_p () && accept_would_change_p ())
    {
      accept_selection ();
      return 0;
    }

  /* Executing: take the popup off the screen first, or the command's
     output and the next prompt land on top of the stale rows. */
  hist_browsing = 0;
  sugg_popup_clear ();
  return fall_through (rl_newline, count, key);
}

/* ESC ESC: close the popup for the current input state, restoring what
   was typed.  With no popup, the keys do what they did before (M-ESC
   completes in emacs mode). */
static int
sugg_cmd_close (int count, int key)
{
  if (popup_hot_p () || dir_browser_live_p ())
    {
      /* Dismissing restores the user's own text: a preview is a look,
	 not an edit. */
      preview_revert ();
      sugg_popup_clear ();
      dir_browser_reset ();
      pending_suppress = 1;
      /* Force the hook to store the suppression signature. */
      xfree (cur_sig);
      cur_sig = 0;
      return 0;
    }
  return fall_through ((rl_command_func_t *)0, count, key);
}

/* ---------------------------------------------------------------- */
/*			 Initialization				    */
/* ---------------------------------------------------------------- */

/* Non-zero for the engine's own key commands. */
static int
own_command_p (rl_command_func_t *f)
{
  return (f == sugg_cmd_prev || f == sugg_cmd_next ||
	  f == sugg_cmd_right || f == sugg_cmd_left ||
	  f == sugg_cmd_tab || f == sugg_cmd_return ||
	  f == sugg_cmd_space || f == sugg_cmd_backspace ||
	  f == sugg_cmd_close);
}

/* Bind SEQ to FUNC in MAP, first recording what SEQ did. */
static void
bind_key (Keymap map, const char *seq, rl_command_func_t *func)
{
  sugg_prior_binding_t *p;
  rl_command_func_t *f;
  Keymap sub;
  int type;

  type = ISFUNC;
  f = rl_function_of_keyseq_len (seq, strlen (seq), map, &type);
  if (type == ISKMAP && f)
    {
      /* SEQ is also the start of longer sequences; what SEQ alone does
	 lives in the sub-keymap's ANYOTHERKEY slot. */
      sub = (Keymap)f;
      type = sub[ANYOTHERKEY].type;
      f = sub[ANYOTHERKEY].function;
    }
  if (own_command_p (f) == 0 && nprior < SUGG_PRIOR_MAX)
    {
      p = &prior[nprior++];
      p->map = map;
      p->seq = seq;
      p->type = type;
      p->func = (type == ISFUNC) ? f : 0;
      p->macro = (type == ISMACR && f) ? savestring ((char *)f) : 0;
    }
  rl_bind_keyseq_in_map (seq, func, map);
}

/* Bind the popup key set into MAP. */
static void
bind_keys (Keymap map)
{
  bind_key (map, "\033[A", sugg_cmd_prev);
  bind_key (map, "\033OA", sugg_cmd_prev);
  bind_key (map, "\033[B", sugg_cmd_next);
  bind_key (map, "\033OB", sugg_cmd_next);
  bind_key (map, "\033[C", sugg_cmd_right);
  bind_key (map, "\033[D", sugg_cmd_left);
  bind_key (map, "\033OC", sugg_cmd_right);
  bind_key (map, "\033OD", sugg_cmd_left);
  bind_key (map, "\t", sugg_cmd_tab);
  bind_key (map, "\r", sugg_cmd_return);
  bind_key (map, "\n", sugg_cmd_return);
  bind_key (map, " ", sugg_cmd_space);
  bind_key (map, "\177", sugg_cmd_backspace);
  bind_key (map, "\010", sugg_cmd_backspace);
  /* ESC ESC dismisses, in emacs mode only.  A bare ESC is never bound.
     In emacs mode it is the Meta prefix: binding it makes readline wait
     out keyseq-timeout and then treat a slowly typed "ESC f" as two
     keys.  In vi mode it leaves insert mode, and binding it there left
     the user unable to leave insert mode at all; the popup is hidden in
     command mode instead. */
  if (map == emacs_standard_keymap)
    bind_key (map, "\033\033", sugg_cmd_close);
}

/* Non-zero when BASH_INTELLISENSE turns the feature off. */
static int
disabled_by_env (void)
{
  char *v;

  v = sh_get_env_value ("BASH_INTELLISENSE");
  return (v && (strcmp (v, "0") == 0 || strcmp (v, "no") == 0 ||
		strcmp (v, "off") == 0));
}

/* Public: give the key commands names. */
void
sugg_register_functions (void)
{
  static int done = 0;

  if (done || disabled_by_env ())
    return;
  done = 1;
  rl_add_defun ("intellisense-previous", sugg_cmd_prev, -1);
  rl_add_defun ("intellisense-next", sugg_cmd_next, -1);
  rl_add_defun ("intellisense-forward", sugg_cmd_right, -1);
  rl_add_defun ("intellisense-backward", sugg_cmd_left, -1);
  rl_add_defun ("intellisense-complete", sugg_cmd_tab, -1);
  rl_add_defun ("intellisense-accept-line", sugg_cmd_return, -1);
  rl_add_defun ("intellisense-self-insert", sugg_cmd_space, -1);
  rl_add_defun ("intellisense-rubout", sugg_cmd_backspace, -1);
  rl_add_defun ("intellisense-dismiss", sugg_cmd_close, -1);
}

/* Public: tell the engine what kind of line is being read. */
void
sugg_set_context_hook (sugg_context_func_t *fn)
{
  context_hook = fn;
}

/* Public: non-zero when the engine is active for this session. */
int
sugg_enabled_p (void)
{
  return sugg_session_enabled;
}

/* Public: register an extra command name (builtins, keywords). */
void
sugg_add_command (const char *name)
{
  sugg_matcher_add (name);
}

/* Public: enable the engine for this interactive session.  Installs
   the redisplay hook and key bindings.  A no-op when input/output are
   not terminals, when $TERM cannot support cursor addressing, or when
   BASH_INTELLISENSE is set to 0/no/off. */
void
sugg_initialize (void)
{
  char *term;

  if (sugg_session_enabled)
    return;

  if (disabled_by_env ())
    return;

  term = sh_get_env_value ("TERM");
  if (term == 0 || *term == '\0' ||
      strcmp (term, "dumb") == 0 || strcmp (term, "emacs") == 0)
    return;

  if (rl_instream && isatty (fileno (rl_instream)) == 0)
    return;
  if (rl_outstream && isatty (fileno (rl_outstream)) == 0)
    return;

  if (orig_redisplay == 0)
    {
      orig_redisplay = rl_redisplay_function ? rl_redisplay_function
					     : rl_redisplay;
      rl_redisplay_function = sugg_redisplay_hook;
    }
  if (rl_deprep_term_function != sugg_deprep_hook)
    {
      orig_deprep = rl_deprep_term_function;
      rl_deprep_term_function = sugg_deprep_hook;
    }

  sugg_register_functions ();
  bind_keys (emacs_standard_keymap);
  bind_keys (vi_insertion_keymap);

  sugg_hist_mark_session_start ();
  sugg_session_enabled = 1;
}
