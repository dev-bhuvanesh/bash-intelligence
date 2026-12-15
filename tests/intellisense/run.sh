#!/bin/sh
# run.sh -- build and run the Bash IntelliSense test suite.
#
# Usage: sh tests/intellisense/run.sh [build-dir]
# Run from the top of a configured bash build tree.
#
# Every suite runs even when an earlier one fails; the summary at the end
# names each failure and the exit status is non-zero if there was one.
# (This script used to run under set -e, so the first failing suite
# stopped the run and hid the state of every suite after it.)

top=$(cd "${1:-.}" && pwd) || exit 2
here=$(cd "$(dirname "$0")" && pwd) || exit 2

# The source lists below are expanded unquoted so that they split into
# separate files, which also splits an absolute path containing a space
# ("bash-5.3 v2/...") into nonexistent files.  Working from the top of
# the tree keeps those lists relative and therefore free of spaces; every
# remaining absolute path is quoted.
cd "$top" || exit 2

# Test binaries and fixtures live in one private directory, removed on
# exit.  The suites used fixed names under /tmp, which let two runs
# trample each other and let another user plant a symlink where a suite
# later ran rm -rf.  The suites read the location from the environment.
tmp=$(mktemp -d "${TMPDIR:-/tmp}/intellisense.XXXXXX") || exit 2
trap 'chmod -R u+rwx "$tmp" 2>/dev/null; rm -rf "$tmp"' 0
trap 'exit 130' 1 2 15
INTELLISENSE_TEST_TMP=$tmp
export INTELLISENSE_TEST_TMP
PYTHONDONTWRITEBYTECODE=1	# no __pycache__ in the source tree
export PYTHONDONTWRITEBYTECODE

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
lib/readline/sugghash.c \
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
# The whole layer, brought up as one by sugglayer.c.
LAYER_SRC="lib/readline/sugglayer.c $INCR_SRC $PCACHE_SRC $EFFIC_SRC"

# The modules on the keystroke path that build without readline.
UNIT_SRC="\
lib/readline/matcher.c \
lib/readline/cache.c \
lib/readline/ranking.c \
lib/readline/fileicons.c \
lib/readline/descriptions.c \
lib/readline/fuzzy.c \
lib/readline/dirstamp.c \
lib/readline/ctxparse.c \
lib/readline/histmatch.c \
lib/readline/suggprov.c \
lib/readline/sugghash.c"

CC=${CC:-cc}
CC_TEST="$CC -O2 -DHAVE_CONFIG_H -I. -Ilib/readline"
CC_ASAN="$CC -O1 -g -fsanitize=address,undefined -DHAVE_CONFIG_H -I. -Ilib/readline"
# pkgmgr.c is a shell source file: it needs the shell's include paths.
CC_PKG="$CC -O2 -DHAVE_CONFIG_H -DSHELL -I. -Iinclude -Ilib"

passed=0
failed=0
failures=
asserts=0

# step NAME COMMAND...: run one suite, show its output and record the
# outcome.  The exit status travels through a file because a pipeline's
# status is its last command's, here tee's.
step ()
{
  name=$1
  shift
  echo
  echo "== $name =="
  { "$@"; echo $? > "$tmp/$name.rc"; } 2>&1 | tee "$tmp/$name.log"
  rc=$(cat "$tmp/$name.rc" 2>/dev/null)
  n=$(sed -n 's/^\([0-9][0-9]*\) passed, [0-9][0-9]* failed.*/\1/p' \
	"$tmp/$name.log" | tail -n 1)
  asserts=$((asserts + ${n:-0}))
  if [ "${rc:-1}" -eq 0 ]; then
    passed=$((passed + 1))
  else
    failed=$((failed + 1))
    failures="$failures $name"
  fi
}

# suite NAME COMPILER SOURCE...: compile a C suite, then run it.
suite ()
{
  name=$1
  cc_line=$2
  shift 2
  step "$name" build_and_run "$name" "$cc_line" "$@"
}

build_and_run ()
{
  name=$1
  cc_line=$2
  shift 2
  $cc_line -o "$tmp/$name" "$@" || { echo "build failed"; return 1; }
  "$tmp/$name"
}

suite datalayer  "$CC_TEST" "$here/datalayer_test.c" $DATA_SRC
suite efficiency "$CC_TEST" "$here/efficiency_test.c" \
	$EFFIC_SRC $INDEX_SRC $DATA_SRC
suite incremental "$CC_TEST" "$here/incremental_test.c" \
	$LAYER_SRC $INDEX_SRC $DATA_SRC
suite lifetime   "$CC_TEST" "$here/lifetime_test.c" $INDEX_SRC $DATA_SRC

# The lifetime suite exists to catch use-after-free, so it also runs
# under AddressSanitizer where that is available: without it, reading a
# freed entry usually still returns plausible bytes and the suite passes
# while the defect is present.  The efficiency suite owns the shared
# string pool, so it gets the same treatment.
if echo 'int main(void){return 0;}' \
     | $CC -fsanitize=address,undefined -x c - -o "$tmp/asan_probe" \
       2>/dev/null; then
  suite lifetime-asan   "$CC_ASAN" "$here/lifetime_test.c" \
	$INDEX_SRC $DATA_SRC
  suite efficiency-asan "$CC_ASAN" "$here/efficiency_test.c" \
	$EFFIC_SRC $INDEX_SRC $DATA_SRC
else
  echo
  echo "-- sanitizers unavailable; skipped the instrumented runs --"
fi

suite prefixidx  "$CC_TEST" "$here/prefixidx_test.c" $INDEX_SRC $DATA_SRC
suite pcache     "$CC_TEST" "$here/pcache_test.c" $PCACHE_SRC $DATA_SRC
suite suggcache  "$CC_TEST" "$here/suggcache_test.c" $CACHE_SRC $DATA_SRC
suite unit_bench "$CC_TEST" "$here/unit_bench.c" $UNIT_SRC
suite pkgmgr     "$CC_PKG" "$here/pkgmgr_test.c" pkgmgr.c

if command -v python3 >/dev/null 2>&1; then
  step tables_lint python3 "$here/tables_lint.py" lib/readline/descriptions.c
  step upstream_diff python3 "$here/upstream_diff.py" "$top"
  if [ -x "$top/bash" ]; then
    step integration_pty python3 "$here/integration_pty.py" "$top/bash"
    step pkg_builtin python3 "$here/pkg_builtin_test.py" "$top/bash"
  else
    echo
    echo "== integration_pty, pkg_builtin =="
    echo "no ./bash: build the shell first"
    failed=$((failed + 2))
    failures="$failures integration_pty pkg_builtin"
  fi
else
  echo
  echo "python3 not found: tables_lint, upstream_diff, integration_pty" \
       "and pkg_builtin did not run"
  failed=$((failed + 4))
  failures="$failures tables_lint upstream_diff integration_pty pkg_builtin"
fi

echo
echo "== summary =="
echo "$passed suites passed, $failed failed; $asserts assertions passed"
if [ "$failed" -ne 0 ]; then
  echo "failed:$failures"
  exit 1
fi
exit 0
