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
"""How far the renderer's picture is from the recordings, for the cases whose class allows a difference (ENVELOPE, FILTER, BLUR).

Usage: measure_ours.py --compare COMPARE --render RENDER --fonts DIR [--write]

For every case of those classes it renders the case and measures it against the picture or pictures it is held to (the
recordings it is scored against), as `compare distance` does for two recordings. With --write the table is written to
MEASURED-RENDER.tsv, which TOLERANCE cites for the ENVELOPE, FILTER and BLUR rows; without it the table is printed and the
exit status says whether the file is what is measured now. The largest of a class is the delta TOLERANCE gives it.
"""

import argparse
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import check  # noqa: E402
import pixcase  # noqa: E402
OUT = os.path.join(HERE, "MEASURED-RENDER.tsv")
HEADER = ("# How far our picture is from the recordings it is held to, per case whose class allows a difference: the class, the\n"
          "# largest channel difference from the nearest of those pictures, the pixels that differ from the nearer of them, and the\n"
          "# pixel count. TOLERANCE cites this file for the ENVELOPE, FILTER and BLUR rows; `measure_ours.py --write` makes it.\n"
          "# case\tclass\tmax\tdiffer\ttotal\n")


def measure(args):
    cases, pins, manifest = check.load_everything()
    tolerance = check.read_tolerance()
    rulings = check.read_rulings()
    rows = []
    with tempfile.TemporaryDirectory() as tmp:
        for name in sorted(cases):
            case = cases[name]
            if case["oracle"] == "analytic":
                continue
            problems = []
            cls, ref = check.classify(args.compare, name, case, rulings, tolerance, problems)
            if cls not in ("ENVELOPE", "FILTER", "BLUR"):
                continue
            out = os.path.join(tmp, name + ".pam")
            done = subprocess.run([args.render, check.FONTS_TABLE, args.fonts, os.path.join(check.CASES, name + ".html"),
                                   str(case["viewport"][0]), str(case["viewport"][1]), repr(case["dpr"]), out,
                                   check.scrollbar_engine(case), case["target"]], capture_output=True, text=True, timeout=300)
            if done.returncode != 0:
                continue
            target = name
            if isinstance(ref, str) and ref.startswith("ref:"):
                target = ref[4:]
                engines = pixcase.engines_of(cases[target])
            elif ref in ("chromium", "firefox"):
                engines = [ref]
            else:
                engines = pixcase.engines_of(case)
            best = None
            for engine in engines:
                verdict, fields, line = check.run_compare(args.compare, "distance", out, check.recording(engine, target))
                row = (int(fields["max"]), int(fields["differ"]), int(fields["total"]))
                if best is None or row < best:
                    best = row
            rows.append((name, cls) + best)
    return rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--compare", required=True)
    parser.add_argument("--render", required=True)
    parser.add_argument("--fonts", required=True)
    parser.add_argument("--write", action="store_true")
    args = parser.parse_args()
    rows = measure(args)
    text = HEADER + "".join("%s\t%s\t%d\t%d\t%d\n" % row for row in rows)
    if args.write:
        with open(OUT, "w", encoding="utf-8") as handle:
            handle.write(text)
        for cls in ("ENVELOPE", "FILTER", "BLUR"):
            print("%s: largest difference %d" % (cls, max([r[2] for r in rows if r[1] == cls] or [0])))
        return 0
    sys.stdout.write(text)
    try:
        with open(OUT, encoding="utf-8") as handle:
            return 0 if handle.read() == text else 1
    except OSError:
        return 1


if __name__ == "__main__":
    sys.exit(main())
