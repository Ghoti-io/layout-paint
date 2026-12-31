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
"""The pixel gate's checker (documentation/design.md, section 11).

Usage:
  check.py check    --compare COMPARE [--fonts DIR]            the corpus, its recordings, its pins, its tolerances and
                                                                its rulings, read as a whole; nothing is skipped
  check.py selftest --compare COMPARE                           each comparator class given its planted wrong pictures
  check.py score    --compare COMPARE --render RENDER --fonts DIR [CASE...]
                                                                render every case (or the named ones) and compare it
  check.py measure  --compare COMPARE [--write]                 the browsers' own differences, which TOLERANCE cites
  check.py released --render RENDER --fonts DIR [--root WPT]    printed documents, drawn alike with finished pages held and let go

`check` reads the committed recordings and never starts a browser. A recording that is missing, a case that moved
since it was recorded, a recording that is one uniform color (unless the case declares it), a viewport of the wrong
size, a ruling for a case the browsers do not split, a split with no ruling, and a nonzero tolerance with no evidence
are each a failure. `score` counts every case: a case the renderer refuses by name cannot pass.
"""

import argparse
import fnmatch
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import pixcase  # noqa: E402
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tools", "specs"))
import sections  # noqa: E402  (the pinned-text resolver the rulings and the cases are read through)

CASES = os.path.join(HERE, "cases")
PENDING = os.path.join(HERE, "PENDING")
RECORDED = os.path.join(HERE, "recorded")
PINS = os.path.join(HERE, "PINS")
TOLERANCE = os.path.join(HERE, "TOLERANCE")
RULINGS = os.path.join(HERE, "rulings.tsv")
MEASURED = os.path.join(HERE, "MEASURED.tsv")
FONTS_TABLE = os.path.join(ROOT, "tools", "fonts", "FONTS")
CLASSES = ("EXACT", "ENVELOPE", "FILTER", "BLUR", "TEXTINK", "SPLIT", "ANALYTIC")
RULING_CLASSES = ("EXACT", "ENVELOPE", "FILTER", "BLUR", "TEXTINK", "ANALYTIC")
# `both`: ours is held to the range of the two recordings (a case the browsers split and neither of which is more right).
REFERENCES = ("chromium", "firefox", "both", "text", "none")


class Failure(Exception):
    pass


def run_compare(compare, *args):
    """(verdict, fields, text) of one comparator call; an ERROR verdict is a failure of the gate itself."""
    done = subprocess.run([compare] + [str(a) for a in args], capture_output=True, text=True, timeout=120)
    line = done.stdout.strip().splitlines()[-1] if done.stdout.strip() else ""
    verdict = line.split(" ", 1)[0] if line else "ERROR"
    fields = dict(f.split("=", 1) for f in line.split(" ")[1:] if "=" in f)
    if verdict == "ERROR" or done.returncode not in (0, 1) or verdict not in ("PASS", "FAIL"):
        raise Failure("compare %s: %s %s" % (" ".join(str(a) for a in args), line or "no output", done.stderr.strip()))
    return verdict, fields, line


# ---- the tolerances, rulings and measurements -------------------------------------------------------------------

def read_tolerance(path=None):
    """{class: (delta, ppm, evidence)}: EXACT, ENVELOPE, MUTUAL (the largest disagreement of the two browsers that
    still makes a case ENVELOPE) and TEXTINK (ink levels, coverage mass per mille)."""
    rows = {}
    path = path or TOLERANCE
    try:
        with open(path, encoding="utf-8") as handle:
            lines = handle.read().split("\n")
    except OSError as error:
        raise Failure("%s: %s" % (path, error))
    for number, line in enumerate(lines, 1):
        if not line or line.startswith("#"):
            continue
        parts = line.split("\t")
        if len(parts) != 4 or parts[0] not in ("EXACT", "ENVELOPE", "FILTER", "BLUR", "MUTUAL", "TEXTINK") or parts[0] in rows or \
                not parts[1].isdigit() or not parts[2].isdigit():
            raise Failure("%s:%d: not a tolerance row (class, delta, ppm, evidence; each class once): %r" % (path, number, line))
        rows[parts[0]] = (int(parts[1]), int(parts[2]), parts[3])
    for need in ("EXACT", "ENVELOPE", "FILTER", "BLUR", "MUTUAL", "TEXTINK"):
        if need not in rows:
            raise Failure("%s: no %s row" % (path, need))
    if rows["EXACT"][:2] != (0, 0):
        raise Failure("%s: EXACT is 0 and 0" % path)
    for name, (delta, ppm, evidence) in rows.items():
        # TEXTINK's two numbers are an ink threshold and a mass, which are never zero: its evidence is always owed.
        if (delta or ppm or name == "TEXTINK") and (evidence == "-" or not os.path.exists(os.path.join(HERE, evidence.split("#")[0]))):
            raise Failure("%s: %s is not zero and cites no evidence that exists (%r)" % (path, name, evidence))
    return rows


def read_rulings(path=None):
    rows = []
    path = path or RULINGS
    with open(path, encoding="utf-8") as handle:
        for number, line in enumerate(handle, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) != 5 or not parts[0] or parts[1] not in REFERENCES or parts[2] not in RULING_CLASSES or \
                    not parts[3] or not parts[4]:
                raise Failure("%s:%d: a ruling is case, reference (%s), class (%s), evidence, reason" %
                              (os.path.basename(path), number, "|".join(REFERENCES), "|".join(RULING_CLASSES)))
            rows.append({"pattern": parts[0], "reference": parts[1], "class": parts[2], "evidence": parts[3],
                         "reason": parts[4], "line": number})
    return rows


def ruling_for(rulings, name):
    exact = [r for r in rulings if r["pattern"] == name]
    if exact:
        return exact[0]
    for r in rulings:
        if r["pattern"].endswith("*") and name.startswith(r["pattern"][:-1]):
            return r
    return None


# ---- reading the corpus ---------------------------------------------------------------------------------------

def recording(engine, name):
    return os.path.join(RECORDED, engine, name + ".png")


def load_everything():
    cases = pixcase.read_cases(CASES)
    pins = pixcase.read_pins(PINS)
    manifest = {(r[0], r[1]): r for r in pixcase.read_manifest(os.path.join(RECORDED, "MANIFEST.tsv"))}
    return cases, pins, manifest


def check_citations(cases, drafts):
    problems = []
    for name, case in sorted(cases.items()):
        for cite in case["spec"]:
            found = sections.citations(cite)
            if not found:
                problems.append("%s: the spec \"%s\" cites no pinned draft and section" % (name, cite))
            for draft, section, problem in found:
                if problem is not None:
                    problems.append("%s: %s" % (name, problem))
                elif draft is None or not drafts.known(draft) or draft == "design.md":
                    problems.append("%s: %s is not a pinned text" % (name, draft))
                elif drafts.resolve(draft, section) is None:
                    problems.append("%s: %s §%s is not a section of the pinned %s" % (name, draft, section, draft))
    return problems


