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
"""The pictures the pixel corpus draws, made here and by nothing else.

Usage:
  images.py DIR           write every image into DIR (made if missing)
  images.py --check DIR   fail unless DIR holds exactly these bytes, file for file

Nothing is fetched: each picture is made from its description, byte by byte, with the standard library. A case that
draws one names it and its SHA-256 in `<meta name="pixel-image" content="NAME SHA256">`, so the case's own hash, which
the recordings carry, pins the picture, and a picture cannot change under a recording.

The pictures are small and asymmetric, so that a flip, a quarter turn, a wrong crop or a wrong scale each shows:

  quad-8x6.png     8 by 6: four flat quadrants (red, green, blue, yellow, top-left first) with a white pixel at the
                   top-left corner and a black one at the top-right corner
  wide-12x4.png    12 by 4: three flat bands left to right (cyan, magenta, orange), a white pixel at the top-left corner
  tall-4x12.png    4 by 12: three flat bands top to bottom (cyan, magenta, orange), a white pixel at the top-left corner
  tile-4x4.png     4 by 4: a pattern in which every pixel is told from its neighbours and from its mirror image
  dot-1x1.png      1 by 1: one opaque green pixel
  alpha-8x8.png    8 by 8: blue with an alpha ramp from 0 at the left to 255 at the right (straight alpha)
  frame-12x12.png  12 by 12, RGBA: blue, nine pieces of a 3 pixel slice told apart by alpha (a mask border image): corners 0, 64, 128 and
                   192 (top-left clockwise), edges 100 (top), 140 (right), 180 (bottom) and 220 (left), an opaque middle
  ramp-16x16.png   16 by 16: a diagonal gray ramp, for what a filter does between pixels
  turned-6x4.png   6 by 4 with an EXIF orientation of 6 (turned a quarter clockwise on show): quad-like quadrants
  dense-300x2.png  300 by 2: 2 dppx resolution tag (pHYs 2x): natural size 150 by 1 under `from-image`
  rgb16-4x4.png   4 by 4, 16 bits per sample, RGB: four flat steps whose low bytes differ
  anim-cover-4x4.png  4 by 4, an animated PNG with a cover frame: the static image (what a viewer that does not play it shows) is
                   green, and the three frames of the animation are red, blue, then yellow; each has a white pixel at its top-left
  anim-plain-4x4.png  4 by 4, an animated PNG with no cover frame: its three frames are red, blue, then yellow, the first of them
                   the image data itself
  p3-icc-8x6.png   the quad's layout in (200, 80, 40), (40, 160, 60), (30, 60, 220) and (128, 128, 128), with an ICC profile of
                   Display P3 primaries and a gamma of 2.2
  p3-icc16-8x6.png the same at 16 bits per sample
  p3-chrm-8x6.png  the same samples with no profile: a cHRM chunk of Display P3's primaries and a gAMA of 1/2.2
  linear-8x6.png   the same samples with a gAMA of 1: linear light over sRGB's primaries
  srgb-8x6.png     the same samples with an sRGB chunk
"""

import base64
import os
import struct
import sys
import zlib

NAMES = ("quad-8x6.png", "wide-12x4.png", "tall-4x12.png", "tile-4x4.png", "dot-1x1.png", "alpha-8x8.png", "ramp-16x16.png",
         "turned-6x4.png", "dense-300x2.png", "rgb16-4x4.png", "nine-12x12.png", "anim-cover-4x4.png", "anim-plain-4x4.png",
         "frame-12x12.png",
         "p3-icc-8x6.png", "p3-icc16-8x6.png", "p3-chrm-8x6.png", "linear-8x6.png", "srgb-8x6.png", "pq-8x8.png",
         "both.svg", "flat.svg", "ratio.svg", "width-only.svg", "fixed.svg", "ramp.svg", "defs.svg", "param.svg",
         "cmyk.jpg")


