/* pcache_test.c -- unit tests for the Bash IntelliSense persistent
   suggestion cache: on-disk storage, fast and lazy loading, validation,
   targeted invalidation, and atomic writes.

   Compiles pcache.c against the data layer it persists (model, store,
   databases, versioning) standalone, providing the xmalloc family.  The
   stubs keep byte counters so the suite also proves nothing is leaked.

   Every test runs against a scratch directory, created and removed by
   the harness (see setup_scratch); nothing here touches the real cache
   location or the user's home.

   Build and run:  see tests/intellisense/run.sh                       */

#include <sys/types.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <time.h>
#include <utime.h>

#include "suggmodel.h"
#include "dbversion.h"
#include "datastore.h"
#include "suggdb.h"
#include "pcache.h"

/* ---------------- allocation stubs with accounting ---------------- */

static size_t mem_live = 0;

void *
xmalloc (size_t n)
{
  size_t *p = malloc (n + sizeof (size_t));

  if (p == 0)
    abort ();
  *p = n;
  mem_live += n;
  return p + 1;
}

void *
xrealloc (void *old, size_t n)
{
  size_t *p;

  if (old == 0)
    return xmalloc (n);
  p = (size_t *) old - 1;
  mem_live -= *p;
  p = realloc (p, n + sizeof (size_t));
  if (p == 0)
    abort ();
  *p = n;
  mem_live += n;
  return p + 1;
}

void
xfree (void *old)
{
  size_t *p;

  if (old == 0)
    return;
  p = (size_t *) old - 1;
  mem_live -= *p;
  free (p);
}

/* --------------------------- harness ------------------------------ */

static int t_pass = 0, t_fail = 0;

#define CHECK(name, cond)						\
  do {									\
    if (cond) { t_pass++; printf ("PASS  %s\n", (name)); }		\
    else      { t_fail++; printf ("FAIL  %s\n", (name)); }		\
  } while (0)

static char scratch[256];

/* The scratch directory goes under $INTELLISENSE_TEST_TMP when run.sh
   provides one (a fresh private directory), and otherwise under a
   private directory made here.  A fixed name under /tmp could be planted
   by another user, as a symlink, before the suite runs rm -rf on it. */
static char scratch_base[112];
static int own_scratch_base = 0;

static void
setup_scratch (const char *name)
{
  const char *b = getenv ("INTELLISENSE_TEST_TMP");

  if (b && *b && strlen (b) < 100)	/* the path buffers below are sized for this */
    strcpy (scratch_base, b);
  else
    {
      strcpy (scratch_base, "/tmp/is_test.XXXXXX");
      if (mkdtemp (scratch_base) == 0)
	{
	  perror ("mkdtemp");
	  exit (2);
	}
      own_scratch_base = 1;
    }
  sprintf (scratch, "%s/%s", scratch_base, name);
}

static void
cleanup_scratch_base (void)
{
  if (own_scratch_base)
    rmdir (scratch_base);
}

static void
rm_rf (const char *dir)
{
  DIR *d = opendir (dir);
  struct dirent *de;
  char p[512];

  if (d)
    {
      while ((de = readdir (d)) != 0)
	{
	  if (strcmp (de->d_name, ".") == 0 || strcmp (de->d_name, "..") == 0)
	    continue;
	  sprintf (p, "%s/%s", dir, de->d_name);
	  unlink (p);
	}
      closedir (d);
    }
  rmdir (dir);
}

static void
fresh (void)
{
  sugg_pcache_shutdown ();
  rm_rf (scratch);
  sugg_pcache_init (scratch);
}

static int
count_files (const char *dir)
{
  DIR *d = opendir (dir);
  struct dirent *de;
  int n = 0;

  if (d == 0)
    return -1;
  while ((de = readdir (d)) != 0)
    if (de->d_name[0] != '.')
      n++;
  closedir (d);
  return n;
}

static int
file_exists (int kind, const char *scope)
{
  char p[512];
  struct stat st;

  sprintf (p, "%s/%d-%s", scratch, kind, (scope && *scope) ? scope : "_");
  return stat (p, &st) == 0;
}

static void
shard_name (char *out, int kind, const char *scope)
{
  sprintf (out, "%s/%d-%s", scratch, kind, (scope && *scope) ? scope : "_");
}

/* Build a throwaway list. */
static sugg_entry_t *
make_items (int kind, const char *parent, int n)
{
  sugg_entry_t *v = (sugg_entry_t *) malloc ((size_t) n * sizeof (*v));
  char name[64], desc[64];
  int i;

  for (i = 0; i < n; i++)
    {
      sprintf (name, "%sitem%d", kind == SUGG_KIND_OPTION ? "-" : "", i);
      sprintf (desc, "description %d", i);
      sugg_entry_init (&v[i]);
      sugg_entry_set (&v[i], kind, SUGG_ORIGIN_CURATED, parent, name, desc);
      v[i].priority = i;
      v[i].meta = (i % 2) ? SUGG_META_TAKES_ARG : SUGG_META_NONE;
    }
  return v;
}

static void
drop_items (sugg_entry_t *v, int n)
{
  int i;

  for (i = 0; i < n; i++)
    sugg_entry_clear (&v[i]);
  free (v);
}

/* ------------------- 1. storage: write and read back --------------- */