def classify(compare, name, case, rulings, tolerance, problems):
    """The class of a case from its two recordings, and the picture ours follows ('chromium', 'firefox', or both)."""
    engines = pixcase.engines_of(case)
    ruling = ruling_for(rulings, name)
    if case["oracle"] == "analytic":
        if not case["reference"]:
            problems.append("%s: an analytic case names its reference (<meta name=\"reference\">)" % name)
            return "ANALYTIC", None
        try:
            ref_case = pixcase.read_case(os.path.join(CASES, case["reference"] + ".html"))
        except pixcase.PixCaseError as error:
            problems.append("%s: its reference: %s" % (name, error))
            return "ANALYTIC", None
        if ref_case["oracle"] == "analytic" or not pixcase.engines_of(ref_case):
            problems.append("%s: its reference %s is compared with no recording" % (name, case["reference"]))
            return "ANALYTIC", None
        # The reference is a page of the same picture; the class is the ruling's, or EXACT.
        return (ruling["class"] if ruling is not None and ruling["class"] != "ANALYTIC" else "EXACT"), "ref:" + case["reference"]
    if len(engines) == 1:
        return "EXACT" if ruling is None else ruling["class"], engines[0] if ruling is None or ruling["reference"] in ("text", "none") else ruling["reference"]
    a, b = recording("chromium", name), recording("firefox", name)
    verdict, fields, _ = run_compare(compare, "distance", a, b)
    differ, total = int(fields["differ"]), int(fields["total"])
    if differ == 0:
        if ruling is not None and ruling["class"] == "FILTER":
            # The browsers agree to the bit, and our resampling filter is not theirs: the picture is held to FILTER's delta.
            return "FILTER", "both"
        if ruling is not None and ruling["class"] == "BLUR":
            # The browsers agree to the bit, and the scene's blur is the same three-box rule rounded differently (PROBES.md section 14):
            # the picture is held to BLUR's delta.
            return "BLUR", "both"
        if ruling is not None and ruling["class"] == "ENVELOPE":
            # The browsers agree to the bit, and our rounding of a composite is not theirs (a group's alpha is rounded to
            # nearest by the scene and truncated by both browsers, PROBES.md section 13): the picture is held to ENVELOPE's delta.
            return "ENVELOPE", "both"
        if ruling is not None and ruling["class"] == "TEXTINK":
            # The browsers agree to the bit, and our rasterizer's anti-aliasing of a slanted edge is not theirs (PROBES.md section
            # 14): the picture is held to TEXTINK, which sees where the ink is and how much, not the level of an edge pixel.
            return "TEXTINK", "both"
        if ruling is not None and ruling["pattern"] == name:
            problems.append("%s: rulings.tsv:%d rules a case the browsers do not split" % (name, ruling["line"]))
        return "EXACT", "both"
    if ruling is not None:
        # A ruling is a decision made on purpose, and holds whatever tolerance would have let the pair pass. Its class is
        # the one our picture is held to against the picture it follows (a family of dots and dashes, whose marks agree
        # and whose pixels cannot, is TEXTINK); a ruling that names none of the three leaves the case SPLIT.
        return (ruling["class"] if ruling["class"] in ("EXACT", "ENVELOPE", "FILTER", "BLUR", "TEXTINK") else "SPLIT"), ruling["reference"]
    delta, ppm, _ = tolerance["MUTUAL"]
    # The two browsers are within MUTUAL when no more than ppm of the pixels differ by more than delta in a channel.
    v, _, _ = run_compare(compare, "envelope", delta, ppm, a, b, b)
    if v == "PASS":
        return "ENVELOPE", "both"
    ink, mass, _ = tolerance["TEXTINK"]
    v, _, _ = run_compare(compare, "textink", ink, mass, a, b)
    if v == "PASS":
        return "TEXTINK", "both"
    if ruling is None:
        problems.append("%s: the browsers differ (max %s, %d of %d pixels) beyond ENVELOPE and TEXTINK and rulings.tsv has no "
                        "row for it" % (name, fields["max"], differ, total))
        return "SPLIT", None
    return "SPLIT", ruling["reference"] if ruling["reference"] in ("chromium", "firefox") else ruling["reference"]


def measure(compare, cases):
    """The measured table: per case recorded by both browsers, how far apart they are."""
    out = ["# What the two recorded browsers differ by, per case recorded by both: the largest channel difference, the pixels",
           "# that differ, the pixel count, and the smallest coverage mass (per mille) at which  finds the",
           "# two pictures the same marks (- when they are not at any mass up to 1000, or the pictures are identical).",
           "# TOLERANCE cites this file; `check.py check` fails when it is not what `check.py measure --write` makes.",
           "# case\tmax\tdiffer\ttotal\ttextink_mass_permille"]
    for name in sorted(cases):
        if pixcase.engines_of(cases[name]) != list(pixcase.ENGINES):
            continue
        a, b = recording("chromium", name), recording("firefox", name)
        _, f, _ = run_compare(compare, "distance", a, b)
        mass = "-"
        if int(f["differ"]):
            lo, hi = 0, 1000
            if run_compare(compare, "textink", 32, hi, a, b)[0] == "PASS":
                while lo < hi:
                    mid = (lo + hi) // 2
                    if run_compare(compare, "textink", 32, mid, a, b)[0] == "PASS":
                        hi = mid
                    else:
                        lo = mid + 1
                mass = str(lo)
        else:
            mass = "0"
        out.append("%s\t%s\t%s\t%s\t%s" % (name, f["max"], f["differ"], f["total"], mass))
    return "\n".join(out) + "\n"