# A 40 by 20 baseline CMYK JPEG with no profile, four vertical stripes of ten: cyan 200, magenta 200, yellow 200, and
# (40, 80, 120, 100), as an Adobe file holds them. Held whole, since the standard library writes no JPEG.
CMYK_JPEG = (
    "/9j/7gAOQWRvYmUAZAAAAAAA/9sAQwABAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEB"
    "AQEBAQEBAQEBAQEB/8AAFAgAFAAoBEMRAE0RAFkRAEsRAP/EAB8AAAEFAQEBAQEBAAAAAAAAAAABAgMEBQYHCAkKC//EALUQAAIB"
    "AwMCBAMFBQQEAAABfQECAwAEEQUSITFBBhNRYQcicRQygZGhCCNCscEVUtHwJDNicoIJChYXGBkaJSYnKCkqNDU2Nzg5OkNERUZH"
    "SElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6g4SFhoeIiYqSk5SVlpeYmZqio6Slpqeoqaqys7S1tre4ubrCw8TFxsfIycrS09TV"
    "1tfY2drh4uPk5ebn6Onq8fLz9PX29/j5+v/aAA4EQwBNAFkASwAAPwD+bev7+K/v4r+/iv8ASw/4N/v+URv7Jf8A3Xj/ANaZ+M1f"
    "5p//AAcA/wDKXL9rT/ug/wD6zN8GaKK/ZCv2Q/4NKv8Am/8A/wC7Vf8A35Cv43/+DtX/AJsA/wC7qv8A32+ivL/jP/yTXxJ/3B//"
    "AE/6VX9QH7Zv/JtfxI/7k/8A9T3wtX8v/wCxl/ycp8N/+5w/9QLxTXxv/wAFAP8Ak0b4tf8Ach/+rN8GV8H1+D9fvBX809f5f9f1"
    "AV/eBX9kFf6WH/Bv9/yiN/ZL/wC68f8ArTPxmr/NP/4OAf8AlLl+1p/3Qf8A9Zm+DNFFfshX7If8GlX/ADf/AP8Adqv/AL8hX8b/"
    "APwdq/8ANgH/AHdV/wC+30V5f8Z/+Sa+JP8AuD/+n/Sq/qA/bN/5Nr+JH/cn/wDqe+Fq/l//AGMv+TlPhv8A9zh/6gXimvjf/goB"
    "/wAmjfFr/uQ//Vm+DK+D6/B+v3gr+aev8v8Ar+oCv7wK/sgr/Sw/4N/v+URv7Jf/AHXj/wBaZ+M1f5p//BwD/wApcv2tP+6D/wDr"
    "M3wZoor9kK/ZD/g0q/5v/wD+7Vf/AH5Cv43/APg7V/5sA/7uq/8Afb6K8v8AjP8A8k18Sf8AcH/9P+lV/UB+2b/ybX8SP+5P/wDU"
    "98LV/L/+xl/ycp8N/wDucP8A1AvFNfG//BQD/k0b4tf9yH/6s3wZXwfX4P1+8FfzT1//2Q==")


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)


def png(width, height, rows, color_type=2, depth=8, extra=()):
    """`rows` is a list of height rows, each a list of width pixels, each a tuple of samples; `extra` are (type, data)
    chunks placed before the image data."""
    raw = bytearray()
    for row in rows:
        raw.append(0)  # filter type None
        for px in row:
            for s in px:
                raw += bytes([s]) if depth == 8 else struct.pack(">H", s)
    out = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, depth, color_type, 0, 0, 0))
    for kind, data in extra:
        out += chunk(kind, data)
    return out + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")


def quad():
    red, green, blue, yellow = (255, 0, 0), (0, 160, 0), (0, 0, 255), (255, 255, 0)
    rows = []
    for y in range(6):
        row = []
        for x in range(8):
            row.append(((red if x < 4 else green) if y < 3 else (blue if x < 4 else yellow)))
        rows.append(row)
    rows[0][0] = (255, 255, 255)
    rows[0][7] = (0, 0, 0)
    return png(8, 6, rows)


def bands(width, height, horizontal):
    colors = [(0, 200, 200), (200, 0, 200), (255, 140, 0)]
    rows = []
    for y in range(height):
        row = []
        for x in range(width):
            i = (x * 3 // width) if horizontal else (y * 3 // height)
            row.append(colors[i])
        rows.append(row)
    rows[0][0] = (255, 255, 255)
    return png(width, height, rows)


def tile():
    # Sixteen pixels, each a color of its own, so no flip, shift or transposition maps the tile onto itself.
    palette = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0), (0, 255, 255), (255, 0, 255), (0, 0, 0), (255, 255, 255),
               (128, 0, 0), (0, 128, 0), (0, 0, 128), (128, 128, 0), (0, 128, 128), (128, 0, 128), (128, 128, 128), (255, 128, 0)]
    return png(4, 4, [[palette[y * 4 + x] for x in range(4)] for y in range(4)])


def dot():
    return png(1, 1, [[(0, 160, 0)]])


