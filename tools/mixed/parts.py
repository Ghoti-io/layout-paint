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
"""The generated pages of tools/mixed: a page is a tree of parts that real pages have, with properties drawn from a seed.

A page is data, {"mode", "view", "dpr", "p", "m", "c"}: `screen` or `print`, the viewport (or the page box, in print), the device pixel
ratio, the drawn knobs of the page, its margin boxes, and its parts. A part is {"k", "p", "c", "n"}: its kind, its drawn knobs {name: index
of the value}, the parts it holds and how much text it has. html_of() writes a page as HTML; nothing else makes any, so a page can be
shrunk as data and written again. The same seed gives the same page and the same bytes.

A knob is a name, what it applies to in the part (a selector after the part's own, or none), and values, each some declarations. Its name is
the property's, with what it applies to before it where that is not the part's own box.
"""
import random

WORDS = ("the river ran past an old mill and under a bridge of grey stone where boats were kept in winter while the "
         "people of the town came down on market days with baskets of bread apples and wool to sell").split()


def knob(name, *values, on="", only=None, prop=None):
    """`only`: "print" for what only a printed page shows. Values are of the property `prop`, or whole declarations when they hold a colon."""
    prop = prop or name
    return {"name": name, "on": on, "only": only,
            "values": [v if ":" in v else "%s:%s" % (prop, v) for v in values]}


# What every box takes. The first value of a knob is the plainest one: the shrinker goes to it.
BOX = [
    knob("margin", "20px", "-6px 12px", "10px 0 0 30px", "auto"),
    knob("padding", "10px", "4px 20px 12px 7px", "5%"),
    knob("border", "4px solid #246", "border:solid #a40;border-width:1px 6px 3px 9px", "6px double #084", "5px dashed #628", "7px inset #888"),
    knob("border-radius", "12px", "40px 8px", "50%", "30px/12px"),
    knob("background", "#fd8", "linear-gradient(90deg,#fc6,#6cf)", "radial-gradient(circle at 30% 40%,#fff,#7a9)",
         "background:#cde;background-clip:content-box", "background:repeating-linear-gradient(45deg,#dfd 0 8px,#bdb 8px 16px)"),
    knob("box-shadow", "6px 6px 0 #999", "inset 5px 5px 0 #b77", "0 0 0 4px #396"),
    knob("outline", "3px solid #c33", "outline:2px solid #33c;outline-offset:4px"),
    knob("opacity", "0.5"),
    knob("transform", "translate(12px,5px)", "rotate(4deg)", "scale(0.9)", "skewX(6deg)"),
    knob("clip-path", "inset(5px)", "circle(45%)", "polygon(0 0,100% 10%,95% 100%,4% 92%)"),
    knob("mask", "linear-gradient(90deg,#000,transparent)", "linear-gradient(#000 0 0) content-box"),
    knob("filter", "grayscale(1)", "drop-shadow(5px 5px 0 #a66)"),
    knob("mix-blend-mode", "multiply"),
    knob("overflow", "hidden", "clip"),
    knob("writing-mode", "vertical-rl", "vertical-lr", "sideways-lr"),
    knob("direction", "rtl"),
    knob("width", "70%", "240px", "max-content", "min-content"),
    knob("height", "90px", "min-height:120px", "max-height:60px"),
    knob("box-sizing", "border-box"),
    knob("position", "position:relative;left:10px;top:6px", "position:relative;z-index:2"),
    knob("float", "left", "right"),
    knob("clear", "both"),
    knob("display", "flow-root", "inline-block"),
    knob("text-align", "center", "right", "justify"),
    knob("line-height", "30px", "1.1"),
    knob("font-size", "22px", "12px"),
    knob("letter-spacing", "2px"),
    knob("word-spacing", "6px"),
    knob("text-indent", "30px", "-10px"),
    knob("text-decoration", "underline", "line-through #c00", "underline dotted 3px"),
    knob("text-transform", "uppercase"),
    knob("text-shadow", "2px 2px 0 #c96"),
    knob("white-space", "nowrap", "pre-wrap"),
    knob("break-inside", "avoid", only="print"),
    knob("break-before", "page", only="print"),
    knob("break-after", "avoid", only="print"),
    knob("orphans", "orphans:4;widows:4", only="print"),
    knob("box-decoration-break", "clone", only="print"),
]