def check_all(compare, fonts_dir):
    """(problems, summary) of the whole corpus as it stands in the module's paths."""
    problems = []
    cases, pins, manifest = load_everything()
    tolerance = read_tolerance()
    rulings = read_rulings()
    pins_sha = pixcase.sha256_file(PINS)

    # The fonts: the pins and the table agree, and the files in the fonts directory are the pinned ones.
    table = {}
    with open(FONTS_TABLE, encoding="utf-8") as handle:
        for line in handle:
            if line.startswith("#") or not line.strip():
                continue
            parts = line.rstrip("\n").split("\t")
            table[parts[0]] = parts[2]
    for fname, digest in pins["font"].items():
        if fname not in table or table[fname] != digest:
            problems.append("PINS pins %s as %s, and tools/fonts/FONTS says %s" % (fname, digest, table.get(fname)))
        if fonts_dir:
            path = os.path.join(fonts_dir, fname)
            if not os.path.exists(path) or pixcase.sha256_file(path) != digest:
                problems.append("%s is missing or does not hash as pinned: run tools/fonts/fetch.sh" % path)

    # Every font a case names is a pinned family.
    families = set(pins["family"].values()) | {"serif", "sans-serif", "monospace", "cursive", "fantasy", "system-ui",
                                              "inherit", "initial"}
    for name, case in sorted(cases.items()):
        for m in re.finditer(r"font-family\s*:\s*([^;}\"]+)|font\s*:[^;}\"]*?[0-9a-z%]\s*/?\s*[0-9a-z.%]*\s+([A-Za-z][A-Za-z0-9 ,-]*)[;}\"]",
                             case["text"]):
            for fam in (m.group(1) or m.group(2) or "").split(","):
                fam = fam.strip().strip("'\"")
                if fam and fam not in families and fam not in ("normal", "bold", "italic"):
                    problems.append("%s: names the family %s, which is not pinned (tools/fonts/FONTS)" % (name, fam))

    # Citations: every case's spec and every ruling's reason resolve in the pinned text.
    count = 0
    try:
        drafts = sections.Drafts()
        problems += check_citations(cases, drafts)
        count, bad = sections.check_rulings(RULINGS, drafts)
        problems += bad
        _, selffail = sections.selftest(drafts)
        problems += ["sections self-test: %s" % f for f in selffail]
    except sections.SectionError as error:
        problems.append(str(error))

    # The recordings.
    tally = {}
    for name, case in sorted(cases.items()):
        for engine in pixcase.engines_of(case):
            row = manifest.get((engine, name))
            png = recording(engine, name)
            if row is None or not os.path.exists(png):
                problems.append("%s: no %s recording (record.py makes it)" % (name, engine))
                continue
            if row[2] != case["sha256"]:
                problems.append("%s: the case moved since its %s recording was made" % (name, engine))
            if row[4] != pins_sha:
                problems.append("%s: its %s recording was made with other PINS" % (name, engine))
            if pixcase.sha256_file(png) != row[3]:
                problems.append("%s: the %s recording is not the one the manifest names" % (name, engine))
            w, h = (round(case["viewport"][0] * case["dpr"]), round(case["viewport"][1] * case["dpr"]))
            _, f, _ = run_compare(compare, "size", png)
            if (int(f["width"]), int(f["height"])) != (w, h):
                problems.append("%s: the %s recording is %sx%s, the case's viewport is %dx%d" % (name, engine, f["width"], f["height"], w, h))
            verdict, _, _ = run_compare(compare, "blank", png)
            if verdict == "PASS" and not case["blank"]:
                problems.append("%s: the %s recording is one uniform color and the case does not declare pixel-blank" % (name, engine))
            if verdict == "FAIL" and case["blank"]:
                problems.append("%s: declares pixel-blank and the %s recording is not" % (name, engine))
    for (engine, name) in manifest:
        if name not in cases or engine not in pixcase.engines_of(cases[name]):
            problems.append("%s: a %s recording of a case that is not compared with it" % (name, engine))
    for engine in pixcase.ENGINES:
        d = os.path.join(RECORDED, engine)
        for entry in sorted(os.listdir(d)) if os.path.isdir(d) else []:
            if (engine, entry[:-4]) not in manifest:
                problems.append("recorded/%s/%s is in no manifest row" % (engine, entry))

    # The classes.
    for name, case in sorted(cases.items()):
        cls, _ = classify(compare, name, case, rulings, tolerance, problems)
        tally[cls] = tally.get(cls, 0) + 1
    for r in rulings:
        if not r["pattern"].endswith("*") and r["pattern"] not in cases:
            problems.append("rulings.tsv:%d rules %s, which is not a case" % (r["line"], r["pattern"]))

    # The evidence: MEASURED.tsv is what the recordings make.
    want = measure(compare, cases)
    if not os.path.exists(MEASURED) or open(MEASURED, encoding="utf-8").read() != want:
        problems.append("MEASURED.tsv is not what the recordings make: run check.py measure --write")

    summary = ("%d cases (%s), %d recordings, %d rulings (%d citations); every recording is the one its manifest "
               "row names, is the case's size and is not blank" % (len(cases), ", ".join("%d %s" % (v, k) for k, v in sorted(tally.items())),
                                                                   len(manifest), len(rulings), count))
    return problems, summary


def command_check(args):
    problems, summary = check_all(args.compare, args.fonts)
    for p in problems:
        print("check-pixels: %s" % p, file=sys.stderr)
    if problems:
        print("check-pixels: FAILED: %d problem(s)" % len(problems), file=sys.stderr)
        return 1
    print("check-pixels: %s" % summary)
    return 0


# ---- the self-test: each class refuses its planted pictures --------------------------------------------------------

def read_png_rgb(path):
    """A PNG's pixels as (w, h, bytearray of RGB), 8 bit, not interlaced: stdlib only, for making planted pictures."""
    import zlib
    with open(path, "rb") as handle:
        data = handle.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise Failure("%s: not a PNG" % path)
    at, idat, header = 8, b"", None
    while at < len(data):
        n = int.from_bytes(data[at:at + 4], "big")
        kind = data[at + 4:at + 8]
        body = data[at + 8:at + 8 + n]
        at += 12 + n
        if kind == b"IHDR":
            header = (int.from_bytes(body[0:4], "big"), int.from_bytes(body[4:8], "big"), body[8], body[9], body[12])
        elif kind == b"IDAT":
            idat += body
    w, h, depth, ctype, interlace = header
    if depth != 8 or ctype not in (2, 6) or interlace:
        raise Failure("%s: the self-test reads 8-bit RGB or RGBA, not interlaced" % path)
    bpp = 3 if ctype == 2 else 4
    raw = zlib.decompress(idat)
    stride = w * bpp
    out = bytearray(w * h * 3)
    prev = bytearray(stride)
    pos = 0
    for y in range(h):
        f = raw[pos]
        line = bytearray(raw[pos + 1:pos + 1 + stride])
        pos += 1 + stride
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + ((a + b) >> 1)) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        for x in range(w):
            al = line[x * 4 + 3] if bpp == 4 else 255
            for k in range(3):
                out[(y * w + x) * 3 + k] = (line[x * bpp + k] * al + 255 * (255 - al) + 127) // 255
        prev = line
    return w, h, out


def write_pam(path, w, h, rgb):
    with open(path, "wb") as handle:
        handle.write(b"P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n" % (w, h))
        px = bytearray(w * h * 4)
        for i in range(w * h):
            px[i * 4:i * 4 + 3] = rgb[i * 3:i * 3 + 3]
            px[i * 4 + 3] = 255
        handle.write(px)


def shift(w, h, rgb, dx, dy):
    """A subpixel shift right by dx and down by dy (each under 1), by linear interpolation; the edge repeats."""
    out = bytearray(rgb)
    for y in range(h):
        for x in range(w):
            for k in range(3):
                v = 0.0
                for (ox, wx) in ((0, 1 - dx), (1, dx)):
                    for (oy, wy) in ((0, 1 - dy), (1, dy)):
                        if wx * wy:
                            sx, sy = max(x - ox, 0), max(y - oy, 0)
                            v += wx * wy * rgb[(sy * w + sx) * 3 + k]
                out[(y * w + x) * 3 + k] = int(v + 0.5)
    return w, h, out


def shift_whole(w, h, rgb, dx, dy):
    out = bytearray(rgb)
    for y in range(h):
        for x in range(w):
            sx, sy = min(max(x - dx, 0), w - 1), min(max(y - dy, 0), h - 1)
            out[(y * w + x) * 3:(y * w + x) * 3 + 3] = rgb[(sy * w + sx) * 3:(sy * w + sx) * 3 + 3]
    return w, h, out


def fade(w, h, rgb, share):
    return w, h, bytearray(int(v * (1 - share) + 255 * share + 0.5) for v in rgb)


def hue(w, h, rgb, degrees=60):
    import math
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    m = [[.213 + c * .787 - s * .213, .715 - c * .715 - s * .715, .072 - c * .072 + s * .928],
         [.213 - c * .213 + s * .143, .715 + c * .285 + s * .140, .072 - c * .072 - s * .283],
         [.213 - c * .213 - s * .787, .715 - c * .715 + s * .715, .072 + c * .928 + s * .072]]
    out = bytearray(rgb)
    for i in range(w * h):
        r, g, b = rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]
        for k in range(3):
            out[i * 3 + k] = min(255, max(0, int(m[k][0] * r + m[k][1] * g + m[k][2] * b + 0.5)))
    return w, h, out