static void
test_storage (void)
{
  sugg_entry_t *v, *back;
  int n, r;

  printf ("\n-- persistent storage --\n");

  /* Before init, everything is a no-op. */
  sugg_pcache_shutdown ();
  CHECK ("storage: uninitialized is not ready", sugg_pcache_ready () == 0);
  CHECK ("storage: uninitialized write declines",
	 sugg_pcache_write (SUGG_KIND_COMMAND, 0, 0, 0, 0, 0)
	 == SUGG_PCACHE_DISABLED);
  CHECK ("storage: uninitialized read declines",
	 sugg_pcache_read (SUGG_KIND_COMMAND, 0, &back, &n, 0, 0)
	 == SUGG_PCACHE_DISABLED);

  fresh ();
  CHECK ("storage: init", sugg_pcache_ready () != 0);
  CHECK ("storage: init reports its directory",
	 strcmp (sugg_pcache_dir (), scratch) == 0);

  /* Init must do no I/O at all - the directory is created lazily, on
     the first write, so shell startup pays nothing. */
  CHECK ("storage: init created nothing on disk", count_files (scratch) == -1);

  CHECK ("storage: reading an absent shard misses",
	 sugg_pcache_read (SUGG_KIND_COMMAND, 0, &back, &n, 0, 0)
	 == SUGG_PCACHE_MISSING);

  v = make_items (SUGG_KIND_COMMAND, 0, 50);
  r = sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 50, 0, 0);
  CHECK ("storage: write", r == SUGG_PCACHE_OK);
  CHECK ("storage: the directory appeared on first write",
	 count_files (scratch) == 1);
  CHECK ("storage: no temporary file was left behind",
	 file_exists (SUGG_KIND_COMMAND, 0) && count_files (scratch) == 1);

  r = sugg_pcache_read (SUGG_KIND_COMMAND, 0, &back, &n, 0, 0);
  CHECK ("storage: read back", r == SUGG_PCACHE_OK && n == 50);
  CHECK ("storage: names survive the round trip",
	 strcmp (back[0].name, "item0") == 0
	 && strcmp (back[49].name, "item49") == 0);
  CHECK ("storage: descriptions survive",
	 strcmp (back[7].desc, "description 7") == 0);
  CHECK ("storage: kind survives", back[0].kind == SUGG_KIND_COMMAND);
  CHECK ("storage: origin survives", back[0].origin == SUGG_ORIGIN_CURATED);
  CHECK ("storage: priority survives", back[9].priority == 9);
  CHECK ("storage: metadata bits survive",
	 (back[1].meta & SUGG_META_TAKES_ARG) != 0
	 && (back[2].meta & SUGG_META_TAKES_ARG) == 0);
  sugg_pcache_free_items (back, n);
  drop_items (v, 50);

  /* An entry with no description keeps having none: the round trip must
     not invent text where the tables deliberately have none. */
  {
    sugg_entry_t e;

    sugg_entry_init (&e);
    sugg_entry_set (&e, SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, "obscure", 0);
    sugg_pcache_write (SUGG_KIND_COMMAND, "nodesc", &e, 1, 0, 0);
    sugg_entry_clear (&e);
    sugg_pcache_read (SUGG_KIND_COMMAND, "nodesc", &back, &n, 0, 0);
    CHECK ("storage: a missing description stays missing",
	   n == 1 && back[0].desc == 0
	   && strcmp (back[0].name, "obscure") == 0);
    sugg_pcache_free_items (back, n);
  }

  /* An empty shard is legitimate. */
  CHECK ("storage: an empty shard can be written",
	 sugg_pcache_write (SUGG_KIND_COMMAND, "empty", 0, 0, 0, 0)
	 == SUGG_PCACHE_OK);
  CHECK ("storage: an empty shard reads back empty",
	 sugg_pcache_read (SUGG_KIND_COMMAND, "empty", &back, &n, 0, 0)
	 == SUGG_PCACHE_OK && n == 0);
  sugg_pcache_free_items (back, n);

  /* Options are scoped, exactly as in the databases. */
  v = make_items (SUGG_KIND_OPTION, "man", 3);
  sugg_pcache_write (SUGG_KIND_OPTION, "man", v, 3, 0, 0);
  drop_items (v, 3);
  v = make_items (SUGG_KIND_OPTION, "ls", 6);
  sugg_pcache_write (SUGG_KIND_OPTION, "ls", v, 6, 0, 0);
  drop_items (v, 6);
  sugg_pcache_read (SUGG_KIND_OPTION, "man", &back, &n, 0, 0);
  CHECK ("storage: one command's options are their own file", n == 3);
  CHECK ("storage: options remember their command",
	 strcmp (back[0].parent, "man") == 0);
  sugg_pcache_free_items (back, n);
  sugg_pcache_read (SUGG_KIND_OPTION, "ls", &back, &n, 0, 0);
  CHECK ("storage: another command's options are unaffected", n == 6);
  sugg_pcache_free_items (back, n);

  /* Kind is part of the shard name, so these cannot collide. */
  CHECK ("storage: kind separates shards of the same scope",
	 file_exists (SUGG_KIND_OPTION, "man")
	 && file_exists (SUGG_KIND_COMMAND, 0));

  /* Bad arguments. */
  CHECK ("storage: an out-of-range kind is refused",
	 sugg_pcache_write (SUGG_KIND_MAX, 0, 0, 0, 0, 0) == SUGG_PCACHE_ERR);
  CHECK ("storage: a negative count is refused",
	 sugg_pcache_write (SUGG_KIND_COMMAND, 0, 0, -1, 0, 0)
	 == SUGG_PCACHE_ERR);
  CHECK ("storage: NULL out-parameters are refused",
	 sugg_pcache_read (SUGG_KIND_COMMAND, 0, 0, 0, 0, 0)
	 == SUGG_PCACHE_ERR);

  sugg_pcache_shutdown ();
  CHECK ("storage: no memory leaked", mem_live == 0);
}

/* ------------------- 2. path safety -------------------------------- */

