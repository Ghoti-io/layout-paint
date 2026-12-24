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
"""Pages that mix features, drawn by us and by both pinned browsers, and what is left when a page that differs is made as small as it goes.

    mixed.py page screen|print SEED                                   write the HTML of a generated page
    mixed.py pairs [--seeds A-B]                                      fail unless the pages of these seeds hold every pair of features
    mixed.py run TOOLS --out DIR [--seeds A-B] [--mode M] [--without KNOB,...] [DOCUMENT...]
                                                                      compare pages, and write what differs to DIR/reports.jsonl
    mixed.py shrink TOOLS --out DIR                                   make each report of DIR as small as it goes, and group them

    mixed.py record TOOLS [NAME...]                                   record the browsers' pictures of the kept pages (KEPT.tsv), or of these
    mixed.py check TOOLS                                              the gate of `make test`: generator, pairs, shrinker, kept pages, plants

TOOLS: --render PROGRAM --compare PROGRAM --fonts DIR [--answers PROGRAM --answers-fonts TABLE DIR] (layout's own corpus program and the fonts
it is run with; without it no rectangles are compared).

A page is right when it equals one of the browsers: every rectangle of an element with an id within BOX px, and every picture within
NEAR (compare.c, `near`). When it equals neither as a whole, each part of the body is compared by itself, from its own corner, and is right
when it equals one of them; so are the pages of a print. What is left is reported, with the answers of both browsers. What a browser
does not have (parts.LACKS) is cut from the page for it, and ours is drawn again with the same cut. Chromium prints a document that is wider
than its pages smaller, by 1/64 px too, and says nothing of it: such a page is right when it equals Firefox, and else counted as `shrunk`,
which is no report. Neither is a page that is refused by name.
"""
import argparse
import base64
import collections
import concurrent.futures
import hashlib
import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "pixels")]
import images  # noqa: E402
import parts  # noqa: E402
import pixcase  # noqa: E402
import record  # noqa: E402

FONTS_TABLE = os.path.join(HERE, "..", "fonts", "FONTS")
BOX = (0.1, 0.0003)  # px, and of the length: Firefox rounds each advance of a glyph to 1/60 px
MATH = re.compile(r"-m$")  # formulas: Chromium spaces an operator in a script to less than its font size gives, up to 0.1 px each side
INLINE = re.compile(r"-[oe]$")  # inline boxes, by their ids: where their pieces end, and their height, are each browser's own
SVG = re.compile(r'<svg( id="[^"]*")? width="(\d+)" height="(\d+)".*?</svg>', re.S)
PRINTED = 2  # pixels of a printed picture to a CSS px (render.c, `print2`): the page is laid out at the ratio 1, as browsers do
# Device pixels, levels, pixels in a million of the page that may be off, and per mille of full ink in a square of 32 pixels.
NEAR = {"screen": (1, 64, 30, 25), "print": (2, 96, 5, 40)}
REFUSED = re.compile(r"\brefuse[sd]\b")  # what is not built yet is refused by name, and is no difference
NO_REPORT = ("shrunk", "refused", "browser-error")
PAIR_SEEDS = (0, 2999)
KEPT, RECORDED = os.path.join(HERE, "KEPT.tsv"), os.path.join(HERE, "recorded")
ALL_EQUAL = "screen-25"  # the kept page that is the same here and in both browsers
# Kept page, kind of a part, knob: a renderer that ignores the knob there must be seen.
PLANTS = (
    ("print-41", "text", "letter-padding"),
    ("screen-42", "grid", "box-shadow"),
    ("screen-28", "flex", "text-shadow"),
    ("screen-34", "shape", "shape-outside"),
    ("screen-57", "inline", "span-background"),
    ("screen-74", "table", "clip-path"),
    ("print-33", "columns", "margin"),
    ("print-61", "svg", "svg-stroke"),
    ("print-66", "margin-box", "border-radius"),
)
# Kept page, a text of its HTML and what is put in its place for ours: figures of another form and of nearly the same width.
FORM = ("print-19", 'counter(page) " of " counter(pages)', 'counter(page) " of " counter(pages);font-variant:oldstyle-nums', "a renderer with figures of another form")


class MixedError(Exception):
    pass


# ---- the three that draw -----------------------------------------------------------------------------------------

def pam_split(data):
    """The pictures of a file of PAM pictures, one after the other."""
    out, at = [], 0
    while at < len(data):
        end = data.index(b"ENDHDR\n", at) + 7
        size = {k: int(v) for k, v in re.findall(rb"(WIDTH|HEIGHT) (\d+)", data[at:end])}
        end += size[b"WIDTH"] * size[b"HEIGHT"] * 4
        out.append(data[at:end])
        at = end
    return out