def grow(w, h, rgb):
    """The ink grown by one pixel to the right and down (a clip or a border one pixel too wide)."""
    bg = rgb[0:3]
    out = bytearray(rgb)
    for y in range(h):
        for x in range(w):
            if rgb[(y * w + x) * 3:(y * w + x) * 3 + 3] == bg:
                for (ox, oy) in ((1, 0), (0, 1)):
                    sx, sy = x - ox, y - oy
                    if sx >= 0 and sy >= 0 and rgb[(sy * w + sx) * 3:(sy * w + sx) * 3 + 3] != bg:
                        out[(y * w + x) * 3:(y * w + x) * 3 + 3] = rgb[(sy * w + sx) * 3:(sy * w + sx) * 3 + 3]
    return w, h, out


def transpose(w, h, rgb):
    out = bytearray(len(rgb))
    for y in range(h):
        for x in range(w):
            out[(x * h + y) * 3:(x * h + y) * 3 + 3] = rgb[(y * w + x) * 3:(y * w + x) * 3 + 3]
    return h, w, out


def blank(w, h, rgb):
    return w, h, bytearray(b"\xff" * len(rgb))


def smaller(w, h, rgb):
    out = bytearray()
    for y in range(h - 1):
        out += rgb[y * w * 3:(y * w + w - 1) * 3]
    return w - 1, h - 1, out


def changed(a, b):
    """The largest channel change, and the share of pixels changed, between two same-size pictures (a, b = (w, h, rgb))."""
    if a[:2] != b[:2]:
        return 255, 1.0
    mx, n = 0, 0
    for i in range(a[0] * a[1]):
        d = max(abs(a[2][i * 3 + k] - b[2][i * 3 + k]) for k in range(3))
        mx = max(mx, d)
        n += d > 0
    return mx, n / (a[0] * a[1])


def check_plants(compare):
    """Plant a defect in a scratch copy of the corpus and require check_all to name it; the clean copy must pass."""
    import shutil
    global CASES, RECORDED, PINS, TOLERANCE, RULINGS, MEASURED
    saved = (CASES, RECORDED, PINS, TOLERANCE, RULINGS, MEASURED)
    failures = []
    with tempfile.TemporaryDirectory() as tmp:
        def fresh():
            d = tempfile.mkdtemp(dir=tmp)
            shutil.copytree(saved[0], os.path.join(d, "cases"))
            shutil.copytree(saved[1], os.path.join(d, "recorded"))
            # A case names its pictures as ../images/NAME relative to its own directory.
            shutil.copytree(os.path.join(os.path.dirname(saved[0]), "images"), os.path.join(d, "images"))
            for name in ("PINS", "PINS.fonts", "TOLERANCE", "rulings.tsv", "MEASURED.tsv"):
                shutil.copy(os.path.join(HERE, name), os.path.join(d, name))
            return d

        def point(d):
            global CASES, RECORDED, PINS, TOLERANCE, RULINGS, MEASURED
            CASES, RECORDED = os.path.join(d, "cases"), os.path.join(d, "recorded")
            PINS, TOLERANCE, RULINGS, MEASURED = (os.path.join(d, n) for n in ("PINS", "TOLERANCE", "rulings.tsv", "MEASURED.tsv"))

        def rewrite_manifest(d, edit):
            path = os.path.join(d, "recorded", "MANIFEST.tsv")
            rows = [r for r in pixcase.read_manifest(path)]
            pixcase.write_manifest(path, edit(rows))

        plants = []

        def moved(d):
            with open(os.path.join(d, "cases", "box-solid.html"), "a", encoding="utf-8") as h:
                h.write("<!-- moved -->\n")
        plants.append(("a case that moved since it was recorded", moved, "box-solid: the case moved"))

        def missing_row(d):
            rewrite_manifest(d, lambda rows: [r for r in rows if not (r[0] == "firefox" and r[1] == "box-solid")])
        plants.append(("a recording with no manifest row", missing_row, "box-solid: no firefox recording"))

        def swapped(d):
            shutil.copy(os.path.join(d, "recorded", "chromium", "text-ahem.png"), os.path.join(d, "recorded", "chromium", "box-solid.png"))
        plants.append(("a recording that is not the one the manifest names", swapped, "box-solid: the chromium recording is not the one"))

        def blank_recording(d):
            # The comparator reads PAM as well as PNG, so a uniform picture is made as a PNG by hand (stored blocks).
            import zlib, struct
            w = h = 200
            raw = b"".join(b"\x00" + b"\xff\xff\xff" * w for _ in range(h))
            def chunk(kind, body):
                return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xffffffff)
            png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")
            path = os.path.join(d, "recorded", "chromium", "box-solid.png")
            with open(path, "wb") as handle:
                handle.write(png)
            digest = pixcase.sha256_bytes(png)
            rewrite_manifest(d, lambda rows: [r[:3] + (digest,) + r[4:] if (r[0], r[1]) == ("chromium", "box-solid") else r for r in rows])
        plants.append(("a blank recording the manifest vouches for", blank_recording, "box-solid: the chromium recording is one uniform color"))

        def wrong_size(d):
            path = os.path.join(d, "cases", "box-solid.html")
            text = open(path, encoding="utf-8").read().replace("<title>", "<meta name=\"pixel-viewport\" content=\"100 100\">\n<title>", 1)
            open(path, "w", encoding="utf-8").write(text)
            digest = pixcase.sha256_bytes(text.encode("utf-8"))
            rewrite_manifest(d, lambda rows: [(r[0], r[1], digest) + r[3:] if r[1] == "box-solid" else r for r in rows])
        plants.append(("a recording that is not the case's size", wrong_size, "box-solid: the chromium recording is 200x200, the case's viewport is 100x100"))

        def ruled(d):
            with open(os.path.join(d, "rulings.tsv"), "a", encoding="utf-8") as h:
                h.write("box-solid\tchromium\tEXACT\tPROBES.md §2\tcss-backgrounds-3 §background-repeat: not a split\n")
        plants.append(("a ruling for a case the browsers do not split", ruled, "rules a case the browsers do not split"))

        def unpinned(d):
            path = os.path.join(d, "cases", "box-solid.html")
            text = open(path, encoding="utf-8").read().replace("</style>", "body { font-family: Arial; }\n</style>", 1)
            open(path, "w", encoding="utf-8").write(text)
            digest = pixcase.sha256_bytes(text.encode("utf-8"))
            rewrite_manifest(d, lambda rows: [(r[0], r[1], digest) + r[3:] if r[1] == "box-solid" else r for r in rows])
        plants.append(("a case that names a family that is not pinned", unpinned, "names the family Arial"))

        def stale_evidence(d):
            with open(os.path.join(d, "MEASURED.tsv"), "a", encoding="utf-8") as h:
                h.write("invented\t1\t1\t1\t1\n")
        plants.append(("a measured table that is not what the recordings make", stale_evidence, "MEASURED.tsv is not what the recordings make"))

        def bad_cite(d):
            path = os.path.join(d, "cases", "box-solid.html")
            text = open(path, encoding="utf-8").read().replace('content="css-backgrounds-3 #the-background-color"', 'content="css-backgrounds-3 #no-such-section"', 1)
            open(path, "w", encoding="utf-8").write(text)
            digest = pixcase.sha256_bytes(text.encode("utf-8"))
            rewrite_manifest(d, lambda rows: [(r[0], r[1], digest) + r[3:] if r[1] == "box-solid" else r for r in rows])
        plants.append(("a case citing a section the pinned text lacks", bad_cite, "is not a section of the pinned css-backgrounds-3"))

        try:
            clean = fresh()
            point(clean)
            problems, _ = check_all(compare, None)
            if problems:
                failures.append("the clean scratch corpus was refused: %s" % problems[:2])
            for label, plant, needle in plants:
                d = fresh()
                point(d)
                try:
                    plant(d)
                except Failure:
                    pass
                problems, _ = check_all(compare, None)
                if not any(needle in p for p in problems):
                    failures.append("planted %s: not reported (wanted %r; got %s)" % (label, needle, problems[:3]))
        finally:
            CASES, RECORDED, PINS, TOLERANCE, RULINGS, MEASURED = saved
    return failures


