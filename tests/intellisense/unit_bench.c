/* unit_bench.c -- unit tests, benchmarks and memory accounting for the
   Bash IntelliSense data modules (matcher, cache, ranking, fuzzy
   matching, the description tables and the context parser).

   Compiles those modules standalone (no readline, no terminal) by
   providing the few symbols they import: the xmalloc family and
   sh_get_env_value.  The xmalloc stubs also keep byte counters so this
   harness doubles as the memory analysis for a 50,000-command $PATH.

   Fixtures live in a private scratch directory: $INTELLISENSE_TEST_TMP
   when run.sh provides one, a fresh mkdtemp directory otherwise.  Fixed
   names under /tmp let two runs trample each other and let another user
   plant a symlink where the suite later runs rm -rf.

   Build and run:  see tests/intellisense/run.sh                       */

#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "matcher.h"
#include "cache.h"
#include "ranking.h"
#include "fuzzy.h"
#include "fileicons.h"
#include "descriptions.h"
#include "ctxparse.h"
#include "suggprov.h"
#include "sugghash.h"

#include "harness.h"

/* sh_get_env_value stub: the tests control $PATH through this. */
static const char *fake_path = "";
char *
sh_get_env_value (const char *name)
{
  if (strcmp (name, "PATH") == 0)
    return (char *)fake_path;
  return getenv (name);
}

/* tilde_expand stub: "~" and "~/..." against $HOME, which is all the
   providers ask of it. */
char *
tilde_expand (const char *s)
{
  const char *home = getenv ("HOME");
  char *r;

  if (s[0] != '~' || (s[1] != '\0' && s[1] != '/') || home == 0)
    home = "", s--;
  r = (char *) xmalloc (strlen (home) + strlen (s) + 1);
  strcpy (r, home);
  strcat (r, s + 1);
  return r;
}

/* --------------------------- helpers ------------------------------ */

/* The scratch root, and whether this run created it (and so removes it). */
static char unit_root[1024];
static int own_root = 0;

/* PATH values handed to the matcher.  They must outlive each lookup, so
   they are not built in a rotating buffer. */
static char path_bin1[1100], path_both[2200], path_50k[1100];

/* A path under the scratch root.  Four rotating buffers, so a few can be
   live in one expression. */
static const char *
U (const char *sub)
{
  static char buf[4][1100];
  static int k = 0;

  k = (k + 1) & 3;
  sprintf (buf[k], "%.1023s/%.60s", unit_root, sub);
  return buf[k];
}

static void
mk_dir (const char *sub)
{
  mkdir (U (sub), 0755);
}

static void
mk_file (const char *sub, int mode)
{
  int fd = open (U (sub), O_WRONLY | O_CREAT | O_TRUNC, mode);

  if (fd >= 0)
    close (fd);
  chmod (U (sub), mode);	/* the umask must not decide what is executable */
}

static void
setup_root (void)
{
  const char *base = getenv ("INTELLISENSE_TEST_TMP");

  if (base && *base && strlen (base) < 1000)
    {
      sprintf (unit_root, "%s/unit", base);
      mkdir (unit_root, 0700);
    }
  else
    {
      strcpy (unit_root, "/tmp/is_unit.XXXXXX");
      if (mkdtemp (unit_root) == 0)
	{
	  perror ("mkdtemp");
	  exit (2);
	}
      own_root = 1;
    }
  sprintf (path_bin1, "%s/bin1", unit_root);
  sprintf (path_both, "%s/bin1:%s/bin2", unit_root, unit_root);
  sprintf (path_50k, "%s/bin50k", unit_root);
}

