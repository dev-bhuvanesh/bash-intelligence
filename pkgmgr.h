/* pkgmgr.h -- Bash software management assistant: distribution and
   package-manager detection, and common-name resolution. */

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
*/

#ifndef _PKGMGR_H_
#define _PKGMGR_H_

/* The package managers this assistant knows how to drive. */
typedef enum pkg_backend
{
  PKG_NONE = 0,
  PKG_APT,			/* Debian, Ubuntu and derivatives */
  PKG_DNF,			/* Fedora, RHEL 8+, CentOS Stream */
  PKG_YUM,			/* older RHEL and CentOS */
  PKG_PACMAN,			/* Arch, Manjaro, EndeavourOS */
  PKG_ZYPPER,			/* openSUSE, SLES */
  PKG_APK			/* Alpine */
}
pkg_backend_t;

/* Detect the package manager for this system.  The distribution is
   read from /etc/os-release (ID, then ID_LIKE); the result is only
   accepted when the corresponding tool is actually present in $PATH,
   and a $PATH scan is used as a fallback when os-release is missing
   or unrecognized.  The answer is computed once and cached. */
extern pkg_backend_t pkg_detect_backend (void);

/* Human-readable names for messages: "apt", "dnf", ...; and the
   distribution ID from /etc/os-release ("ubuntu", "fedora", ...) or
   "unknown". */
extern const char *pkg_backend_name (pkg_backend_t b);
extern const char *pkg_distro_id (void);

/* Resolve a name the user typed ("visual studio code") to the package
   name for backend B ("code").  Matching ignores case, leading and
   trailing blanks, runs of blanks, and '-' versus ' ', and accepts
   every spelling in the one table of spellings that the package
   names, the vendor repositories and the download database share
   ("vscode", "VS Code").  When the name is not in the table it is
   returned unchanged (lowercased, blank runs turned into one '-'), so
   real package names always work.  NULL when the table knows the
   software is not packaged for B.  The returned string is malloc'd and
   owned by the caller. */
extern char *pkg_resolve_name (const char *user_name, pkg_backend_t b);

/* Non-zero when USER_NAME, or a spelling of it, has a row in the
   built-in table of package names. */
extern int pkg_name_is_known (const char *user_name);

/* Whether the commands built from here on pass the package manager's
   own assume-yes option (pkg -y).  Off by default, so the package
   manager shows its transaction and asks before changing anything. */
extern void pkg_set_assume_yes (int on);

/* Build the shell command for an operation on package PKG with
   backend B.  Returns a malloc'd string the caller owns, or NULL when
   the backend has no command for that operation.
   pkg_cmd_installed_query builds a silent "is it installed?" test
   whose exit status is the answer. */
extern char *pkg_cmd_install (pkg_backend_t b, const char *pkg);
extern char *pkg_cmd_update (pkg_backend_t b, const char *pkg);
extern char *pkg_cmd_remove (pkg_backend_t b, const char *pkg);
extern char *pkg_cmd_info (pkg_backend_t b, const char *pkg);
extern char *pkg_cmd_installed_query (pkg_backend_t b, const char *pkg);

/* Test whether PKG can be installed from the repositories that are
   configured right now.  Exit status zero means yes. */
extern char *pkg_cmd_available_query (pkg_backend_t b, const char *pkg);

/* Some software is not carried by the distribution and needs its
   vendor's repository added first (Chrome, VS Code, Docker CE, ...).
   Returns the commands that add that repository for backend B, or
   NULL when USER_NAME needs no such step or the recipe is unknown
   for this backend.  The caller owns the string.  Like every other
   command here it is only generated: running it is the builtin's
   job, after the user has seen it and agreed. */
extern char *pkg_repo_setup_cmd (pkg_backend_t b, const char *user_name);

/* The vendor whose repository pkg_repo_setup_cmd would add, for the
   confirmation message ("Google", "Microsoft", ...), or NULL. */
extern const char *pkg_repo_vendor (const char *user_name);

/* The curated download database: the official installation commands
   for a piece of software, in the order they must run.  Matching is
   pkg_resolve_name's: case, extra blanks, hyphens and underscores are
   ignored, and every spelling in the shared table is accepted.
   Stores malloc'd commands in OUT, which the caller frees, and returns
   how many were stored, or 0 when the name is not in the database.
   Nothing is executed here. */
#define PKG_DOWNLOAD_MAX_CMDS	4
extern int pkg_download_cmds (const char *user_name, char **out, int max);

/* The command that reports whether a download-database entry is
   already installed (exit status zero means it is), or NULL when no
   such test is known.  The caller owns the string. */
extern char *pkg_download_check_cmd (const char *user_name);

/* The command that uninstalls a download-database entry (a snap
   removal, or the entry's own recipe), or NULL.  Caller owns it. */
extern char *pkg_download_remove_cmd (const char *user_name);

/* "snap" when the software is installed from a snap, else NULL. */
extern const char *pkg_download_source (const char *user_name);

/* The command describing a download-database entry ("snap info x"),
   or NULL when the package manager's own info command should be used
   instead.  Caller owns the string. */
extern char *pkg_download_info_cmd (const char *user_name);

/* The in-place update command for a download-database entry ("snap
   refresh x"), or NULL when re-running the installation commands is
   the way to get the newest version.  Caller owns the string. */
extern char *pkg_download_update_cmd (const char *user_name);

/* An entry's installation commands joined with && .  Caller owns. */
extern char *pkg_download_joined_cmd (const char *user_name);

/* The canonical database name matched by pkg_download_cmds, for
   messages, or NULL when there was no match. */
extern const char *pkg_download_match (const char *user_name);

/* The one package manager a download-database entry's commands need
   (PKG_APT for Chrome's .deb), or PKG_NONE when they need none or
   the name is not in the database. */
extern pkg_backend_t pkg_download_backend (const char *user_name);

/* Non-zero when a download-database entry can run on a system whose
   package manager is B: one tied to a package manager only on that
   one, a snap only where the snap tool is on $PATH.  Zero when the
   name is not in the database.  install uses this to choose between
   the download and the vendor's repository. */
extern int pkg_download_usable (const char *user_name, pkg_backend_t b);

/* Non-zero when TOOL is an executable in $PATH; exported so the
   builtin can warn when a command needs snap and snap is absent. */
extern int pkg_tool_present (const char *tool);

/* Quote S for safe inclusion in a shell command line, single-quoting
   it and escaping any embedded single quotes.  Result is malloc'd. */
extern char *pkg_shell_quote (const char *s);

/* Defined with the builtin in builtins/pkg.def, not here: this file
   builds strings and runs nothing.  Adds pkg to the shell's builtins;
   initialize_readline calls it in interactive shells only.  Non-zero
   when pkg was added, zero when something else already answers to the
   name. */
extern int pkg_register_builtin (void);

#endif /* _PKGMGR_H_ */
