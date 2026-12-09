/* pcache.h -- Bash IntelliSense: persistent (on-disk) suggestion cache. */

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

#ifndef _SUGG_PCACHE_H_
#define _SUGG_PCACHE_H_

#include <sys/types.h>
#include "suggmodel.h"

/* A disk layer under the in-memory cache, so what has already been
   discovered survives a restart.  The order of the whole stack is

     request -> in-memory cache -> persistent cache -> validate
             -> load into memory -> use
                                 \-> miss: provider/database, then
                                     write back to both caches

   Three properties govern everything in this file.

   It is never the source of truth.  Every byte here can be rebuilt
   from the providers and databases, so any doubt is resolved by
   throwing the file away rather than by trying to repair it.  There is
   no situation in which a corrupt cache has to be salvaged.

   It cannot break the shell.  Every entry point is a no-op on failure:
   an unwritable directory, a truncated file, a full disk and a cache
   from a future version all produce "not cached", which is the answer
   the caller already handles.  Nothing here reports an error to the
   user, aborts, or touches the shell's state.

   It costs nothing at startup.  Initialization performs no I/O at all -
   not even a stat - because it runs while the shell is starting and a
   cache that delays the first prompt has already lost more than it can
   win back.  Data is read only when something asks for it, one shard
   at a time, which is what makes asking for command names avoid
   touching any option data at all.

   Storage is sharded by (kind, scope): commands in one file, each
   command's options in a file of their own.  That layout is what makes
   both lazy loading and targeted invalidation possible - reading man's
   options touches one file, and a new man binary invalidates that one
   file rather than the cache. */

/* Return codes.  Everything except SUGG_PCACHE_OK means "not cached";
   none of them is an error the caller must handle. */
#define SUGG_PCACHE_OK		0
#define SUGG_PCACHE_ERR		(-1)	/* bad argument or unusable path  */
#define SUGG_PCACHE_DISABLED	(-2)	/* not initialized, or turned off */
#define SUGG_PCACHE_MISSING	(-3)	/* no such shard                  */
#define SUGG_PCACHE_STALE	(-4)	/* failed validation (see read)   */
#define SUGG_PCACHE_TOO_LARGE	(-5)	/* over a bound; not written       */

/* Bounds.  Disk is not free and this is a cache, not an archive. */
#define SUGG_PCACHE_MAX_FILE_BYTES	(2u * 1024u * 1024u)
#define SUGG_PCACHE_MAX_RECORDS		20000
#define SUGG_PCACHE_MAX_SHARDS		512
#define SUGG_PCACHE_MAX_SCOPE		64

/* Command shards hold a whole command list each, one per $PATH, so
   only the most recently written few are kept. */
#define SUGG_PCACHE_MAX_COMMAND_SHARDS	4

/* A scope becomes part of a filename, so it is restricted to a safe
   character set - letters, digits, '.', '_', '-' - and may not begin
   with '.'.  A scope outside that set is refused rather than encoded:
   command names are already within it, and refusing is the option with
   no path-traversal question to get wrong. */
extern int sugg_pcache_scope_ok (const char *scope);

typedef struct sugg_pcache_stats
  {
    unsigned long loads;	/* shards read and accepted     */
    unsigned long load_misses;	/* absent                       */
    unsigned long load_stale;	/* present but failed validation */
    unsigned long writes;	/* shards written               */
    unsigned long write_fails;	/* refused or failed            */
    unsigned long invalidations;
    unsigned long pruned;	/* removed to stay within bounds */
    unsigned long records_in;	/* entries loaded from disk     */
    unsigned long records_out;	/* entries written to disk      */
    unsigned long records_skipped; /* left out of a write: a field
				   too long to read back, or a
				   control byte                 */
  }
sugg_pcache_stats_t;

/* Set the cache directory and enable the layer.  DIR may be NULL for
   the default ($XDG_CACHE_HOME or ~/.cache, plus "bash-intellisense").
   Performs no I/O: the directory is created lazily by the first write.
   Returns 0, or -1 when no usable location could be determined, after
   which every call below is a no-op.

   The directory is used only while it is a real directory - not a link
   to one - owned by this user and writable by nobody else.  Otherwise
   every write fails and every read misses, which is "not cached"; the
   layer never writes into, reads from or deletes in a directory that
   another user could have prepared. */
extern int sugg_pcache_init (const char *dir);

/* Release the layer.  Writes nothing; on-disk data is left in place,
   which is the entire point of it. */
extern void sugg_pcache_shutdown (void);

extern int sugg_pcache_ready (void);

/* The directory in use, or NULL.  Never creates it. */
extern const char *sugg_pcache_dir (void);

/* Turn the layer off without discarding its configuration.  A caller
   that has decided the disk is untrustworthy can stop using it without
   tearing anything down. */
