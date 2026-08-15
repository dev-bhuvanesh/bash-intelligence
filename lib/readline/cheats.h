/* cheats.h -- Bash IntelliSense: built-in command cheat sheet. */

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

#ifndef _SUGG_CHEATS_H_
#define _SUGG_CHEATS_H_

/* Return the NULL-terminated list of common arguments/flags for CMD,
   or NULL when CMD has no entry.  The strings are static; do not free
   them. */
extern const char * const *sugg_cheat_lookup (const char *cmd);

/* Options that apply to almost every program; suggested when the user
   types '-' after a command the table does not know. */
extern const char * const sugg_cheat_universal[];

#endif /* _SUGG_CHEATS_H_ */