FIRST_LETTER = [
    knob("letter-initial", "3", "2 1", on="::first-letter", prop="initial-letter"),
    knob("letter-float", "float:left;font-size:48px;line-height:48px", on="::first-letter"),
    knob("letter-background", "#fc9", on="::first-letter", prop="background"),
    knob("letter-border", "3px solid #a33", on="::first-letter", prop="border"),
    knob("letter-padding", "4px", on="::first-letter", prop="padding"),
    knob("letter-margin", "0 8px 0 0", on="::first-letter", prop="margin"),
    knob("line-first", "color:#a00;text-transform:uppercase", "background:#ffd", on="::first-line"),
]

# kind: its own knobs, and whether it holds other parts.
KINDS = {
    "header": ([knob("title-background", "linear-gradient(100deg,#0b3c5d,#58b09c)", on=" h1", prop="background"),
                knob("title-clip", "background:linear-gradient(90deg,#c00,#00c);background-clip:text;color:transparent", on=" h1"),
                knob("title-border", "border-bottom:3px solid #888", on=" h1"),
                knob("title-font", "38px/40px Lato", on=" h1", prop="font")], False),
    "text": (FIRST_LETTER + [knob("columns", "2")], False),
    "shape": ([knob("shape-outside", "circle()", "polygon(0 0,100% 50%,0 100%)", "inset(10px round 30px)", "ellipse(40% 50%)", on=" .f"),
               knob("shape-margin", "10px", on=" .f"),
               knob("shape-side", "float:right", on=" .f"),
               knob("shape-radius", "50%", on=" .f", prop="border-radius"),
               knob("shape-spacing", "8px 14px", on=" .f", prop="margin"),
               knob("shape-border", "5px solid #357", on=" .f", prop="border")] + FIRST_LETTER, False),
    "grid": ([knob("columns-template", "2fr 1fr", "repeat(auto-fill,minmax(110px,1fr))", "auto auto auto", prop="grid-template-columns"),
              knob("rows-auto", "80px", "minmax(40px,auto)", prop="grid-auto-rows"),
              knob("gap", "12px", "20px 4px"),
              knob("align-items", "center", "end"),
              knob("justify-items", "center"),
              knob("grid-flow", "dense", "column", prop="grid-auto-flow"),
              knob("item-span", "grid-column:span 2", "grid-row:span 2", on=" > :first-child"),
              knob("item-radius", "14px", on=" > *", prop="border-radius"),
              knob("item-padding", "8px", on=" > *", prop="padding"),
              knob("item-order", "-1", on=" > :last-child", prop="order"),
              knob("item-align", "end", on=" > :last-child", prop="align-self")], True),
    "flex": ([knob("flex-wrap", "wrap", "wrap-reverse"),
              knob("flex-direction", "row-reverse", "column"),
              knob("gap", "10px"),
              knob("justify-content", "space-between", "center"),
              knob("align-items", "center", "baseline"),
              knob("item-flex", "1 1 90px", "2 0 auto", on=" > *", prop="flex"),
              knob("item-margin", "margin-left:auto", on=" > :last-child"),
              knob("item-border", "2px solid #864", on=" > *", prop="border"),
              knob("item-order", "-1", on=" > :last-child", prop="order")], True),
    "table": ([knob("border-collapse", "collapse"),
               knob("border-spacing", "8px 3px"),
               knob("table-layout", "table-layout:fixed;width:100%"),
               knob("caption-side", "bottom"),
               knob("cell-border", "2px solid #579", "1px dashed #a55", on=" td", prop="border"),
               knob("cell-padding", "6px 10px", on=" td", prop="padding"),
               knob("cell-align", "middle", "bottom", on=" td", prop="vertical-align"),
               knob("cell-radius", "10px", on=" td", prop="border-radius"),
               knob("empty-cells", "hide"),
               knob("row-background", "#e4eefa", on=" tr:nth-child(even)", prop="background"),
               knob("head-background", "linear-gradient(90deg,#246,#7ac)", on=" thead", prop="background"),
               knob("column-width", "90px", on=" col:first-child", prop="width"),
               knob("row-break", "avoid", on=" tr", prop="break-inside", only="print")], True),
    "columns": ([knob("column-count", "3", "column-width:130px"),
                 knob("column-gap", "30px", "0"),
                 knob("column-rule", "3px solid #a63", "4px dotted #369"),
                 knob("column-fill", "column-fill:auto;height:150px"),
                 knob("column-span", "all", on=" > h2"),
                 knob("child-break", "avoid", on=" > *", prop="break-inside")], True),
    "formula": ([knob("math-display", "block", on=" math", prop="display"),
                 knob("math-size", "26px", on=" math", prop="font-size"),
                 knob("math-background", "#efe", on=" math", prop="background"),
                 knob("math-border", "2px solid #393", on=" math", prop="border"),
                 knob("math-padding", "6px", on=" math", prop="padding"),
                 knob("math-style", "compact", on=" math")], False),
    "svg": ([knob("svg-size", "width:60%;height:auto", "width:200px;height:60px", on=" svg"),
             knob("svg-place", "display:block;margin:auto", "float:right", "vertical-align:middle", on=" svg"),
             knob("svg-background", "#eef", on=" svg", prop="background"),
             knob("svg-border", "4px solid #558", on=" svg", prop="border"),
             knob("svg-radius", "20px", on=" svg", prop="border-radius"),
             knob("svg-padding", "9px", on=" svg", prop="padding"),
             knob("svg-stroke", "stroke:#a00;stroke-width:6;stroke-dasharray:14 5", on=" rect"),
             knob("svg-transform", "rotate(12deg)", on=" circle", prop="transform")], False),
    "placed": ([knob("inset", "left:20px;top:10px", "right:8px;bottom:8px", "inset:10px 30%", on=" > .a"),
                knob("placed-size", "width:120px", "width:40%;height:40px", on=" > .a"),
                knob("placed-order", "-1", on=" > .a", prop="z-index"),
                knob("placed-transform", "translate(-10%,20%)", on=" > .a", prop="transform"),
                knob("placed-radius", "16px", on=" > .a", prop="border-radius"),
                knob("placed-margin", "10px", on=" > .a", prop="margin"),
                knob("placed-border", "4px solid #161", on=" > .a", prop="border")], True),
    "sideways": ([knob("side-mode", "vertical-lr", "sideways-lr", "sideways-rl", on=" .s", prop="writing-mode"),
                  knob("side-size", "height:140px", on=" .s"),
                  knob("side-float", "left", on=" .s", prop="float"),
                  knob("text-orientation", "upright", on=" .s"),
                  knob("text-combine-upright", "all", on=" .s b"),
                  knob("side-border", "3px solid #a5a", on=" .s", prop="border")], False),
    "list": ([knob("list-style", "inside decimal", "square", "lower-alpha"),
              knob("item-margin", "6px 0", on=" li", prop="margin"),
              knob("item-background", "#eee", on=" li", prop="background"),
              knob("item-columns", "2", prop="columns"),
              knob("marker", "color:#c00;font-size:24px", on=" li::marker"),
              knob("counter", 'content:counter(list-item) ". ";color:#06c', on=" li::before")], False),
    "inline": ([knob("span-border", "3px solid #c60", on=" span", prop="border"),
                knob("span-padding", "3px 9px", on=" span", prop="padding"),
                knob("span-background", "linear-gradient(90deg,#ff9,#9ff)", on=" span", prop="background"),
                knob("span-radius", "9px", on=" span", prop="border-radius"),
                knob("span-margin", "0 12px", on=" span", prop="margin"),
                knob("span-break", "clone", on=" span", prop="box-decoration-break"),
                knob("span-align", "super", "middle", on=" span", prop="vertical-align"),
                knob("span-shadow", "3px 3px 0 #aaa", on=" span", prop="box-shadow"),
                knob("span-position", "position:relative;top:4px", on=" span")] + FIRST_LETTER, False),
    "note": ([knob("before", 'content:"";display:block;height:10px;background:#c55', on="::before"),
              knob("after", 'content:"end";float:right;background:#dd8', on="::after")], True),
}

