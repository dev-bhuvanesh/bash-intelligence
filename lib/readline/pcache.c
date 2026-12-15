/* pcache.c -- Bash IntelliSense: persistent (on-disk) suggestion cache. */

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

#include <sys/types.h>
#include <sys/stat.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <time.h>

#if defined (HAVE_UNISTD_H)
#  include <unistd.h>
#endif
#if defined (HAVE_STDLIB_H)
#  include <stdlib.h>
#else
#  include "ansi_stdlib.h"
#endif

#include "xmalloc.h"
#include "sugghash.h"
#include "suggmodel.h"
#include "dbversion.h"
#include "datastore.h"
#include "suggdb.h"
#include "pcache.h"

/* On-disk format.  Fixed-width little-endian fields written and read a
   byte at a time, so a cache file does not change meaning with the
   compiler, the alignment rules or the endianness of the machine that
   wrote it.  That costs a few instructions per field and buys the one
   guarantee that matters for a file format: what was written is what is
   read back, or the checksum says otherwise.

   Nothing here is parsed in the sense of scanning for delimiters or
   escaping - lengths are explicit, so loading is a bounds check and a
   copy per field.

   header (48 bytes)
     0  magic       u32   'SUGC'
     4  version     u32   the shared schema version from dbversion.h
     8  kind        u32   which sugg_kind the records are
    12  count       u32   number of records
    16  payload_len u32   bytes following the header
    20  checksum    u32   FNV-1a over exactly those bytes
    24  source_id   u32   identity of what the data was derived from
    28  source_mtime i64  modification time of that source
    36  written     i64   when this shard was written
    44  reserved    u32   zero

   record
     kind u8, origin u8, meta u32, priority i32,
     name_len u16, desc_len u16, parent_len u16, then the bytes  */

#define PC_MAGIC	0x53554743u	/* 'S' 'U' 'G' 'C' */
#define PC_HEADER_LEN	48
#define PC_MAX_STRING	4096		/* per field, sanity bound */

/* A killed writer leaves its temporary behind, and with a name unique
   to each writer nothing would ever reuse - and so replace - it.  The
   sweep removes ours once they are this old, which no live write is. */
#define PC_STALE_TEMP_SECS	3600L
#define PC_TEMP_PREFIX		".tmp-"

/* Opening a shard must neither follow a link planted under its name nor
   block on a FIFO planted there; neither flag changes anything for the
   regular file that is expected. */
#if defined (O_NOFOLLOW)
#  define PC_O_NOFOLLOW	O_NOFOLLOW
#else
#  define PC_O_NOFOLLOW	0
#endif
#if defined (O_NONBLOCK)
#  define PC_O_NONBLOCK	O_NONBLOCK
#else
#  define PC_O_NONBLOCK	0
#endif

/* What a header check concluded.  The distinction is what is done with
   the file: a corrupt one is no use to anyone and is removed, but an
   intact shard written for another $PATH, another binary or another
   build is left alone - another shell may be using it, and deleting it
   as "corrupt" was how two shells kept destroying each other's cache. */
#define HDR_OK		0
#define HDR_FOREIGN	1
#define HDR_CORRUPT	2

static char *cache_dir = 0;
static unsigned long tmp_seq = 0;
static int pc_up = 0;
static int pc_enabled = 0;
static sugg_pcache_stats_t stats;

/* ---- byte-level encode and decode --------------------------------- */

static void
put32 (unsigned char *p, unsigned int v)
{
  p[0] = (unsigned char) (v & 0xffu);
  p[1] = (unsigned char) ((v >> 8) & 0xffu);
  p[2] = (unsigned char) ((v >> 16) & 0xffu);
  p[3] = (unsigned char) ((v >> 24) & 0xffu);
}

static unsigned int
get32 (const unsigned char *p)
{
  return (unsigned int) p[0] | ((unsigned int) p[1] << 8)
	 | ((unsigned int) p[2] << 16) | ((unsigned int) p[3] << 24);
}

static void
put64 (unsigned char *p, long v)
{
  /* Sign is carried through as two's complement; times before the epoch
     are not expected but must not corrupt the following fields. */
  unsigned long u = (unsigned long) v;
  int i;

  for (i = 0; i < 8; i++)
    p[i] = (unsigned char) ((u >> (i * 8)) & 0xffu);
}

static long
get64 (const unsigned char *p)
{
  unsigned long u = 0;
  int i;

  for (i = 0; i < 8; i++)
    u |= ((unsigned long) p[i]) << (i * 8);
  return (long) u;
}

/* FNV-1a (sugghash.c), the function the data model hashes keys with,
   applied to bytes: enough to catch truncation and bit rot, which is
   what a cache needs.  It is not a defence against a deliberately
   crafted file - anyone able to write into the cache directory can
   already write whatever they like into it, so integrity here means
   "did this survive being stored", not "who wrote it".  The value is
   on disk: changing the function invalidates every shard written. */
