/* pkgmgr_test.c -- unit tests for the pkg builtin's command builder.

   pkgmgr.c only builds strings; nothing in it runs a command.  That
   makes every decision it takes checkable here without a package
   manager, a network or root: what is quoted, what carries the
   package manager's assume-yes option, where sudo goes, and what the
   download database expands to.

   Compiles pkgmgr.c standalone by providing the three symbols it takes
   from the shell (get_string_value and the xmalloc pair).  The
   allocation stubs count live blocks, so a builder that leaks, or a
   caller contract that no longer matches, shows up as a non-zero
   balance at the end.

   Build and run:  see tests/intellisense/run.sh                       */

#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "pkgmgr.h"

/* ---------------- the symbols pkgmgr.c imports ---------------- */

static char *test_path = "/usr/bin:/bin";
static long live_blocks = 0;

char *
get_string_value (const char *name)
{
  if (strcmp (name, "PATH") == 0)
    return test_path;
  return 0;
}

void *
sh_xmalloc (size_t n, const char *file, int line)
{
  void *p;

  (void)file;
  (void)line;
  p = malloc (n ? n : 1);
  if (p == 0)
    abort ();
  live_blocks++;
  return p;
}

void
sh_xfree (void *p, const char *file, int line)
{
  (void)file;
  (void)line;
  if (p)
    {
      live_blocks--;
      free (p);
    }
}

/* Release a string the module handed over, through the same stubs. */
static void
release (char *s)
{
  sh_xfree (s, __FILE__, __LINE__);
}

/* ---------------- reporting ---------------- */

static int t_pass = 0, t_fail = 0;

#define CHECK(name, cond)						\
  do {									\
    if (cond) { t_pass++; printf ("PASS  %s\n", (name)); }		\
    else      { t_fail++; printf ("FAIL  %s\n", (name)); }		\
  } while (0)

static int
has (const char *s, const char *needle)
{
  return s && strstr (s, needle) != 0;
}

/* "sudo " when this process is not root, exactly as the module decides. */
static const char *
sudo_expected (void)
{
  return geteuid () == 0 ? "" : "sudo ";
}

static const pkg_backend_t backends[] =
{
  PKG_APT, PKG_DNF, PKG_YUM, PKG_PACMAN, PKG_ZYPPER, PKG_APK
};
#define N_BACKENDS ((int)(sizeof (backends) / sizeof (backends[0])))

/* Every entry of the download database, by one of its names. */
static const char *const dl_names[] =
{
  "steam", "vscode", "google chrome", "discord", "spotify", "postman",
  "vlc", "obs", "slack", "telegram", "firefox", "thunderbird", "gimp",
  "inkscape", "blender", "audacity", "kdenlive", "libreoffice",
  "notepad++", "sublime", "intellij", "pycharm", "android studio",
  "node", "docker", "brave", "zoom", "skype", "figma", "htop"
};
#define N_DL_NAMES ((int)(sizeof (dl_names) / sizeof (dl_names[0])))

/* ---------------- quoting ---------------- */

static void
test_quoting (void)
{
  char *q, *c;

  q = pkg_shell_quote ("vlc");
  CHECK ("quote: plain name in single quotes", q && strcmp (q, "'vlc'") == 0);
  release (q);

  q = pkg_shell_quote ("it's");
  CHECK ("quote: embedded single quote closed and escaped",
	 q && strcmp (q, "'it'\\''s'") == 0);
  release (q);

  /* A name is data, never shell syntax. */
  c = pkg_cmd_install (PKG_APT, "x; rm -rf ~");
  CHECK ("quote: metacharacters stay inside one quoted word",
	 has (c, "'x; rm -rf ~'"));
  release (c);

  c = pkg_cmd_info (PKG_DNF, "$(id)");
  CHECK ("quote: command substitution is not live in a query",
	 has (c, "'$(id)'"));
  release (c);
}

/* ---------------- assume-yes ---------------- */

