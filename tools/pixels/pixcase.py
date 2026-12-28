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
"""Reading the pixel corpus: cases, pins and the manifest of recordings.

A case is tools/pixels/cases/<name>.html, one page written from a section of a specification. What a case declares
is in `<meta name="..." content="...">` elements, and nothing else in a `<meta>` is accepted:

  spec            the section the case is written from (required, repeatable)
  assert          what the case asserts (required, repeatable)
  pixel-viewport  "W H", the viewport in CSS px (default 200 200)
  pixel-dpr       the device pixel ratio, a positive decimal (default 1)
  pixel-target    "display-p3" or "rec2020": the painter and the surface render in that space, so the picture is that space's numbers;
                  an analytic case only, whose reference draws the numbers
  scroll          "ID X Y": that element, or the viewport for `(viewport)`, scrolled to whole CSS px (repeatable)
  scroll-layout   "after": the case is laid out again at its scroll positions, as a page that lays out when it scrolls
                  (layout then judges position-visibility there, and remembers the positions: the painter shifts nothing);
                  by default it is laid out where it was and the painter shifts what the scrolling moves
  oracle          "both" (default), or "chromium REASON", "firefox REASON", "analytic REASON": which recordings the
                  case is compared with, and why when it is not both
  pixel-blank     "yes": the case's picture is one uniform color on purpose (the blank-page guard allows it)
  reference       NAME: with an analytic oracle, the case whose recordings are this case's expected picture (a page of
                  the same picture built from features the browsers draw, the way a specification's own examples are
                  drawn: a border masked by boxes in the page's color). The case it names is an ordinary case.
  font-fails      the family of an @font-face rule that no browser can load a face for, on purpose: what is drawn in place of it is the
                  case (repeatable; any other face that does not load ends the recording)
  pixel-image     "NAME.png SHA256" (or .svg, .jpg): a picture of tools/pixels/images/ the case uses (repeatable); the file is checked against
                  the digest, so a picture cannot change under a recording
  top-layer       "modal ID" or "popover ID" (repeatable): the dialog or popover with that id is shown (showModal(),
                  showPopover()) before the picture is taken, so that it is in the top layer
  scrollbar-thickness  "AUTO THIN": the thickness in CSS px that the render's environment gives a classic scrollbar and a
                  `scrollbar-width: thin` one, in place of the recorded browser's (0 0: overlay scrollbars, which take no room);
                  analytic cases only, since a browser draws its own
  scrollbar-buttons  "yes": the render's painter draws arrow buttons at the ends of a scrollbar's track (an option of the painter,
                  off by default); analytic cases only
  highlight       "KIND ID START END": the highlight pseudo-element KIND (selection, target-text, search-text, spelling-error,
                  grammar-error) covers the first text child of the element ID from UTF-16 code unit START to END; or "custom NAME
                  PRIORITY ID START END" for `::highlight(NAME)`, a registered highlight of that priority. Several declarations of one
                  KIND (or one NAME) are the ranges of one highlight, in the order given (the later registered wins at equal
                  priority). The browsers can be made to show only a selection and a registered highlight, so every other KIND is
                  for an analytic case
  forced-colors   "light" or "dark": forced colors mode with the emulation palette of that theme (Color Adjust 1; Chromium's
                  emulation, Firefox's document colors preference); `dark` has no Firefox recording
  color-scheme       the color schemes the page supports, as HTML's own `color-scheme` meta says them
  color-scheme-pref  "dark": the user prefers a dark color scheme (prefers-color-scheme)
  chromium-setting  a feature that Chromium has behind a setting, turned on for the case's recording (CSSCrossFade or
                  CSSTextDecorationSkipSpaces); the oracle is `chromium`, since Firefox is not asked
  print-economy   "yes": the output is a print without background graphics (an option of the painter); analytic cases only
  pixel-print     the case is printed: its one page, on a sheet of the size of the viewport that goes so many px past the page on each side
                  (0: the sheet is the page), or after a space which of its pages; analytic cases only
  forced-backplate  "yes": the render's painter draws the forced colors backplate under text (an option); analytic cases only
  widget-painter  "yes": the render installs a test widget painter, which draws a button (a filled rectangle in the accent color) for
                  `appearance: button`; analytic cases only
  form-controls   "yes": the render has its toolkit of form controls (render_forms.h), which web-platform-tests pages
                  always have; analytic cases only
  user-agent-sheet  "none": the render registers no style sheet of the user agent, for what that sheet forbids an author (it fixes the
                  writing mode of a formula with `!important`); analytic cases only
  math-extensions  "menclose", "elementary" or "linebreak": the render lays out that part of MathML 4 beyond MathML Core, an option of layout's context

Every function raises PixCaseError for what it cannot read; none skips.
"""