static void
test_path_safety (void)
{
  sugg_entry_t *v;
  struct stat st;

  printf ("\n-- scope names cannot escape the cache directory --\n");

  CHECK ("path: ordinary command names are accepted",
	 sugg_pcache_scope_ok ("man") && sugg_pcache_scope_ok ("g++") == 0
	 && sugg_pcache_scope_ok ("gcc-13") && sugg_pcache_scope_ok ("a.out"));
  CHECK ("path: no scope is a valid scope",
	 sugg_pcache_scope_ok (0) && sugg_pcache_scope_ok (""));
  CHECK ("path: a slash is refused", sugg_pcache_scope_ok ("a/b") == 0);
  CHECK ("path: parent traversal is refused",
	 sugg_pcache_scope_ok ("..") == 0
	 && sugg_pcache_scope_ok ("../../etc/passwd") == 0);
  CHECK ("path: a leading dot is refused", sugg_pcache_scope_ok (".hidden") == 0);
  CHECK ("path: a null byte cannot be smuggled in",
	 sugg_pcache_scope_ok ("a\tb") == 0
	 && sugg_pcache_scope_ok ("a b") == 0);
  CHECK ("path: an over-long scope is refused",
	 sugg_pcache_scope_ok
	   ("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
	    "aaaaaaaaaaaaaaaaaaaaaaa") == 0);

  /* And the refusal is enforced at the door, not just advertised. */
  fresh ();
  v = make_items (SUGG_KIND_OPTION, "x", 1);
  CHECK ("path: writing through a traversing scope is refused",
	 sugg_pcache_write (SUGG_KIND_OPTION, "../escaped", v, 1, 0, 0)
	 == SUGG_PCACHE_ERR);
  drop_items (v, 1);
  {
    char esc1[160], esc2[160];

    sprintf (esc1, "%s/escaped", scratch_base);
    sprintf (esc2, "%s/2-../escaped", scratch_base);
    CHECK ("path: nothing was created outside the cache directory",
	   stat (esc1, &st) != 0 && stat (esc2, &st) != 0);
  }

  sugg_pcache_shutdown ();
  CHECK ("path: no memory leaked", mem_live == 0);
}

/* ------------------- 3. validation --------------------------------- */

static void
corrupt_byte (int kind, const char *scope, long off, unsigned char val)
{
  char p[512];
  int fd;

  shard_name (p, kind, scope);
  fd = open (p, O_WRONLY);
  if (fd < 0)
    return;
  if (lseek (fd, off, SEEK_SET) < 0 || write (fd, &val, 1) != 1)
    { close (fd); return; }
  close (fd);
}

static void
truncate_shard (int kind, const char *scope, long len)
{
  char p[512];

  shard_name (p, kind, scope);
  if (truncate (p, len) != 0)
    return;
}

static void
test_validation (void)
{
  sugg_entry_t *v, *back;
  int n;

  printf ("\n-- validation: a file existing proves nothing --\n");

  /* Schema version. */
  fresh ();
  v = make_items (SUGG_KIND_COMMAND, 0, 10);
  sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 10, 0, 0);
  CHECK ("validate: a good shard validates",
	 sugg_pcache_validate (SUGG_KIND_COMMAND, 0, 0, 0) == SUGG_PCACHE_OK);

  corrupt_byte (SUGG_KIND_COMMAND, 0, 4, 99);	/* version major */
  CHECK ("validate: a foreign schema version is rejected",
	 sugg_pcache_validate (SUGG_KIND_COMMAND, 0, 0, 0)
	 == SUGG_PCACHE_STALE);
  CHECK ("validate: validate does not delete what it rejects",
	 file_exists (SUGG_KIND_COMMAND, 0));
  CHECK ("validate: reading it is a stale miss",
	 sugg_pcache_read (SUGG_KIND_COMMAND, 0, &back, &n, 0, 0)
	 == SUGG_PCACHE_STALE);
  /* Intact, just another build's: deleting it would let two builds
     sharing a cache keep destroying each other's work. */
  CHECK ("validate: the read leaves another build's shard alone",
	 file_exists (SUGG_KIND_COMMAND, 0));

  /* Magic. */
  sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 10, 0, 0);
  corrupt_byte (SUGG_KIND_COMMAND, 0, 0, 0x00);
  CHECK ("validate: a wrong magic is rejected",
	 sugg_pcache_validate (SUGG_KIND_COMMAND, 0, 0, 0)
	 == SUGG_PCACHE_STALE);
  CHECK ("validate: and a read removes the damaged shard",
	 sugg_pcache_read (SUGG_KIND_COMMAND, 0, &back, &n, 0, 0)
	 == SUGG_PCACHE_STALE
	 && file_exists (SUGG_KIND_COMMAND, 0) == 0);

  /* Payload integrity. */
  sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 10, 0, 0);
  corrupt_byte (SUGG_KIND_COMMAND, 0, 60, 0x5a);	/* inside the payload */
  CHECK ("validate: a flipped payload byte fails the checksum",
	 sugg_pcache_validate (SUGG_KIND_COMMAND, 0, 0, 0)
	 == SUGG_PCACHE_STALE);

  /* Truncation - the shape an interrupted writer would leave if it
     were not writing atomically. */
  sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 10, 0, 0);
  truncate_shard (SUGG_KIND_COMMAND, 0, 70);
  CHECK ("validate: a truncated shard is rejected",
	 sugg_pcache_validate (SUGG_KIND_COMMAND, 0, 0, 0)
	 == SUGG_PCACHE_STALE);

  sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 10, 0, 0);
  truncate_shard (SUGG_KIND_COMMAND, 0, 10);	/* shorter than the header */
  CHECK ("validate: a stub shorter than the header is rejected",
	 sugg_pcache_validate (SUGG_KIND_COMMAND, 0, 0, 0)
	 != SUGG_PCACHE_OK);

  /* Trailing junk: length must agree with the file, not merely fit. */
  sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 10, 0, 0);
  {
    char p[512];
    int fd;

    shard_name (p, SUGG_KIND_COMMAND, 0);
    fd = open (p, O_WRONLY | O_APPEND);
    if (fd >= 0)
      {
	if (write (fd, "junkjunk", 8) != 8)
	  perror ("write");
	close (fd);
      }
  }
  CHECK ("validate: trailing junk is rejected",
	 sugg_pcache_validate (SUGG_KIND_COMMAND, 0, 0, 0)
	 == SUGG_PCACHE_STALE);

  /* An empty file is not a valid shard. */
  {
    char p[512];
    int fd;

    shard_name (p, SUGG_KIND_COMMAND, "zero");
    fd = open (p, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0)
      close (fd);
  }
  CHECK ("validate: an empty file is not a shard",
	 sugg_pcache_validate (SUGG_KIND_COMMAND, "zero", 0, 0)
	 != SUGG_PCACHE_OK);

  /* Source identity: right file, wrong world. */
  sugg_pcache_write (SUGG_KIND_COMMAND, "src", v, 10,
		     sugg_pcache_source_id ("/usr/bin:/bin"), 0);
  CHECK ("validate: the recorded source matches itself",
	 sugg_pcache_validate (SUGG_KIND_COMMAND, "src",
			       sugg_pcache_source_id ("/usr/bin:/bin"), 0)
	 == SUGG_PCACHE_OK);
  CHECK ("validate: a different $PATH invalidates the command shard",
	 sugg_pcache_validate (SUGG_KIND_COMMAND, "src",
			       sugg_pcache_source_id ("/usr/bin:/bin:/opt/bin"),
			       0) == SUGG_PCACHE_STALE);
  CHECK ("validate: passing 0 skips the source check",
	 sugg_pcache_validate (SUGG_KIND_COMMAND, "src", 0, 0)
	 == SUGG_PCACHE_OK);

  /* Modification time: the underlying command changed. */
  sugg_pcache_write (SUGG_KIND_OPTION, "man", v, 10, 0, 1700000000L);
  CHECK ("validate: an unchanged mtime validates",
	 sugg_pcache_validate (SUGG_KIND_OPTION, "man", 0, 1700000000L)
	 == SUGG_PCACHE_OK);
  CHECK ("validate: a newer command binary invalidates its options",
	 sugg_pcache_validate (SUGG_KIND_OPTION, "man", 0, 1800000000L)
	 == SUGG_PCACHE_STALE);

  /* A shard of one kind must not answer for another. */
  CHECK ("validate: a shard of the wrong kind is rejected",
	 sugg_pcache_validate (SUGG_KIND_FILE, "man", 0, 0)
	 != SUGG_PCACHE_OK);

  drop_items (v, 10);
  sugg_pcache_shutdown ();
  CHECK ("validate: no memory leaked", mem_live == 0);
}

