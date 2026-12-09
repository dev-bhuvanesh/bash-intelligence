/* pkgmgr.c -- Bash software management assistant: distribution and
   package-manager detection, common-name resolution, and command
   generation. */

/* Copyright (C) 2026 Free Software Foundation, Inc.

   This file is part of GNU Bash, the Bourne Again SHell.

   Bash is free software: you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.

   Bash is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with Bash.  If not, see <http://www.gnu.org/licenses/>.

   No command is ever run from this file: it only decides which tool
   is in charge, what a piece of software is called there, and what
   the command line would be.  Running it is the builtin's job, and
   only after the user has confirmed. */

#include "config.h"

#include "bashtypes.h"
#include "posixstat.h"

#if defined (HAVE_UNISTD_H)
#  include <unistd.h>
#endif

#include <stdio.h>
#include <string.h>
#include <ctype.h>

#include "bashansi.h"
#include "shell.h"
#include "pkgmgr.h"

/* ------------------------------------------------------------------ */
/*			Distribution detection			      */
/* ------------------------------------------------------------------ */

static char distro_id[64] = "";
static char distro_like[128] = "";
static int distro_read = 0;

/* Strip surrounding quotes and trailing newline from an os-release
   value, copying at most SIZE-1 bytes into DST. */
static void
copy_value (char *dst, size_t size, const char *src)
{
  size_t n;

  while (*src == '"' || *src == '\'')
    src++;
  n = strlen (src);
  while (n > 0 && (src[n - 1] == '\n' || src[n - 1] == '\r' ||
		   src[n - 1] == '"' || src[n - 1] == '\''))
    n--;
  if (n > size - 1)
    n = size - 1;
  memcpy (dst, src, n);
  dst[n] = '\0';
}

/* Read ID and ID_LIKE from /etc/os-release (falling back to the
   /usr/lib copy, which is where several distributions keep it). */
static void
read_os_release (void)
{
  FILE *f;
  char line[512];

  if (distro_read)
    return;
  distro_read = 1;

  f = fopen ("/etc/os-release", "r");
  if (f == 0)
    f = fopen ("/usr/lib/os-release", "r");
  if (f == 0)
    return;

  while (fgets (line, sizeof (line), f))
    {
      if (strncmp (line, "ID=", 3) == 0)
	copy_value (distro_id, sizeof (distro_id), line + 3);
      else if (strncmp (line, "ID_LIKE=", 8) == 0)
	copy_value (distro_like, sizeof (distro_like), line + 8);
    }
  fclose (f);
}

const char *
pkg_distro_id (void)
{
  read_os_release ();
  return distro_id[0] ? distro_id : "unknown";
}

/* Non-zero when TOOL exists and is executable somewhere in $PATH. */
int
pkg_tool_present (const char *tool)
{
  char *path, *copy, *p, *q, full[PATH_MAX];
  struct stat st;
  size_t dl, tl;
  int found;

  path = get_string_value ("PATH");
  if (path == 0 || *path == '\0')
    path = "/usr/bin:/bin:/usr/sbin:/sbin";

  tl = strlen (tool);
  found = 0;
  copy = savestring (path);
  for (p = copy; p && *p && found == 0; p = q)
    {
      q = strchr (p, ':');
      if (q)
	*q++ = '\0';
      else
	q = p + strlen (p);
      if (*p == '\0')
	p = ".";
      dl = strlen (p);
      if (dl + 1 + tl + 1 > sizeof (full))
	continue;
      memcpy (full, p, dl);
      full[dl] = '/';
      memcpy (full + dl + 1, tool, tl + 1);
      if (stat (full, &st) == 0 && S_ISREG (st.st_mode) &&
	  (st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)))
	found = 1;
    }
  free (copy);
  return found;
}

/* The tool that drives each backend. */
static const char *
backend_tool (pkg_backend_t b)
{
  switch (b)
    {
    case PKG_APT:	return "apt-get";
    case PKG_DNF:	return "dnf";
    case PKG_YUM:	return "yum";
    case PKG_PACMAN:	return "pacman";
    case PKG_ZYPPER:	return "zypper";
    case PKG_APK:	return "apk";
    default:		return 0;
    }
}

const char *
pkg_backend_name (pkg_backend_t b)
{
  switch (b)
    {
    case PKG_APT:	return "apt";
    case PKG_DNF:	return "dnf";
    case PKG_YUM:	return "yum";
    case PKG_PACMAN:	return "pacman";
    case PKG_ZYPPER:	return "zypper";
    case PKG_APK:	return "apk";
    default:		return "none";
    }
}

/* Map one os-release word to a backend. */
static pkg_backend_t
backend_for_id (const char *id)
{
  if (id == 0 || *id == '\0')
    return PKG_NONE;
  if (strcmp (id, "debian") == 0 || strcmp (id, "ubuntu") == 0 ||
      strcmp (id, "linuxmint") == 0 || strcmp (id, "pop") == 0 ||
      strcmp (id, "elementary") == 0 || strcmp (id, "zorin") == 0 ||
      strcmp (id, "kali") == 0 || strcmp (id, "raspbian") == 0)
    return PKG_APT;
  if (strcmp (id, "fedora") == 0 || strcmp (id, "rhel") == 0 ||
      strcmp (id, "centos") == 0 || strcmp (id, "rocky") == 0 ||
      strcmp (id, "almalinux") == 0 || strcmp (id, "nobara") == 0)
    return PKG_DNF;
  if (strcmp (id, "arch") == 0 || strcmp (id, "manjaro") == 0 ||
      strcmp (id, "endeavouros") == 0 || strcmp (id, "garuda") == 0 ||
      strcmp (id, "arcolinux") == 0)
    return PKG_PACMAN;
  if (strcmp (id, "opensuse") == 0 || strcmp (id, "sles") == 0 ||
      strncmp (id, "opensuse-", 9) == 0 || strcmp (id, "suse") == 0)
    return PKG_ZYPPER;
  if (strcmp (id, "alpine") == 0)
    return PKG_APK;
  return PKG_NONE;
}