def command_selftest(args):
    compare = args.compare
    tolerance = read_tolerance()
    failures = []
    refused_report = []
    with tempfile.TemporaryDirectory() as tmp:
        def pam(name, picture):
            path = os.path.join(tmp, name + ".pam")
            write_pam(path, *picture)
            return path

        def expect(label, got, want, line=""):
            if got != want:
                failures.append("%s: %s, wanted %s %s" % (label, got, want, line))

        # The pictures planted over: sharp edges (a bordered box), flat Ahem text, and anti-aliased Lato text.
        sources = {"box": "box-border-1px", "ahem": "text-ahem", "lato": "text-lato"}
        for label, case in sources.items():
            png = recording("chromium", case)
            w, h, rgb = read_png_rgb(png)
            base = (w, h, rgb)
            clean = pam(label + "-clean", base)
            planted = {
                "shift 0.1 px": shift(w, h, rgb, 0.1, 0), "shift 0.25 px": shift(w, h, rgb, 0.25, 0),
                "shift 0.5 px": shift(w, h, rgb, 0.5, 0), "shift 1 px": shift_whole(w, h, rgb, 1, 0),
                "shift 2 px": shift_whole(w, h, rgb, 2, 0),
                "fade 1%": fade(w, h, rgb, 0.01), "fade 2%": fade(w, h, rgb, 0.02), "fade 50%": fade(w, h, rgb, 0.5),
                "hue rotation": hue(w, h, rgb), "ink grown one pixel": grow(w, h, rgb), "transposed": transpose(w, h, rgb),
                "blank": blank(w, h, rgb), "wrong size": smaller(w, h, rgb),
            }
            # --- EXACT: the clean picture passes, every planted one that changed a pixel is refused.
            expect("%s/EXACT control" % label, run_compare(compare, "exact", clean, png)[0], "PASS")
            for pname, pic in planted.items():
                mx, share = changed(base, pic)
                if mx == 0:
                    continue
                expect("%s/EXACT %s" % (label, pname), run_compare(compare, "exact", pam("p", pic), png)[0], "FAIL")
            # --- ENVELOPE: the two references are the recording itself; a picture is refused when it leaves the
            # tolerance (more than ppm of the pixels more than delta from it). Smaller defects are reported.
            for tclass in ("ENVELOPE", "FILTER", "BLUR"):
                delta, ppm, _ = tolerance[tclass]
                expect("%s/%s control" % (label, tclass), run_compare(compare, "envelope", delta, ppm, clean, png, png)[0], "PASS")
                for pname, pic in planted.items():
                    mx, share = changed(base, pic)
                    required = mx > delta + 1 and share * 1e6 > ppm
                    verdict = run_compare(compare, "envelope", delta, ppm, pam("p", pic), png, png)[0]
                    if pname in ("transposed", "wrong size") and mx == 0:
                        continue
                    if required:
                        expect("%s/%s %s" % (label, tclass, pname), verdict, "FAIL")
                    elif verdict == "PASS" and mx:
                        refused_report.append("%s/%s accepts %s (changed %d levels in %.4f of pixels, inside delta %d)" % (label, tclass, pname, mx, share, delta))
        # --- TEXTINK on the real face: the clean picture passes; what moves a mark or removes its ink is refused.
        w, h, rgb = read_png_rgb(recording("chromium", "text-lato"))
        base = (w, h, rgb)
        png = recording("chromium", "text-lato")
        ink, mass, _ = tolerance["TEXTINK"]
        expect("lato/TEXTINK control", run_compare(compare, "textink", ink, mass, pam("c", base), png)[0], "PASS")
        expect("lato/TEXTINK against the other browser", run_compare(compare, "textink", ink, mass, recording("firefox", "text-lato"), png)[0], "PASS")
        required = {"shift 2 px": shift_whole(w, h, rgb, 2, 0), "shift 2 px down": shift_whole(w, h, rgb, 0, 2),
                    "fade 50%": fade(w, h, rgb, 0.5), "blank": blank(w, h, rgb), "transposed": transpose(w, h, rgb),
                    "wrong size": smaller(w, h, rgb), "ink grown one pixel": grow(w, h, rgb)}
        for pname, pic in required.items():
            expect("lato/TEXTINK %s" % pname, run_compare(compare, "textink", ink, mass, pam("p", pic), png)[0], "FAIL")
        for pname, pic in {"shift 0.25 px": shift(w, h, rgb, 0.25, 0), "fade 1%": fade(w, h, rgb, 0.01), "fade 2%": fade(w, h, rgb, 0.02)}.items():
            if run_compare(compare, "textink", ink, mass, pam("p", pic), png)[0] == "PASS":
                refused_report.append("lato/TEXTINK accepts %s (inside the class's tolerance, as designed)" % pname)
        # --- near, the comparison of the mixed pages, with the figures it is used with there.
        near = ("near", 1, 64, 12, 25)
        expect("lato/near control", run_compare(compare, *near, pam("c", base), png)[0], "PASS")
        expect("lato/near a quarter of a pixel", run_compare(compare, *near, pam("p", shift(w, h, rgb, 0.25, 0)), png)[0], "PASS")
        for pname, pic in required.items():
            expect("lato/near %s" % pname, run_compare(compare, *near, pam("p", pic), png)[0], "FAIL")
        # Small marks (the dots of an ellipsis, three pixels wide) a quarter of a pixel along are the same marks; two pixels are not, nor
        # is a tenth of the ink gone.
        dots = recording("chromium", "text-overflow-marks")
        dw, dh, drgb = read_png_rgb(dots)
        expect("dots/TEXTINK shift 0.25 px", run_compare(compare, "textink", ink, mass, pam("p", (dw, dh, shift(dw, dh, drgb, 0.25, 0)[2])), dots)[0], "PASS")
        for pname, pic in {"shift 2 px": shift_whole(dw, dh, drgb, 2, 0), "fade 10%": fade(dw, dh, drgb, 0.1)}.items():
            expect("dots/TEXTINK %s" % pname, run_compare(compare, "textink", ink, mass, pam("p", pic), dots)[0], "FAIL")
        # --- blank and size are comparators of their own.
        expect("blank/uniform", run_compare(compare, "blank", pam("b", blank(w, h, rgb)))[0], "PASS")
        expect("blank/not uniform", run_compare(compare, "blank", png)[0], "FAIL")
        expect("size/a different size fails exact", run_compare(compare, "exact", pam("s", smaller(w, h, rgb)), png)[0], "FAIL")
        # --- the gate's own error paths: an unreadable file and an unknown command are errors, never a pass.
        try:
            run_compare(compare, "exact", os.path.join(tmp, "missing.png"), png)
            failures.append("compare accepted a file that does not exist")
        except Failure:
            pass
        # --- the tolerance reader refuses what it should.
        for label, text in {"a nonzero ENVELOPE with no evidence": "EXACT\t0\t0\t-\nENVELOPE\t4\t100\t-\nMUTUAL\t0\t0\t-\nTEXTINK\t32\t50\tMEASURED.tsv\n",
                            "an EXACT that is not zero": "EXACT\t1\t0\t-\nENVELOPE\t0\t0\t-\nMUTUAL\t0\t0\t-\nTEXTINK\t32\t50\tMEASURED.tsv\n",
                            "a missing TEXTINK row": "EXACT\t0\t0\t-\nENVELOPE\t0\t0\t-\nMUTUAL\t0\t0\t-\n",
                            "a TEXTINK with no evidence": "EXACT\t0\t0\t-\nENVELOPE\t0\t0\t-\nMUTUAL\t0\t0\t-\nTEXTINK\t32\t50\t-\n",
                            "evidence that is not a file": "EXACT\t0\t0\t-\nENVELOPE\t0\t0\t-\nMUTUAL\t0\t0\t-\nTEXTINK\t32\t50\tnothing.tsv\n"}.items():
            path = os.path.join(tmp, "TOLERANCE")
            with open(path, "w", encoding="utf-8") as handle:
                handle.write(text)
            try:
                read_tolerance(path)
                failures.append("the tolerance reader accepted %s" % label)
            except Failure:
                pass
        # --- the classifier: a split with no ruling is a problem, a ruling for a non-split case is one too.
        cases, _, _ = load_everything()
        tol = read_tolerance()
        problems = []
        a_case = cases["text-lato"]
        # No row for it, the TEXTINK tolerance at 0 mass: the case is a split with no ruling.
        strict = dict(tol)
        strict["TEXTINK"] = (32, 0, tol["TEXTINK"][2])
        classify(compare, "text-lato", a_case, [], strict, problems)
        if not any("has no row for it" in p for p in problems):
            failures.append("a split with no ruling was not reported")
        problems = []
        classify(compare, "box-solid", cases["box-solid"], [{"pattern": "box-solid", "reference": "chromium", "class": "EXACT",
                                                              "evidence": "x", "reason": "y", "line": 1}], tol, problems)
        if not any("do not split" in p for p in problems):
            failures.append("a ruling for a case that is not split was not reported")
    failures += check_plants(compare)
    for line in refused_report:
        print("check-pixels: reported, not required: %s" % line)
    if failures:
        for f in failures:
            print("check-pixels selftest: %s" % f, file=sys.stderr)
        return 1
    print("check-pixels selftest: every class refused its planted pictures (shifts, fades, a hue rotation, a grown edge, a "
          "transposition, a blank, a wrong size) and accepted its control; the tolerance reader and the classifier refused "
          "their planted defects")
    return 0