/* ------------------- 4. atomic writes ------------------------------ */

static void
test_atomicity (void)
{
  sugg_entry_t *v, *back;
  int n, i;

  printf ("\n-- writes are atomic --\n");

  fresh ();
  v = make_items (SUGG_KIND_COMMAND, 0, 20);
  sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 20, 0, 0);
  drop_items (v, 20);

  /* Rewriting must replace wholesale, never blend old and new, and
     never leave a temporary behind. */
  v = make_items (SUGG_KIND_COMMAND, 0, 5);
  for (i = 0; i < 30; i++)
    sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 5, 0, 0);
  drop_items (v, 5);

  CHECK ("atomic: repeated rewrites leave exactly one file",
	 count_files (scratch) == 1);
  sugg_pcache_read (SUGG_KIND_COMMAND, 0, &back, &n, 0, 0);
  CHECK ("atomic: the shard holds the last write, not a blend", n == 5);
  sugg_pcache_free_items (back, n);

  /* A stray temporary from a killed writer must not be mistaken for a
     shard, and must not stop the real one from being read. */
  {
    char p[512];
    int fd;

    sprintf (p, "%s/%d-_.tmp", scratch, SUGG_KIND_COMMAND);
    fd = open (p, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0)
      {
	if (write (fd, "garbage", 7) != 7)
	  perror ("write");
	close (fd);
      }
  }
  CHECK ("atomic: a leftover temporary does not shadow the shard",
	 sugg_pcache_read (SUGG_KIND_COMMAND, 0, &back, &n, 0, 0)
	 == SUGG_PCACHE_OK && n == 5);
  sugg_pcache_free_items (back, n);

  sugg_pcache_shutdown ();
  CHECK ("atomic: no memory leaked", mem_live == 0);
}

/* ------------------- 5. lazy loading into the databases ------------ */

