/* dbversion.c -- Bash IntelliSense: suggestion database schema version. */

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

#include "dbversion.h"

int
sugg_db_check (unsigned int magic, unsigned int version)
{
  unsigned int major, minor;

  if (magic != SUGG_DB_MAGIC)
    return SUGG_DB_COMPAT_REBUILD;

  major = SUGG_DB_VERSION_MAJOR_OF (version);
  minor = SUGG_DB_VERSION_MINOR_OF (version);

  if (major != SUGG_DB_VERSION_MAJOR)
    return SUGG_DB_COMPAT_REBUILD;
  if (minor == SUGG_DB_VERSION_MINOR)
    return SUGG_DB_COMPAT_OK;

  /* Same major, newer minor: written by a build that knew more than
     this one does.  See the header - guessing is the one option that
     fails silently.  Tested before the older-minor case so that neither
     comparison is against zero, which the current minor happens to be:
     writing this as "minor < SUGG_DB_VERSION_MINOR" is vacuously false
     today and the compiler is right to say so. */
  if (minor > SUGG_DB_VERSION_MINOR)
    return SUGG_DB_COMPAT_REBUILD;

  /* Older minor, same major: the layout only grew, so the data can be
     carried forward.  Unreachable while the current minor is 0 - there
     is nothing older than the first schema - and it exists so that the
     first bump to 1.1 does not have to invent the policy under
     pressure. */
  return SUGG_DB_COMPAT_MIGRATE;
}

unsigned int
sugg_db_version_current (void)
{
  return SUGG_DB_VERSION_CURRENT;
}

const char *
sugg_db_compat_name (int compat)
{
  switch (compat)
    {
    case SUGG_DB_COMPAT_OK:
      return "ok";
    case SUGG_DB_COMPAT_MIGRATE:
      return "migrate";
    case SUGG_DB_COMPAT_REBUILD:
      return "rebuild";
    default:
      return "unknown";
    }
}