static void
test_no_yes_by_default (void)
{
  char *c;
  int i, clean, quoted, complete;

  pkg_set_assume_yes (0);
  clean = quoted = complete = 1;
  for (i = 0; i < N_BACKENDS; i++)
    {
      char *cmds[3];
      int k;

      cmds[0] = pkg_cmd_install (backends[i], "vlc");
      cmds[1] = pkg_cmd_update (backends[i], "vlc");
      cmds[2] = pkg_cmd_remove (backends[i], "vlc");
      for (k = 0; k < 3; k++)
	{
	  c = cmds[k];
	  if (c == 0)
	    {
	      complete = 0;
	      continue;
	    }
	  /* The package manager has to get to show its transaction. */
	  if (has (c, " -y") || has (c, "--noconfirm") || has (c, "--yes"))
	    clean = 0;
	  if (has (c, "'vlc'") == 0)
	    quoted = 0;
	  release (c);
	}
    }
  CHECK ("yes: every backend builds install, update and remove", complete);
  CHECK ("yes: nothing carries an assume-yes option by default", clean);
  CHECK ("yes: every command carries the quoted package", quoted);
}

static void
test_yes_when_asked (void)
{
  char *c;

  pkg_set_assume_yes (1);

  c = pkg_cmd_install (PKG_APT, "vlc");
  CHECK ("yes: apt install -y", has (c, "apt-get install -y 'vlc'"));
  release (c);

  c = pkg_cmd_update (PKG_APT, "vlc");
  CHECK ("yes: apt upgrade -y",
	 has (c, "apt-get install --only-upgrade -y 'vlc'"));
  release (c);

  c = pkg_cmd_remove (PKG_DNF, "vlc");
  CHECK ("yes: dnf remove -y", has (c, "dnf remove -y 'vlc'"));
  release (c);

  c = pkg_cmd_install (PKG_YUM, "vlc");
  CHECK ("yes: yum install -y", has (c, "yum install -y 'vlc'"));
  release (c);

  c = pkg_cmd_install (PKG_ZYPPER, "vlc");
  CHECK ("yes: zypper install -y", has (c, "zypper install -y 'vlc'"));
  release (c);

  c = pkg_cmd_install (PKG_PACMAN, "vlc");
  CHECK ("yes: pacman takes --noconfirm, not -y",
	 has (c, "pacman -S --needed --noconfirm 'vlc'") && !has (c, " -y"));
  release (c);

  c = pkg_cmd_install (PKG_APK, "vlc");
  CHECK ("yes: apk has nothing to add", has (c, "apk add 'vlc'")
	 && !has (c, " -y") && !has (c, "--noconfirm"));
  release (c);

  /* The setting is a switch, not a one-way latch. */
  pkg_set_assume_yes (0);
  c = pkg_cmd_install (PKG_APT, "vlc");
  CHECK ("yes: turning it off again takes effect", !has (c, " -y"));
  release (c);
}

/* ---------------- backend specifics ---------------- */

static void
test_pacman_no_partial_upgrade (void)
{
  char *c;

  c = pkg_cmd_install (PKG_PACMAN, "vlc");
  CHECK ("pacman: install is -S --needed", has (c, "pacman -S --needed"));
  CHECK ("pacman: install never refreshes without upgrading (-Sy)",
	 !has (c, "-Sy "));
  release (c);
}

static void
test_sudo_placement (void)
{
  char *c, want[128];
  int i, ok_q;

  c = pkg_cmd_install (PKG_APT, "vlc");
  snprintf (want, sizeof (want), "%sapt-get update && %sapt-get install 'vlc'",
	    sudo_expected (), sudo_expected ());
  CHECK ("sudo: both apt steps carry the prefix", c && strcmp (c, want) == 0);
  release (c);

  /* Read-only queries never ask for a password. */
  ok_q = 1;
  for (i = 0; i < N_BACKENDS; i++)
    {
      c = pkg_cmd_info (backends[i], "vlc");
      if (has (c, "sudo"))
	ok_q = 0;
      release (c);
      c = pkg_cmd_installed_query (backends[i], "vlc");
      if (has (c, "sudo"))
	ok_q = 0;
      release (c);
      c = pkg_cmd_available_query (backends[i], "vlc");
      if (has (c, "sudo"))
	ok_q = 0;
      release (c);
    }
  CHECK ("sudo: no query runs under sudo", ok_q);
}