static unsigned int
checksum (const unsigned char *p, size_t n)
{
  return sugg_hash_bytes (SUGG_HASH_INIT, p, n);
}

unsigned int
sugg_pcache_source_id (const char *s)
{
  if (s == 0)
    return 0u;
  return checksum ((const unsigned char *) s, strlen (s));
}

/* ---- paths -------------------------------------------------------- */

int
sugg_pcache_scope_ok (const char *scope)
{
  const char *p;

  if (scope == 0 || *scope == '\0')
    return 1;			/* no scope is a valid scope */
  if (*scope == '.')
    return 0;			/* no dotfiles, and no ".." to climb with */
  if (strlen (scope) > SUGG_PCACHE_MAX_SCOPE)
    return 0;
  for (p = scope; *p; p++)
    {
      if (*p >= 'a' && *p <= 'z')
	continue;
      if (*p >= 'A' && *p <= 'Z')
	continue;
      if (*p >= '0' && *p <= '9')
	continue;
      if (*p == '.' || *p == '_' || *p == '-')
	continue;
      return 0;
    }
  return 1;
}

/* Build "<dir>/<kind>-<scope>".  Returns a malloc'd path, or NULL when
   the scope is not safe to put in a filename.  The kind is part of the
   name so a command shard and an option shard of the same name cannot
   collide. */
static char *
shard_path (int kind, const char *scope, const char *suffix)
{
  char *p;
  size_t n;
  const char *sc = (scope && *scope) ? scope : "_";

  if (cache_dir == 0 || sugg_pcache_scope_ok (scope) == 0)
    return (char *) 0;

  n = strlen (cache_dir) + 1 + 16 + strlen (sc) + 32;
  p = (char *) xmalloc (n);
  sprintf (p, "%s/%d-%s%s", cache_dir, kind, sc, suffix ? suffix : "");
  return p;
}

/* Join DIR and NAME into BUF as "DIR/NAME".  Returns 0 without writing
   anything when they do not fit, so the bound is checked once, here,
   rather than restated at each call site where the compiler cannot see
   that it was checked at all. */
static int
join_path (char *buf, size_t bufsz, const char *dir, const char *name)
{
  size_t dl = strlen (dir), nl = strlen (name);

  if (dl + nl + 2 > bufsz)
    return 0;
  memcpy (buf, dir, dl);
  buf[dl] = '/';
  memcpy (buf + dl + 1, name, nl);
  buf[dl + nl + 1] = '\0';
  return 1;
}

/* The cache directory has to be a real directory - not a link to one -
   owned by this user and writable by nobody else.  Anywhere else,
   another user could plant a file or a link for this layer to read or
   to write through, so it is treated as absent: the cost is "not
   cached", which is always safe.  One lstat, so it is cheap enough to
   ask before every operation rather than trusting an earlier answer. */
static int
dir_safe (void)
{
  struct stat st;

  if (cache_dir == 0 || lstat (cache_dir, &st) != 0)
    return 0;
  if (S_ISDIR (st.st_mode) == 0)
    return 0;
#if defined (HAVE_GETEUID)
  if (st.st_uid != geteuid ())
    return 0;
#endif
  if (st.st_mode & (S_IWGRP | S_IWOTH))
    return 0;
  return 1;
}

/* Create the cache directory on first write.  Only the leaf is created:
   a missing parent means the caller pointed at somewhere that does not
   exist, and silently building a tree under it would be a surprise.
   Made just now, made by another shell that won the race, or found
   already there, it passes the same checks before anything is written
   into it. */
static int
ensure_dir (void)
{
  if (cache_dir == 0)
    return -1;
  if (mkdir (cache_dir, 0700) != 0 && errno != EEXIST)
    return -1;
  return dir_safe () ? 0 : -1;
}

/* Is NAME a shard name this layer writes - "<kind>-<scope>", the kind
   in range and the scope one sugg_pcache_scope_ok accepts, or the "_"
   that stands for none - and, when KIND_FILTER is non-zero, of that
   kind?  The directory is the user's: a file this layer did not name is
   not this layer's to delete, however it got there. */
static int
shard_name_ok (const char *name, int kind_filter)
{
  const char *p = name;
  int kind = 0;

  if (*p < '1' || *p > '9')
    return 0;
  while (*p >= '0' && *p <= '9')
    {
      kind = kind * 10 + (*p - '0');
      if (kind >= SUGG_KIND_MAX)
	return 0;
      p++;
    }
  if (kind <= SUGG_KIND_UNKNOWN || *p++ != '-')
    return 0;
  if (kind_filter && kind != kind_filter)
    return 0;
  if (strcmp (p, "_") == 0)
    return 1;
  return *p != '\0' && sugg_pcache_scope_ok (p);
}