# The margin boxes of a printed page; each is a part of the kind `margin-box`.
PLACES = ("top-left-corner", "top-left", "top-center", "top-right", "bottom-center", "bottom-right", "left-middle", "right-top", "bottom-right-corner")
MARGIN_BOX = [
    knob("margin", "6px"),
    knob("padding", "5px"),
    knob("border", "3px solid #246", "2px dashed #a40"),
    knob("border-radius", "14px", "50%"),
    knob("background", "#fc8", "linear-gradient(90deg,#fc6,#6cf)"),
    knob("size", "width:70px;height:30px", "width:50%", "height:100%"),
    knob("text-align", "right"),
    knob("vertical-align", "top", "bottom"),
    knob("outline", "2px solid #393"),
    knob("overflow", "hidden"),
    knob("writing-mode", "vertical-rl"),
    knob("font-size", "20px"),
    knob("content", 'content:counter(page) " of " counter(pages)', 'content:""', 'content:"mill"'),
]
PAGE = [
    knob("page-size", "480px 400px", "400px 560px"),
    knob("page-margin", "72px", "60px 40px 80px 90px"),
    knob("page-border", "4px solid #a85", prop="border"),
    knob("page-padding", "12px", prop="padding"),
    knob("page-background", "#f4f0e4", prop="background"),
    knob("first-margin", "margin-top:120px"),
]
ROOT = [
    knob("root-background", "#eef4ee", "linear-gradient(#fff,#cde)", on="html", prop="background"),
    knob("body-margin", "24px", on="body", prop="margin"),
    knob("body-background", "#fbf6ea", on="body", prop="background"),
    knob("body-mode", "vertical-rl", on="body", prop="writing-mode"),
    knob("body-direction", "rtl", on="body", prop="direction"),
    knob("body-columns", "2", on="body", prop="columns"),
]

