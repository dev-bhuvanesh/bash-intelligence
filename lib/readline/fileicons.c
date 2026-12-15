/* fileicons.c -- Bash IntelliSense: file-type classification. */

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

   Maps a file name to a display class the way editors do: by
   extension, with a few well-known basenames (Makefile, Dockerfile)
   handled specially.  Static tables, case-insensitive extension
   compare, no allocation. */

#define READLINE_LIBRARY

#if defined (HAVE_CONFIG_H)
#  include <config.h>
#endif

#include <string.h>
#include <ctype.h>

#include "fileicons.h"

typedef struct ext_map
{
  const char *ext;
  int icon;
}
ext_map_t;

/* Extension table; a linear scan over ~70 short strings costs far
   less than the readdir that produced the name. */
static const ext_map_t ext_map[] =
{
  { "c", SUGG_ICON_C },       { "h", SUGG_ICON_CHDR },
  { "cpp", SUGG_ICON_C },     { "cc", SUGG_ICON_C },
  { "hh", SUGG_ICON_CHDR },   { "hxx", SUGG_ICON_CHDR },
  { "cxx", SUGG_ICON_C },     { "hpp", SUGG_ICON_CHDR },
  { "py", SUGG_ICON_PY },     { "pyw", SUGG_ICON_PY },
  { "js", SUGG_ICON_JS },     { "mjs", SUGG_ICON_JS },
  { "cjs", SUGG_ICON_JS },    { "jsx", SUGG_ICON_JS },
  { "ts", SUGG_ICON_TS },     { "tsx", SUGG_ICON_TS },
  { "html", SUGG_ICON_HTML }, { "htm", SUGG_ICON_HTML },
  { "css", SUGG_ICON_CSS },   { "scss", SUGG_ICON_CSS },
  { "less", SUGG_ICON_CSS },
  { "java", SUGG_ICON_JAVA }, { "class", SUGG_ICON_JAVA },
  { "go", SUGG_ICON_GO },
  { "rs", SUGG_ICON_RUST },
  { "rb", SUGG_ICON_RUBY },
  { "php", SUGG_ICON_PHP },
  { "sh", SUGG_ICON_SH },     { "bash", SUGG_ICON_SH },
  { "zsh", SUGG_ICON_SH },
  { "json", SUGG_ICON_CFG },  { "yaml", SUGG_ICON_CFG },
  { "yml", SUGG_ICON_CFG },   { "toml", SUGG_ICON_CFG },
  { "ini", SUGG_ICON_CFG },   { "conf", SUGG_ICON_CFG },
  { "cfg", SUGG_ICON_CFG },   { "env", SUGG_ICON_CFG },
  { "sql", SUGG_ICON_SQL },   { "db", SUGG_ICON_SQL },
  { "sqlite", SUGG_ICON_SQL },
  { "md", SUGG_ICON_MD },     { "markdown", SUGG_ICON_MD },
  { "txt", SUGG_ICON_TXT },   { "log", SUGG_ICON_TXT },
  { "png", SUGG_ICON_IMG },   { "jpg", SUGG_ICON_IMG },
  { "jpeg", SUGG_ICON_IMG },  { "gif", SUGG_ICON_IMG },
  { "svg", SUGG_ICON_IMG },   { "webp", SUGG_ICON_IMG },
  { "bmp", SUGG_ICON_IMG },   { "ico", SUGG_ICON_IMG },
  { "mp3", SUGG_ICON_AUD },   { "wav", SUGG_ICON_AUD },
  { "flac", SUGG_ICON_AUD },  { "ogg", SUGG_ICON_AUD },
  { "m4a", SUGG_ICON_AUD },
  { "mp4", SUGG_ICON_VID },   { "mkv", SUGG_ICON_VID },
  { "avi", SUGG_ICON_VID },   { "mov", SUGG_ICON_VID },
  { "webm", SUGG_ICON_VID },
  { "pdf", SUGG_ICON_PDF },
  { "doc", SUGG_ICON_DOC },   { "docx", SUGG_ICON_DOC },
  { "odt", SUGG_ICON_DOC },   { "rtf", SUGG_ICON_DOC },
  { "xls", SUGG_ICON_XLS },   { "xlsx", SUGG_ICON_XLS },
  { "csv", SUGG_ICON_XLS },   { "ods", SUGG_ICON_XLS },
  { "ppt", SUGG_ICON_PPT },   { "pptx", SUGG_ICON_PPT },
  { "odp", SUGG_ICON_PPT },
  { "zip", SUGG_ICON_ZIP },   { "tar", SUGG_ICON_ZIP },
  { "gz", SUGG_ICON_ZIP },    { "tgz", SUGG_ICON_ZIP },
  { "bz2", SUGG_ICON_ZIP },   { "xz", SUGG_ICON_ZIP },
  { "7z", SUGG_ICON_ZIP },    { "rar", SUGG_ICON_ZIP },
  { "deb", SUGG_ICON_ZIP },   { "rpm", SUGG_ICON_ZIP },
  { "jar", SUGG_ICON_ZIP },   { "iso", SUGG_ICON_ZIP },
  { "lock", SUGG_ICON_LOCK },
  { "cs", SUGG_ICON_CSHARP }, { "csx", SUGG_ICON_CSHARP },
  { "kt", SUGG_ICON_JAVA },   { "kts", SUGG_ICON_JAVA },
  { "swift", SUGG_ICON_C },   { "dart", SUGG_ICON_C },
  { "lua", SUGG_ICON_C },     { "pl", SUGG_ICON_C },
  { "r", SUGG_ICON_C },       { "jl", SUGG_ICON_C },
  { "ipynb", SUGG_ICON_PY },
  { "tex", SUGG_ICON_TXT },   { "texi", SUGG_ICON_TXT },
  { "info", SUGG_ICON_TXT },  { "rst", SUGG_ICON_MD },
  { "ps", SUGG_ICON_PDF },    { "eps", SUGG_ICON_PDF },
  { "dvi", SUGG_ICON_PDF },
  { "ttf", SUGG_ICON_FIL },   { "otf", SUGG_ICON_FIL },
  { "svgz", SUGG_ICON_IMG },  { "tiff", SUGG_ICON_IMG },
  { "aac", SUGG_ICON_AUD },   { "opus", SUGG_ICON_AUD },
  { "flv", SUGG_ICON_VID },   { "wmv", SUGG_ICON_VID },
  /* build products and toolchain files, common in a source tree */
  { "o", SUGG_ICON_BIN },     { "a", SUGG_ICON_BIN },
  { "so", SUGG_ICON_BIN },    { "lo", SUGG_ICON_BIN },
  { "obj", SUGG_ICON_BIN },   { "out", SUGG_ICON_BIN },
  { "exe", SUGG_ICON_BIN },   { "bin", SUGG_ICON_BIN },
  { "in", SUGG_ICON_MAKE },   { "am", SUGG_ICON_MAKE },
  { "ac", SUGG_ICON_MAKE },   { "m4", SUGG_ICON_MAKE },
  { "mk", SUGG_ICON_MAKE },   { "cmake", SUGG_ICON_MAKE },
  { "y", SUGG_ICON_C },       { "l", SUGG_ICON_C },
  { "def", SUGG_ICON_C },     { "s", SUGG_ICON_C },
  { "patch", SUGG_ICON_DIFF },{ "diff", SUGG_ICON_DIFF },
  { "1", SUGG_ICON_MAN },     { "2", SUGG_ICON_MAN },
  { "3", SUGG_ICON_MAN },     { "5", SUGG_ICON_MAN },
  { "7", SUGG_ICON_MAN },     { "8", SUGG_ICON_MAN },
  { "0", SUGG_ICON_MAN },
  { "status", SUGG_ICON_CFG },{ "cache", SUGG_ICON_CFG },
  { "pc", SUGG_ICON_CFG },    { "desktop", SUGG_ICON_CFG },
  { "service", SUGG_ICON_CFG },
  { "po", SUGG_ICON_TXT },    { "pot", SUGG_ICON_TXT },
  { "man", SUGG_ICON_MAN },   { "nroff", SUGG_ICON_MAN },
  { "ms", SUGG_ICON_TXT },    { "me", SUGG_ICON_TXT },
  { 0, 0 }
};