static void
test_no_markers_left (void)
{
  char *c;
  int i, ok;

  /* A template marker that survives expansion would reach the shell
     as literal text: "@Y@" is a command-not-found at best. */
  ok = 1;
  for (i = 0; i < N_BACKENDS; i++)
    {
      int yes;

      for (yes = 0; yes <= 1; yes++)
	{
	  pkg_set_assume_yes (yes);
	  c = pkg_cmd_install (backends[i], "vlc");
	  if (c == 0 || strchr (c, '@'))
	    ok = 0;
	  release (c);
	  c = pkg_cmd_update (backends[i], "vlc");
	  if (c == 0 || strchr (c, '@'))
	    ok = 0;
	  release (c);
	  c = pkg_cmd_remove (backends[i], "vlc");
	  if (c == 0 || strchr (c, '@'))
	    ok = 0;
	  release (c);
	  c = pkg_cmd_info (backends[i], "vlc");
	  if (c && strchr (c, '@'))
	    ok = 0;
	  release (c);
	  c = pkg_repo_setup_cmd (backends[i], "google chrome");
	  if (c && strchr (c, '@'))
	    ok = 0;
	  release (c);
	}
    }
  pkg_set_assume_yes (0);
  CHECK ("templates: no marker survives in any package manager command", ok);
}

/* ---------------- name resolution ---------------- */

static void
test_resolution (void)
{
  char *p;

  p = pkg_resolve_name ("visual studio code", PKG_APT);
  CHECK ("resolve: visual studio code -> code on apt",
	 p && strcmp (p, "code") == 0);
  release (p);

  p = pkg_resolve_name ("Google Chrome", PKG_APT);
  CHECK ("resolve: case-insensitive, chrome -> google-chrome-stable",
	 p && strcmp (p, "google-chrome-stable") == 0);
  release (p);
}

/* One spelling table serves every operation.  Pairs of a spelling and
   the name it stands for; each must reach the same package, download
   and vendor repository as the name itself.  The three used to keep a
   list each: "code" reached the download but not Microsoft's
   repository, "docker ce" the package but not Docker's. */
static const char *const spelling_pairs[][2] =
{
  { "VS Code", "visual studio code" },
  { "code", "visual studio code" },
  { "Microsoft Visual Studio Code", "visual studio code" },
  { "chrome browser", "google chrome" },
  { "Chrome", "google chrome" },
  { "docker-ce", "docker" },
  { "docker engine", "docker" },
  { "brave browser", "brave" },
  { "Mozilla Firefox", "firefox" },
  { "python3", "python" },
  { "java", "openjdk" },
  { "spotify-client", "spotify" },
  { "telegram-desktop", "telegram" },
  { "obs", "obs studio" },
  { "node js", "node" }
};
#define N_SPELLING_PAIRS \
  ((int)(sizeof (spelling_pairs) / sizeof (spelling_pairs[0])))

static int
same_string (const char *a, const char *b)
{
  if (a == 0 || b == 0)
    return a == b;
  return strcmp (a, b) == 0;
}

static void
test_spellings (void)
{
  int i, k, ok_pkg, ok_dl, ok_repo;
  char *a, *b, *c;

  ok_pkg = ok_dl = ok_repo = 1;
  for (i = 0; i < N_SPELLING_PAIRS; i++)
    {
      const char *spelt = spelling_pairs[i][0];
      const char *name = spelling_pairs[i][1];

      for (k = 0; k < N_BACKENDS; k++)
	{
	  a = pkg_resolve_name (spelt, backends[k]);
	  b = pkg_resolve_name (name, backends[k]);
	  if (same_string (a, b) == 0)
	    {
	      ok_pkg = 0;
	      printf ("      %s / %s on %s: %s vs %s\n", spelt, name,
		      pkg_backend_name (backends[k]), a ? a : "(none)",
		      b ? b : "(none)");
	    }
	  release (a);
	  release (b);
	  a = pkg_repo_setup_cmd (backends[k], spelt);
	  b = pkg_repo_setup_cmd (backends[k], name);
	  if (same_string (a, b) == 0)
	    ok_repo = 0;
	  release (a);
	  release (b);
	}
      if (same_string (pkg_download_match (spelt),
		       pkg_download_match (name)) == 0)
	ok_dl = 0;
      if (same_string (pkg_repo_vendor (spelt), pkg_repo_vendor (name)) == 0)
	ok_repo = 0;
    }
  CHECK ("spellings: a spelling reaches its software's package everywhere",
	 ok_pkg);
  CHECK ("spellings: ... and its download", ok_dl);
  CHECK ("spellings: ... and its vendor's repository", ok_repo);

  CHECK ("spellings: code reaches Microsoft's repository",
	 same_string (pkg_repo_vendor ("code"), "Microsoft"));
  c = pkg_repo_setup_cmd (PKG_DNF, "chrome browser");
  CHECK ("spellings: chrome browser reaches Google's rpm repository",
	 has (c, "dl.google.com/linux/chrome/rpm"));
  release (c);

  /* Arch's own package is "code"; Microsoft's build is in the AUR,
     which pacman cannot install from, and "code" used to be resolved
     to it once it became a spelling. */
  a = pkg_resolve_name ("code", PKG_PACMAN);
  CHECK ("spellings: code stays code on pacman", same_string (a, "code"));
  release (a);

  /* A spelling is a name for people: with no package row, what the
     user typed is the package name, not the table's name for it. */
  a = pkg_resolve_name ("idea", PKG_APT);
  CHECK ("spellings: no package row, so the user's own word is used",
	 same_string (a, "idea"));
  release (a);
  CHECK ("spellings: ... while the download still knows it",
	 same_string (pkg_download_match ("idea"), "intellij idea"));

  /* Notepadqq is an editor of its own, not Notepad++. */
  CHECK ("spellings: notepadqq is not taken for notepad++",
	 pkg_download_match ("notepadqq") == 0);
}

