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
score for each set of tools/wpt/DIRS. What fails the run is a change nobody named: a test that fails, or that the harness could not
draw and gave no refusal for (`error`, `crash`), has to be ruled in tools/wpt/triage.tsv or be listed in tools/wpt/open.tsv, and
one that is there and no longer fails has to come out. A test that cannot be run here stays in the denominator, under its cause.

    wpt.py --render PROGRAM --fonts DIR [--root third_party/wpt] [--out FILE] [--jobs N] [PATH...]
    wpt.py --prune RESULTS
    wpt.py --record RESULTS [--lost TEST]...
    wpt.py --crashtests --render PROGRAM --fonts DIR [--root third_party/wpt] [--jobs N] PATH...
    wpt.py --selftest

A print reftest (`-print` before the first dot of the name, as in `-print.tentative.html`, or under a directory `print`) and
its reference are printed instead: on pages of 5 by 3 inches with margins of half an inch, which the page's own @page rules
may change, and compared page by page, each with the test's `fuzzy` allowance. Another number of pages is a difference. `reftest-pages` limits the pages compared.

--selftest runs the comparison on pages of its own with a renderer that draws what they say, and fails unless each planted
wrong picture, page and count is found, and each right one passes; and unless each planted fail and error that is neither ruled
nor listed is found, and each planted stale entry.

tools/wpt/triage.tsv (test, cause, why), read at each run, gives a failing test, or one that ends in an error, the cause that is not the painter's or layout's. An entry whose test does not fail is stale, and fails the run.

tools/wpt/open.tsv (test, verdict, cause) lists the tests that fail and are not explained yet, or whose defect is not repaired yet. They
count as fails. The file only gets shorter, but for a test that a change of the suite's commit or of DIRS brings in: a new fail is
repaired or ruled. --prune takes out the entries that no longer fail in RESULTS, the file --out wrote, and adds none.

tools/wpt/refused.tsv (test, verdict) lists the tests that layout or the painter refuses (`refused`), and those whose two pictures
are equal and blank (`pass-blank`). With the other two files it says what every test did
before, since one in none of them passed. So a run says `lost` of a test that passed and does not any more, `newly drawn` of one that was
refused and fails, and `now passes` of one that is in a list and passes. It goes through to its end and names all of them.

--prune takes out the entries that ended otherwise in RESULTS. --record writes both lists from RESULTS and says what it adds: a test that
was refused and fails goes to open.tsv as `unsorted`. A lost test it does not write; it names it and ends in an error, unless --lost
names the test, or a directory of it, which is for a loss that is accepted and for the new tests of a COMMIT or of DIRS.

--crashtests renders the crash tests of the paths instead (a page under a directory `crashtests`, or named `-crash`), as they are before
any script runs. They have no picture to compare: what fails the run is a page that crashes, does not end, or ends in an error that is no
refusal. The pages that are refused are named with what is refused.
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


# Pages about a scrollbar's room that do not link its definition. contain-size-flexbox-002: a box of size containment is as large as its
# border and its scrollbar, and only then is it as high as the line it is compared with; without the room both pinned browsers fail it.
ROOM = ("css/css-contain/contain-size-flexbox-002.html",)


def classic(path, text):
    """Whether a test is drawn with scrollbars that take room, and its references with it. The screenshots the other pages are compared in
    show none. The pages of css-scrollbars are about the look of a scrollbar, which has to take room to have any, and a page whose `help` is
    the definition of classic scrollbars is about that room. So is a page of ROOM, which says so only in its title."""
    return "css/css-scrollbars/" in path or path in ROOM or any(
        a.get("rel") == "help" and a.get("href", "").endswith("#classic-scrollbars") for a in map(attributes, LINK.findall(text)))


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
    """The pages under each of `paths`, a file, a directory, or `directory/.`, whose own files are meant and not its directories."""
    for top in paths:
        full = os.path.join(root, top)
        if top.endswith("/."):
            yield from (top[:-1] + name for name in sorted(os.listdir(full)) if name.endswith(PAGES))
            continue
        if os.path.isfile(full):
            yield top
            continue
        for base, dirs, files in os.walk(full):
            dirs[:] = sorted(d for d in dirs if d not in NO_TESTS)
            for name in sorted(files):
                if name.endswith(PAGES):
                    yield os.path.relpath(os.path.join(base, name), root)