def alpha():
    return png(8, 8, [[(0, 0, 255, x * 255 // 7) for x in range(8)] for y in range(8)], color_type=6)


def ramp():
    return png(16, 16, [[(v, v, v) for v in [(x + y) * 255 // 30 for x in range(16)]] for y in range(16)])


def turned():
    # Stored 6 by 4; EXIF orientation 6 turns it a quarter clockwise on show, so it is shown 4 by 6.
    red, green, blue, yellow = (255, 0, 0), (0, 160, 0), (0, 0, 255), (255, 255, 0)
    rows = [[(red if x < 3 else green) if y < 2 else (blue if x < 3 else yellow) for x in range(6)] for y in range(4)]
    rows[0][0] = (255, 255, 255)
    # An eXIf chunk: a TIFF header (big endian), one IFD entry, Orientation (0x0112) = 6.
    exif = b"MM\x00\x2a\x00\x00\x00\x08" + struct.pack(">H", 1) + struct.pack(">HHI", 0x0112, 3, 1) + struct.pack(">HH", 6, 0) + b"\x00\x00\x00\x00"
    return png(6, 4, rows, extra=[(b"eXIf", exif)])


def dense():
    # 300 by 2 with a pHYs of 2 dppx (about 5669 pixels per metre... that is 144 dpi; 2 dppx is 192 dpi: 7559 per metre).
    rows = [[((x * 255 // 299), 0, 255 - (x * 255 // 299)) for x in range(300)] for y in range(2)]
    return png(300, 2, rows, extra=[(b"pHYs", struct.pack(">IIB", 7559, 7559, 1))])


def rgb16():
    steps = [0x0000, 0x0101, 0x8000, 0xFFFF]
    return png(4, 4, [[(steps[(x + y) % 4], steps[(x * 3 + y) % 4], steps[x % 4]) for x in range(4)] for y in range(4)], depth=16)


def nine():
    # 12 by 12: three cells by three of 4 pixels, each its own look: corners flat and different, edges striped across
    # their length (two pixels of one color, two of another) so that a tile and a stretch can be told apart, the middle
    # flat with one dark pixel in its first corner.
    colors = {(0, 0): (255, 0, 0), (2, 0): (0, 160, 0), (0, 2): (0, 0, 255), (2, 2): (255, 255, 0)}
    rows = []
    for y in range(12):
        row = []
        for x in range(12):
            cx, cy = x // 4, y // 4
            if (cx, cy) in colors:
                row.append(colors[(cx, cy)])
            elif cy == 0:
                row.append((0, 0, 0) if x % 4 < 2 else (200, 200, 200))
            elif cy == 2:
                row.append((128, 0, 128) if x % 4 < 2 else (255, 128, 0))
            elif cx == 0:
                row.append((0, 255, 255) if y % 4 < 2 else (0, 128, 128))
            elif cx == 2:
                row.append((255, 0, 255) if y % 4 < 2 else (255, 150, 200))
            else:
                row.append((0, 0, 0) if (x, y) == (4, 4) else (255, 200, 120))
        rows.append(row)
    return png(12, 12, rows)


def frame():
    corners = {(0, 0): 0, (2, 0): 64, (2, 2): 128, (0, 2): 192}
    edges = {(1, 0): 100, (2, 1): 140, (1, 2): 180, (0, 1): 220}
    rows = []
    for y in range(12):
        row = []
        for x in range(12):
            # the 3 pixel slice: the pieces are the first three and the last three columns and rows; the middle is the six between
            cx = 0 if x < 3 else (2 if x >= 9 else 1)
            cy = 0 if y < 3 else (2 if y >= 9 else 1)
            cell = (cx, cy)
            a = corners.get(cell, edges.get(cell, 255))
            row.append((0, 0, 255, a))
        rows.append(row)
    return png(12, 12, rows, color_type=6)


def solid4(color):
    return [[(255, 255, 255) if (x, y) == (0, 0) else color for x in range(4)] for y in range(4)]


def pixel_data(rows):
    raw = bytearray()
    for row in rows:
        raw.append(0)
        for px in row:
            raw += bytes(px)
    return zlib.compress(bytes(raw), 9)


def frame_control(sequence):
    # a 4 by 4 frame at the origin, shown for a second, disposed to none and blended over nothing
    return chunk(b"fcTL", struct.pack(">IIIIIHHBB", sequence, 4, 4, 0, 0, 1, 1, 0, 0))


def animated(cover):
    red, green, blue, yellow = solid4((255, 0, 0)), solid4((0, 160, 0)), solid4((0, 0, 255)), solid4((255, 208, 0))
    out = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 4, 4, 8, 2, 0, 0, 0)) + chunk(b"acTL", struct.pack(">II", 3, 0))
    if cover:
        # the image data is not a frame: no frame control precedes it
        return (out + chunk(b"IDAT", pixel_data(green)) + frame_control(0) + chunk(b"fdAT", struct.pack(">I", 1) + pixel_data(red)) +
                frame_control(2) + chunk(b"fdAT", struct.pack(">I", 3) + pixel_data(blue)) + frame_control(4) +
                chunk(b"fdAT", struct.pack(">I", 5) + pixel_data(yellow)) + chunk(b"IEND", b""))
    return (out + frame_control(0) + chunk(b"IDAT", pixel_data(red)) + frame_control(1) +
            chunk(b"fdAT", struct.pack(">I", 2) + pixel_data(blue)) + frame_control(3) + chunk(b"fdAT", struct.pack(">I", 4) + pixel_data(yellow)) +
            chunk(b"IEND", b""))


def svg(attributes):
    """An SVG image of a green square, a blue circle's bounding square and a red corner: sharp edges on whole px."""
    return ('<svg xmlns="http://www.w3.org/2000/svg" %s><rect x="0" y="0" width="40" height="20" fill="#080"/>'
            '<rect x="0" y="0" width="10" height="10" fill="#c00"/><rect x="20" y="10" width="20" height="10" fill="#00c"/></svg>\n'
            % attributes).encode("ascii")


MAKERS = {"anim-cover-4x4.png": lambda: animated(True), "anim-plain-4x4.png": lambda: animated(False), "nine-12x12.png": nine, "quad-8x6.png": quad, "wide-12x4.png": lambda: bands(12, 4, True), "tall-4x12.png": lambda: bands(4, 12, False),
          "tile-4x4.png": tile, "dot-1x1.png": dot, "alpha-8x8.png": alpha, "frame-12x12.png": frame, "ramp-16x16.png": ramp, "turned-6x4.png": turned,
          "dense-300x2.png": dense, "rgb16-4x4.png": rgb16,
          "cmyk.jpg": lambda: base64.b64decode(CMYK_JPEG)}


def patches(depth=8, extra=()):
    colors = ((200, 80, 40), (40, 160, 60), (30, 60, 220), (128, 128, 128))
    scale = 1 if depth == 8 else 257
    rows = [[tuple(s * scale for s in colors[(y >= 3) * 2 + (x >= 4)]) for x in range(8)] for y in range(6)]
    return png(8, 6, rows, depth=depth, extra=extra)


def icc_display_p3():
    """A version 2 matrix/TRC display profile: Display P3's primaries adapted to D50 (Bradford), a gamma of 2.2."""
    def fixed(v):
        return struct.pack(">i", int(round(v * 65536)))

    def xyz(x, y, z):
        return b"XYZ \0\0\0\0" + fixed(x) + fixed(y) + fixed(z)

    curve = b"curv\0\0\0\0" + struct.pack(">IH", 1, int(round(2.2 * 256))) + b"\0\0"
    text = b"Display P3, gamma 2.2\0"
    desc = b"desc\0\0\0\0" + struct.pack(">I", len(text)) + text + b"\0" * (4 + 4 + 2 + 1 + 67)
    desc += b"\0" * (-len(desc) % 4)
    cprt = b"text\0\0\0\0none\0\0\0\0"
    tags = ((b"desc", desc), (b"cprt", cprt), (b"wtpt", xyz(0.9642, 1.0, 0.8249)), (b"rXYZ", xyz(0.515121, 0.241196, -0.001053)),
            (b"gXYZ", xyz(0.291977, 0.692245, 0.041885)), (b"bXYZ", xyz(0.157104, 0.066574, 0.784073)), (b"rTRC", curve),
            (b"gTRC", curve), (b"bTRC", curve))
    offset = 128 + 4 + 12 * len(tags)
    table, data = struct.pack(">I", len(tags)), b""
    for name, body in tags:
        table += name + struct.pack(">II", offset + len(data), len(body))
        data += body
    size = offset + len(data)
    header = struct.pack(">I4sI4s4s4s", size, b"\0" * 4, 0x02400000, b"mntr", b"RGB ", b"XYZ ")
    header += struct.pack(">6H", 2026, 1, 1, 0, 0, 0) + b"acsp" + b"\0" * 28
    header += fixed(0.9642) + fixed(1.0) + fixed(0.8249)
    header += b"\0" * (128 - len(header))
    return header + table + data


def icc_chunk():
    return (b"iCCP", b"p3\0\0" + zlib.compress(icc_display_p3(), 9))


def gama_chunk(value):
    return (b"gAMA", struct.pack(">I", value))


MAKERS.update({
    "p3-icc-8x6.png": lambda: patches(extra=(icc_chunk(),)),
    "p3-icc16-8x6.png": lambda: patches(depth=16, extra=(icc_chunk(),)),
    "p3-chrm-8x6.png": lambda: patches(extra=(gama_chunk(45455), (b"cHRM", struct.pack(
        ">8I", 31270, 32900, 68000, 32000, 26500, 69000, 15000, 6000)))),
    "linear-8x6.png": lambda: patches(extra=(gama_chunk(100000),)),
    "gama-srgb-8x6.png": lambda: patches(extra=(gama_chunk(45455),)),
    "srgb-8x6.png": lambda: patches(extra=((b"sRGB", b"\0"),)),
    # A gray of code 192 in PQ (cICP: BT.2020 primaries, ST 2084, full range): about 1000 cd/m2, five times HDR reference white.
    "pq-8x8.png": lambda: png(8, 8, [[(192, 192, 192)] * 8 for _ in range(8)], extra=((b"cICP", bytes((9, 16, 0, 1))),)),
})


MAKERS.update({
    "defs.svg": lambda: ('<svg xmlns="http://www.w3.org/2000/svg" width="0" height="0">'
                         '<clipPath id="c" clipPathUnits="objectBoundingBox"><rect x="0.25" y="0.25" width="0.5" height="0.5"/></clipPath>'
                         '<filter id="f" color-interpolation-filters="sRGB"><feColorMatrix type="matrix" '
                         'values="0 0 1 0 0 0 1 0 0 0 1 0 0 0 0 0 0 0 1 0"/></filter>'
                         '<mask id="m" maskContentUnits="objectBoundingBox"><rect width="0.5" height="1" fill="#fff"/></mask></svg>\n').encode(),
    "param.svg": lambda: ('<svg xmlns="http://www.w3.org/2000/svg" width="40" height="40"><rect width="40" height="40" fill="env(--c, #c00)"/>'
                          '<rect width="20" height="env(--h, 0px)" fill="currentcolor"/>'
                          '<clipPath id="c"><rect width="env(--w, 20px)" height="40"/></clipPath>'
                          '<mask id="m"><rect width="env(--w, 20px)" height="40" fill="#fff"/></mask>'
                          '<filter id="f" color-interpolation-filters="sRGB" x="0" y="0" width="1" height="1">'
                          '<feFlood flood-color="env(--c, #c00)"/></filter></svg>\n').encode(),
    "both.svg": lambda: svg('width="40" height="20" viewBox="0 0 40 20"'),
    "flat.svg": lambda: ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 40 20" preserveAspectRatio="none">'
                         '<rect width="40" height="20" fill="#080"/></svg>\n').encode(),
    "ratio.svg": lambda: svg('viewBox="0 0 40 20"'),
    "width-only.svg": lambda: svg('width="40" viewBox="0 0 40 20"'),
    "fixed.svg": lambda: svg('width="40" height="20"'),
    # No edge inside it, so that a tile drawn into pixels first and one drawn where it stands are alike.
    "ramp.svg": lambda: ('<svg xmlns="http://www.w3.org/2000/svg" width="40" height="20"><linearGradient id="g"><stop stop-color="#c00"/>'
                         '<stop offset="1" stop-color="#0a0"/></linearGradient><rect width="40" height="20" fill="url(#g)"/></svg>\n').encode(),
})


def main(argv):
    check = len(argv) == 3 and argv[1] == "--check"
    if not check and len(argv) != 2:
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    directory = argv[2] if check else argv[1]
    if not check:
        os.makedirs(directory, exist_ok=True)
    bad = 0
    for name in NAMES:
        data = MAKERS[name]()
        path = os.path.join(directory, name)
        if check:
            try:
                with open(path, "rb") as handle:
                    if handle.read() != data:
                        print("images.py: %s is not what this script makes" % path, file=sys.stderr)
                        bad += 1
            except OSError as error:
                print("images.py: %s" % error, file=sys.stderr)
                bad += 1
        else:
            with open(path, "wb") as handle:
                handle.write(data)
    if check:
        extra = sorted(set(os.listdir(directory)) - set(NAMES))
        if extra:
            print("images.py: files this script does not make: %s" % ", ".join(extra), file=sys.stderr)
            bad += 1
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