/* Is NAME one of this layer's temporaries (see open_temp)? */
static int
temp_name_ok (const char *name)
{
  size_t n = strlen (PC_TEMP_PREFIX);

  return strncmp (name, PC_TEMP_PREFIX, n) == 0
	 && shard_name_ok (name + n, 0) != 0;
}

/* Open a fresh temporary beside the shard for (KIND, SCOPE).  The name
   is unique to this process and attempt, and O_EXCL refuses anything
   already there - including a link planted under the name, which the
   single fixed name opened with O_TRUNC this replaced would follow and
   overwrite.  One name per writer is also what lets two shells save the
   same shard at once: each renames a whole file into place, so the
   result is one or the other, never a blend of both.  The name starts
   with a dot, so nothing that lists shards can mistake it for one.
   Returns the descriptor and sets *TMP_OUT, or returns -1. */
static int
open_temp (int kind, const char *scope, char **tmp_out)
{
  const char *sc = (scope && *scope) ? scope : "_";
  char *tmp;
  int attempt, fd = -1;

  tmp = (char *) xmalloc (strlen (cache_dir) + strlen (sc) + 80);
  for (attempt = 0; attempt < 8; attempt++)
    {
      sprintf (tmp, "%s/%s%d-%s-%ld-%lu", cache_dir, PC_TEMP_PREFIX, kind,
	       sc, (long) getpid (), tmp_seq++);
      fd = open (tmp, O_WRONLY | O_CREAT | O_EXCL | PC_O_NOFOLLOW, 0600);
      if (fd >= 0 || errno != EEXIST)
	break;
    }
  if (fd < 0)
    {
      xfree (tmp);
      return -1;
    }
  *tmp_out = tmp;
  return fd;
}

/* Can this text be written and read back exactly, and shown?  A field
   the reader would refuse as too long, or holding a control byte that
   would reach the terminal from a popup, is left out of a shard. */
static int
field_ok (const char *t)
{
  const unsigned char *u;

  if (t == 0)
    return 1;
  if (strlen (t) >= PC_MAX_STRING)
    return 0;
  for (u = (const unsigned char *) t; *u; u++)
    if (*u < 0x20 || *u == 0x7f)
      return 0;
  return 1;
}

static int
record_ok (const sugg_entry_t *e)
{
  return sugg_entry_valid (e) && field_ok (e->name) && field_ok (e->desc)
	 && field_ok (e->parent);
}

/* ---- payload encoding --------------------------------------------- */

static size_t
record_len (const sugg_entry_t *e)
{
  size_t n = 1 + 1 + 4 + 4 + 2 + 2 + 2;

  n += e->name ? strlen (e->name) : 0;
  n += e->desc ? strlen (e->desc) : 0;
  n += e->parent ? strlen (e->parent) : 0;
  return n;
}

static unsigned char *
encode_field (unsigned char *p, const char *s, size_t len)
{
  if (len)
    {
      memcpy (p, s, len);
      p += len;
    }
  return p;
}

/* ---- write -------------------------------------------------------- */