pkg_backend_t
pkg_detect_backend (void)
{
  static pkg_backend_t cached = PKG_NONE;
  static int done = 0;
  pkg_backend_t b;
  char likebuf[128], *p, *q;

  if (done)
    return cached;
  done = 1;

  read_os_release ();

  /* The distribution's own ID first. */
  b = backend_for_id (distro_id);
  if (b != PKG_NONE && pkg_tool_present (backend_tool (b)))
    {
      cached = b;
      return cached;
    }

  /* Then each word of ID_LIKE, which derivatives use to point at
     their parent distribution. */
  if (distro_like[0])
    {
      strncpy (likebuf, distro_like, sizeof (likebuf) - 1);
      likebuf[sizeof (likebuf) - 1] = '\0';
      for (p = likebuf; p && *p; p = q)
	{
	  q = strchr (p, ' ');
	  if (q)
	    *q++ = '\0';
	  b = backend_for_id (p);
	  if (b != PKG_NONE && pkg_tool_present (backend_tool (b)))
	    {
	      cached = b;
	      return cached;
	    }
	}
    }

  /* Last resort: whichever tool is actually installed. */
  if (pkg_tool_present ("apt-get"))
    cached = PKG_APT;
  else if (pkg_tool_present ("dnf"))
    cached = PKG_DNF;
  else if (pkg_tool_present ("pacman"))
    cached = PKG_PACMAN;
  else if (pkg_tool_present ("zypper"))
    cached = PKG_ZYPPER;
  else if (pkg_tool_present ("yum"))
    cached = PKG_YUM;
  else if (pkg_tool_present ("apk"))
    cached = PKG_APK;
  else
    cached = PKG_NONE;
  return cached;
}

/* ------------------------------------------------------------------ */
/*		     Common-name to package-name table		      */
/* ------------------------------------------------------------------ */

/* One row per piece of software.  A NULL backend field means "the
   same name as the generic column"; a field set to "" means the
   software is not packaged for that backend by this table. */
typedef struct pkg_alias
{
  const char *common;		/* normalized name the user may type */
  const char *generic;		/* package name used when no override */
  const char *apt;
  const char *dnf;		/* also used for yum */
  const char *pacman;
  const char *zypper;
}
pkg_alias_t;

static const pkg_alias_t pkg_aliases[] =
{
  /* editors and development */
  { "visual studio code", "code",	 "code", "code", "visual-studio-code-bin", "code" },
  { "vscode",		  "code",	 "code", "code", "visual-studio-code-bin", "code" },
  { "vs code",		  "code",	 "code", "code", "visual-studio-code-bin", "code" },
  { "sublime text",	  "sublime-text", 0, 0, "sublime-text-4", 0 },
  { "neovim",		  "neovim",	 0, 0, 0, 0 },
  { "vim",		  "vim",	 0, 0, 0, 0 },
  { "emacs",		  "emacs",	 0, 0, 0, 0 },
  { "git",		  "git",	 0, 0, 0, 0 },
  { "docker",		  "docker-ce",	 "docker-ce", "docker-ce", "docker", "docker" },
  { "docker compose",	  "docker-compose-plugin", "docker-compose-plugin",
			  "docker-compose-plugin", "docker-compose", "docker-compose" },
  { "node",		  "nodejs",	 0, 0, 0, 0 },
  { "nodejs",		  "nodejs",	 0, 0, 0, 0 },
  { "python",		  "python3",	 "python3", "python3", "python", "python3" },
  { "python3",		  "python3",	 "python3", "python3", "python", "python3" },
  { "openjdk",		  "default-jdk", "default-jdk", "java-latest-openjdk",
			  "jdk-openjdk", "java-openjdk" },
  { "java",		  "default-jdk", "default-jdk", "java-latest-openjdk",
			  "jdk-openjdk", "java-openjdk" },
  { "gcc",		  "gcc",	 0, 0, 0, 0 },
  { "build essential",	  "build-essential", "build-essential", "gcc-c++",
			  "base-devel", "gcc-c++" },
  { "make",		  "make",	 0, 0, 0, 0 },
  { "cmake",		  "cmake",	 0, 0, 0, 0 },

  /* browsers */
  { "google chrome",	  "google-chrome-stable", "google-chrome-stable",
			  "google-chrome-stable", "google-chrome", "google-chrome-stable" },
  { "chrome",		  "google-chrome-stable", "google-chrome-stable",
			  "google-chrome-stable", "google-chrome", "google-chrome-stable" },
  { "chromium",		  "chromium",	 "chromium-browser", "chromium", "chromium", "chromium" },
  { "firefox",		  "firefox",	 0, 0, 0, "MozillaFirefox" },
  { "brave",		  "brave-browser", 0, 0, "brave-bin", 0 },
  { "brave browser",	  "brave-browser", 0, 0, "brave-bin", 0 },

  /* media */
  { "vlc media player",	  "vlc",	 0, 0, 0, 0 },
  { "vlc",		  "vlc",	 0, 0, 0, 0 },
  { "obs studio",	  "obs-studio",	 0, 0, 0, 0 },
  { "obs",		  "obs-studio",	 0, 0, 0, 0 },
  { "audacity",		  "audacity",	 0, 0, 0, 0 },
  { "gimp",		  "gimp",	 0, 0, 0, 0 },
  { "inkscape",		  "inkscape",	 0, 0, 0, 0 },
  { "blender",		  "blender",	 0, 0, 0, 0 },
  { "kdenlive",		  "kdenlive",	 0, 0, 0, 0 },
  { "ffmpeg",		  "ffmpeg",	 0, 0, 0, 0 },
  { "spotify",		  "spotify-client", "spotify-client", "spotify-client",
			  "spotify", "spotify-client" },

  /* communication */
  { "discord",		  "discord",	 0, 0, 0, 0 },
  { "telegram",		  "telegram-desktop", 0, 0, 0, 0 },
  { "slack",		  "slack-desktop", 0, 0, "slack-desktop", 0 },
  { "thunderbird",	  "thunderbird", 0, 0, 0, "MozillaThunderbird" },

  /* office and utilities */
  { "libreoffice",	  "libreoffice", 0, 0, 0, 0 },
  { "steam",		  "steam",	 "steam", "steam", "steam", "steam" },
  { "virtualbox",	  "virtualbox",	 0, 0, 0, 0 },
  { "wine",		  "wine",	 0, 0, 0, 0 },
  { "htop",		  "htop",	 0, 0, 0, 0 },
  { "neofetch",		  "neofetch",	 0, 0, 0, 0 },
  { "curl",		  "curl",	 0, 0, 0, 0 },
  { "wget",		  "wget",	 0, 0, 0, 0 },
  { "tmux",		  "tmux",	 0, 0, 0, 0 },
  { "zsh",		  "zsh",	 0, 0, 0, 0 },
  { "flatpak",		  "flatpak",	 0, 0, 0, 0 },
  { "transmission",	  "transmission", 0, 0, 0, 0 },
  { "filezilla",	  "filezilla",	 0, 0, 0, 0 },
  { "gparted",		  "gparted",	 0, 0, 0, 0 },
  { "openssh server",	  "openssh-server", "openssh-server", "openssh-server",
			  "openssh", "openssh" },
  { 0, 0, 0, 0, 0, 0 }
};