# ---- the score -----------------------------------------------------------------------------------------------

def scrollbar_engine(case):
    """The platform whose scrollbar thickness the render lays out with: the engine a case is recorded in; an analytic case
    (whose reference is boxes) has Chromium's, the thicker of the two, so that its scrollbars have a size."""
    if case["oracle"] in pixcase.ENGINES:
        return case["oracle"]
    return "chromium" if case["oracle"] == "analytic" else "none"


def command_score(args):
    cases, pins, manifest = load_everything()
    tolerance = read_tolerance()
    rulings = read_rulings()
    names = args.cases or sorted(cases)
    results = {"PASS": 0, "FAIL": 0, "REFUSED": 0, "ERROR": 0, "PENDING": 0}
    lines = []
    problems = []
    pending = pixcase.read_pending(PENDING, cases)
    if args.no_pending and pending:
        problems.append("%d cases are still pending (%s)" % (len(pending), ", ".join(sorted(pending)[:4])))
    hashes = {}
    with tempfile.TemporaryDirectory() as tmp:
        for name in names:
            if name not in cases:
                raise Failure("%s is not a case" % name)
            case = cases[name]
            cls, ref = classify(args.compare, name, case, rulings, tolerance, problems)
            out = os.path.join(tmp, name + ".pam")
            done = subprocess.run([args.render, FONTS_TABLE, args.fonts, os.path.join(CASES, name + ".html"),
                                   str(case["viewport"][0]), str(case["viewport"][1]), repr(case["dpr"]), out,
                                   scrollbar_engine(case), case["target"]],
                                  capture_output=True, text=True, timeout=300)
            for line in done.stdout.splitlines():
                if line.startswith("hashes "):
                    hashes[name] = tuple(line.split()[1:3])
            if name in pending and done.returncode == 3:
                owners = {l.split("(owner ")[-1].rstrip(")") for l in done.stderr.splitlines() if l.startswith("refused: ") for l in l[len("refused: "):].split("; ")}
                if pending[name] in owners:
                    results["PENDING"] += 1
                    lines.append("PENDING %s [%s] waits for %s" % (name, cls, pending[name]))
                    continue
                results["FAIL"] += 1
                lines.append("FAIL    %s [%s] is pending on %s but the renderer refuses it for %s" % (name, cls, pending[name], sorted(owners)))
                continue
            if name in pending:
                results["FAIL"] += 1
                lines.append("FAIL    %s [%s] is listed in PENDING for %s but renders now (exit %d): remove the row" % (name, cls, pending[name], done.returncode))
                continue
            if done.returncode == 3:
                results["REFUSED"] += 1
                lines.append("REFUSED %s [%s] %s" % (name, cls, "; ".join(l[len("refused: "):] for l in done.stderr.splitlines() if l.startswith("refused: "))))
                continue
            if done.returncode != 0 or not os.path.exists(out):
                results["ERROR"] += 1
                lines.append("ERROR   %s [%s] render exit %d: %s" % (name, cls, done.returncode, done.stderr.strip()[-200:]))
                continue
            if not case["blank"] and run_compare(args.compare, "blank", out)[0] == "PASS":
                results["FAIL"] += 1
                lines.append("FAIL    %s [%s] our picture is one uniform color (the blank-page guard)" % (name, cls))
                continue
            pics = [recording(e, name) for e in pixcase.engines_of(case)] if ref in ("both", "chromium", "firefox") or ref is None else []
            if ref in ("chromium", "firefox"):
                pics = [recording(ref, name)]
            if ref and ref.startswith("ref:"):
                pics = [recording(e, ref[4:]) for e in pixcase.engines_of(cases[ref[4:]])]
            if not pics:
                results["ERROR"] += 1
                lines.append("ERROR   %s [%s] no picture to compare with" % (name, cls))
                continue
            if cls == "EXACT":
                verdict = all(run_compare(args.compare, "exact", out, p)[0] == "PASS" for p in pics)
            elif cls in ("ENVELOPE", "FILTER", "BLUR", "SPLIT"):
                d, p_, _ = tolerance["FILTER" if cls == "FILTER" else "BLUR" if cls == "BLUR" else "ENVELOPE"]
                verdict = run_compare(args.compare, "envelope", d, p_, out, pics[0], pics[-1])[0] == "PASS"
            elif cls == "TEXTINK":
                ink, mass, _ = tolerance["TEXTINK"]
                verdict = all(run_compare(args.compare, "textink", ink, mass, out, p)[0] == "PASS" for p in pics)
            else:
                verdict = False
            results["PASS" if verdict else "FAIL"] += 1
            lines.append("%s %s [%s]" % ("PASS   " if verdict else "FAIL   ", name, cls))
    for l in lines:
        print(l)
    if args.write_goldens:
        write_goldens(hashes)
    elif args.goldens:
        golden_selftest(hashes)
        golden = read_goldens()
        if args.cases: # named cases are held to their own rows
            golden = {n: v for n, v in golden.items() if n in names}
        problems += golden_differences(golden, hashes)
    for p in problems:
        print("pixel-score: %s" % p, file=sys.stderr)
    print("pixel-score: %d cases: %d pass, %d fail, %d refused, %d error, %d pending" % (len(names), results["PASS"], results["FAIL"], results["REFUSED"], results["ERROR"], results["PENDING"]))
    return 0 if len(names) == results["PASS"] + results["PENDING"] and not problems else 1


