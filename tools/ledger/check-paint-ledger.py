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
"""The drawn-state table against layout's property ledger.

Usage: check-paint-ledger.py --dump LEDGER_DUMP check | selftest | regenerate

tools/ledger/paint-state.tsv has one row per property layout's ledger gives a painting share (a paint_steps other than
-): name, the ledger's paint_steps, and the state, drawn or refused. `check` fails when the ledger has such a
property the table lacks, when the table has a row the ledger does not, when a row's steps differ from the ledger's,
when a state is neither word, and when a row says drawn and no pixel case or test names the property (so nothing
claims a drawing nothing checks). `regenerate` rewrites the table from the ledger, keeping the states it has and
marking a new property refused; `selftest` plants each defect and requires check to name it.
"""

import argparse
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE if os.path.basename(HERE) != "ledger" else os.path.dirname(HERE))
TABLE = os.path.join(HERE, "paint-state.tsv")
EVIDENCE = [os.path.join(ROOT, "tools", "pixels", "cases"), os.path.join(ROOT, "tests")]
HEADER = ("# The painter's drawn-state table (documentation/design.md, section 7): every property the layout ledger gives a\n"
          "# painting share, with the ledger's paint_steps and whether the painter draws it. A drawn row is named by a pixel\n"
          "# case or a test. Rewritten by check-paint-ledger.py regenerate; a state is edited by hand.\n")


def ledger(dump):
    done = subprocess.run([dump], capture_output=True, text=True, timeout=60)
    if done.returncode != 0:
        raise SystemExit("check-paint-ledger: the ledger dump failed: %s" % done.stderr.strip())
    rows = {}
    for line in done.stdout.splitlines():
        name, role, steps, alias = line.split("\t")
        if steps != "-":
            rows[name] = steps
    if not rows:
        raise SystemExit("check-paint-ledger: the ledger has no property with a painting share")
    return rows


def read_table(path):
    rows = {}
    with open(path, encoding="utf-8") as handle:
        for number, line in enumerate(handle, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) != 3 or parts[2] not in ("drawn", "refused") or parts[0] in rows:
                raise SystemExit("%s:%d: not a row (name, steps, drawn|refused; each name once): %r" % (path, number, line))
            rows[parts[0]] = (parts[1], parts[2])
    return rows


def named(name, roots):
    for root in roots:
        for base, _, files in os.walk(root):
            for f in files:
                try:
                    with open(os.path.join(base, f), encoding="utf-8", errors="replace") as handle:
                        if name in handle.read():
                            return True
                except OSError:
                    continue
    return False


def problems_of(want, table, roots):
    out = []
    for name in sorted(want):
        if name not in table:
            out.append("the ledger gives %s a painting share (%s) and the table has no row for it" % (name, want[name]))
        elif table[name][0] != want[name]:
            out.append("%s: the table says steps %s, the ledger says %s" % (name, table[name][0], want[name]))
    for name in sorted(table):
        if name not in want:
            out.append("the table has a row for %s, which the ledger gives no painting share" % name)
        elif table[name][1] == "drawn" and not named(name, roots):
            out.append("%s is drawn and no pixel case or test names it" % name)
    return out


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--dump", required=True)
    parser.add_argument("command", choices=("check", "selftest", "regenerate"))
    args = parser.parse_args(argv[1:])
    want = ledger(args.dump)
    if args.command == "regenerate":
        old = read_table(TABLE) if os.path.exists(TABLE) else {}
        with open(TABLE, "w", encoding="utf-8") as handle:
            handle.write(HEADER)
            for name in sorted(want):
                handle.write("%s\t%s\t%s\n" % (name, want[name], old.get(name, (0, "refused"))[1]))
        return 0
    if args.command == "check":
        table = read_table(TABLE)
        problems = problems_of(want, table, EVIDENCE)
        for p in problems:
            print("check-paint-ledger: %s" % p, file=sys.stderr)
        if problems:
            print("check-paint-ledger: FAILED: %d problem(s)" % len(problems), file=sys.stderr)
            return 1
        drawn = sum(1 for v in table.values() if v[1] == "drawn")
        print("check-paint-ledger: %d properties with a painting share, %d drawn, %d refused; the table is the ledger's" %
              (len(table), drawn, len(table) - drawn))
        return 0
    # selftest
    table = {n: (s, "refused") for n, s in want.items()}
    some = sorted(want)[0]
    with tempfile.TemporaryDirectory() as tmp:
        with open(os.path.join(tmp, "named.txt"), "w", encoding="utf-8") as handle:
            handle.write(some + "\n")
        failures = []
        if problems_of(want, table, [tmp]):
            failures.append("the clean table was refused")
        plants = {
            "a property the table lacks": (dict((k, v) for k, v in table.items() if k != some), "no row for it"),
            "a row the ledger lacks": (dict(table, **{"no-such-property": ("5", "refused")}), "gives no painting share"),
            "steps that differ": (dict(table, **{some: ("9", "refused")}), "the ledger says"),
            "a drawn row nothing names": (dict(table, **{sorted(want)[1]: (want[sorted(want)[1]], "drawn")}), "no pixel case or test names it"),
        }
        for label, (t, needle) in plants.items():
            if not any(needle in p for p in problems_of(want, t, [tmp])):
                failures.append("planted %s: not reported" % label)
        if problems_of(want, dict(table, **{some: (want[some], "drawn")}), [tmp]):
            failures.append("a drawn row that a file names was refused")
        bad = os.path.join(tmp, "bad.tsv")
        for label, text in {"a state that is neither word": "a\t5\tmaybe\n", "a name twice": "a\t5\tdrawn\na\t5\tdrawn\n", "a short row": "a\t5\n"}.items():
            with open(bad, "w", encoding="utf-8") as handle:
                handle.write(text)
            try:
                read_table(bad)
                failures.append("the reader accepted %s" % label)
            except SystemExit:
                pass
    for f in failures:
        print("check-paint-ledger selftest: %s" % f, file=sys.stderr)
    if failures:
        return 1
    print("check-paint-ledger selftest: each planted defect (a missing row, an extra row, other steps, a drawn row nothing names, "
          "a bad state, a repeated name, a short row) was reported and the clean table passed")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