/* Normalize NAME for table lookup: lowercase, blanks and '-' runs
   collapsed to a single space, no leading or trailing blanks.
   Returns a malloc'd string. */
static char *
normalize_name (const char *name)
{
  char *out;
  size_t i, n;
  int last_space;

  n = strlen (name);
  out = (char *)xmalloc (n + 1);
  i = 0;
  last_space = 1;			/* suppresses leading blanks */
  for (; *name; name++)
    {
      unsigned char c = (unsigned char)*name;

      if (c == ' ' || c == '\t' || c == '-' || c == '_')
	{
	  if (last_space == 0)
	    {
	      out[i++] = ' ';
	      last_space = 1;
	    }
	  continue;
	}
      out[i++] = (char)tolower (c);
      last_space = 0;
    }
  while (i > 0 && out[i - 1] == ' ')
    i--;
  out[i] = '\0';
  return out;
}

/* Find the row for a normalized name, or NULL. */
static const pkg_alias_t *
lookup_alias (const char *norm)
{
  int i;

  for (i = 0; pkg_aliases[i].common; i++)
    if (strcmp (pkg_aliases[i].common, norm) == 0)
      return &pkg_aliases[i];
  return 0;
}

int
pkg_name_is_known (const char *user_name)
{
  char *norm;
  int known;

  if (user_name == 0)
    return 0;
  norm = normalize_name (user_name);
  known = lookup_alias (norm) != 0;
  free (norm);
  return known;
}

char *
pkg_resolve_name (const char *user_name, pkg_backend_t b)
{
  const pkg_alias_t *a;
  const char *chosen;
  char *norm, *p;

  if (user_name == 0 || *user_name == '\0')
    return 0;

  norm = normalize_name (user_name);
  a = lookup_alias (norm);
  if (a == 0)
    {
      /* Not in the table: treat what the user typed as the package
	 name itself, with blanks turned back into hyphens so that
	 "obs studio" still reaches obs-studio. */
      for (p = norm; *p; p++)
	if (*p == ' ')
	  *p = '-';
      return norm;
    }
  free (norm);

  switch (b)
    {
    case PKG_APT:	chosen = a->apt; break;
    case PKG_DNF:
    case PKG_YUM:	chosen = a->dnf; break;
    case PKG_PACMAN:	chosen = a->pacman; break;
    case PKG_ZYPPER:	chosen = a->zypper; break;
    default:		chosen = 0; break;
    }
  if (chosen == 0)
    chosen = a->generic;
  if (*chosen == '\0')
    return 0;			/* not available on this backend */
  return savestring ((char *)chosen);
}

/* ------------------------------------------------------------------ */
/*			  Command generation			      */
/* ------------------------------------------------------------------ */

