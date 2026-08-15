#!/bin/sh
# run.sh -- build and run the Bash IntelliSense test suite.
#
# Usage: sh tests/intellisense/run.sh [build-dir]
# Run from the top of a configured bash build tree.

set -e
top=${1:-$(pwd)}
here=$(dirname "$0")

echo "== data layer tests (model/store/databases/versioning) =="
cc -O2 -DHAVE_CONFIG_H -I"$top" -I"$top/lib/readline" \
   -o /tmp/is_datalayer \
   "$here/datalayer_test.c" \
   "$top/lib/readline/suggmodel.c" \
   "$top/lib/readline/dbversion.c" \
   "$top/lib/readline/datastore.c" \
   "$top/lib/readline/suggdb.c"
/tmp/is_datalayer

echo
echo "== incremental update tests (detection/targeting/consistency) =="
cc -O2 -DHAVE_CONFIG_H -I"$top" -I"$top/lib/readline" \
   -o /tmp/is_incremental \
   "$here/incremental_test.c" \
   "$top/lib/readline/incremental.c" \
   "$top/lib/readline/pcache.c" \
   "$top/lib/readline/prefixidx.c" \
   "$top/lib/readline/suggcache.c" \
   "$top/lib/readline/suggmodel.c" \
   "$top/lib/readline/dbversion.c" \
   "$top/lib/readline/datastore.c" \
   "$top/lib/readline/suggdb.c"
/tmp/is_incremental

echo
echo "== lifetime and ownership tests =="
DATA_SRC="$top/lib/readline/prefixidx.c $top/lib/readline/suggcache.c \
          $top/lib/readline/suggmodel.c $top/lib/readline/dbversion.c \
          $top/lib/readline/datastore.c $top/lib/readline/suggdb.c"
cc -O2 -DHAVE_CONFIG_H -I"$top" -I"$top/lib/readline" \
   -o /tmp/is_lifetime "$here/lifetime_test.c" $DATA_SRC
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
     -o /tmp/is_lifetime_asan "$here/lifetime_test.c" $DATA_SRC
  /tmp/is_lifetime_asan
else
  echo "-- sanitizers unavailable; skipped the instrumented run --"
fi

echo
echo "== prefix index tests + benchmarks (command/option/directory) =="
cc -O2 -DHAVE_CONFIG_H -I"$top" -I"$top/lib/readline" \
   -o /tmp/is_prefixidx \
   "$here/prefixidx_test.c" \
   "$top/lib/readline/prefixidx.c" \
   "$top/lib/readline/suggcache.c" \
   "$top/lib/readline/suggmodel.c" \
   "$top/lib/readline/dbversion.c" \
   "$top/lib/readline/datastore.c" \
   "$top/lib/readline/suggdb.c"
/tmp/is_prefixidx

echo
echo "== persistent cache tests (storage/validation/lazy load/atomicity) =="
cc -O2 -DHAVE_CONFIG_H -I"$top" -I"$top/lib/readline" \
   -o /tmp/is_pcache \
   "$here/pcache_test.c" \
   "$top/lib/readline/pcache.c" \
   "$top/lib/readline/suggmodel.c" \
   "$top/lib/readline/dbversion.c" \
   "$top/lib/readline/datastore.c" \
   "$top/lib/readline/suggdb.c"
/tmp/is_pcache

echo
echo "== in-memory cache tests (lookup/metadata/size/eviction) =="
cc -O2 -DHAVE_CONFIG_H -I"$top" -I"$top/lib/readline" \
   -o /tmp/is_cache \
   "$here/cache_test.c" \
   "$top/lib/readline/suggcache.c" \
   "$top/lib/readline/suggmodel.c"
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
   "$top/lib/readline/fuzzy.c"
/tmp/is_unit_bench

echo
echo "== interactive integration tests (pty) =="
python3 "$here/integration_pty.py" "$top/bash"
