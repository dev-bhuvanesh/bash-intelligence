/* suggprov.h -- Bash IntelliSense: the suggestion providers. */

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

#ifndef _SUGG_SUGGPROV_H_
#define _SUGG_SUGGPROV_H_

#include "suggestion.h"

/* What the popup is offering for the word under the cursor. */
#define SUGG_MODE_NONE	0	/* nothing */
#define SUGG_MODE_CMD	1	/* commands, for the command word */
#define SUGG_MODE_CD	2	/* directories, for a SUGG_ARG_DIR command */
#define SUGG_MODE_ARG	3	/* cheat-sheet flags and subcommands */
#define SUGG_MODE_FILE	4	/* directories then files, for SUGG_ARG_FILE */

/* One candidate list, and where in the line it applies.  Accepting an
   item replaces LINE[REGION_START..point) with it.

   For a directory or file argument the list holds the entries of
   DIRPATH, the directory the argument names (expanded, ready to open).
   KEEP is that directory as typed, quoting removed, when the region
   starts at the argument itself rather than after its last '/': an
   argument with quotes or backslashes in it ("my d, my\ d) is replaced
   whole, so the accepted entry is written after KEEP and quoted with
   it.  It is "" otherwise.  Both are owned by the list. */
typedef struct sugg_list
{
  sugg_item_t items[SUGG_MAX_ITEMS];
  int count;
  int mode;			/* SUGG_MODE_* */
  int region_start;		/* byte offset of the replaced text */
  int anchor_cols;		/* display width of the typed part of it */
  char *dirpath;		/* SUGG_MODE_CD and SUGG_MODE_FILE */
  char *keep;			/* SUGG_MODE_CD and SUGG_MODE_FILE */
}
sugg_list_t;

/* Free everything LIST holds and leave it empty, in SUGG_MODE_NONE.  A
   zero-filled list is a valid empty one. */
extern void sugg_list_clear (sugg_list_t *list);

/* Fill LIST, which must be empty, with the suggestions for the cursor at
   POINT in LINE[0..END): which command the cursor is in, which word of
   it, what that command takes, and the matching provider.  Touches no
   readline or terminal state, so the same answer comes from a test as
   from a keystroke.  LIST->mode is SUGG_MODE_NONE when nothing is to be
   shown. */
extern void sugg_compute (const char *line, int end, int point,
			  sugg_list_t *list);

/* Append to LIST the subdirectories of DIRPATH whose names start with
   BASE (BLEN bytes), ".." first when it matches, the rest ordered by
   use.  The directory browser lists each level it enters with this. */
extern void sugg_list_dirs (sugg_list_t *list, const char *dirpath,
			    const char *base, int blen);

/* Display width of the first BYTES bytes of S: exact for ASCII, an upper
   bound for multibyte text.  The popup's left edge is aligned with it. */
extern int sugg_prefix_cols (const char *s, int bytes);

#endif /* _SUGG_SUGGPROV_H_ */
