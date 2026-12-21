#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io Layout Paint.
#
# Ghoti.io Layout Paint is free software: you can redistribute it and/or modify
# it under the terms of the GNU Lesser General Public License version 3 as
# published by the Free Software Foundation.
#
# Ghoti.io Layout Paint is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
# or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
# License for more details.
#
# You should have received a copy of the GNU Lesser General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
"""The web-platform-tests reftests of the painting directories, run through the whole stack: each test and its reference are
rendered by the harness's renderer at 800 by 600 and compared pixel for pixel (with the test's `fuzzy` allowance). It reports a
score and sets no threshold. A test that cannot be run here stays in the denominator, under its cause.

    wpt.py --render PROGRAM --fonts DIR [--root third_party/wpt] [--out FILE] [--jobs N] [PATH...]

Two rulings give a failing test the cause that is not the painter's or layout's: an XHTML test whose markup has a self-closing
element that is not void (`<div/>`), which this harness parses as HTML and so nests (`xhtml-as-html`); and the tests of
tools/wpt/triage.tsv (test, cause, why), read at each run. An entry whose test does not fail is stale, and fails the run.
"""
import argparse
import collections
import concurrent.futures
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PAGES = (".html", ".htm", ".xht", ".xhtml", ".svg")
LINK = re.compile(r"<(?:\w+:)?link\b[^>]*>", re.I)
META = re.compile(r"<(?:\w+:)?meta\b[^>]*>", re.I)
ATTRIBUTE = re.compile(r"""([\w-]+)\s*=\s*("[^"]*"|'[^']*'|[^\s>]+)""")


def attributes(tag):
    return {k.lower(): v.strip("\"'") for k, v in ATTRIBUTE.findall(tag)}


def read(path):
    with open(path, encoding="utf-8", errors="replace") as handle:
        return handle.read()


def references(text):
    """[(relation, href)] of a test: empty for a page that is not a reftest."""
    out = []
    for tag in LINK.findall(text):
        a = attributes(tag)
        if a.get("rel") in ("match", "mismatch") and a.get("href"):
            out.append((a["rel"], a["href"]))
    return out


def fuzzy(text):
    """The largest channel difference and count of differing pixels the test allows."""
    for tag in META.findall(text):
        a = attributes(tag)
        if a.get("name") == "fuzzy":
            content = a.get("content", "")
            content = content.rsplit(":", 1)[-1]
            parts = [p.split("=")[-1].split("-")[-1].strip() for p in content.split(";")]
            if len(parts) == 2 and all(p.isdigit() for p in parts):
                return int(parts[0]), int(parts[1])
    return 0, 0


def discover(root, paths):
    for top in paths:
        full = os.path.join(root, top)
        if os.path.isfile(full):
            yield top
            continue
        for base, dirs, files in os.walk(full):
            dirs[:] = sorted(d for d in dirs if d not in ("reference", "support", "resources", "tools"))
            for name in sorted(files):
                if name.endswith(PAGES):
                    yield os.path.relpath(os.path.join(base, name), root)


def not_runnable(path, text):
    """Why a page cannot be run here at all, or None."""
    if "reftest-wait" in text or re.search(r"<(?:\w+:)?script\b", text, re.I):
        return "script"
    if re.search(r"-print\.|/print/", path):
        return "print"
    return None


def render(args, path, out):
    """(None, picture) or (cause, detail)."""
    env = dict(os.environ, GLAYPAINT_WPT_ROOT=args.root)
    command = [args.render, "tools/fonts/FONTS", args.fonts, path, "800", "600", "1", out, "none"]
    try:
        done = subprocess.run(command, env=env, capture_output=True, timeout=60)
    except subprocess.TimeoutExpired:
        return "timeout", ""
    errors = done.stderr.decode("utf-8", "replace")
    if done.returncode == 0:
        with open(out, "rb") as handle:
            data = handle.read()
        return None, data[data.index(b"ENDHDR\n") + 7:]
    if done.returncode < 0:
        return "crash", "signal %d" % -done.returncode
    refused = re.findall(r"^refused: (\S+) \(owner ([^)]*)\)", errors, re.M)
    if done.returncode == 3 and refused:
        return "refused-painter", ",".join(sorted({"%s:%s" % r for r in refused}))
    layout = re.findall(r"^render: layout refuses (\S+?):? (.*)$", errors, re.M)
    if layout:
        return "refused-layout", "%s: %s" % layout[0]
    unbuilt = re.findall(r"^render: layout cannot go on without (.*)$", errors, re.M)
    if unbuilt:
        return "refused-layout", unbuilt[0]
    lines = [x for x in errors.splitlines() if x.strip()]
    return "error", lines[-1][-200:] if lines else "exit %d" % done.returncode


def difference(a, b):
    """(largest channel difference, differing pixels) of two pictures of one size."""
    if a == b:
        return 0, 0
    if len(a) != len(b):
        return 255, max(len(a), len(b)) // 4
    worst = count = 0
    row = 3200
    for y in range(0, len(a), row):
        x, z = a[y:y + row], b[y:y + row]
        if x == z:
            continue
        for i in range(0, len(x), 4):
            if x[i:i + 4] != z[i:i + 4]:
                count += 1
                worst = max(worst, max(abs(x[i + k] - z[i + k]) for k in range(4)))
    return worst, count


