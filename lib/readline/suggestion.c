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
   edit line, the hook hands rl_line_buffer and rl_point to suggprov.c,
   which works out what to offer (commands for the command word of the
   simple command under the cursor, as ctxparse.c finds it; directories
   after "cd "; ...), and paints the popup.  This file is the readline
   glue: the hook, the per-line lifecycle, the debounce, the cd browser,
   the inline preview and the key commands.  All lookups run against
   in-memory caches (trie over $PATH, mtime-validated directory cache,
   LRU result cache); a keystroke never triggers a $PATH scan.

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
#include "xmalloc.h"

#include "suggestion.h"
#include "suggprov.h"
#include "histmatch.h"
#include "fileicons.h"
#include "descriptions.h"
#include "matcher.h"
#include "cache.h"
#include "ranking.h"
#include "popup.h"
#include "ctxparse.h"

static int sugg_session_enabled = 0;	/* set by sugg_initialize */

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

/* Everything the engine knows about the line being edited.  It is all
   dropped together when a new line starts (line_begin), so nothing a
   line leaves behind can reach the next one; it used to be eighteen
   globals reset one by one, and each new one had to be remembered
   there. */
static struct line_state
{
  int sel;			/* highlighted item; -1: none yet */
  int sel_explicit;		/* the user moved the highlight */
  sugg_list_t cands;		/* what the popup offers, and where */

  char *sig;			/* "point:line" of the last computation */
  char *suppress_sig;		/* don't pop up for this state */
  int pending_suppress;		/* set right after an accept/close */

  int hist_browsing;		/* the line was recalled from history */
  int hist_pos_seen;		/* where_history () at the last look */

  /* The cd browser: the directory levels entered, innermost last. */
  dir_browser_frame_t browser[SUGG_DIR_BROWSER_MAX];
  int browser_depth;
  int browser_active;
  int browser_redraw;		/* the frame changed: draw it in full */

  /* The inline preview of the highlight, and what the user typed. */
  int preview_active;
  char *preview_saved;
}
ls = { -1 };

static rl_voidfunc_t *orig_redisplay = 0;
static int in_hook = 0;

/* Per-line state.  The application's context hook is asked once per
   line, at the first redisplay after readline has started reading it;
   LINE_PENDING_BEGIN is raised whenever readline stops reading (the
   terminal-teardown wrapper below), which happens on every exit path:
   accept-line, EOF, Ctrl-C and the rest. */
static sugg_context_func_t *context_hook = 0;
static sugg_names_func_t *names_hook = 0;
static int line_ctx = SUGG_CTX_ACTIVE;
static int line_pending_begin = 1;
static rl_voidfunc_t *orig_deprep = 0;

/* The last command line the user accepted, held until the next line
   starts and the shell has had its chance to put it in the history
   list.  ACCEPTED_END is history_base + history_length at the moment it
   was accepted. */
static char *accepted_line = 0;
static int accepted_end = 0;

/* ---------------------------------------------------------------- */
/*			     Helpers				    */
/* ---------------------------------------------------------------- */

/* Defined with the rest of the inline-preview code further down. */
static void preview_forget (void);
static int own_command_p (rl_command_func_t *);
static void preview_put (const char *);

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

  for (i = 0; i < ls.browser_depth; i++)
    dir_browser_frame_free (&ls.browser[i]);
  ls.browser_depth = 0;
  ls.browser_active = 0;
  ls.browser_redraw = 0;
}

static dir_browser_frame_t *
dir_browser_current (void)
{
  if (ls.browser_active == 0 || ls.browser_depth <= 0)
    return 0;
  return &ls.browser[ls.browser_depth - 1];
}

/* Start browsing at PATH, the directory the argument names; REL is that
   directory as the inserted text must spell it ("" for an argument
   replaced from its last '/'). */
