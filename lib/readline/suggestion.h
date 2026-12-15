/* suggestion.h -- Bash IntelliSense: interactive suggestion popup engine. */

/* Copyright (C) 2026 Free Software Foundation, Inc.

   This file is part of the GNU Readline Library (Readline), a library
   for reading lines of text with interactive input and history editing.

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

#ifndef _SUGGESTION_H_
#define _SUGGESTION_H_

#ifdef __cplusplus
extern "C" {
#endif

/* Icon classes attached to popup entries.  The popup draws no glyphs:
   a class shows as its type label, a name colour in the flat theme,
   and for a directory-like class (sugg_icon_dir_p) a trailing '/'. */
enum sugg_icon
  {
    SUGG_ICON_CMD = 0,		/* executable command */
    SUGG_ICON_DIR,		/* plain directory */
    SUGG_ICON_PARENT,		/* ".." parent directory */
    SUGG_ICON_HOME,		/* the user's home directory */
    SUGG_ICON_LINK,		/* symbolic link to a directory */
    SUGG_ICON_GIT,		/* directory containing a .git repository */
    SUGG_ICON_MOUNT,		/* directory that is a mount point */
    SUGG_ICON_USB,		/* removable media mount (/media, /run/media) */
    SUGG_ICON_HIST,		/* line from the command history */
    SUGG_ICON_TIP,		/* cheat-sheet argument hint */
    /* file classes (fileicons.c maps names to these) */
    SUGG_ICON_FIL, SUGG_ICON_C, SUGG_ICON_PY, SUGG_ICON_JS,
    SUGG_ICON_TS, SUGG_ICON_HTML, SUGG_ICON_CSS, SUGG_ICON_JAVA,
    SUGG_ICON_GO, SUGG_ICON_RUST, SUGG_ICON_RUBY, SUGG_ICON_PHP,
    SUGG_ICON_SH, SUGG_ICON_CFG, SUGG_ICON_SQL, SUGG_ICON_MD,
    SUGG_ICON_TXT, SUGG_ICON_IMG, SUGG_ICON_AUD, SUGG_ICON_VID,
    SUGG_ICON_PDF, SUGG_ICON_DOC, SUGG_ICON_XLS, SUGG_ICON_PPT,
    SUGG_ICON_ZIP, SUGG_ICON_LOCK, SUGG_ICON_MAKE, SUGG_ICON_DOCKER,
    SUGG_ICON_CSHARP,
    SUGG_ICON_CHDR,		/* C/C++ header file */
    SUGG_ICON_BIN,		/* object file / binary artefact */
    SUGG_ICON_DIFF,		/* patch or diff */
    SUGG_ICON_MAN,		/* manual page */
    SUGG_ICON_MAX
  };

/* One entry displayed in the suggestion popup. */
typedef struct sugg_item
  {
    char *text;			/* suggestion text (malloc'd, owned by engine) */
    int icon;			/* one of enum sugg_icon */
    const char *desc;		/* optional short description (static string,
				   not owned); NULL falls back to the
				   icon's generic type label */
  }
sugg_item_t;

/* Hard limits used across the suggestion subsystem. */
#define SUGG_MAX_ITEMS		128	/* max candidates kept after ranking */
#define SUGG_POPUP_VISIBLE	8	/* max rows shown at once in the popup */

/* Initialize the suggestion engine: installs the redisplay hook and the
   popup key bindings.  Safe to call more than once.  Does nothing when
   the session is not a terminal or the feature is disabled through the
   BASH_INTELLISENSE environment variable. */
extern void sugg_initialize (void);

/* Feed an extra command name into the command matcher for the rest of
   the session, in addition to $PATH executables.  Names that come and
   go - builtins enabled and disabled, aliases, functions - belong to
   the names hook below instead. */
extern void sugg_add_command (const char *name);

/* The names a command can be besides a program on $PATH, as they stand
   at this prompt: builtins, reserved words, aliases, functions.  The
   engine asks once at the start of every command line, so a function
   defined at one prompt is offered at the next, and one unset, or a
   builtin disabled, is not.  The hook calls ADD once per name, in the
   same order each time for the same names. */
typedef void sugg_name_add_func_t (const char *name);
typedef void sugg_names_func_t (sugg_name_add_func_t *add);

extern void sugg_set_names_hook (sugg_names_func_t *);

/* What the application is reading a line for.  Readline cannot tell a
   command line from a `read -e' reply or a here-document body; the
   application can, and says so through the hook below, which is asked
   once at the start of every line.  Without a hook every line is an
   active, complete command line. */
#define SUGG_CTX_ACTIVE		0x01	/* show suggestions on this line */
#define SUGG_CTX_CONTINUED	0x02	/* the line continues an unfinished
					   command (a PS2 line) */

typedef int sugg_context_func_t (void);

extern void sugg_set_context_hook (sugg_context_func_t *);

/* Register the engine's key commands by name (intellisense-previous,
   intellisense-accept-line, ...) so inputrc and `bind' can refer to
   them.  Call before rl_initialize reads the init file.  Does nothing
   when BASH_INTELLISENSE disables the feature. */
extern void sugg_register_functions (void);

/* Returns non-zero when the suggestion engine is active for this
   session. */
extern int sugg_enabled_p (void);

#ifdef __cplusplus
}
#endif

#endif /* _SUGGESTION_H_ */