GOLDENS = os.path.join(HERE, "GOLDENS.tsv")
GOLDENS_HEADER = ("# The determinism goldens: per case, the content hash of the painter's list and the hash of shape-cpu's pixels. The same\n"
                  "# on every host; `check.py score --write-goldens` makes it, after a change that is meant to move them.\n"
                  "# case\tlist\tpixels\n")


def read_goldens():
    rows = {}
    with open(GOLDENS, encoding="utf-8") as handle:
        for line in handle:
            if line.startswith("#") or not line.strip():
                continue
            fields = line.rstrip("\n").split("\t")
            if len(fields) != 3 or fields[0] in rows:
                raise Failure("GOLDENS.tsv: not case, list, pixels, or a case twice: %r" % line)
            rows[fields[0]] = (fields[1], fields[2])
    return rows


def write_goldens(hashes):
    with open(GOLDENS, "w", encoding="utf-8") as handle:
        handle.write(GOLDENS_HEADER + "".join("%s\t%s\t%s\n" % (n, h[0], h[1]) for n, h in sorted(hashes.items())))


def golden_differences(golden, ours):
    """Every way the two tables differ, as sentences: a moved list, moved pixels, a case on one side only."""
    out = []
    for name in sorted(set(golden) | set(ours)):
        if name not in ours:
            out.append("golden %s: the case was not rendered" % name)
        elif name not in golden:
            out.append("golden %s: no golden row (--write-goldens)" % name)
        else:
            for k, what in enumerate(("list", "pixels")):
                if golden[name][k] != ours[name][k]:
                    out.append("golden %s: the %s moved from %s to %s" % (name, what, golden[name][k], ours[name][k]))
    return out


def golden_selftest(ours):
    """The comparison, seen to fail on each planted difference and to pass on its control."""
    if not ours:
        raise Failure("goldens: no case gave a hash")
    name = sorted(ours)[0]
    one = {name: ours[name]}
    planted = [{name: ("0" * 16, one[name][1])}, {name: (one[name][0], "0" * 16)}, {}, dict(one, extra=("0", "0"))]
    if golden_differences(one, one) or not all(golden_differences(p, one) for p in planted):
        raise Failure("goldens: the comparison cannot tell a planted difference from the control")


REFUSE = os.path.join(HERE, "refuse")
REFUSES = re.compile(r'<meta name="refuses" content="([a-z0-9()-]+) ([0-9][0-9A-Za-z.]*)">')


def refusal_verdict(wanted, code, stderr):
    """Why a render of a page that must be refused (or must not) is wrong; None when it is right. `wanted` is [(property,
    owner)]: every one must be named as `property (owner N)` on a `refused:` line and the exit status be 3; none means the
    page is drawn in full (status 0, nothing refused)."""
    named = set()
    for line in stderr.splitlines():
        if line.startswith("refused: "):
            for part in line[len("refused: "):].split("; "):
                m = re.fullmatch(r"(\S+) \(owner ([0-9][0-9A-Za-z.]*)\)", part.strip())
                if m:
                    named.add((m.group(1), m.group(2)))
    if not wanted:
        return None if code == 0 and not named else "drawn in full was expected, got exit %d and %s" % (code, sorted(named))
    if code != 3:
        return "a refusal was expected, got exit %d" % code
    missing = [w for w in wanted if w not in named]
    return "did not refuse %s (refused %s)" % (missing, sorted(named)) if missing else None


def command_refusals(args):
    """The pages in tools/pixels/refuse are each refused for what their <meta name="refuses"> names, with its owner, and
    the control page is drawn. The verdict is itself seen to fail on a wrong owner, a wrong property and a wrong status."""
    names = sorted(f[:-5] for f in os.listdir(REFUSE) if f.endswith(".html"))
    failures = []
    if not names:
        raise Failure("%s holds no page" % REFUSE)
    first = None
    with tempfile.TemporaryDirectory() as tmp:
        for name in names:
            path = os.path.join(REFUSE, name + ".html")
            with open(path, encoding="utf-8") as handle:
                wanted = [(m.group(1), m.group(2)) for m in REFUSES.finditer(handle.read())]
            done = subprocess.run([args.render, FONTS_TABLE, args.fonts, path, "200", "200", "1", os.path.join(tmp, name + ".pam")],
                                  capture_output=True, text=True, timeout=300)
            why = refusal_verdict(wanted, done.returncode, done.stderr)
            if why:
                failures.append("%s: %s" % (name, why))
            if wanted and first is None:
                first = (name, wanted, done.returncode, done.stderr)
    if first:
        name, wanted, code, err = first
        planted = {"a wrong owner": [(wanted[0][0], "9.9")], "a wrong property": [("no-such-property", wanted[0][1])]}
        for what, w in planted.items():
            if refusal_verdict(w, code, err) is None:
                failures.append("the verdict accepted %s" % what)
        if refusal_verdict(wanted, 0, err) is None:
            failures.append("the verdict accepted a render that was not refused")
        if refusal_verdict([], code, err) is None:
            failures.append("the verdict accepted a refused render as drawn in full")
    if failures:
        raise Failure("; ".join(failures))
    print("check-refusals: %d pages are each refused for what they name, with its owner (and the control is drawn); the verdict "
          "refused a wrong owner, a wrong property and a wrong status" % len(names))
    return 0


PRINT = os.path.join(HERE, "print")


def command_printed(args):
    """Each page in tools/pixels/print that is no NAME-ref.html is printed as its NAME-ref.html is, page by page and pixel by pixel, on
    two pages at the least. No browser is asked: a reference is made of whole boxes that each page cuts. The comparison is itself
    seen to fail on another page's reference and on a page left out."""
    names = sorted(f[:-5] for f in os.listdir(PRINT) if f.endswith(".html") and not f.endswith("-ref.html"))
    failures = []
    made = {}
    if len(names) < 2:
        raise Failure("%s holds no two pages to compare" % PRINT)

    def differs(ours, wanted):
        for i in range(max(len(ours), len(wanted))):
            if ours[i:i + 1] != wanted[i:i + 1]:
                return i + 1
        return 0

    with tempfile.TemporaryDirectory() as tmp:
        for which in [n + s for n in names for s in ("", "-ref")]:
            out = os.path.join(tmp, which + ".pam")
            done = subprocess.run([args.render, FONTS_TABLE, args.fonts, os.path.join(PRINT, which + ".html"), "200", "100", "1", out,
                                   "none", "none", "print"], capture_output=True, text=True, timeout=300)
            if done.returncode:
                failures.append("%s: exit %d: %s" % (which, done.returncode, done.stderr.strip()[-200:]))
                continue
            with open(out, "rb") as handle:
                made[which] = handle.read().split(b"P7\n")[1:]
    if not failures:
        for name in names:
            ours, wanted = made[name], made[name + "-ref"]
            if len(wanted) < 2 or len(set(wanted)) != len(wanted):
                failures.append("%s-ref: two pages or more, no two alike, were expected; there are %d" % (name, len(wanted)))
            elif differs(ours, wanted):
                failures.append("%s: page %d is not the reference's (%d pages, %d there)" % (name, differs(ours, wanted), len(ours), len(wanted)))
        first = made[names[0] + "-ref"]
        if not differs(first[:-1], first) or not differs(made[names[-1] + "-ref"], first):
            failures.append("the comparison accepted a page left out, or another page")
    if failures:
        raise Failure("; ".join(failures))
    print("check-printed: %d pages are printed as their references are; the comparison refused another page and a page left out" % len(names))
    return 0


