#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io Layout Paint.
"""Check tools/pdf/print.c's tagging: check.py PRINT FONTS FONTS_DIR."""

import base64
import os
import re
import struct
import subprocess
import sys
import tempfile
import zlib



def png_bytes():
    """A red pixel."""
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    header = struct.pack(">IIBBBBB", 1, 1, 8, 2, 0, 0, 0)
    whole = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(b"\x00\xff\x00\x00"))
    return whole + chunk(b"IEND", b"")


PNG = "data:image/png;base64," + base64.b64encode(png_bytes()).decode()
IMG = '<img src="%s" width="20" height="20"' % PNG

GOOD = """<!DOCTYPE html><html lang="en-GB"><head><title>The   report</title>
<style>body { font-family: Lato } .gone { display: none }</style></head><body>
<h1>Figures <img src="PNG" width="20" height="20" alt="and pictures"></h1>
<p>PIC alt="A red square"> PIC alt="ignored" aria-label="A labelled square"> PIC alt=""> PIC aria-hidden="true">
<svg width="20" height="20"><title>A drawn circle</title><circle cx="10" cy="10" r="8"/></svg>
<span lang="fr">bonjour</span></p>
<h2>Lists</h2>
<ul><li>one</li><li><p>two</p></li></ul>
<table>
<tr><th>Corner</th><th>North</th><th colspan="2">South</th></tr>
<tr><th rowspan="0">Spring</th><td>1</td><td>2</td><td>3</td></tr>
<tr class="gone"><td>9</td></tr>
<tr><td>4</td><td>5</td><td>6</td></tr>
</table>
<table>
<thead><tr><th scope="row">A</th><th scope="colgroup">B</th></tr></thead>
<tfoot><tr><th scope="rowgroup">F</th><td>2</td></tr></tfoot>
<tbody><tr><th scope="col">C</th><td rowspan="9">1</td></tr></tbody>
</table>
<p><a href="https://example.com/a">Read <b>this</b></a> <a href="#top" aria-label="Back to the start">^</a>
<a href="https://example.com/b" title="The second page">PIC alt=""></a>
<a href="https://example.com/c">PIC alt="The third page"></a></p>
<p><img class="gone" src="nothing"></p>
<p></p>
<table>
<tr><th id="h1">N</th><th id="h2" headers="h1 h2">S</th></tr>
<tr><td headers=" h1  h1 ">1</td><td headers="h2 h1">2</td></tr>
</table>
<p><span class="gone" id="n1">A hidden <span>name</span></span> <span id="n2">and more</span></p>
<p>PIC aria-labelledby="n1 n2 nowhere" alt="unused"> PIC aria-labelledby="n2" alt="">
PIC aria-labelledby="nowhere" aria-label="Fallen back on"></p>
<p><a href="https://example.com/d" aria-labelledby="n1" aria-label="unused">x</a>
<a id="me" href="https://example.com/e" aria-label="Read" aria-labelledby="me n2">y</a></p>
<h2 aria-labelledby="n1">Unused</h2>
</body></html>""".replace("PNG", PNG).replace("PIC", IMG)


def page(body, lang=' lang="en"', title="<title>t</title>"):
    return ("<!DOCTYPE html><html%s><head>%s<style>body { font-family: Lato }</style></head><body>%s</body></html>"
            % (lang, title, body))


# name, document, what standard error says when --accessible refuses it
REFUSED = [
    ("language", page("<p>x</p>", lang=""), "no language"),
    ("title", page("<p>x</p>", title=""), "no title"),
    ("alt", page("<p>%s></p>" % IMG), "an image has no `alt` or `aria-label`"),
    ("blank-alt", page('<p>%s alt=" "></p>' % IMG), "an image has no `alt` or `aria-label`"),
    ("svg", page('<svg width="9" height="9"><rect width="9" height="9"/></svg>'), "an `svg` has no"),
    ("scope", page("<table><tr><td>1</td><td>2</td></tr><tr><td>3</td><th>x</th></tr></table>"),
     "a `th` heads neither its row nor its column: give it a `scope` (\"x\")"),
    ("short-row", page("<table><tr><td>1</td><td>2</td></tr><tr><td>3</td></tr></table>"), "PDF/UA: a table's cells do not fill its rows alike"),
    ("overlap", page('<table><tr><td>1</td><td rowspan="2">2</td></tr><tr><td colspan="2">3</td></tr></table>'),
     "PDF/UA: a table's cells do not fill its rows alike"),
    ("first-heading", page("<h2>x</h2>"), "PDF/UA: a heading level is skipped"),
    ("heading", page("<h1>x</h1><h3>y</h3>"), "PDF/UA: a heading level is skipped"),
    ("stray-item", page("<li>x</li>"), "PDF/UA: an element is not allowed where it is"),
    ("headers-nowhere", page('<table><tr><th>a</th></tr><tr><td headers="nowhere">1</td></tr></table>'),
     "`headers` names no `th` of its table"),
    ("headers-td", page('<table><tr><th>a</th><th>b</th></tr><tr><td id="d">1</td><td headers="d">2</td></tr></table>'),
     "`headers` names no `th` of its table"),
    ("headers-elsewhere", page('<table><tr><th id="o">a</th></tr><tr><td>1</td></tr></table>'
                               '<table><tr><th>b</th></tr><tr><td headers="o">2</td></tr></table>'),
     "`headers` names no `th` of its table"),
    ("link", page('<p><a href="https://example.com/">%s alt=""></a></p>' % IMG), "a link to https://example.com/ has no text"),
]


