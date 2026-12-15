#!/usr/bin/env python3
"""Data checks for the curated tables in lib/readline/descriptions.c.

The tables hold well over two thousand user-facing strings, edited by
hand.  The C code cannot see most of what goes wrong in them - a name
listed twice, a family prefix that can never match because an earlier
one already claims everything it would, a description pasted in with
whatis(1)'s leading "- " - so this script reads the source and checks
the data itself.

Usage:  python3 tables_lint.py [path/to/descriptions.c]
"""

import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = sys.argv[1] if len(sys.argv) > 1 else \
    os.path.join(HERE, "..", "..", "lib", "readline", "descriptions.c")

PASS = 0
FAIL = 0


def check(name, problems):
    global PASS, FAIL
    if not problems:
        PASS += 1
        print("PASS  %s" % name)
    else:
        FAIL += 1
        print("FAIL  %s" % name)
        for p in problems[:10]:
            print("      %s" % (p,))
        if len(problems) > 10:
            print("      ... and %d more" % (len(problems) - 10))


def table(src, name):
    m = re.search(r"static const \w+ %s\[\] =\s*\{(.*?)\n\};" % re.escape(name),
                  src, re.S)
    if not m:
        raise SystemExit("table %s not found in %s" % (name, SRC))
    return m.group(1)


STR = r'"((?:[^"\\]|\\.)*)"'


def dups(names):
    seen, out = set(), []
    for n in names:
        if n in seen and n not in out:
            out.append(n)
        seen.add(n)
    return out


def style(desc):
    """Problems with one description's wording, or None."""
    if not desc.strip():
        return "empty"
    if desc != desc.strip():
        return "leading or trailing space"
    if desc.startswith("- ") or desc.startswith("-- "):
        return "whatis(1) separator left in"
    if desc.endswith("."):
        return "trailing period"
    return None


def main():
    src = open(SRC).read()

    rows = re.findall(r"\{\s*%s,\s*%s\s*\}" % (STR, STR), table(src, "cmd_descs"))
    check("cmd_descs: table parsed (%d rows)" % len(rows),
          [] if len(rows) > 2000 else ["only %d rows parsed" % len(rows)])
    check("cmd_descs: no name listed twice",
          dups([r[0] for r in rows]))
    check("cmd_descs: descriptions are clean phrases",
          ["%s: %s (%r)" % (n, style(d), d) for n, d in rows if style(d)])
    check("cmd_descs: descriptions start with a capital or a digit",
          ["%s: %r" % (n, d) for n, d in rows
           if d and not (d[0].isupper() or d[0].isdigit())])

    fam = re.findall(r'\{\s*(0|%s),\s*(0|%s),\s*%s\s*\}' % (STR, STR, STR),
                     table(src, "families"))
    # findall with nested groups: (prefix-or-0, prefix, suffix-or-0, suffix, desc)
    fam = [(p if p0 != "0" else None, s if s0 != "0" else None, d)
           for p0, p, s0, s, d in fam]
    check("families: table parsed (%d rows)" % len(fam),
          [] if len(fam) > 20 else ["only %d rows parsed" % len(fam)])
    check("families: no row listed twice",
          dups([(p, s) for p, s, d in fam]))
    # The first matching row wins, so a row whose prefix starts with an
    # earlier row's prefix can never be reached.
    shadowed = []
    for i, (p, s, d) in enumerate(fam):
        for p2, s2, d2 in fam[:i]:
            if p and p2 and p.startswith(p2):
                shadowed.append("%r is unreachable behind %r" % (p, p2))
            if s and s2 and s.endswith(s2):
                shadowed.append("suffix %r is unreachable behind %r" % (s, s2))
    check("families: every row is reachable", shadowed)
    check("families: descriptions are clean phrases",
          ["%s: %s" % (p or s, style(d)) for p, s, d in fam if style(d)])
    # One- and two-letter prefixes claim far too many real commands to
    # mean anything; "pv" used to label the pipe viewer an LVM tool.
    check("families: no prefix shorter than three characters",
          ["%r" % p for p, s, d in fam if p and len(p) < 3 and p not in ("e2", "e4")])

    pop = re.findall(r"\{\s*%s,\s*(\d+)\s*\}" % STR, table(src, "popularity"))
    check("popularity: no name listed twice", dups([p[0] for p in pop]))

    # File-scope tables only: the universal option table is local to
    # sugg_universal_flag_description and is reached from no command.
    flag_tables = re.findall(
        r"^static const flag_desc_ent_t (\w+)\[\] =\s*\{(.*?)\n\};",
        src, re.S | re.M)
    check("flag tables: found (%d)" % len(flag_tables),
          [] if len(flag_tables) > 10 else ["only %d parsed" % len(flag_tables)])
    probs = []
    for name, body in flag_tables:
        fl = re.findall(r"\{\s*%s,\s*%s\s*\}" % (STR, STR), body)
        for f in dups([x[0] for x in fl]):
            probs.append("%s: %s listed twice" % (name, f))
        for f, d in fl:
            if style(d):
                probs.append("%s %s: %s" % (name, f, style(d)))
    check("flag tables: no flag listed twice, every description clean", probs)
    listed = set(re.findall(r'\{\s*"[^"]*",\s*(flags_\w+)\s*\}',
                            table(src, "cmd_flags")))
    check("flag tables: every table is reachable from cmd_flags",
          sorted(set(n for n, b in flag_tables) - listed))
    check("source: no C99 variadic macros",
          ["__VA_ARGS__ used"] if "__VA_ARGS__" in src else [])

    print("\n%d passed, %d failed" % (PASS, FAIL))
    sys.exit(1 if FAIL else 0)


if __name__ == "__main__":
    main()