static void
test_apk_names (void)
{
  char *p;

  p = pkg_resolve_name ("build essential", PKG_APK);
  CHECK ("apk: build essential -> build-base", same_string (p, "build-base"));
  release (p);
  p = pkg_resolve_name ("docker", PKG_APK);
  CHECK ("apk: docker -> docker, not Docker's docker-ce",
	 same_string (p, "docker"));
  release (p);
  p = pkg_resolve_name ("docker compose", PKG_APK);
  CHECK ("apk: docker compose -> docker-cli-compose",
	 same_string (p, "docker-cli-compose"));
  release (p);
  p = pkg_resolve_name ("google chrome", PKG_APK);
  CHECK ("apk: chrome is not packaged", p == 0);
  release (p);
  p = pkg_resolve_name ("vlc media player", PKG_APK);
  CHECK ("apk: a name with no apk field takes the generic one",
	 same_string (p, "vlc"));
  release (p);
}

/* The vendor repositories.  The dnf recipes were unreachable until
   install stopped taking the download everywhere, and every one used
   dnf config-manager --add-repo, which DNF5 (Fedora's dnf since 41)
   does not have; Chrome's added no signing key on dnf or zypper. */
static void
test_repo_recipes (void)
{
  static const char *const vendors[] =
  {
    "google chrome", "visual studio code", "docker", "brave"
  };
  int i, ok_file, ok_tool;
  char *c;

  ok_file = ok_tool = 1;
  for (i = 0; i < (int)(sizeof (vendors) / sizeof (vendors[0])); i++)
    {
      c = pkg_repo_setup_cmd (PKG_DNF, vendors[i]);
      if (!has (c, "/etc/yum.repos.d/"))
	ok_file = 0;
      if (c == 0 || has (c, "config-manager"))
	ok_tool = 0;
      release (c);
      c = pkg_repo_setup_cmd (PKG_YUM, vendors[i]);
      if (!has (c, "/etc/yum.repos.d/"))
	ok_file = 0;
      release (c);
    }
  CHECK ("recipes: dnf and yum get a repository file in yum.repos.d",
	 ok_file);
  CHECK ("recipes: none needs dnf config-manager", ok_tool);

  c = pkg_repo_setup_cmd (PKG_DNF, "google chrome");
  CHECK ("recipes: chrome on dnf imports Google's key, and checks it",
	 has (c, "rpm --import https://dl.google.com/linux/linux_signing_key")
	 && has (c, "gpgcheck=1"));
  release (c);
  c = pkg_repo_setup_cmd (PKG_ZYPPER, "chrome");
  CHECK ("recipes: chrome on zypper imports Google's key",
	 has (c, "rpm --import https://dl.google.com/linux/linux_signing_key"));
  release (c);
  c = pkg_repo_setup_cmd (PKG_PACMAN, "google chrome");
  CHECK ("recipes: none for pacman", c == 0);
  release (c);
}

/* ---------------- download database ---------------- */