# What a browser of the pins has not: knobs that are cut from a page before it is compared with that browser.
LACKS = {
    "chromium": {"screen": (), "print": ()},
    # It prints a group that is blended as a picture of one pixel for each CSS px, whose text is blurred.
    "firefox": {"screen": ("letter-initial",), "print": ("letter-initial", "mix-blend-mode", "orphans")},
}
# A family that fonts.css joins of several pinned files.
JOINED = ("STIX Two Text", "Lato Text")
LACKS_KINDS = {"chromium": (), "firefox": ("margin-box",)}
# Of a margin box. An outline applies to one by the list of css-page-3 (page-property-list), and Chromium draws none.
LACKS_MARGIN_BOX = {"chromium": ("outline",), "firefox": ()}


def knobs_of(kind, mode):
    if kind == "margin-box":
        return MARGIN_BOX
    if kind == "page":
        return ROOT + (PAGE if mode == "print" else [])
    own = KINDS[kind][0]
    names = {k["name"] for k in own}
    return [k for k in own + [b for b in BOX if b["name"] not in names] if k["only"] in (None, mode)]


def declarations():
    """[(kind, knob, property, value)] of every value of every knob, for a browser to say which it has."""
    out = []
    for kind in sorted(KINDS) + ["page"]:
        for k in knobs_of(kind, "print"):
            if kind != "page" or k in ROOT:
                for value in k["values"]:
                    for one in value.split(";"):
                        out.append((kind, k["name"]) + tuple(one.split(":", 1)))
    return sorted(set(out))