/* Case-insensitive ASCII string compare. */
static int
eqcase (const char *a, const char *b)
{
  while (*a && *b)
    {
      if (tolower ((unsigned char)*a) != tolower ((unsigned char)*b))
	return 0;
      a++;
      b++;
    }
  return *a == '\0' && *b == '\0';
}

/* Public: classify NAME. */
int
sugg_file_icon (const char *name)
{
  const char *dot;
  int i;

  if (name == 0 || *name == '\0')
    return SUGG_ICON_FIL;

  /* Well-known basenames first. */
  if (eqcase (name, "makefile") || eqcase (name, "gnumakefile") ||
      strcmp (name, "Makefile.in") == 0 || strcmp (name, "Makefile.am") == 0)
    return SUGG_ICON_MAKE;
  if (eqcase (name, "dockerfile") ||
      strncmp (name, "Dockerfile.", 11) == 0)
    return SUGG_ICON_DOCKER;
  if (strncmp (name, ".git", 4) == 0)
    return SUGG_ICON_GIT;
  if (eqcase (name, "license") || eqcase (name, "copying") ||
      eqcase (name, "readme") || eqcase (name, "copyright"))
    return SUGG_ICON_MD;
  /* Documentation-ish files that distributions ship without an
     extension; without these a source tree looks like a wall of
     identical generic icons. */
  if (eqcase (name, "news") || eqcase (name, "notes") ||
      eqcase (name, "authors") || eqcase (name, "changelog") ||
      eqcase (name, "changes") || eqcase (name, "install") ||
      eqcase (name, "manifest") || eqcase (name, "todo") ||
      eqcase (name, "thanks") || eqcase (name, "credits") ||
      eqcase (name, "compat") || eqcase (name, "posix") ||
      eqcase (name, "faq") || eqcase (name, "intro") ||
      eqcase (name, "hacking") || eqcase (name, "contributing"))
    return SUGG_ICON_TXT;
  if (eqcase (name, "configure") || eqcase (name, "config.status") ||
      eqcase (name, "config.guess") || eqcase (name, "config.sub"))
    return SUGG_ICON_MAKE;

  dot = strrchr (name, '.');
  if (dot == 0 || dot == name || dot[1] == '\0')
    return SUGG_ICON_FIL;
  dot++;

  for (i = 0; ext_map[i].ext; i++)
    if (eqcase (dot, ext_map[i].ext))
      return ext_map[i].icon;
  return SUGG_ICON_FIL;
}