class Ours:
    def __init__(self, args, tmp):
        self.args, self.tmp = args, tmp

    def __call__(self, name, item):
        """{"pictures": [path], "boxes": {id: [rect]} or None}, or {"error": why}."""
        page = os.path.join(self.tmp, name + ".html")
        out = os.path.join(self.tmp, name + ".ours.pam")
        with open(page, "w", encoding="utf-8") as handle:
            handle.write(item["html"])
        w, h, dpr = item["view"][0], item["view"][1], item["dpr"]
        argv = [self.args.render, FONTS_TABLE, self.args.fonts, page, str(w), str(h), "%g" % dpr, out, "none", "none"]
        limit = 60 if item.get("tree") else 300  # a document can be a book
        try:
            done = subprocess.run(argv + (["print2"] if item["mode"] == "print" else []), capture_output=True, text=True, errors="replace", timeout=limit)
        except subprocess.TimeoutExpired:
            return {"error": "render: no end in 60 s"}
        if done.returncode != 0:
            return {"error": "render: exit %d: %s" % (done.returncode, " | ".join(done.stderr.strip().splitlines()[-3:])[:300])}
        with open(out, "rb") as handle:
            pictures = pam_split(handle.read())
        os.unlink(out)
        answer = {"pictures": write_pictures(self.tmp, name + ".ours", pictures), "boxes": None}
        if self.args.answers and item["mode"] == "screen" and item.get("tree"):  # it knows no family of several faces, as documents have
            answer["boxes"] = self.boxes(name, item)
            if isinstance(answer["boxes"], str):
                return {"error": answer["boxes"]}
        return answer

    def boxes(self, name, item):
        directory = os.path.join(self.tmp, name + ".answers")
        os.makedirs(directory, exist_ok=True)
        ids = re.findall(r'<[a-z][^>]* id="([^"]+)"', item["html"])
        # The corpus program has no SVG content; an image of the same size is the same box.
        html = SVG.sub(lambda m: '<img%s width="%s" height="%s" src="/images/mixed.svg">' % (m.group(1) or "", m.group(2), m.group(3)), item["html"])
        html = re.sub(r"(#[\w-]+) svg\{", r"\1 img{", html)
        with open(os.path.join(directory, "mixed.svg"), "w", encoding="utf-8") as handle:
            handle.write('<svg xmlns="http://www.w3.org/2000/svg" width="160" height="90" viewBox="0 0 160 90"></svg>')
        with open(os.path.join(directory, "page.html"), "w", encoding="utf-8") as handle:
            handle.write(html.replace("<title>", '<meta name="fragments" content="%s">\n<title>' % " ".join(ids), 1))
        done = subprocess.run([self.args.answers, "--ratio", "%g" % item["dpr"]] + self.args.answers_fonts +
                              [directory, directory, str(item["view"][0]), str(item["view"][1]), "chromium=15,11"],
                              capture_output=True, text=True, errors="replace", timeout=60)
        lines = done.stdout.splitlines()
        if done.returncode != 0 or len(lines) != 2:
            return "answers: exit %d: %s" % (done.returncode, done.stderr.strip()[-300:])
        said = json.loads(lines[1])
        if "refused" in said:
            return "answers: refused: %s" % json.dumps(said["refused"])[:200]
        unit = json.loads(lines[0][1:])["unit"]
        found = said["fragments"] if "fragments" in said else said["chromium"]["fragments"]
        return {ident: [[v / unit for v in r] for r in rects] for ident, rects in found}


def write_pictures(tmp, stem, pictures, suffix="pam"):
    out = []
    for i, data in enumerate(pictures):
        out.append(os.path.join(tmp, "%s.%d.%s" % (stem, i + 1, suffix)))
        with open(out[-1], "wb") as handle:
            handle.write(data)
    return out


class Browsers:
    def __init__(self, args, tmp):
        self.tmp, self.fonts = tmp, os.path.abspath(args.fonts)
        self.pins = pixcase.read_pins(os.path.join(HERE, "..", "pixels", "PINS"))
        self.image = record.image_to_run(self.pins)
        self.pdf = pdf_pins()

    def __call__(self, engine, items):
        """{name: answer} as Ours gives them, for {name: item}, each group of pages of one ratio in one session."""
        directory = tempfile.mkdtemp(prefix=engine + ".", dir=self.tmp)
        os.chmod(directory, 0o755)
        out = {}
        for name, item in items.items():
            with open(os.path.join(directory, name + ".html"), "w", encoding="utf-8") as handle:
                handle.write(item["html"])
        pictures = os.path.join(HERE, "..", "pixels", "images")
        with open(os.path.join(HERE, "unhinted.conf"), "rb") as conf, open(os.path.join(directory, "unhinted.conf"), "wb") as handle:
            handle.write(conf.read())
        sessions = collections.defaultdict(list)
        for name, item in items.items():
            sessions[item["dpr"] if item["mode"] == "screen" else 1, "<math" in item["html"]].append(name)
        for (ratio, unhinted), names in sorted(sessions.items()):
            # A token of a formula is as tall as its ink as it is drawn, hinted or not; here it is drawn unhinted (design.md section 23).
            pins = dict(self.pins, env={e: dict(v, FONTCONFIG_FILE="/pages/unhinted.conf") for e, v in self.pins["env"].items()}) if unhinted else self.pins
            wanted = [{"case": n, "viewport": items[n]["view"], "dpr": ratio, "print": items[n]["mode"] == "print",
                       "boxes": items[n]["mode"] == "screen", "supports": items[n].get("supports")} for n in names]
            for a in record.ask(engine, self.image, pins, self.fonts, os.path.abspath(pictures), wanted, 1, ratio,
                                directory=directory, families=parts.JOINED):
                out[a["case"]] = a
        remove(directory)
        printed = [{"case": n, "pdf": a["pdf"], "dpr": PRINTED * items[n]["dpr"]} for n, a in out.items() if "pdf" in a]
        if printed:
            self.draw(engine, printed, out)
        for name, a in out.items():
            if "png" in a:
                a["pictures"] = write_pictures(self.tmp, "%s.%s" % (name, engine), [base64.b64decode(a.pop("png")[0])], "png")
            if "boxes" in a:
                a["boxes"] = {b[0]: b[1:] for b in a["boxes"]}
        return out

    def draw(self, engine, printed, out):
        # The pictures are many and large, so each page is on the disk before the next is read.
        with tempfile.TemporaryFile("w+", encoding="utf-8") as asked, tempfile.TemporaryFile("w+", encoding="utf-8") as errors:
            asked.writelines(json.dumps(p) + "\n" for p in printed)
            asked.seek(0)
            with subprocess.Popen([record.ENGINE, "run", "--rm", "-i", "--network", "none", "--volume", "%s:/mixed:ro" % HERE, self.pdf["image"],
                                   "timeout", "1800", "python3", "-I", "/mixed/pdf_pages.py"], stdin=asked, stdout=subprocess.PIPE, stderr=errors, text=True) as drawn:
                first, count = drawn.stdout.readline().strip(), 0
                for line in drawn.stdout:
                    self.keep(engine, json.loads(line), out)
                    count += 1
            errors.seek(0)
            if drawn.returncode != 0 or count != len(printed) or first != "#" + self.pdf["pdfium"]:
                raise MixedError("the PDFs were not drawn: exit %d: %s" % (drawn.returncode, (errors.read() or first).strip()[-300:]))

    def keep(self, engine, a, out):
        out[a["case"]].pop("pdf")
        if engine == "chromium" and a["scale"] < 0.99999:
            out[a["case"]]["shrunk"] = a["scale"]
        out[a["case"]]["pictures"] = write_pictures(self.tmp, "%s.%s" % (a["case"], engine), [base64.b64decode(p) for p in a["pages"]])