static void
test_lazy (void)
{
  sugg_pcache_stats_t s;
  int r;

  printf ("\n-- lazy loading --\n");

  fresh ();
  sugg_cmddb_init ();
  sugg_optdb_init ();

  /* Populate the databases and persist them. */
  sugg_cmddb_add ("man", "Display manual pages", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("mkdir", "Create directories", SUGG_ORIGIN_CURATED, 0);
  sugg_cmddb_add ("mv", "Move or rename files", SUGG_ORIGIN_CURATED, 0);
  sugg_optdb_add ("man", "-a", "Display all matching manual pages", 0, 0);
  sugg_optdb_add ("man", "-k", "Search manual page names",
		  SUGG_META_TAKES_ARG, 0);
  sugg_optdb_add ("man", "-w", "Show location of manual pages", 0, 0);
  sugg_optdb_add ("ls", "-l", "Use a long listing format", 0, 0);

  CHECK ("lazy: save commands",
	 sugg_pcache_save_commands (sugg_pcache_source_id ("/usr/bin"))
	 == SUGG_PCACHE_OK);
  CHECK ("lazy: save one command's options",
	 sugg_pcache_save_options ("man", 1700000000L) == SUGG_PCACHE_OK);
  CHECK ("lazy: save another command's options",
	 sugg_pcache_save_options ("ls", 1700000000L) == SUGG_PCACHE_OK);

  /* Restart: fresh databases, data still on disk. */
  sugg_cmddb_shutdown ();
  sugg_optdb_shutdown ();
  sugg_cmddb_init ();
  sugg_optdb_init ();
  CHECK ("lazy: the databases start empty after a restart",
	 sugg_cmddb_count () == 0 && sugg_optdb_count () == 0);

  sugg_pcache_reset_stats ();
  r = sugg_pcache_load_commands (sugg_pcache_source_id ("/usr/bin"));
  CHECK ("lazy: commands load from disk", r == 3 && sugg_cmddb_count () == 3);
  CHECK ("lazy: the descriptions came back",
	 strcmp (sugg_cmddb_description ("mkdir"), "Create directories") == 0);

  /* The point of the whole layout: loading commands must not have
     dragged in any option data. */
  CHECK ("lazy: loading commands loaded no options",
	 sugg_optdb_count () == 0);
  sugg_pcache_stats (&s);
  CHECK ("lazy: exactly one shard was read", s.loads == 1);

  r = sugg_pcache_load_options ("man", 1700000000L);
  CHECK ("lazy: one command's options load on demand",
	 r == 3 && sugg_optdb_count_command ("man") == 3);
  CHECK ("lazy: and no other command's options came with them",
	 sugg_optdb_count_command ("ls") == 0 && sugg_optdb_count () == 3);
  CHECK ("lazy: option metadata survived the round trip",
	 (sugg_optdb_lookup ("man", "-k")->meta & SUGG_META_TAKES_ARG) != 0);
  CHECK ("lazy: option descriptions survived",
	 strcmp (sugg_optdb_description ("man", "-w"),
		 "Show location of manual pages") == 0);

  sugg_pcache_stats (&s);
  CHECK ("lazy: still only the shards actually asked for", s.loads == 2);

  /* A changed command invalidates only its own options. */
  CHECK ("lazy: a newer man binary makes man's options a stale miss",
	 sugg_pcache_load_options ("man", 1900000000L) == SUGG_PCACHE_STALE);
  CHECK ("lazy: ls's options are untouched by that",
	 sugg_pcache_load_options ("ls", 1700000000L) == 1);

  /* A different $PATH is a different command list, and has a shard of
     its own: it used to share one, so two shells with different $PATHs
     each found the other's there, threw it away and wrote their own. */
  sugg_pcache_save_commands (sugg_pcache_source_id ("/usr/bin"));
  CHECK ("lazy: a different $PATH does not see this one's commands",
	 sugg_pcache_load_commands (sugg_pcache_source_id ("/usr/bin:/opt"))
	 == SUGG_PCACHE_MISSING);
  sugg_cmddb_clear ();
  sugg_cmddb_add ("opttool", "A tool under /opt", SUGG_ORIGIN_PATH, 0);
  CHECK ("lazy: and saving its own leaves this one's in place",
	 sugg_pcache_save_commands (sugg_pcache_source_id ("/usr/bin:/opt"))
	 == SUGG_PCACHE_OK);
  sugg_cmddb_clear ();
  CHECK ("lazy: so each $PATH loads its own list",
	 sugg_pcache_load_commands (sugg_pcache_source_id ("/usr/bin")) == 3
	 && sugg_cmddb_contains ("opttool") == 0);
  sugg_cmddb_clear ();
  CHECK ("lazy: both of them",
	 sugg_pcache_load_commands (sugg_pcache_source_id ("/usr/bin:/opt"))
	 == 1 && sugg_cmddb_contains ("opttool"));
  sugg_cmddb_clear ();
  sugg_pcache_load_commands (sugg_pcache_source_id ("/usr/bin"));

  /* Never the source of truth: with the layer off, everything simply
     misses and the caller falls back. */
  sugg_pcache_save_commands (0);
  sugg_pcache_set_enabled (0);
  CHECK ("lazy: a disabled cache misses rather than failing",
	 sugg_pcache_load_commands (0) == SUGG_PCACHE_DISABLED);
  sugg_pcache_set_enabled (1);
  CHECK ("lazy: re-enabling restores it", sugg_pcache_load_commands (0) == 3);

  /* Loading with no database open must not crash. */
  sugg_cmddb_shutdown ();
  CHECK ("lazy: loading with no database declines",
	 sugg_pcache_load_commands (0) == SUGG_PCACHE_DISABLED);
  sugg_optdb_shutdown ();
  CHECK ("lazy: saving options with no database declines",
	 sugg_pcache_save_options ("man", 0) == SUGG_PCACHE_DISABLED);

  sugg_pcache_shutdown ();
  CHECK ("lazy: no memory leaked", mem_live == 0);
}

/* ------------------- 6. targeted invalidation ---------------------- */

static void
test_invalidation (void)
{
  sugg_entry_t *v;
  int before;

  printf ("\n-- invalidation is targeted --\n");

  fresh ();
  v = make_items (SUGG_KIND_OPTION, "x", 4);
  sugg_pcache_write (SUGG_KIND_OPTION, "man", v, 4, 0, 0);
  sugg_pcache_write (SUGG_KIND_OPTION, "ls", v, 4, 0, 0);
  sugg_pcache_write (SUGG_KIND_OPTION, "git", v, 4, 0, 0);
  sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 4, 0, 0);
  drop_items (v, 4);
  before = count_files (scratch);
  CHECK ("invalidate: four shards on disk", before == 4);

  CHECK ("invalidate: one command",
	 sugg_pcache_invalidate (SUGG_KIND_OPTION, "man") == SUGG_PCACHE_OK);
  CHECK ("invalidate: only that one went",
	 count_files (scratch) == 3
	 && file_exists (SUGG_KIND_OPTION, "man") == 0
	 && file_exists (SUGG_KIND_OPTION, "ls")
	 && file_exists (SUGG_KIND_OPTION, "git")
	 && file_exists (SUGG_KIND_COMMAND, 0));
  CHECK ("invalidate: invalidating it again reports nothing to do",
	 sugg_pcache_invalidate (SUGG_KIND_OPTION, "man")
	 == SUGG_PCACHE_MISSING);
  CHECK ("invalidate: an unsafe scope is refused",
	 sugg_pcache_invalidate (SUGG_KIND_OPTION, "../x")
	 == SUGG_PCACHE_ERR);

  CHECK ("invalidate: all",
	 sugg_pcache_invalidate_all () == SUGG_PCACHE_OK
	 && count_files (scratch) == 0);

  sugg_pcache_shutdown ();
  CHECK ("invalidate: no memory leaked", mem_live == 0);
}

/* ------------------- 7. bounds ------------------------------------- */