char *
pkg_shell_quote (const char *s)
{
  const char *p;
  char *out, *o;
  size_t n;

  n = 3;
  for (p = s; *p; p++)
    n += (*p == '\'') ? 4 : 1;
  out = (char *)xmalloc (n);
  o = out;
  *o++ = '\'';
  for (p = s; *p; p++)
    {
      if (*p == '\'')
	{
	  *o++ = '\'';
	  *o++ = '\\';
	  *o++ = '\'';
	  *o++ = '\'';
	}
      else
	*o++ = *p;
    }
  *o++ = '\'';
  *o = '\0';
  return out;
}

/* "sudo " when the shell is not already running as root. */
static const char *
sudo_prefix (void)
{
  return (geteuid () == 0) ? "" : "sudo ";
}

/* Whether the user answered yes in advance (pkg -y). */
static int assume_yes = 0;

void
pkg_set_assume_yes (int on)
{
  assume_yes = on != 0;
}

/* The package manager's own "assume yes" option, with its leading
   space, when the user asked for one - and nothing otherwise.  Every
   command used to carry -y unconditionally, so the user's yes approved
   a command line and never the transaction behind it: apt, dnf and
   zypper did not get to show what else would be installed or removed
   (a "pkg delete python" took every reverse dependency with it).  Now
   the package manager asks too, unless pkg -y was given. */
static const char *
yes_option (pkg_backend_t b)
{
  if (assume_yes == 0)
    return "";
  switch (b)
    {
    case PKG_PACMAN:
      return " --noconfirm";
    case PKG_APK:
      return "";			/* apk does not ask */
    default:
      return " -y";
    }
}

/* Expand a template by substitution rather than by position: @S@
   becomes the sudo prefix, @P@ the shell-quoted package name and @Y@
   the package manager's assume-yes option (see yes_option).  Templates
   differ in how often and in what order they need each, so positional
   formatting is not usable here. */
static char *
expand_template (const char *tmpl, const char *sudo, const char *q,
		 const char *yes)
{
  const char *p, *sub;
  char *out, *o;
  size_t n;

  n = 1;
  for (p = tmpl; *p; p++)
    {
      sub = 0;
      if (p[0] == '@' && p[2] == '@')
	sub = (p[1] == 'S') ? sudo : (p[1] == 'P') ? q
	      : (p[1] == 'Y') ? yes : 0;
      if (sub)
	{
	  n += strlen (sub);
	  p += 2;
	}
      else
	n++;
    }

  out = (char *)xmalloc (n);
  o = out;
  for (p = tmpl; *p; p++)
    {
      sub = 0;
      if (p[0] == '@' && p[2] == '@')
	sub = (p[1] == 'S') ? sudo : (p[1] == 'P') ? q
	      : (p[1] == 'Y') ? yes : 0;
      if (sub)
	{
	  memcpy (o, sub, strlen (sub));
	  o += strlen (sub);
	  p += 2;
	}
      else
	*o++ = *p;
    }
  *o = '\0';
  return out;
}

/* Assemble TMPL with the quoted package name, the sudo prefix and B's
   assume-yes option. */
static char *
build_cmd (pkg_backend_t b, const char *tmpl, const char *pkg)
{
  char *q, *out;

  q = pkg_shell_quote (pkg);
  out = expand_template (tmpl, sudo_prefix (), q, yes_option (b));
  free (q);
  return out;
}

char *
pkg_cmd_install (pkg_backend_t b, const char *pkg)
{
  /* Refresh the package lists first so the newest available version
     is the one installed. */
  switch (b)
    {
    case PKG_APT:
      return build_cmd (b, "@S@apt-get update && @S@apt-get install@Y@ @P@", pkg);
    case PKG_DNF:
      return build_cmd (b, "@S@dnf makecache && @S@dnf install@Y@ @P@", pkg);
    case PKG_YUM:
      return build_cmd (b, "@S@yum makecache && @S@yum install@Y@ @P@", pkg);
    case PKG_PACMAN:
      /* Not -Sy: refreshing the databases without upgrading is a
	 partial upgrade, which Arch does not support.  The packages
	 installed come from the databases the system already has. */
      return build_cmd (b, "@S@pacman -S --needed@Y@ @P@", pkg);
    case PKG_ZYPPER:
      return build_cmd (b, "@S@zypper refresh && @S@zypper install@Y@ @P@", pkg);
    case PKG_APK:
      return build_cmd (b, "@S@apk update && @S@apk add @P@", pkg);
    default:
      return 0;
    }
}

char *
pkg_cmd_update (pkg_backend_t b, const char *pkg)
{
  switch (b)
    {
    case PKG_APT:
      return build_cmd (b, "@S@apt-get update && @S@apt-get install --only-upgrade@Y@ @P@", pkg);
    case PKG_DNF:
      return build_cmd (b, "@S@dnf makecache && @S@dnf upgrade@Y@ @P@", pkg);
    case PKG_YUM:
      return build_cmd (b, "@S@yum makecache && @S@yum update@Y@ @P@", pkg);
    case PKG_PACMAN:
      return build_cmd (b, "@S@pacman -Syu@Y@ @P@", pkg);
    case PKG_ZYPPER:
      return build_cmd (b, "@S@zypper refresh && @S@zypper update@Y@ @P@", pkg);
    case PKG_APK:
      return build_cmd (b, "@S@apk update && @S@apk upgrade @P@", pkg);
    default:
      return 0;
    }
}