def lacking(browsers):
    """What parts.LACKS does not say of a browser: a declaration that it has not, or one that it is said to lack and has."""
    wanted = parts.declarations()
    item = {"mode": "screen", "view": [100, 100], "dpr": 1, "html": "<!DOCTYPE html><title>supports</title><body>",
            "supports": [d[2:] for d in wanted]}
    bad = []
    for engine in pixcase.ENGINES:
        said = browsers(engine, {"supports": item})["supports"]["supports"]
        for (kind, name, prop, value), has in zip(wanted, said):
            if has and name in parts.LACKS[engine]["screen"] or not has and name not in parts.LACKS[engine]["print"]:
                bad.append("%s %s `%s: %s` (%s of %s), and parts.LACKS says otherwise" % (engine, "has" if has else "has not", prop, value, name, kind))
    return bad


def pdf_pins():
    pins = {}
    with open(os.path.join(HERE, "PINS"), encoding="utf-8") as handle:
        for line in handle:
            if line.strip() and not line.startswith("#"):
                cols = line.rstrip("\n").split("\t")
                pins[cols[0]] = cols[1:]
    out = {"image": pins["image"][0], "pdfium": pins["pdfium"][0]}
    done = subprocess.run([record.ENGINE, "image", "inspect", "--format", "{{.Id}}", out["image"]], capture_output=True, text=True)
    if done.stdout.strip().replace("sha256:", "") != pins["image"][1].replace("sha256:", ""):
        raise MixedError("%s is not the image that PINS names" % out["image"])
    return out


# ---- the comparison ----------------------------------------------------------------------------------------------

def compare_near(args, item, ours, theirs, at=None):
    radius, levels, share, mass = NEAR[item["mode"]]
    ratio = item["dpr"] * (PRINTED if item["mode"] == "print" else 1)
    count = math.ceil(share * 1e-6 * item["view"][0] * item["view"][1] * ratio ** 2)
    argv = [args.compare, "near"] + [str(v) for v in (radius, levels, count, mass)] + [ours, theirs] + [str(v) for v in at or ()]
    done = subprocess.run(argv, capture_output=True, text=True, timeout=120)
    line = done.stdout.strip()
    if done.returncode not in (0, 1) or not line:
        raise MixedError("compare: %s %s" % (line, done.stderr.strip()[-200:]))
    sizes = re.search(r"size=(\d+)x(\d+)-vs-(\d+)x(\d+)", line)
    if sizes and at is None and item["mode"] == "print":
        # A sheet that is no whole number of px, as A4: each has its own way to round it. What both have is compared.
        w, h, u, v = map(int, sizes.groups())
        if max(abs(w - u), abs(h - v)) <= 2 * PRINTED:
            return compare_near(args, item, ours, theirs, (0, 0, 0, 0, min(w, u), min(h, v)))
    return done.returncode == 0, line.split(" ", 1)[1]


def around(rects):
    x, y = corner(rects)
    return [x, y, max(r[0] + r[2] for r in rects) - x, max(r[1] + r[3] for r in rects) - y]


def corner(rects):
    return min(r[0] for r in rects), min(r[1] for r in rects)


def boxes_off(ours, theirs, ids, tables, relative=None):
    """The ids whose rectangles are not the same, each with both answers."""
    out = []
    a0 = b0 = (0, 0)
    if relative and ours.get(relative) and theirs.get(relative):
        a0, b0 = corner(ours[relative]), corner(theirs[relative])
    for ident in ids:
        a = [[r[0] - a0[0], r[1] - a0[1], r[2], r[3]] for r in ours.get(ident, [])]
        b = [[r[0] - b0[0], r[1] - b0[1], r[2], r[3]] for r in theirs.get(ident, [])]
        slack = 0
        if a and b and ident in tables:
            a, b = [around(a)], [around(b)]  # with a caption: the wrapper, or the caption and the grid, or both
        if INLINE.search(ident) and a and b:
            a, b, slack = [around(a)], [around(b)], 1
        if MATH.search(ident):
            slack = 0.5
        if len(a) != len(b) or any(abs(x - y) > slack + BOX[0] + BOX[1] * abs(y) for r, s in zip(a, b) for x, y in zip(r, s)):
            out.append([ident, [[round(v, 3) for v in r] for r in a], [[round(v, 3) for v in r] for r in b]])
    return out


def tables_of(item):
    return set(re.findall(r'<table[^>]* id="([^"]+)"', item["html"][pixcase.ENGINES[0]]))


def whole(args, item, ours, theirs):
    """What differs between two answers for one page: {} when they are equal."""
    if "error" in ours or "error" in theirs:
        return {"error": ours.get("error") or theirs["error"]}
    out = {}
    if ours["boxes"] is not None and theirs["boxes"] is not None:
        off = boxes_off(ours["boxes"], theirs["boxes"], [i for i in theirs["boxes"]], tables_of(item))
        if off:
            out["boxes"] = off
    if len(ours["pictures"]) != len(theirs["pictures"]):
        out["pages"] = [len(ours["pictures"]), len(theirs["pictures"])]
    pictures = []
    for i, (a, b) in enumerate(zip(ours["pictures"], theirs["pictures"])):
        good, line = compare_near(args, item, a, b)
        if not good:
            pictures.append([i + 1, line])
    if pictures:
        out["pictures"] = pictures
    return out


def tops(item, answers):
    """The ids of the parts of the body, for a page that has any."""
    return [i for i in answers["boxes"] or () if re.fullmatch(r"p\d+", i)]


