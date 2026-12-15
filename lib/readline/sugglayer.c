/* sugglayer.c -- Bash IntelliSense: the data layer brought up as one. */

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

   Each module of the data layer is a singleton with its own init and
   shutdown, and nothing said which of them a caller needs, in what
   order, or how to back out when one fails half way: every test suite
   spelt out its own sequence, and the integration would have had to
   invent another.  This file is the one place that knows.  It is part
   of the layer that is built and tested but not yet wired to the
   popup, and the integration's single entry point into it. */

#if defined (HAVE_CONFIG_H)
#  include <config.h>
#endif

#include "sugglayer.h"
#include "suggdb.h"
#include "suggcache.h"
#include "prefixidx.h"
#include "lazydesc.h"
#include "resultwin.h"
#include "pcache.h"
#include "incremental.h"

static int
up_cmddb (const sugg_layer_config_t *cfg)
{
  (void) cfg;
  return sugg_cmddb_init ();
}

static int
up_optdb (const sugg_layer_config_t *cfg)
{
  (void) cfg;
  return sugg_optdb_init ();
}

static int
up_cache (const sugg_layer_config_t *cfg)
{
  return sugg_cache_init (cfg ? cfg->cache : (const sugg_cache_config_t *) 0);
}

static int
up_index (const sugg_layer_config_t *cfg)
{
  (void) cfg;
  return sugg_index_registry_init ();
}

static int
up_lazy (const sugg_layer_config_t *cfg)
{
  (void) cfg;
  return sugg_lazy_init ();
}

static int
up_window (const sugg_layer_config_t *cfg)
{
  (void) cfg;
  return sugg_window_init ();
}

static int
up_pcache (const sugg_layer_config_t *cfg)
{
  return sugg_pcache_init (cfg ? cfg->pcache_dir : (const char *) 0);
}

static int
up_incr (const sugg_layer_config_t *cfg)
{
  (void) cfg;
  return sugg_incr_init ();
}

/* The modules in the order they come up; they go down in reverse.  The
   databases own the lifetime announcements everything else listens to,
   so they come first; the index registry listens to the databases and
   the result cache, so it follows both; change detection updates all of
   them, the on-disk cache included, so it comes last. */
#define STEP_OPTIONAL	1	/* the layer works without it */
#define STEP_PERSISTENT	2	/* only when the configuration asks */

typedef struct layer_step
{
  int (*up) (const sugg_layer_config_t *);
  void (*down) (void);
  int flags;
}
layer_step_t;

static const layer_step_t steps[] =
{
  { up_cmddb,	sugg_cmddb_shutdown,	0 },
  { up_optdb,	sugg_optdb_shutdown,	0 },
  { up_cache,	sugg_cache_shutdown,	0 },
  { up_index,	sugg_index_registry_shutdown, 0 },
  { up_lazy,	sugg_lazy_shutdown,	0 },
  { up_window,	sugg_window_shutdown,	0 },
  { up_pcache,	sugg_pcache_shutdown,	STEP_OPTIONAL | STEP_PERSISTENT },
  { up_incr,	sugg_incr_shutdown,	0 }
};

#define NSTEPS	((int) (sizeof (steps) / sizeof (steps[0])))

static char step_up[NSTEPS];	/* which modules this layer brought up */
static int layer_up = 0;

/* Take down what this layer brought up, from step LAST back to the
   first. */
static void
take_down (int last)
{
  int i;

  for (i = last; i >= 0; i--)
    if (step_up[i])
      {
	(*steps[i].down) ();
	step_up[i] = 0;
      }
}

int
sugg_layer_init (const sugg_layer_config_t *cfg)
{
  int i;

  if (layer_up)
    return 0;
  for (i = 0; i < NSTEPS; i++)
    {
      if ((steps[i].flags & STEP_PERSISTENT) &&
	  (cfg == 0 || cfg->persistent == 0))
	continue;
      if ((*steps[i].up) (cfg) == 0)
	step_up[i] = 1;
      else if ((steps[i].flags & STEP_OPTIONAL) == 0)
	{
	  take_down (i - 1);
	  return -1;
	}
    }
  layer_up = 1;
  return 0;
}

void
sugg_layer_shutdown (void)
{
  take_down (NSTEPS - 1);
  layer_up = 0;
}

int
sugg_layer_ready (void)
{
  return layer_up;
}

int
sugg_layer_persistent (void)
{
  int i;

  for (i = 0; i < NSTEPS; i++)
    if (steps[i].flags & STEP_PERSISTENT)
      return layer_up && step_up[i];
  return 0;
}
