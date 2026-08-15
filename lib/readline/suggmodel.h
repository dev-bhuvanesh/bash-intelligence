/* suggmodel.h -- Bash IntelliSense: the suggestion data model. */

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

#ifndef _SUGG_MODEL_H_
#define _SUGG_MODEL_H_

/* One record type for every kind of suggestion the system deals in -
   commands, options, files, directories.  Providers previously each
   had their own shape, so anything wanting to sit between a provider
   and the popup had to know them all.  A single record means the
   store, the command and option databases and (later) the cache and
   the prefix index all speak one language, and a new provider costs no
   new type.

   This header deliberately knows nothing about readline, terminals or
   the popup: it is the bottom of the data layer, and everything above
   it depends on it rather than the other way round. */

/* What the suggestion names. */
enum sugg_kind
  {
    SUGG_KIND_UNKNOWN = 0,
    SUGG_KIND_COMMAND,		/* "ls"                                  */
    SUGG_KIND_OPTION,		/* "--all", owned by a command           */
    SUGG_KIND_FILE,		/* "README.md"                           */
    SUGG_KIND_DIRECTORY,	/* "Documents"                           */
    SUGG_KIND_MAX
  };

/* Passed where a kind is expected to mean "do not filter on kind". */
#define SUGG_KIND_ANY	(-1)

/* Where the record came from.  Worth a field because the maintenance
   rules differ by origin: a curated description outlives the process
   that read it, while a filesystem entry is invalidated by a directory
   mtime and a $PATH entry by a different event entirely.  Later phases
   need to expire one without disturbing the others. */
enum sugg_origin
  {
    SUGG_ORIGIN_UNKNOWN = 0,
    SUGG_ORIGIN_CURATED,	/* compiled-in table                     */
    SUGG_ORIGIN_PATH,		/* $PATH scan                            */
    SUGG_ORIGIN_FILESYSTEM,	/* directory listing                     */
    SUGG_ORIGIN_HISTORY,	/* session history                       */
    SUGG_ORIGIN_REGISTERED,	/* handed in by the shell (builtins,
				   reserved words, aliases)              */
    SUGG_ORIGIN_MAX
  };

/* Metadata bits.  Only facts something downstream actually acts on -
   this field is not a place to record everything that could be known
   about an entry. */
#define SUGG_META_NONE		0x0000u
#define SUGG_META_TAKES_ARG	0x0001u	/* option expects a value: "-f FILE" */
#define SUGG_META_LONG_OPT	0x0002u	/* "--all" rather than "-a"          */
#define SUGG_META_DEPRECATED	0x0004u	/* still accepted, no longer advised */
#define SUGG_META_HIDDEN	0x0008u	/* known, but not offered unprompted */

/* Neutral ranking weight.  Higher sorts earlier; the ranking module
   still applies session frequency and recency on top, so this is the
   static component only. */
#define SUGG_PRIORITY_DEFAULT	0

/* The record.  NAME, DESC and PARENT are owned by the entry and freed
   by sugg_entry_clear.

   DESC is NULL when nothing is known about the entry, and that is a
   meaningful value, not a gap to be filled: a blank description is the
   correct output for a command the tables have no text for, and
   inventing a placeholder here would put invented words in front of
   the user.  An empty string is normalized to NULL on the way in so
   there is only one representation of "nothing known".

   PARENT is the owning command for an option ("man" for "-k") and NULL
   for every kind that stands on its own.  It is part of the entry's
   identity, which is what keeps one command's options from answering
   for another's. */
typedef struct sugg_entry
  {
    char *name;			/* owned; never NULL on a live entry */
    char *desc;			/* owned; NULL when nothing is known */
    char *parent;		/* owned; owning command, else NULL  */
    unsigned short kind;	/* enum sugg_kind                    */
    unsigned short origin;	/* enum sugg_origin                  */
    unsigned int meta;		/* SUGG_META_* bits                  */
    int priority;		/* static ranking weight             */
  }
sugg_entry_t;

/* Put E into the empty state.  Does not free: call on fresh memory, or
   after sugg_entry_clear. */
extern void sugg_entry_init (sugg_entry_t *e);

/* Fill E, taking private copies of the strings.  Any previous contents
   are freed first, so this is safe to call on a live entry.  PARENT and
   DESC may be NULL.  Returns 0, or -1 if NAME is missing or KIND is out
   of range, leaving E empty. */
extern int sugg_entry_set (sugg_entry_t *e, int kind, int origin,
			   const char *parent, const char *name,
			   const char *desc);

/* Deep-copy SRC over DST.  DST is freed first.  Returns 0, or -1 (DST
   left empty) if SRC is not a valid entry. */
extern int sugg_entry_copy (sugg_entry_t *dst, const sugg_entry_t *src);

/* Free the strings E owns and return it to the empty state.  Does not
   free E itself; safe on an already-empty entry. */
extern void sugg_entry_clear (sugg_entry_t *e);

/* Non-zero when E is a usable record: a name, and a kind in range. */
extern int sugg_entry_valid (const sugg_entry_t *e);

/* Identity is (KIND, PARENT, NAME) - never the description, which is
   free to change without making the entry a different one.  A NULL
   parent and an empty parent are the same absence of an owner. */
extern int sugg_entry_key_match (const sugg_entry_t *e, int kind,
				 const char *parent, const char *name);

/* Non-zero when A and B name the same thing by the rule above. */
extern int sugg_entry_same (const sugg_entry_t *a, const sugg_entry_t *b);

/* Non-zero when E is owned by PARENT, with the same NULL-equals-empty
   rule.  Exported so a store can filter by owner without restating that
   rule - there must be exactly one definition of what "owned by" means,
   or a scoped query and a keyed lookup can disagree about whether an
   entry belongs to a command. */
extern int sugg_entry_owned_by (const sugg_entry_t *e, const char *parent);

/* Hash of the identity triple, so a store can bucket entries without
   reimplementing the key rule. */
extern unsigned int sugg_entry_hash (int kind, const char *parent,
				     const char *name);

/* Stable lowercase names for the enums, for diagnostics and tests.
   Out-of-range values return "unknown" rather than reading off the end
   of the table. */
extern const char *sugg_kind_name (int kind);
extern const char *sugg_origin_name (int origin);

#endif /* _SUGG_MODEL_H_ */