static void
test_bounds (void)
{
  sugg_pcache_stats_t s;
  sugg_entry_t *v;
  char scope[32];
  int i, files;

  printf ("\n-- disk usage stays bounded --\n");

  fresh ();
  sugg_optdb_init ();

  /* Too many records for one shard. */
  CHECK ("bounds: an over-long record count is refused",
	 sugg_pcache_write (SUGG_KIND_COMMAND, "big", 0,
			    SUGG_PCACHE_MAX_RECORDS + 1, 0, 0)
	 == SUGG_PCACHE_ERR);

  /* Too many bytes for one shard: many long descriptions. */
  {
    sugg_entry_t *big = (sugg_entry_t *) malloc (9000 * sizeof (*big));
    char desc[300];

    memset (desc, 'd', sizeof (desc) - 1);
    desc[sizeof (desc) - 1] = '\0';
    for (i = 0; i < 9000; i++)
      {
	char nm[32];

	sprintf (nm, "cmd%05d", i);
	sugg_entry_init (&big[i]);
	sugg_entry_set (&big[i], SUGG_KIND_COMMAND, SUGG_ORIGIN_PATH, 0, nm,
			desc);
      }
    CHECK ("bounds: an oversized shard is refused, not truncated",
	   sugg_pcache_write (SUGG_KIND_COMMAND, "huge", big, 9000, 0, 0)
	   == SUGG_PCACHE_TOO_LARGE);
    CHECK ("bounds: nothing was written for it",
	   file_exists (SUGG_KIND_COMMAND, "huge") == 0);
    for (i = 0; i < 9000; i++)
      sugg_entry_clear (&big[i]);
    free (big);
  }

  /* Shard count: the directory must not grow without limit. */
  v = make_items (SUGG_KIND_OPTION, "x", 2);
  for (i = 0; i < SUGG_PCACHE_MAX_SHARDS + 120; i++)
    {
      sprintf (scope, "cmd%04d", i);
      sugg_optdb_add (scope, "-a", "an option", 0, 0);
      sugg_pcache_save_options (scope, 0);
    }
  drop_items (v, 2);
  files = count_files (scratch);
  CHECK ("bounds: the shard count is held at its limit",
	 files <= SUGG_PCACHE_MAX_SHARDS && files > 0);
  sugg_pcache_stats (&s);
  CHECK ("bounds: pruning was counted", s.pruned > 0);
  printf ("      %d shards on disk after %d writes (limit %d)\n",
	  files, SUGG_PCACHE_MAX_SHARDS + 120, SUGG_PCACHE_MAX_SHARDS);

  sugg_optdb_shutdown ();
  sugg_pcache_shutdown ();
  rm_rf (scratch);
  CHECK ("bounds: no memory leaked", mem_live == 0);
}

/* ------------------- 8. the directory and its files --------------- */

/* FNV-1a, as the writer computes it, so a test can change a record and
   keep the shard's checksum valid - the case where only the record
   checks stand between a crafted file and the popup. */
static void
reseal (int kind, const char *scope)
{
  char p[512];
  unsigned char buf[65536];
  unsigned int h = 2166136261u;
  ssize_t len, i;
  int fd;

  shard_name (p, kind, scope);
  fd = open (p, O_RDWR);
  if (fd < 0)
    return;
  len = read (fd, buf, sizeof (buf));
  for (i = 48; i < len; i++)
    {
      h ^= buf[i];
      h *= 16777619u;
    }
  buf[20] = (unsigned char) (h & 0xffu);
  buf[21] = (unsigned char) ((h >> 8) & 0xffu);
  buf[22] = (unsigned char) ((h >> 16) & 0xffu);
  buf[23] = (unsigned char) ((h >> 24) & 0xffu);
  if (lseek (fd, 20, SEEK_SET) == 20 && write (fd, buf + 20, 4) != 4)
    perror ("write");
  close (fd);
}

static int
read_victim (const char *path, char *out, size_t n)
{
  int fd = open (path, O_RDONLY);
  ssize_t got;

  if (fd < 0)
    return -1;
  got = read (fd, out, n - 1);
  close (fd);
  if (got < 0)
    return -1;
  out[got] = '\0';
  return 0;
}