static double
now_ns (void)
{
  struct timespec ts;

  clock_gettime (CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1e9 + ts.tv_nsec;
}

static void
free_vec (char **v, int n)
{
  int i;

  for (i = 0; i < n; i++)
    xfree (v[i]);
}

/* ------------------------- unit tests ----------------------------- */

/* The one hash.  pcache.c's shard checksum is this function, on disk,
   so a change to it must be deliberate: known answers pin it. */
static void
test_hash (void)
{
  CHECK ("hash: FNV-1a of the empty string",
	 sugg_hash_str (SUGG_HASH_INIT, "") == 0x811c9dc5u);
  CHECK ("hash: FNV-1a of \"a\"",
	 sugg_hash_str (SUGG_HASH_INIT, "a") == 0xe40c292cu);
  CHECK ("hash: FNV-1a of \"foobar\", as bytes",
	 sugg_hash_bytes (SUGG_HASH_INIT, "foobar", 6) == 0xbf9cf968u);
  CHECK ("hash: parts fed in turn hash as the whole",
	 sugg_hash_str (sugg_hash_str (SUGG_HASH_INIT, "foo"), "bar")
	 == sugg_hash_bytes (SUGG_HASH_INIT, "foobar", 6));
  CHECK ("hash: bytes above 0x7f are unsigned",
	 sugg_hash_str (SUGG_HASH_INIT, "\xff")
	 == sugg_hash_bytes (SUGG_HASH_INIT, "\xff", 1));
}

/* The noise rules (descriptions.c): each shape hides what it names
   and nothing that only resembles it. */
static void
test_noise (void)
{
  static const char *const noise[] =
  {
    "execsnoop-bpfcc", "oomkill.bt", "x86_64-linux-gnu-ar",
    "aarch64-linux-gnu-gcc", "c99-gcc", "gnu99-gcc"
  };
  static const char *const kept[] =
  {
    "", "-bpfcc", ".bt", "bt", "gcc", "-gcc", "x86_64-gcc", "C99-gcc",
    "latexmk", "lastb", "bpftrace", "linux-gnu-x"
  };
  int i, ok;

  ok = 1;
  for (i = 0; i < (int) (sizeof (noise) / sizeof (noise[0])); i++)
    if (sugg_cmd_is_noise (noise[i]) == 0)
      {
	printf ("      not noise: %s\n", noise[i]);
	ok = 0;
      }
  CHECK ("noise: each rule hides the names it describes", ok);
  ok = 1;
  for (i = 0; i < (int) (sizeof (kept) / sizeof (kept[0])); i++)
    if (sugg_cmd_is_noise (kept[i]))
      {
	printf ("      noise: %s\n", kept[i]);
	ok = 0;
      }
  CHECK ("noise: a bare suffix, a foreign stem or a near miss is kept", ok);
  CHECK ("noise: NULL is not noise", sugg_cmd_is_noise (0) == 0);
}

static void
test_matcher_basic (void)
{
  char *out[64];
  int n;

  fake_path = "";			/* no filesystem: extras only */
  sugg_matcher_invalidate ();
  sugg_matcher_add ("git");
  sugg_matcher_add ("gio");
  sugg_matcher_add ("git-shell");
  sugg_matcher_add ("grep");
  sugg_matcher_add ("git");		/* duplicate must be harmless */

  n = sugg_matcher_lookup ("gi", out, 64);
  CHECK ("matcher: 'gi' finds 3 names", n == 3);
  CHECK ("matcher: results alphabetical",
	 n == 3 && strcmp (out[0], "gio") == 0 &&
	 strcmp (out[1], "git") == 0 && strcmp (out[2], "git-shell") == 0);
  free_vec (out, n);

  n = sugg_matcher_lookup ("git", out, 64);
  CHECK ("matcher: 'git' finds git and git-shell", n == 2);
  free_vec (out, n);

  n = sugg_matcher_lookup ("xyzzy", out, 64);
  CHECK ("matcher: unknown prefix finds nothing", n == 0);

  n = sugg_matcher_lookup ("g", out, 2);
  CHECK ("matcher: result cap respected", n == 2);
  free_vec (out, n);
}

static void
test_matcher_path_rebuild (void)
{
  char *out[16];
  int n;
  unsigned int g1, g2;

  mk_dir ("bin1");
  mk_dir ("bin2");
  mk_file ("bin1/alpha1", 0755);
  mk_file ("bin2/beta1", 0755);
  mk_file ("bin1/notexec", 0644);

  fake_path = path_bin1;
  sugg_matcher_invalidate ();
  n = sugg_matcher_lookup ("alpha", out, 16);
  CHECK ("matcher: $PATH executable indexed", n == 1);
  free_vec (out, n);
  n = sugg_matcher_lookup ("notexec", out, 16);
  CHECK ("matcher: non-executable file skipped", n == 0);
  g1 = sugg_matcher_generation ();

  /* Changing $PATH must trigger a rebuild on the next lookup. */
  fake_path = path_both;
  n = sugg_matcher_lookup ("beta", out, 16);
  g2 = sugg_matcher_generation ();
  CHECK ("matcher: rebuild on $PATH change", n == 1 && g2 != g1);
  free_vec (out, n);

  /* A program installed into a $PATH directory, $PATH itself unchanged:
     offered once the per-line revalidation has run. */
  mk_file ("bin2/gamma1", 0755);
  n = sugg_matcher_lookup ("gamma", out, 16);
  free_vec (out, n);
  CHECK ("matcher: revalidation notices a new program",
	 sugg_matcher_revalidate () != 0);
  n = sugg_matcher_lookup ("gamma", out, 16);
  CHECK ("matcher: and the next lookup offers it", n == 1);
  free_vec (out, n);
}

/* The shell's own names come and go as a set, line by line. */
static void
test_matcher_shell (void)
{
  char *out[16];
  unsigned int g;
  int n;

  fake_path = path_both;
  sugg_matcher_invalidate ();
  (void) sugg_matcher_known ("alpha1");		/* builds the trie */

  sugg_matcher_shell_begin ();
  sugg_matcher_shell_add ("zzsh_func");
  sugg_matcher_shell_add ("alpha1");		/* a program too */
  g = sugg_matcher_generation ();
  CHECK ("matcher: a new set of shell names is applied",
	 sugg_matcher_shell_end () != 0 && sugg_matcher_generation () != g
	 && sugg_matcher_known ("zzsh_func"));
  sugg_matcher_shell_begin ();
  sugg_matcher_shell_add ("zzsh_func");
  sugg_matcher_shell_add ("alpha1");
  g = sugg_matcher_generation ();
  CHECK ("matcher: the same set again changes nothing",
	 sugg_matcher_shell_end () == 0 && sugg_matcher_generation () == g);
  sugg_matcher_invalidate ();
  CHECK ("matcher: shell names survive a rebuild",
	 sugg_matcher_known ("zzsh_func"));
  sugg_matcher_shell_begin ();
  sugg_matcher_shell_add ("zzsh_other");
  (void) sugg_matcher_shell_end ();
  CHECK ("matcher: a name the next set leaves out is gone",
	 sugg_matcher_known ("zzsh_func") == 0 &&
	 sugg_matcher_known ("zzsh_other"));
  CHECK ("matcher: ... but a program of that name stays",
	 sugg_matcher_known ("alpha1"));
  n = sugg_matcher_lookup ("zzsh", out, 16);
  CHECK ("matcher: lookups see only the current set",
	 n == 1 && strcmp (out[0], "zzsh_other") == 0);
  free_vec (out, n);
  sugg_matcher_shell_begin ();
  (void) sugg_matcher_shell_end ();		/* leave no names behind */
}

/* Run once the fixtures are older than the racy window (after
   test_dircache_identity has waited it out). */
static void
test_matcher_revalidate_quiet (void)
{
  char *out[16];
  int n;

  fake_path = path_both;
  sugg_matcher_invalidate ();
  n = sugg_matcher_lookup ("alpha", out, 16);
  free_vec (out, n);
  CHECK ("matcher: revalidating an unchanged $PATH asks for no rebuild",
	 sugg_matcher_revalidate () == 0 && sugg_matcher_revalidate () == 0);
  unlink (U ("bin2/gamma1"));
  CHECK ("matcher: revalidation notices a removed program",
	 sugg_matcher_revalidate () != 0);
  n = sugg_matcher_lookup ("gamma", out, 16);
  CHECK ("matcher: and the next lookup no longer offers it", n == 0);
  free_vec (out, n);
}

static void
test_dircache (void)
{
  sugg_dent_t *ents;
  int n, i, hid_seen, vis_after_hid;

  mk_dir ("dir");
  mk_dir ("dir/Zeta");
  mk_dir ("dir/Alpha");
  mk_dir ("dir/.hid");
  mk_file ("dir/file.txt", 0644);
  if (symlink ("Alpha", U ("dir/Link")) != 0)
    perror ("symlink");
  mk_dir ("dir/Repo");
  mk_dir ("dir/Repo/.git");

  n = sugg_dircache_get (U ("dir"), &ents);
  CHECK ("dircache: all entries cached (dirs + file)", n == 6);
  {
    int dirs = 0, files = 0;

    for (i = 0; i < n; i++)
      {
	if (ents[i].is_dir)
	  dirs++;
	else
	  files++;
      }
    CHECK ("dircache: is_dir flags correct", dirs == 5 && files == 1);
  }

  hid_seen = 0;
  vis_after_hid = 0;
  for (i = 0; i < n; i++)
    {
      if (ents[i].is_hidden)
	hid_seen = 1;
      else if (hid_seen)
	vis_after_hid = 1;
    }
  CHECK ("dircache: hidden entries sort last", vis_after_hid == 0);

  for (i = 0; i < n; i++)
    if (strcmp (ents[i].name, "Link") == 0)
      CHECK ("dircache: symlink flagged", ents[i].is_link);
  for (i = 0; i < n; i++)
    if (strcmp (ents[i].name, "Repo") == 0)
      CHECK ("dircache: git repository flagged", ents[i].is_git);

  /* mtime invalidation: adding a directory must be noticed. */
  sleep (1);
  mk_dir ("dir/Newdir");
  n = sugg_dircache_get (U ("dir"), &ents);
  CHECK ("dircache: refresh on mtime change", n == 7);

  n = sugg_dircache_get (U ("absent"), &ents);
  CHECK ("dircache: missing directory reports -1", n == -1);
}

/* Set PATH's modification time to exactly WHEN, nanoseconds included. */
static void
set_mtime (const char *path, const struct timespec *when)
{
  struct timespec ts[2];

  ts[0].tv_sec = 0;
  ts[0].tv_nsec = UTIME_OMIT;	/* leave atime alone */
  ts[1] = *when;
  utimensat (AT_FDCWD, path, ts, 0);
}

static int
has_entry (const sugg_dent_t *ents, int n, const char *name)
{
  int i;

  for (i = 0; i < n; i++)
    if (strcmp (ents[i].name, name) == 0)
      return 1;
  return 0;
}

/* A listing belongs to a directory, not to the name it was asked for by,
   and equal mtimes do not prove nothing changed. */
static void
test_dircache_identity (void)
{
  sugg_dent_t *ents;
  struct stat st;
  struct timespec when;
  char cwd[4096], old[1100];
  int n;

  mk_dir ("id");
  mk_dir ("id/P");
  mk_dir ("id/P/p1");
  mk_dir ("id/Q");
  mk_dir ("id/Q/q1");
  mk_dir ("id/R");
  mk_dir ("id/R/r1");
  mk_dir ("id/C");
  mk_dir ("id/C/c1");
  when.tv_sec = time ((time_t *)0) - 100;
  when.tv_nsec = 0;
  set_mtime (U ("id/P"), &when);
  set_mtime (U ("id/Q"), &when);

  /* A listing read within two seconds of a change is re-read on the
     next lookup regardless (see cache.c), which would hide everything
     below.  Let the fixtures age past that first. */
  sleep (3);

  if (getcwd (cwd, sizeof (cwd)) == 0)
    cwd[0] = '\0';
  if (chdir (U ("id/P")) != 0)
    perror ("chdir");
  n = sugg_dircache_get (".", &ents);
  CHECK ("dircache: \".\" lists the current directory",
	 n == 1 && has_entry (ents, n, "p1"));
  if (chdir (U ("id/Q")) != 0)
    perror ("chdir");
  n = sugg_dircache_get (".", &ents);
  CHECK ("dircache: \".\" after a cd lists the new directory, "
	 "though both share an mtime",
	 n == 1 && has_entry (ents, n, "q1"));
  if (cwd[0] && chdir (cwd) != 0)
    perror ("chdir");

  n = sugg_dircache_get (U ("id/R"), &ents);
  CHECK ("dircache: a directory is listed", n == 1);
  stat (U ("id/R"), &st);
  when.tv_sec = st.st_mtime;
  when.tv_nsec = st.st_mtim.tv_nsec;
  strcpy (old, U ("id/R.old"));
  rename (U ("id/R"), old);
  mk_dir ("id/R");
  mk_dir ("id/R/r2");
  set_mtime (U ("id/R"), &when);
  n = sugg_dircache_get (U ("id/R"), &ents);
  CHECK ("dircache: a directory re-created under the same name and mtime "
	 "is re-read",
	 n == 1 && has_entry (ents, n, "r2"));

  n = sugg_dircache_get (U ("id/C"), &ents);
  stat (U ("id/C"), &st);
  when.tv_sec = st.st_mtime;
  when.tv_nsec = st.st_mtim.tv_nsec;
  mk_dir ("id/C/c2");
  set_mtime (U ("id/C"), &when);	/* as tar or touch -d would */
  n = sugg_dircache_get (U ("id/C"), &ents);
  CHECK ("dircache: a change hidden by restoring the mtime is still seen",
	 n == 2 && has_entry (ents, n, "c2"));

  mk_dir ("id/C/c3");			/* within the same second as the read */
  n = sugg_dircache_get (U ("id/C"), &ents);
  CHECK ("dircache: an entry added right after a read is seen",
	 n == 3 && has_entry (ents, n, "c3"));
}

static void
test_lru (void)
{
  char *names[3];
  char **got;
  int n;

  names[0] = (char *)"one";
  names[1] = (char *)"two";
  names[2] = (char *)"three";

  sugg_lru_flush ();
  sugg_lru_put ("k1", 7, names, 3);
  got = sugg_lru_get ("k1", 7, &n);
  CHECK ("lru: hit returns stored vector",
	 got && n == 3 && strcmp (got[0], "one") == 0 &&
	 strcmp (got[2], "three") == 0);
  if (got)
    {
      free_vec (got, n);
      xfree (got);
    }

  got = sugg_lru_get ("k1", 8, &n);
  CHECK ("lru: generation mismatch is a miss", got == 0);
  got = sugg_lru_get ("nope", 7, &n);
  CHECK ("lru: unknown key is a miss", got == 0);
}

static void
test_fileicons (void)
{
  CHECK ("fileicons: .py -> python", sugg_file_icon ("a.py") == SUGG_ICON_PY);
  CHECK ("fileicons: .tar.gz -> archive",
	 sugg_file_icon ("b.tar.gz") == SUGG_ICON_ZIP);
  CHECK ("fileicons: case-insensitive ext",
	 sugg_file_icon ("PHOTO.JPG") == SUGG_ICON_IMG);
  CHECK ("fileicons: Makefile special-cased",
	 sugg_file_icon ("Makefile") == SUGG_ICON_MAKE);
  CHECK ("fileicons: unknown ext -> generic",
	 sugg_file_icon ("weird.qqq") == SUGG_ICON_FIL);
  CHECK ("fileicons: dotfile without ext -> generic",
	 sugg_file_icon ("profile") == SUGG_ICON_FIL);
  CHECK ("fileicons: .cs -> csharp",
	 sugg_file_icon ("Program.cs") == SUGG_ICON_CSHARP);
  CHECK ("fileicons: .tex -> text",
	 sugg_file_icon ("paper.tex") == SUGG_ICON_TXT);
  CHECK ("fileicons: .ps -> pdf class",
	 sugg_file_icon ("figure.ps") == SUGG_ICON_PDF);

  /* Mount points: removable media only where they are mounted. */
  CHECK ("mount: /media itself holds removable media",
	 sugg_mount_icon ("/media") == SUGG_ICON_USB);
  CHECK ("mount: below /media and /run/media is removable",
	 sugg_mount_icon ("/media/alice") == SUGG_ICON_USB
	 && sugg_mount_icon ("/media/") == SUGG_ICON_USB
	 && sugg_mount_icon ("/run/media/alice") == SUGG_ICON_USB);
  CHECK ("mount: /mnt is not removable media",
	 sugg_mount_icon ("/mnt") == SUGG_ICON_MOUNT
	 && sugg_mount_icon ("/mnt/c") == SUGG_ICON_MOUNT);
  CHECK ("mount: a root matches whole path components only",
	 sugg_mount_icon ("/mediawiki") == SUGG_ICON_MOUNT
	 && sugg_mount_icon ("/run/mediax/a") == SUGG_ICON_MOUNT);
  CHECK ("mount: a relative or missing path is not removable",
	 sugg_mount_icon (".") == SUGG_ICON_MOUNT
	 && sugg_mount_icon ("media") == SUGG_ICON_MOUNT
	 && sugg_mount_icon ((const char *) 0) == SUGG_ICON_MOUNT);
  CHECK ("icons: directory-like classes are the directory kinds only",
	 sugg_icon_dir_p (SUGG_ICON_DIR) && sugg_icon_dir_p (SUGG_ICON_PARENT)
	 && sugg_icon_dir_p (SUGG_ICON_USB) && sugg_icon_dir_p (SUGG_ICON_GIT)
	 && sugg_icon_dir_p (SUGG_ICON_CMD) == 0
	 && sugg_icon_dir_p (SUGG_ICON_HIST) == 0
	 && sugg_icon_dir_p (SUGG_ICON_FIL) == 0
	 && sugg_icon_dir_p (SUGG_ICON_MAN) == 0);
}

static void
test_ranking (void)
{
  char *v[4];

  v[0] = (char *)"gio";
  v[1] = (char *)"git-shell";
  v[2] = (char *)"git";
  v[3] = (char *)"gimp";

  /* Frequency: gimp used twice, git-shell once. */
  sugg_rank_note_use ("gimp");
  sugg_rank_note_use ("gimp");
  sugg_rank_note_use ("git-shell");

  sugg_rank_sort (v, 4, "git");
  CHECK ("ranking: exact prefix match first", strcmp (v[0], "git") == 0);
  CHECK ("ranking: higher frequency next", strcmp (v[1], "gimp") == 0);
  CHECK ("ranking: recency before alphabetical",
	 strcmp (v[2], "git-shell") == 0 && strcmp (v[3], "gio") == 0);
}

/* A directory and a command that share a name are counted apart: "cd
   build" used to rank a command called build, and running build used to
   reorder the directory list. */
static void
test_ranking_dirs (void)
{
  unsigned int f, tk, df, dtk;

  sugg_rank_note_dir ("zzns");
  sugg_rank_note_dir ("zzns");
  sugg_rank_note_use ("zzns");
  sugg_rank_stats ("zzns", &f, &tk);
  sugg_rank_dir_stats ("zzns", &df, &dtk);
  CHECK ("ranking: a directory's uses are not a command's",
	 f == 1 && df == 2 && dtk < tk);
  sugg_rank_dir_stats ("zznever", &df, &dtk);
  CHECK ("ranking: an unknown directory has no uses", df == 0 && dtk == 0);
  CHECK ("ranking: a directory is never offered as a history line",
	 sugg_rank_line_uses ("zzns") == 0);
}

/* A long-lived shell runs thousands of distinct lines; the session table
   must stay bounded, and what it forgets first is what matters least. */
static void
test_ranking_bounded (void)
{
  char name[64];
  unsigned int f, tk, most;
  size_t before;
  int i;

  sugg_rank_note_use ("zzkeep");
  sugg_rank_note_use ("zzkeep");
  sugg_rank_note_use ("zzkeep");
  sugg_rank_note_use ("zzonce_early");
  before = mem_live;
  most = 0;
  for (i = 0; i < 20000; i++)
    {
      sprintf (name, "zzline %d", i);
      sugg_rank_note_line (name);
      if (sugg_rank_count () > most)
	most = sugg_rank_count ();
    }
  CHECK ("ranking: the session table stays bounded", most <= 4096);
  CHECK ("ranking: memory stays bounded",
	 mem_live - before < 1024 * 1024);
  sugg_rank_stats ("zzkeep", &f, &tk);
  CHECK ("ranking: a repeatedly used name survives pruning", f == 3);
  sugg_rank_stats ("zzonce_early", &f, &tk);
  CHECK ("ranking: an old one-off is forgotten first", f == 0);
  CHECK ("ranking: the newest line is remembered",
	 sugg_rank_line_uses ("zzline 19999") == 1);
}

/* The bounded selection keeps exactly what a full sort would put first,
   in the same order. */
static void
test_rank_top (void)
{
  static sugg_rank_top_t top;
  char *all[300], *kept[SUGG_RANK_TOP_MAX], name[32];
  int i, n, same;

  sugg_rank_top_init (&top, "zt", 3);
  sugg_rank_top_add (&top, "zta");
  sugg_rank_top_add (&top, "ztb");
  sugg_rank_top_add (&top, "ztc");
  sugg_rank_top_add (&top, "ztd");
  sugg_rank_top_add (&top, "zte");
  sugg_rank_note_use ("zte");
  sugg_rank_note_use ("zte");
  sugg_rank_note_use ("ztd");
  n = sugg_rank_top_take (&top, kept);
  CHECK ("rank top: unused names in byte order, MAX kept",
	 n == 3 && strcmp (kept[0], "zta") == 0 &&
	 strcmp (kept[1], "ztb") == 0 && strcmp (kept[2], "ztc") == 0);
  free_vec (kept, n);

  sugg_rank_top_init (&top, "ztc", 3);
  sugg_rank_top_add (&top, "zta");
  sugg_rank_top_add (&top, "ztb");
  sugg_rank_top_add (&top, "ztc");
  sugg_rank_top_add (&top, "ztd");
  sugg_rank_top_add (&top, "zte");
  n = sugg_rank_top_take (&top, kept);
  CHECK ("rank top: the exact name, then the most used, offered last",
	 n == 3 && strcmp (kept[0], "ztc") == 0 &&
	 strcmp (kept[1], "zte") == 0 && strcmp (kept[2], "ztd") == 0);
  free_vec (kept, n);
  CHECK ("rank top: taking empties the selection",
	 sugg_rank_top_take (&top, kept) == 0);

  /* 300 names, a spread of uses: the selection must equal the first 128
     of a full sort. */
  for (i = 0; i < 300; i++)
    {
      sprintf (name, "zts%03d", (i * 7) % 300);
      all[i] = strcpy ((char *) xmalloc (strlen (name) + 1), name);
      if (i % 11 == 0)
	sugg_rank_note_use (name);
      if (i % 23 == 0)
	sugg_rank_note_use (name);
    }
  sugg_rank_top_init (&top, "zts", SUGG_RANK_TOP_MAX);
  for (i = 0; i < 300; i++)
    sugg_rank_top_add (&top, all[i]);
  n = sugg_rank_top_take (&top, kept);
  sugg_rank_sort (all, 300, "zts");
  same = n == SUGG_RANK_TOP_MAX;
  for (i = 0; same && i < n; i++)
    same = strcmp (kept[i], all[i]) == 0;
  CHECK ("rank top: the same names, in the same order, as a full sort",
	 same);
  free_vec (kept, n);
  free_vec (all, 300);
}

/* ------------------------ descriptions --------------------------- */

#define DESC_IS(cmd, want) \
  (sugg_cmd_description (cmd) && strcmp (sugg_cmd_description (cmd), (want)) == 0)

static void
test_descriptions (void)
{
  /* Lookups go through a sorted index now; rows from the start, the
     middle and the end of the table must still be found. */
  CHECK ("descriptions: early row", DESC_IS ("awk", "Process text fields"));
  CHECK ("descriptions: middle row", DESC_IS ("ls", "List files"));
  CHECK ("descriptions: last row", DESC_IS ("}", "End a command group"));
  CHECK ("descriptions: unknown command stays blank",
	 sugg_cmd_description ("qqzz_nope") == 0);
  CHECK ("descriptions: empty name stays blank",
	 sugg_cmd_description ("") == 0);
  CHECK ("descriptions: curated row beats a family prefix",
	 DESC_IS ("gstack", "Print a stack trace of a running program"));

  /* Family prefixes that used to claim unrelated tools. */
  CHECK ("descriptions: 'pv' prefix no longer claims other tools",
	 sugg_cmd_description ("pvzz") == 0);
  CHECK ("descriptions: 'vg' prefix no longer claims vgdb",
	 sugg_cmd_description ("vgdb") == 0);
  CHECK ("descriptions: 'pip' prefix no longer claims other tools",
	 sugg_cmd_description ("pipzz") == 0);
  CHECK ("descriptions: 'cd-' prefix no longer claims libcdio tools",
	 sugg_cmd_description ("cd-paranoia") == 0);
  CHECK ("descriptions: 'snap' prefix no longer claims snapper",
	 sugg_cmd_description ("snapper") == 0);
  CHECK ("descriptions: 'iw' prefix no longer claims other tools",
	 sugg_cmd_description ("iwatch") == 0);
  CHECK ("descriptions: 'gst' prefix narrowed to gst-",
	 sugg_cmd_description ("gstzz") == 0 &&
	 DESC_IS ("gst-zz", "GStreamer multimedia tool"));

  /* What those families were meant for still resolves. */
  CHECK ("descriptions: LVM tools keep their family",
	 DESC_IS ("pvcreate", "LVM storage tool") &&
	 DESC_IS ("vgsplit", "LVM storage tool"));
  CHECK ("descriptions: pip keeps its text",
	 DESC_IS ("pip", "Python package manager") &&
	 DESC_IS ("pip3.12", "Python package manager"));
  CHECK ("descriptions: iw keeps its text",
	 DESC_IS ("iw", "Wireless networking tool") &&
	 DESC_IS ("iwlist", "Wireless networking tool"));
  CHECK ("descriptions: suffix families still match",
	 DESC_IS ("xfsck", "Filesystem check tool"));

  CHECK ("popularity: tier 0", sugg_cmd_popularity ("ls") == 0);
  CHECK ("popularity: tier 1", sugg_cmd_popularity ("touch") == 1);
  CHECK ("popularity: tier 2", sugg_cmd_popularity ("jobs") == 2);
  CHECK ("popularity: unknown sorts after every tier",
	 sugg_cmd_popularity ("qqzz_nope") > 2);
}

/* ---------------------- fuzzy distance --------------------------- */

#define FD(a, b) sugg_fuzzy_distance ((a), (int)strlen (a), \
				      (b), (int)strlen (b), 4)