static void
test_download_db (void)
{
  char *cmds[PKG_DOWNLOAD_MAX_CMDS], *c, want[128];
  int n, i, k, ok_all, ok_markers, ok_remove;

  n = pkg_download_cmds ("certainly not a real program", cmds,
			 PKG_DOWNLOAD_MAX_CMDS);
  CHECK ("download: unknown name yields nothing", n == 0);

  ok_all = ok_markers = ok_remove = 1;
  for (i = 0; i < N_DL_NAMES; i++)
    {
      int yes;

      for (yes = 0; yes <= 1; yes++)
	{
	  pkg_set_assume_yes (yes);
	  n = pkg_download_cmds (dl_names[i], cmds, PKG_DOWNLOAD_MAX_CMDS);
	  if (n < 1)
	    ok_all = 0;
	  for (k = 0; k < n; k++)
	    {
	      if (strchr (cmds[k], '@'))
		ok_markers = 0;
	      release (cmds[k]);
	    }
	  c = pkg_download_remove_cmd (dl_names[i]);
	  if (c == 0 || strchr (c, '@'))
	    ok_remove = 0;
	  release (c);
	}
    }
  pkg_set_assume_yes (0);
  CHECK ("download: every database entry answers to its name", ok_all);
  CHECK ("download: no marker survives in any install command", ok_markers);
  CHECK ("download: every entry has a remove command, fully expanded",
	 ok_remove);

  n = pkg_download_cmds ("VS Code", cmds, PKG_DOWNLOAD_MAX_CMDS);
  snprintf (want, sizeof (want), "%ssnap install code --classic",
	    sudo_expected ());
  CHECK ("download: alias resolves, sudo only when not root",
	 n == 1 && strcmp (cmds[0], want) == 0);
  for (k = 0; k < n; k++)
    release (cmds[k]);

  c = pkg_download_remove_cmd ("steam");
  snprintf (want, sizeof (want), "%ssnap remove steam", sudo_expected ());
  CHECK ("download: snap remove follows the sudo rule",
	 c && strcmp (c, want) == 0);
  release (c);

  c = pkg_download_update_cmd ("steam");
  snprintf (want, sizeof (want), "%ssnap refresh steam", sudo_expected ());
  CHECK ("download: snap refresh follows the sudo rule",
	 c && strcmp (c, want) == 0);
  release (c);
}

static void
test_download_chrome (void)
{
  char *cmds[PKG_DOWNLOAD_MAX_CMDS], *c, *joined;
  int n, k;

  pkg_set_assume_yes (0);
  n = pkg_download_cmds ("google chrome", cmds, PKG_DOWNLOAD_MAX_CMDS);
  CHECK ("chrome: one command, so a failed step cannot strand a file",
	 n == 1);
  c = n >= 1 ? cmds[0] : 0;
  CHECK ("chrome: downloads into a private mktemp -d directory",
	 has (c, "d=$(mktemp -d)"));
  CHECK ("chrome: the directory is removed however the step ends",
	 has (c, "trap 'rm -rf \"$d\"' EXIT"));
  CHECK ("chrome: no fixed /tmp file name", !has (c, "/tmp/"));
  CHECK ("chrome: refuses anything but amd64 Debian/Ubuntu",
	 has (c, "dpkg --print-architecture") && has (c, "= amd64 ]"));
  CHECK ("chrome: apt asks unless -y",
	 has (c, "apt-get install \"$d/google-chrome.deb\""));
  CHECK ("chrome: runs in a subshell so the trap stays local",
	 c && c[0] == '(' && c[strlen (c) - 1] == ')');
  for (k = 0; k < n; k++)
    release (cmds[k]);

  pkg_set_assume_yes (1);
  n = pkg_download_cmds ("google chrome", cmds, PKG_DOWNLOAD_MAX_CMDS);
  CHECK ("chrome: -y reaches apt",
	 n == 1 && has (cmds[0], "apt-get install -y \"$d/google-chrome.deb\""));
  for (k = 0; k < n; k++)
    release (cmds[k]);

  c = pkg_download_remove_cmd ("chrome");
  CHECK ("chrome: remove carries -y when asked",
	 has (c, "apt-get remove -y google-chrome-stable"));
  release (c);
  pkg_set_assume_yes (0);

  joined = pkg_download_joined_cmd ("google chrome");
  n = pkg_download_cmds ("google chrome", cmds, PKG_DOWNLOAD_MAX_CMDS);
  CHECK ("chrome: the joined form of a single command is that command",
	 joined && n == 1 && strcmp (joined, cmds[0]) == 0);
  for (k = 0; k < n; k++)
    release (cmds[k]);
  release (joined);

  c = pkg_download_check_cmd ("google chrome");
  CHECK ("chrome: the installed check is the strict dpkg-query test",
	 has (c, "dpkg-query") && has (c, "install ok installed")
	 && !has (c, "sudo"));
  release (c);
}

