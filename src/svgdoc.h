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
  bool inherits; ///< The copy stands apart from the original's ancestors, whose inherited properties are its own (a `clipPath`, not what a `use` names).
} GLAYPAINT_SvgCopy;

/** The style of an element as it is drawn in the clone a `use` makes, or of the outermost `use`. */
typedef struct GLAYPAINT_SvgClone {
  const GMARK_Tree_Node * element; ///< The page's element.
  GMARK_CSS_Computed_Style * style;
} GLAYPAINT_SvgClone;

/** What vector's callbacks need: the surface that draws, and the first failure that a callback could only report as vector's. */
typedef struct GLAYPAINT_SvgHost {
  GLAYPAINT_Surface surface;
  GLAYPAINT_Result status;
  char * text; ///< The declarations of the last element asked about (the host style callback's answer).
  size_t text_length, text_capacity;
  double viewport_width, viewport_height; ///< Of an inline `svg`'s viewport, which the outermost element is sized to.
  GLAY_Context * context; ///< The layout the document is inline in, whose fonts its text is in.
  GLAYPAINT_SvgCopy * copies; ///< Where the document is a copy of parts of the page, sorted by `copy`; else NULL.
  size_t copy_count, copy_capacity;
  GLAYPAINT_SvgClone * clones; ///< The chain of the last cloned element asked about, from the outermost `use` in, each the parent of the next.
  size_t clone_count, clone_capacity;
  char * root_style; ///< The declarations of the page's root element (GVEC_Load_Options::host_root_style), for the document's life.
} GLAYPAINT_SvgHost;

/** Fill in the fonts, the host style (with `host_style`) and the foreignObject callback; `host` must outlive the document and its sessions, and is
 *  to be cleared whatever is returned. ::GLAYPAINT_ERR_OOM only with `host_style`. */
GLAYPAINT_Result glaypaint__svg_options(GLAYPAINT_SvgHost * host, const GLAYPAINT_Surface * s, GVEC_Load_Options * load, GVEC_Lower_Options * lower, bool host_style);

/** The id a fragment names, its percent escapes decoded, NUL-terminated in `out`; false when it does not fit in `size` bytes. */
bool glaypaint__decode_fragment(const char * text, size_t length, char * out, size_t size, size_t * out_length);

/**
 * Whether a `display: none` of the page turns off a `clipPath`, `mask`, `filter`, gradient, `pattern` or `marker` of it, so that a reference to
 * `element` finds nothing (`*off`): the rule is vector's (its design.md, H1), whose own reading does not reach what is above the outermost `svg`.
 * ::GLAYPAINT_ERR_OOM or ::GLAYPAINT_ERR_LIMIT when the styled tree could not say.
 */
GLAYPAINT_Result glaypaint__svg_off(const GLAYPAINT_Painter * painter, const GMARK_Tree_Node * element, bool * off);

/**
 * A document of the page's element `svg` with copies of the elements of the page that it references outside itself, by `href` and by the `url()`s of its
 * attributes and of the page's sheets, and those they reference, each where it comes in the page: before what is in `svg`, or after it. The
 * lowering reads one tree (SVG 2, "References": an id is of the whole document, whose first element with it is meant). `host->copies` says of
 * which elements the copies are. `*out` NULL where nothing outside is referenced; ::GLAYPAINT_ERR_LIMIT for more than 255 elements.
 */
GLAYPAINT_Result glaypaint__svg_join(const GLAYPAINT_Painter * painter, GLAYPAINT_SvgHost * host, const GMARK_Tree_Node * svg,
    GMARK_Tree_Document ** out);

/** Free what `host` holds. */
void glaypaint__svg_host_clear(GLAYPAINT_SvgHost * host);

/** `link` as vector's load options have it: an array to free with `a`, NULL for an empty list and when memory is out (false then). */
bool glaypaint__svg_parameters(const GLAYPAINT_Allocator * a, const GMARK_CSS_Link_Parameters * link, GVEC_Load_Options * load, GVEC_Link_Parameter ** out);

/**
 * The picture of an SVG image of `width` by `height` CSS px drawn with
 * `style`'s color scheme and passed `link` (NULL for none); `*out` NULL for one that draws nothing
 * (a document vector cannot read, noted as missing).
 */
GLAYPAINT_Result glaypaint__svg_image(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, const void * bytes, size_t length,
    const char * fragment, const GMARK_CSS_Link_Parameters * link, double width, double height, const GSHSCENE_Resource ** out);

/** Whether the node of a replaced element is an inline `svg`, or shows a document (an `iframe`, and an `object` or `embed` of one): the kinds this draws from the tree. */
bool glaypaint__nested_replaced(const GLAYPAINT_Surface * s, GLAY_Node element);

/** Whether `element` is an inline `svg` with an element in it whose `mix-blend-mode` is not `normal`
 *  (`*blends`): the stacking context the picture is in is then a group. ::GLAYPAINT_ERR_OOM or ::GLAYPAINT_ERR_LIMIT when the styled tree
 *  could not say. */
GLAYPAINT_Result glaypaint__svg_blends(const GLAYPAINT_Painter * painter, GLAY_Node element, bool * blends);

/** Whether `element` is an inline `svg` with an element in it that has a `backdrop-filter` (`*backdrops`): the page's
 *  canvas is then read by it. Fails as glaypaint__svg_blends() does. */
GLAYPAINT_Result glaypaint__svg_backdrops(const GLAYPAINT_Painter * painter, GLAY_Node element, bool * backdrops);

/** The natural dimensions in CSS px (0: none) of the SVG document an `object` or `embed` whose content box is `box` shows; `*found` false
 *  for every other element. */
GLAYPAINT_Result glaypaint__embedded_natural(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, GLAY_Node element,
    const GLAYPAINT_RoundRect * box, double unit, double * width, double * height, double * ratio, bool * found);

/** Draw an inline `svg`, or the document of an `iframe`, `object` or `embed`, with `box` as its viewport (device px, `zoom` device px
 *  per CSS px). A document is clipped to `clip`, the element's content box, which `object-fit` may make another rectangle than `box`. */
GLAYPAINT_Result glaypaint__draw_nested(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, GLAY_Node element,
    const GLAYPAINT_RoundRect * box, const GLAYPAINT_RoundRect * clip, double zoom);

#endif // GHOTI_IO_GLAYPAINT_SVGDOC_H