# The elements and attributes that mathml/support/feature-detection.js asks a browser for, of those that layout has. Its
# ensure_for_match_reftest() draws a red square where the browser lacks one, and nothing where it does not.
MATHML_FEATURES = frozenset("has_" + name for name in (
    "dir", "math", "mathsize", "mfrac", "mmultiscripts", "movablelimits", "mover", "mpadded", "mroot", "mrow", "ms", "mspace", "msqrt",
    "msub", "msubsup", "msup", "mtable", "munder", "munderover", "operator_spacing", "operator_stretchy"))
# (Each of the three files only defines functions.)
FEATURE_SCRIPT = re.compile(r"""<script\s+src=["']?/mathml/support/(?:feature-detection(?:-operators)?|fonts)\.js["']?\s*>\s*</script\s*>""")
FEATURE_CHECK = re.compile(r"""<script>((?:\s*MathMLFeatureDetection\.ensure_for_match_reftest\(\s*["']\w+["']\s*\)\s*;?)+)\s*</script\s*>""")
# (What only tells the harness that the page's fonts are there, which they are before a page is laid out here.)
FONT_WAIT = re.compile(r"""<script>\s*window\.addEventListener\("load",\s*\(\)\s*=>\s*\{\s*loadAllFonts\(\)\.then\(\(\)\s*=>\s*document"""
                       r"""\.documentElement\.classList\.remove\("reftest-wait"\)\);\s*\}\);\s*</script\s*>""")


def without_idle_scripts(text):
    """The page without the scripts that change nothing in it, so that it is drawn as it is: those that only make sure of features
    layout has, and those that only wait for fonts."""
    def checked(match):
        return "" if set(re.findall(r"""["'](\w+)["']""", match.group(1))) <= MATHML_FEATURES else match.group(0)
    text, waits = FONT_WAIT.subn("", FEATURE_CHECK.sub(checked, FEATURE_SCRIPT.sub("", text)))
    return re.sub(r'''(<html\b[^<>]*?)\s+class=["']reftest-wait["']''', r"\1", text, count=1) if waits else text


def not_runnable(path, text):
    """Why a page cannot be run here at all, or None."""
    text = without_idle_scripts(text)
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


def render(args, path, out, printed, bars):
    """(None, [picture]) or (cause, detail); `bars`: with scrollbars that take room."""
    env = dict(os.environ, GLAYPAINT_WPT_ROOT=args.root, GLAYPAINT_HYPHEN_DIR=os.path.join(HERE, "..", "..", "third_party", "hyphen"))
    command = [args.render, "tools/fonts/FONTS", args.fonts, path]
    bars = "chromium" if bars else "none"
    command += ["480", "288", "1", out, bars, "none", "print"] if printed else ["800", "600", "1", out, bars]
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


def read_triage(path):
    """{test: (cause, why)} from the rulings file (tab-separated; `#` lines are comments)."""
    table = {}
    for line in read(path).splitlines():
        if line.strip() and not line.startswith("#"):
            test, cause, why = (line.split("\t") + ["", ""])[:3]
            table[test] = (cause, why)
    return table


def read_open(path):
    """{test: (verdict, cause)} from the list of open fails, which has the form of the rulings."""
    return read_triage(path)


def before(verdict):
    """What refused.tsv calls a verdict, or None for one it does not hold."""
    return "refused" if verdict.startswith("refused") else verdict if verdict == "pass-blank" else None


def rows(text):
    """{test: [the columns after it]} of a list's text."""
    return {line.split("\t")[0]: line.split("\t")[1:] for line in text.splitlines() if line.strip() and not line.startswith("#")}


def relisted(text, table):
    """The list `text` with the entries of `table` ({test: [column]}) in place of its own."""
    return "".join(line + "\n" for line in text.splitlines() if line.startswith("#")) + "".join(
        "\t".join([test] + columns) + "\n" for test, columns in sorted(table.items()))


def recorded_as(open_text, refused_text, ruled, ended, named):
    """(open.tsv's text and refused.tsv's for a run's results, `ended`, {test: verdict}, over the texts they have, [what it writes that
    was not there], [the lost tests it does not write]). `ruled` holds the tests of triage.tsv. A test the run did not have keeps its
    entry. One that passed at the last landing is written if it is in `named`, tests or directories, and by no other way."""
    fails, refused = rows(open_text), rows(refused_text)
    was_open, was_refused = set(fails), set(refused)
    said, lost = [], []
    for test, verdict in sorted(ended.items()):
        if test in ruled and not verdict.startswith("refused") and verdict != "pass-blank":
            verdict = "ruled"  # what `ended` says is the ruling's cause
        fails_now, now = verdict in RULED, before(verdict)
        known = test in was_open or test in was_refused or test in ruled
        if (fails_now or now) and not known and not under(test, named):
            lost.append("%s: %s" % (test, verdict))
            continue
        cause = fails.pop(test, ["", "unsorted"])[1]
        refused.pop(test, None)
        if fails_now:
            fails[test] = [verdict, cause]
            if test not in was_open:
                said.append("added to open.tsv: %s: %s" % (test, verdict))
        elif now:
            refused[test] = [now]
            if test not in was_refused:
                said.append("added to refused.tsv: %s: %s" % (test, verdict))
    return relisted(open_text, fails), relisted(refused_text, refused), said, lost


