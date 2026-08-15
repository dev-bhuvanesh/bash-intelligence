/* cheats.c -- Bash IntelliSense: built-in command cheat sheet. */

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

   A small, curated "Linux commands cheat sheet" compiled into the
   shell: for each common command, the flags and subcommands people
   reach for most.  The popup offers these while the user types a
   command's arguments, so the common case never needs a trip to the
   man page.  Static data only - no allocation, no filesystem. */

#define READLINE_LIBRARY

#if defined (HAVE_CONFIG_H)
#  include <config.h>
#endif

#include <string.h>

#include "cheats.h"

/* One entry per command; each list is ordered roughly by usefulness
   and terminated with NULL. */
typedef struct cheat_ent
{
  const char *cmd;
  const char * const *args;
}
cheat_ent_t;

static const char * const args_ls[] =
  { "-la", "-lah", "-l", "-a", "-lh", "-R", "-t", "-S", "-r", "-i",
    "--all", "--help", 0 };
static const char * const args_mkdir[] =
  { "-p", "-v", "--help", 0 };
static const char * const args_rm[] =
  { "-r", "-f", "-rf", "-i", "-v", "--help", 0 };
static const char * const args_cp[] =
  { "-r", "-i", "-v", "-a", "-u", "--help", 0 };
static const char * const args_mv[] =
  { "-i", "-v", "-n", "--help", 0 };
static const char * const args_cat[] =
  { "-n", "-b", "-A", "--help", 0 };
static const char * const args_echo[] =
  { "$HOME", "$PATH", "$PWD", "$USER", "-n", "-e", 0 };
static const char * const args_chmod[] =
  { "+x", "755", "644", "-R", "u+x", "a+r", "--help", 0 };
static const char * const args_chown[] =
  { "-R", "--help", 0 };
static const char * const args_find[] =
  { ".", "-name", "-type f", "-type d", "-size", "-mtime", "--help", 0 };
static const char * const args_grep[] =
  { "-i", "-r", "-n", "-v", "-l", "-c", "-E", "-w", "--help", 0 };
static const char * const args_ps[] =
  { "aux", "-e", "-ef", "--help", 0 };
static const char * const args_kill[] =
  { "-9", "-15", "-l", "--help", 0 };
static const char * const args_df[] =
  { "-h", "-T", "--help", 0 };
static const char * const args_du[] =
  { "-h", "-sh", "-s", "--help", 0 };
static const char * const args_tar[] =
  { "-cvf", "-xvf", "-czvf", "-xzvf", "-tvf", "--help", 0 };
static const char * const args_zip[] =
  { "-r", "--help", 0 };
static const char * const args_unzip[] =
  { "-l", "-d", "--help", 0 };
static const char * const args_wget[] =
  { "-c", "-O", "-q", "--help", 0 };
static const char * const args_curl[] =
  { "-O", "-I", "-L", "-s", "-o", "--help", 0 };
static const char * const args_git[] =
  { "status", "add .", "commit -m", "push", "pull", "log", "branch",
    "checkout", "switch", "clone", "diff", "stash", "--help", 0 };
static const char * const args_head[] =
  { "-n", "-c", "--help", 0 };
static const char * const args_tail[] =
  { "-n", "-f", "-c", "--help", 0 };
static const char * const args_sort[] =
  { "-n", "-r", "-u", "-k", "--help", 0 };
static const char * const args_ln[] =
  { "-s", "-sf", "--help", 0 };
static const char * const args_touch[] =
  { "--help", 0 };
static const char * const args_ip[] =
  { "a", "addr", "link", "route", "--help", 0 };
static const char * const args_systemctl[] =
  { "status", "start", "stop", "restart", "enable", "disable",
    "--help", 0 };
static const char * const args_apt[] =
  { "update", "upgrade", "install", "remove", "search", "list",
    "--help", 0 };

/* The table itself, sorted by command name for readability; lookups
   are a linear scan over a couple dozen entries, well under the cost
   of a single stat(2). */
static const cheat_ent_t cheats[] =
{
  { "apt",	args_apt },
  { "cat",	args_cat },
  { "chmod",	args_chmod },
  { "chown",	args_chown },
  { "cp",	args_cp },
  { "curl",	args_curl },
  { "df",	args_df },
  { "du",	args_du },
  { "echo",	args_echo },
  { "find",	args_find },
  { "git",	args_git },
  { "grep",	args_grep },
  { "head",	args_head },
  { "ip",	args_ip },
  { "kill",	args_kill },
  { "ln",	args_ln },
  { "ls",	args_ls },
  { "mkdir",	args_mkdir },
  { "mv",	args_mv },
  { "ps",	args_ps },
  { "rm",	args_rm },
  { "sort",	args_sort },
  { "systemctl", args_systemctl },
  { "tail",	args_tail },
  { "tar",	args_tar },
  { "touch",	args_touch },
  { "unzip",	args_unzip },
  { "wget",	args_wget },
  { "zip",	args_zip },
  { 0,		0 }
};

/* Options that apply to almost every program. */
const char * const sugg_cheat_universal[] =
  { "--help", "--version", "-h", "-v", "-r", "-f", "-i", "-a", "-l",
    "-n", "-q", "-s", "-o", "-c", 0 };

/* Public: find the cheat list for CMD, or NULL. */
const char * const *
sugg_cheat_lookup (const char *cmd)
{
  int i;

  if (cmd == 0 || *cmd == '\0')
    return 0;
  for (i = 0; cheats[i].cmd; i++)
    if (strcmp (cheats[i].cmd, cmd) == 0)
      return cheats[i].args;
  return 0;
}