char *
pkg_cmd_remove (pkg_backend_t b, const char *pkg)
{
  switch (b)
    {
    case PKG_APT:
      return build_cmd (b, "@S@apt-get remove@Y@ @P@", pkg);
    case PKG_DNF:
      return build_cmd (b, "@S@dnf remove@Y@ @P@", pkg);
    case PKG_YUM:
      return build_cmd (b, "@S@yum remove@Y@ @P@", pkg);
    case PKG_PACMAN:
      return build_cmd (b, "@S@pacman -Rns@Y@ @P@", pkg);
    case PKG_ZYPPER:
      return build_cmd (b, "@S@zypper remove@Y@ @P@", pkg);
    case PKG_APK:
      return build_cmd (b, "@S@apk del @P@", pkg);
    default:
      return 0;
    }
}

/* Read-only queries: no sudo, no side effects. */
static char *
build_query (const char *tmpl, const char *pkg)
{
  char *q, *out;

  q = pkg_shell_quote (pkg);
  out = expand_template (tmpl, "", q, "");
  free (q);
  return out;
}

char *
pkg_cmd_info (pkg_backend_t b, const char *pkg)
{
  switch (b)
    {
    case PKG_APT:
      return build_query ("apt-cache policy @P@ && apt-cache show @P@ "
			  "2>/dev/null | sed -n '/^Description/,/^$/p'", pkg);
    case PKG_DNF:
      return build_query ("dnf info @P@", pkg);
    case PKG_YUM:
      return build_query ("yum info @P@", pkg);
    case PKG_PACMAN:
      return build_query ("pacman -Qi @P@ 2>/dev/null || pacman -Si @P@", pkg);
    case PKG_ZYPPER:
      return build_query ("zypper info @P@", pkg);
    case PKG_APK:
      return build_query ("apk info -a @P@", pkg);
    default:
      return 0;
    }
}

char *
pkg_cmd_installed_query (pkg_backend_t b, const char *pkg)
{
  switch (b)
    {
    case PKG_APT:
      return build_query ("dpkg-query -W -f='${Status}' @P@ 2>/dev/null | "
			  "grep -q '^install ok installed$'", pkg);
    case PKG_DNF:
    case PKG_YUM:
    case PKG_ZYPPER:
      return build_query ("rpm -q @P@ >/dev/null 2>&1", pkg);
    case PKG_PACMAN:
      return build_query ("pacman -Qi @P@ >/dev/null 2>&1", pkg);
    case PKG_APK:
      return build_query ("apk info -e @P@ >/dev/null 2>&1", pkg);
    default:
      return 0;
    }
}

/* ------------------------------------------------------------------ */
/*		    Third-party repository recipes		      */
/* ------------------------------------------------------------------ */

/* Software the distributions do not carry.  Each recipe adds the
   vendor's signing key and repository using that vendor's documented
   procedure, and nothing else.  @S@ expands to the sudo prefix. */
typedef struct repo_recipe
{
  const char *common;		/* normalized name, as in pkg_aliases */
  const char *vendor;		/* shown in the confirmation message */
  const char *apt;
  const char *dnf;		/* also used for yum */
  const char *zypper;
}
repo_recipe_t;

static const repo_recipe_t repo_recipes[] =
{
  { "google chrome", "Google",
    "@S@install -d -m 0755 /etc/apt/keyrings && "
    "curl -fsSL https://dl.google.com/linux/linux_signing_key.pub | "
    "@S@gpg --dearmor -o /etc/apt/keyrings/google-chrome.gpg && "
    "echo 'deb [arch=amd64 signed-by=/etc/apt/keyrings/google-chrome.gpg] "
    "http://dl.google.com/linux/chrome/deb/ stable main' | "
    "@S@tee /etc/apt/sources.list.d/google-chrome.list >/dev/null",
    "@S@dnf config-manager --add-repo "
    "https://dl.google.com/linux/chrome/rpm/stable/x86_64",
    "@S@zypper addrepo -f "
    "https://dl.google.com/linux/chrome/rpm/stable/x86_64 google-chrome" },

  { "visual studio code", "Microsoft",
    "@S@install -d -m 0755 /etc/apt/keyrings && "
    "curl -fsSL https://packages.microsoft.com/keys/microsoft.asc | "
    "@S@gpg --dearmor -o /etc/apt/keyrings/microsoft.gpg && "
    "echo 'deb [arch=amd64 signed-by=/etc/apt/keyrings/microsoft.gpg] "
    "https://packages.microsoft.com/repos/code stable main' | "
    "@S@tee /etc/apt/sources.list.d/vscode.list >/dev/null",
    "@S@rpm --import https://packages.microsoft.com/keys/microsoft.asc && "
    "@S@dnf config-manager --add-repo "
    "https://packages.microsoft.com/yumrepos/vscode",
    "@S@rpm --import https://packages.microsoft.com/keys/microsoft.asc && "
    "@S@zypper addrepo -f "
    "https://packages.microsoft.com/yumrepos/vscode vscode" },

  { "docker", "Docker",
    "@S@install -d -m 0755 /etc/apt/keyrings && "
    "curl -fsSL https://download.docker.com/linux/ubuntu/gpg | "
    "@S@gpg --dearmor -o /etc/apt/keyrings/docker.gpg && "
    "echo \"deb [arch=$(dpkg --print-architecture) "
    "signed-by=/etc/apt/keyrings/docker.gpg] "
    "https://download.docker.com/linux/ubuntu $(. /etc/os-release && "
    "echo ${UBUNTU_CODENAME:-$VERSION_CODENAME}) stable\" | "
    "@S@tee /etc/apt/sources.list.d/docker.list >/dev/null",
    "@S@dnf config-manager --add-repo "
    "https://download.docker.com/linux/fedora/docker-ce.repo",
    0 },

  { "brave", "Brave Software",
    "@S@install -d -m 0755 /etc/apt/keyrings && "
    "curl -fsSL https://brave-browser-apt-release.s3.brave.com/brave-browser-archive-keyring.gpg | "
    "@S@tee /etc/apt/keyrings/brave-browser-archive-keyring.gpg >/dev/null && "
    "echo 'deb [signed-by=/etc/apt/keyrings/brave-browser-archive-keyring.gpg] "
    "https://brave-browser-apt-release.s3.brave.com/ stable main' | "
    "@S@tee /etc/apt/sources.list.d/brave-browser-release.list >/dev/null",
    "@S@rpm --import https://brave-browser-rpm-release.s3.brave.com/brave-core.asc && "
    "@S@dnf config-manager --add-repo "
    "https://brave-browser-rpm-release.s3.brave.com/brave-browser.repo",
    0 },

  { 0, 0, 0, 0, 0 }
};