static void
test_fuzzy_distance (void)
{
  CHECK ("fuzzy: identical strings are distance 0", FD ("cat", "cat") == 0);
  CHECK ("fuzzy: substitution (cet/cat)", FD ("cet", "cat") == 1);
  CHECK ("fuzzy: deletion (mkdr/mkdir)", FD ("mkdr", "mkdir") == 1);
  /* Plain Levenshtein would call these 2; the transposition rule is
     what makes them a single edit, and it is the common typing slip. */
  CHECK ("fuzzy: transposition (chmdo/chmod)", FD ("chmdo", "chmod") == 1);
  CHECK ("fuzzy: transposition (grpe/grep)", FD ("grpe", "grep") == 1);
  CHECK ("fuzzy: unrelated words exceed the cutoff",
	 FD ("xyzzy", "mkdir") > 4);
  /* The cutoff must be honored rather than the true distance returned. */
  CHECK ("fuzzy: cutoff caps the answer",
	 sugg_fuzzy_distance ("aaaaaaaa", 8, "bbbbbbbb", 8, 2) == 3);
  CHECK ("fuzzy: length gap beyond cutoff rejected early",
	 sugg_fuzzy_distance ("ab", 2, "abcdefghij", 10, 2) == 3);
}

static void
test_fuzzy_lookup (void)
{
  char *out[8];
  int n, i, found;

  /* The trie here holds only what the earlier tests registered plus
     $PATH, so this checks the plumbing (query too short, disabled) that
     does not depend on which commands exist. */
  n = sugg_fuzzy_lookup ("ab", 2, out, 8);
  CHECK ("fuzzy: queries under 3 chars are not fuzzy-matched", n == 0);

  sugg_matcher_add ("mkdir");
  n = sugg_fuzzy_lookup ("mkdr", 4, out, 8);
  found = 0;
  for (i = 0; i < n; i++)
    {
      if (strcmp (out[i], "mkdir") == 0)
	found = 1;
      xfree (out[i]);
    }
  CHECK ("fuzzy: lookup recovers mkdir from mkdr", found);

  /* An exact prefix is the prefix matcher's job, not the typo tier. */
  sugg_matcher_add ("mkdirfoo");
  n = sugg_fuzzy_lookup ("mkdi", 4, out, 8);
  found = 0;
  for (i = 0; i < n; i++)
    {
      if (strcmp (out[i], "mkdir") == 0 || strcmp (out[i], "mkdirfoo") == 0)
	found = 1;
      xfree (out[i]);
    }
  CHECK ("fuzzy: exact prefixes are not re-offered as typos", found == 0);
}