def part_equal(args, item, ours, theirs, ident):
    a, b = ours["boxes"].get(ident), theirs["boxes"].get(ident)
    if not a or not b:
        return a == b
    if boxes_off(ours["boxes"], theirs["boxes"], [i for i in theirs["boxes"] if i == ident or i.startswith(ident + "-")], tables_of(item), ident):
        return False
    d = item["dpr"]
    ax, ay, bx, by = [v * d for v in corner(a) + corner(b)]
    if abs((ax - bx) - round(ax - bx)) > 0.1 or abs((ay - by) - round(ay - by)) > 0.1:
        return True  # the two are snapped differently: their pictures cannot be laid on each other, and the rectangles agree
    x1, y1 = max(r[0] + r[2] for r in a) * d, max(r[1] + r[3] for r in a) * d
    at = [max(0, int(ax)), max(0, int(ay))]
    to = [at[0] - round(ax - bx), at[1] - round(ay - by)]
    w, h = int(x1) - at[0], int(y1) - at[1]
    if w <= 0 or h <= 0 or min(to) < 0:
        return True
    return compare_near(args, item, ours["pictures"][0], theirs["pictures"][0], at + to + [w, h])[0]


def judge(args, item, answers):
    """The report on a page, or None when it is right. `answers`: {engine: (ours, theirs)}."""
    shrunk = [e for e, (ours, theirs) in answers.items() if "shrunk" in theirs and "error" not in ours]
    off = {e: whole(args, item, *pair) for e, pair in answers.items()}
    if not all(off.values()):
        return None
    if shrunk:
        return {"off": off, "kind": "shrunk"}
    if any("error" in ours for ours, _ in answers.values()):
        return {"off": off, "kind": "refused" if all(REFUSED.search(ours.get("error", "refused")) for ours, _ in answers.values()) else "error"}
    if any("error" in o for o in off.values()):
        return {"off": off, "kind": "browser-error"}
    if item["mode"] == "print":
        if not any("pages" in o for o in off.values()):
            wrong = [set(p for p, _ in o.get("pictures", [])) for o in off.values()]
            left = set.intersection(*wrong)
            if not left:
                return None
            return {"off": off, "kind": "pages", "left": sorted(left)}
        return {"off": off, "kind": "pages"}
    left = []
    ours0, _ = next(iter(answers.values()))
    for ident in tops(item, ours0) if ours0["boxes"] is not None else ():
        if not any(part_equal(args, item, ours, theirs, ident) for ours, theirs in answers.values()):
            left.append(ident)
    if ours0["boxes"] is not None and tops(item, ours0) and not left:
        # Each part is some browser's. What is between them is theirs too when each part's corner is where that browser has it.
        if splits_only(item, answers):
            return None
        return {"off": off, "kind": "between"}
    return {"off": off, "kind": "boxes" if all("boxes" in o for o in off.values()) else "pictures", "left": left}


def splits_only(item, answers):
    """Whether each part of the body is as far from the one before as some browser has it."""
    ours0, _ = next(iter(answers.values()))
    names = tops(item, ours0)
    for before, ident in zip(names, names[1:]):
        good = False
        for ours, theirs in answers.values():
            a, b = [(corner(x["boxes"][before]), corner(x["boxes"][ident])) if x["boxes"].get(before) and x["boxes"].get(ident) else None
                    for x in (ours, theirs)]
            good = good or a is None or b is None or all(
                abs((a[1][k] - a[0][k]) - (b[1][k] - b[0][k])) <= 2 * BOX[0] or
                abs((a[1][k] - a[0][k] - ours["boxes"][before][0][2 + k]) - (b[1][k] - b[0][k] - theirs["boxes"][before][0][2 + k])) <= 2 * BOX[0]
                for k in (0, 1))
        if not good:
            return False
    return True


class Rig:
    """Draws and judges pages, many at a time."""

    def __init__(self, args, tmp):
        self.args, self.tmp = args, tmp
        self.ours, self.browsers = Ours(args, tmp), Browsers(args, tmp)

    def __call__(self, items):
        """[report or None] for a list of items ({"name", "mode", "view", "dpr", "html": {engine: html}, ...})."""
        jobs, one = {}, {}
        for item in items:
            for engine in pixcase.ENGINES:
                html = item["html"][engine]
                name = item["name"] if html == item["html"][pixcase.ENGINES[0]] else "%s-cut" % item["name"]
                jobs[item["name"], engine] = name
                one[name] = dict(item, html=html)
        with concurrent.futures.ThreadPoolExecutor(self.args.jobs) as pool:
            ours = dict(zip(one, pool.map(lambda n: self.ours(n, one[n]), one)))
            theirs = {e: self.browsers(e, {i["name"]: dict(i, html=i["html"][e]) for i in items}) for e in pixcase.ENGINES}
            answers = {i["name"]: {e: (ours[jobs[i["name"], e]], theirs[e][i["name"]]) for e in pixcase.ENGINES} for i in items}
            out = list(pool.map(lambda i: judge(self.args, i, answers[i["name"]]), items))
            self.behind_a_cut(pool, items, answers, out)
        for item, report in zip(items, out):
            if report is None and not self.args.keep:
                for f in os.listdir(self.tmp):
                    if f.startswith((item["name"] + ".", item["name"] + "-cut.")):
                        remove(os.path.join(self.tmp, f))
        return out


    def behind_a_cut(self, pool, items, answers, out):
        """A page that is right only by the browser it was cut for says nothing of what was cut. When the other browser differs, and is given
        the cut page and does not, what was cut is at fault: that is a report."""
        full, less = pixcase.ENGINES
        asked = {}
        for item, report in zip(items, out):
            if report is None and set(item["cut"][less]) - set(item["cut"][full]):
                asked[item["name"]] = item
        alone = dict(zip(asked, pool.map(lambda i: judge(self.args, i, {full: answers[i["name"]][full]}), asked.values())))
        asked = {n: dict(i, name=n + "-cut", html=i["html"][less]) for n, i in asked.items() if alone[n] and alone[n]["kind"] not in NO_REPORT}
        if not asked:
            return
        theirs = self.browsers(full, {i["name"]: i for i in asked.values()})
        for k, item in enumerate(items):
            name = item["name"]
            if name not in asked:
                continue
            other = judge(self.args, item, {full: (answers[name][less][0], theirs[name + "-cut"])})
            if other and other["kind"] in NO_REPORT:
                continue
            left = set(alone[name].get("left") or ["page"]) - (set(other.get("left") or ["page"]) if other else set())
            if left:
                out[k] = dict(alone[name], left=sorted(left), behind=sorted(set(item["cut"][less]) - set(item["cut"][full])))