def read_sets(path):
    """[(name, [directory])] from DIRS."""
    sets = []
    for line in read(path).splitlines():
        line = line.strip()
        if line.startswith("["):
            sets.append((line.strip("[]"), []))
        elif line and not line.startswith("#"):
            sets[-1][1].append(line)
    return sets


HELD = ("css/", "mathml/", "svg/")  # the parts of the suite of which every directory is scored or left out by name
NO_TESTS = ("reference", "support", "resources", "tools")  # directories whose pages are no tests


def left_out_failures(names, scored, left):
    """What is wrong with LEFT-OUT.tsv: a directory with pages (`names`, the files of the suite) that is neither in it nor scored, and a line of it
    by which no page is left out."""
    some = [n for n in names if n.startswith(HELD) and n.endswith(PAGES) and not set(n.split("/")[:-1]) & set(NO_TESTS)]
    alone = [n for n in some if not under(n, scored)]
    return ["%s has pages, and neither DIRS nor LEFT-OUT.tsv has it" % d for d in sorted({os.path.dirname(n) for n in alone if not under(n, left)})] + [
        "stale entry of LEFT-OUT.tsv: %s" % d for d in left if not any(under(n, [d]) for n in alone)]


def still_to_add(left):
    """(what is said of the directories of LEFT-OUT.tsv that are to be scored, or None, [what is wrong with the file]), of its rows()."""
    owed, directories, wrong = collections.Counter(), 0, []
    for directory, columns in left.items():
        if len(columns) != 3 or not columns[0].isdigit() or not columns[2] or not re.fullmatch(r"out|to-add:[a-z]+", columns[1]):
            wrong.append("LEFT-OUT.tsv: %s has not a count, `out` or `to-add:` with an owner, and a reason" % directory)
        elif columns[1] != "out":
            owed[columns[1].partition(":")[2]] += int(columns[0])
            directories += 1
    said = "still to add: %d reftests in %d directories (%s)" % (sum(owed.values()), directories, ", ".join("%s %d" % o for o in owed.most_common()))
    return said if directories else None, wrong


def under(test, paths):
    """Whether one of `paths` has the test, as discover() reads them."""
    return any(os.path.dirname(test) == t[:-2] if t.endswith("/.") else test == t or test.startswith(t.rstrip("/") + "/") for t in paths)


RULED = ("fail", "timeout", "error", "crash")  # the verdicts a ruling or an entry of the open list may explain


def rule(args, results, table, paths, known=None, refused=None):
    """(results, [what fails the run]): a test that fails or could not be drawn takes its ruled cause, and is wrong if it has none and
    is not `known` to end so; so are stale rulings and stale entries of the open list, and with `refused` ({test: what refused.tsv calls it})
    what is refused or blank and was not, and the other way round."""
    known = known or {}
    out, wrong, seen = [], [], {}
    for path, verdict, detail in results:
        seen[path] = verdict
        if verdict in RULED and path in table:
            out.append((path, table[path][0], "%s (%s)" % (table[path][1], detail)))
        else:
            listed = known.get(path)
            out.append((path, verdict, "%s (%s)" % (listed[1], detail) if listed and verdict in RULED else detail))
            if verdict in RULED and not listed:
                was = "" if refused is None else "newly drawn: " if path in refused else "lost: "
                wrong.append("%s%s ends in %s, is not ruled and is not in the open list: %s" % (was, path, verdict, detail))
            elif verdict in RULED and listed[0] != verdict:
                wrong.append("%s ends in %s and is listed as %s: %s" % (path, verdict, listed[0], detail))
        now, was = None if path in table and not before(verdict) else before(out[-1][1]), (refused or {}).get(path)
        if refused is not None and now != was:
            if now:
                passed = not was and path not in table and path not in known
                wrong.append("%s%s is %s and is %s in refused.tsv: %s" % ("lost: " if passed else "", path, verdict, was or "not", detail))
            else:
                wrong.append("%sstale entry of refused.tsv: %s is listed as %s and is %s"
                             % ("now passes: " if verdict == "pass" else "", path, was, verdict))
    for test in sorted(refused or {}):
        if test not in seen and under(test, paths):
            wrong.append("stale entry of refused.tsv: %s was not found" % test)
    for test, (cause, _) in sorted(table.items()):
        if test in seen and seen[test] not in RULED:
            wrong.append("stale ruling: %s is ruled %s and is %s" % (test, cause, seen[test]))
        elif test not in seen and under(test, paths):
            wrong.append("stale ruling: %s is ruled %s and was not found" % (test, cause))
    ended = {path: verdict for path, verdict, _ in out}
    for test, (verdict, _) in sorted(known.items()):
        if test in ended and ended[test] not in RULED:
            wrong.append("%sstale entry of the open list: %s is listed as %s and is %s"
                         % ("now passes: " if ended[test] == "pass" else "", test, verdict, ended[test]))
        elif test not in ended and under(test, paths):
            wrong.append("stale entry of the open list: %s was not found" % test)
    return out, wrong