/* Aliases that share a recipe with another entry. */
static const char *
repo_canonical_name (const char *norm)
{
  if (strcmp (norm, "chrome") == 0)
    return "google chrome";
  if (strcmp (norm, "vscode") == 0 || strcmp (norm, "vs code") == 0)
    return "visual studio code";
  if (strcmp (norm, "brave browser") == 0)
    return "brave";
  return norm;
}

static const repo_recipe_t *
lookup_recipe (const char *user_name)
{
  char *norm;
  const char *canon;
  int i;

  if (user_name == 0)
    return 0;
  norm = normalize_name (user_name);
  canon = repo_canonical_name (norm);
  for (i = 0; repo_recipes[i].common; i++)
    if (strcmp (repo_recipes[i].common, canon) == 0)
      {
	free (norm);
	return &repo_recipes[i];
      }
  free (norm);
  return 0;
}

const char *
pkg_repo_vendor (const char *user_name)
{
  const repo_recipe_t *r;

  r = lookup_recipe (user_name);
  return r ? r->vendor : 0;
}

char *
pkg_repo_setup_cmd (pkg_backend_t b, const char *user_name)
{
  const repo_recipe_t *r;
  const char *tmpl;

  r = lookup_recipe (user_name);
  if (r == 0)
    return 0;

  switch (b)
    {
    case PKG_APT:	tmpl = r->apt; break;
    case PKG_DNF:
    case PKG_YUM:	tmpl = r->dnf; break;
    case PKG_ZYPPER:	tmpl = r->zypper; break;
    default:		tmpl = 0; break;
    }
  if (tmpl == 0)
    return 0;
  return expand_template (tmpl, sudo_prefix (), "", "");
}

char *
pkg_cmd_available_query (pkg_backend_t b, const char *pkg)
{
  switch (b)
    {
    case PKG_APT:
      return build_query ("apt-cache show @P@ >/dev/null 2>&1", pkg);
    case PKG_DNF:
      return build_query ("dnf info @P@ >/dev/null 2>&1", pkg);
    case PKG_YUM:
      return build_query ("yum info @P@ >/dev/null 2>&1", pkg);
    case PKG_PACMAN:
      return build_query ("pacman -Si @P@ >/dev/null 2>&1", pkg);
    case PKG_ZYPPER:
      return build_query ("zypper --non-interactive info @P@ 2>/dev/null | "
			  "grep -q '^Version'", pkg);
    case PKG_APK:
      return build_query ("apk info @P@ >/dev/null 2>&1", pkg);
    default:
      return 0;
    }
}

/* ------------------------------------------------------------------ */
/*		      Curated download database			      */
/* ------------------------------------------------------------------ */

/* The official installation commands for software people ask for by
   name.  Most are snaps, which work the same on every distribution;
   each row holds an ordered list for software that needs several
   steps.  The aliases column lets one row answer to every spelling
   users type.  Commands are templates: @S@ is the sudo prefix and @Y@
   the assume-yes option, as for the package manager commands. */
typedef struct dl_entry
{
  const char *name;			/* canonical, normalized */
  const char *aliases;			/* '|'-separated, normalized */
  const char *cmds[PKG_DOWNLOAD_MAX_CMDS];
  const char *check;			/* test for "already installed";
					   NULL means derive it from the
					   snap name in cmds[0] */
  const char *remove;			/* uninstall command; NULL means
					   derive "snap remove <name>" */
}
dl_entry_t;