int
sugg_pcache_write (int kind, const char *scope, const sugg_entry_t *items,
		   int count, unsigned int source_id, long source_mtime)
{
  unsigned char *buf, *p;
  unsigned char hdr[PC_HEADER_LEN];
  char *path, *tmp;
  size_t payload = 0;
  int i, fd, ok, written = 0;

  if (pc_up == 0 || pc_enabled == 0)
    return SUGG_PCACHE_DISABLED;
  if (count < 0 || (count > 0 && items == 0))
    return SUGG_PCACHE_ERR;
  if (kind <= SUGG_KIND_UNKNOWN || kind >= SUGG_KIND_MAX)
    return SUGG_PCACHE_ERR;
  if (sugg_pcache_scope_ok (scope) == 0)
    return SUGG_PCACHE_ERR;
  if (count > SUGG_PCACHE_MAX_RECORDS)
    {
      stats.write_fails++;
      return SUGG_PCACHE_TOO_LARGE;
    }

  for (i = 0; i < count; i++)
    {
      if (sugg_entry_valid (&items[i]) == 0)
	continue;
      if (record_ok (&items[i]) == 0)
	{
	  /* Left out, and counted, rather than written as something
	     the reader would refuse - which used to make it stop
	     reading at that record and silently return the rest. */
	  stats.records_skipped++;
	  continue;
	}
      payload += record_len (&items[i]);
      written++;
    }
  if (payload + PC_HEADER_LEN > SUGG_PCACHE_MAX_FILE_BYTES)
    {
      stats.write_fails++;
      return SUGG_PCACHE_TOO_LARGE;
    }

  if (ensure_dir () != 0)
    {
      stats.write_fails++;
      return SUGG_PCACHE_ERR;
    }

  path = shard_path (kind, scope, "");
  if (path == 0)
    {
      stats.write_fails++;
      return SUGG_PCACHE_ERR;
    }

  buf = (unsigned char *) xmalloc (payload ? payload : 1);
  p = buf;
  for (i = 0; i < count; i++)
    {
      const sugg_entry_t *e = &items[i];
      size_t nl, dl, pl;

      if (record_ok (e) == 0)
	continue;
      nl = e->name ? strlen (e->name) : 0;
      dl = e->desc ? strlen (e->desc) : 0;
      pl = e->parent ? strlen (e->parent) : 0;

      *p++ = (unsigned char) e->kind;
      *p++ = (unsigned char) e->origin;
      put32 (p, e->meta); p += 4;
      put32 (p, (unsigned int) e->priority); p += 4;
      p[0] = (unsigned char) (nl & 0xffu); p[1] = (unsigned char) (nl >> 8);
      p += 2;
      p[0] = (unsigned char) (dl & 0xffu); p[1] = (unsigned char) (dl >> 8);
      p += 2;
      p[0] = (unsigned char) (pl & 0xffu); p[1] = (unsigned char) (pl >> 8);
      p += 2;
      p = encode_field (p, e->name, nl);
      p = encode_field (p, e->desc, dl);
      p = encode_field (p, e->parent, pl);
    }

  memset (hdr, 0, sizeof (hdr));
  put32 (hdr + 0, PC_MAGIC);
  put32 (hdr + 4, sugg_db_version_current ());
  put32 (hdr + 8, (unsigned int) kind);
  put32 (hdr + 12, (unsigned int) written);
  put32 (hdr + 16, (unsigned int) payload);
  put32 (hdr + 20, checksum (buf, payload));
  put32 (hdr + 24, source_id);
  put64 (hdr + 28, source_mtime);
  put64 (hdr + 36, (long) time ((time_t *) 0));

  /* Write to a temporary beside the target, then rename.  Rename is
     atomic within a directory, so a reader either sees the previous
     shard or the new one - an interrupted write cannot produce a
     half-file, which is the failure that would otherwise be discovered
     only at the next start. */
  tmp = (char *) 0;
  fd = open_temp (kind, scope, &tmp);
  ok = (fd >= 0);
  if (ok)
    ok = (write (fd, hdr, sizeof (hdr)) == (ssize_t) sizeof (hdr));
  if (ok && payload)
    ok = (write (fd, buf, payload) == (ssize_t) payload);
  /* Best effort only, and not what the atomicity guarantee rests on:
     that comes from rename(2) below.  fsync affects durability across a
     power loss, and a cache that does not survive one is simply rebuilt
     from the providers - which is the designed fallback, not a
     failure.  bash's configure does not probe for fsync, so this is
     guarded on POSIX rather than on a HAVE_ macro that is never set. */
#if defined (HAVE_FSYNC) || defined (_POSIX_VERSION)
  if (ok)
    fsync (fd);
#endif
  if (fd >= 0 && close (fd) != 0)
    ok = 0;
  if (ok)
    ok = (rename (tmp, path) == 0);
  if (ok == 0 && tmp)
    unlink (tmp);

  xfree (buf);
  xfree (path);
  xfree (tmp);

  if (ok == 0)
    {
      stats.write_fails++;
      return SUGG_PCACHE_ERR;
    }
  stats.writes++;
  stats.records_out += (unsigned long) written;
  return SUGG_PCACHE_OK;
}

/* ---- read and validate -------------------------------------------- */

/* Slurp a whole shard.  Bounded by SUGG_PCACHE_MAX_FILE_BYTES before a
   single byte is allocated, so a file that has grown - or been made to
   grow - cannot turn a lookup into an unbounded allocation. */
static unsigned char *
read_file (const char *path, size_t *len_out)
{
  struct stat st;
  unsigned char *buf;
  ssize_t got;
  size_t len, off;
  int fd;

  /* What is checked is what was opened: the descriptor, not the name,
     so nothing can be swapped in between the check and the read. */
  fd = open (path, O_RDONLY | PC_O_NOFOLLOW | PC_O_NONBLOCK);
  if (fd < 0)
    return (unsigned char *) 0;
  if (fstat (fd, &st) != 0 || S_ISREG (st.st_mode) == 0
      || st.st_size < PC_HEADER_LEN
      || (unsigned long) st.st_size > SUGG_PCACHE_MAX_FILE_BYTES)
    {
      close (fd);
      return (unsigned char *) 0;
    }

  len = (size_t) st.st_size;
  buf = (unsigned char *) xmalloc (len);
  for (off = 0; off < len; off += (size_t) got)
    {
      got = read (fd, buf + off, len - off);
      if (got <= 0)
	break;
    }
  close (fd);

  if (off != len)
    {
      xfree (buf);
      return (unsigned char *) 0;
    }
  *len_out = len;
  return buf;
}