def draw(rng, kind, mode, share):
    out = {}
    for k in knobs_of(kind, mode):
        if rng.random() < share:
            out[k["name"]] = rng.randrange(len(k["values"]))
    return out


def part(rng, mode, depth, share):
    kind = rng.choice(sorted(KINDS))
    children = []
    if KINDS[kind][1] and depth < 2 and rng.random() < 0.7:
        children = [part(rng, mode, depth + 1, share) for _ in range(rng.choice((1, 1, 2, 3)))]
    return {"k": kind, "p": draw(rng, kind, mode, share), "c": children, "n": rng.randrange(1, 5)}


def page(seed, mode):
    """The page of a seed, for a screen or to be printed: two pages that have nothing to do with each other."""
    rng = random.Random("mixed %s %d" % (mode, seed))
    # Many pages with a few properties on a part, and some with many: a fault that hides another is found on the first kind.
    # A print has the ratio 1: browsers lay it out in whole px whatever the printer.
    share = rng.choice((0.04, 0.08, 0.08, 0.15))
    out = {"mode": mode, "view": [480, 640] if mode == "print" else [480, 900], "dpr": rng.choice((1, 1, 2, 1.25)) if mode == "screen" else 1,
           "p": draw(rng, "page", mode, 0.08), "m": [], "c": []}
    out["c"] = [part(rng, mode, 0, share) for _ in range(rng.randrange(2, 6))]
    if mode == "print":
        for place in PLACES:
            if rng.random() < 0.25:
                out["m"].append({"k": "margin-box", "at": place, "p": draw(rng, "margin-box", mode, 0.25), "c": [], "n": 1})
    return out


# ---- as HTML -----------------------------------------------------------------------------------------------------

def words(at, count):
    return " ".join(WORDS[(at * 7 + i) % len(WORDS)] for i in range(count))


def css(selector, wanted, knobs):
    """One rule for each thing that the drawn knobs apply to, in the order of the declarations."""
    rules, order = {}, []
    for k in knobs:
        if k["name"] in wanted:
            if k["on"] not in rules:
                rules[k["on"]] = []
                order.append(k["on"])
            rules[k["on"]].append(k["values"][wanted[k["name"]]])
    return "".join("%s%s{%s}\n" % (selector, on, ";".join(rules[on])) for on in order)


def held(p, name, sheet, default):
    """What a part that can hold others holds: its children, or text of its own."""
    if p["c"]:
        return [body_of(c, "%s-%d" % (name, i + 1), sheet, p["k"]) for i, c in enumerate(p["c"])]
    return default