/* ----------------- benchmark: 50,000 commands -------------------- */

static int bench_offered;

static int
bench_offer (const char *name, int len, void *arg)
{
  (void)len;
  bench_offered++;
  sugg_rank_top_add ((sugg_rank_top_t *)arg, name);
  return 0;
}

static void
bench_50k (void)
{
  static const char *prefixes[] =
    { "cm", "cmd0", "cmd01", "cmd012", "cmd0123", "cmd04999", "zz", "c" };
  char *out[512];
  double t0, t1, per;
  size_t before;
  int i, r, n, total;
  char name[32];

  printf ("\n-- benchmark: trie over a 50,000-executable $PATH --\n");

  /* The synthetic bin directory: written directly rather than through a
     shell loop, which took long enough that it used to be kept between
     runs in a fixed /tmp location. */
  mk_dir ("bin50k");
  for (i = 0; i < 50000; i++)
    {
      sprintf (name, "bin50k/cmd0%d", i);
      mk_file (name, 0755);
    }

  before = mem_live;
  fake_path = path_50k;
  sugg_matcher_invalidate ();

  t0 = now_ns ();
  n = sugg_matcher_lookup ("cmd042", out, 512);	/* triggers the build */
  t1 = now_ns ();
  free_vec (out, n);
  printf ("one-time trie build (50,000 names): %.1f ms\n", (t1 - t0) / 1e6);
  printf ("trie memory for 50,000 names: %.2f MiB "
	  "(live allocations: %.2f MiB total, %lu allocation calls)\n",
	  (mem_live - before) / 1048576.0, mem_live / 1048576.0,
	  mem_calls);

  /* Steady-state lookups: this is the per-keystroke cost. */
  total = 0;
  t0 = now_ns ();
  for (r = 0; r < 20000; r++)
    for (i = 0; i < (int)(sizeof (prefixes) / sizeof (*prefixes)); i++)
      {
	n = sugg_matcher_lookup (prefixes[i], out, 128);
	total += n;
	free_vec (out, n);
      }
  t1 = now_ns ();
  per = (t1 - t0) / (20000.0 * 8.0);
  printf ("steady-state lookup (avg over 160,000 calls): %.0f ns "
	  "(%.4f ms) per keystroke [%d results total]\n",
	  per, per / 1e6, total);
  CHECK ("bench: lookup under 1 ms per keystroke", per < 1e6);

  /* A cache miss in the command provider: rank the matches and keep a
     popup's worth.  Three ways: the alphabetically first 512 sorted (how
     it used to be), every match offered to the bounded selection, and
     the provider as it is - a popup's worth in byte order plus the used
     and popular names past it - measured end to end through
     sugg_compute with the result cache emptied first. */
  {
    static const char *mp[] = { "c", "cmd04", "cmd049", "cmd0499" };
    static sugg_rank_top_t top;
    static sugg_list_t bl;
    char *kept[SUGG_RANK_TOP_MAX];
    double old_us, all_us, prov_us, worst;
    int rounds, m;

    sugg_rank_note_use ("cmd049999");	/* late in the alphabet */
    worst = 0;
    for (i = 0; i < (int)(sizeof (mp) / sizeof (*mp)); i++)
      {
	rounds = (i == 0) ? 20 : 500;
	t0 = now_ns ();
	for (r = 0; r < rounds; r++)
	  {
	    n = sugg_matcher_lookup (mp[i], out, 512);
	    sugg_rank_sort (out, n, mp[i]);
	    free_vec (out, n);
	  }
	old_us = (now_ns () - t0) / rounds / 1e3;
	bench_offered = 0;
	t0 = now_ns ();
	for (r = 0; r < rounds; r++)
	  {
	    sugg_rank_top_init (&top, mp[i], SUGG_MAX_ITEMS);
	    sugg_matcher_foreach (mp[i], bench_offer, &top);
	    m = sugg_rank_top_take (&top, kept);
	    free_vec (kept, m);
	  }
	all_us = (now_ns () - t0) / rounds / 1e3;
	t0 = now_ns ();
	for (r = 0; r < rounds; r++)
	  {
	    sugg_lru_flush ();
	    sugg_list_clear (&bl);
	    sugg_compute (mp[i], (int) strlen (mp[i]), (int) strlen (mp[i]),
			  &bl);
	  }
	prov_us = (now_ns () - t0) / rounds / 1e3;
	if (prov_us > worst)
	  worst = prov_us;
	printf ("provider miss, %5d matches for %-8s first 512 sorted "
		"%7.1f us; all ranked %7.1f us; provider %6.1f us\n",
		bench_offered / rounds, mp[i], old_us, all_us, prov_us);
	if (i == 0)
	  CHECK ("bench: a late, used command tops a one-letter prefix",
		 bl.count == SUGG_MAX_ITEMS &&
		 strcmp (bl.items[0].text, "cmd049999") == 0);
      }
    sugg_list_clear (&bl);
    CHECK ("bench: provider cache miss under 1 ms on 50,000 commands",
	   worst < 1e3);
  }

  /* Directory-cache hit cost. */
  {
    sugg_dent_t *ents;

    char dir[1100];

    strcpy (dir, U ("dir"));
    sugg_dircache_get (dir, &ents);
    t0 = now_ns ();
    for (r = 0; r < 100000; r++)
      sugg_dircache_get (dir, &ents);
    t1 = now_ns ();
    per = (t1 - t0) / 100000.0;
    printf ("directory cache hit: %.0f ns per query "
	    "(one stat(2) for mtime validation)\n", per);
    CHECK ("bench: dircache hit under 1 ms", per < 1e6);
  }

  /* LRU result-cache hit cost. */
  {
    char **got;
    int m;

    sugg_lru_put ("bench", 1, out, 0);
    t0 = now_ns ();
    for (r = 0; r < 100000; r++)
      {
	got = sugg_lru_get ("bench", 1, &m);
	if (got)
	  xfree (got);
      }
    t1 = now_ns ();
    printf ("LRU cache hit: %.0f ns per query\n", (t1 - t0) / 100000.0);
  }
}

