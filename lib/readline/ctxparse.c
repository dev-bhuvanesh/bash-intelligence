/* ctxparse.c -- Bash IntelliSense: which command is the cursor in? */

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

/* The engine used to take the first blank-separated word of the whole
   line as "the command".  So "cat notes.txt | grep -" offered cat's
   flags, the words of a quoted commit message were offered git
   subcommands, and "sudo vim no" and "FOO=1 cd " offered nothing.

   This works out, from the text alone, which command word is in force
   at the cursor.  It is pure - no readline state, no shell state, no
   allocation - so it can be tested without a terminal, and it reads
   the text before the cursor at most twice, so it costs nothing a
   keystroke would notice. */

#define READLINE_LIBRARY

#if defined (HAVE_CONFIG_H)
#  include <config.h>
#endif

#include <string.h>

#include "ctxparse.h"

/* Nesting of ( ), $( ) and ` ` that is tracked.  Deeper than this, the
   answer is SUGG_CTX_NONE: nobody types that at a prompt, and guessing
   wrongly about it would be worse than offering nothing. */
#define CTX_MAX_DEPTH	16

/* Words after which the next word is the command that runs.  A word on
   this list is only skipped when the word after it is not an option:
   "sudo -u root vim" is sudo being given options, and what is being
   typed there is sudo's.  The reserved words are the ones after which a
   command list starts. */
static const char *const prefixes[] =
{
  "sudo", "doas", "env", "time", "command", "builtin", "exec", "nohup",
  "nice",
  "!", "{", "if", "then", "else", "elif", "do", "while", "until",
  (const char *) 0
};

static int
blank_p (int c)
{
  return c == ' ' || c == '\t';
}

/* Characters that end a word when unquoted. */
static int
meta_p (int c)
{
  return c == '|' || c == ';' || c == '&' || c == '(' || c == ')' ||
	 c == '<' || c == '>' || c == '\n';
}