/* Where removable media are mounted: /media, by the FHS and by udisks2
   on Debian and Ubuntu (/media/USER/LABEL), and /run/media, by udisks2
   elsewhere.  /mnt is not one of them: the FHS gives it to file systems
   mounted by hand for a while - a network share, a disk image, the
   Windows drives under WSL - which the popup used to call "usb".  A
   root matches only as whole path components: /mediawiki is not under
   /media, though the old prefix test said it was. */
static const char *const removable_roots[] =
{
  "/media",
  "/run/media",
  (const char *)0
};

int
sugg_mount_icon (const char *dirpath)
{
  size_t n;
  int i;

  if (dirpath == 0)
    return SUGG_ICON_MOUNT;
  for (i = 0; removable_roots[i]; i++)
    {
      n = strlen (removable_roots[i]);
      if (strncmp (dirpath, removable_roots[i], n) == 0 &&
	  (dirpath[n] == '\0' || dirpath[n] == '/'))
	return SUGG_ICON_USB;
    }
  return SUGG_ICON_MOUNT;
}

/* See fileicons.h.  The renderer and the engine once kept a copy each. */
int
sugg_icon_dir_p (int icon)
{
  return icon == SUGG_ICON_DIR || icon == SUGG_ICON_PARENT ||
	 icon == SUGG_ICON_HOME || icon == SUGG_ICON_LINK ||
	 icon == SUGG_ICON_GIT || icon == SUGG_ICON_MOUNT ||
	 icon == SUGG_ICON_USB;
}
