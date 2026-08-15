#!/bin/sh
# run.sh -- build and run the Bash IntelliSense test suite.
#
# Usage: sh tests/intellisense/run.sh [build-dir]
# Run from the top of a configured bash build tree.

set -e
top=${1:-$(pwd)}
here=$(dirname "$0")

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