import hashlib
import json
import os
import re

ENGINES = ("chromium", "firefox")
ORACLES = ("both", "chromium", "firefox", "analytic")
NAME = re.compile(r"^[a-z0-9][a-z0-9-]*$")
RECORD_COLUMNS = ("engine", "case", "case_sha256", "png_sha256", "pins_sha256")
DEFAULT_VIEWPORT = (200, 200)

META = re.compile(r'<meta name="([a-z-]+)" content="([^"]*)">')
TAG = re.compile(r"<meta\b[^>]*>")
CHARSET = re.compile(r"<meta charset=\"?[A-Za-z0-9_-]+\"?>")
DECLARATIONS = {
    "spec": re.compile(r"^\S.*$"),
    "assert": re.compile(r"^\S.*$"),
    "pixel-viewport": re.compile(r"^([1-9][0-9]*) ([1-9][0-9]*)$"),
    "pixel-dpr": re.compile(r"^[0-9]+(\.[0-9]+)?$"),
    "pixel-target": re.compile(r"^(display-p3|rec2020)$"),
    "scroll": re.compile(r"^(\S+) (-?[0-9]+) (-?[0-9]+)$"),
    "scroll-layout": re.compile(r"^after$"),
    "oracle": re.compile(r"^(both|chromium|firefox|analytic)( .+)?$"),
    "pixel-blank": re.compile(r"^yes$"),
    "font-fails": re.compile(r"^[A-Za-z][A-Za-z0-9 ]*$"),
    "reference": re.compile(r"^[a-z0-9][a-z0-9-]*$"),
    "pixel-image": re.compile(r"^[a-z0-9][a-z0-9-]*\.(png|svg|jpg) [0-9a-f]{64}$"),
    "top-layer": re.compile(r"^(modal|popover) [A-Za-z][A-Za-z0-9_-]*$"),
    "scrollbar-thickness": re.compile(r"^[0-9]+(\.[0-9]+)? [0-9]+(\.[0-9]+)?$"),
    "scrollbar-buttons": re.compile(r"^yes$"),
    "highlight": re.compile(r"^((selection|target-text|search-text|spelling-error|grammar-error) [A-Za-z][A-Za-z0-9_-]* [0-9]+ [0-9]+|"
                            r"custom [A-Za-z][A-Za-z0-9-]* -?[0-9]+ [A-Za-z][A-Za-z0-9_-]* [0-9]+ [0-9]+)$"),
    "forced-colors": re.compile(r"^(light|dark)$"),
    "color-scheme": re.compile(r"^(light|dark|light dark|dark light)$"),
    "color-scheme-pref": re.compile(r"^dark$"),
    "chromium-setting": re.compile(r"^(CSSCrossFade|CSSTextDecorationSkipSpaces)$"),
    "print-economy": re.compile(r"^yes$"),
    "pixel-print": re.compile(r"^[0-9]{1,3}( [1-9][0-9]?)?$"),
    "forced-backplate": re.compile(r"^yes$"),
    "widget-painter": re.compile(r"^yes$"),
    "form-controls": re.compile(r"^yes$"),
    "user-agent-sheet": re.compile(r"^none$"),
    "math-extensions": re.compile(r"^(menclose|elementary|linebreak)$"),
}
SINGLE = ("math-extensions", "chromium-setting", "forced-colors", "color-scheme", "color-scheme-pref", "print-economy", "pixel-print", "forced-backplate", "widget-painter", "form-controls", "user-agent-sheet", "pixel-viewport", "pixel-dpr", "pixel-target", "oracle", "pixel-blank", "reference", "scroll-layout", "scrollbar-thickness", "scrollbar-buttons")