def is_crash_test(path):
    return "crashtests" in path.split("/")[:-1] or os.path.basename(path).split(".")[0].endswith("-crash")


def run_crash_test(args, path, tmp):
    """(path, `drawn` or the cause there is no picture, detail)."""
    out = os.path.join(tmp, re.sub(r"\W", "_", path)[-200:] + ".pam")
    cause, detail = render(args, os.path.join(args.root, path), out, False, classic(path, read(os.path.join(args.root, path))))
    if os.path.exists(out):
        os.unlink(out)
    return path, cause or "drawn", detail if cause else ""


def crash_tests(args):
    """Whether every crash test under the paths was drawn or refused by name; says which were not."""
    pages = [p for p in discover(args.root, args.paths) if is_crash_test(p)]
    if not pages:
        sys.exit("wpt: no crash test under %s" % " ".join(args.paths))
    with tempfile.TemporaryDirectory() as tmp:
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            results = list(pool.map(lambda p: run_crash_test(args, p, tmp), pages))
    for path, verdict, detail in results:
        if verdict != "drawn":
            print("wpt: %s: %s %s" % (path, verdict, detail))
    wrong = [path for path, verdict, _ in results if not (verdict == "drawn" or verdict.startswith("refused-"))]
    print("wpt: %d crash tests: %s" % (len(results), ", ".join("%d %s" % (n, v) for v, n in collections.Counter(r[1] for r in results).most_common())))
    return not wrong


def run_test(args, path, tmp):
    text = read(os.path.join(args.root, path))
    cause = not_runnable(path, text)
    if cause:
        return path, cause, ""
    stem = os.path.join(tmp, re.sub(r"\W", "_", path)[-200:])
    printed, bars = is_print(path), classic(path, text)
    cause, test = render(args, os.path.join(args.root, path), stem + ".test.pam", printed, bars)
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
        cause, picture = render(args, ref, "%s.%d.pam" % (stem, n), printed, bars)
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
import os, re, sys
text = open(sys.argv[3]).read()
end = re.search("<!-- end: (.*?) -->", text)
if end and end.group(1) == "crash":
    os.kill(os.getpid(), 11)
if end:
    sys.stderr.write(end.group(1) + "\n")
    sys.exit(2)