def body_of(p, name, sheet, inside=None):
    n, kind = p["n"], p["k"]
    sheet.append(css("#" + name, p["p"], knobs_of(kind, "print")))
    at = sum(ord(c) for c in name) + n
    tag, inner = "div", ""
    if kind == "header":
        tag, inner = "header", '<h1 id="%s-t">%s</h1>%s' % (name, words(at, 2 + n).capitalize(), words(at + 3, 5))
    elif kind == "text":
        tag, inner = "p", words(at, 14 * n + 6).capitalize() + "."
    elif kind == "shape":
        inner = '<i class="f" id="%s-f"></i>%s.' % (name, words(at, 14 * n + 20).capitalize())
    elif kind in ("grid", "flex"):
        inner = "".join(held(p, name, sheet, []))
        inner += "".join('<div class="i" id="%s-i%d">%s</div>' % (name, i, words(at + i, 1 + (i * n) % 6)) for i in range(4 if not p["c"] else 2))
    elif kind == "table":
        cells = held(p, name, sheet, [])
        rows = []
        for r in range(n + 1):
            row = []
            for c in range(3):
                text = cells.pop(0) if cells else words(at + r * 3 + c, 1 + (r + c) % 4) if (r, c) != (1, 1) else ""
                row.append('<td id="%s-%d%d"%s>%s</td>' % (name, r, c, ' rowspan="2"' if r == 0 and c == 2 and n > 1 else "", text)
                           if not (n > 1 and r == 1 and c == 2) else "")
            rows.append("<tr>%s</tr>" % "".join(row))
        tag = "table"
        inner = "<caption>%s</caption><col><col><col><thead><tr><td>%s</td><td colspan=\"2\">%s</td></tr></thead><tbody>%s</tbody>" % (
            words(at, 3), words(at + 1, 1), words(at + 2, 2), "".join(rows))
    elif kind == "columns":
        inner = "<p>%s</p><h2>%s</h2>%s<p>%s</p>" % (words(at, 16 * n), words(at + 2, 3), "".join(held(p, name, sheet, [])), words(at + 4, 12 * n))
    elif kind == "formula":
        # No root, and no letter such as x, i or n: Chromium alone makes a root wider than its sign and its bar, and measures those letters upright.
        inner = ('%s <math id="%s-m"><mfrac><mrow><mi>a</mi><mo>+</mo><mi>b</mi></mrow><msup><mi>c</mi><mn>%d</mn></msup></mfrac>'
                 '<mo>=</mo><munderover><mo>&#x2211;</mo><mrow><mi>a</mi><mo>=</mo><mn>1</mn></mrow><mi>b</mi></munderover><msub><mi>c</mi><mi>a</mi></msub></math> %s'
                 % (words(at, 4), name, n + 1, words(at + 1, 8)))
    elif kind == "svg":
        inner = ('%s <svg id="%s-v" width="160" height="90" viewBox="0 0 160 90"><rect x="10" y="10" width="140" height="70" rx="12" fill="#9bd"/>'
                 '<circle cx="80" cy="45" r="%d" fill="#e96"/><path d="M20 70L80 20 140 70" fill="none" stroke="#333" stroke-width="3"/></svg> %s'
                 % (words(at, 3), name, 14 + 4 * n, words(at + 1, 9)))
    elif kind == "placed":
        inner = '%s%s<div class="a" id="%s-a">%s</div>' % (words(at, 10 + 6 * n), "".join(held(p, name, sheet, [])), name, words(at + 5, 3))
    elif kind == "sideways":
        inner = '%s <div class="s" id="%s-s">%s <b>%d</b> %s</div> %s' % (words(at, 6), name, words(at, 5), 10 + n, words(at + 1, 3 * n), words(at + 2, 8))
    elif kind == "list":
        tag, inner = "ol", "".join('<li id="%s-l%d">%s</li>' % (name, i, words(at + i, 2 + (i * 5) % 14)) for i in range(n + 1))
    elif kind == "inline":
        inner = '%s <span id="%s-o">%s <em id="%s-e">%s</em></span> %s' % (words(at, 6).capitalize(), name, words(at + 1, 6 * n), name, words(at + 2, 3), words(at + 3, 9))
    elif kind == "note":
        inner = "%s%s" % (words(at, 12 * n), "".join(held(p, name, sheet, [])))
    return '<%s class="%s" id="%s">%s</%s>' % (tag, kind, name, inner, tag)


BASE = """@font-face{font-family:Lato;src:url(/fonts/Lato-Medium.ttf)}
@font-face{font-family:STIXTwoMath;src:url(/fonts/STIXTwoMath-Regular.otf)}
html{scrollbar-width:none;font:16px/24px Lato;color:#223;print-color-adjust:exact}
body{margin:0}
@media print{main{overflow-x:clip}}
h1,h2,b{font-weight:400}
h1{margin:0;font-size:28px;line-height:34px}
h2{margin:0;font-size:20px;line-height:26px}
em,i{font-style:normal}
math{font-family:STIXTwoMath}
.f{float:left;width:100px;height:100px;background:#d95}
.grid{display:grid}
.flex{display:flex}
.i{background:#dde6ee}
.placed{position:relative;min-height:80px}
.a{position:absolute;background:#bd9}
.s{writing-mode:vertical-rl;height:110px;background:#ede}
"""