def run(program, fonts, directory, name, text, *options):
    source = os.path.join(directory, name + ".html")
    out = os.path.join(directory, name + ".pdf")
    with open(source, "w", encoding="utf-8") as f:
        f.write(text)
    if os.path.exists(out):
        os.remove(out)
    done = subprocess.run([program, "--uncompressed", *options, *fonts, source, out], capture_output=True, text=True,
                          timeout=120)
    data = b""
    if os.path.exists(out):
        with open(out, "rb") as f:
            data = f.read()
    return done, data


def objects(data):
    return re.findall(rb"\d+ 0 obj\b(.*?)\bendobj", data, re.S)


def elements(data):
    """(type, body) of each structure element, in the order they were written."""
    found = []
    for body in objects(data):
        if re.search(rb"/Type\s*/StructElem\b", body):
            found.append((re.search(rb"/S\s*/(\w+)", body).group(1).decode(), body))
    return found


def attribute(body, key):
    m = re.search(rb"/%s\s*(/\w+|\d+|\((?:\\.|[^\\)])*\))" % key.encode(), body)
    return m.group(1).decode("latin-1").strip("/()") if m else None


def files(program, fonts, expect):
    """Pictures in files: those under the document's directory are loaded, and nothing else."""
    with tempfile.TemporaryDirectory() as top:
        directory = os.path.join(top, "doc")
        for d in ("doc", "doc/sub", "images"):
            os.mkdir(os.path.join(top, d))
        for f in ["doc/pic.png", "doc/sub/a b.png", "outside.png", "images/pic.png"] + ["doc/n%d.png" % i for i in range(40)]:
            with open(os.path.join(top, f), "wb") as out:
                out.write(png_bytes())
        os.symlink("../outside.png", os.path.join(directory, "out.png"))
        os.symlink("..", os.path.join(directory, "up"))
        os.symlink("pic.png", os.path.join(directory, "in.png"))
        os.mkfifo(os.path.join(directory, "fifo"))
        inside = os.path.join(os.path.realpath(directory), "pic.png")
        fonts = [os.path.abspath(f) for f in fonts]
        program = os.path.abspath(program)

        def drawn(what, body, loaded, warned=None):
            done, data = run(program, fonts, directory, "files", page(body), "--accessible")
            expect(what + ": exit status", done.returncode, 0)
            expect(what + ": loaded", b"/Subtype /Image" in data, loaded)
            expect(what + ": warning " + repr(done.stderr), "an image is not loaded" in done.stderr,
                   not loaded if warned is None else warned)

        for url in ("pic.png", "sub/a%20b.png", "./sub/../pic.png", "pic.png?x#y", " pic.png ", "in.png"):
            drawn(url, '<p><img src="%s" alt="p"></p>' % url, True)
        for url in ("../outside.png", "%2e%2e/outside.png", "sub/..%2f..%2foutside.png", "out.png", "up/outside.png",
                    inside, "file://" + inside, "http://example.com/pic.png", "//example.com/pic.png", "/images/pic.png",
                    "sub", "fifo", "missing.png", "pic.png%00"):
            drawn(url, '<p><img src="%s" alt="p"></p>' % url, False)
        drawn("a background", '<div style="background-image: url(pic.png); width: 20px; height: 20px"></div>', True)
        drawn("an svg's picture", '<p><svg width="20" height="20" aria-label="s"><image href="pic.png" width="20" '
              'height="20"/></svg></p>', True)
        drawn("an svg's picture outside", '<p><svg width="20" height="20" aria-label="s"><image href="../outside.png" '
              'width="20" height="20"/></svg></p>', False)
        drawn("forty pictures", "<p>%s</p>" % "".join('<img src="n%d.png" alt="p">' % i for i in range(40)), True, False)

        # A document named with no directory is in the current one.
        done = subprocess.run([program, "--uncompressed", *fonts, "files.html", "bare.pdf"], cwd=directory,
                              capture_output=True, text=True, timeout=120)
        expect("a bare input name: exit status", done.returncode, 0)