class PixCaseError(Exception):
    """One refusal; the message says what and where."""


def sha256_file(path):
    with open(path, "rb") as handle:
        return hashlib.sha256(handle.read()).hexdigest()


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def read_case(path):
    """A case's declarations, as a dict: name, sha256, spec, assert (lists), viewport (w, h), dpr (float), scrolls
    [(id, x, y)], oracle, oracle_reason, blank."""
    base = os.path.basename(path)
    if not base.endswith(".html"):
        raise PixCaseError("%s: not a case (only <name>.html is)" % path)
    name = base[:-5]
    if not NAME.match(name):
        raise PixCaseError("%s: the name is not lowercase letters, digits and hyphens" % path)
    try:
        with open(path, "rb") as handle:
            raw = handle.read()
        text = raw.decode("utf-8")
    except (OSError, UnicodeDecodeError) as error:
        raise PixCaseError("%s: %s" % (path, error))
    found = {}
    for tag in TAG.findall(text):
        if CHARSET.fullmatch(tag):
            continue
        m = META.fullmatch(tag)
        if not m or m.group(1) not in DECLARATIONS or not DECLARATIONS[m.group(1)].match(m.group(2)):
            raise PixCaseError("%s: %s is not a declaration of the pixel corpus (see tools/pixels/pixcase.py)" % (path, tag))
        found.setdefault(m.group(1), []).append(m.group(2))
    for key in SINGLE:
        if len(found.get(key, [])) > 1:
            raise PixCaseError("%s: more than one %s" % (path, key))
    for key in ("spec", "assert"):
        if not found.get(key):
            raise PixCaseError("%s: no <meta name=\"%s\">: every case names the section it is written from and what it "
                               "asserts" % (path, key))
    for content in found.get("pixel-image", []):
        image, digest = content.split(" ")
        where = os.path.join(os.path.dirname(os.path.abspath(path)), "..", "images", image)
        try:
            with open(where, "rb") as handle:
                actual = sha256_bytes(handle.read())
        except OSError as error:
            raise PixCaseError("%s: the picture %s: %s" % (path, image, error))
        if actual != digest:
            raise PixCaseError("%s: the picture %s is %s, not the %s the case names" % (path, image, actual, digest))
    viewport = DEFAULT_VIEWPORT
    if "pixel-viewport" in found:
        m = DECLARATIONS["pixel-viewport"].match(found["pixel-viewport"][0])
        viewport = (int(m.group(1)), int(m.group(2)))
    dpr = 1.0
    if "pixel-dpr" in found:
        dpr = float(found["pixel-dpr"][0])
        if dpr <= 0:
            raise PixCaseError("%s: pixel-dpr must be positive" % path)
    for side in viewport:
        if abs(side * dpr - round(side * dpr)) > 1e-9:
            raise PixCaseError("%s: the viewport %dx%d at a ratio of %g is not whole device pixels (the pinned browsers round "
                               "a half pixel to different sizes)" % (path, viewport[0], viewport[1], dpr))
    scrolls = []
    for content in found.get("scroll", []):
        m = DECLARATIONS["scroll"].match(content)
        scrolls.append((m.group(1), int(m.group(2)), int(m.group(3))))
    oracle, reason = "both", ""
    if "oracle" in found:
        m = DECLARATIONS["oracle"].match(found["oracle"][0])
        oracle, reason = m.group(1), (m.group(2) or "").strip()
        if oracle != "both" and not reason:
            raise PixCaseError("%s: an oracle of %s needs its reason" % (path, oracle))
    reference = found["reference"][0] if "reference" in found else None
    if reference is not None and (oracle != "analytic" or reference == name):
        raise PixCaseError("%s: a reference belongs to an analytic case, and is another case" % path)
    for key in ("scrollbar-thickness", "scrollbar-buttons"):
        if key in found and oracle != "analytic":
            raise PixCaseError("%s: %s is for an analytic case, whose scrollbars are the painter's own" % (path, key))
    for key in ("print-economy", "pixel-print", "forced-backplate", "widget-painter", "form-controls", "user-agent-sheet", "pixel-target"):
        if key in found and oracle != "analytic":
            raise PixCaseError("%s: %s is for an analytic case, a browser has no such setting or draws its own" % (path, key))
    for content in found.get("highlight", []):
        if content.split(" ")[0] not in ("selection", "custom") and oracle != "analytic":
            raise PixCaseError("%s: a browser cannot be made to show a %s highlight: the case is analytic" % (path, content.split(" ")[0]))
    setting = found["chromium-setting"][0] if "chromium-setting" in found else ""
    if setting and oracle != "chromium":
        raise PixCaseError("%s: a chromium-setting is for a case that Chromium alone is asked about" % path)
    mode = (found["forced-colors"][0] if "forced-colors" in found else "", "dark" if "color-scheme-pref" in found else "", setting)
    if mode[0] == "dark" and oracle in ("both", "firefox"):
        raise PixCaseError("%s: forced colors with the dark palette has no Firefox recording" % path)
    return {"name": name, "sha256": sha256_bytes(raw), "mode": mode, "text": text, "spec": found["spec"], "assert": found["assert"],
            "viewport": viewport, "dpr": dpr, "scrolls": scrolls, "oracle": oracle, "oracle_reason": reason,
            "target": found["pixel-target"][0] if "pixel-target" in found else "none",
            "blank": "pixel-blank" in found, "reference": reference, "top_layer": found.get("top-layer", [])}