/* Every candidate in the popup has its description looked up on every
   keystroke, and the popularity tier is looked up from inside the
   ranking sort's comparator.  Both used to scan their tables. */
static void
bench_descriptions (void)
{
  static const char *names[] = {
    "ls", "grep", "zstdmt", "systemctl", "qqzz_nope", "pvcreate",
    "git-shell", "awk", "}", "x86_64-linux-gnu-gcc"
  };
  double t0, t1, ns;
  int r, i, hits;

  printf ("\n-- benchmark: description and popularity lookups --\n");
  hits = 0;
  t0 = now_ns ();
  for (r = 0; r < 20000; r++)
    for (i = 0; i < (int)(sizeof (names) / sizeof (names[0])); i++)
      hits += sugg_cmd_description (names[i]) != 0;
  t1 = now_ns ();
  ns = (t1 - t0) / (20000.0 * (sizeof (names) / sizeof (names[0])));
  printf ("description lookup: %.0f ns per name (%d found)\n", ns, hits);
  CHECK ("bench: description lookup under 2 us", ns < 2000.0);

  t0 = now_ns ();
  for (r = 0; r < 20000; r++)
    for (i = 0; i < (int)(sizeof (names) / sizeof (names[0])); i++)
      hits += sugg_cmd_popularity (names[i]);
  t1 = now_ns ();
  ns = (t1 - t0) / (20000.0 * (sizeof (names) / sizeof (names[0])));
  printf ("popularity lookup: %.0f ns per name\n", ns);
  CHECK ("bench: popularity lookup under 1 us", ns < 1000.0);
}

/* One context case: LINE with the cursor at its end, and the command
   word expected there - NULL for "nothing to suggest", "" for "no
   command word typed yet". */
typedef struct ctx_case
  {
    const char *line;
    const char *cmd;
  }
ctx_case_t;

