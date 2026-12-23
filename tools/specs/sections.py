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
"""Every section a ruling or a case cites resolves to a section of a pinned text.

Usage:
  sections.py check [RULINGS]       the self-test, then every citation in RULINGS (tools/pixels/rulings.tsv)
  sections.py show DRAFT            every numbered section of a pinned draft, as `number id title`
  sections.py resolve DRAFT SECTION what one citation resolves to
  sections.py locate DRAFT REGEX     the section of each line of a pinned draft that REGEX matches

A citation is `DRAFT §SECTION`: DRAFT is the name a pinned text has in tools/specs/DRAFTS_SHA256 or
tools/specs/OTHER_SHA256 without its `.bs` (css-inline-3, css2, quirks, mathml-core), or `design.md`, this library's design
document; SECTION is a section number (7.2, 10.6.1) or a heading's id (first-line-inheritance). A `§SECTION` that
no draft name precedes (`... and §7.5`) cites the draft last named in the same reason; one that no draft name
precedes at all, a draft that is not pinned, and a section that is not a heading of the draft each fail the check.

A number is the one Bikeshed gives the heading when it renders the draft: every <h2> to <h6> outside <pre>, <xmp>
and fenced code, and every Markdown heading (`Title {#id}` over a line of `=` or `-`, or `## Title`), counted in
order at its level, except a heading of class `no-num`. An id is the heading's own, an `oldids` one, or, for a
heading without one, the one Bikeshed makes from its text. design.md's numbers are its `## N.` headings.
"""

import hashlib
import html
import os
import re
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
SPECS = os.path.join(ROOT, "third_party", "specs")
MANIFESTS = [os.path.join(HERE, "DRAFTS_SHA256"), os.path.join(HERE, "OTHER_SHA256")]
DESIGN = os.path.join(ROOT, "documentation", "design.md")
RULINGS = os.path.join(ROOT, "tools", "pixels", "rulings.tsv")


class SectionError(Exception):
    pass


def pinned_names(manifests=MANIFESTS):
    """{name: sha256} of the pinned texts (css-inline-3.bs, quirks.bs)."""
    names = {}
    for path in manifests:
        with open(path, encoding="utf-8") as handle:
            for line in handle:
                if line.startswith("#") or not line.strip():
                    continue
                fields = line.rstrip("\n").split("\t")
                names[fields[1]] = fields[0]
    return names


HTML_HEADING = re.compile(r"<h([1-6])\b([^>]*)>", re.I)
ATTR = re.compile(r"""([a-zA-Z-]+)(?:\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s>]+)))?""")
MD_ID = re.compile(r"\{#([^}\s]+)\}\s*$")
MD_HASH = re.compile(r"^(#{1,6})\s+(.*?)\s*#*\s*$")
SETEXT = {"=": 2, "-": 3}


def _attrs(text):
    out = {}
    for m in ATTR.finditer(text):
        out[m.group(1).lower()] = m.group(2) if m.group(2) is not None else m.group(3) if m.group(3) is not None \
            else m.group(4) if m.group(4) is not None else ""
    return out


# Marks an id the heading does not give, made from its text; such an id that another one already has takes the
# first free `-2`, `-3`, ... after it, as the HTML Standard's build makes them.
AUTO = "\0"


def _plain(title):
    """A heading's text: Bikeshed's element shorthand `<{name}>` is the element's name, its type shorthand `<<type>>`
    the type in angle brackets; every other tag is dropped."""
    title = re.sub(r"<\{([^}<>]*)\}>", r"\1", title)
    title = re.sub(r"<<([^<>]*)>>", r"&lt;\1&gt;", title)
    return re.sub(r"<[^>]*>", "", title)


def _auto_id(title):
    """Bikeshed's id for a heading that gives none: its text, lowercased, with runs of anything but letters, digits
    and hyphens made one hyphen."""
    text = html.unescape(_plain(title)).lower()
    text = re.sub(r"[^a-z0-9-]+", "-", text).strip("-")
    return text