def item_of(name, tree):
    html, cut = {}, {}
    for engine in pixcase.ENGINES:
        less, cut[engine] = parts.cut_for(tree, engine)
        html[engine] = parts.html_of(less)
    return {"name": name, "mode": tree["mode"], "view": tree["view"], "dpr": tree["dpr"], "html": html, "cut": cut, "tree": tree}


# ---- making a report small ---------------------------------------------------------------------------------------

def nodes(tree):
    """Every part, in the order of the document, with what holds it."""
    out = []

    def walk(holder, key):
        for p in holder[key]:
            out.append((p, holder, key))
            walk(p, "c")
    walk(tree, "c")
    walk(tree, "m")
    return out


def numbered(tree):
    """A copy whose parts have numbers ("u"), by which an edit names them."""
    tree = json.loads(json.dumps(tree))
    for i, (p, _, _) in enumerate(nodes(tree)):
        p["u"] = i
    return tree


def edits_of(tree):
    """Each single step that makes the page smaller, the large ones first."""
    out = []
    every = nodes(tree)
    out += [("drop", p["u"]) for p, holder, key in every if key == "m" or len(tree["c"]) > 1 or holder is not tree]
    out += [("lift", p["u"]) for p, _, _ in every if p["c"]]
    out += [("knob", None, name) for name in tree["p"]]
    out += [("knob", p["u"], name) for p, _, _ in every for name in p["p"]]
    if tree["mode"] == "screen" and tree["dpr"] != 1:
        out.append(("dpr",))
    out += [("less", p["u"]) for p, _, _ in every if p["n"] > 1]
    out += [("value", None, name) for name, v in tree["p"].items() if v]
    out += [("value", p["u"], name) for p, _, _ in every for name, v in p["p"].items() if v]
    return out


def edited(tree, edits):
    """The page after these steps; one that names a part that is gone does nothing."""
    tree = json.loads(json.dumps(tree))
    for edit in edits:
        if edit[0] == "dpr":
            tree["dpr"] = 1
            continue
        found = [(tree, None, None)] if edit[1] is None else [f for f in nodes(tree) if f[0]["u"] == edit[1]]
        if not found:
            continue
        p, holder, key = found[0]
        if edit[0] in ("drop", "lift"):
            at = [q["u"] for q in holder[key]].index(edit[1])
            if edit[0] == "drop" and holder is tree and key == "c" and len(tree["c"]) == 1:
                continue
            holder[key][at:at + 1] = p["c"] if edit[0] == "lift" else []
        elif edit[0] == "knob":
            p["p"].pop(edit[2], None)
        elif edit[0] == "value" and edit[2] in p["p"]:
            p["p"][edit[2]] = 0
        elif edit[0] == "less":
            p["n"] = 1
    return tree


def name_of(tree):
    """What a page is made of, without values: the key that reports are grouped by."""
    def one(p):
        inner = "".join(" > " + one(p["c"][0]) if len(p["c"]) == 1 else " > (%s)" % ", ".join(one(c) for c in p["c"])) if p["c"] else ""
        return p["k"] + ("{%s}" % ", ".join(sorted(p["p"])) if p["p"] else "") + inner
    page = "page{%s}: " % ", ".join(sorted(tree["p"])) if tree["p"] else ""
    ratio = " at %g" % tree["dpr"] if tree["mode"] == "screen" and tree["dpr"] != 1 else ""
    return "%s%s: %s%s" % (tree["mode"], ratio, page, ", ".join(one(p) for p in tree["c"] + tree["m"]))


def shrink(reports, check, rounds=40, log=None, after=None):
    """Makes each report's tree as small as it goes. `check` takes [(name, tree)] and says for each whether it is still wrong.
    `after` is given the trees and which of them are finished, at the end of each round."""
    now = [numbered(r["tree"]) for r in reports]
    good = [[] for _ in reports]  # the single steps that were possible in the round before
    done = [False] * len(reports)
    for at in range(rounds):
        batch, of = [], []
        for i, tree in enumerate(now):
            if done[i]:
                continue
            if at == 0:
                # Most faults are of one part by itself: every part alone, without the page's own knobs, the smallest first.
                alone = [dict(tree, dpr=1 if tree["mode"] == "screen" else tree["dpr"], p={}, m=[], c=[p]) for p, _, key in nodes(tree) if p["k"] != "margin-box"]
                alone += [dict(tree, p={}, m=[p], c=[{"k": "header", "p": {}, "c": [], "n": 1, "u": -1}]) for p in tree["m"]]
                tries = sorted(alone, key=lambda t: len(json.dumps(t)))
            else:
                singles = edits_of(tree)
                kept = [e for e in good[i] if e in singles]
                tries = [edited(tree, kept)] if len(kept) > 1 else []
                half = len(kept) // 2
                tries += [edited(tree, kept[:half]), edited(tree, kept[half:])] if half > 1 else []
                tries += [edited(tree, [e]) for e in singles]
            for k, t in enumerate(tries):
                batch.append(("r%d-%d-%d" % (i, at, k), t))
                of.append((i, k, len(tries)))
        if not batch:
            break
        if log:
            log("round %d: %d pages for %d reports" % (at + 1, len(batch), len({i for i, _, _ in of})))
        wrong = check(batch)
        chosen = {}
        steps = collections.defaultdict(list)
        for (i, k, n), (_, tree), bad in zip(of, batch, wrong):
            if bad:
                chosen.setdefault(i, tree)
                if at:
                    singles = edits_of(now[i])
                    if k >= n - len(singles):
                        steps[i].append(singles[k - (n - len(singles))])
        for i in {i for i, _, _ in of}:
            if i in chosen:
                now[i], good[i] = chosen[i], steps[i]
            elif at:
                done[i] = True
        if after:
            after(now, done)
    return now


