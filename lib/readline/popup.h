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

/* Draw (or redraw) the popup below the current cursor position.
   ITEMS/COUNT is the full candidate list, SEL the highlighted index,
   ANCHOR_COLS is how many display columns to the left of the cursor
   the box should start (the width of the word being completed).
   RESET_WINDOW non-zero restarts the scrolling window at the top.
   Returns 0 on success, -1 if the terminal did not cooperate (in that
   case the popup subsystem disables itself for the session). */
extern int sugg_popup_draw (sugg_item_t *items, int count, int sel,
			    int anchor_cols, int reset_window);

/* Forget a remembered on-screen popup without writing to the terminal
   (after a resize, where the old rows no longer exist as drawn). */
extern void sugg_popup_forget (void);

/* Erase the popup if one is currently on the screen. */
extern void sugg_popup_clear (void);

/* Non-zero while a popup is visible. */
extern int sugg_popup_visible (void);

/* Non-zero if the popup renderer is usable on this terminal. */
extern int sugg_popup_usable (void);

/* Small display helpers exported for the lsi builtin: the glyph and
   256-color for an icon class, the wcwidth-based display width of a
   string, and whether the locale is UTF-8. */
extern const char *sugg_icon_glyph (int icon, int unicode);
extern int sugg_icon_color (int icon);
extern int sugg_display_width (const char *s);
extern int sugg_utf8_locale (void);
extern int sugg_icon_field (int unicode);

#endif /* _SUGG_POPUP_H_ */