PAGED = os.path.join(HERE, "paged")


def command_released(args):
    """A document printed with its finished pages let go (GLAYPAINT_RELEASE_PAGES), or drawn in bands within a budget
    (GLAYPAINT_DRAW_BUDGET), gives the pictures it gives with every page held and drawn whole, to the byte: the pages of tools/pixels/paged, the printed pages of tools/pixels/print and the printed cases; with --root, every print
    reftest of the web-platform-tests checkout there and its references instead, as wpt.py prints them. The painter is seen to refuse a
    second pass whose page is another, and one that lacks a page that another needs."""

    def draw(path, size, released, tmp, env, budget=None):
        out = os.path.join(tmp, "released" if released else "held")
        if os.path.exists(out):
            os.remove(out)
        env = dict(env, GLAYPAINT_RELEASE_PAGES=released) if released else env
        env = dict(env, GLAYPAINT_DRAW_BUDGET=budget) if budget else env
        done = subprocess.run([args.render, FONTS_TABLE, args.fonts, path] + size + ["1", out, "none", "none", "print"], env=env,
                              capture_output=True, text=True, timeout=300)
        data = b""
        if os.path.exists(out):
            with open(out, "rb") as handle:
                data = handle.read()
        return done.returncode, done.stderr, data

    env = dict(os.environ)
    env.pop("GLAYPAINT_RELEASE_PAGES", None)
    env.pop("GLAYPAINT_DRAW_BUDGET", None)
    banded = 0
    documents = []
    if args.root:
        env.update(GLAYPAINT_WPT_ROOT=args.root, GLAYPAINT_HYPHEN_DIR=os.path.join(ROOT, "third_party", "hyphen"))
        for where, _, files in os.walk(args.root):
            for name in files:
                path = os.path.join(where, name)
                rel = os.path.relpath(path, args.root)
                if rel.startswith("css" + os.sep) and re.search(r"\.(x?html?|xht|svg)$", name) and re.search(r"-print(-ref)?\.[^/]*$|(^|/)print/", rel):
                    documents.append((path, ["480", "288"]))
    else:
        for folder in (PAGED, PRINT):
            documents += [(os.path.join(folder, f), ["300", "200"]) for f in os.listdir(folder) if f.endswith(".html")]
        for name in os.listdir(CASES):
            path = os.path.join(CASES, name)
            if name.endswith(".html"):
                with open(path, encoding="utf-8") as handle:
                    if '<meta name="pixel-print"' in handle.read():
                        documents.append((path, ["480", "288"]))
    failures, pages, several, undrawn = [], 0, 0, 0
    with tempfile.TemporaryDirectory() as tmp:
        for path, size in sorted(documents):
            held = draw(path, size, None, tmp, env)
            released = draw(path, size, "1", tmp, env)
            if held[0] != 0:
                undrawn += 1
                if released[0] == 0:
                    failures.append("%s: drawn only with pages let go" % path)
            elif released[0] != 0:
                failures.append("%s: with pages let go, exit %d: %s" % (path, released[0], released[1].strip()[-200:]))
            elif released[2] != held[2]:
                failures.append("%s: the pictures differ with pages let go" % path)
            else:
                count = held[2].count(b"P7\n")
                pages += count
                several += count > 1
            # Drawn in bands within a budget (GLAYPAINT_DRAW_BUDGET), with pages held and let go by turns: the same pictures again.
            if held[0] == 0:
                drawn = draw(path, size, "1" if banded % 2 else None, tmp, env, "1500000")
                if drawn[0] != 0:
                    failures.append("%s: in bands, exit %d: %s" % (path, drawn[0], drawn[1].strip()[-200:]))
                elif drawn[2] != held[2]:
                    failures.append("%s: the pictures differ drawn in bands" % path)
                banded += re.search(r"drawn in bands: (?!1\b)\d", drawn[1]) is not None
        if not args.root:
            for plant, said in (("other", "is not as the first pass laid it out"), ("without", "cannot be painted without page")):
                code, errors, _ = draw(os.path.join(PAGED, "reaching.html"), ["300", "200"], plant, tmp, env)
                if code == 0 or said not in errors:
                    failures.append("the planted '%s' was not refused: exit %d: %s" % (plant, code, errors.strip()[-200:]))
            if undrawn:
                failures.append("%d documents are not drawn at all" % undrawn)
    if not banded:
        failures.append("no document was drawn in bands")
    if not several:
        failures.append("no document of more than one page was compared")
    if failures:
        for f in failures:
            print("check-released: %s" % f, file=sys.stderr)
        raise Failure("%d failure(s)" % len(failures))
    print("check-released: %d documents, %d of more than one page, %d pages, alike with pages held and let go, %d also in bands; "
          "%d drawn neither way" % (len(documents), several, pages, banded, undrawn))
    return 0


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("check", "selftest", "score", "measure"):
        p = sub.add_parser(name)
        p.add_argument("--compare", required=True)
        if name in ("check", "score"):
            p.add_argument("--fonts", default=None)
        if name == "score":
            p.add_argument("--render", required=True)
            p.add_argument("--no-pending", action="store_true", help="the exit gate: a case still waiting on a slice fails")
            p.add_argument("cases", nargs="*")
            p.add_argument("--goldens", action="store_true", help="also hold every case's list and pixel hashes to GOLDENS.tsv")
            p.add_argument("--write-goldens", action="store_true", help="write GOLDENS.tsv from this run")
        if name == "measure":
            p.add_argument("--write", action="store_true")
    for name in ("refusals", "printed"):
        p = sub.add_parser(name)
        p.add_argument("--render", required=True)
        p.add_argument("--fonts", required=True)
    p = sub.add_parser("released")
    p.add_argument("--render", required=True)
    p.add_argument("--fonts", required=True)
    p.add_argument("--root", default=None)
    args = parser.parse_args(argv[1:])
    try:
        if args.command == "refusals":
            return command_refusals(args)
        if args.command == "printed":
            return command_printed(args)
        if args.command == "released":
            return command_released(args)
        if args.command == "check":
            return command_check(args)
        if args.command == "selftest":
            return command_selftest(args)
        if args.command == "score":
            if not args.fonts:
                raise Failure("score needs --fonts")
            return command_score(args)
        text = measure(args.compare, pixcase.read_cases(CASES))
        if args.write:
            with open(MEASURED, "w", encoding="utf-8") as handle:
                handle.write(text)
        else:
            sys.stdout.write(text)
        return 0
    except (Failure, pixcase.PixCaseError) as error:
        print("check-pixels: %s" % error, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
