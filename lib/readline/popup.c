/* popup.c -- Bash IntelliSense: in-terminal popup renderer. */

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

   The popup is rendered with plain VT100/ECMA-48 control sequences on
   the lines below the readline edit line.  No alternate screen, no
   curses, no subprocesses, and no questions to the terminal.

   Every position is relative to readline's own model of the display:
   _rl_last_v_pos and _rl_last_c_pos say where the cursor is inside the
   edit area and _rl_vis_botlin which row of it is the last.  The popup
   occupies the rows directly below that last row.  A frame moves down
   to it, makes room with newlines (which scroll the screen when the
   edit line sits at the bottom, carrying the edit line up with it),
   draws, and climbs back by the number of rows it went down.  Readline
   tracks its own cursor the same relative way, so a scroll never
   leaves the two disagreeing.

   This replaced a cursor-position (DSR, ESC[6n) round trip per frame.
   That cost one terminal round trip per keystroke, which is visible
   over ssh, and a reply arriving after its timeout was read as typed
   input: "[12;5R" appeared in the edit line and ran with it. */

#define READLINE_LIBRARY

#if defined (HAVE_CONFIG_H)
#  include <config.h>
#endif

#include <sys/types.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

#if defined (HAVE_UNISTD_H)
#  include <unistd.h>
#endif
#if defined (HAVE_STDLIB_H)
#  include <stdlib.h>
#else
#  include "ansi_stdlib.h"
#endif
#if defined (HAVE_LANGINFO_CODESET)
#  include <langinfo.h>
#endif
#if defined (HANDLE_MULTIBYTE)
#  include <wchar.h>
#endif

#include <ctype.h>
#if defined (HANDLE_MULTIBYTE)
#  include <wctype.h>
#endif

#include "rldefs.h"
#include "readline.h"
#include "rlshell.h"
#include "rlprivate.h"
#include "xmalloc.h"
#include "popup.h"

/* Maximum number of screen columns the popup may occupy. */
#define SUGG_LABEL_MAX	48	/* longest label column allowed */
#define SUGG_NAME_GAP	2	/* blank columns between the name column
				   and the description column; every
				   description starts at the same X, so
				   this is the single knob controlling
				   how far right that column sits */
#define SUGG_DESC_MIN	4	/* a description column narrower than
				   this can only ever show "..." - drop
				   it entirely and give the width back */
#define POPUP_MAX_WIDTH		60
#define POPUP_MIN_WIDTH		16

/* What is on the screen.  Rows are counted from the first row of the
   edit area, the coordinate readline's _rl_last_v_pos uses, so they stay
   valid when the screen scrolls: everything moves together. */
static int popup_on_screen = 0;		/* a popup is currently drawn */
static int pop_top = 0;			/* first popup row */
static int pop_rows = 0;		/* rows the popup occupies */
static int win_first = 0;		/* first visible item (scroll window) */

/* Growable output buffer: the whole popup is emitted with one write(2)
   to minimize flicker.  Reused across draws (no per-keystroke
   allocation once it has grown to its working size). */
static char *obuf = 0;
static size_t obuf_len = 0, obuf_cap = 0;

/* Append LEN bytes of S to the output buffer. */
static void
out_mem (const char *s, size_t len)
{
  if (obuf_len + len + 1 > obuf_cap)
    {
      obuf_cap = (obuf_cap ? obuf_cap * 2 : 4096);
      while (obuf_len + len + 1 > obuf_cap)
	obuf_cap *= 2;
      obuf = (char *)xrealloc (obuf, obuf_cap);
    }
  memcpy (obuf + obuf_len, s, len);
  obuf_len += len;
}

/* Append the NUL-terminated string S. */
static void
out_str (const char *s)
{
  out_mem (s, strlen (s));
}

/* Relative cursor motion.  CUU/CUD/CUF treat a count of 0 as 1, so a
   zero move emits nothing.  The count is always written out: tests
   recognise the end of a frame by the parameterised CUU, which readline
   itself never sends (it moves up one row at a time). */
static void
out_move (int n, int final)
{
  char seq[32];

  if (n <= 0)
    return;
  sprintf (seq, "\033[%d%c", n, final);
  out_str (seq);
}

#define out_up(n)	out_move ((n), 'A')
#define out_down(n)	out_move ((n), 'B')
#define out_right(n)	out_move ((n), 'C')

/* Flush the output buffer to the terminal with a single write.
   Readline writes through stdio and this bypasses it, so readline's
   buffered output goes first: every relative move here starts from
   where readline's last output left the cursor. */
static void
out_flush (void)
{
  int fd;
  size_t off;
  ssize_t r;

  if (rl_outstream)
    fflush (rl_outstream);
  fd = rl_outstream ? fileno (rl_outstream) : 1;
  for (off = 0; off < obuf_len; )
    {
      r = write (fd, obuf + off, obuf_len - off);
      if (r <= 0)
	{
	  if (r < 0 && errno == EINTR)
	    continue;
	  break;
	}
      off += (size_t)r;
    }
  obuf_len = 0;
}

/* ---------------------------------------------------------------- */
/*		    Locale / width computations			    */
/* ---------------------------------------------------------------- */

/* Return non-zero when the terminal encoding is UTF-8, so Unicode
   borders and icons can be used; otherwise fall back to pure ASCII. */
static int
utf8_locale_p (void)
{
  static int cached = -1;
  char *v;

  if (cached >= 0)
    return cached;
#if defined (HAVE_LANGINFO_CODESET)
  v = nl_langinfo (CODESET);
  if (v && (strstr (v, "UTF-8") || strstr (v, "utf8") || strstr (v, "UTF8")))
    {
      cached = 1;
      return cached;
    }
#endif
  v = getenv ("LC_ALL");
  if (v == 0 || *v == '\0')
    v = getenv ("LC_CTYPE");
  if (v == 0 || *v == '\0')
    v = getenv ("LANG");
  cached = (v && (strstr (v, "UTF-8") || strstr (v, "utf8"))) ? 1 : 0;
  return cached;
}

/* Number of display columns S occupies (best effort). */
static int
display_width (const char *s)
{
#if defined (HANDLE_MULTIBYTE)
  mbstate_t ps;
  wchar_t wc;
  size_t len, consumed;
  int w, cols;

  memset (&ps, 0, sizeof (ps));
  len = strlen (s);
  cols = 0;
  while (len > 0)
    {
      consumed = mbrtowc (&wc, s, len, &ps);
      if (consumed == (size_t)-1 || consumed == (size_t)-2 || consumed == 0)
	{			/* invalid byte: count it as one column */
	  cols++;
	  s++;
	  len--;
	  memset (&ps, 0, sizeof (ps));
	  continue;
	}
      w = wcwidth (wc);
      cols += (w > 0) ? w : 0;
      s += consumed;
      len -= consumed;
    }
  return cols;
#else
  return (int)strlen (s);
#endif
}

/* ---------------------------------------------------------------- */
/*			     Icons				    */
/* ---------------------------------------------------------------- */

/* Unicode icon strings; every glyph below renders 2 columns wide on
   VS16-aware terminals.  The parallel ASCII table is used when the
   locale is not UTF-8. */
static const char * const icon_utf8[SUGG_ICON_MAX] =
{
  "\342\232\231\357\270\217",		/* CMD    U+2699 U+FE0F gear */
  "\360\237\223\201",			/* DIR    U+1F4C1 folder */
  "\342\254\205\357\270\217",		/* PARENT U+2B05 U+FE0F left arrow */
  "\360\237\217\240",			/* HOME   U+1F3E0 house */
  "\360\237\224\227",			/* LINK   U+1F517 link */
  "\360\237\214\277",			/* GIT    U+1F33F herb */
  "\360\237\222\275",			/* MOUNT  U+1F4BD minidisc */
  "\360\237\224\214",			/* USB    U+1F50C plug */
  "\360\237\225\230",			/* HIST   U+1F558 clock face */
  "\360\237\223\226",			/* TIP    U+1F4D6 open book */
  "\360\237\223\204",			/* FIL    U+1F4C4 page */
  "C",				/* C      letter, like a file manager */
  "\360\237\220\215",			/* PY     U+1F40D snake */
  "\360\237\237\250",			/* JS     U+1F7E8 yellow square */
  "\360\237\237\246",			/* TS     U+1F7E6 blue square */
  "\360\237\214\220",			/* HTML   U+1F310 globe */
  "\360\237\216\250",			/* CSS    U+1F3A8 palette */
  "\342\230\225",			/* JAVA   U+2615 coffee */
  "\360\237\220\271",			/* GO     U+1F439 hamster */
  "\360\237\246\200",			/* RUST   U+1F980 crab */
  "\360\237\222\216",			/* RUBY   U+1F48E gem */
  "\360\237\220\230",			/* PHP    U+1F418 elephant */
  "\360\237\220\232",			/* SH     U+1F41A shell */
  "\360\237\224\247",			/* CFG    U+1F527 wrench */
  "\360\237\227\203",			/* SQL    U+1F5C3 card box */
  "\360\237\223\235",			/* MD     U+1F4DD memo */
  "\360\237\223\203",			/* TXT    U+1F4C3 page curl */
  "\360\237\226\274",			/* IMG    U+1F5BC frame */
  "\360\237\216\265",			/* AUD    U+1F3B5 note */
  "\360\237\216\254",			/* VID    U+1F3AC clapper */
  "\360\237\223\225",			/* PDF    U+1F4D5 red book */
  "\360\237\223\230",			/* DOC    U+1F4D8 blue book */
  "\360\237\223\227",			/* XLS    U+1F4D7 green book */
  "\360\237\223\231",			/* PPT    U+1F4D9 orange book */
  "\360\237\223\246",			/* ZIP    U+1F4E6 package */
  "\360\237\224\222",			/* LOCK   U+1F512 lock */
  "\360\237\233\240",			/* MAKE   U+1F6E0 hammer+wrench */
  "\360\237\220\263",			/* DOCKER U+1F433 whale */
  "\360\237\237\252",			/* CSHARP U+1F7EA purple square */
  "h",				/* CHDR   letter */
  "\342\232\231",			/* BIN    U+2699 gear */
  "\360\237\224\200",			/* DIFF   U+1F500 arrows */
  "\360\237\223\226",			/* MAN    U+1F4D6 book */
};
#define ICON_UTF8_WIDTH	2

static const char * const icon_ascii[SUGG_ICON_MAX] =
{
  "[CMD]", "[DIR]", "[..] ", "[HOM]", "[LNK]", "[GIT]", "[MNT]", "[USB]",
  "[HIS]", "[TIP]",
  "[FIL]", "[C]  ", "[PY] ", "[JS] ", "[TS] ", "[HTM]", "[CSS]", "[JAV]",
  "[GO] ", "[RS] ", "[RB] ", "[PHP]", "[SH] ", "[CFG]", "[SQL]", "[MD] ",
  "[TXT]", "[IMG]", "[AUD]", "[VID]", "[PDF]", "[DOC]", "[XLS]", "[PPT]",
  "[ZIP]", "[LCK]", "[MAK]", "[DKR]", "[C#] ", "[H]  ",
  "[BIN]", "[DIF]", "[MAN]",
};
#define ICON_ASCII_WIDTH 5

/* ---------------------------------------------------------------- */
/*		       Terminal-safe text				    */
/* ---------------------------------------------------------------- */

/* Room for the longest name the popup shows after escaping: a file name
   is at most NAME_MAX (255) bytes and every byte may grow to two ("^X"),
   and a history line is cut to fit. */
#define SAFE_MAX	1024

/* Return S made safe to write to the terminal: S itself when it is
   plain printable ASCII (the common case, no copy), otherwise a copy in
   BUF with control characters shown as ^X, DEL as ^?, and bytes or
   characters the locale cannot print as '?'.

   The popup shows file names exactly as the file system returns them,
   and a name may contain any byte but '/' and NUL.  Written raw, an
   escape sequence in a file name was executed by the terminal: it
   could clear the screen, retitle the window, or move the cursor so
   that the popup overwrote the edit line.  History lines can carry the
   same bytes (typed with C-v ESC).  Everything the popup prints from
   outside its own tables goes through here first; widths are measured
   on the result, so the frame stays a clean rectangle. */
static const char *
safe_text (const char *s, char *buf, size_t bufsz)
{
  const unsigned char *p;
  size_t o, left;
#if defined (HANDLE_MULTIBYTE)
  mbstate_t st;
  wchar_t wc;
  size_t n;
  int mb;
#endif

  for (p = (const unsigned char *)s; *p >= 0x20 && *p < 0x7f; p++)
    ;
  if (*p == '\0')
    return s;

  o = 0;
  left = strlen (s);
#if defined (HANDLE_MULTIBYTE)
  mb = MB_CUR_MAX > 1;
  memset (&st, 0, sizeof (st));
#endif
  for (p = (const unsigned char *)s; *p && o + 3 < bufsz; )
    {
      if (*p < 0x20 || *p == 0x7f)
	{
	  buf[o++] = '^';
	  buf[o++] = (*p == 0x7f) ? '?' : (char)(*p + '@');
	  p++;
	  left--;
	  continue;
	}
      if (*p < 0x80)
	{
	  buf[o++] = (char)*p++;
	  left--;
	  continue;
	}
#if defined (HANDLE_MULTIBYTE)
      if (mb)
	{
	  n = mbrtowc (&wc, (const char *)p, left, &st);
	  if (n == (size_t)-1 || n == (size_t)-2 || n == 0 || iswprint (wc) == 0)
	    {
	      buf[o++] = '?';
	      p++;
	      left--;
	      memset (&st, 0, sizeof (st));
	      continue;
	    }
	  if (o + n + 1 > bufsz)
	    break;
	  memcpy (buf + o, p, n);
	  o += n;
	  p += n;
	  left -= n;
	  continue;
	}
#endif
      buf[o++] = isprint (*p) ? (char)*p : '?';
      p++;
      left--;
    }
  buf[o] = '\0';
  return buf;
}

/* ---------------------------------------------------------------- */
/*		       Position and erasing				    */
/* ---------------------------------------------------------------- */

/* The cursor's screen column, used only to place the popup under the
   word being completed.  Readline keeps _rl_last_c_pos as a screen
   column in multibyte locales but as a buffer index in single-byte
   ones, where on the prompt's row it also counts the prompt's invisible
   bytes (the colour escapes between \001 and \002).  An estimate that is
   off for an unusual prompt only shifts the popup sideways; the cursor
   itself is always returned with DECSC/DECRC, never by column. */
static int
cursor_column (void)
{
  int col, invis;
  const char *p;

  col = _rl_last_c_pos;
#if defined (HANDLE_MULTIBYTE)
  if (MB_CUR_MAX > 1 && rl_byte_oriented == 0)
    return (col > 0) ? col : 0;
#endif
  if (_rl_last_v_pos == 0 && rl_prompt)
    {
      p = strrchr (rl_prompt, '\n');
      p = p ? p + 1 : rl_prompt;
      for (invis = 0; *p; p++)
	if (*p == RL_PROMPT_START_IGNORE)
	  {
	    for (p++; *p && *p != RL_PROMPT_END_IGNORE; p++)
	      invis++;
	    if (*p == '\0')
	      break;
	  }
      col -= invis;
    }
  return (col > 0) ? col : 0;
}

/* Erase rows FIRST..LAST of the edit-area coordinate system with the
   cursor on row CUR, and put the cursor back exactly where it was.
   DECSC/DECRC (ESC 7 / ESC 8) restore the column without anyone having
   to know it, which matters because readline's own idea of the column
   is not a screen column in every locale (see cursor_column). */
static void
erase_rows (int cur, int first, int last)
{
  int i;

  if (first > last)
    return;
  out_str ("\0337");
  out_down (first - cur);
  for (i = first; i <= last; i++)
    {
      if (i > first)
	out_str ("\033[B");
      out_str ("\033[2K");
    }
  out_str ("\0338");
  out_flush ();
}

/* ---------------------------------------------------------------- */
/*			   Public API				    */
/* ---------------------------------------------------------------- */

/* The renderer asks the terminal nothing, so it works wherever the edit
   line itself does.  Kept so callers need not know that. */
int
sugg_popup_usable (void)
{
  return 1;
}

/* Forget any remembered on-screen popup without touching the terminal.
   Used after a resize, where the rows the popup occupied have been
   reflowed or discarded by the terminal, and at the start of each line,
   where the rows belong to whatever the last command printed. */
void
sugg_popup_forget (void)
{
  popup_on_screen = 0;
  pop_top = pop_rows = 0;
  win_first = 0;
}

/* Non-zero while a popup is visible. */
int
sugg_popup_visible (void)
{
  return popup_on_screen;
}

/* Erase the popup if one is currently on the screen.  Rows the edit
   area has grown into since the popup was drawn now hold the user's
   text and are left alone. */
void
sugg_popup_clear (void)
{
  int first;

  if (popup_on_screen == 0)
    return;
  first = (pop_top > _rl_vis_botlin) ? pop_top : _rl_vis_botlin + 1;
  erase_rows (_rl_last_v_pos, first, pop_top + pop_rows - 1);
  sugg_popup_forget ();
}

/* See popup.h.  Readline believed the rows below its edit area were
   blank, so when the line wraps into a popup row it paints the text and
   leaves whatever lies to the right of it.  Rows wholly inside the
   wrapped text are overwritten end to end; only the last edit row can
   keep a tail of the popup. */
int
sugg_popup_overlap (void)
{
  return popup_on_screen && pop_top <= _rl_vis_botlin &&
	 _rl_vis_botlin < pop_top + pop_rows;
}

/* See popup.h. */
void
sugg_popup_erase_eol (void)
{
  out_str ("\033[K");
  out_flush ();
}

/* See popup.h. */
void
sugg_popup_trim (void)
{
  int bottom;

  if (popup_on_screen == 0 || pop_top > _rl_vis_botlin)
    return;
  bottom = pop_top + pop_rows;
  if (bottom <= _rl_vis_botlin + 1)
    sugg_popup_forget ();
  else
    {
      pop_rows = bottom - (_rl_vis_botlin + 1);
      pop_top = _rl_vis_botlin + 1;
    }
}

/* See popup.h.  By the time this runs readline has already finished the
   line: _rl_vis_botlin is zero and the cursor has moved to the last edit
   row (Ctrl-C, EOF) or below it (accept-line).  Either way it is at or
   above the first popup row, and the rows from there down are erased so
   that what the command prints next does not land among stale menu
   rows. */
void
sugg_popup_end_line (int below)
{
  int cur, first;

  if (popup_on_screen == 0)
    return;
  cur = _rl_last_v_pos + (below ? 1 : 0);
  first = (pop_top > cur) ? pop_top : cur;
  erase_rows (cur, first, pop_top + pop_rows - 1);
  sugg_popup_forget ();
}

/* See popup.h.  Used after a resize: the terminal has reflowed the rows
   and the popup's remains are somewhere below the edit area, which is
   the last thing on the screen while a line is being read. */
void
sugg_popup_erase_below (void)
{
  out_str ("\033[J");
  out_flush ();
}

/* ---- flat theme (zsh-menu style) --------------------------------- */

/* Right-hand type label per icon class, shown dim/italic. */
static const char * const type_labels[SUGG_ICON_MAX] =
{
  "command", "directory", "parent directory", "home", "symlink", "git repo",
  "mount", "usb", "history", "hint",
  "file", "c source", "python", "javascript", "typescript", "html",
  "css", "java", "go", "rust", "ruby", "php", "shell", "config", "sql",
  "markdown", "text", "image", "audio", "video", "pdf", "document",
  "spreadsheet", "slides", "archive", "lock", "makefile", "docker",
  "csharp", "c header", "object", "patch", "manual",
};

/* 256-color foreground for the name in the flat theme, per class;
   0 means the default row foreground. */
static const short flat_name_color[SUGG_ICON_MAX] =
{
  0, 117, 117, 117, 117, 108, 117, 117, 0, 0,
  250, 33, 71, 178, 74, 166, 98, 130, 73, 137, 125, 99, 108, 245, 179,
  109, 250, 176, 216, 203, 160, 67, 71, 172, 179, 244, 95, 74, 99, 204, 243, 173, 79,

};

/* Nerd Font glyphs (private-use area), used when
   BASH_INTELLISENSE_ICONS=nerd and the locale is UTF-8.  Requires a
   patched "Nerd Font" in the terminal. */
static const char * const icon_nerd[SUGG_ICON_MAX] =
{
  "\357\204\240",			/* CMD    U+F120 */
  "\357\201\273",			/* DIR    U+F07B */
  "\357\205\210",			/* PARENT U+F148 */
  "\357\200\225",			/* HOME   U+F015 */
  "\357\203\201",			/* LINK   U+F0C1 */
  "\356\234\202",			/* GIT    U+E702 */
  "\357\202\240",			/* MOUNT  U+F0A0 */
  "\357\212\207",			/* USB    U+F287 */
  "\357\200\227",			/* HIST   U+F017 */
  "\357\200\255",			/* TIP    U+F02D */
  "\357\205\233",			/* FIL    U+F15B */
  "C",				/* C      letter */
  "\356\234\274",			/* PY     U+E73C */
  "\356\235\216",			/* JS     U+E74E */
  "\356\230\250",			/* TS     U+E628 */
  "\356\234\266",			/* HTML   U+E736 */
  "\356\235\211",			/* CSS    U+E749 */
  "\356\234\270",			/* JAVA   U+E738 */
  "\356\230\246",			/* GO     U+E626 */
  "\356\236\250",			/* RUST   U+E7A8 */
  "\356\234\271",			/* RUBY   U+E739 */
  "\356\234\275",			/* PHP    U+E73D */
  "\357\222\211",			/* SH     U+F489 */
  "\356\230\225",			/* CFG    U+E615 */
  "\357\207\200",			/* SQL    U+F1C0 */
  "\357\222\212",			/* MD     U+F48A */
  "\357\205\234",			/* TXT    U+F15C */
  "\357\207\205",			/* IMG    U+F1C5 */
  "\357\200\201",			/* AUD    U+F001 */
  "\357\200\275",			/* VID    U+F03D */
  "\357\207\201",			/* PDF    U+F1C1 */
  "\357\207\202",			/* DOC    U+F1C2 */
  "\357\207\203",			/* XLS    U+F1C3 */
  "\357\207\204",			/* PPT    U+F1C4 */
  "\357\207\206",			/* ZIP    U+F1C6 */
  "\357\200\243",			/* LOCK   U+F023 */
  "\357\202\255",			/* MAKE   U+F0AD */
  "\357\214\210",			/* DOCKER U+F308 */
  "\356\231\210",			/* CSHARP U+E648 */
  "h",				/* CHDR   letter */
  "\356\230\253",			/* BIN    U+E62B */
  "\357\221\200",			/* DIFF   U+F440 */
  "\357\200\255",			/* MAN    U+F02D */
};

/* Font Awesome glyphs only (the set shown in the Font Awesome
   gallery): flat monochrome pictograms, one cell wide.  Selected
   with BASH_INTELLISENSE_ICONS=fa; also needs a Nerd Font. */
static const char * const icon_fa[SUGG_ICON_MAX] =
{
  "\357\204\240",			/* CMD    U+F120 */
  "\357\201\273",			/* DIR    U+F07B */
  "\357\205\210",			/* PARENT U+F148 */
  "\357\200\225",			/* HOME   U+F015 */
  "\357\203\201",			/* LINK   U+F0C1 */
  "\357\207\223",			/* GIT    U+F1D3 */
  "\357\202\240",			/* MOUNT  U+F0A0 */
  "\357\212\207",			/* USB    U+F287 */
  "\357\200\227",			/* HIST   U+F017 */
  "\357\200\255",			/* TIP    U+F02D */
  "\357\205\233",			/* FIL    U+F15B */
  "C",				/* C      letter */
  "\357\207\211",			/* PY     U+F1C9 */
  "\357\207\211",			/* JS     U+F1C9 */
  "\357\207\211",			/* TS     U+F1C9 */
  "\357\204\273",			/* HTML   U+F13B */
  "\357\204\274",			/* CSS    U+F13C */
  "\357\207\211",			/* JAVA   U+F1C9 */
  "\357\207\211",			/* GO     U+F1C9 */
  "\357\207\211",			/* RUST   U+F1C9 */
  "\357\207\211",			/* RUBY   U+F1C9 */
  "\357\207\211",			/* PHP    U+F1C9 */
  "\357\204\240",			/* SH     U+F120 */
  "\357\200\223",			/* CFG    U+F013 */
  "\357\207\200",			/* SQL    U+F1C0 */
  "\357\205\234",			/* MD     U+F15C */
  "\357\205\234",			/* TXT    U+F15C */
  "\357\207\205",			/* IMG    U+F1C5 */
  "\357\200\201",			/* AUD    U+F001 */
  "\357\200\275",			/* VID    U+F03D */
  "\357\207\201",			/* PDF    U+F1C1 */
  "\357\207\202",			/* DOC    U+F1C2 */
  "\357\207\203",			/* XLS    U+F1C3 */
  "\357\207\204",			/* PPT    U+F1C4 */
  "\357\207\206",			/* ZIP    U+F1C6 */
  "\357\200\243",			/* LOCK   U+F023 */
  "\357\202\255",			/* MAKE   U+F0AD */
  "\357\210\232",			/* DOCKER U+F21A */
  "\357\207\211",			/* CSHARP U+F1C9 file-code */
  "h",				/* CHDR   letter */
  "\357\207\210",			/* BIN    U+F1C8 */
  "\357\221\200",			/* DIFF   U+F440 */
  "\357\200\255",			/* MAN    U+F02D */
};

/* Directory-like entries get a trailing '/' in the flat theme. */
static int
dirish_icon (int icon)
{
  return icon == SUGG_ICON_DIR || icon == SUGG_ICON_PARENT ||
	 icon == SUGG_ICON_HOME || icon == SUGG_ICON_LINK ||
	 icon == SUGG_ICON_GIT || icon == SUGG_ICON_MOUNT ||
	 icon == SUGG_ICON_USB;
}

/* Icon set selected by BASH_INTELLISENSE_ICONS: "nerd", the default
   (also for an unknown value), for the Nerd Font devicons/Font Awesome
   mix; "fa" or "fontawesome" for Font Awesome only; "emoji" without a
   patched Nerd Font.  Consulted only when an icon column is laid out,
   which the current layout never does (see iconw in sugg_popup_draw). */
#define ICONS_EMOJI	0
#define ICONS_NERD	1
#define ICONS_FA	2

static int
icon_set (void)
{
  char *v;

  v = sh_get_env_value ("BASH_INTELLISENSE_ICONS");
  if (v == 0)
    return ICONS_NERD;		/* default: per-type Nerd Font glyphs */
  if (strcmp (v, "emoji") == 0)
    return ICONS_EMOJI;		/* for terminals without a Nerd Font */
  if (strcmp (v, "fa") == 0 || strcmp (v, "fontawesome") == 0)
    return ICONS_FA;
  if (strcmp (v, "nerd") == 0)
    return ICONS_NERD;
  return ICONS_NERD;
}

/* Return the glyph for ICON under the current icon mode. */
static const char *
glyph_for (int icon, int unicode)
{
  if (unicode == 0)
    return icon_ascii[icon];
  switch (icon_set ())
    {
    case ICONS_NERD:	return icon_nerd[icon];
    case ICONS_FA:	return icon_fa[icon];
    default:		return icon_utf8[icon];
    }
}

/* Theme: flat by default in UTF-8 locales, classic box otherwise;
   BASH_INTELLISENSE_THEME=box|flat overrides. */
static int
flat_theme_p (int unicode)
{
  char *v;

  v = sh_get_env_value ("BASH_INTELLISENSE_THEME");
  if (v)
    {
      if (strcmp (v, "box") == 0)
	return 0;
      if (strcmp (v, "flat") == 0)
	return 1;
    }
  return unicode;
}

/* Number of leading bytes of S that fit in COLS display columns. */
static int
bytes_for_cols (const char *s, int cols)
{
  int used, w;
  const char *p, *q;
  wchar_t wc;
  mbstate_t st;
  size_t n;

  used = 0;
  p = s;
  memset (&st, 0, sizeof (st));
  while (*p)
    {
      n = mbrtowc (&wc, p, MB_CUR_MAX, &st);
      if (n == (size_t)-1 || n == (size_t)-2 || n == 0)
	{
	  q = p + 1;
	  w = 1;
	  memset (&st, 0, sizeof (st));
	}
      else
	{
	  q = p + n;
	  w = wcwidth (wc);
	  if (w < 0)
	    w = ((wc >= 0xE000 && wc <= 0xF8FF) ||
		 (wc >= 0xF0000 && wc <= 0x10FFFD)) ? 1 : 0;
	}
      if (used + w > cols)
	break;
      used += w;
      p = q;
    }
  return (int)(p - s);
}

/* The label text for one item: its description when set.  For
   commands (SUGG_ICON_CMD) and cheat-sheet flags (SUGG_ICON_TIP) a
   missing description means the caller found no real, human-readable
   text for it - the row shows a blank label rather than a generic
   placeholder word.  Every other icon class (directory, file type,
   history, ...) keeps its label, since "directory" or "python" is
   already a genuinely informative answer, not a stand-in. */
static const char *
item_label (const sugg_item_t *it)
{
  if (it->desc)
    return it->desc;
  if (it->icon == SUGG_ICON_CMD || it->icon == SUGG_ICON_TIP)
    return "";
  return type_labels[it->icon];
}

/* ---- scrollbar --------------------------------------------------- */

/* What the scrollbar gutter shows on one content row. */
#define SCROLL_NONE	0	/* the list fits: no gutter at all */
#define SCROLL_TRACK	1	/* gutter, but not under the thumb */
#define SCROLL_THUMB	2	/* the thumb itself */

/* Scrollbar geometry for one frame.  THUMB is its height in rows and is
   0 when the whole candidate list fits in the window, which is how the
   renderers know to draw no gutter at all. */
typedef struct scrollbar
{
  int thumb;			/* thumb height in rows, 0 = no scrollbar */
  int top;			/* first thumb row, relative to the window */
}
scrollbar_t;

/* Derive the thumb from the scroll window: COUNT candidates, VISIBLE
   rows on screen, FIRST the index at the top of the window.  This is
   the single source of scrollbar geometry - both themes render it, so
   the flat menu and the box frame can never disagree about where the
   user is in the list.  Pure arithmetic on the window state the caller
   has already clamped, so it costs nothing on the keystroke path and
   automatically covers every mode (commands, flags, directories,
   files) without any of them knowing a scrollbar exists. */
static void
scrollbar_compute (int count, int visible, int first, scrollbar_t *sb)
{
  int thumb, span, travel;

  sb->thumb = sb->top = 0;
  if (visible <= 0 || count <= visible)
    return;			/* everything fits: nothing to indicate */

  /* Thumb height is the visible fraction of the list, rounded to the
     nearest row, but never smaller than one: a list of several hundred
     would otherwise round away to nothing and leave the gutter blank. */
  thumb = (visible * visible + count / 2) / count;
  if (thumb < 1)
    thumb = 1;
  if (thumb > visible)
    thumb = visible;

  /* Map the window offset onto the rows the thumb can travel over.  The
     two endpoints are pinned rather than rounded: the thumb has to touch
     the top when the first item is showing and the bottom when the last
     one is, because "it stops moving" is how the eye reads the end of a
     list.  Rounding alone leaves it a row short on both ends. */
  span = count - visible;	/* > 0 here */
  travel = visible - thumb;
  if (first <= 0)
    sb->top = 0;
  else if (first >= span)
    sb->top = travel;
  else
    sb->top = (first * travel + span / 2) / span;

  if (sb->top < 0)
    sb->top = 0;
  else if (sb->top > travel)
    sb->top = travel;
  sb->thumb = thumb;
}

/* What row I of the window (0-based) shows in the gutter. */
static int
scroll_row_kind (const scrollbar_t *sb, int i)
{
  if (sb->thumb <= 0)
    return SCROLL_NONE;
  return (i >= sb->top && i < sb->top + sb->thumb) ? SCROLL_THUMB
						   : SCROLL_TRACK;
}

/* ---- flat theme: layout ------------------------------------------ */

/* The geometry of one popup frame, computed once per draw and handed
   to the renderer, which does no measuring of its own.  Every row is
   laid out as

     [1][icon_field][name_col][SUGG_NAME_GAP][desc_col][1]

   so a description always begins at the same X - column
   1 + icon_field + name_col + SUGG_NAME_GAP relative to start_col -
   regardless of how long that row's own name happens to be.  WIDTH is
   the same on every row, which is what keeps the shaded background a
   clean rectangle.

   That trailing column is also the scrollbar gutter when the list is
   longer than the window.  Reusing the pad column rather than adding
   one keeps WIDTH identical with and without a scrollbar, so a popup
   does not change shape as the candidate count crosses the window
   size, and no measurement here has to know about scrolling. */
typedef struct flat_layout
{
  int width, height;		/* the whole box                     */
  int name_col;			/* columns reserved for names        */
  int desc_col;			/* columns reserved for descriptions */
  int icon_field;		/* icon columns, 0 when unused       */
  int visible;			/* content rows                      */
}
flat_layout_t;

/* Measure the result set and fit it to the terminal.  Fills LO and
   returns 0, or -1 when not even a minimal frame fits.

   Called on every draw, so it makes exactly one pass over the items
   and allocates nothing.  The widths come from the whole result set
   rather than just the visible window: scrolling must not make the
   columns jump around underneath the user. */
static int
compute_flat_layout (const sugg_item_t *items, int count, int tcols,
		     int iconw, int visible, flat_layout_t *lo)
{
  int i, w, name_col, desc_col, chrome, limit, avail;
  char buf[SAFE_MAX];

  name_col = 1;
  desc_col = 0;
  for (i = 0; i < count; i++)
    {
      w = display_width (safe_text (items[i].text, buf, sizeof (buf))) +
	  (dirish_icon (items[i].icon) ? 1 : 0);
      if (w > name_col)
	name_col = w;
      w = display_width (safe_text (item_label (&items[i]), buf, sizeof (buf)));
      if (w > desc_col)
	desc_col = w;
    }
  if (desc_col > SUGG_LABEL_MAX)
    desc_col = SUGG_LABEL_MAX;

  /* Fixed overhead per row: leading space, optional icon field and its
     separator, the name/description gap, trailing space. */
  chrome = 1 + (iconw > 0 ? iconw + 1 : 0) + SUGG_NAME_GAP + 1;

  /* Never wider than the popup cap or the terminal itself. */
  limit = (POPUP_MAX_WIDTH < tcols) ? POPUP_MAX_WIDTH : tcols;
  avail = limit - chrome;
  if (avail < 1)
    return -1;

  /* Names keep their full width where possible and descriptions take
     what is left: a clipped description is still useful, while a
     clipped name is actively misleading (it briefly looks as though
     "lsb_release" had been renamed "lsb_rele"). */
  if (name_col > avail)
    name_col = avail;
  if (desc_col > avail - name_col)
    desc_col = avail - name_col;
  if (desc_col < SUGG_DESC_MIN)
    desc_col = 0;

  lo->name_col = name_col;
  lo->desc_col = desc_col;
  lo->icon_field = iconw;
  lo->visible = visible;
  lo->width = chrome + name_col + desc_col;
  lo->height = visible;
  return 0;
}

/* Copy LABEL into BUF fitted to COLS display columns, marking a cut
   with "...".  Returns the display width actually written.  BUF is
   caller-owned stack space; nothing here allocates. */
static int
fit_label (const char *label, int cols, char *buf, size_t bufsz)
{
  size_t nb;

  buf[0] = '\0';
  if (label == 0 || *label == '\0' || cols <= 0)
    return 0;

  if (display_width (label) <= cols)
    {
      nb = strlen (label);
      if (nb >= bufsz)
	nb = bufsz - 1;
      memcpy (buf, label, nb);
      buf[nb] = '\0';
      return display_width (buf);
    }

  if (cols < SUGG_DESC_MIN)
    return 0;
  nb = (size_t) bytes_for_cols (label, cols - 3);
  if (nb + 4 > bufsz)
    nb = bufsz - 4;
  memcpy (buf, label, nb);
  buf[nb] = buf[nb + 1] = buf[nb + 2] = '.';
  buf[nb + 3] = '\0';
  return display_width (buf);
}

/* Append one flat-theme row: " name<gap>description " on a shaded
   strip, the description left-aligned in dim italic at the column LO
   fixed for every row; the selected row uses a light strip with dark
   text, like a menu highlight.  SCROLL is this row's SCROLL_* gutter
   state, rendered in the trailing column. */
static void
emit_flat_row (const sugg_item_t *it, int selected,
	       const flat_layout_t *lo, int unicode, int scroll)
{
  const char *text;
  int icon = it->icon;
  const char *istr;
  char sbuf[SAFE_MAX], name[SAFE_MAX + 2], lbuf[SAFE_MAX], desc[256];
  size_t tl;
  int nw, dw, nb, i, iw, ifield = lo->icon_field;

  text = safe_text (it->text, sbuf, sizeof (sbuf));
  tl = strlen (text);
  if (tl > sizeof (name) - 2)
    tl = sizeof (name) - 2;
  memcpy (name, text, tl);
  if (dirish_icon (icon) && (tl == 0 || name[tl - 1] != '/'))
    name[tl++] = '/';
  name[tl] = '\0';

  nb = bytes_for_cols (name, lo->name_col);
  name[nb] = '\0';
  nw = display_width (name);

  dw = fit_label (safe_text (item_label (it), lbuf, sizeof (lbuf)),
		 lo->desc_col, desc, sizeof (desc));

  if (selected)
    out_str ("\033[48;5;253m\033[38;5;235m");
  else if (flat_name_color[icon])
    {
      char cbuf[32];

      sprintf (cbuf, "\033[48;5;236m\033[38;5;%dm",
	       (int)flat_name_color[icon]);
      out_str (cbuf);
    }
  else
    out_str ("\033[48;5;236m\033[38;5;252m");
  out_str (" ");
  if (ifield > 0)
    {
      /* Only directory-like entries carry an icon; other rows pad the
	 field with spaces so names stay aligned. */
      if (dirish_icon (icon))
	{
	  istr = glyph_for (icon, unicode);
	  iw = unicode ? display_width (istr) : ICON_ASCII_WIDTH;
	  if (iw > ifield)
	    iw = ifield;
	  out_str (istr);
	}
      else
	iw = 0;
      for (i = 0; i < ifield - iw + 1; i++)
	out_str (" ");
    }
  out_str (name);
  if (selected == 0)
    out_str ("\033[38;5;252m");
  /* Pad out the name column, then the fixed gap: the next character
     written is the first column of the description, at the same X on
     every row. */
  for (i = 0; i < lo->name_col - nw + SUGG_NAME_GAP; i++)
    out_str (" ");
  /* Descriptions are secondary text: faint (SGR 2) and italic (SGR 3)
     over a dimmer grey, so the command name stays the thing the eye
     lands on.  Both attributes degrade quietly - a terminal without
     italics simply ignores SGR 3 - and neither affects layout, because
     every width above is measured from the plain text and the escapes
     are emitted separately.  The row ends with a full reset, so nothing
     leaks into what the shell prints next. */
  out_str (selected ? "\033[2;3;38;5;60m" : "\033[2;3;38;5;244m");
  if (dw > 0)
    out_str (desc);
  /* Fill the rest of the description column so the shaded strip is the
     same width on every row. */
  for (i = 0; i < lo->desc_col - dw; i++)
    out_str (" ");

  /* The trailing column: the scrollbar gutter while the list scrolls,
     otherwise the plain pad.  Both are exactly one column wide, so the
     frame keeps its width either way.  The gutter is drawn as a
     coloured space rather than a block glyph because a space is one
     column in every locale - no wcwidth guesswork, and it degrades to
     an unremarkable blank on a terminal without 256 colours, which is
     the same failure mode the rest of the popup already has. */
  if (scroll == SCROLL_NONE)
    out_str (" \033[0m");
  else
    out_str (scroll == SCROLL_THUMB ? "\033[0m\033[48;5;250m \033[0m"
				    : "\033[0m\033[48;5;238m \033[0m");
  /* No erase-to-end-of-line here: the row was cleared before it was
     drawn, and EL issued with the cursor parked on the last column (a
     frame flush with the right edge) erases that column's character. */
}

/* Append one popup content row: "| <icon> <text><pad> |".  Terminals
   disagree on how many columns emoji with variation selectors advance
   (e.g. GNOME Terminal advances U+2699 U+FE0F by one column but
   U+1F558 by two), so each icon's width is measured with the same
   wcwidth-based function used for the text and padded out to a fixed
   ICON_UTF8_WIDTH-column field; the right border then lands in the
   same column on every row.

   SCROLL is this row's SCROLL_* gutter state.  The box theme has no pad
   column to spare, so the thumb is drawn over the right border itself:
   the frame keeps its width and the bar reads as a thickening of the
   edge it already has.  SCROLL_TRACK is the plain border, which is
   exactly the faint groove a track should look like.

   TEXT is clipped to the frame: the inner width is capped at the popup
   and terminal widths, and an unclipped long name pushed the right
   border past the edge, where the terminal wrapped it onto the next
   row. */
static void
emit_row (const char *text, int icon, int selected, int inner, int unicode,
	  int field, int scroll)
{
  const char *istr;
  char sbuf[SAFE_MAX], clip[SAFE_MAX];
  int iw, tw, pad, i, nb;

  text = safe_text (text, sbuf, sizeof (sbuf));
  nb = bytes_for_cols (text, inner - (field > 0 ? field + 1 : 0));
  memcpy (clip, text, nb);
  clip[nb] = '\0';
  text = clip;
  tw = display_width (text);

  out_str (unicode ? "\033[90m\342\224\202\033[0m " : "\033[90m|\033[0m ");
  if (selected)
    out_str ("\033[7m");
  if (field > 0)
    {
      if (dirish_icon (icon))
	{
	  istr = glyph_for (icon, unicode);
	  iw = unicode ? display_width (istr) : ICON_ASCII_WIDTH;
	  if (iw > field)
	    iw = field;
	  out_str (istr);
	}
      else
	iw = 0;
      for (i = 0; i < field - iw + 1; i++)
	out_str (" ");
    }
  out_str (text);
  pad = inner - (field > 0 ? field + 1 : 0) - tw;
  for (i = 0; i < pad; i++)
    out_str (" ");
  if (selected)
    out_str ("\033[0m");
  if (scroll == SCROLL_THUMB)
    out_str (unicode ? " \033[97m\342\226\210\033[0m" : " \033[97m#\033[0m");
  else
    out_str (unicode ? " \033[90m\342\224\202\033[0m" : " \033[90m|\033[0m");
}

/* Append a horizontal border row.  KIND: 0 top, 1 bottom. */
static void
emit_border (int kind, int inner, int unicode)
{
  int i;

  out_str ("\033[90m");
  if (unicode)
    {
      out_str (kind == 0 ? "\342\224\214" : "\342\224\224");
      for (i = 0; i < inner + 2; i++)
	out_str ("\342\224\200");
      out_str (kind == 0 ? "\342\224\220" : "\342\224\230");
    }
  else
    {
      out_str ("+");
      for (i = 0; i < inner + 2; i++)
	out_str ("-");
      out_str ("+");
    }
  out_str ("\033[0m");
}

/* Draw (or redraw) the popup.  See popup.h for the contract.

   The frame is built in one buffer and written with one write(2):

     CUD to the last edit row, IND x rows, CUU back    make room
     DECSC                                              remember the cursor
     CUD to the first popup row, then per row:
       CR, EL(2), CUF start column, the row             draw
     CUD + EL(2) per row of a taller earlier frame      erase leftovers
     DECRC                                              back to the cursor

   IND moves down a row and scrolls the screen when the cursor is on the
   bottom row, carrying the edit area up with it.  Unlike a newline it
   keeps the column, so after climbing back the cursor is exactly where
   readline left it, only perhaps higher on the screen, and that is the
   position DECSC saves.  Nothing after it scrolls, so DECRC returns to
   it exactly. */
int
sugg_popup_draw (sugg_item_t *items, int count, int sel,
		 int anchor_cols, int reset_window)
{
  int trows, tcols, i, w;
  int unicode, flat, iconw, inner, width, visible, nrows;
  int v, botlin, top, avail, start_col, old_bottom;
  flat_layout_t lo = { 0 };	/* only used when FLAT; initialized so the
				   box theme's path cannot read it stale */
  scrollbar_t sb = { 0, 0 };
  char buf[SAFE_MAX];

  if (count <= 0)
    return -1;

  rl_get_screen_size (&trows, &tcols);
  if (trows < 5 || tcols < POPUP_MIN_WIDTH)
    return -1;

  v = _rl_last_v_pos;
  botlin = _rl_vis_botlin;
  if (v < 0 || v > botlin)
    return -1;

  unicode = utf8_locale_p ();
  flat = flat_theme_p (unicode);

  /* The popup is plain text: no folder glyphs, no arrows, no icon
     column at all.  Directory rows are still distinguishable - they
     keep their trailing '/' and their "directory"/"parent directory"
     label - but nothing decorative is drawn and, because the icon
     field is zero, no horizontal space is reserved for one either, so
     every suggestion type starts its name in the same column.  The
     icon tables remain part of the renderer even though this layout
     currently reserves no icon column. */
  iconw = 0;

  /* The frame may scroll the screen to make room, but the edit area has
     to stay on it: rows available are those the edit area leaves. */
  avail = trows - (botlin + 1) - (flat ? 0 : 2);
  visible = (count < SUGG_POPUP_VISIBLE) ? count : SUGG_POPUP_VISIBLE;
  if (visible > avail)
    visible = avail;
  if (visible < 1)
    return -1;
  if (reset_window)
    win_first = 0;
  if (sel < win_first)
    win_first = sel;
  if (sel >= win_first + visible)
    win_first = sel - visible + 1;
  if (win_first + visible > count)
    win_first = count - visible;
  if (win_first < 0)
    win_first = 0;

  /* The scrollbar is derived from the window that was just clamped, so
     it always agrees with what is about to be drawn - including the
     wrap-around from the last item back to the first, where the window
     jumps rather than steps.  Nothing above this point knows about it,
     which is why one implementation covers every popup mode. */
  scrollbar_compute (count, visible, win_first, &sb);

  if (flat)
    {
      /* All measuring happens here, once; the renderer below only
	 consumes the result. */
      if (compute_flat_layout (items, count, tcols, iconw, visible, &lo) != 0)
	return -1;
      width = lo.width;
      inner = 0;
      nrows = lo.visible;
    }
  else
    {
      /* Inner width: (optional icon field + space) + widest text. */
      inner = (iconw > 0 ? iconw + 1 : 0) + 1;
      for (i = 0; i < count; i++)
	{
	  w = (iconw > 0 ? iconw + 1 : 0) +
	      display_width (safe_text (items[i].text, buf, sizeof (buf)));
	  if (w > inner)
	    inner = w;
	}
      if (inner + 4 > POPUP_MAX_WIDTH)
	inner = POPUP_MAX_WIDTH - 4;
      if (inner + 4 > tcols)
	inner = tcols - 4;
      width = inner + 4;	/* border + spaces + inner + space + border */
      nrows = visible + 2;
    }

  start_col = cursor_column () - anchor_cols;
  if (start_col + width > tcols)
    start_col = tcols - width;
  if (start_col < 0)
    start_col = 0;

  top = botlin + 1;
  old_bottom = popup_on_screen ? pop_top + pop_rows : top;

  out_down (botlin - v);
  for (i = 0; i < nrows; i++)
    out_str ("\033D");
  out_up (nrows + botlin - v);
  out_str ("\0337");

  out_down (top - v);
  for (i = 0; i < nrows; i++)
    {
      if (i > 0)
	out_str ("\033[B");
      out_str ("\r\033[2K");
      out_right (start_col);
      if (flat)
	emit_flat_row (&items[win_first + i], (win_first + i) == sel, &lo,
		       unicode, scroll_row_kind (&sb, i));
      else if (i == 0 || i == nrows - 1)
	emit_border (i == 0 ? 0 : 1, inner, unicode);
      else
	emit_row (items[win_first + i - 1].text, items[win_first + i - 1].icon,
		  (win_first + i - 1) == sel, inner, unicode, iconw,
		  scroll_row_kind (&sb, i - 1));
    }

  /* Rows of an earlier, taller frame that this one no longer covers. */
  for (i = top + nrows; i < old_bottom; i++)
    out_str ("\033[B\033[2K");

  out_str ("\0338");
  out_flush ();

  popup_on_screen = 1;
  pop_top = top;
  pop_rows = nrows;
  return 0;
}