def bikeshed_headings(text):
    """[(level, id list, title, numbered, line index)] in document order, and {id: index of the heading it is under} for every
    other element's explicit id (an <li id>, a <dfn id>), which a `#id` citation may name."""
    # A comment is not in the draft; its newlines are kept so that line numbers stay.
    text = re.sub(r"<!--.*?-->", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    lines = text.split("\n")
    anchors = {}
    out = []
    skip_until = None
    fence = None
    i = 0
    while i < len(lines):
        line = lines[i]
        stripped = line.strip()
        if fence is not None:
            if stripped.startswith(fence):
                fence = None
            i += 1
            continue
        if skip_until is not None:
            if re.search(skip_until, line, re.I):
                skip_until = None
            i += 1
            continue
        if stripped.startswith("```") or stripped.startswith("~~~"):
            fence = stripped[:3]
            i += 1
            continue
        m = re.match(r"\s*<(pre|xmp|script|style)\b", line, re.I)
        if m and not re.search(r"</%s>" % m.group(1), line[m.end():], re.I):
            skip_until = r"</%s>" % m.group(1)
            i += 1
            continue
        if m:
            i += 1
            continue
        for a in re.finditer(r"<(?!h[1-6]\b)[a-zA-Z][a-zA-Z0-9]*\b[^>]*?\sid\s*=\s*(?:\"([^\"]+)\"|'([^']+)'|([^\s>]+))", line):
            anchors.setdefault(a.group(1) or a.group(2) or a.group(3), len(out) - 1)
        h = HTML_HEADING.search(line)
        if h and int(h.group(1)) >= 2:
            level = int(h.group(1))
            attrs = _attrs(h.group(2))
            # The title runs to </hN>, possibly over several lines.
            rest = line[h.end():]
            j = i
            while not re.search(r"</h%d>" % level, rest, re.I) and j + 1 < len(lines):
                j += 1
                rest += " " + lines[j]
            title = re.split(r"</h%d>" % level, rest, flags=re.I)[0].strip()
            ids = [attrs["id"]] if attrs.get("id") else [AUTO + _auto_id(title)]
            ids += [o for o in re.split(r"[\s,]+", attrs.get("oldids", "")) if o]
            out.append((level, ids, title, "no-num" not in attrs.get("class", "").split(), i))
            i = j + 1
            continue
        # A Markdown heading: `Title {#id}` over `===` or `---`, or `## Title {#id}`.
        if i + 1 < len(lines) and stripped and re.match(r"^(=+|-+)\s*$", lines[i + 1]) \
                and not stripped.startswith("<") and not re.match(r"^[-=*|]", stripped):
            level = SETEXT[lines[i + 1].strip()[0]]
            title = stripped
            mid = MD_ID.search(title)
            numbered = True
            if mid:
                title = title[:mid.start()].strip()
            if re.search(r"\.no-num\b", stripped) or "{.no-num" in stripped:
                numbered = False
            ids = [mid.group(1)] if mid else [AUTO + _auto_id(title)]
            out.append((level, ids, title, numbered, i))
            i += 2
            continue
        mh = MD_HASH.match(line)
        # A `# Title # {#id}` is not counted (the drafts pinned here number from their `##`), and its id may be named.
        if mh and len(mh.group(1)) == 1 and MD_ID.search(line):
            anchors.setdefault(MD_ID.search(line).group(1), len(out) - 1)
        if mh and len(mh.group(1)) >= 2:
            level = len(mh.group(1))
            title = mh.group(2)
            mid = MD_ID.search(title)
            if mid:
                title = title[:mid.start()].strip()
            ids = [mid.group(1)] if mid else [AUTO + _auto_id(title)]
            out.append((level, ids, title, ".no-num" not in line, i))
            i += 1
            continue
        i += 1
    return out, anchors


def number_headings(parsed):
    """{number: (id, title)} and {id: (number or None, title)} for Bikeshed's numbering: an <h2> is a top-level
    section, each deeper level counts within the one above it, and a no-num heading takes no number (nor does
    anything under it)."""
    headings, anchors = parsed
    taken = set(anchors)
    for _, ids, _, _, _ in headings:
        taken.update(i for i in ids if not i.startswith(AUTO))
    resolved = []
    for level, ids, title, numbered, line in headings:
        out = []
        for ident in ids:
            if ident.startswith(AUTO):
                base = ident[len(AUTO):]
                ident, n = base, 2
                while ident in taken:
                    ident, n = "%s-%d" % (base, n), n + 1
                taken.add(ident)
            out.append(ident)
        resolved.append((level, out, title, numbered, line))
    headings = resolved
    by_number = {}
    by_id = {}
    numbers = []
    counters = [0] * 7
    unnumbered_from = None
    for level, ids, title, numbered, _ in headings:
        if unnumbered_from is not None and level > unnumbered_from:
            number = None
        else:
            unnumbered_from = None
            if not numbered:
                unnumbered_from = level
                number = None
            else:
                counters[level] += 1
                for deeper in range(level + 1, 7):
                    counters[deeper] = 0
                number = ".".join(str(counters[k]) for k in range(2, level + 1))
        if number is not None:
            by_number[number] = (ids[0], html.unescape(_plain(title)))
        for ident in ids:
            by_id.setdefault(ident, (number, html.unescape(_plain(title))))
        numbers.append((number, html.unescape(_plain(title))))
    for ident, under in anchors.items():
        if ident not in by_id:
            by_id[ident] = numbers[under] if under >= 0 else (None, "(before the first section)")
    return by_number, by_id


def design_sections(path=DESIGN):
    by_number = {}
    by_id = {}
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            m = re.match(r"^##\s+(\d+)\.\s+(.*)$", line)
            if m:
                by_number[m.group(1)] = (m.group(2).strip(), m.group(2).strip())
    return by_number, by_id


# ReSpec's sections carry the id that Bikeshed's headings do: moved to the heading that opens the section.
RESPEC = re.compile(r"""<section\b[^>]*\bid="([^"]+)"[^>]*>\s*<h([2-6])(?=[\s>])""")


class Drafts:
    def __init__(self, specs=SPECS, manifests=MANIFESTS, design=DESIGN):
        self.specs = specs
        pinned = pinned_names(manifests)
        self.names = {os.path.splitext(n)[0]: n for n in pinned}
        self.hashes = pinned
        self.design = design
        self.cache = {}

    def known(self, draft):
        return draft == "design.md" or draft in self.names

    def sections(self, draft):
        if draft not in self.cache:
            if draft == "design.md":
                self.cache[draft] = design_sections(self.design)
            else:
                path = os.path.join(self.specs, self.names[draft])
                if not os.path.exists(path):
                    raise SectionError("%s is pinned but not in %s: run tools/specs/fetch.sh" % (draft, self.specs))
                with open(path, "rb") as handle:
                    data = handle.read()
                if hashlib.sha256(data).hexdigest() != self.hashes[self.names[draft]]:
                    raise SectionError("%s does not hash as pinned: run tools/specs/fetch.sh" % path)
                self.cache[draft] = number_headings(bikeshed_headings(RESPEC.sub(r'<h\2 id="\1"', data.decode("utf-8"))))
        return self.cache[draft]

    def resolve(self, draft, section):
        """(number, id, title) or None."""
        by_number, by_id = self.sections(draft)
        if section in by_number:
            ident, title = by_number[section]
            return section, ident, title
        if section in by_id:
            number, title = by_id[section]
            return number, section, title
        return None


# A reference to a section: `§7.2`, `§first-line-inheritance`, `#first-line-inheritance` or a bare `7.2` (`'s` and a
# sentence's closing period are not part of it).
REF = r"(?:§\s?(?:\d+(?:\.\d+)*|[A-Za-z][A-Za-z0-9-]*[A-Za-z0-9])|#[a-z][a-z0-9-]*[a-z0-9]|\d+(?:\.\d+)*(?![\d.]*\s?(?:px|em|%)))"
# What names a draft: a CSS shortname with its level (css-inline-3, cssom-view-1, motion-1, mediaqueries-5), css2 (and its older
# spellings CSS2, CSS 2, CSS 2.2, which the check refuses), a chapter of SVG 2 (svg2-paths), mathml-core, and html, quirks and
# design.md when a reference follows.
DRAFT = r"(?P<draft>\b(?:css[a-z0-9]*(?:-[a-z0-9]+)*-\d+|filter-effects-\d+|compositing-\d+|fill-stroke-\d+|motion-\d+|mediaqueries-\d+|svg2-[a-z]+|mathml-core|css2|CSS ?2(?:\.[12])?|html|HTML|quirks|design\.md)\b)"
# A draft and the references that follow it, joined by `and`, `or` and commas: `css-inline-3 #a and #b`, `css2 §9.1.1
# and §10.1`.
CHAIN = re.compile(DRAFT + r"(?P<refs>(?:[ ,]+(?:and |or )?" + REF + r"(?=[\s,.;:)'\"]|$))*)")
ONE_REF = re.compile(r"[ ,]*(?:and |or )?(" + REF + r")")
BARE = re.compile(r"(?<![\w#])§\s?(\d+(?:\.\d+)*|[A-Za-z][A-Za-z0-9-]*[A-Za-z0-9])")
NEEDS_REF = re.compile(r"^(?:css[a-z0-9]*(?:-[a-z0-9]+)*-\d+|filter-effects-\d+|compositing-\d+|fill-stroke-\d+|motion-\d+|mediaqueries-\d+|mathml-core|css2)$")


def citations(reason):
    """[(draft or None, section, problem or None)] in the order the reason gives them. A draft named with no
    reference after it is a citation of no section (a problem); a `§SECTION` no draft name precedes cites the draft
    last named in the reason."""
    out = []
    taken = []
    last = None
    for m in CHAIN.finditer(reason):
        draft = m.group("draft")
        refs = [r.group(1) for r in ONE_REF.finditer(m.group("refs"))] if m.group("refs") else []
        if not refs:
            if NEEDS_REF.match(draft):
                out.append((m.start(), draft, None, "%s is cited with no section (write `%s §SECTION`)" % (draft, draft)))
                last = draft
            continue
        problem = None
        if draft != draft.lower() or " " in draft or draft.startswith("CSS2"):
            problem = "%s: write the draft's name as it is pinned (css2, html)" % draft
        canonical = "css2" if draft.replace(" ", "").upper().startswith("CSS2") else draft.lower()
        for ref in refs:
            section = ref.lstrip("§#").strip()
            bare = None if ref[0] in "§#" else "%s %s: write a section number as `%s §%s`" % (draft, section, canonical,
                                                                                            section)
            out.append((m.start(), canonical, section, problem or bare))
        taken.append((m.start(), m.end()))
        last = canonical
        # A later bare § belongs to the last draft before it; handled below in order.
    for b in BARE.finditer(reason):
        if any(start <= b.start() < end for start, end in taken):
            continue
        prior = [c for c in out if c[0] < b.start() and c[1] is not None]
        draft = prior[-1][1] if prior else None
        out.append((b.start(), draft, b.group(1), None))
    out.sort(key=lambda c: c[0])
    return [(d, s, p) for _, d, s, p in out]


def check_rulings(path, drafts):
    """The problems with every citation in a rulings file, each naming its line."""
    problems = []
    count = 0
    with open(path, encoding="utf-8") as handle:
        for number, line in enumerate(handle, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) != 5:
                problems.append("%s:%d: a ruling is five tab-separated fields" % (os.path.basename(path), number))
                continue
            where = "%s:%d (%s %s %s)" % (os.path.basename(path), number, parts[0], parts[1], parts[2])
            for draft, section, problem in citations(parts[4]):
                count += 1
                if problem is not None:
                    problems.append("%s: %s" % (where, problem))
                elif draft is None:
                    problems.append("%s: §%s names no draft, and none is named before it" % (where, section))
                elif not drafts.known(draft):
                    problems.append("%s: %s §%s: %s is not a pinned draft (tools/specs/DRAFTS_SHA256, OTHER_SHA256)"
                                    % (where, draft, section, draft))
                elif drafts.resolve(draft, section) is None:
                    problems.append("%s: %s §%s is not a section of the pinned %s" % (where, draft, section, draft))
    return count, problems


def selftest(drafts):
    """Plant each kind of bad citation in a one-ruling file and require the check to fail on it; the control, a
    citation of each form that resolves, must pass. Returns the failures of the self-test itself."""
    good = ("css-backgrounds-3 §2.4 and §background-repeat; css-pseudo-4 §highlight-painting; "
            "filter-effects-2 §backdrop-filter-operation; css-color-4 §14.2.1; design.md §2's rule; mathml-core §fractions-mfrac")
    plants = {
        "a section number past the draft's": "css-backgrounds-3 §97.2: no such section",
        "a heading id the draft lacks": "css-pseudo-4 §highlight-paintin: misspelled",
        "a heading id MathML Core lacks": "mathml-core §fractions-mfracs: misspelled",
        "a draft that is not pinned": "css-values-3 §5: an older level",
        "a draft named with no section": "filter-effects-2: the backdrop",
        "a bare § with no draft before it": "the line height, §10.6.1",
        "a continuation past the draft's sections": "css-backgrounds-3 §2.4 and §2.99",
        "a design.md section that does not exist": "design.md §99",
    }
    failures = []
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "rulings.tsv")

        def run(reason):
            with open(path, "w", encoding="utf-8") as handle:
                handle.write("case\ta\twidth\tchromium\t%s\n" % reason)
            return check_rulings(path, drafts)

        count, problems = run(good)
        if count != 7 or problems:
            failures.append("the control (%d citations) was refused: %s" % (count, "; ".join(problems) or "too few"))
        for name, reason in plants.items():
            _, problems = run(reason)
            if not problems:
                failures.append("planted %s (%r): not caught" % (name, reason))
    return len(plants), failures