extern void sugg_pcache_set_enabled (int on);

/* ---- shard I/O ----------------------------------------------------

   A shard is identified by (KIND, SCOPE) exactly as an entry is in the
   data model.  SOURCE_ID and SOURCE_MTIME travel with the data and are
   checked on the way back in; they are what lets the layer notice that
   the world moved on.  Pass 0 for either to skip that check. */

/* Write ITEMS as the shard for (KIND, SCOPE).

   The write is atomic: the payload goes to a temporary file in the same
   directory and is then renamed over the target.  rename(2) is atomic
   within a directory, so a reader sees either the previous shard or the
   new one - an interrupted write cannot leave a half-written file for
   the next start to trip over.  The temporary has a name of its own,
   created exclusively, so a link planted in the directory is never
   followed and two shells saving at once cannot interleave; the later
   rename wins, whole.  (A lost write costs a rebuild, which a cache can
   afford: nothing here is the source of truth.)

   A record whose fields could not be read back exactly - one too long,
   or holding a control byte - is left out, and counted in
   records_skipped.

   Durability across a power loss is a separate question and is not
   promised: the data is fsync'd where that is available, but a cache
   lost to a crash is rebuilt from the providers, which is the designed
   fallback rather than a failure. */
extern int sugg_pcache_write (int kind, const char *scope,
			      const sugg_entry_t *items, int count,
			      unsigned int source_id, long source_mtime);

/* Read the shard for (KIND, SCOPE) if it is present, intact and still
   applicable.  On success *ITEMS is a freshly allocated array of *COUNT
   entries owned by the caller - release it with
   sugg_pcache_free_items.

   A shard that fails validation returns SUGG_PCACHE_STALE.  If it is
   corrupt - damaged, or holding anything this writer would not have
   written - it is deleted first, so a cache that has gone bad repairs
   itself on first use instead of being re-examined on every start, and
   none of its records is loaded: there is no partial load.  An intact
   shard that is merely not for this caller - another source, another
   modification time, another schema version - is left for whoever
   wrote it. */
extern int sugg_pcache_read (int kind, const char *scope,
			     sugg_entry_t **items, int *count,
			     unsigned int expect_source, long expect_mtime);

/* Free what sugg_pcache_read returned. */
extern void sugg_pcache_free_items (sugg_entry_t *items, int count);

/* Check a shard without loading its records: header, size, checksum,
   schema version and source.  Returns SUGG_PCACHE_OK when all of those
   pass; the records themselves are examined only by a read, which can
   still refuse the shard.  Unlike a read, this does not delete a shard
   it rejects, so a caller can ask about a shard without changing
   anything. */
extern int sugg_pcache_validate (int kind, const char *scope,
				 unsigned int expect_source,
				 long expect_mtime);

/* ---- invalidation -------------------------------------------------

   Targeted by design: one command's data goes without disturbing any
   other's.  There is no automatic trigger in this phase beyond the
   validation that happens on read - a caller that learns a command was
   installed, removed or moved calls this for that command. */

extern int sugg_pcache_invalidate (int kind, const char *scope);

/* Remove every shard.  For a schema upgrade or an explicit reset - not
   something to reach for when one command changed.  Only files named as
   this layer names them are removed. */
extern int sugg_pcache_invalidate_all (void);

/* ---- lazy loading into the databases ------------------------------

   These are the calls the suggestion engine will use.  Each touches
   exactly one shard, so asking for commands reads no option data and
   asking for one command's options reads no other command's.  Each
   returns the number of records loaded, or a negative code, and on any
   negative result the caller does what it would have done without a
   cache: ask the provider, then offer the result back through the
   matching save. */

/* PATH_ID identifies the $PATH the command set was built from - see
   sugg_pcache_source_id.  Each $PATH has a shard of its own, because a
   command list built from one search path does not describe another;
   the SUGG_PCACHE_MAX_COMMAND_SHARDS most recently saved are kept. */
extern int sugg_pcache_load_commands (unsigned int path_id);
extern int sugg_pcache_save_commands (unsigned int path_id);

/* CMD_MTIME is the modification time of the command's own binary or of
   its documentation, whichever the caller tracks.  When it moves, the
   descriptions derived from it are assumed to have moved too. */
extern int sugg_pcache_load_options (const char *cmd, long cmd_mtime);
extern int sugg_pcache_save_options (const char *cmd, long cmd_mtime);

/* Stable hash of a source string - $PATH, a directory listing, a
   version string - for use as SOURCE_ID. */
extern unsigned int sugg_pcache_source_id (const char *s);

extern void sugg_pcache_stats (sugg_pcache_stats_t *out);
extern void sugg_pcache_reset_stats (void);

#endif /* _SUGG_PCACHE_H_ */