how = "print" if sys.argv[10:] == ["print"] and sys.argv[4:6] == ["480", "288"] else "bars" if sys.argv[8] == "chromium" else "screen"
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
    ("scrollbars.html", "bars: 80x60:ffffff+3,3:ff0000", "bars: 80x60:ffffff+3,3:ff0000",
     '<link rel="help" href="https://www.w3.org/TR/css-overflow-4/#classic-scrollbars">', "pass"),
    ("blank.html", "screen: 80x60:ffffff", "screen: 80x60:ffffff", "", "pass-blank"),
    ("onload.html", "screen: 80x60:ffffff+3,3:ff0000", "screen: 80x60:ffffff+3,3:ff0000", '<body onload="a()">', "script"),
    ("feature-checked.html", "screen: 80x60:ffffff+3,3:ff0000", "screen: 80x60:ffffff+3,3:ff0000",
     '<script src="/mathml/support/feature-detection.js"></script><script>MathMLFeatureDetection.ensure_for_match_reftest("has_mspace");MathMLFeatureDetection.ensure_for_match_reftest("has_mspace");</script>', "pass"),
    ("feature-missing.html", "screen: 80x60:ffffff+3,3:ff0000", "screen: 80x60:ffffff+3,3:ff0000",
     '<script src="/mathml/support/feature-detection.js"></script><script>MathMLFeatureDetection.ensure_for_match_reftest("has_menclose");</script>', "script"),
    ("feature-and-more.html", "screen: 80x60:ffffff+3,3:ff0000", "screen: 80x60:ffffff+3,3:ff0000",
     '<script src="/mathml/support/feature-detection.js"></script><script>MathMLFeatureDetection.ensure_for_match_reftest("has_mspace"); a();</script>', "script"),
    ("font-wait.html", "screen: 80x60:ffffff+3,3:ff0000", "screen: 80x60:ffffff+3,3:ff0000",
     '<html class="reftest-wait"><script src="/mathml/support/fonts.js"></script><script>window.addEventListener("load", () => { loadAllFonts().then(() => document.documentElement.classList.remove("reftest-wait")); });</script>', "pass"),
    ("font-wait-and-more.html", "screen: 80x60:ffffff+3,3:ff0000", "screen: 80x60:ffffff+3,3:ff0000",
     '<html class="reftest-wait"><script src="/mathml/support/fonts.js"></script><script>window.addEventListener("load", () => { loadAllFonts().then(a); });</script>', "script"),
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


# (page, how the renderer ends on it, the verdict)
CRASHES = [
    ("crashtests/drawn.html", "<!-- draw screen: 8x6:ffffff -->", "drawn"),
    ("crashtests/deep/dies.html", "<!-- end: crash -->", "crash"),
    ("crashtests/errs.html", "<!-- end: render: no such thing -->", "error"),
    ("crashtests/refused.html", "<!-- end: render: layout refuses column-count: (step 7) -->", "refused-layout"),
    ("named-crash.html", "<!-- draw screen: 8x6:ffffff -->", "drawn"),
    ("named-crash.tentative.html", "<!-- end: crash -->", "crash"),
]


# (page, verdict, whether it is ruled, the verdict it is listed as open with, the verdict it takes, whether it fails the run)
RULINGS = [
    ("d/passes.html", "pass", False, None, "pass", False),
    ("d/passes-ruled.html", "pass", True, None, "pass", True),
    ("d/passes-listed.html", "pass", False, "fail", "pass", True),
    ("d/passes-blank-listed.html", "pass-blank", False, "fail", "pass-blank", True),
    ("d/refused.html", "refused-layout", False, None, "refused-layout", False),
    ("d/refused-ruled.html", "refused-layout", True, None, "refused-layout", True),
    ("d/refused-listed.html", "refused-layout", False, "fail", "refused-layout", True),
    ("d/fails.html", "fail", False, None, "fail", True),
    ("d/fails-ruled.html", "fail", True, None, "cause", False),
    ("d/fails-listed.html", "fail", False, "fail", "fail", False),
    ("d/fails-both.html", "fail", True, "fail", "cause", True),
    ("d/timeout.html", "timeout", False, None, "timeout", True),
    ("d/errs.html", "error", False, None, "error", True),
    ("d/errs-ruled.html", "error", True, None, "cause", False),
    ("d/errs-listed.html", "error", False, "error", "error", False),
    ("d/errs-listed-as-fail.html", "error", False, "fail", "error", True),
    ("d/crashes.html", "crash", False, None, "crash", True),
    ("d/crashes-ruled.html", "crash", True, None, "cause", False),
    ("d/missing-ruled.html", None, True, None, None, True),
    ("d/missing-listed.html", None, False, "fail", None, True),
    ("elsewhere/not-run-ruled.html", None, True, None, None, False),
    ("elsewhere/not-run-listed.html", None, False, "fail", None, False),
]


# (verdict, what refused.tsv says, whether the open list has it, how each thing that fails the run begins)
LOSSES = [
    ("pass", None, False, []),
    ("pass", "refused", False, ["now passes: stale entry of refused.tsv"]),
    ("pass", None, True, ["now passes: stale entry of the open list"]),
    ("pass-blank", None, False, ["lost: "]),
    ("pass-blank", "pass-blank", False, []),
    ("pass-blank", "refused", False, ["d/a.html is pass-blank"]),
    ("fail", None, False, ["lost: "]),
    ("fail", "refused", False, ["newly drawn: ", "stale entry of refused.tsv"]),
    ("fail", None, True, []),
    ("refused-layout", None, False, ["lost: "]),
    ("refused-layout", "refused", False, []),
    ("refused-paint", "refused", False, []),
    ("refused-layout", None, True, ["d/a.html is refused-layout", "stale entry of the open list"]),
    ("script", None, False, []),
    (None, "refused", False, ["stale entry of refused.tsv"]),
]