static int
name_start_p (int c)
{
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int
name_char_p (int c)
{
  return name_start_p (c) || (c >= '0' && c <= '9');
}

/* Skip from P, just inside DEPTH opening parens, to just past the
   paren that closes them, counting nested ones.  Returns the position
   after the close, or -1 if it does not close before LIMIT. */
static int
skip_parens (const char *line, int p, int limit, int depth)
{
  while (p < limit && depth > 0)
    {
      if (line[p] == '(')
	depth++;
      else if (line[p] == ')')
	depth--;
      p++;
    }
  return depth > 0 ? -1 : p;
}

static int
only_blanks (const char *line, int from, int to)
{
  for (; from < to; from++)
    if (blank_p (line[from]) == 0)
      return 0;
  return 1;
}

/* The end of the shell word that starts at P: the first unquoted blank
   or metacharacter, or END.  Quotes, backslashes and the expansions
   $( ), ${ } and ` ` are part of the word, so "FOO=$(date +%s) make"
   is two words; a construct left open runs to END. */
static int
word_end (const char *line, int end, int p)
{
  int c, q;

  while (p < end)
    {
      c = (unsigned char) line[p];
      if (c == '\\')
	{
	  p += (p + 1 < end) ? 2 : 1;
	  continue;
	}
      if (c == '\'' || c == '"' || c == '`')
	{
	  q = c;
	  for (p++; p < end && (unsigned char) line[p] != q; p++)
	    if (q != '\'' && line[p] == '\\' && p + 1 < end)
	      p++;
	  if (p < end)
	    p++;
	  continue;
	}
      if (c == '$' && p + 1 < end && line[p + 1] == '(')
	{
	  p = skip_parens (line, p + 2, end, 1);
	  if (p < 0)
	    p = end;
	  continue;
	}
      if (c == '$' && p + 1 < end && line[p + 1] == '{')
	{
	  for (p += 2; p < end && line[p] != '}'; p++)
	    ;
	  if (p < end)
	    p++;
	  continue;
	}
      if (blank_p (c) || meta_p (c))
	break;
      p++;
    }
  return p;
}

/* NAME=value, NAME+=value or NAME[sub]=value. */
static int
assignment_p (const char *s, int n)
{
  int i;

  if (n < 2 || name_start_p ((unsigned char) s[0]) == 0)
    return 0;
  for (i = 1; i < n && name_char_p ((unsigned char) s[i]); i++)
    ;
  if (i < n && s[i] == '[')
    {
      for (i++; i < n && s[i] != ']'; i++)
	;
      if (i >= n)
	return 0;
      i++;
    }
  if (i < n && s[i] == '+')
    i++;
  return i < n && s[i] == '=';
}

static int
prefix_p (const char *s, int n)
{
  int i;

  for (i = 0; prefixes[i]; i++)
    if ((int) strlen (prefixes[i]) == n && strncmp (prefixes[i], s, n) == 0)
      return 1;
  return 0;
}

int
sugg_parse_context (const char *line, int end, int point, int *ws, int *we)
{
  int stack[CTX_MAX_DEPTH];
  char kind[CTX_MAX_DEPTH];
  int depth, start, i, p, e, n, c, q;

  if (line == 0 || ws == 0 || we == 0 || point < 0 || point > end)
    return SUGG_CTX_NONE;

  /* Pass 1: where does the simple command holding the cursor start?
     Only the text before the cursor decides that. */
  depth = start = 0;
  for (i = 0; i < point; )
    {
      c = (unsigned char) line[i];

      /* Nothing inside quotes starts a command, and a cursor still
	 inside them has nothing to be offered. */
      if (c == '\'' || c == '"')
	{
	  q = c;
	  for (i++; i < point && (unsigned char) line[i] != q; i++)
	    if (q == '"' && line[i] == '\\' && i + 1 < point)
	      i++;
	  if (i >= point)
	    return SUGG_CTX_NONE;
	  i++;
	  continue;
	}
      if (c == '\\')
	{
	  if (i + 1 >= point)
	    return SUGG_CTX_NONE;	/* the next character is quoted */
	  i += 2;
	  continue;
	}

      /* A comment runs to the end of its line. */
      if (c == '#' && (i == 0 || blank_p (line[i - 1]) || meta_p (line[i - 1])))
	{
	  while (i < point && line[i] != '\n')
	    i++;
	  if (i >= point)
	    return SUGG_CTX_NONE;
	  continue;		/* the newline ends the command, below */
	}

      /* Arithmetic, as $(( )) or as (( )) where a command would start,
	 and parameter expansions hold no command. */
      if ((c == '$' && i + 2 < end && line[i + 1] == '(' && line[i + 2] == '(')
	  || (c == '(' && i + 1 < end && line[i + 1] == '('
	      && only_blanks (line, start, i)))
	{
	  i = skip_parens (line, i + (c == '$' ? 3 : 2), point, 2);
	  if (i < 0)
	    return SUGG_CTX_NONE;
	  continue;
	}
      if (c == '$' && i + 1 < point && line[i + 1] == '{')
	{
	  for (i += 2; i < point && line[i] != '}'; i++)
	    ;
	  if (i >= point)
	    return SUGG_CTX_NONE;
	  i++;
	  continue;
	}

      /* Command substitutions and subshells hold commands of their own:
	 a new one starts inside, and the outer one resumes after. */
      if ((c == '$' && i + 1 < point && line[i + 1] == '(') || c == '('
	  || (c == '`' && (depth == 0 || kind[depth - 1] != '`')))
	{
	  if (depth >= CTX_MAX_DEPTH)
	    return SUGG_CTX_NONE;
	  stack[depth] = start;
	  kind[depth++] = (c == '`') ? '`' : '(';
	  i += (c == '$') ? 2 : 1;
	  start = i;
	  continue;
	}
      if ((c == ')' && depth > 0 && kind[depth - 1] == '(')
	  || (c == '`' && depth > 0 && kind[depth - 1] == '`'))
	{
	  start = stack[--depth];
	  i++;
	  continue;
	}

      /* Separators: | ; & newline, and an unmatched ) which ends a case
	 pattern.  The | of ">|" and the & of ">&", "<&" and "&>" are
	 parts of redirections, not separators. */
      if (c == '|' || c == ';' || c == '\n' || c == ')')
	{
	  if (c != '|' || i == 0 || line[i - 1] != '>')
	    start = i + 1;
	  i++;
	  continue;
	}
      if (c == '&')
	{
	  if ((i == 0 || (line[i - 1] != '>' && line[i - 1] != '<'))
	      && (i + 1 >= end || line[i + 1] != '>'))
	    start = i + 1;
	  i++;
	  continue;
	}
      i++;
    }

  /* Pass 2: walk that command's words to its command word, past
     assignments and the words that run the one after them. */
  p = start;
  for (;;)
    {
      while (p < point && blank_p (line[p]))
	p++;
      if (p >= point)
	{
	  *ws = *we = point;	/* no command word typed yet */
	  return SUGG_CTX_CMD;
	}
      e = word_end (line, end, p);
      if (e == p)
	{
	  p++;			/* a redirection operator on its own */
	  continue;
	}

      /* The cursor is in this word. */
      if (e >= point)
	{
	  if (assignment_p (line + p, e - p))
	    return SUGG_CTX_NONE;	/* a value is being typed */
	  *ws = p;
	  *we = e;
	  return SUGG_CTX_CMD;
	}

      if (assignment_p (line + p, e - p))
	{
	  p = e;
	  continue;
	}
      if (prefix_p (line + p, e - p))
	{
	  /* With an option after it, or nothing typed after it yet, this
	     word is the command: its own options are what is wanted.
	     Typing the next word moves on to that. */
	  for (n = e; n < point && blank_p (line[n]); n++)
	    ;
	  if (n < point && line[n] != '-')
	    {
	      p = e;
	      continue;
	    }
	}
      *ws = p;
      *we = e;
      return SUGG_CTX_CMD;
    }
}
