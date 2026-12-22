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
score and sets no threshold, but a page the harness could not draw and gave no refusal for (`error`, `crash`) fails the run
until its cause is fixed or ruled. A test that cannot be run here stays in the denominator, under its cause.

    wpt.py --render PROGRAM --fonts DIR [--root third_party/wpt] [--out FILE] [--jobs N] [PATH...]
    wpt.py --selftest

A print reftest (`-print` before the first dot of the name, as in `-print.tentative.html`, or under a directory `print`) and
its reference are printed instead: on pages of 5 by 3 inches with margins of half an inch, which the page's own @page rules
may change, and compared page by page, each with the test's `fuzzy` allowance. Another number of pages is a difference. `reftest-pages` limits the pages compared.

--selftest runs the comparison on pages of its own with a renderer that draws what they say, and fails unless each planted
wrong picture, page and count is found, and each right one passes; and unless each planted stale ruling and error with no
ruling is found.

Two rulings give a failing test, or one that ends in an error, the cause that is not the painter's or layout's: an XHTML test whose markup has a self-closing
element that is not void (`<div/>`), which this harness parses as HTML and so nests (`xhtml-as-html`); and the tests of
tools/wpt/triage.tsv (test, cause, why), read at each run. An entry whose test does not fail is stale, and fails the run.
"""
import argparse
import collections
import concurrent.futures
import os
import re
import stat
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


def is_print(path):
    return re.search(r"-print\.[^/]*$|(^|/)print/", path) is not None


def compared_pages(text, count, href=None):
    """The indexes of the `count` pages of the test (or, with `href`, of that reference) that `reftest-pages` has compared."""
    for tag in META.findall(text):
        a = attributes(tag)
        if a.get("name") != "reftest-pages":
            continue
        key, colon, ranges = a.get("content", "").rpartition(":")
        if (key if colon else None) != href:
            continue
        chosen = set()
        for part in ranges.split(","):
            first, dash, last = part.strip().partition("-")
            first = int(first) if first.strip() else 1
            last = (int(last) if last.strip() else count) if dash else first
            chosen.update(range(first - 1, min(last, count)))
        return sorted(chosen)
    return list(range(count))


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
    if "reftest-wait" in text or re.search(r"<(?:\w+:)?script\b|<(?:body|html|svg)\b[^<>]*\sonload\s*=", text, re.I):
        return "script"
    return None


HEADER = re.compile(rb"P7\nWIDTH (\d+)\nHEIGHT (\d+)\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n")


def pictures(data):
    """[(width, height, pixels)] of a file of PAM pictures, one after the other: one for a screen, one a page for a print."""
    out, at = [], 0
    while at < len(data):
        head = HEADER.match(data, at)
        if not head:
            raise ValueError("the renderer wrote something that is no picture at byte %d" % at)
        width, height = int(head.group(1)), int(head.group(2))
        at = head.end() + width * height * 4
        if at > len(data):
            raise ValueError("the renderer wrote a picture cut short")
        out.append((width, height, data[head.end():at]))
    if not out:
        raise ValueError("the renderer wrote no picture")
    return out


def render(args, path, out, printed):
    """(None, [picture]) or (cause, detail)."""
    env = dict(os.environ, GLAYPAINT_WPT_ROOT=args.root)
    command = [args.render, "tools/fonts/FONTS", args.fonts, path]
    command += ["480", "288", "1", out, "none", "none", "print"] if printed else ["800", "600", "1", out, "none"]
    try:
        done = subprocess.run(command, env=env, capture_output=True, timeout=60)
    except subprocess.TimeoutExpired:
        return "timeout", ""
    errors = done.stderr.decode("utf-8", "replace")
    if done.returncode == 0:
        with open(out, "rb") as handle:
            return None, pictures(handle.read())
    if done.returncode < 0:
        return "crash", "signal %d" % -done.returncode
    refused = re.findall(r"^refused: (.+?) \(owner ([^)]*)\)", errors, re.M)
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
    """(largest channel difference, differing pixels) of two pictures; of two sizes, every pixel of the larger."""
    if a == b:
        return 0, 0
    if a[:2] != b[:2]:
        return 255, max(len(a[2]), len(b[2])) // 4
    row, a, b = a[0] * 4, a[2], b[2]
    worst = count = 0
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
    return picture[2] == picture[2][:4] * (len(picture[2]) // 4)


def compare(test, reference, allowed):
    """(whether they are the same picture, whether they match within the allowance, how they differ) for two lists of pages."""
    if len(test) != len(reference):
        return False, False, "%d pages, not %d" % (len(test), len(reference))
    same, close, detail = True, True, ""
    for n, (a, b) in enumerate(zip(test, reference)):
        worst, count = difference(a, b)
        same = same and not count
        if count and (worst > allowed[0] or count > allowed[1]):
            close = False
            detail = detail or "%d pixels differ, by up to %d%s" % (count, worst, ", on page %d compared" % (n + 1) if len(test) > 1 else "")
    return same, close, detail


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


RULED = ("fail", "timeout", "error", "crash")  # the verdicts a ruling may explain; the last two fail a run without one


def rule(args, results, table, paths):
    """(results, [what fails the run]): a test that fails or could not be drawn takes its ruled cause; stale rulings, and
    pages that could not be drawn and have none."""
    out, wrong, seen = [], [], {}
    for path, verdict, detail in results:
        seen[path] = verdict
        if verdict in RULED and path in table:
            out.append((path, table[path][0], "%s (%s)" % (table[path][1], detail)))
        elif verdict in ("fail", "timeout") and path.endswith((".xht", ".xhtml")) and xhtml_as_html(path, read(os.path.join(args.root, path))):
            out.append((path, "xhtml-as-html", "%s (%s)" % (verdict, detail)))
        else:
            out.append((path, verdict, detail))
            if verdict in ("error", "crash"):
                wrong.append("%s ends in %s and has no ruling: %s" % (path, verdict, detail))
    for test, (cause, _) in sorted(table.items()):
        if test in seen and seen[test] not in RULED:
            wrong.append("stale ruling: %s is ruled %s and is %s" % (test, cause, seen[test]))
        elif test not in seen and any(test == t or test.startswith(t.rstrip("/") + "/") for t in paths):
            wrong.append("stale ruling: %s is ruled %s and was not found" % (test, cause))
    return out, wrong


def run_test(args, path, tmp):
    text = read(os.path.join(args.root, path))
    cause = not_runnable(path, text)
    if cause:
        return path, cause, ""
    stem = os.path.join(tmp, re.sub(r"\W", "_", path)[-200:])
    printed = is_print(path)
    cause, test = render(args, os.path.join(args.root, path), stem + ".test.pam", printed)
    if cause:
        return path, cause, test
    if printed:
        test = [test[i] for i in compared_pages(text, len(test))]
        if not test:
            return path, "fail", "none of the pages to compare is there"
    allowed = fuzzy(text)
    matched, detail, any_match, blank = False, "", False, False
    for n, (relation, href) in enumerate(references(text)):
        named, href = href, href.strip().split("#")[0].split("?")[0]  # (HTML strips the spaces around a URL)
        ref = os.path.join(args.root, href.lstrip("/")) if href.startswith("/") else os.path.join(args.root, os.path.dirname(path), href)
        if not os.path.isfile(ref):
            return path, "no-reference", href
        cause = not_runnable(ref, read(ref))
        if cause:
            return path, cause, "reference"
        cause, picture = render(args, ref, "%s.%d.pam" % (stem, n), printed)
        if cause:
            return path, cause, "reference: %s" % picture
        if printed:
            picture = [picture[i] for i in compared_pages(text, len(picture), named)]
        same, close, how = compare(test, picture, allowed)
        if relation == "mismatch":
            if same:
                return path, "fail", "equals its mismatch reference"
            continue
        any_match = True
        if close:
            matched, blank = True, all(uniform(p) for p in picture)
        else:
            detail = "%s (%s)" % (how, href)
    for name in os.listdir(tmp):
        if name.startswith(os.path.basename(stem) + "."):
            os.unlink(os.path.join(tmp, name))
    if any_match and not matched:
        return path, "fail", detail
    return path, "pass-blank" if blank else "pass", ""


# The self-test's renderer: draws the pictures a page's `<!-- draw: ... -->` names, each WIDTHxHEIGHT:COLOR, or
# WIDTHxHEIGHT:COLOR+X,Y:COLOR for one pixel of another color; `screen` and `print` before them say which is drawn, so a page
# rendered the wrong way draws nothing.
STUB = r'''#!%s
import re, sys
text = open(sys.argv[3]).read()
how = "print" if sys.argv[10:] == ["print"] and sys.argv[4:6] == ["480", "288"] else "screen"
draw = re.search("<!-- draw " + how + ": (.*?) -->", text)
if not draw:
    sys.stderr.write("the page draws no " + how + "\n")
    sys.exit(2)
with open(sys.argv[7], "wb") as out:
    for one in draw.group(1).split():
        w, h, color, x, y, other = re.fullmatch(r"(\d+)x(\d+):(\w{6})(?:\+(\d+),(\d+):(\w{6}))?", one).groups()
        w, h = int(w), int(h)
        pixels = bytearray((bytes.fromhex(color) + b"\xff") * (w * h))
        if x:
            at = (int(y) * w + int(x)) * 4
            pixels[at:at + 3] = bytes.fromhex(other)
        out.write(b"P7\nWIDTH %%d\nHEIGHT %%d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n" %% (w, h) + bytes(pixels))
'''
TWO = "48x28:ffffff+1,1:0000ff 48x28:ffffff+2,2:0000ff"
# (page, what it draws, its reference's drawing, more markup, the verdict)
SELFTEST = [
    ("same.html", "screen: 80x60:ffffff+3,3:ff0000", "screen: 80x60:ffffff+3,3:ff0000", "", "pass"),
    ("blank.html", "screen: 80x60:ffffff", "screen: 80x60:ffffff", "", "pass-blank"),
    ("onload.html", "screen: 80x60:ffffff+3,3:ff0000", "screen: 80x60:ffffff+3,3:ff0000", '<body onload="a()">', "script"),
    ("one-pixel.html", "screen: 80x60:ffffff+3,3:ff0000", "screen: 80x60:ffffff+4,3:ff0000", "", "fail"),
    ("one-level.html", "screen: 80x60:ffffff+3,3:ff0000", "screen: 80x60:ffffff+3,3:fe0000", "", "fail"),
    ("fuzzy.html", "screen: 80x60:ffffff+3,3:ff0000", "screen: 80x60:ffffff+3,3:fe0000", '<meta name="fuzzy" content="0-1;0-1">', "pass"),
    ("size.html", "screen: 80x60:ffffff", "screen: 60x80:ffffff", "", "fail"),
    ("two-print.html", "print: " + TWO, "print: " + TWO, "", "pass"),
    ("second-page-print.html", "print: " + TWO, "print: 48x28:ffffff+1,1:0000ff 48x28:ffffff+2,3:0000ff", "", "fail"),
    ("lost-page-print.html", "print: " + TWO, "print: 48x28:ffffff+1,1:0000ff", "", "fail"),
    ("swapped-print.html", "print: " + TWO, "print: " + " ".join(reversed(TWO.split())), "", "fail"),
    ("page-size-print.html", "print: 48x28:ffffff", "print: 28x48:ffffff", "", "fail"),
    ("fuzzy-print.html", "print: " + TWO, "print: 48x28:ffffff+1,1:0000fe 48x28:ffffff+2,2:0000fe", '<meta name="fuzzy" content="0-1;0-1">', "pass"),
    ("range-print.html", "print: " + TWO, "print: 48x28:ffffff+2,2:0000ff", '<meta name="reftest-pages" content="2">', "pass"),
    ("other-range-print.html", "print: " + TWO, "print: 48x28:ffffff+2,2:0000ff", '<meta name="reftest-pages" content="-1">', "fail"),
    ("ranges-print.html", "print: " + TWO, "print: 48x28:ff0000 48x28:ffffff+2,2:0000ff",
     '<meta name="reftest-pages" content="2-"><meta name="reftest-pages" content="ranges-print-ref.html:2">', "pass"),
    ("no-such-page-print.html", "print: " + TWO, "print: " + TWO, '<meta name="reftest-pages" content="3">', "fail"),
    ("differs-print.html", "print: " + TWO, "print: 48x28:ffffff+1,1:0000ff", "mismatch", "pass"),
    ("equals-print.html", "print: " + TWO, "print: " + TWO, "mismatch", "fail"),
    ("print/by-directory.html", "print: " + TWO, "print: " + TWO, "", "pass"),
    ("flagged-print.tentative.html", "print: " + TWO, "print: " + TWO, "", "pass"),
    ("animated-print-none.html", "screen: 80x60:ffffff+3,3:ff0000", "screen: 80x60:ffffff+3,3:ff0000", "", "pass"),
    ("not-print-001.html", "screen: 80x60:ffffff+3,3:ff0000", "screen: 80x60:ffffff+3,3:ff0000", "", "pass"),
    ("undrawn.html", "print: " + TWO, "print: " + TWO, "", "error"),
]


# (page, verdict, whether it is ruled, the verdict it takes, whether it fails the run)
RULINGS = [
    ("d/passes.html", "pass", False, "pass", False),
    ("d/passes-ruled.html", "pass", True, "pass", True),
    ("d/refused-ruled.html", "refused-layout", True, "refused-layout", True),
    ("d/fails.html", "fail", False, "fail", False),
    ("d/fails-ruled.html", "fail", True, "cause", False),
    ("d/errs.html", "error", False, "error", True),
    ("d/errs-ruled.html", "error", True, "cause", False),
    ("d/crashes.html", "crash", False, "crash", True),
    ("d/crashes-ruled.html", "crash", True, "cause", False),
    ("d/missing-ruled.html", None, True, None, True),
    ("elsewhere/not-run-ruled.html", None, True, None, False),
]


def ruling_failures():
    """What rule() gets wrong of RULINGS, each page alone."""
    failures = []
    for page, verdict, ruled, want, fails in RULINGS:
        results, wrong = rule(None, [(page, verdict, "")] if verdict else [], {page: ("cause", "why")} if ruled else {}, ["d"])
        got = results[0][1] if results else None
        if got != want or bool(wrong) != fails:
            failures.append("%s: %s, %s, not %s, %s" % (page, got, wrong, want, "failing the run" if fails else "nothing wrong"))
    return failures


def selftest():
    with tempfile.TemporaryDirectory(prefix="wpt-selftest.") as tmp:
        root, work = os.path.join(tmp, "root"), os.path.join(tmp, "work")
        os.makedirs(os.path.join(root, "print"))
        os.makedirs(work)
        stub = os.path.join(tmp, "render")
        with open(stub, "w", encoding="utf-8") as handle:
            handle.write(STUB % sys.executable)
        os.chmod(stub, os.stat(stub).st_mode | stat.S_IXUSR)
        for page, draws, reference, more, _ in SELFTEST:
            stem, ext = os.path.splitext(page)
            relation = "mismatch" if more == "mismatch" else "match"
            with open(os.path.join(root, page), "w", encoding="utf-8") as handle:
                handle.write('<link rel="%s" href="%s-ref%s">%s<!-- draw %s -->'
                             % (relation, os.path.basename(stem), ext, "" if more == "mismatch" else more, draws))
            with open(os.path.join(root, stem + "-ref" + ext), "w", encoding="utf-8") as handle:
                handle.write("<!-- draw %s -->" % reference)
        args = argparse.Namespace(render=stub, fonts=".", root=root)
        found = [p for p in discover(root, ["."]) if references(read(os.path.join(root, p)))]
        failures = ruling_failures()
        if sorted(os.path.normpath(p) for p in found) != sorted(page for page, *_ in SELFTEST):
            failures.append("the tests found are %s" % sorted(found))
        for page, _, _, _, want in SELFTEST:
            _, verdict, detail = run_test(args, page, work)
            if verdict != want:
                failures.append("%s: %s (%s), not %s" % (page, verdict, detail, want))
    for why in failures:
        print("wpt self-test: %s" % why, file=sys.stderr)
    if failures:
        sys.exit("wpt self-test: FAILED (%d)" % len(failures))
    wrong = sum(1 for row in SELFTEST if not row[4].startswith("pass"))
    print("wpt self-test: %d wrong results of screens and pages found, %d right ones passed; %d results ruled"
          % (wrong, len(SELFTEST) - wrong, len(RULINGS)))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--render")
    parser.add_argument("--fonts")
    parser.add_argument("--root", default="third_party/wpt")
    parser.add_argument("--out")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument("paths", nargs="*")
    args = parser.parse_args()
    if args.selftest:
        selftest()
        return
    if not args.render or not args.fonts:
        parser.error("--render and --fonts are needed")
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
    results, wrong = rule(args, results, read_triage(os.path.join(HERE, "triage.tsv")), paths)
    for why in wrong:
        print("wpt: %s" % why, file=sys.stderr)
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
    if wrong:
        sys.exit(1)


if __name__ == "__main__":
    main()