static void
dir_browser_start (const char *path, const char *rel)
{
  dir_browser_reset ();
  if (path == 0 || *path == '\0')
    path = ".";
  ls.browser[0].path = savestring (path);
  ls.browser[0].rel = savestring (rel ? rel : "");
  ls.browser[0].selected = 0;
  ls.browser_depth = 1;
  ls.browser_active = 1;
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

  ls.sel = -1;
  if (name == 0)
    return;
  for (i = 0; i < ls.cands.count; i++)
    if (strcmp (ls.cands.items[i].text, name) == 0)
      {
	ls.sel = i;
	ls.sel_explicit = 1;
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
  sugg_list_dirs (&ls.cands, f->path, "", 0);
  dir_browser_restore_selection (restore_name);
  ls.browser_redraw = 1;
}

static int
dir_browser_live_p (void)
{
  return ls.browser_active && ls.cands.mode == SUGG_MODE_CD &&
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

  if (dir_browser_live_p () == 0 || ls.sel < 0 ||
      ls.sel >= ls.cands.count || ls.browser_depth >= SUGG_DIR_BROWSER_MAX)
    return 0;
  parent = dir_browser_current ();
  it = &ls.cands.items[ls.sel];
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

  child = &ls.browser[ls.browser_depth++];
  child->path = path;
  child->rel = rel;
  child->selected = 0;
  ls.sel = -1;
  ls.sel_explicit = 0;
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

  if (dir_browser_live_p () == 0 || ls.browser_depth <= 1)
    return 0;
  child = dir_browser_current ();
  dir_browser_frame_free (child);
  ls.browser_depth--;
  parent = dir_browser_current ();
  dir_browser_redraw (parent->selected);
  text = dir_browser_insert_text (0);
  preview_put (text);
  xfree (text);
  return 1;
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

/* ---------------------------------------------------------------- */
/*		     Candidate computation			    */
/* ---------------------------------------------------------------- */

/* Rebuild the candidate list for the line as it now stands.  What to
   offer is suggprov.c's to decide, from the line and the cursor alone;
   what the engine adds is the cd browser, which starts at the directory
   the argument names. */
static void
compute_items (void)
{
  /* A genuine edit: whatever the user typed is now the line itself,
     so the saved pre-preview text is stale. */
  dir_browser_reset ();
  preview_forget ();

  sugg_list_clear (&ls.cands);
  if (rl_line_buffer == 0)
    return;
  sugg_compute (rl_line_buffer, rl_end, rl_point, &ls.cands);
  if (ls.cands.mode == SUGG_MODE_CD)
    dir_browser_start (ls.cands.dirpath, ls.cands.keep);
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

/* Drop everything the engine holds about the line: free what LS owns,
   then clear all of it, so a field added to it later starts every line
   empty without being listed here. */
static void
line_reset (void)
{
  dir_browser_reset ();
  preview_forget ();
  sugg_list_clear (&ls.cands);
  xfree (ls.sig);
  xfree (ls.suppress_sig);
  memset (&ls, 0, sizeof (ls));
  ls.sel = -1;
  /* Readline starts every line at the end of the history list.  Measured
     from there, not from where it stands now, so a line that a startup
     hook has already recalled - operate-and-get-next's - counts as one. */
  ls.hist_pos_seen = history_length;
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
     installed or removed is offered, or no longer offered, from here on
     (one stat per $PATH directory), and so is a function, alias or
     builtin the last command defined, unset or disabled.  The shell's
     names used to be registered once, at startup: a function defined
     at the prompt was never offered, and a disabled builtin always was. */
  if (ctx & SUGG_CTX_ACTIVE)
    {
      sugg_matcher_revalidate ();
      if (names_hook)
	{
	  sugg_matcher_shell_begin ();
	  (*names_hook) (sugg_matcher_shell_add);
	  (void) sugg_matcher_shell_end ();
	}
    }

  sugg_popup_forget ();
  line_reset ();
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
      xfree (ls.sig);
      ls.sig = 0;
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
      xfree (ls.sig);
      ls.sig = 0;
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
  if (where_history () != ls.hist_pos_seen)
    {
      ls.hist_pos_seen = where_history ();
      ls.hist_browsing = 1;
    }
  else if (rl_last_func == rl_rubout)
    ls.hist_browsing = 0;
  if (rl_end == 0)
    ls.hist_browsing = 0;
  if (ls.hist_browsing)
    {
      sugg_popup_clear ();
      in_hook = 0;
      return;
    }

  sig = make_sig ();

  if (ls.pending_suppress)
    {
      /* The state right after an accept or an explicit close: remember
	 it and keep the popup hidden until the line changes again. */
      ls.pending_suppress = 0;
      xfree (ls.suppress_sig);
      ls.suppress_sig = savestring (sig);
    }

  if (ls.suppress_sig)
    {
      if (strcmp (ls.suppress_sig, sig) == 0)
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
      xfree (ls.suppress_sig);
      ls.suppress_sig = 0;
    }

  if (ls.sig == 0 || strcmp (ls.sig, sig) != 0)
    {
      /* The line changed, so this frame needs the expensive path:
	 match, rank, resolve descriptions, lay out, redraw.  Do it only
	 once the typing has settled - see debounce_defer_p.  Note the
	 edit line itself was already repainted by orig_redisplay above,
	 so nothing the user sees is delayed by this; only the popup
	 waits.  Returning without touching ls.sig leaves the request
	 outstanding, so the next redisplay retries it. */
      if (debounce_defer_p ())
	{
	  xfree (sig);
	  in_hook = 0;
	  return;
	}

      xfree (ls.sig);
      ls.sig = sig;
      ls.sel = -1;		/* no default highlight: arrows opt in */
      ls.sel_explicit = 0;
      compute_items ();
      if (ls.cands.count > 0)
	sugg_popup_draw (ls.cands.items, ls.cands.count, ls.sel,
			 ls.cands.anchor_cols, 1);
      else
	sugg_popup_clear ();
    }
  else
    {
      /* Same state (e.g. selection moved): repaint with current sel. */
      xfree (sig);
      if (ls.cands.count > 0)
	sugg_popup_draw (ls.cands.items, ls.cands.count, ls.sel,
			 ls.cands.anchor_cols, ls.browser_redraw ? 1 : 0);
      else
	sugg_popup_clear ();
      ls.browser_redraw = 0;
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
  return (sugg_session_enabled && sugg_popup_visible () && ls.cands.count > 0);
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

  if (ls.cands.mode == SUGG_MODE_CD && ls.browser_active)
    return dir_browser_insert_text (it->text);

  if (ls.cands.mode == SUGG_MODE_CD || ls.cands.mode == SUGG_MODE_FILE)
    {
      /* An argument with quoting in it is replaced whole: its directory
	 part goes back in front of the name, quoted with it. */
      if (ls.cands.keep && *ls.cands.keep)
	{
	  char *full;

	  full = (char *)xmalloc (strlen (ls.cands.keep) +
				  strlen (it->text) + 1);
	  strcpy (full, ls.cands.keep);
	  strcat (full, it->text);
	  q = quote_word (full, strlen (full), file_quote_p);
	  xfree (full);
	}
      else
	q = quote_word (it->text, strlen (it->text), file_quote_p);
    }
  else if (ls.cands.mode == SUGG_MODE_CMD)
    q = quote_word (it->text, strlen (it->text), command_quote_p);
  else
    q = savestring (it->text);

  ql = strlen (q);
  ins = (char *)xmalloc (ql + 2);
  memcpy (ins, q, ql);
  xfree (q);
  if (ls.cands.mode == SUGG_MODE_CD ||
      (ls.cands.mode == SUGG_MODE_FILE && sugg_icon_dir_p (it->icon)))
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

  if (ls.sel < 0 || ls.sel >= ls.cands.count)
    return;
  it = &ls.cands.items[ls.sel];

  /* A history suggestion is a complete command line: it replaces the
     whole edit line, not just the word being completed. */
  if (it->icon == SUGG_ICON_HIST)
    {
      rl_begin_undo_group ();
      rl_delete_text (0, rl_end);
      rl_point = 0;
      rl_insert_text (it->text);
      rl_end_undo_group ();

      ls.pending_suppress = 1;
      return;
    }

  /* Accepting a command that declares an argument type does not end
     the interaction: the command is inserted with one separating
     space, and the popup is deliberately left un-suppressed so the
     redisplay hook re-runs context detection on the new line and the
     matching provider takes over
     (COMMAND -> insert + separator -> DETECT -> DIRECTORY -> popup).
     Only the edit buffer is touched; nothing is executed here. */
  chain = (ls.cands.mode == SUGG_MODE_CMD &&
	   sugg_arg_type (it->text) != SUGG_ARG_NONE);
  ins = item_insert_text (it, chain);

  rl_begin_undo_group ();
  rl_delete_text (ls.cands.region_start, rl_point);
  rl_point = ls.cands.region_start;
  rl_insert_text (ins);
  rl_end_undo_group ();
  xfree (ins);

  if (ls.cands.mode == SUGG_MODE_CD)
    dir_browser_reset ();

  if (chain)
    {
      /* Clear any standing suppression as well, or the very next
	 redisplay would hide the popup we are trying to hand over to. */
      xfree (ls.suppress_sig);
      ls.suppress_sig = 0;
      ls.pending_suppress = 0;
      return;
    }

  /* Hide the popup until the user types again. */
  ls.pending_suppress = 1;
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

static void
preview_forget (void)
{
  xfree (ls.preview_saved);
  ls.preview_saved = 0;
  ls.preview_active = 0;
}

/* Replace the completion region with TEXT and re-anchor the popup.
   Also re-syncs ls.sig, so the redisplay hook treats this as "same
   state, selection moved" and repaints rather than recomputing the
   candidate list against the text we just wrote. */
static void
preview_put (const char *text)
{
  ls.cands.anchor_cols = 0;

  rl_begin_undo_group ();
  if (rl_point > ls.cands.region_start)
    rl_delete_text (ls.cands.region_start, rl_point);
  rl_point = ls.cands.region_start;
  if (text && *text)
    rl_insert_text ((char *)text);
  rl_end_undo_group ();

  /* Keep the popup pinned to the start of the word being completed:
     the cursor has moved, so the anchor has to grow with it. */
  if (rl_line_buffer && rl_point >= ls.cands.region_start)
    ls.cands.anchor_cols =
      sugg_prefix_cols (rl_line_buffer + ls.cands.region_start,
			rl_point - ls.cands.region_start);
  xfree (ls.sig);
  ls.sig = make_sig ();
}

/* Show the currently highlighted candidate in the line. */
static void
preview_show (void)
{
  const sugg_item_t *it;
  char *ins;

  if (ls.sel < 0 || ls.sel >= ls.cands.count)
    return;
  if (ls.cands.mode == SUGG_MODE_NONE || rl_line_buffer == 0)
    return;
  if (ls.cands.region_start < 0 || ls.cands.region_start > rl_point ||
      ls.cands.region_start > rl_end)
    return;

  it = &ls.cands.items[ls.sel];

  /* History entries replace the whole line rather than one word;
     rewriting everything the user typed just to browse would be more
     destructive than helpful, so they are accepted explicitly. */
  if (it->icon == SUGG_ICON_HIST)
    return;

  if (ls.preview_active == 0)
    {
      int n = rl_point - ls.cands.region_start;

      ls.preview_saved = (char *)xmalloc ((size_t)n + 1);
      memcpy (ls.preview_saved, rl_line_buffer + ls.cands.region_start,
	      (size_t)n);
      ls.preview_saved[n] = '\0';
      ls.preview_active = 1;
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
  if (ls.preview_active == 0)
    return;
  preview_put (ls.preview_saved);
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
      if (ls.sel < 0)
	ls.sel = ls.cands.count - 1;
      else
	ls.sel = (ls.sel - 1 + ls.cands.count) % ls.cands.count;
      ls.sel_explicit = 1;
      preview_show ();
      return 0;
    }
  ls.hist_browsing = 1;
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
      if (ls.sel < 0)
	ls.sel = 0;
      else
	ls.sel = (ls.sel + 1) % ls.cands.count;
      ls.sel_explicit = 1;
      preview_show ();
      return 0;
    }
  ls.hist_browsing = 1;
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
  ls.hist_browsing = 0;
  return fall_through (rl_insert, count, key);
}

static int
sugg_cmd_backspace (int count, int key)
{
  ls.hist_browsing = 0;
  return fall_through (rl_rubout, count, key);
}

/* Right arrow enters a highlighted cd directory; other popup modes keep
   their existing accept behavior. */
static int
sugg_cmd_right (int count, int key)
{
  if (dir_browser_live_p () && ls.sel >= 0)
    {
      dir_browser_enter ();
      return 0;
    }
  if (popup_hot_p () && ls.sel >= 0)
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
  if (dir_browser_live_p () && ls.browser_depth > 1)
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
      ls.pending_suppress = 1;
      xfree (ls.sig);
      ls.sig = 0;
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

  if (ls.sel < 0 || ls.sel >= ls.cands.count)
    return 0;

  /* The highlight is already showing in the line.  RETURN still has to
     commit it - close the popup, record the use, add the separator for
     a command that takes an argument - rather than execute, so the
     "arrows preview, RETURN commits, RETURN again runs" sequence is
     the same whether or not the preview drew it first. */
  if (ls.preview_active)
    return 1;

  it = &ls.cands.items[ls.sel];
  l = strlen (it->text);

  if (it->icon == SUGG_ICON_HIST)
    return (rl_end != (int)l ||
	    strncmp (rl_line_buffer, it->text, l) != 0);

  /* File-mode directories drill deeper (a '/' is appended), so a
     fully typed name still changes the line and RETURN completes. */
  if (ls.cands.mode == SUGG_MODE_FILE && sugg_icon_dir_p (it->icon))
    return 1;

  /* An explicitly highlighted command that takes an argument gains a
     separating space and hands over to the next context, so accepting
     it changes the line even when the name is already fully typed:
     highlighting "cd" and pressing RETURN opens the directory list
     instead of running a bare "cd".  Reaching here at all means
     something is highlighted - RETURN with no selection returned 0
     above and still executes immediately. */
  if (ls.cands.mode == SUGG_MODE_CMD &&
      sugg_arg_type (it->text) != SUGG_ARG_NONE)
    return 1;

  /* For both command and cd entries: RETURN only completes when the
     typed region differs from the suggestion.  Typing a directory
     name in full and pressing RETURN must run the cd, not append a
     slash. */
  return ((int)l != rl_point - ls.cands.region_start ||
	  strncmp (rl_line_buffer + ls.cands.region_start, it->text, l) != 0);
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
  ls.hist_browsing = 0;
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
      ls.pending_suppress = 1;
      /* Force the hook to store the suppression signature. */
      xfree (ls.sig);
      ls.sig = 0;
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

/* Public: tell the engine where the shell's own names come from. */
void
sugg_set_names_hook (sugg_names_func_t *fn)
{
  names_hook = fn;
}

/* Public: non-zero when the engine is active for this session. */
int
sugg_enabled_p (void)
{
  return sugg_session_enabled;
}

/* Public: register an extra command name for the session. */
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