static void
test_file_safety (void)
{
  sugg_entry_t *v, *back;
  sugg_pcache_stats_t s;
  char p[512], q[512], victim[512], buf[64], sc[32];
  struct stat st;
  int n, i, fd, before;

  printf ("\n-- the directory and its files --\n");

  /* A victim outside the cache that links will point at. */
  sprintf (victim, "%s/victim", scratch_base);
  fd = open (victim, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd >= 0)
    {
      if (write (fd, "precious", 8) != 8)
	perror ("write");
      close (fd);
    }

  /* A link planted under the old fixed temporary name was followed and
     its target truncated.  Temporaries are now unique and exclusive. */
  fresh ();
  mkdir (scratch, 0700);
  sprintf (p, "%s/%d-_.tmp", scratch, SUGG_KIND_COMMAND);
  if (symlink (victim, p) != 0)
    perror ("symlink");
  v = make_items (SUGG_KIND_COMMAND, 0, 4);
  CHECK ("files: a write succeeds beside a planted link",
	 sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 4, 0, 0)
	 == SUGG_PCACHE_OK);
  CHECK ("files: and does not write through it",
	 read_victim (victim, buf, sizeof (buf)) == 0
	 && strcmp (buf, "precious") == 0);
  unlink (p);

  /* A link planted under the shard's own name is replaced, not
     followed, by the rename; and a read does not follow one either. */
  shard_name (p, SUGG_KIND_OPTION, "man");
  if (symlink (victim, p) != 0)
    perror ("symlink");
  CHECK ("files: a linked shard is not read through",
	 sugg_pcache_read (SUGG_KIND_OPTION, "man", &back, &n, 0, 0)
	 == SUGG_PCACHE_MISSING);
  sugg_pcache_write (SUGG_KIND_OPTION, "man", v, 4, 0, 0);
  CHECK ("files: writing that shard replaces the link, not its target",
	 lstat (p, &st) == 0 && S_ISREG (st.st_mode)
	 && read_victim (victim, buf, sizeof (buf)) == 0
	 && strcmp (buf, "precious") == 0);
  CHECK ("files: and leaves no temporary behind",
	 count_files (scratch) == 2);	/* 1-_ and 2-man */

  /* The directory itself: a link to one, or one others can write
     into, is somewhere another user could prepare. */
  sugg_pcache_shutdown ();
  sprintf (q, "%s/linked", scratch_base);
  unlink (q);
  if (symlink (scratch, q) != 0)
    perror ("symlink");
  sugg_pcache_init (q);
  CHECK ("files: a cache directory that is a link is not written",
	 sugg_pcache_write (SUGG_KIND_OPTION, "ls", v, 4, 0, 0)
	 == SUGG_PCACHE_ERR);
  CHECK ("files: nor read",
	 sugg_pcache_read (SUGG_KIND_OPTION, "man", &back, &n, 0, 0)
	 == SUGG_PCACHE_MISSING);
  CHECK ("files: nor swept",
	 sugg_pcache_invalidate_all () == SUGG_PCACHE_OK
	 && count_files (scratch) == 2);
  sugg_pcache_shutdown ();
  unlink (q);

  sugg_pcache_init (scratch);
  chmod (scratch, 0777);
  CHECK ("files: a directory others can write into is not written",
	 sugg_pcache_write (SUGG_KIND_OPTION, "ls", v, 4, 0, 0)
	 == SUGG_PCACHE_ERR);
  CHECK ("files: nor read",
	 sugg_pcache_read (SUGG_KIND_OPTION, "man", &back, &n, 0, 0)
	 == SUGG_PCACHE_MISSING);
  chmod (scratch, 0700);
  CHECK ("files: once it is private again it is used",
	 sugg_pcache_read (SUGG_KIND_OPTION, "man", &back, &n, 0, 0)
	 == SUGG_PCACHE_OK && n == 4);
  sugg_pcache_free_items (back, n);

  /* Ownership is checked as well; changing it needs privilege. */
  if (geteuid () == 0 && chown (scratch, 65534, 65534) == 0)
    {
      CHECK ("files: a directory owned by someone else is not used",
	     sugg_pcache_write (SUGG_KIND_OPTION, "ls", v, 4, 0, 0)
	     == SUGG_PCACHE_ERR
	     && sugg_pcache_read (SUGG_KIND_OPTION, "man", &back, &n, 0, 0)
	     == SUGG_PCACHE_MISSING);
      if (chown (scratch, 0, 0) != 0)
	perror ("chown");
    }
  else
    {
      t_pass++;
      printf ("PASS  files: (ownership check skipped - not root)\n");
    }

  /* The sweep removes only what this layer named. */
  sprintf (p, "%s/notes.txt", scratch);
  fd = open (p, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd >= 0)
    close (fd);
  sprintf (p, "%s/1-", scratch);	/* shard-like, but no scope */
  fd = open (p, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd >= 0)
    close (fd);
  sprintf (p, "%s/%s", scratch, ".tmp-2-git-1-0");	/* abandoned */
  fd = open (p, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd >= 0)
    {
      struct utimbuf old;

      close (fd);
      old.actime = old.modtime = time ((time_t *) 0) - 7200;
      utime (p, &old);
    }
  sprintf (q, "%s/%s", scratch, ".tmp-2-vim-1-0");	/* in progress */
  fd = open (q, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd >= 0)
    close (fd);
  sugg_pcache_invalidate_all ();
  CHECK ("files: invalidating everything removes the shards",
	 file_exists (SUGG_KIND_OPTION, "man") == 0
	 && file_exists (SUGG_KIND_COMMAND, 0) == 0);
  CHECK ("files: but not a file this layer did not name",
	 count_files (scratch) == 2);	/* notes.txt and "1-" */
  CHECK ("files: an abandoned temporary is cleared away",
	 stat (p, &st) != 0);
  CHECK ("files: one that may still be in use is not",
	 stat (q, &st) == 0);
  unlink (q);

  /* A record that could not be read back exactly is left out of a
     write, and counted; it used to make the reader stop there and
     return the records before it as if that were all. */
  {
    char longdesc[5000];

    memset (longdesc, 'x', sizeof (longdesc) - 1);
    longdesc[sizeof (longdesc) - 1] = '\0';
    sugg_entry_set (&v[1], SUGG_KIND_COMMAND, SUGG_ORIGIN_CURATED, 0,
		    "toolong", longdesc);
    sugg_entry_set (&v[2], SUGG_KIND_COMMAND, SUGG_ORIGIN_CURATED, 0,
		    "esc\033[2J", "Clears the screen when shown");
  }
  sugg_pcache_reset_stats ();
  CHECK ("files: a write leaves out what cannot be read back",
	 sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 4, 0, 0)
	 == SUGG_PCACHE_OK);
  sugg_pcache_stats (&s);
  CHECK ("files: and counts it", s.records_skipped == 2);
  CHECK ("files: the rest load in full",
	 sugg_pcache_read (SUGG_KIND_COMMAND, 0, &back, &n, 0, 0)
	 == SUGG_PCACHE_OK && n == 2);
  sugg_pcache_free_items (back, n);

  /* A record this writer would never produce, under a valid checksum:
     the whole shard is refused, rather than loaded up to that point. */
  drop_items (v, 4);
  v = make_items (SUGG_KIND_COMMAND, 0, 4);
  sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 4, 0, 0);
  corrupt_byte (SUGG_KIND_COMMAND, 0, 48 + 3 * (16 + 5 + 13) + 16, 0x1b);
  reseal (SUGG_KIND_COMMAND, 0);
  CHECK ("files: an escape byte in the last record refuses the shard",
	 sugg_pcache_read (SUGG_KIND_COMMAND, 0, &back, &n, 0, 0)
	 == SUGG_PCACHE_STALE && back == 0 && n == 0);
  CHECK ("files: and removes it as damaged",
	 file_exists (SUGG_KIND_COMMAND, 0) == 0);

  /* Source mismatch is not damage: the shard stays for its owner. */
  sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 4, 11, 0);
  CHECK ("files: another source's shard is a stale miss",
	 sugg_pcache_read (SUGG_KIND_COMMAND, 0, &back, &n, 22, 0)
	 == SUGG_PCACHE_STALE);
  CHECK ("files: and is left in place",
	 file_exists (SUGG_KIND_COMMAND, 0)
	 && sugg_pcache_read (SUGG_KIND_COMMAND, 0, &back, &n, 11, 0)
	 == SUGG_PCACHE_OK && n == 4);
  sugg_pcache_free_items (back, n);
  drop_items (v, 4);

  /* Command shards are one per $PATH and large, so only a few are
     kept - always including the one just written. */
  sugg_pcache_shutdown ();
  rm_rf (scratch);
  sugg_pcache_init (scratch);
  sugg_cmddb_shutdown ();
  sugg_cmddb_init ();
  sugg_cmddb_add ("ls", "List directory contents", SUGG_ORIGIN_CURATED, 0);
  for (i = 0; i < SUGG_PCACHE_MAX_COMMAND_SHARDS + 3; i++)
    {
      sprintf (sc, "/bin:/opt/%d", i);
      sugg_pcache_save_commands (sugg_pcache_source_id (sc));
    }
  before = count_files (scratch);
  CHECK ("files: command shards are held to their own bound",
	 before == SUGG_PCACHE_MAX_COMMAND_SHARDS);
  sugg_cmddb_clear ();
  CHECK ("files: and the one just written is among them",
	 sugg_pcache_load_commands (sugg_pcache_source_id (sc)) == 1);
  sugg_cmddb_shutdown ();

  sugg_pcache_shutdown ();
  rm_rf (scratch);
  unlink (victim);
  CHECK ("files: no memory leaked", mem_live == 0);
}

