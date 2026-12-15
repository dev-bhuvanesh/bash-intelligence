/* fileicons.h -- Bash IntelliSense: file-type classification. */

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

#ifndef _SUGG_FILEICONS_H_
#define _SUGG_FILEICONS_H_

#include "suggestion.h"

/* Map a file NAME (no directory part) to one of the SUGG_ICON_* file
   classes by its extension or well-known name (Makefile, Dockerfile,
   .gitignore, ...).  Always returns a valid icon; SUGG_ICON_FIL when
   nothing more specific matches. */
extern int sugg_file_icon (const char *name);

/* The class of a mount point met while listing DIRPATH, the directory
   as typed: SUGG_ICON_USB where removable media are mounted (/media,
   /run/media and anything below them), SUGG_ICON_MOUNT anywhere else.
   A relative DIRPATH is not resolved, so it never counts as
   removable. */
extern int sugg_mount_icon (const char *dirpath);

/* Whether ICON is a directory-like class (a directory, "..", home, a
   link to a directory, a repository or a mount point): shown with a
   trailing '/' and accepted with one. */
extern int sugg_icon_dir_p (int icon);

#endif /* _SUGG_FILEICONS_H_ */