static const dl_entry_t dl_entries[] =
{
  { "steam", "steam|steam client",
    { "@S@snap install steam", 0, 0, 0 } },

  { "visual studio code", "vscode|vs code|code|msvscode|microsoft visual studio code",
    { "@S@snap install code --classic", 0, 0, 0 } },

  /* One command, run in a subshell around a private directory.  The
     package used to be downloaded to a fixed name in /tmp and installed
     from there with sudo, which left the time spent at the password
     prompt for another local user to replace the file. */
  { "google chrome", "chrome|google chrome browser|chrome browser",
    { "( [ \"$(dpkg --print-architecture 2>/dev/null)\" = amd64 ] || "
      "{ echo 'pkg: this download is a .deb for Debian and Ubuntu on amd64' >&2; "
      "exit 1; } && "
      "d=$(mktemp -d) && trap 'rm -rf \"$d\"' EXIT && "
      "wget -O \"$d/google-chrome.deb\" "
      "https://dl.google.com/linux/direct/"
      "google-chrome-stable_current_amd64.deb && "
      "@S@apt-get install@Y@ \"$d/google-chrome.deb\" )",
      0, 0, 0 },
    /* Must be the strict test: "dpkg -s" also succeeds for a package
       that was removed but kept its configuration files, which made
       delete and download both believe Chrome was still installed. */
    "dpkg-query -W -f='${Status}' google-chrome-stable 2>/dev/null | "
    "grep -q '^install ok installed$'",
    "@S@apt-get remove@Y@ google-chrome-stable" },

  { "discord", "discord app",
    { "@S@snap install discord", 0, 0, 0 } },

  { "spotify", "spotify music|spotify client",
    { "@S@snap install spotify", 0, 0, 0 } },

  { "postman", "postman api|postman app",
    { "@S@snap install postman", 0, 0, 0 } },

  { "vlc", "vlc media player|vlc player",
    { "@S@snap install vlc", 0, 0, 0 } },

  { "obs studio", "obs|obs project|open broadcaster software",
    { "@S@snap install obs-studio", 0, 0, 0 } },

  { "slack", "slack app",
    { "@S@snap install slack", 0, 0, 0 } },

  { "telegram", "telegram desktop",
    { "@S@snap install telegram-desktop", 0, 0, 0 } },

  { "firefox", "mozilla firefox",
    { "@S@snap install firefox", 0, 0, 0 } },

  { "thunderbird", "mozilla thunderbird",
    { "@S@snap install thunderbird", 0, 0, 0 } },

  { "gimp", "gnu image manipulation program",
    { "@S@snap install gimp", 0, 0, 0 } },

  { "inkscape", "inkscape svg",
    { "@S@snap install inkscape", 0, 0, 0 } },

  { "blender", "blender 3d",
    { "@S@snap install blender --classic", 0, 0, 0 } },

  { "audacity", "audacity audio editor",
    { "@S@snap install audacity", 0, 0, 0 } },

  { "kdenlive", "kdenlive video editor",
    { "@S@snap install kdenlive", 0, 0, 0 } },

  { "libreoffice", "libre office",
    { "@S@snap install libreoffice", 0, 0, 0 } },

  { "notepad plus plus", "notepad++|notepadqq",
    { "@S@snap install notepad-plus-plus", 0, 0, 0 } },

  { "sublime text", "sublime|sublime editor",
    { "@S@snap install sublime-text --classic", 0, 0, 0 } },

  { "intellij idea", "intellij|idea|intellij idea community",
    { "@S@snap install intellij-idea-community --classic", 0, 0, 0 } },

  { "pycharm", "pycharm community",
    { "@S@snap install pycharm-community --classic", 0, 0, 0 } },

  { "android studio", "androidstudio",
    { "@S@snap install android-studio --classic", 0, 0, 0 } },

  { "node", "nodejs|node js",
    { "@S@snap install node --classic", 0, 0, 0 } },

  { "docker", "docker engine|docker ce",
    { "@S@snap install docker", 0, 0, 0 } },

  { "brave", "brave browser",
    { "@S@snap install brave", 0, 0, 0 } },

  { "zoom", "zoom client|zoom meetings",
    { "@S@snap install zoom-client", 0, 0, 0 } },

  { "skype", "skype app",
    { "@S@snap install skype", 0, 0, 0 } },

  { "figma", "figma linux",
    { "@S@snap install figma-linux", 0, 0, 0 } },

  { "htop", "htop monitor",
    { "@S@snap install htop", 0, 0, 0 } },

  { 0, 0, { 0, 0, 0, 0 } }
};

/* Does NORM equal the entry's name or one of its '|'-separated
   aliases? */
static int
dl_entry_matches (const dl_entry_t *e, const char *norm)
{
  const char *p, *q;
  size_t len;

  if (strcmp (e->name, norm) == 0)
    return 1;
  if (e->aliases == 0)
    return 0;
  len = strlen (norm);
  for (p = e->aliases; *p; p = q)
    {
      q = strchr (p, '|');
      if (q == 0)
	q = p + strlen (p);
      if ((size_t)(q - p) == len && strncmp (p, norm, len) == 0)
	return 1;
      if (*q == '|')
	q++;
    }
  return 0;
}

static const dl_entry_t *
dl_lookup (const char *user_name)
{
  char *norm;
  int i;

  if (user_name == 0 || *user_name == '\0')
    return 0;
  norm = normalize_name (user_name);
  for (i = 0; dl_entries[i].name; i++)
    if (dl_entry_matches (&dl_entries[i], norm))
      {
	free (norm);
	return &dl_entries[i];
      }
  free (norm);
  return 0;
}

const char *
pkg_download_match (const char *user_name)
{
  const dl_entry_t *e;

  e = dl_lookup (user_name);
  return e ? e->name : 0;
}

/* Expand one download-database template.  The only commands in the
   database that can ask a question are apt-get's, so @Y@ is apt's. */
static char *
dl_expand (const char *tmpl)
{
  return expand_template (tmpl, sudo_prefix (), "", yes_option (PKG_APT));
}

int
pkg_download_cmds (const char *user_name, char **out, int max)
{
  const dl_entry_t *e;
  int n;

  e = dl_lookup (user_name);
  if (e == 0)
    return 0;
  for (n = 0; n < PKG_DOWNLOAD_MAX_CMDS && n < max && e->cmds[n]; n++)
    out[n] = dl_expand (e->cmds[n]);
  return n;
}

