#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io Layout Paint.
#
# Ghoti.io Layout Paint is free software: you can redistribute it and/or modify it
# under the terms of the GNU Lesser General Public License version 3 as
# published by the Free Software Foundation.
#
# Ghoti.io Layout Paint is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
# or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
# License for more details.
#
# You should have received a copy of the GNU Lesser General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
"""Fail if an edit of the plant list does not apply exactly once to the source it names.

    tools/check-plant-anchors.py [--controls]

A planted defect is a text that must occur exactly once in one source file and what replaces it. A plant whose text matches
nothing (a later commit moved the code) edits nothing, so the gate that is meant to fail on it passes: it is a gate that
cannot fail. A text that matches twice is edited in the wrong place. The runner (tools/check-plants.sh) refuses both when it
runs, but it builds and renders; this reads the list and the sources and nothing else, so `make test` finds a stale anchor on
the commit that moves the code. It also requires every plant to name a case of the pixel corpus and a source file that exists.

The list is tools/plants/PLANTS, tab separated: name, case (tools/pixels/cases/<case>.html, the one the plant must make
fail; or `page-check`, the whole-stack page checks), source file (relative to the library), the text to replace, its replacement. In the two texts `\n`, `\t` and `\\` are
a newline, a tab and a backslash.

--controls makes each mistake in memory (an anchor that matches nothing, one that matches twice, an edit that changes nothing,
a case that does not exist, a source that does not exist, a repeated name, a row with the wrong number of columns) and
requires the check to report it.
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LIST = os.path.join(HERE, "plants", "PLANTS")
CASES = os.path.join(ROOT, "tools", "pixels", "cases")


def unescape(text):
    out, i = [], 0
    while i < len(text):
        if text[i] == "\\" and i + 1 < len(text):
            out.append({"n": "\n", "t": "\t", "\\": "\\"}.get(text[i + 1], "\\" + text[i + 1]))
            i += 2
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


def read_list(lines):
    """[(line number, name, case, source, old, new)]; a row that is not five columns is a problem."""
    rows, problems = [], []
    for number, line in enumerate(lines, 1):
        if not line.strip() or line.startswith("#"):
            continue
        cols = line.rstrip("\n").split("\t")
        if len(cols) != 5 or not all(cols):
            problems.append("PLANTS:%d: a row is name, case, source, old, new (five tab separated columns, none empty)" % number)
            continue
        rows.append((number, cols[0], cols[1], cols[2], unescape(cols[3]), unescape(cols[4])))
    return rows, problems


def check(rows, read_source, case_exists):
    problems = []
    names = set()
    for number, name, case, source, old, new in rows:
        where = "PLANTS:%d (%s)" % (number, name)
        if name in names:
            problems.append("%s: the name is used twice" % where)
        names.add(name)
        if not case_exists(case.removeprefix("golden:")):
            problems.append("%s: %s is not a case of the pixel corpus" % (where, case))
        text = read_source(source)
        if text is None:
            problems.append("%s: %s does not exist" % (where, source))
            continue
        if old == new:
            problems.append("%s: the edit changes nothing" % where)
        found = text.count(old)
        if found == 0:
            problems.append("%s: the anchor matches nothing in %s" % (where, source))
        elif found > 1:
            problems.append("%s: the anchor matches %d times in %s" % (where, found, source))
    if not rows:
        problems.append("PLANTS lists no plant: a check of nothing")
    return problems


def real_source(path):
    try:
        with open(os.path.join(ROOT, path), encoding="utf-8") as handle:
            return handle.read()
    except OSError:
        return None


def real_case(name):
    # "page-check" is tools/pixels/pagecheck.c, for a defect that changes no picture.
    return name == "page-check" or os.path.exists(os.path.join(CASES, name + ".html"))


def controls(rows):
    """Each mistake, made to a copy of the first row, must be found; the unmade list must pass."""
    failures = []
    number, name, case, source, old, new = rows[0]
    sources = {source: "a b a b\n" + old + "\n"}

    def run(mutated):
        return check(mutated, lambda p: sources.get(p), lambda c: c == case)

    base = [(number, name, case, source, old, new)]
    if run(base):
        failures.append("the control (an anchor that occurs once) was reported: %s" % run(base))
    mistakes = {
        "an anchor that matches nothing": [(number, name, case, source, "no such text", new)],
        "an anchor that matches twice": [(number, name, case, source, "a b", "a c")],
        "an edit that changes nothing": [(number, name, case, source, old, old)],
        "a case that does not exist": [(number, name, "no-such-case", source, old, new)],
        "a source that does not exist": [(number, name, case, "src/no-such.c", old, new)],
        "a repeated name": base + [(number + 1, name, case, source, old, new)],
    }
    for what, mutated in mistakes.items():
        if not run(mutated):
            failures.append("the check did not report %s" % what)
    _, short = read_list(["a\tb\tc\n"])
    if not short:
        failures.append("the check did not report a row with the wrong number of columns")
    return failures


def main(argv):
    try:
        with open(LIST, encoding="utf-8") as handle:
            lines = handle.readlines()
    except OSError as error:
        print("check-plant-anchors: %s" % error, file=sys.stderr)
        return 1
    rows, problems = read_list(lines)
    if "--controls" in argv:
        problems += controls(rows) if rows else ["PLANTS lists no plant"]
        if not problems:
            print("check-plant-anchors: --controls: every mistake of a plant list (an anchor that matches nothing or twice, an edit "
                  "that changes nothing, a missing case or source, a repeated name, a short row) was reported, and the control passed")
    else:
        problems += check(rows, real_source, real_case)
        if not problems:
            print("check-plant-anchors: %d plants, each anchor occurs exactly once in the source it names, and each names a case"
                  % len(rows))
    for problem in problems:
        print("check-plant-anchors: %s" % problem, file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