static const ctx_case_t ctx_cases[] =
{
  /* The cases the first-word rule got wrong. */
  { "cat notes.txt | grep -",		"grep" },
  { "git commit -m \"fix the ",		0 },
  { "sudo vim no",			"vim" },
  { "FOO=1 cd ",				"cd" },

  /* Every way a new command starts. */
  { "ls",				"ls" },
  { "ls -l",				"ls" },
  { "a && bc",				"bc" },
  { "a || bc",				"bc" },
  { "a; bc",				"bc" },
  { "a & bc",				"bc" },
  { "a |& bc",				"bc" },
  { "(cd /tmp && ma",			"ma" },
  { "echo $(gi",			"gi" },
  { "echo `da",				"da" },
  { "diff <(ls a) <(so",			"so" },
  { "case $x in a) ec",			"ec" },
  { "ls | ",				"" },

  /* ... and what does not start one. */
  { "echo $(git status) foo",		"echo" },
  { "echo `date` x",			"echo" },
  { "ls 2>&1 | gr",			"gr" },
  { "cmd 2>&1 x",			"cmd" },
  { "cmd &>log x",			"cmd" },
  { "cmd >| out x",			"cmd" },
  { "echo a#b c",			"echo" },
  { "echo ${HOME:-/x} y",		"echo" },
  { "ls>out x",				"ls" },

  /* Assignments and the words that run the next one. */
  { "env A=1 B=2 make t",		"make" },
  { "x=$(date +%s) mak",			"mak" },
  { "arr[1]=x ls",			"ls" },
  { "A+=x ls",				"ls" },
  { "sudo v",				"v" },
  { "sudo ",				"sudo" },
  { "sudo -u root vim",			"sudo" },
  { "time -p ls",			"time" },
  { "if gre",				"gre" },
  { "if grep -q x f; then ec",		"ec" },
  { "while true; do sl",		"sl" },
  { "! gre",				"gre" },
  { "{ ls",				"ls" },
  { "  vi",				"vi" },

  /* Nowhere to suggest anything. */
  { "ls # comment",			0 },
  { "FOO=ba",				0 },
  { "echo 'it''s",			0 },
  { "echo \\",				0 },
  { "echo $((1+",			0 },
  { "(( i++",				0 },
  { "echo \"a $(ls",			0 },

  { 0, 0 }
};

static void
test_context (void)
{
  char name[160], got[64];
  int i, ws, we, r, n, ok, bad = 0;

  printf ("\n-- context: which command the cursor is in --\n");
  for (i = 0; ctx_cases[i].line; i++)
    {
      const ctx_case_t *c = &ctx_cases[i];

      n = (int) strlen (c->line);
      ws = we = -1;
      r = sugg_parse_context (c->line, n, n, &ws, &we);
      if (r == SUGG_CTX_CMD && we - ws < (int) sizeof (got))
	{
	  memcpy (got, c->line + ws, (size_t) (we - ws));
	  got[we - ws] = '\0';
	}
      else
	got[0] = '\0';
      if (c->cmd == 0)
	ok = (r == SUGG_CTX_NONE);
      else
	ok = (r == SUGG_CTX_CMD && strcmp (got, c->cmd) == 0);
      if (ok == 0)
	{
	  bad++;
	  sprintf (name, "context: \"%s\" -> %s (got %s \"%s\")",
		   c->line, c->cmd ? c->cmd : "none",
		   r == SUGG_CTX_CMD ? "command" : "none", got);
	  CHECK (name, 0);
	}
    }
  CHECK ("context: every case in the table", bad == 0);

  /* The cursor need not be at the end: the word under it still ends
     where the word does. */
  r = sugg_parse_context ("grep -i x | wc -l", 17, 13, &ws, &we);
  CHECK ("context: a cursor inside a later command's word",
	 r == SUGG_CTX_CMD && ws == 12 && we == 14);
  r = sugg_parse_context ("ls -l", 5, 1, &ws, &we);
  CHECK ("context: a cursor inside the first word",
	 r == SUGG_CTX_CMD && ws == 0 && we == 2);

  /* Nothing it is handed can make it misbehave. */
  CHECK ("context: bad arguments are refused",
	 sugg_parse_context (0, 0, 0, &ws, &we) == SUGG_CTX_NONE
	 && sugg_parse_context ("ls", 2, 3, &ws, &we) == SUGG_CTX_NONE
	 && sugg_parse_context ("ls", 2, -1, &ws, &we) == SUGG_CTX_NONE
	 && sugg_parse_context ("ls", 2, 2, 0, &we) == SUGG_CTX_NONE);
  {
    static char deep[200];

    for (i = 0; i < 40; i++)
      deep[i] = '(';
    strcpy (deep + 40, "ls");
    CHECK ("context: nesting past the tracked depth is no context",
	   sugg_parse_context (deep, 42, 42, &ws, &we) == SUGG_CTX_NONE);
  }
}

/* One whole accepted line and the words sugg_command_words reports for
   it, sorted and separated by single spaces ("" for none). */
typedef struct words_case
  {
    const char *line;
    const char *words;
  }
words_case_t;

static const words_case_t words_cases[] =
{
  /* What counting only the first word missed. */
  { "sudo apt update | grep -c x",	"apt grep sudo" },
  { "cat notes.txt | grep -i todo",	"cat grep" },
  { "make # rebuild",			"make" },
  { "a && b || c; d & e |& f",		"a b c d e f" },
  { "make\nmake install",		"make make" },

  /* Assignments, and the words that run the next one. */
  { "FOO=1 BAR=2 make -j8",		"make" },
  { "env A=1 make t",			"env make" },
  { "nice make",			"make nice" },
  { "sudo -u root vim f",		"sudo" },
  { "time -p ls",			"time" },
  { "x=$(date +%s)",			"date" },

  /* Nested commands are commands too. */
  { "echo $(git rev-parse HEAD) `date`",	"date echo git" },
  { "(cd /tmp && ls)",			"cd ls" },
  { "diff <(ls a) <(sort b)",		"diff ls sort" },
  { "echo $(date",			"date echo" },

  /* Compound commands: the reserved words and what they run. */
  { "if grep -q x f; then echo y; fi",	"echo fi grep if then" },
  { "for f in *; do echo $f; done",	"do done echo for" },
  { "case $x in a) echo A;; esac",	"case echo esac" },
  { "{ ls; }",				"ls { }" },
  { "! grep x f",			"! grep" },

  /* What does not separate commands. */
  { "echo 'a | b' \"c; d\"",		"echo" },
  { "echo a\\;b",			"echo" },
  { "git commit -m \"fix | the\"",	"git" },
  { "ls 2>&1 | tee log",		"ls tee" },
  { "cmd >| out; x",			"cmd x" },
  { "echo ${HOME:-/x}; id",		"echo id" },
  { "(( i++ )); ls",			"ls" },
  { "echo $((1+2)); pwd",		"echo pwd" },

  /* Nothing to report. */
  { "# only a comment",			"" },
  { "   ",				"" },
  { "FOO=bar",				"" },

  { 0, 0 }
};

#define WORDS_MAX	16

struct words_seen
{
  int n;
  char w[WORDS_MAX][32];
};

static void
collect_word (const char *word, int len, void *arg)
{
  struct words_seen *s = (struct words_seen *) arg;

  if (s->n < WORDS_MAX && len < 32)
    {
      memcpy (s->w[s->n], word, (size_t) len);
      s->w[s->n][len] = '\0';
    }
  s->n++;		/* counted even when not kept: overflow shows */
}

static void
count_word (const char *word, int len, void *arg)
{
  (void) word;
  (void) len;
  (*(int *) arg)++;
}

/* What the shell does with each command word of a kept line. */
static void
learn_word (const char *word, int len, void *arg)
{
  char name[64];

  if (len <= 0 || len >= (int) sizeof (name))
    return;
  memcpy (name, word, (size_t) len);
  name[len] = '\0';
  sugg_rank_note_use (name);
  sugg_lru_flush ();
  (*(int *) arg)++;
}

static int
cmp_word (const void *a, const void *b)
{
  return strcmp ((const char *) a, (const char *) b);
}

/* The value of a shell word, quoting removed. */
/* ---- the providers: what the popup offers for a line --------------- */

static sugg_list_t plist;

static void
compute (const char *line)
{
  sugg_list_clear (&plist);
  sugg_compute (line, (int) strlen (line), (int) strlen (line), &plist);
}

static int
offered (const char *name)
{
  int i;

  for (i = 0; i < plist.count; i++)
    if (strcmp (plist.items[i].text, name) == 0)
      return 1;
  return 0;
}

/* Every item shown is one of NAMES (a NULL-terminated list), and all of
   them are shown. */
static int
offered_exactly (const char *const *names)
{
  int i, n;

  for (n = 0; names[n]; n++)
    if (offered (names[n]) == 0)
      return 0;
  if (plist.count != n)
    return 0;
  for (i = 0; i < plist.count; i++)
    {
      for (n = 0; names[n]; n++)
	if (strcmp (plist.items[i].text, names[n]) == 0)
	  break;
      if (names[n] == 0)
	return 0;
    }
  return 1;
}