/* Everything a shard has to satisfy before a single record is trusted.
   Ordered cheapest first, and deliberately exhaustive: the whole reason
   this layer is safe to have is that a file existing proves nothing.
   Returns HDR_OK, HDR_FOREIGN for an intact shard that is not for this
   reader, or HDR_CORRUPT. */
static int
header_ok (const unsigned char *buf, size_t len, int kind,
	   unsigned int expect_source, long expect_mtime,
	   unsigned int *count_out, size_t *payload_out)
{
  unsigned int version, payload, count, sum, src;
  long mtime;

  if (get32 (buf + 0) != PC_MAGIC)
    return HDR_CORRUPT;

  /* The schema check is the shared one: a cache written by a build with
     a different record layout is never reinterpreted.  It is that
     build's, though, not damage, so it is left for it. */
  version = get32 (buf + 4);
  if (sugg_db_check (SUGG_DB_MAGIC, version) != SUGG_DB_COMPAT_OK)
    return HDR_FOREIGN;

  if ((int) get32 (buf + 8) != kind)
    return HDR_CORRUPT;

  count = get32 (buf + 12);
  payload = get32 (buf + 16);
  if (count > SUGG_PCACHE_MAX_RECORDS)
    return HDR_CORRUPT;
  if ((size_t) payload + PC_HEADER_LEN != len)
    return HDR_CORRUPT;		/* truncated or trailing junk */

  sum = get32 (buf + 20);
  if (checksum (buf + PC_HEADER_LEN, payload) != sum)
    return HDR_CORRUPT;

  /* Source identity: a command list built from one $PATH does not
     describe another, however intact the file is. */
  src = get32 (buf + 24);
  if (expect_source != 0 && src != expect_source)
    return HDR_FOREIGN;

  /* Modification time: the underlying thing changed, so what was
     derived from it is assumed to have changed too. */
  mtime = get64 (buf + 28);
  if (expect_mtime != 0 && mtime != expect_mtime)
    return HDR_FOREIGN;

  *count_out = count;
  *payload_out = payload;
  return HDR_OK;
}

int
sugg_pcache_validate (int kind, const char *scope, unsigned int expect_source,
		      long expect_mtime)
{
  unsigned char *buf;
  char *path;
  size_t len, payload;
  unsigned int count;
  int r;

  if (pc_up == 0 || pc_enabled == 0)
    return SUGG_PCACHE_DISABLED;
  path = shard_path (kind, scope, "");
  if (path == 0)
    return SUGG_PCACHE_ERR;
  if (dir_safe () == 0)
    {
      xfree (path);
      return SUGG_PCACHE_MISSING;
    }

  buf = read_file (path, &len);
  xfree (path);
  if (buf == 0)
    return SUGG_PCACHE_MISSING;

  r = header_ok (buf, len, kind, expect_source, expect_mtime, &count, &payload)
      == HDR_OK ? SUGG_PCACHE_OK : SUGG_PCACHE_STALE;
  xfree (buf);
  return r;
}