def read_documents(names, path=None):
    """The hand-made documents (documents.tsv: name, media, width, height, ratio, what a browser lacks, what waits), as items."""
    out, found = [], set()
    names = [re.sub(r"^(.*/)?documents/([^/]+)/?$", r"\2", n) for n in names]
    with open(path or os.path.join(HERE, "documents.tsv"), encoding="utf-8") as handle:
        rows = [line.rstrip("\n").split("\t") for line in handle if line.strip() and not line.startswith("#")]
    for row in rows:
        if len(row) != 7 or row[1] not in ("screen", "print"):
            raise MixedError("documents.tsv: not a row of name, media, width, height, ratio, lacks, waits: %r" % row)
        name, mode, width, height, ratio, lacks, waits = row
        if names and not {name, "%s-%s" % (name, mode)} & set(names):
            continue
        found.update((name, "%s-%s" % (name, mode)))
        where = os.path.join(HERE, "documents", name)
        if not os.path.exists(os.path.join(where, "index.html")):  # a document that is written by its script
            subprocess.run([sys.executable, "-I", os.path.join(where, "make.py")], check=True, cwd=where)
        with open(os.path.join(where, "index.html"), encoding="utf-8") as handle:
            text = handle.read()
        text = LINK.sub(lambda m: "<style>\n%s</style>" % sheet_of(os.path.join(where, m.group(1))), text)
        # The driver waits for every face that is declared, and Firefox refuses some of the pinned fonts.
        rest = FACE.sub("", text)
        text = FACE.sub(lambda m: m.group(0) if re.search(r"font[^;{}]*[ :,\"']%s[\"' ,;}]" % re.escape(m.group(1)), rest) else "", text)
        text = text.replace("<title>", "<style>html{scrollbar-width:none}</style>\n<title>", 1)
        waiting = [] if waits == "-" else waits.split(",")
        lost = [] if lacks == "-" else [tuple(x.split(":", 1)) for x in lacks.split(",")]
        for engine, _ in lost:
            if engine not in pixcase.ENGINES:
                raise MixedError("documents.tsv: %s: %s is no browser" % (name, engine))
        cut = {e: sorted(waiting + [f for x, f in lost if x == e]) for e in pixcase.ENGINES}
        out.append({"name": "%s-%s" % (name, mode), "mode": mode, "view": [int(width), int(height)], "dpr": float(ratio), "cut": cut,
                    "html": {e: without(name, text.replace("<title>", CLIPPED + "\n<title>", 1) if (e, mode) == ("chromium", "print") else text, cut[e])
                             for e in pixcase.ENGINES}})
    if set(names) - found:
        raise MixedError("documents.tsv has no %s" % " ".join(sorted(set(names) - found)))
    return out


# Chromium shrinks a print for a justified line that is 1/64 px too long (`shrunk`): nothing of a paragraph counts as sticking out.
# With both axes clipped it shrinks the page again. This cuts what does stick out: a document that has such a thing in a paragraph
# gives the paragraph padding and a negative margin of the same width.
CLIPPED = "<style>p{overflow-x:clip}</style>"
FACE = re.compile(r'@font-face \{ font-family: "([^"]+)";[^}]*\}\n')
LINK = re.compile(r'<link rel="stylesheet" href="([^"]+)">')


def sheet_of(path):
    with open(path, encoding="utf-8") as handle:
        return re.sub(r"url\([./]*third_party/fonts/", "url(/fonts/", handle.read())


def without(name, text, features):
    """The page without the stretches marked as one of these features; the marks of the others go."""
    for feature in features:
        for start, end in (("/*[%s*/", "/*%s]*/"), ("<!--[%s-->", "<!--%s]-->")):
            text = re.sub(re.escape(start % feature) + ".*?" + re.escape(end % feature), "", text, flags=re.S)
        if re.search(r"(/\*|<!--)(\[%s|%s\])(\*/|-->)" % (re.escape(feature), re.escape(feature)), text):
            raise MixedError("%s: a mark of %s is open" % (name, feature))
    return text


# ---- the commands ------------------------------------------------------------------------------------------------

def command_page(args):
    sys.stdout.write(parts.html_of(parts.page(args.seed, args.mode)))
    return 0


def command_pairs(args):
    bad = 0
    for mode in ("screen", "print"):
        want = parts.possible(mode)
        left = set(want)
        for seed in range(args.seeds[0], args.seeds[1] + 1):
            left -= parts.pairs_of(parts.page(seed, mode))
        for name in sorted(left):
            print("mixed: %s: never made: %s" % (mode, name))
        bad += len(left)
        print("mixed: %s: %d of %d pairs of features are in the pages of the seeds %d to %d" % (mode, len(want) - len(left), len(want), args.seeds[0], args.seeds[1]))
    return 1 if bad else 0


def command_run(args):
    os.makedirs(args.out, exist_ok=True)
    rig = Rig(args, os.path.abspath(args.out))
    bad = lacking(rig.browsers)
    if bad:
        raise MixedError("\n".join(bad))
    items = read_documents(args.document if args.document != ["all"] else []) if args.document else [
        item_of("%s-%d" % (mode, seed), parts.without(parts.page(seed, mode), args.without)) for mode in args.mode or ("screen", "print")
        for seed in range(args.seeds[0], args.seeds[1] + 1)]
    items = [i for i in items if not i.get("tree") or i["tree"]["c"]]
    count, right = collections.Counter(), []
    with open(os.path.join(args.out, "reports.jsonl"), "w", encoding="utf-8") as handle:
        for at in range(0, len(items), 100):
            for item, report in zip(items[at:at + 100], rig(items[at:at + 100])):
                count[item["mode"], report["kind"] if report else "right"] += 1
                if not report:
                    right.append(item["name"])
                if report and report["kind"] not in NO_REPORT:
                    handle.write(json.dumps(dict(report, name=item["name"], tree=item.get("tree"), cut=item["cut"])) + "\n")
                    handle.flush()
                elif report:
                    print("mixed: %s: %s: %s" % (item["name"], report["kind"], next((o["error"] for o in report["off"].values() if "error" in o), "")))
    print("mixed: right: %s" % " ".join(right))
    for (mode, kind), n in sorted(count.items()):
        print("mixed: %s: %5d %s" % (mode, n, kind))
    return 0