# What a run found, over a list with d/open.html and a refused d/a.html
MIXED = [("d/a.html", "fail"), ("d/b.html", "fail"), ("d/c.html", "refused-paint"), ("d/open.html", "pass")]
# What --record is given, and by the tests named to it: the open list, refused.tsv and the lost tests it leaves out
RECORDED = {"d/now-errs.html": "error", "d/now-passes.html": "pass", "d/now-drawn.html": "fail", "d/now-right.html": "pass", "d/ruled.html": "text-fraction",
            "e/lost.html": "fail", "e/lost-refused.html": "refused-layout", "e/lost-blank.html": "pass-blank", "e/fine.html": "pass"}
_OPEN = {"d/kept.html": ["fail", "x"], "d/now-errs.html": ["error", "y"], "d/now-drawn.html": ["fail", "unsorted"]}
_REFUSED = {"d/kept-refused.html": ["refused"]}
_LOST = ["e/lost-blank.html", "e/lost-refused.html", "e/lost.html"]
RECORDINGS = [
    ([], _OPEN, _REFUSED, _LOST),
    (["e/lost.html"], dict(_OPEN, **{"e/lost.html": ["fail", "unsorted"]}), _REFUSED, _LOST[:2]),
    (["e"], dict(_OPEN, **{"e/lost.html": ["fail", "unsorted"]}),
     dict(_REFUSED, **{"e/lost-refused.html": ["refused"], "e/lost-blank.html": ["pass-blank"]}), []),
]


def ruling_failures():
    """What rule() gets wrong of RULINGS and LOSSES, each page alone."""
    failures = []
    for verdict, was, listed, want in LOSSES:
        _, wrong = rule(None, [("d/a.html", verdict, "")] if verdict else [], {}, ["d"], {"d/a.html": ("fail", "x")} if listed else {},
                        {"d/a.html": was} if was else {})
        if len(wrong) != len(want) or not all(why.startswith(w) for why, w in zip(wrong, want)):
            failures.append("%s, %s before: %s, not %s" % (verdict, was or ("listed" if listed else "passed"), wrong, want))
    _, wrong = rule(None, [(page, verdict, "") for page, verdict in MIXED], {}, ["d"], {"d/open.html": ("fail", "x")}, {"d/a.html": "refused"})
    if [(kind, len(group)) for kind, group in grouped(wrong)] != [("lost", 2), ("newly drawn", 1), ("now passes", 1), ("stale or changed", 1)]:
        failures.append("a run with several changes says %s" % wrong)
    for named, fails, others, lost in RECORDINGS:
        texts = recorded_as("# o\nd/kept.html\tfail\tx\nd/now-errs.html\tfail\ty\nd/now-passes.html\tfail\tz\n",
                            "# r\nd/kept-refused.html\trefused\nd/now-drawn.html\trefused\nd/now-right.html\trefused\n", {"d/ruled.html"},
                            RECORDED, named)
        if rows(texts[0]) != fails or rows(texts[1]) != others or [why.split(": ")[0] for why in texts[3]] != lost or not (
                texts[0].startswith("# o\n") and texts[1].startswith("# r\n")):
            failures.append("recording with %s named gives %s" % (named, texts))
    for page, verdict, ruled, listed, want, fails in RULINGS:
        results, wrong = rule(None, [(page, verdict, "")] if verdict else [], {page: ("cause", "why")} if ruled else {}, ["d"],
                              {page: (listed, "unsorted")} if listed else {})
        got = results[0][1] if results else None
        if got != want or bool(wrong) != fails:
            failures.append("%s: %s, %s, not %s, %s" % (page, got, wrong, want, "failing the run" if fails else "nothing wrong"))
    kept = pruned("# a comment\nd/a.html\tfail\tx\nd/b.html\tfail\ty\nd/c.html\tfail\tz\nd/d.html\terror\tz\n",
                  {"d/a.html": "pass", "d/b.html": "fail", "d/d.html": "wpt-wrong"})
    if kept != "# a comment\nd/b.html\tfail\ty\nd/c.html\tfail\tz\n":
        failures.append("pruning leaves %r" % kept)
    with tempfile.TemporaryDirectory() as tmp:
        os.mkdir(os.path.join(tmp, "d"))
        os.mkdir(os.path.join(tmp, "d", "e"))
        for name in ("a.html", "a.css", "e/b.html"):
            open(os.path.join(tmp, "d", name), "w").close()
        for path, want in (("d", ["d/a.html", "d/e/b.html"]), ("d/.", ["d/a.html"]), ("d/e", ["d/e/b.html"])):
            if list(discover(tmp, [path])) != want or [p for p in ("d/a.html", "d/e/b.html") if under(p, [path])] != want:
                failures.append("%s has not the pages %s" % (path, want))
    for names, left, want in ((["css/a/x.html", "css/b/x.html", "css/b/support/y.html", "css/c/n.css", "other/x.html"], ["css/b"], 0), (["css/a/x.html", "svg/b/x.svg"], [], 1),
                              (["css/a/x.html"], ["css/b"], 1), (["css/a/x.html"], ["css/a"], 1), (["css/a/x.html", "css/x.html"], ["css/."], 0),
                              (["css/x.html", "css/d/x.html"], ["css/."], 1)):
        if len(left_out_failures(names, ["css/a"], left)) != want:
            failures.append("%s with %s left out: not %d wrong" % (names, left, want))
    for text, want in (("a\t3\tto-add:x\tw\nb\t4\tto-add:y\tw\nc\t9\tout\tw\n", ("still to add: 7 reftests in 2 directories (y 4, x 3)", 0)), ("c\t9\tout\tw\n", (None, 0)),
                       ("a\t3\tto-add\tw\n", (None, 1)), ("a\t3\tto-add:x\n", (None, 1)), ("a\t3\tout\t\n", (None, 1))):
        said, bad = still_to_add(rows(text))
        if (said, len(bad)) != want:
            failures.append("of %r: %s, %s" % (text, said, bad))
    sets = read_sets(os.path.join(HERE, "DIRS"))
    names = [d for _, dirs in sets for d in dirs]
    if len(sets) < 2 or not all(dirs for _, dirs in sets) or len(set(names)) != len(names):
        failures.append("DIRS holds an empty set or a directory twice")
    return failures


