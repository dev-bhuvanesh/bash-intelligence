/* dbversion.h -- Bash IntelliSense: suggestion database schema version. */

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

#ifndef _SUGG_DBVERSION_H_
#define _SUGG_DBVERSION_H_

/* Every store carries a magic number and a schema version, and refuses
   to interpret data that does not match what this build understands.

   The store in this phase is in memory only, so nothing here can yet
   meet data written by an older build.  It exists now because the
   decision it encodes - what to do with data of the wrong shape - has
   to be made before anything writes data, not after.  A persistent
   backend added later plugs into this check instead of inventing its
   own, and the failure it prevents is the expensive one: a changed
   record layout read back as though it were the current layout, which
   does not fail loudly but quietly produces wrong suggestions. */

/* "SUGD".  A file that does not start with this was not written by us,
   whatever its version field claims. */
#define SUGG_DB_MAGIC		0x53554744u

/* MAJOR changes when the record layout changes incompatibly; MINOR when
   it grows in a way older data can still be read into. */
#define SUGG_DB_VERSION_MAJOR	1u
#define SUGG_DB_VERSION_MINOR	0u

#define SUGG_DB_VERSION_MAKE(maj, min) \
  ((((unsigned int) (maj)) << 16) | (((unsigned int) (min)) & 0xffffu))
#define SUGG_DB_VERSION_MAJOR_OF(v)	((((unsigned int) (v)) >> 16) & 0xffffu)
#define SUGG_DB_VERSION_MINOR_OF(v)	(((unsigned int) (v)) & 0xffffu)

#define SUGG_DB_VERSION_CURRENT \
  SUGG_DB_VERSION_MAKE (SUGG_DB_VERSION_MAJOR, SUGG_DB_VERSION_MINOR)

/* What to do with data of a given version. */
enum sugg_db_compat
  {
    SUGG_DB_COMPAT_OK = 0,	/* exactly this build's schema: use it     */
    SUGG_DB_COMPAT_MIGRATE,	/* older minor, same major: upgradable     */
    SUGG_DB_COMPAT_REBUILD	/* not readable: discard and start again   */
  };

/* Classify MAGIC/VERSION against what this build understands.

   Data from the *future* is rebuilt rather than migrated: a newer minor
   may contain fields this build has never heard of, and reading it as
   though it were the current schema is exactly the silent corruption
   the version check exists to prevent.  Discarding a cache is cheap;
   answering with wrong descriptions is not. */
extern int sugg_db_check (unsigned int magic, unsigned int version);

/* The schema this build writes. */
extern unsigned int sugg_db_version_current (void);

/* Stable lowercase name of a compat verdict, for diagnostics. */
extern const char *sugg_db_compat_name (int compat);

#endif /* _SUGG_DBVERSION_H_ */