int
sugg_pcache_read (int kind, const char *scope, sugg_entry_t **items_out,
		  int *count_out, unsigned int expect_source, long expect_mtime)
{
  unsigned char *buf;
  const unsigned char *p, *end;
  char *path;
  sugg_entry_t *v;
  size_t len, payload;
  unsigned int count;
  unsigned int i, got = 0;
  int h, bad = 0;

  if (items_out)
    *items_out = (sugg_entry_t *) 0;
  if (count_out)
    *count_out = 0;

  if (pc_up == 0 || pc_enabled == 0)
    return SUGG_PCACHE_DISABLED;
  if (items_out == 0 || count_out == 0)
    return SUGG_PCACHE_ERR;

  path = shard_path (kind, scope, "");
  if (path == 0)
    return SUGG_PCACHE_ERR;

  buf = (dir_safe () ? read_file (path, &len) : (unsigned char *) 0);
  if (buf == 0)
    {
      xfree (path);
      stats.load_misses++;
      return SUGG_PCACHE_MISSING;
    }

  h = header_ok (buf, len, kind, expect_source, expect_mtime, &count,
		 &payload);
  if (h != HDR_OK)
    {
      /* A corrupt shard is deleted on the way past: it will fail every
	 time, and leaving it costs a read and a checksum on every start
	 until something else removes it.  A foreign one is left - see
	 HDR_FOREIGN - and the next write for this key replaces it. */
      if (h == HDR_CORRUPT)
	unlink (path);
      xfree (path);
      xfree (buf);
      stats.load_stale++;
      return SUGG_PCACHE_STALE;
    }

  v = (sugg_entry_t *) xmalloc ((count ? count : 1) * sizeof (sugg_entry_t));
  p = buf + PC_HEADER_LEN;
  end = p + payload;

  for (i = 0; i < count; i++)
    {
      unsigned int meta;
      int prio, ekind, eorigin;
      size_t nl, dl, pl;
      char nbuf[PC_MAX_STRING], dbuf[PC_MAX_STRING], pbuf[PC_MAX_STRING];

      /* Every field is bounds-checked against the payload end before it
	 is read.  The checksum already says the bytes are the ones that
	 were written, but a length field is still just a number, and a
	 record that claims to run past the end must stop the load
	 rather than read off the buffer.

	 Anything the writer would not have produced - a record that
	 overruns, a field too long, a control byte - refuses the whole
	 shard.  Stopping at it and returning what came before, which is
	 what this used to do, was a silent partial load. */
      if ((size_t) (end - p) < 14)
	{
	  bad = 1;
	  break;
	}
      ekind = *p++;
      eorigin = *p++;
      meta = get32 (p); p += 4;
      prio = (int) get32 (p); p += 4;
      nl = (size_t) p[0] | ((size_t) p[1] << 8); p += 2;
      dl = (size_t) p[0] | ((size_t) p[1] << 8); p += 2;
      pl = (size_t) p[0] | ((size_t) p[1] << 8); p += 2;

      if (nl >= PC_MAX_STRING || dl >= PC_MAX_STRING || pl >= PC_MAX_STRING
	  || (size_t) (end - p) < nl + dl + pl)
	{
	  bad = 1;
	  break;
	}

      memcpy (nbuf, p, nl); nbuf[nl] = '\0'; p += nl;
      memcpy (dbuf, p, dl); dbuf[dl] = '\0'; p += dl;
      memcpy (pbuf, p, pl); pbuf[pl] = '\0'; p += pl;

      /* A NUL inside a field would cut it short without a trace. */
      if (strlen (nbuf) != nl || strlen (dbuf) != dl || strlen (pbuf) != pl
	  || field_ok (nbuf) == 0 || field_ok (dbuf) == 0
	  || field_ok (pbuf) == 0)
	{
	  bad = 1;
	  break;
	}

      sugg_entry_init (&v[got]);
      if (sugg_entry_set (&v[got], ekind, eorigin, pl ? pbuf : 0, nbuf,
			  dl ? dbuf : 0) != 0)
	{
	  bad = 1;
	  break;
	}
      v[got].meta = meta;
      v[got].priority = prio;
      got++;
    }
  xfree (buf);

  if (bad || p != end)
    {
      sugg_pcache_free_items (v, (int) got);
      unlink (path);
      xfree (path);
      stats.load_stale++;
      return SUGG_PCACHE_STALE;
    }
  xfree (path);

  *items_out = v;
  *count_out = (int) got;
  stats.loads++;
  stats.records_in += got;
  return SUGG_PCACHE_OK;
}

void
sugg_pcache_free_items (sugg_entry_t *items, int count)
{
  int i;

  if (items == 0)
    return;
  for (i = 0; i < count; i++)
    sugg_entry_clear (&items[i]);
  xfree (items);
}

/* ---- invalidation -------------------------------------------------- */

int
sugg_pcache_invalidate (int kind, const char *scope)
{
  char *path;
  int r;

  if (pc_up == 0)
    return SUGG_PCACHE_DISABLED;
  path = shard_path (kind, scope, "");
  if (path == 0)
    return SUGG_PCACHE_ERR;
  r = (dir_safe () && unlink (path) == 0) ? SUGG_PCACHE_OK
					  : SUGG_PCACHE_MISSING;
  xfree (path);
  if (r == SUGG_PCACHE_OK)
    stats.invalidations++;
  return r;
}

/* Walk the cache directory and remove shards.  WANT_KEEP is the number
   of most recently modified shards to leave behind; 0 removes all.
   KIND_FILTER, when non-zero, confines the walk to shards of that kind.
   SPARE, when not NULL, names a shard that is never removed - the one
   just written, which a clock with whole-second resolution can make
   look no newer than the rest.  Returns how many were removed.

   Only names this layer writes are considered, and temporaries left by
   killed writers are removed once they are clearly abandoned: anything
   else in the directory is not this layer's to delete.

   This is the one operation here that touches every file, and it is
   confined to explicit resets and to the bound check after a write -
   never to a read, and never to anything on the keystroke path. */
