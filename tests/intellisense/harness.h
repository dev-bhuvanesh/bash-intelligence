/* harness.h -- what every C suite in tests/intellisense shares.

   Each suite includes this once, from its own source file, after the
   system headers.  It defines the tallies and CHECK, which every suite
   reports through, and, unless the suite defines
   HARNESS_OWN_ALLOCATOR first, the allocator the readline modules
   under test link against: xmalloc, xrealloc and xfree, recording each
   block's size so a suite can check that nothing leaked (mem_live
   back at zero).  A suite of shell sources, which allocate through
   sh_xmalloc instead, brings its own.

   The suites used to carry a copy each, and the copies had started to
   differ: some counted calls, some kept a peak, one counted only
   mallocs.  A check written against one suite's accounting meant
   something else in the next. */

#ifndef INTELLISENSE_HARNESS_H
#define INTELLISENSE_HARNESS_H

/* ---------------------------- tallies ----------------------------- */

static int t_pass = 0, t_fail = 0;

#define CHECK(name, cond)						\
  do {									\
    if (cond) { t_pass++; printf ("PASS  %s\n", (name)); }		\
    else      { t_fail++; printf ("FAIL  %s\n", (name)); }		\
  } while (0)

#if !defined (HARNESS_OWN_ALLOCATOR)

/* ---------------- allocation stubs with accounting ---------------- */

/* Bytes allocated and not yet freed, the most ever live at once, and
   how many times xmalloc or xrealloc was called. */
static size_t mem_live = 0, mem_peak = 0;
static unsigned long mem_calls = 0;

/* Each block is prefixed with its size, so xfree and xrealloc can
   account for it. */
void *
xmalloc (size_t n)
{
  size_t *p = malloc (n + sizeof (size_t));

  if (p == 0)
    abort ();
  *p = n;
  mem_live += n;
  mem_calls++;
  if (mem_live > mem_peak)
    mem_peak = mem_live;
  return p + 1;
}

void *
xrealloc (void *old, size_t n)
{
  size_t *p;

  if (old == 0)
    return xmalloc (n);
  p = (size_t *) old - 1;
  mem_live -= *p;
  p = realloc (p, n + sizeof (size_t));
  if (p == 0)
    abort ();
  *p = n;
  mem_live += n;
  mem_calls++;
  if (mem_live > mem_peak)
    mem_peak = mem_live;
  return p + 1;
}

void
xfree (void *old)
{
  size_t *p;

  if (old == 0)
    return;
  p = (size_t *) old - 1;
  mem_live -= *p;
  free (p);
}

#endif /* !HARNESS_OWN_ALLOCATOR */

/* ---------------------------- report ------------------------------ */

/* Print the tally, the line run.sh reads the count from, and return
   the suite's exit status.  With LEAKS_FAIL set, bytes the harness's
   allocator still has live at the end fail the suite too: every suite
   asks for that except unit_bench, whose tables live as long as the
   process. */
static int
harness_report (int leaks_fail)
{
  int status;

  status = t_fail ? 1 : 0;
  printf ("\n%d passed, %d failed\n", t_pass, t_fail);
#if !defined (HARNESS_OWN_ALLOCATOR)
  if (leaks_fail && mem_live != 0)
    {
      printf ("LEAK  %lu bytes still live\n", (unsigned long) mem_live);
      status = 1;
    }
#else
  (void) leaks_fail;
#endif
  return status;
}

#endif /* INTELLISENSE_HARNESS_H */
