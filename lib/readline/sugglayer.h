/* sugglayer.h -- Bash IntelliSense: the data layer brought up as one. */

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

#ifndef _SUGG_SUGGLAYER_H_
#define _SUGG_SUGGLAYER_H_

#include "suggcache.h"

/* How to bring the layer up.  A NULL configuration takes every default
   and leaves the on-disk cache off. */
typedef struct sugg_layer_config
{
  const sugg_cache_config_t *cache;	/* NULL: the cache's defaults */
  int persistent;			/* non-zero: the on-disk cache too */
  const char *pcache_dir;		/* NULL: the default directory,
					   $XDG_CACHE_HOME/bash-intellisense */
}
sugg_layer_config_t;

/* Bring up every module of the data layer, in dependency order: the
   command and option databases, the result cache, the prefix-index
   registry that listens to them, lazy descriptions, the result window,
   the on-disk cache when asked for, and change detection, which drives
   the rest.  Returns 0, or -1 when a module could not start; then every
   module this call started is taken down again, last first, and the
   layer is as it was.  The on-disk cache alone is optional: with no
   usable directory the layer runs without it, which is "not cached".
   Calling it while the layer is up changes nothing and returns 0. */
extern int sugg_layer_init (const sugg_layer_config_t *cfg);

/* Take down every module the layer brought up, in reverse order. */
extern void sugg_layer_shutdown (void);

/* Non-zero while the layer is up; and whether its on-disk cache is. */
extern int sugg_layer_ready (void);
extern int sugg_layer_persistent (void);

#endif /* _SUGG_SUGGLAYER_H_ */