static int
sweep (int want_keep, int kind_filter, const char *spare)
{
  DIR *d;
  struct dirent *de;
  char **name = 0;
  long *mtime = 0;
  long now;
  int n = 0, cap = 0, i, j, removed = 0, spared = 0;
  char path[4096];
  struct stat st;

  if (cache_dir == 0 || dir_safe () == 0)
    return 0;
  d = opendir (cache_dir);
  if (d == 0)
    return 0;

  now = (long) time ((time_t *) 0);
  while ((de = readdir (d)) != 0)
    {
      if (join_path (path, sizeof (path), cache_dir, de->d_name) == 0)
	continue;
      if (temp_name_ok (de->d_name))
	{
	  if (lstat (path, &st) == 0 && S_ISREG (st.st_mode)
	      && now - (long) st.st_mtime > PC_STALE_TEMP_SECS)
	    unlink (path);
	  continue;
	}
      if (shard_name_ok (de->d_name, kind_filter) == 0)
	continue;
      if (spare && strcmp (de->d_name, spare) == 0)
	{
	  spared = 1;
	  continue;
	}
      if (lstat (path, &st) != 0 || S_ISREG (st.st_mode) == 0)
	continue;
      if (n == cap)
	{
	  cap = cap ? cap * 2 : 64;
	  name = (char **) xrealloc (name, (size_t) cap * sizeof (char *));
	  mtime = (long *) xrealloc (mtime, (size_t) cap * sizeof (long));
	}
      name[n] = (char *) xmalloc (strlen (de->d_name) + 1);
      strcpy (name[n], de->d_name);
      mtime[n] = (long) st.st_mtime;
      n++;
    }
  closedir (d);

  /* Oldest first, so the ones to drop are at the front.  Insertion sort
     because this runs at most once per write on a directory bounded by
     SUGG_PCACHE_MAX_SHARDS, where anything cleverer would be more code
     for no measurable gain. */
  for (i = 1; i < n; i++)
    {
      char *tn = name[i];
      long tm = mtime[i];

      for (j = i - 1; j >= 0 && mtime[j] > tm; j--)
	{
	  name[j + 1] = name[j];
	  mtime[j + 1] = mtime[j];
	}
      name[j + 1] = tn;
      mtime[j + 1] = tm;
    }

  /* The spared shard is one of those kept. */
  if (spared && want_keep > 0)
    want_keep--;
  for (i = 0; i < n - want_keep; i++)
    {
      if (join_path (path, sizeof (path), cache_dir, name[i]) == 0)
	continue;
      if (unlink (path) == 0)
	removed++;
    }
  for (i = 0; i < n; i++)
    xfree (name[i]);
  xfree (name);
  xfree (mtime);
  return removed;
}

int
sugg_pcache_invalidate_all (void)
{
  int removed;

  if (pc_up == 0)
    return SUGG_PCACHE_DISABLED;
  removed = sweep (0, 0, (const char *) 0);
  stats.invalidations += (unsigned long) removed;
  return SUGG_PCACHE_OK;
}

/* ---- lazy loading into the databases ------------------------------ */

/* The scope a command shard is stored under: one per $PATH, so two
   shells with different $PATHs each keep their own instead of taking
   turns to overwrite a single shard.  PATH_ID 0, "no identity", keeps
   the unscoped name. */
static const char *
command_scope (unsigned int path_id, char *buf)
{
  if (path_id == 0)
    return (const char *) 0;
  sprintf (buf, "path-%08x", path_id);
  return buf;
}

int
sugg_pcache_load_commands (unsigned int path_id)
{
  sugg_entry_t *items;
  char sbuf[32];
  int count, i, added = 0, r;

  if (sugg_cmddb_ready () == 0)
    return SUGG_PCACHE_DISABLED;

  r = sugg_pcache_read (SUGG_KIND_COMMAND, command_scope (path_id, sbuf),
			&items, &count, path_id, 0);
  if (r != SUGG_PCACHE_OK)
    return r;

  for (i = 0; i < count; i++)
    if (sugg_cmddb_add (items[i].name, items[i].desc, (int) items[i].origin,
			items[i].priority) == SUGG_STORE_OK)
      added++;
  sugg_pcache_free_items (items, count);
  return added;
}

/* Collect a database's contents so it can be written out in one go. */
typedef struct collect
  {
    sugg_entry_t *v;
    int n, cap;
  }
collect_t;

static int
collect_cb (const sugg_entry_t *e, void *arg)
{
  collect_t *c = (collect_t *) arg;

  if (c->n == c->cap)
    {
      c->cap = c->cap ? c->cap * 2 : 128;
      c->v = (sugg_entry_t *) xrealloc (c->v,
					(size_t) c->cap * sizeof (sugg_entry_t));
    }
  sugg_entry_init (&c->v[c->n]);
  if (sugg_entry_copy (&c->v[c->n], e) == 0)
    c->n++;
  return 0;
}

static void
collect_free (collect_t *c)
{
  int i;

  for (i = 0; i < c->n; i++)
    sugg_entry_clear (&c->v[i]);
  xfree (c->v);
}

/* Keep the shard count inside its bound.  Done after a successful
   write of (KIND, SCOPE), which is never itself the one removed, so the
   bound holds however the cache is driven.  Shards of KIND_LIMITED are
   further held to LIMIT of their own. */