/* Build the command that answers "is this already installed?" for a
   download-database entry.  Entries carry an explicit test when they
   need one; for the snap entries the test is derived from the snap
   name in the first command, so the table stays short.  Returns a
   malloc'd string, or NULL when no test can be formed. */
char *
pkg_download_check_cmd (const char *user_name)
{
  const dl_entry_t *e;
  const char *p, *q;
  char snapname[128], *out;
  size_t n;

  e = dl_lookup (user_name);
  if (e == 0)
    return 0;
  if (e->check)
    return savestring ((char *)e->check);

  p = e->cmds[0] ? strstr (e->cmds[0], "snap install ") : 0;
  if (p == 0)
    return 0;
  p += 13;				/* past "snap install " */
  for (q = p; *q && *q != ' '; q++)
    ;
  n = (size_t)(q - p);
  if (n == 0 || n >= sizeof (snapname))
    return 0;
  memcpy (snapname, p, n);
  snapname[n] = '\0';

  n = strlen (snapname) + 40;
  out = (char *)xmalloc (n);
  snprintf (out, n, "snap list %s >/dev/null 2>&1", snapname);
  return out;
}

/* The command that uninstalls a download-database entry: the entry's
   own recipe when it has one, otherwise "snap remove <name>" derived
   from the snap it installs.  Returns a malloc'd string, or NULL when
   the software is not in the database or has no known removal. */
char *
pkg_download_remove_cmd (const char *user_name)
{
  const dl_entry_t *e;
  const char *p, *q;
  char snapname[128], *out;
  size_t n;

  e = dl_lookup (user_name);
  if (e == 0)
    return 0;
  if (e->remove)
    return dl_expand (e->remove);

  p = e->cmds[0] ? strstr (e->cmds[0], "snap install ") : 0;
  if (p == 0)
    return 0;
  p += 13;
  for (q = p; *q && *q != ' '; q++)
    ;
  n = (size_t)(q - p);
  if (n == 0 || n >= sizeof (snapname))
    return 0;
  memcpy (snapname, p, n);
  snapname[n] = '\0';

  n = strlen (snapname) + 32;
  out = (char *)xmalloc (n);
  snprintf (out, n, "%ssnap remove %s", sudo_prefix (), snapname);
  return out;
}

/* Extract the snap name a download entry installs, or NULL when the
   entry does not install a snap. */
static const char *
dl_snap_name (const dl_entry_t *e, char *buf, size_t bufsize)
{
  const char *p, *q;
  size_t n;

  p = (e && e->cmds[0]) ? strstr (e->cmds[0], "snap install ") : 0;
  if (p == 0)
    return 0;
  p += 13;
  for (q = p; *q && *q != ' '; q++)
    ;
  n = (size_t)(q - p);
  if (n == 0 || n >= bufsize)
    return 0;
  memcpy (buf, p, n);
  buf[n] = '\0';
  return buf;
}

/* "snap" when the entry installs a snap, NULL otherwise: used to
   label where an installation came from. */
const char *
pkg_download_source (const char *user_name)
{
  const dl_entry_t *e;
  char buf[128];

  e = dl_lookup (user_name);
  if (e == 0)
    return 0;
  return dl_snap_name (e, buf, sizeof (buf)) ? "snap" : 0;
}

/* The command that describes a download-database entry: "snap info
   <name>" for snaps.  NULL when the entry is not a snap, in which
   case the package manager's own info command is the right one. */
char *
pkg_download_info_cmd (const char *user_name)
{
  const dl_entry_t *e;
  char buf[128], *out;
  const char *snap;
  size_t n;

  e = dl_lookup (user_name);
  if (e == 0)
    return 0;
  snap = dl_snap_name (e, buf, sizeof (buf));
  if (snap == 0)
    return 0;
  n = strlen (snap) + 16;
  out = (char *)xmalloc (n);
  snprintf (out, n, "snap info %s", snap);
  return out;
}

/* The command that updates a download-database entry in place:
   "snap refresh <name>" for snaps.  NULL when the entry is not a
   snap, in which case re-running its installation commands fetches
   the newest version (that is how a downloaded .deb is upgraded). */
char *
pkg_download_update_cmd (const char *user_name)
{
  const dl_entry_t *e;
  char buf[128], *out;
  const char *snap;
  size_t n;

  e = dl_lookup (user_name);
  if (e == 0)
    return 0;
  snap = dl_snap_name (e, buf, sizeof (buf));
  if (snap == 0)
    return 0;
  n = strlen (snap) + 24;
  out = (char *)xmalloc (n);
  snprintf (out, n, "%ssnap refresh %s", sudo_prefix (), snap);
  return out;
}

/* All of an entry's installation commands joined with && , ready to
   run as one confirmed command.  NULL when the name is unknown. */
char *
pkg_download_joined_cmd (const char *user_name)
{
  char *cmds[PKG_DOWNLOAD_MAX_CMDS];
  char *out;
  size_t n;
  int count, i;

  count = pkg_download_cmds (user_name, cmds, PKG_DOWNLOAD_MAX_CMDS);
  if (count == 0)
    return 0;

  n = 1;
  for (i = 0; i < count; i++)
    n += strlen (cmds[i]) + 4;
  out = (char *)xmalloc (n);
  out[0] = '\0';
  for (i = 0; i < count; i++)
    {
      if (i)
	strcat (out, " && ");
      strcat (out, cmds[i]);
      free (cmds[i]);
    }
  return out;
}