def read_pending(path, cases):
    """{case: owner} from tools/pixels/PENDING: tab-separated `case owner reason`, one row per case the renderer is
    expected to refuse until the named slice lands. The file is separate from the cases because a case's text is hashed
    into its recordings. A row naming no case, a repeated case or a row without its reason is an error."""
    out = {}
    try:
        with open(path, encoding="utf-8") as handle:
            lines = handle.read().splitlines()
    except FileNotFoundError:
        return out
    for number, line in enumerate(lines, 1):
        if not line.strip() or line.startswith("#"):
            continue
        cols = line.split("\t")
        if len(cols) != 3 or not all(c.strip() for c in cols) or not re.fullmatch(r"[0-9]+(\.[0-9]+)*[a-z]?", cols[1]):
            raise PixCaseError("%s:%d: a row is `case<TAB>owner slice<TAB>reason`" % (path, number))
        if cols[0] not in cases:
            raise PixCaseError("%s:%d: %s is not a case" % (path, number, cols[0]))
        if cols[0] in out:
            raise PixCaseError("%s:%d: %s is listed twice" % (path, number, cols[0]))
        out[cols[0]] = cols[1]
    return out


def read_cases(directory):
    """name -> read_case(), for every case in the directory; an empty directory or a stray file is an error."""
    out = {}
    try:
        entries = sorted(os.listdir(directory))
    except OSError as error:
        raise PixCaseError("%s: %s" % (directory, error))
    for entry in entries:
        out_case = read_case(os.path.join(directory, entry))
        out[out_case["name"]] = out_case
    if not out:
        raise PixCaseError("%s: no case" % directory)
    return out


def engines_of(case):
    """The engines whose recordings a case is compared with (analytic cases have none)."""
    return {"both": list(ENGINES), "chromium": ["chromium"], "firefox": ["firefox"], "analytic": []}[case["oracle"]]