static void
enforce_shard_bound (int kind, const char *scope, int kind_limited, int limit)
{
  char spare[SUGG_PCACHE_MAX_SCOPE + 32];
  int removed;

  sprintf (spare, "%d-%s", kind, (scope && *scope) ? scope : "_");
  removed = sweep (SUGG_PCACHE_MAX_SHARDS, 0, spare);
  if (kind_limited)
    removed += sweep (limit, kind_limited, spare);
  if (removed > 0)
    stats.pruned += (unsigned long) removed;
}

int
sugg_pcache_save_commands (unsigned int path_id)
{
  collect_t c;
  char sbuf[32];
  const char *scope = command_scope (path_id, sbuf);
  int r;

  if (sugg_cmddb_ready () == 0)
    return SUGG_PCACHE_DISABLED;
  c.v = 0; c.n = c.cap = 0;
  sugg_cmddb_walk (collect_cb, &c);
  r = sugg_pcache_write (SUGG_KIND_COMMAND, scope, c.v, c.n, path_id, 0);
  collect_free (&c);
  if (r == SUGG_PCACHE_OK)
    enforce_shard_bound (SUGG_KIND_COMMAND, scope, SUGG_KIND_COMMAND,
			 SUGG_PCACHE_MAX_COMMAND_SHARDS);
  return r;
}

int
sugg_pcache_load_options (const char *cmd, long cmd_mtime)
{
  sugg_entry_t *items;
  int count, i, added = 0, r;

  if (cmd == 0 || *cmd == '\0')
    return SUGG_PCACHE_ERR;
  if (sugg_optdb_ready () == 0)
    return SUGG_PCACHE_DISABLED;

  r = sugg_pcache_read (SUGG_KIND_OPTION, cmd, &items, &count, 0, cmd_mtime);
  if (r != SUGG_PCACHE_OK)
    return r;

  for (i = 0; i < count; i++)
    if (sugg_optdb_add (cmd, items[i].name, items[i].desc, items[i].meta,
			items[i].priority) == SUGG_STORE_OK)
      added++;
  sugg_pcache_free_items (items, count);
  return added;
}

int
sugg_pcache_save_options (const char *cmd, long cmd_mtime)
{
  collect_t c;
  int r;

  if (cmd == 0 || *cmd == '\0')
    return SUGG_PCACHE_ERR;
  if (sugg_optdb_ready () == 0)
    return SUGG_PCACHE_DISABLED;
  c.v = 0; c.n = c.cap = 0;
  sugg_optdb_walk_command (cmd, collect_cb, &c);
  r = sugg_pcache_write (SUGG_KIND_OPTION, cmd, c.v, c.n, 0, cmd_mtime);
  collect_free (&c);
  if (r == SUGG_PCACHE_OK)
    enforce_shard_bound (SUGG_KIND_OPTION, cmd, 0, 0);
  return r;
}

/* ---- lifecycle ----------------------------------------------------- */

/* Work out where the cache lives without touching the filesystem.
   $XDG_CACHE_HOME if set, otherwise $HOME/.cache; no location means the
   layer stays off rather than guessing at /tmp, which would be a
   surprising place to leave a user's data. */
static char *
default_dir (void)
{
  const char *base;
  const char *sub = "/bash-intellisense";
  char *p;
  int xdg;

  base = getenv ("XDG_CACHE_HOME");
  xdg = (base != 0 && *base == '/');
  if (xdg == 0)
    {
      base = getenv ("HOME");
      if (base == 0 || *base != '/')
	return (char *) 0;
    }

  p = (char *) xmalloc (strlen (base) + 8 + strlen (sub) + 1);
  if (xdg)
    sprintf (p, "%s%s", base, sub);
  else
    sprintf (p, "%s/.cache%s", base, sub);
  return p;
}

int
sugg_pcache_init (const char *dir)
{
  sugg_pcache_shutdown ();

  if (dir && *dir)
    {
      cache_dir = (char *) xmalloc (strlen (dir) + 1);
      strcpy (cache_dir, dir);
    }
  else
    cache_dir = default_dir ();

  if (cache_dir == 0)
    return -1;

  memset (&stats, 0, sizeof (stats));
  pc_up = 1;
  pc_enabled = 1;
  return 0;
}

void
sugg_pcache_shutdown (void)
{
  xfree (cache_dir);
  cache_dir = (char *) 0;
  pc_up = 0;
  pc_enabled = 0;
}

int
sugg_pcache_ready (void)
{
  return pc_up && pc_enabled;
}

const char *
sugg_pcache_dir (void)
{
  return cache_dir;
}

void
sugg_pcache_set_enabled (int on)
{
  pc_enabled = on ? 1 : 0;
}

void
sugg_pcache_stats (sugg_pcache_stats_t *out)
{
  if (out == 0)
    return;
  *out = stats;
}

void
sugg_pcache_reset_stats (void)
{
  memset (&stats, 0, sizeof (stats));
}
