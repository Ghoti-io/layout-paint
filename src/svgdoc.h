/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout Paint.
 *
 * Ghoti.io Layout Paint is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * Ghoti.io Layout Paint is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
 * License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file
 *
 * Documents inside the page: an inline `svg`, an SVG image, the HTML of a `foreignObject` and the document of an `iframe`, each
 * lowered to a picture of the page's scene store. See documentation/design.md, section 21.
 */

#ifndef GHOTI_IO_GLAYPAINT_SVGDOC_H
#define GHOTI_IO_GLAYPAINT_SVGDOC_H

#include <ghoti.io/layout-paint/macros.h>

#include "paintimg.h"

#include <ghoti.io/vector/vector.h>

/** An element of a tree made for vector, and the page's element it is a copy of. */
typedef struct GLAYPAINT_SvgCopy {
  const GMARK_Tree_Node * copy, * original;
} GLAYPAINT_SvgCopy;

/** What vector's callbacks need: the surface that draws, and the first failure that a callback could only report as vector's. */
typedef struct GLAYPAINT_SvgHost {
  GLAYPAINT_Surface surface;
  GLAYPAINT_Result status;
  char * text; ///< The declarations of the last element asked about (the host style callback's answer).
  size_t text_length, text_capacity;
  double viewport_width, viewport_height; ///< Of an inline `svg`'s viewport, which the outermost element is sized to.
  GLAYPAINT_SvgCopy * copies; ///< Where the document is a copy of parts of the page, sorted by `copy`; else NULL.
  size_t copy_count, copy_capacity;
} GLAYPAINT_SvgHost;

/** Fill in the fonts, the host style (with `host_style`) and the foreignObject callback; `host` must outlive the document and its sessions. */
void glaypaint__svg_options(GLAYPAINT_SvgHost * host, const GLAYPAINT_Surface * s, GVEC_Load_Options * load, GVEC_Lower_Options * lower, bool host_style);

/** Free what `host` holds. */
void glaypaint__svg_host_clear(GLAYPAINT_SvgHost * host);

/**
 * The picture of an SVG image of `width` by `height` CSS px (its own `natural_width` and `natural_height`, 0 for none) drawn with
 * `style`'s color scheme; `*out` NULL for one that draws nothing
 * (a document vector cannot read, noted as missing).
 */
GLAYPAINT_Result glaypaint__svg_image(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, const void * bytes, size_t length,
    const char * fragment, double width, double height, double natural_width, double natural_height, const GSHSCENE_Resource ** out);

/** Whether the node of a replaced element is an inline `svg`, or an `iframe`: the two kinds this draws from the tree. */
bool glaypaint__nested_replaced(const GLAYPAINT_Surface * s, GLAY_Node element);

/** Draw an inline `svg` or an `iframe` in the content box `box` (device px, `unit` device px per CSS px), clipped to it where asked. */
GLAYPAINT_Result glaypaint__draw_nested(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, GLAY_Node element,
    const GLAYPAINT_RoundRect * box, double zoom);

#endif // GHOTI_IO_GLAYPAINT_SVGDOC_H