def main(argv):
    try:
        drafts = Drafts()
        if len(argv) in (2, 3) and argv[1] == "check":
            planted, failures = selftest(drafts)
            for failure in failures:
                print("sections self-test: %s" % failure, file=sys.stderr)
            if failures:
                return 1
            path = argv[2] if len(argv) == 3 else RULINGS
            count, problems = check_rulings(path, drafts)
            for problem in problems:
                print("sections: %s" % problem, file=sys.stderr)
            if problems:
                print("sections: FAILED: %d of %d citations do not resolve" % (len(problems), count), file=sys.stderr)
                return 1
            print("sections: %d planted bad citations caught, control accepted; all %d citations in %s resolve to a "
                  "pinned section" % (planted, count, os.path.relpath(path, ROOT)))
            return 0
        if len(argv) == 3 and argv[1] == "show":
            by_number, _ = drafts.sections(argv[2])
            for number in sorted(by_number, key=lambda n: [int(p) for p in n.split(".")]):
                print("%s\t%s\t%s" % (number, by_number[number][0], by_number[number][1]))
            return 0
        if len(argv) == 4 and argv[1] == "locate":
            # The section each line holding TEXT (a regular expression, case ignored) is in.
            with open(os.path.join(drafts.specs, drafts.names[argv[2]]), encoding="utf-8") as handle:
                text = handle.read()
            headings, _ = bikeshed_headings(text)
            by_number, _ = number_headings((headings, {}))
            index = {}
            for number, (ident, _) in by_number.items():
                index[ident] = number
            headings = [(h[0], [i.replace(AUTO, "") for i in h[1]], h[2], h[3], h[4]) for h in headings]
            found = 1
            for n, line in enumerate(text.split("\n")):
                if re.search(argv[3], line, re.I):
                    under = [h for h in headings if h[4] <= n]
                    h = under[-1] if under else None
                    print("%d\t%s\t%s\t%s" % (n + 1, index.get(h[1][0], "-") if h else "-", h[1][0] if h else "-",
                                               line.strip()[:100]))
                    found = 0
            return found
        if len(argv) == 4 and argv[1] == "resolve":
            got = drafts.resolve(argv[2], argv[3])
            if got is None:
                print("%s §%s: no such section" % (argv[2], argv[3]), file=sys.stderr)
                return 1
            print("%s\t%s\t%s" % (got[0] or "-", got[1], got[2]))
            return 0
    except SectionError as error:
        print("sections: %s" % error, file=sys.stderr)
        return 1
    print(__doc__.split("\n\n")[1], file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