def uniform(picture):
    return picture == picture[:4] * (len(picture) // 4)


VOID = "area|base|br|col|embed|hr|img|input|link|meta|param|source|track|wbr"
SELF_CLOSED = re.compile(r"<(?!(?:%s)\b)[A-Za-z][\w:-]*\b[^<>]*/>" % VOID)


def xhtml_as_html(path, text):
    """Whether the test is XHTML with a self-closing element that is not void, which the HTML parser leaves open."""
    return path.endswith((".xht", ".xhtml")) and SELF_CLOSED.search(re.sub(r"<!--.*?-->", "", text, flags=re.S)) is not None


def read_triage(path):
    """{test: (cause, why)} from the rulings file (tab-separated; `#` lines are comments)."""
    table = {}
    for line in read(path).splitlines():
        if line.strip() and not line.startswith("#"):
            test, cause, why = (line.split("\t") + ["", ""])[:3]
            table[test] = (cause, why)
    return table


def rule(args, results, table, paths):
    """(results, [stale rulings]): a failing or timed-out test takes its ruled cause."""
    out, stale, seen = [], [], {}
    for path, verdict, detail in results:
        seen[path] = verdict
        if verdict in ("fail", "timeout") and path in table:
            out.append((path, table[path][0], "%s (%s)" % (table[path][1], detail)))
        elif verdict in ("fail", "timeout") and xhtml_as_html(path, read(os.path.join(args.root, path))):
            out.append((path, "xhtml-as-html", "%s (%s)" % (verdict, detail)))
        else:
            out.append((path, verdict, detail))
    for test, (cause, _) in sorted(table.items()):
        if test in seen and seen[test] not in ("fail", "timeout"):
            stale.append("%s is ruled %s and is %s" % (test, cause, seen[test]))
        elif test not in seen and any(test == t or test.startswith(t.rstrip("/") + "/") for t in paths):
            stale.append("%s is ruled %s and was not found" % (test, cause))
    return out, stale


def run_test(args, path, tmp):
    text = read(os.path.join(args.root, path))
    cause = not_runnable(path, text)
    if cause:
        return path, cause, ""
    stem = os.path.join(tmp, re.sub(r"\W", "_", path)[-200:])
    cause, test = render(args, os.path.join(args.root, path), stem + ".test.pam")
    if cause:
        return path, cause, test
    allowed = fuzzy(text)
    matched, detail, any_match, blank = False, "", False, False
    for n, (relation, href) in enumerate(references(text)):
        href = href.split("#")[0].split("?")[0]
        ref = os.path.join(args.root, href.lstrip("/")) if href.startswith("/") else os.path.join(args.root, os.path.dirname(path), href)
        if not os.path.isfile(ref):
            return path, "no-reference", href
        cause = not_runnable(ref, read(ref))
        if cause:
            return path, cause, "reference"
        cause, picture = render(args, ref, "%s.%d.pam" % (stem, n))
        if cause:
            return path, cause, "reference: %s" % picture
        worst, count = difference(test, picture)
        if relation == "mismatch":
            if not count:
                return path, "fail", "equals its mismatch reference"
            continue
        any_match = True
        if worst <= allowed[0] and count <= allowed[1] or not count:
            matched, blank = True, uniform(picture)
        else:
            detail = "%d pixels differ, by up to %d (%s)" % (count, worst, href)
    for name in os.listdir(tmp):
        if name.startswith(os.path.basename(stem) + "."):
            os.unlink(os.path.join(tmp, name))
    if any_match and not matched:
        return path, "fail", detail
    return path, "pass-blank" if blank else "pass", ""


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--render", required=True)
    parser.add_argument("--fonts", required=True)
    parser.add_argument("--root", default="third_party/wpt")
    parser.add_argument("--out")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument("paths", nargs="*")
    args = parser.parse_args()
    args.root = os.path.abspath(args.root)
    want = read(os.path.join(HERE, "COMMIT")).strip()
    done = subprocess.run(["git", "-c", "safe.directory=*", "-C", args.root, "rev-parse", "HEAD"], capture_output=True, text=True)
    if done.stdout.strip() != want:
        sys.exit("wpt: %s is not a checkout of %s: run tools/wpt/fetch.sh" % (args.root, want))
    paths = args.paths or read(os.path.join(HERE, "DIRS")).split()
    tests = [p for p in discover(args.root, paths) if references(read(os.path.join(args.root, p)))]
    if not tests:
        sys.exit("wpt: no reftest under %s" % " ".join(paths))
    with tempfile.TemporaryDirectory() as tmp:
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            results = list(pool.map(lambda p: run_test(args, p, tmp), tests))
    results, stale = rule(args, results, read_triage(os.path.join(HERE, "triage.tsv")), paths)
    for why in stale:
        print("wpt: stale ruling: %s" % why, file=sys.stderr)
    if args.out:
        with open(args.out, "w", encoding="utf-8") as handle:
            handle.writelines("%s\t%s\t%s\n" % (r[1], r[0], r[2].replace("\t", " ")) for r in results)
    total = collections.Counter(r[1] for r in results)
    by_dir = collections.defaultdict(collections.Counter)
    for path, verdict, _ in results:
        by_dir["/".join(path.split("/")[:2])][verdict] += 1
    for directory, counts in sorted(by_dir.items()):
        n = sum(counts.values())
        print("wpt: %-24s %4d of %4d pass" % (directory, counts["pass"], n))
    print("wpt: %d of %d reftests pass (%.1f%%); %s" % (total["pass"], len(results), 100.0 * total["pass"] / len(results),
          ", ".join("%d %s" % (v, k) for k, v in total.most_common() if k != "pass")))
    if args.paths:
        print("wpt: PARTIAL run, only %s: not the score of the directories" % " ".join(args.paths))
    if stale:
        sys.exit(1)


if __name__ == "__main__":
    main()