static void
test_compute (void)
{
  static const char *const just_src[] = { "src", 0 };
  static const char *const my_dir[] = { "my dir", 0 };
  static const char *const my_sub[] = { "my sub", 0 };
  static const char *const my_file[] = { "my file.txt", 0 };
  static const char *const alpha[] = { "alpha", 0 };
  static const char *const notes[] = { "notes.txt", 0 };
  char cwd[2048];
  const char *oldhome;
  int i, dirs_lead, ok;

  printf ("\n-- providers: what the popup offers --\n");
  mk_dir ("pc");
  mk_dir ("pc/alpha");
  mk_dir ("pc/beta");
  mk_dir ("pc/my dir");
  mk_dir ("pc/.hidden");
  mk_dir ("pc/src");
  mk_dir ("pc/src/inner");
  mk_dir ("pc/src/my sub");
  mk_file ("pc/notes.txt", 0644);
  mk_file ("pc/my file.txt", 0644);
  mk_file ("pc/main.c", 0644);
  if (getcwd (cwd, sizeof (cwd)) == 0 || chdir (U ("pc")) != 0)
    {
      CHECK ("providers: enter the fixture directory", 0);
      return;
    }
  oldhome = getenv ("HOME");
  setenv ("HOME", U ("pc"), 1);

  fake_path = "";
  sugg_matcher_invalidate ();
  sugg_matcher_add ("zzcomp_one");
  sugg_matcher_add ("zzcomp_two");
  sugg_matcher_add ("cd");
  sugg_matcher_add ("cat");
  sugg_matcher_add ("ls");

  compute ("zzcomp");
  CHECK ("providers: the command word offers commands",
	 plist.mode == SUGG_MODE_CMD && plist.count == 2 &&
	 offered ("zzcomp_one") && offered ("zzcomp_two") &&
	 plist.region_start == 0 && plist.anchor_cols == 6);
  compute ("cat notes.txt | zzcomp_t");
  CHECK ("providers: ... for the command under the cursor",
	 plist.mode == SUGG_MODE_CMD && plist.count == 1 &&
	 offered ("zzcomp_two") && plist.region_start == 16);
  /* More matches than any fixed first batch: the most used is found
     wherever it falls in the alphabet. */
  {
    char nm[32];
    int k;

    for (k = 0; k < 700; k++)
      {
	sprintf (nm, "zzr%03d", k);
	sugg_matcher_add (nm);
      }
    sugg_rank_note_use ("zzr699");
    sugg_rank_note_use ("zzr699");
    compute ("zzr");
    CHECK ("providers: ranked across every match, not the first 512",
	   plist.mode == SUGG_MODE_CMD && plist.count == SUGG_MAX_ITEMS &&
	   strcmp (plist.items[0].text, "zzr699") == 0 &&
	   strcmp (plist.items[1].text, "zzr000") == 0);
  }
  compute ("echo \"zzcomp");
  CHECK ("providers: nothing inside a quoted string",
	 plist.mode == SUGG_MODE_NONE && plist.count == 0);

  compute ("cd ");
  CHECK ("providers: cd offers directories, \"..\" first",
	 plist.mode == SUGG_MODE_CD && plist.count == 5 &&
	 strcmp (plist.items[0].text, "..") == 0 && offered ("alpha") &&
	 offered ("my dir") && offered ("src") && offered ("beta"));
  CHECK ("providers: ... no files, no hidden directories",
	 offered ("notes.txt") == 0 && offered (".hidden") == 0);
  CHECK ("providers: ... listing the current directory",
	 plist.dirpath && strcmp (plist.dirpath, ".") == 0 &&
	 plist.keep && plist.keep[0] == '\0' && plist.region_start == 3);
  compute ("cd sr");
  CHECK ("providers: cd filters by what is typed",
	 plist.mode == SUGG_MODE_CD && offered_exactly (just_src));
  compute ("cd src/");
  CHECK ("providers: cd lists below a '/', replacing after it",
	 plist.mode == SUGG_MODE_CD && offered ("inner") &&
	 offered ("my sub") && plist.region_start == 7 &&
	 strcmp (plist.dirpath, "src/") == 0 && plist.keep[0] == '\0');
  compute ("cd ~/s");
  CHECK ("providers: cd expands a leading ~",
	 plist.mode == SUGG_MODE_CD && offered_exactly (just_src) &&
	 plist.region_start == 5);
  compute ("cd -P al");
  CHECK ("providers: an option before the directory is no argument",
	 plist.mode == SUGG_MODE_CD && offered_exactly (alpha));
  compute ("cd alpha ");
  CHECK ("providers: nothing for a second directory",
	 plist.mode == SUGG_MODE_NONE);
  compute ("cd $HOME/");
  CHECK ("providers: nothing for a directory only the shell can name",
	 plist.mode == SUGG_MODE_NONE);
  sugg_list_clear (&plist);
  sugg_compute ("cd  alpha", 9, 3, &plist);
  CHECK ("providers: nothing in the blanks before an argument",
	 plist.mode == SUGG_MODE_NONE);

  /* A blank inside an argument is part of it: the argument starts at
     the word, not at the blank. */
  compute ("cd my\\ d");
  CHECK ("providers: an escaped blank is inside the argument",
	 plist.mode == SUGG_MODE_CD && offered_exactly (my_dir) &&
	 plist.region_start == 3 && plist.keep[0] == '\0');
  compute ("cd \"src\"/my");
  CHECK ("providers: a quoted directory part is kept and replaced whole",
	 plist.mode == SUGG_MODE_CD && offered_exactly (my_sub) &&
	 plist.region_start == 3 && strcmp (plist.keep, "src/") == 0 &&
	 strcmp (plist.dirpath, "src/") == 0);
  compute ("cd src/my\\ s");
  CHECK ("providers: ... and so is an escaped one",
	 plist.mode == SUGG_MODE_CD && offered_exactly (my_sub) &&
	 plist.region_start == 3 && strcmp (plist.keep, "src/") == 0);
  compute ("cd \"my d");
  CHECK ("providers: nothing while a quote is open",
	 plist.mode == SUGG_MODE_NONE);
  sugg_list_clear (&plist);
  sugg_compute ("cd my\\ dir", 10, 7, &plist);
  CHECK ("providers: nothing for a quoted word the cursor is inside",
	 plist.mode == SUGG_MODE_NONE);

  compute ("cat ");
  dirs_lead = plist.count > 4;
  for (i = 0; dirs_lead && i < plist.count; i++)
    if ((i < 4) != (sugg_icon_dir_p (plist.items[i].icon) != 0))
      dirs_lead = 0;
  CHECK ("providers: a file argument offers directories, then files",
	 plist.mode == SUGG_MODE_FILE && plist.count == 7 && dirs_lead &&
	 offered ("notes.txt") && offered ("main.c") &&
	 offered ("..") == 0);
  compute ("cat my\\ f");
  CHECK ("providers: a file name with an escaped blank",
	 plist.mode == SUGG_MODE_FILE && offered_exactly (my_file) &&
	 plist.region_start == 4);
  compute ("cat > no");
  CHECK ("providers: a redirection's target is a file argument",
	 plist.mode == SUGG_MODE_FILE && offered_exactly (notes) &&
	 plist.region_start == 6);
  compute ("cat src/my");
  CHECK ("providers: a file argument below a '/'",
	 plist.mode == SUGG_MODE_FILE && offered_exactly (my_sub) &&
	 plist.region_start == 8);

  compute ("ls -");
  ok = plist.mode == SUGG_MODE_ARG && plist.count > 3;
  for (i = 0; ok && i < plist.count; i++)
    if (plist.items[i].text[0] != '-' || plist.items[i].desc == 0)
      ok = 0;
  CHECK ("providers: flags, each with its description", ok);
  compute ("zzcomp_one --");
  CHECK ("providers: an unknown command gets the universal options",
	 plist.mode == SUGG_MODE_ARG && offered ("--help"));
  compute ("zzcomp_one x");
  CHECK ("providers: an unknown command's argument gets nothing",
	 plist.mode == SUGG_MODE_NONE);

  sugg_list_clear (&plist);
  CHECK ("providers: a cleared list is empty",
	 plist.count == 0 && plist.mode == SUGG_MODE_NONE &&
	 plist.dirpath == 0 && plist.keep == 0);

  /* Steady state: the caches are warm, as they are from the second
     keystroke of a word on. */
  {
    static const char *const lines[] = { "zzcomp", "cd ", "cat ", "ls -" };
    double t0, per;
    int k, r;

    for (k = 0; k < 4; k++)
      {
	char name[160];

	t0 = now_ns ();
	for (r = 0; r < 2000; r++)
	  compute (lines[k]);
	per = (now_ns () - t0) / 2000 / 1000.0;
	sprintf (name, "providers: \"%s\" computed in %.2f us "
		 "(under 1 ms)", lines[k], per);
	CHECK (name, per < 1000.0);
      }
    sugg_list_clear (&plist);
  }

  if (oldhome)
    setenv ("HOME", oldhome, 1);
  else
    unsetenv ("HOME");
  if (chdir (cwd) != 0)
    perror ("chdir");
}