KINDS = ("lost", "newly drawn", "now passes")  # how a thing that fails a run can begin, in the order they are said


def grouped(wrong):
    """[(kind, [what fails the run])] of the kinds there are, the others last under `stale or changed`."""
    groups = [(kind, [why for why in wrong if why.startswith(kind + ": ")]) for kind in KINDS]
    groups.append(("stale or changed", [why for why in wrong if not why.startswith(tuple(kind + ": " for kind in KINDS))]))
    return [group for group in groups if group[1]]


def pruned(text, ended):
    """The open list without the entries whose test ran and did not end as an open fail (`ended`, {test: verdict})."""
    return "".join(line + "\n" for line in text.splitlines()
                   if line.startswith("#") or ended.get(line.split("\t")[0], "fail") in RULED)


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
        for page, text, _ in CRASHES:
            os.makedirs(os.path.dirname(os.path.join(root, page)), exist_ok=True)
            with open(os.path.join(root, page), "w", encoding="utf-8") as handle:
                handle.write(text)
        found = sorted(os.path.normpath(p) for p in discover(root, ["."]) if is_crash_test(p))
        if found != sorted(page for page, *_ in CRASHES):
            failures.append("the crash tests found are %s" % found)
        for page, _, want in CRASHES:
            _, verdict, detail = run_crash_test(args, page, work)
            if verdict != want:
                failures.append("%s: %s (%s), not %s" % (page, verdict, detail, want))
    for why in failures:
        print("wpt self-test: %s" % why, file=sys.stderr)
    if failures:
        sys.exit("wpt self-test: FAILED (%d)" % len(failures))
    wrong = sum(1 for row in SELFTEST if not row[4].startswith("pass"))
    print("wpt self-test: %d wrong results of screens and pages found, %d right ones passed; %d results ruled; %d crash tests told apart"
          % (wrong, len(SELFTEST) - wrong, len(RULINGS) + len(LOSSES), len(CRASHES)))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--crashtests", action="store_true")
    parser.add_argument("--prune", metavar="RESULTS")
    parser.add_argument("--record", metavar="RESULTS")
    parser.add_argument("--lost", metavar="TEST", action="append", default=[])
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
    open_list, refused_list = os.path.join(HERE, "open.tsv"), os.path.join(HERE, "refused.tsv")
    if args.prune or args.record:
        ended = {p: v for v, p in (line.split("\t")[:2] for line in read(args.prune or args.record).splitlines())}
        old, lost = read(refused_list), []
        if args.record:
            listed, text, said, lost = recorded_as(read(open_list), old, read_triage(os.path.join(HERE, "triage.tsv")), ended, args.lost)
            with open(open_list, "w", encoding="utf-8") as handle:
                handle.write(listed)
            print("".join("wpt: %s\n" % why for why in said), end="")
        else:
            was, listed = read(open_list), pruned(read(open_list), ended)
            with open(open_list, "w", encoding="utf-8") as handle:
                handle.write(listed)
            print("wpt: %d entries taken out of the open list" % (len(was.splitlines()) - len(listed.splitlines())))
            text = "".join(line + "\n" for line in old.splitlines()
                           if line.startswith("#") or before(ended.get(line.split("\t")[0], "refused")))
        with open(refused_list, "w", encoding="utf-8") as handle:
            handle.write(text)
        print("wpt: refused.tsv has %d lines and had %d" % (len(text.splitlines()), len(old.splitlines())))
        for why in lost:
            print("wpt: lost and not written: %s" % why, file=sys.stderr)
        if lost:
            sys.exit("wpt: %d tests passed before: name each with --lost TEST to write it" % len(lost))
        return
    if not args.render or not args.fonts:
        parser.error("--render and --fonts are needed")
    args.root = os.path.abspath(args.root)
    want = read(os.path.join(HERE, "COMMIT")).strip()
    done = subprocess.run(["git", "-c", "safe.directory=*", "-C", args.root, "rev-parse", "HEAD"], capture_output=True, text=True)
    if done.stdout.strip() != want:
        sys.exit("wpt: %s is not a checkout of %s: run tools/wpt/fetch.sh" % (args.root, want))
    if args.crashtests:
        if not args.paths:
            parser.error("--crashtests needs a PATH")
        sys.exit(0 if crash_tests(args) else 1)
    sets = read_sets(os.path.join(HERE, "DIRS"))
    names = subprocess.run(["git", "-c", "safe.directory=*", "-C", args.root, "ls-tree", "-r", "-z", "--name-only", "HEAD"], capture_output=True, text=True,
                           check=True).stdout.split("\0")
    left = rows(read(os.path.join(HERE, "LEFT-OUT.tsv")))
    to_add, unnamed = still_to_add(left)
    unnamed += left_out_failures(names, [d for _, dirs in sets for d in dirs], list(left))
    paths = args.paths or [d for _, dirs in sets for d in dirs]
    tests = [p for p in discover(args.root, paths) if references(read(os.path.join(args.root, p)))]
    if not tests:
        sys.exit("wpt: no reftest under %s" % " ".join(paths))
    with tempfile.TemporaryDirectory() as tmp:
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            results = list(pool.map(lambda p: run_test(args, p, tmp), tests))
    results, wrong = rule(args, results, read_triage(os.path.join(HERE, "triage.tsv")), paths, read_open(open_list),
                          {test: verdict for test, (verdict, _) in read_triage(refused_list).items()})
    wrong += unnamed
    for _, group in grouped(wrong):
        for why in group:
            print("wpt: %s" % why, file=sys.stderr)
    if args.out:
        with open(args.out, "w", encoding="utf-8") as handle:
            handle.writelines("%s\t%s\t%s\n" % (r[1], r[0], r[2].replace("\t", " ")) for r in results)
    by_dir = collections.defaultdict(collections.Counter)
    for path, verdict, _ in results:
        by_dir["/".join(path.split("/")[:2])][verdict] += 1
    for directory, counts in sorted(by_dir.items()):
        n = sum(counts.values())
        print("wpt: %-24s %4d of %4d pass" % (directory, counts["pass"], n))
    for name, dirs in sets + [("elsewhere", None)]:
        some = [r for r in results if (under(r[0], dirs) if dirs else not under(r[0], [d for _, ds in sets for d in ds]))]
        if some:
            total = collections.Counter(r[1] for r in some)
            print("wpt: %s: %d of %d reftests pass (%.1f%%); %s" % (name, total["pass"], len(some), 100.0 * total["pass"] / len(some),
                  ", ".join("%d %s" % (v, k) for k, v in total.most_common() if k != "pass")))
    if to_add:
        print("wpt: %s" % to_add)
    if args.paths:
        print("wpt: PARTIAL run, only %s: not the score of the directories" % " ".join(args.paths))
    if wrong:
        print("wpt: %d things fail the run: %s" % (len(wrong), ", ".join("%d %s" % (len(group), kind) for kind, group in grouped(wrong))))
        sys.exit(1)


if __name__ == "__main__":
    main()
