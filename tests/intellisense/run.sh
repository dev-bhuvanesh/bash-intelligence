#!/bin/sh
# run.sh -- build and run the Bash IntelliSense test suite.
#
# Usage: sh tests/intellisense/run.sh [build-dir]
# Run from the top of a configured bash build tree.

set -e
top=$(cd "${1:-.}" && pwd)
here=$(cd "$(dirname "$0")" && pwd)

# The source lists below are expanded unquoted so that they split into
# separate files, which also splits an absolute path containing a space
# ("bash-5.3 v2/...") into nonexistent files.  Working from the top of
# the tree keeps those lists relative and therefore free of spaces; every
# remaining absolute path is quoted.
cd "$top"

# One definition of the data layer, used by every suite below.
#
# These were separate per-suite lists.  That is how a suite ends up
# quietly compiling a different set of modules from its neighbours -
# which happened twice while this layer was being built, once as a
# duplicated file and once as a missing one, and in both cases the
# symptom was a link error in an unrelated suite rather than anything
# pointing at the list.  A single definition removes the class of
# mistake: a module added here reaches every suite at once.
DATA_SRC="\
lib/readline/strpool.c \
lib/readline/suggmodel.c \
lib/readline/dbversion.c \
lib/readline/datastore.c \
lib/readline/suggdb.c"

# Layers built on the data layer.  Kept separate so a suite states what
# it exercises, rather than every suite linking everything.
CACHE_SRC="lib/readline/suggcache.c"
INDEX_SRC="lib/readline/prefixidx.c $CACHE_SRC"
PCACHE_SRC="lib/readline/pcache.c"
EFFIC_SRC="lib/readline/lazydesc.c lib/readline/resultwin.c"
INCR_SRC="lib/readline/incremental.c lib/readline/dirstamp.c"

CC_TEST="cc -O2 -DHAVE_CONFIG_H -I. -Ilib/readline"

echo "== data layer tests (model/store/databases/versioning) =="
$CC_TEST -o /tmp/is_datalayer "$here/datalayer_test.c" $DATA_SRC
/tmp/is_datalayer

echo
echo "== efficiency tests + benchmarks (dedup/lazy/bounded) =="
$CC_TEST -o /tmp/is_efficiency "$here/efficiency_test.c" \
	 $EFFIC_SRC $INDEX_SRC $DATA_SRC
/tmp/is_efficiency

echo
echo "== incremental update tests (detection/targeting/consistency) =="
$CC_TEST -o /tmp/is_incremental "$here/incremental_test.c" \
	 $INCR_SRC $PCACHE_SRC $INDEX_SRC $DATA_SRC
/tmp/is_incremental

echo
echo "== lifetime and ownership tests =="
$CC_TEST -o /tmp/is_lifetime "$here/lifetime_test.c" $INDEX_SRC $DATA_SRC
/tmp/is_lifetime

# These tests exist to catch use-after-free, so they are also run under
# AddressSanitizer where it is available: without it, reading a freed
# entry usually still returns plausible bytes and the suite passes while
# the defect is present.
if echo 'int main(void){return 0;}' \
     | cc -fsanitize=address,undefined -x c - -o /tmp/is_asan_probe \
       2>/dev/null; then
  rm -f /tmp/is_asan_probe
  echo "-- rerunning under AddressSanitizer + UndefinedBehaviorSanitizer --"
  cc -O1 -g -fsanitize=address,undefined -DHAVE_CONFIG_H \
     -I"$top" -I"$top/lib/readline" \
     -o /tmp/is_lifetime_asan "$here/lifetime_test.c" $INDEX_SRC $DATA_SRC
  /tmp/is_lifetime_asan
  echo "-- and the efficiency suite, which owns the shared string pool --"
  cc -O1 -g -fsanitize=address,undefined -DHAVE_CONFIG_H \
     -I"$top" -I"$top/lib/readline" \
     -o /tmp/is_efficiency_asan "$here/efficiency_test.c" \
     $EFFIC_SRC $INDEX_SRC $DATA_SRC
  /tmp/is_efficiency_asan
else
  echo "-- sanitizers unavailable; skipped the instrumented run --"
fi

echo
echo "== prefix index tests + benchmarks (command/option/directory) =="
$CC_TEST -o /tmp/is_prefixidx "$here/prefixidx_test.c" $INDEX_SRC $DATA_SRC
/tmp/is_prefixidx

echo
echo "== persistent cache tests (storage/validation/lazy load/atomicity) =="
$CC_TEST -o /tmp/is_pcache "$here/pcache_test.c" $PCACHE_SRC $DATA_SRC
/tmp/is_pcache

echo
echo "== in-memory cache tests (lookup/metadata/size/eviction) =="
$CC_TEST -o /tmp/is_cache "$here/cache_test.c" $CACHE_SRC $DATA_SRC
/tmp/is_cache

echo
echo "== unit tests + benchmarks (matcher/cache/ranking) =="
cc -O2 -DHAVE_CONFIG_H -I"$top" -I"$top/lib/readline" \
   -o /tmp/is_unit_bench \
   "$here/unit_bench.c" \
   "$top/lib/readline/matcher.c" \
   "$top/lib/readline/cache.c" \
   "$top/lib/readline/ranking.c" \
   "$top/lib/readline/fileicons.c" \
   "$top/lib/readline/descriptions.c" \
   "$top/lib/readline/fuzzy.c" \
   "$top/lib/readline/dirstamp.c"
/tmp/is_unit_bench

echo
echo "== interactive integration tests (pty) =="
python3 "$here/integration_pty.py" "$top/bash"