def command_shrink(args):
    with open(os.path.join(args.out, "reports.jsonl"), encoding="utf-8") as handle:
        reports = [r for r in map(json.loads, handle) if r["tree"]]
    work = os.path.join(args.out, "small")
    os.makedirs(work, exist_ok=True)
    rig = Rig(args, os.path.abspath(work))

    def check(batch):
        out = []
        for at in range(0, len(batch), 200):
            out += [bool(r) and r["kind"] not in NO_REPORT for r in rig([item_of(n, t) for n, t in batch[at:at + 200]])]
            for f in os.listdir(work):
                if f.startswith("r"):
                    remove(os.path.join(work, f))
        return out

    def after(trees, done):
        # What there is so far, for a campaign that runs for hours.
        with open(os.path.join(args.out, "so-far.jsonl.new"), "w", encoding="utf-8") as handle:
            for report, tree, end in zip(reports, trees, done):
                handle.write(json.dumps({"group": name_of(tree), "of": report["name"], "done": end, "tree": tree}) + "\n")
        os.replace(handle.name, os.path.join(args.out, "so-far.jsonl"))
    small = shrink(reports, check, log=lambda line: print("mixed: %s" % line, flush=True), after=after)
    groups = collections.defaultdict(list)
    for report, tree in zip(reports, small):
        groups[name_of(tree)].append((report["name"], tree))
    names = sorted(groups, key=lambda n: (-len(groups[n]), n))
    ends = rig([item_of("g%d" % i, groups[n][0][1]) for i, n in enumerate(names)])
    with open(os.path.join(args.out, "groups.jsonl"), "w", encoding="utf-8") as handle:
        for i, (name, end) in enumerate(zip(names, ends)):
            handle.write(json.dumps({"group": name, "page": "g%d" % i, "of": [n for n, _ in groups[name]], "tree": groups[name][0][1], "report": end}) + "\n")
            print("mixed: %4d  g%-3d %s" % (len(groups[name]), i, name))
    return 0


def remove(path):
    if os.path.isdir(path):
        shutil.rmtree(path)
    else:
        os.unlink(path)


# ---- the gate ----------------------------------------------------------------------------------------------------

def digest_of(html):
    return hashlib.sha256(html.encode("utf-8")).hexdigest()


def png_of(pam):
    """A PAM picture as a PNG, without its alpha (every page is opaque)."""
    size = {k: int(v) for k, v in re.findall(rb"(WIDTH|HEIGHT) (\d+)", pam[:200])}
    w, h, at = size[b"WIDTH"], size[b"HEIGHT"], pam.index(b"ENDHDR\n") + 7
    raw = bytearray()
    for y in range(h):
        row, line = pam[at + y * w * 4:at + (y + 1) * w * 4], bytearray(w * 3)
        for c in range(3):
            line[c::3] = row[c::4]
        raw += b"\0" + line
    return (b"\x89PNG\r\n\x1a\n" + images.chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
            images.chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + images.chunk(b"IEND", b""))


def kept_rows():
    """[(name, engine, digest of the page, how many pictures)] of KEPT.tsv."""
    with open(KEPT, encoding="utf-8") as handle:
        rows = [line.rstrip("\n").split("\t") for line in handle if line.strip() and not line.startswith("#")]
    return [(name, engine, digest, int(count)) for name, engine, digest, count in rows]


def seeded(name):
    mode, _, seed = name.partition("-")
    return item_of(name, parts.page(int(seed), mode))


def command_record(args):
    """Records what the browsers make of these pages, for the gate."""
    names = args.document or sorted({r[0] for r in kept_rows()})
    items = [seeded(n) for n in names]
    os.makedirs(RECORDED, exist_ok=True)
    for f in os.listdir(RECORDED):
        os.unlink(os.path.join(RECORDED, f))
    rows = []
    with tempfile.TemporaryDirectory() as tmp:
        browsers = Browsers(args, tmp)
        for engine in pixcase.ENGINES:
            answers = browsers(engine, {i["name"]: dict(i, html=i["html"][engine]) for i in items})
            for item in items:
                a = answers[item["name"]]
                if "error" in a or "shrunk" in a:
                    raise MixedError("%s: %s has no picture to keep: %s" % (item["name"], engine, a.get("error", "shrunk")))
                if item["cut"][engine] and engine != pixcase.ENGINES[0]:
                    continue  # it says nothing of what was cut
                for k, path in enumerate(a["pictures"]):
                    with open(path, "rb") as handle:
                        data = handle.read()
                    with open(recording(item["name"], engine, k), "wb") as handle:
                        handle.write(data if path.endswith(".png") else png_of(data))
                rows.append((item["name"], engine, digest_of(item["html"][engine]), str(len(a["pictures"]))))
    with open(KEPT, "w", encoding="utf-8") as handle:
        handle.write("# The generated pages that the gate draws, each equal to the recordings of its browsers in recorded/ (mixed.py record).\n"
                     "# page\tbrowser\tdigest of the page\tpictures\n")
        handle.writelines("\t".join(r) + "\n" for r in sorted(rows))
    return 0


def recording(name, engine, k):
    return os.path.join(RECORDED, "%s.%s.%d.png" % (name, engine, k + 1))


def planted(tree, knob, on):
    """The page without the knob `knob` of the first part of the kind `on` that has it: what a renderer draws that ignores it there."""
    tree = json.loads(json.dumps(tree))
    for p, _, _ in nodes(tree):
        if p["k"] == on and knob in p["p"]:
            del p["p"][knob]
            return tree
    raise MixedError("no %s with %s to plant in" % (on, knob))


