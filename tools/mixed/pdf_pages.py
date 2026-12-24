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
"""Run inside the pinned image (PINS): draws the pages of PDFs. One JSON object a line on standard input, {"case", "pdf" (base64),
"dpr"}; one a line on standard output, {"case", "pages": [PAM, base64], "scale"}, after a line `#VERSION`. A CSS px is 3/4 of a PDF point. `scale` is what
most of the text and paths of the document are scaled by: Chromium makes a document whose content is wider than its pages smaller."""
import base64
import collections
import json
import math
import sys

import pypdfium2

print("#%s" % pypdfium2.version.PDFIUM_INFO.version.split("@")[0])
for line in sys.stdin:
    want = json.loads(line)
    document = pypdfium2.PdfDocument(base64.b64decode(want["pdf"]))
    pages = []
    scales = collections.Counter()
    for page in document:
        for thing in page.get_objects((pypdfium2.raw.FPDF_PAGEOBJ_TEXT, pypdfium2.raw.FPDF_PAGEOBJ_PATH), max_depth=1):
            a, b, c, d = thing.get_matrix().get()[:4]
            scales[round(math.sqrt(abs(a * d - b * c)) / 0.75, 5)] += 1
        bitmap = page.render(scale=want["dpr"] * 96 / 72, rev_byteorder=True, force_bitmap_format=pypdfium2.raw.FPDFBitmap_BGRA,
                             fill_color=(255, 255, 255, 255))
        rows = bytes(bitmap.buffer)
        data = b"".join(rows[y * bitmap.stride:y * bitmap.stride + bitmap.width * 4] for y in range(bitmap.height))
        head = "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n" % (bitmap.width, bitmap.height)
        pages.append(base64.b64encode(head.encode() + data).decode())
    print(json.dumps({"case": want["case"], "pages": pages, "scale": scales.most_common(1)[0][0] if scales else 1}))