def cut_for(tree, engine):
    """(the page without what `engine` lacks, the names of what was cut)."""
    gone = set()

    def walk(p):
        lost = [n for n in p["p"] if n in LACKS[engine][tree["mode"]]]
        gone.update(lost)
        return dict(p, p={n: v for n, v in p["p"].items() if n not in lost}, c=[walk(c) for c in p["c"]])
    out = walk(tree)
    if out["m"] and "margin-box" in LACKS_KINDS[engine]:
        gone.add("margin-box")
        out["m"] = []
    for m in out["m"]:
        gone.update("margin-box " + n for n in m["p"] if n in LACKS_MARGIN_BOX[engine])
    out["m"] = [dict(m, p={n: v for n, v in m["p"].items() if n not in LACKS_MARGIN_BOX[engine]}) for m in out["m"]]
    return out, sorted(gone)


def without(tree, names):
    """The page without these kinds of parts (what they hold stays) and without these knobs, for a campaign that looks behind a known fault."""
    def walk(p):
        held = []
        for c in p["c"]:
            c = walk(c)
            held += c["c"] if c["k"] in names else [c]
        return dict(p, p={n: v for n, v in p["p"].items() if n not in names}, c=held)
    out = walk(tree)
    out["m"] = [walk(m) for m in tree["m"] if m["k"] not in names]
    return out


def html_of(tree):
    sheet = [BASE]
    knobs = {k["name"]: k for k in PAGE}
    if tree["mode"] == "print":
        page_rule = [knobs[n]["values"][v] for n, v in tree["p"].items() if n in knobs and n != "first-margin"]
        boxes = []
        for m in tree["m"]:
            wanted = [k["values"][m["p"][k["name"]]] for k in MARGIN_BOX if k["name"] in m["p"]]
            boxes.append("@%s{%s}" % (m["at"], ";".join((['content:"%s"' % words(len(m["at"]), 2)] if "content" not in m["p"] else []) + wanted)))
        sheet.append("@page{%s;\n%s}\n" % (";".join(["font:14px/18px Lato"] + page_rule), "\n".join(boxes)))
        if "first-margin" in tree["p"]:
            sheet.append("@page :first{%s}\n" % knobs["first-margin"]["values"][tree["p"]["first-margin"]])
    sheet.append(css("", tree["p"], ROOT))
    body = [body_of(p, "p%d" % (i + 1), sheet) for i, p in enumerate(tree["c"])]
    return '<!DOCTYPE html>\n<html lang="en">\n<meta charset="utf-8">\n<title>mixed</title>\n<style>\n%s</style>\n<body id="body">\n<main id="main">\n%s\n</main>\n</body>\n</html>\n' % (
        "".join(sheet), "\n".join(body))


# ---- the pairs ---------------------------------------------------------------------------------------------------

def possible(mode):
    """Every pair the declarations allow in `mode`, by name."""
    out = set()
    kinds = sorted(KINDS) + ["page"] + (["margin-box"] if mode == "print" else [])
    for kind in kinds:
        names = sorted(k["name"] for k in knobs_of(kind, mode))
        out.update("%s: %s + %s" % (kind, a, b) for i, a in enumerate(names) for b in names[i + 1:])
    for a in sorted(KINDS):
        for b in sorted(KINDS):
            out.add("%s, %s" % (a, b))
            if KINDS[a][1]:
                out.add("%s > %s" % (a, b))
    return out


def pairs_of(tree):
    out = set()

    def walk(p, kind):
        names = sorted(p["p"])
        out.update("%s: %s + %s" % (kind, a, b) for i, a in enumerate(names) for b in names[i + 1:])
        for i, c in enumerate(p["c"]):
            if kind != "page":
                out.add("%s > %s" % (kind, c["k"]))
            if i:
                out.add("%s, %s" % (p["c"][i - 1]["k"], c["k"]))
            walk(c, c["k"])
    walk(tree, "page")
    for m in tree["m"]:
        walk(m, "margin-box")
    return out