def kept_pages(args, tmp):
    """What is wrong with the pages of KEPT.tsv, with the faults of PLANTS that are not seen in them."""
    bad, items, rows = [], {}, kept_rows()
    ours = Ours(args, tmp)
    for name, engine, digest, count in rows:
        items.setdefault(name, seeded(name))
        if digest_of(items[name]["html"][engine]) != digest:
            bad.append("%s: the generator makes another page of this seed than %s has drawn: mixed.py record" % (name, engine))
    if bad:
        return bad
    listed = {os.path.basename(recording(n, e, k)) for n, e, _, count in rows for k in range(count)}
    bad += ["recorded/%s is in no row of KEPT.tsv" % f for f in sorted(set(os.listdir(RECORDED)) - listed)]

    def drawn(stem, item):
        answers = {}
        for name, engine, _, count in rows:
            if name == item["name"]:
                mine = ours("%s-%s" % (stem, engine), dict(item, html=item["html"][engine]))
                answers[engine] = (dict(mine, boxes=None), {"pictures": [recording(name, engine, k) for k in range(count)], "boxes": None})
        return answers

    def one(job):
        stem, item, plant = job
        answers = drawn(stem, item)
        report = judge(args, item, answers)
        if plant is None and item["name"] == ALL_EQUAL and (len(answers) != 2 or any(whole(args, item, *pair) for pair in answers.values())):
            return "%s is not the same here and in both browsers" % item["name"]
        if plant is None and report:
            return "%s differs from both browsers: %s" % (item["name"], json.dumps(report["off"])[:400])
        if plant and (not report or report["kind"] == "error"):
            return "%s: %s is not seen" % (item["name"], plant)
        return None
    jobs = [(n, i, None) for n, i in items.items()]
    for name, on, knob in PLANTS:
        jobs.append(("%s-%s-%s" % (name, on, knob), dict(item_of(name, planted(items[name]["tree"], knob, on))), "a renderer that ignores %s of a %s" % (knob, on)))
    name, old, new, what = FORM
    if any(html.count(old) != 1 for e, html in items[name]["html"].items() if (name, e) in {r[:2] for r in rows}):
        raise MixedError("%s: the text that %s is planted in is not there once" % (name, what))
    jobs.append((name + "-form", dict(items[name], html={e: html.replace(old, new) for e, html in items[name]["html"].items()}), what))
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        return bad + [b for b in pool.map(one, jobs) if b]


def shrinker_faults():
    """The shrinker on renderers with a planted fault: each must end at the parts and knobs that the fault needs, and no others."""
    def has(p, kind, *names):
        return p["k"] == kind and all(n in p["p"] for n in names)

    def inside(tree, outer, inner):
        return any(outer(p) and any(inner(c) for c in p["c"]) for p, _, _ in nodes(tree))
    faults = [
        ("a table with a radius and a collapsed border", "screen", "table{border-collapse, border-radius}",
         lambda t: any(has(p, "table", "border-radius", "border-collapse") for p, _, _ in nodes(t))),
        ("a list in columns", "screen", "columns > list{marker}",
         lambda t: inside(t, lambda p: p["k"] == "columns", lambda c: has(c, "list", "marker"))),
        ("a float beside a formula", "screen", "shape, formula",
         lambda t: any(a["k"] == "shape" and b["k"] == "formula" for a, b in zip(t["c"], t["c"][1:]))),
        ("the page and a part", "screen", "page{body-direction}: flex{gap}",
         lambda t: "body-direction" in t["p"] and any(has(p, "flex", "gap") for p, _, _ in nodes(t))),
        ("a rounded margin box with a background", "print", "header, margin-box{background, border-radius}",
         lambda t: any(has(p, "margin-box", "border-radius", "background") for p in t["m"])),
    ]
    bad = []
    for label, mode, want, wrong in faults:
        reports = [{"tree": t} for t in (parts.page(s, mode) for s in range(2000)) if wrong(t)][:4]
        if len(reports) < 2:
            bad.append("the shrinker: no page has %s" % label)
        for tree in shrink(reports, lambda batch: [wrong(t) for _, t in batch]):
            name = name_of(tree)
            name = name.split(": ", 1)[1]
            if name != want:
                bad.append("the shrinker: %s ended at `%s`, wanted `%s`" % (label, name, want))
    return bad


def command_check(args):
    """The gate of `make test`: the generator, its pairs, the shrinker, and the kept pages."""
    code = ("import sys; sys.path[:0] = [%r]; import parts, hashlib; print(hashlib.sha256(''.join(parts.html_of(parts.page(s, m)) "
            "for m in ('screen', 'print') for s in range(200)).encode()).hexdigest())" % HERE)
    said = {subprocess.run([sys.executable, "-B", "-c", code], capture_output=True, text=True, check=True,
                           env=dict(os.environ, PYTHONHASHSEED=str(n))).stdout for n in (1, 2)}
    bad = [] if len(said) == 1 else ["the same seeds make two different sets of pages"]
    args.seeds = PAIR_SEEDS
    if command_pairs(args):
        bad.append("a pair of features is in no page")
    bad += shrinker_faults()
    with tempfile.TemporaryDirectory() as tmp:
        bad += kept_pages(args, tmp)
    for line in bad:
        print("mixed: %s" % line, file=sys.stderr)
    if not bad:
        print("mixed: %d kept pages equal a browser, and %d planted faults are seen in them" % (len({r[0] for r in kept_rows()}), len(PLANTS) + 1))
    return 1 if bad else 0


def seeds(text):
    a, _, b = text.partition("-")
    return int(a), int(b or a)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    commands = parser.add_subparsers(dest="command", required=True)
    p = commands.add_parser("page")
    p.add_argument("mode", choices=("screen", "print"))
    p.add_argument("seed", type=int)
    p = commands.add_parser("pairs")
    p.add_argument("--seeds", type=seeds, default=PAIR_SEEDS)
    for name in ("run", "shrink", "record", "check"):
        p = commands.add_parser(name)
        p.add_argument("--render", required=True)
        p.add_argument("--compare", required=True)
        p.add_argument("--fonts", required=True)
        p.add_argument("--answers")
        p.add_argument("--answers-fonts", nargs=2, default=[])
        p.add_argument("--jobs", type=int, default=3)
        p.add_argument("--keep", action="store_true", help="keep the pictures of the pages that are right")
        p.add_argument("--out", required=name in ("run", "shrink"))
        p.add_argument("--seeds", type=seeds, default=(0, 49))
        p.add_argument("--mode", action="append", choices=("screen", "print"))
        p.add_argument("--without", type=lambda t: t.split(","), default=[], help="run: kinds of parts and knobs to leave out, with commas")
        p.add_argument("document", nargs="*", help="run: documents of documents.tsv (hamlet, hamlet-print, or its directory) in place of generated pages, or `all`; record: pages, as screen-3")
    args = parser.parse_args()
    try:
        return {"page": command_page, "pairs": command_pairs, "run": command_run, "shrink": command_shrink, "record": command_record,
                "check": command_check}[args.command](args)
    except (MixedError, pixcase.PixCaseError) as error:
        print("mixed: %s" % error, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