static void
test_word_value (void)
{
  static const struct
  {
    const char *line;
    int p, partial;
    const char *want;		/* 0: the value is not known */
    int next;
  }
  cases[] =
  {
    { "cd src", 3, 0, "src", 6 },
    { "cd src;make", 3, 0, "src", 6 },
    { "cd 'my dir' x", 3, 0, "my dir", 11 },
    { "cd \"my dir\"/sub", 3, 0, "my dir/sub", 15 },
    { "cd my\\ dir", 3, 0, "my dir", 10 },
    { "cd \"a\\\"b\"", 3, 0, "a\"b", 9 },
    { "cd \"a\\b\"", 3, 0, "a\\b", 8 },
    { "cd 'a\\b'", 3, 0, "a\\b", 8 },
    { "cd ~/src", 3, 0, "~/src", 8 },
    { "cd $HOME/src", 3, 0, 0, 12 },
    { "cd \"$HOME\"", 3, 0, 0, 10 },
    { "cd '$HOME'", 3, 0, "$HOME", 10 },
    { "cd src*", 3, 0, 0, 7 },
    { "cd 's*'", 3, 0, "s*", 7 },
    { "cd $(pwd)/x y", 3, 0, 0, 11 },
    { "cd \"my d", 3, 0, 0, 8 },
    { "cd \"my d", 3, 1, "my d", 8 },
    { "cd 'x", 3, 1, "x", 5 },
    { "cd ;", 3, 0, "", 3 },
    { "cd ", 3, 0, "", 3 },
  };
  char out[64];
  int i, n, next, ok;

  ok = 1;
  for (i = 0; i < (int)(sizeof (cases) / sizeof (cases[0])); i++)
    {
      n = sugg_word_value (cases[i].line, (int) strlen (cases[i].line),
			   cases[i].p, cases[i].partial, out, (int) sizeof (out),
			   &next);
      if (cases[i].want ? (n != (int) strlen (cases[i].want)
			   || strcmp (out, cases[i].want) != 0)
			: n != -1)
	{
	  printf ("      word_value (%s) = %d '%s'\n", cases[i].line, n,
		  n >= 0 ? out : "");
	  ok = 0;
	}
      if (next != cases[i].next)
	{
	  printf ("      word_value (%s): next %d, not %d\n", cases[i].line,
		  next, cases[i].next);
	  ok = 0;
	}
    }
  CHECK ("word value: quotes and escapes removed as the shell would", ok);
  CHECK ("word value: a value too big for the buffer is not known",
	 sugg_word_value ("cd abcdef", 9, 3, 0, out, 4, &next) == -1
	 && sugg_word_value ("cd abc", 6, 3, 0, out, 4, &next) == 3);
}

static void
test_command_words (void)
{
  struct words_seen s;
  char got[WORDS_MAX * 33], name[1024];
  int i, j, r, bad = 0;

  printf ("\n-- context: every command word of an accepted line --\n");
  for (i = 0; words_cases[i].line; i++)
    {
      const words_case_t *c = &words_cases[i];

      s.n = 0;
      r = sugg_command_words (c->line, (int) strlen (c->line),
			      collect_word, &s);
      got[0] = '\0';
      if (s.n <= WORDS_MAX)
	{
	  qsort (s.w, (size_t) s.n, sizeof (s.w[0]), cmp_word);
	  for (j = 0; j < s.n; j++)
	    {
	      if (j)
		strcat (got, " ");
	      strcat (got, s.w[j]);
	    }
	}
      if (r != s.n || strcmp (got, c->words) != 0)
	{
	  bad++;
	  sprintf (name, "words: \"%s\" -> \"%s\" (got \"%s\", %d)",
		   c->line, c->words, got, r);
	  CHECK (name, 0);
	}
    }
  CHECK ("words: every case in the table", bad == 0);

  s.n = 0;
  CHECK ("words: bad arguments report nothing",
	 sugg_command_words (0, 5, collect_word, &s) == 0
	 && sugg_command_words ("ls", 0, collect_word, &s) == 0
	 && sugg_command_words ("ls", 2, (sugg_cmdword_fn *) 0, &s) == 0
	 && s.n == 0);
}

/* It runs on every keystroke that changes the line. */
static void
bench_context (void)
{
  static const char line[] =
    "FOO=1 sudo env BAR=2 make -j8 install 2>&1 | tee build.log "
    "&& grep -c warning build.log; echo \"$(date +%s) done\" | wc -";
  double t0, t1, ns;
  int r, ws, we, n = (int) strlen (line), hits = 0;

  printf ("\n-- benchmark: context parsing --\n");
  t0 = now_ns ();
  for (r = 0; r < 200000; r++)
    hits += sugg_parse_context (line, n, n, &ws, &we);
  t1 = now_ns ();
  ns = (t1 - t0) / 200000.0;
  printf ("context of a %d-byte line: %.0f ns (%d)\n", n, ns, hits);
  CHECK ("bench: a long line's context in under 5 us", ns < 5000.0);

  /* Once per accepted line, from the first redisplay of the next. */
  hits = 0;
  t0 = now_ns ();
  for (r = 0; r < 200000; r++)
    (void) sugg_command_words (line, n, count_word, &hits);
  t1 = now_ns ();
  ns = (t1 - t0) / 200000.0;
  printf ("command words of a %d-byte line: %.0f ns (%d words)\n",
	  n, ns, hits / 200000);
  CHECK ("bench: a long line's command words in under 5 us", ns < 5000.0);

  /* A pasted script can make one line long: the walk must stay linear.
     A quadratic one takes seconds here. */
  {
    static char big[65536 + 1];
    int k;

    for (k = 0; k + 4 <= 65536; k += 4)
      memcpy (big + k, "a | ", 4);
    big[k] = '\0';
    hits = 0;
    t0 = now_ns ();
    (void) sugg_command_words (big, k, count_word, &hits);
    t1 = now_ns ();
    printf ("command words of a 64 KiB line: %.3f ms (%d words)\n",
	    (t1 - t0) / 1e6, hits);
    CHECK ("bench: a 64 KiB line's command words in under 20 ms",
	   (t1 - t0) < 20e6 && hits == 16384);

    /* The same line with every command a new name, learnt the way the
       shell learns a kept line: each word into the ranking table, the
       result cache emptied after each.  The worst a line can cost at
       the start of the next. */
    for (k = 0; k + 8 <= 65536; k += 8)
      sprintf (big + k, "c%04d | ", k / 8);
    big[k] = '\0';
    hits = 0;
    t0 = now_ns ();
    (void) sugg_command_words (big, k, learn_word, &hits);
    t1 = now_ns ();
    printf ("learning a 64 KiB line of %d new names: %.3f ms "
	    "(%d ranked)\n", hits, (t1 - t0) / 1e6, sugg_rank_count ());
    CHECK ("bench: learning a 64 KiB line in under 50 ms",
	   (t1 - t0) < 50e6 && hits == 8192);
  }
}

int
main (void)
{
  int status;

  setup_root ();
  printf ("scratch directory: %s\n", unit_root);

  test_hash ();
  test_noise ();
  test_matcher_basic ();
  test_matcher_path_rebuild ();
  test_matcher_shell ();
  test_dircache ();
  test_dircache_identity ();
  test_matcher_revalidate_quiet ();
  test_lru ();
  test_fileicons ();
  test_ranking ();
  test_ranking_dirs ();
  test_ranking_bounded ();
  test_rank_top ();
  test_fuzzy_distance ();
  test_fuzzy_lookup ();
  test_descriptions ();
  test_context ();
  test_command_words ();
  test_word_value ();
  test_compute ();
  bench_50k ();
  bench_descriptions ();
  bench_context ();

  status = harness_report (0);
  printf ("memory at exit: %.2f MiB live, peak %.2f MiB\n",
	  mem_live / 1048576.0, mem_peak / 1048576.0);
  if (own_root)
    {
      /* The root came from mkdtemp, so its name is safe to hand to rm. */
      char cmd[1200];

      sprintf (cmd, "rm -rf '%s'", unit_root);
      if (system (cmd) != 0)
	printf ("could not remove %s\n", unit_root);
    }
  return status;
}
