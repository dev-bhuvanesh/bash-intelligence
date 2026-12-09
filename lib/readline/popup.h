/* popup.h -- Bash IntelliSense: in-terminal popup renderer. */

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

#ifndef _SUGG_POPUP_H_
#define _SUGG_POPUP_H_

#include "suggestion.h"

/* Draw (or redraw) the popup on the rows below readline's edit area.
   ITEMS/COUNT is the full candidate list, SEL the highlighted index,
   ANCHOR_COLS is how many display columns to the left of the cursor
   the box should start (the width of the word being completed).
   RESET_WINDOW non-zero restarts the scrolling window at the top.
   Every position is taken from readline's display state, so this must
   run right after readline has repainted the line.  Returns 0 on
   success, -1 if nothing fits (a tiny terminal); nothing is drawn then
   and the call can simply be retried on the next keystroke. */
extern int sugg_popup_draw (sugg_item_t *items, int count, int sel,
			    int anchor_cols, int reset_window);

/* Forget a remembered on-screen popup without writing to the terminal
   (after a resize, where the old rows no longer exist as drawn, and at
   the start of a new line). */
extern void sugg_popup_forget (void);

/* Erase the popup if one is currently on the screen. */
extern void sugg_popup_clear (void);

/* Non-zero while a popup is visible. */
extern int sugg_popup_visible (void);

/* Non-zero if the popup renderer is usable on this terminal. */
extern int sugg_popup_usable (void);

/* Keeping the popup consistent with readline's edit area.  After
   readline has repainted the line, a line that wrapped into the rows
   the popup occupies leaves the popup's tail to the right of the text on
   its last row.  sugg_popup_overlap () says whether that happened; if it
   did, the caller puts the cursor at the end of the text and calls
   sugg_popup_erase_eol ().  sugg_popup_trim () then drops the rows the
   edit area now owns from the popup's record. */
extern int sugg_popup_overlap (void);
extern void sugg_popup_erase_eol (void);
extern void sugg_popup_trim (void);

/* Erase the popup when readline has finished a line, from the
   terminal-preparation teardown that runs on every exit path.  BELOW is
   non-zero when readline moved the cursor to the row below the edit
   area (an accepted line) rather than leaving it on the last edit row
   (interrupt, end of file). */
extern void sugg_popup_end_line (int below);

/* Erase everything from the cursor to the end of the screen.  Only
   correct with the cursor at the end of the edit area, which is then the
   last thing on the screen. */
extern void sugg_popup_erase_below (void);

#endif /* _SUGG_POPUP_H_ */