/* ---------------- tool detection ---------------- */

static char scratch[512];

static int
make_scratch (void)
{
  const char *base;

  base = getenv ("INTELLISENSE_TEST_TMP");
  if (base && *base && strlen (base) < 400)
    {
      snprintf (scratch, sizeof (scratch), "%s/pkgmgr", base);
      if (mkdir (scratch, 0700) == 0)
	return 1;
    }
  snprintf (scratch, sizeof (scratch), "/tmp/pkgmgr_test.XXXXXX");
  return mkdtemp (scratch) != 0;
}

static void
put_file (const char *name, int mode)
{
  char p[640];
  int fd;

  snprintf (p, sizeof (p), "%s/%s", scratch, name);
  fd = open (p, O_WRONLY | O_CREAT | O_EXCL, 0600);
  if (fd >= 0)
    close (fd);
  chmod (p, mode);
}

static void
test_tool_present (void)
{
  char p[640], path[1300];

  if (make_scratch () == 0)
    {
      CHECK ("tools: scratch directory", 0);
      return;
    }
  put_file ("fake-tool", 0755);
  put_file ("not-executable", 0644);
  snprintf (p, sizeof (p), "%s/a-directory", scratch);
  mkdir (p, 0755);

  snprintf (path, sizeof (path), "/nonexistent-dir:%s", scratch);
  test_path = path;
  CHECK ("tools: an executable file on PATH is found",
	 pkg_tool_present ("fake-tool") == 1);
  CHECK ("tools: a non-executable file is not a tool",
	 pkg_tool_present ("not-executable") == 0);
  CHECK ("tools: a directory is not a tool",
	 pkg_tool_present ("a-directory") == 0);
  CHECK ("tools: an absent name is not found",
	 pkg_tool_present ("no-such-tool") == 0);
  test_path = "/usr/bin:/bin";

  snprintf (p, sizeof (p), "%s/fake-tool", scratch);
  unlink (p);
  snprintf (p, sizeof (p), "%s/not-executable", scratch);
  unlink (p);
  snprintf (p, sizeof (p), "%s/a-directory", scratch);
  rmdir (p);
  rmdir (scratch);
}

/* A download is used by install only where it can run: Chrome's .deb
   on apt, a snap where the snap tool is on PATH. */
static void
test_download_usable (void)
{
  char path[1300];
  int k, ok;

  CHECK ("usable: chrome's download needs apt",
	 pkg_download_backend ("chrome") == PKG_APT);
  ok = 1;
  for (k = 0; k < N_BACKENDS; k++)
    if (pkg_download_usable ("google chrome", backends[k])
	!= (backends[k] == PKG_APT))
      ok = 0;
  CHECK ("usable: chrome's .deb on apt only", ok);
  CHECK ("usable: a snap needs no package manager",
	 pkg_download_backend ("steam") == PKG_NONE);
  CHECK ("usable: an unknown name is not",
	 pkg_download_usable ("certainly not a real program", PKG_APT) == 0);

  if (make_scratch () == 0)
    {
      CHECK ("usable: scratch directory", 0);
      return;
    }
  test_path = scratch;
  CHECK ("usable: no snap tool, no snap",
	 pkg_download_usable ("steam", PKG_APT) == 0);
  put_file ("snap", 0755);
  ok = 1;
  for (k = 0; k < N_BACKENDS; k++)
    if (pkg_download_usable ("steam", backends[k]) == 0)
      ok = 0;
  CHECK ("usable: with the snap tool, a snap on every system", ok);
  snprintf (path, sizeof (path), "%s/snap", scratch);
  unlink (path);
  rmdir (scratch);
  test_path = "/usr/bin:/bin";
}

int
main (void)
{
  test_quoting ();
  test_no_yes_by_default ();
  test_yes_when_asked ();
  test_pacman_no_partial_upgrade ();
  test_sudo_placement ();
  test_no_markers_left ();
  test_resolution ();
  test_spellings ();
  test_apk_names ();
  test_repo_recipes ();
  test_download_db ();
  test_download_chrome ();
  test_tool_present ();
  test_download_usable ();

  CHECK ("memory: every string handed over was released, none leaked",
	 live_blocks == 0);
  if (live_blocks != 0)
    printf ("      live blocks: %ld\n", live_blocks);

  printf ("\n%d passed, %d failed\n", t_pass, t_fail);
  return t_fail ? 1 : 0;
}