def main():
    program, fonts = sys.argv[1], sys.argv[2:4]
    failures = []

    def expect(what, got, want):
        if got != want:
            failures.append("%s: got %r, want %r" % (what, got, want))

    # A `data:` picture goes to a directory of the run's own, never to a name anyone could know in /tmp, and nothing stays.
    digest = 0xcbf29ce484222325
    for byte in PNG.encode():
        digest = ((digest ^ byte) * 0x100000001b3) & 0xffffffffffffffff
    guessable = "/tmp/wpt-data-%016x.png" % digest
    if os.path.lexists(guessable):
        os.remove(guessable)
    with tempfile.TemporaryDirectory() as directory, tempfile.TemporaryDirectory() as temporary:
        os.environ["TMPDIR"] = temporary
        done, data = run(program, fonts, directory, "private", page('<p>' + IMG + ' alt="x"></p>'))
        expect("data picture: drawn", (done.returncode, b"/Subtype /Image" in data), (0, True))
        expect("data picture: no guessable file", os.path.lexists(guessable), False)
        expect("data picture: nothing left", os.listdir(temporary), [])
        del os.environ["TMPDIR"]

    with tempfile.TemporaryDirectory() as directory:
        done, data = run(program, fonts, directory, "good", GOOD, "--accessible")
        expect("good: exit status", (done.returncode, done.stderr), (0, ""))
        found = elements(data)
        of = lambda kind, key: [attribute(b, key) for t, b in found if t == kind]
        expect("scopes", sorted(of("TH", "Scope")), ["Column"] * 7 + ["Row"] * 3)
        expect("row spans", [v for v in of("TH", "RowSpan") + of("TD", "RowSpan") if v], ["2"])
        expect("column spans", [v for v in of("TH", "ColSpan") + of("TD", "ColSpan") if v], ["2"])
        expect("descriptions", sorted(v for v in of("Figure", "Alt") if v),
               sorted(["and pictures", "A red square", "A labelled square", "A drawn circle", "The third page",
                       "A hidden name and more", "and more", "Fallen back on"]))
        # `h1` is the header nothing heads and `h2` the one `h1` does.
        heads = {attribute(b, "ID"): "h2" if b"/Headers" in b else "h1" for t, b in found if t == "TH" and b"/ID" in b}
        named = sorted([heads.get(n.decode()) for n in re.findall(rb"\((.*?)\)", m.group(1))]
                       for m in (re.search(rb"/Headers\s*\[(.*?)\]", b, re.S) for _, b in found) if m)
        expect("headers", named, [["h1"], ["h1"], ["h2", "h1"]])
        titles = [attribute(b, "Title") for b in objects(data) if re.search(rb"/Title\b", b) and b"/Parent" in b]
        expect("a heading named by another element", "A hidden name" in titles, True)
        expect("an element's language", [attribute(b, "Lang") for t, b in found if t == "Span"], ["fr"])
        expect("list bodies", len([1 for t, _ in found if t == "LBody"]), 2)
        annotations = [attribute(b, "Contents") for b in objects(data) if re.search(rb"/Subtype\s*/Link\b", b)]
        expect("link descriptions", sorted(set(annotations)),
               sorted(["Read this", "Back to the start", "The second page", "The third page", "A hidden name",
                       "Read and more"]))
        expect("the pictures are drawn", b"/Subtype /Image" in data, True)
        for what, needle in (("the claim", b"pdfuaid:part"), ("the title", b">The report<"), ("the language", b"(en-GB)")):
            expect(what, needle in data, True)

        for name, text, message in REFUSED:
            done, data = run(program, fonts, directory, name, text, "--accessible")
            expect(name + ": exit status, file", (done.returncode, data), (2, b""))
            expect(name + ": message " + repr(done.stderr), message in done.stderr, True)
            done, data = run(program, fonts, directory, name, text)
            expect(name + " without --accessible: exit status, claim", (done.returncode, b"pdfuaid" in data), (0, False))

        # No family named, or one that is not in the table: the text is set all the same.
        done, data = run(program, fonts, directory, "fonts",
                         "<!DOCTYPE html><html lang=en><title>t</title><p>plain <code>code</code></p>", "--accessible")
        expect("default font", (done.returncode, done.stderr, b"/BaseFont" in data), (0, "", True))

        done, data = run(program, fonts, directory, "glyph", page("<p>\u65e5</p>"), "--accessible")
        expect("a character no font has", (done.returncode, data, "no font has a glyph for U+65E5" in done.stderr),
               (2, b"", True))
        expect("the writer's reason " + repr(done.stderr), "a font lacks a glyph the text asks for" in done.stderr, True)

        kept = os.path.join(directory, "kept.pdf")
        with open(kept, "wb") as f:
            f.write(b"as it was")
        subprocess.run([program, "--accessible", *fonts, os.path.join(directory, "glyph.html"), kept], capture_output=True,
                       timeout=120)
        left = b""
        if os.path.exists(kept):
            with open(kept, "rb") as f:
                left = f.read()
        expect("a file already there, after a refusal", left, b"as it was")

        done, data = run(program, fonts, directory, "options", page("<p>x</p>", lang="", title=""), "--accessible", "--lang",
                         "de", "--title", "Given")
        expect("--lang and --title", (done.returncode, b"(de)" in data, b">Given<" in data), (0, True, True))

    files(program, fonts, expect)

    for f in failures:
        print("check-print-pdf: " + f, file=sys.stderr)
    if failures:
        return 1
    print("check-print-pdf: %d refusals and the tagging of the accepted document are as expected" % len(REFUSED))
    return 0


if __name__ == "__main__":
    sys.exit(main())