def read_pins(path):
    """The pins: image, image_id, chromium, firefox, font {file: sha}, family {file: family}, flags {engine: [arg]},
    prefs {name: value}, env {engine: {name: value}}."""
    pins = {"font": {}, "family": {}, "flags": {e: [] for e in ENGINES}, "prefs": {}, "env": {e: {} for e in ENGINES}}
    try:
        with open(path, encoding="utf-8") as handle:
            lines = handle.read().split("\n")
    except OSError as error:
        raise PixCaseError("%s: %s" % (path, error))
    # The fonts a slice adds after the recordings were made are pinned beside PINS, in PINS.fonts, so that PINS (whose digest every
    # recording names) stays as it was: the recording checks each font file against its digest, which is what the pin is for.
    extra = path + ".fonts"
    if os.path.exists(extra):
        try:
            with open(extra, encoding="utf-8") as handle:
                for number, line in enumerate(handle.read().split("\n"), 1):
                    if not line or line.startswith("#"):
                        continue
                    parts = line.split("\t")
                    if parts[0] != "font" or len(parts) != 4:
                        raise PixCaseError("%s:%d: only `font FILE SHA256 FAMILY` lines are pinned here: %r" % (extra, number, line))
                    pins["font"][parts[1]] = parts[2]
                    pins["family"][parts[1]] = parts[3]
        except OSError as error:
            raise PixCaseError("%s: %s" % (extra, error))
    for number, line in enumerate(lines, 1):
        if not line or line.startswith("#"):
            continue
        parts = line.split("\t")
        where = "%s:%d" % (path, number)
        if parts[0] == "image" and len(parts) == 3:
            pins["image"], pins["image_id"] = parts[1], parts[2]
        elif parts[0] in ENGINES and len(parts) == 2:
            pins[parts[0]] = parts[1]
        elif parts[0] == "font" and len(parts) in (3, 4):
            pins["font"][parts[1]] = parts[2]
            if len(parts) == 4:
                pins["family"][parts[1]] = parts[3]
        elif parts[0] == "flag" and len(parts) == 3 and parts[1] in ENGINES:
            pins["flags"][parts[1]].append(parts[2])
        elif parts[0] == "pref" and len(parts) == 4 and parts[1] == "firefox":
            try:
                pins["prefs"][parts[2]] = json.loads(parts[3])
            except ValueError:
                raise PixCaseError("%s: the value of a pref is JSON: %r" % (where, parts[3]))
        elif parts[0] == "env" and len(parts) == 4 and parts[1] in ENGINES:
            pins["env"][parts[1]][parts[2]] = parts[3]
        else:
            raise PixCaseError("%s: not a pin line: %r" % (where, line))
    for key in ("image", "image_id", "chromium", "firefox"):
        if key not in pins:
            raise PixCaseError("%s: no %s pin" % (path, key))
    if not pins["font"]:
        raise PixCaseError("%s: no font pin" % path)
    return pins


def read_manifest(path):
    """[(engine, case, case_sha256, png_sha256, pins_sha256)], in file order; a malformed row is an error."""
    rows = []
    try:
        with open(path, encoding="utf-8") as handle:
            lines = handle.read().split("\n")
    except OSError as error:
        raise PixCaseError("%s: %s" % (path, error))
    seen = set()
    for number, line in enumerate(lines, 1):
        if not line or line.startswith("#"):
            continue
        parts = line.split("\t")
        if len(parts) != len(RECORD_COLUMNS) or parts[0] not in ENGINES or not NAME.match(parts[1]) or \
                any(not re.fullmatch(r"[0-9a-f]{64}", p) for p in parts[2:]):
            raise PixCaseError("%s:%d: not a manifest row: %r" % (path, number, line))
        if (parts[0], parts[1]) in seen:
            raise PixCaseError("%s:%d: %s %s is recorded twice" % (path, number, parts[0], parts[1]))
        seen.add((parts[0], parts[1]))
        rows.append(tuple(parts))
    return rows


def write_manifest(path, rows):
    """Write rows (as read_manifest gives them), sorted by engine then case, atomically."""
    for row in rows:
        if len(row) != len(RECORD_COLUMNS):
            raise PixCaseError("manifest row %r has %d columns" % (row, len(row)))
    out = ["# engine\tcase\tcase_sha256\tpng_sha256\tpins_sha256"]
    out += ["\t".join(row) for row in sorted(rows)]
    with open(path + ".new", "w", encoding="utf-8") as handle:
        handle.write("\n".join(out) + "\n")
    os.replace(path + ".new", path)