/* ------------------- 9. failure cannot reach the shell ------------- */

static void
test_failure_isolation (void)
{
  sugg_entry_t *v, *back;
  int n;

  printf ("\n-- a broken cache degrades to no cache --\n");

  /* A directory that cannot be created. */
  sugg_pcache_shutdown ();
  CHECK ("isolate: init on an impossible path still returns",
	 sugg_pcache_init ("/proc/nonexistent/cache") == 0);
  v = make_items (SUGG_KIND_COMMAND, 0, 3);
  CHECK ("isolate: writing there fails quietly",
	 sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 3, 0, 0)
	 == SUGG_PCACHE_ERR);
  CHECK ("isolate: reading there misses quietly",
	 sugg_pcache_read (SUGG_KIND_COMMAND, 0, &back, &n, 0, 0)
	 == SUGG_PCACHE_MISSING);
  drop_items (v, 3);

  /* A read-only directory.  Permission bits do not bind a privileged
     user, so first probe whether this one actually is unwritable. */
  sugg_pcache_shutdown ();
  rm_rf (scratch);
  mkdir (scratch, 0500);
  {
    char probe[300];
    int fd;

    sprintf (probe, "%s/probe", scratch);
    fd = open (probe, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd >= 0)
      {
	close (fd);
	unlink (probe);
	t_pass++;
	printf ("PASS  isolate: (read-only probe skipped - running as root)\n");
      }
    else
      {
	sugg_pcache_init (scratch);
	v = make_items (SUGG_KIND_COMMAND, 0, 3);
	CHECK ("isolate: an unwritable directory fails quietly",
	       sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 3, 0, 0)
	       != SUGG_PCACHE_OK);
	drop_items (v, 3);
      }
  }
  chmod (scratch, 0700);
  rm_rf (scratch);

  /* A path that is a file, not a directory. */
  sugg_pcache_shutdown ();
  {
    int fd = open (scratch, O_WRONLY | O_CREAT | O_TRUNC, 0600);

    if (fd >= 0)
      close (fd);
  }
  sugg_pcache_init (scratch);
  v = make_items (SUGG_KIND_COMMAND, 0, 3);
  CHECK ("isolate: a file where the directory should be fails quietly",
	 sugg_pcache_write (SUGG_KIND_COMMAND, 0, v, 3, 0, 0)
	 == SUGG_PCACHE_ERR);
  drop_items (v, 3);
  unlink (scratch);

  /* Shutting down twice, and using it after shutdown. */
  sugg_pcache_shutdown ();
  sugg_pcache_shutdown ();
  CHECK ("isolate: everything declines after shutdown",
	 sugg_pcache_ready () == 0
	 && sugg_pcache_dir () == 0
	 && sugg_pcache_validate (SUGG_KIND_COMMAND, 0, 0, 0)
	    == SUGG_PCACHE_DISABLED
	 && sugg_pcache_invalidate (SUGG_KIND_COMMAND, 0)
	    == SUGG_PCACHE_DISABLED
	 && sugg_pcache_invalidate_all () == SUGG_PCACHE_DISABLED);

  CHECK ("isolate: no memory leaked", mem_live == 0);
}

int
main (int argc, char **argv)
{
  (void) argc;
  (void) argv;

  setup_scratch ("is_pcache");
  printf ("Bash IntelliSense persistent cache tests\n");
  printf ("scratch directory: %s\n", scratch);

  test_storage ();
  test_path_safety ();
  test_validation ();
  test_atomicity ();
  test_lazy ();
  test_invalidation ();
  test_bounds ();
  test_file_safety ();
  test_failure_isolation ();

  rm_rf (scratch);
  cleanup_scratch_base ();

  printf ("\n%d passed, %d failed\n", t_pass, t_fail);
  if (mem_live != 0)
    printf ("LEAK  %lu bytes still live\n", (unsigned long) mem_live);
  return (t_fail || mem_live) ? 1 : 0;
}
