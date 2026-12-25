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
 * `border-shape` (CSS Borders 4, "Border Shaping"): the border is the area between two basic shapes, or a stroke along one. See
 * documentation/design.md, section 18.
 */

#ifndef GHOTI_IO_GLAYPAINT_BORDERSHAPE_H
#define GHOTI_IO_GLAYPAINT_BORDERSHAPE_H

#include <ghoti.io/layout-paint/macros.h>

#include "paintimg.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Whether `style`'s `border-shape` is other than `none`. */
bool glaypaint__border_shape_active(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style);

/**
 * Push a scene clip of the area the border shape encloses (the outer shape, or in stroke mode the shape's own path), which the
 * box's background is painted inside; `*pushed` says whether there is one to pop (::glaypaint__clip_pop).
 */
GLAYPAINT_Result glaypaint__border_shape_clip(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, bool * pushed);

/** Whether the `overflow` clip of the box is a masked group: one shape, with a border to stroke it with. */
bool glaypaint__border_shape_masks(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style);

/**
 * Draw the border: with two shapes the area between them, in `rgba`; with one a stroke `width` wide along it. `*drawn` is false
 * when the value is not valid (the border is then the ordinary one).
 */
GLAYPAINT_Result glaypaint__border_shape_draw(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, double width, const double rgba[4], bool * drawn);

/** The width of the stroke a single shape is drawn with: the used width (`bw`, top, right, bottom, left) of the relevant side, the first
    of block-start, inline-start, block-end and inline-end that has a border style, and 0 when none has (CSS Borders 4, "Determining the
    Relevant Side"). */
double glaypaint__border_shape_width(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, const double bw[4]);

/**
 * A rectangle that holds everything the border of a box with `border-shape` paints, a single shape's stroke `width` wide. False where the
 * value draws none (not valid, or a shape of no area).
 */
bool glaypaint__border_shape_reach(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, double width, GLAYPAINT_Rect * out);

/**
 * What `overflow` of the box is clipped by under `border-shape`: its inner shape, which is the second of two, or the inner edge of
 * the stroke along one. A shape that is a clip is pushed (`*pushed` is 1); the inner edge of a stroke is returned as `*mask`, for a
 * group around what is clipped. Neither is set when the property draws nothing.
 */
GLAYPAINT_Result glaypaint__border_shape_overflow(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, unsigned * pushed,
    const GSHSCENE_Resource ** mask);

/** What an outline's band is filled with: all of it, or the dashes or dots of its `outline-style` along its middle. */
typedef enum GLAYPAINT_OutlinePattern { GLAYPAINT_OUTLINE_SOLID = 0, GLAYPAINT_OUTLINE_DASHED, GLAYPAINT_OUTLINE_DOTTED } GLAYPAINT_OutlinePattern;

/**
 * The outline of a box with `border-shape`: a band `width` wide that follows the outer shape, its inner edge `from`
 * (`outline-offset`) outside the outer shape, or `from` and `half` of the border's stroke outside a single one. With `twin` the band is `double`: a third of the width at
 * each of its edges. A `pattern` other than solid draws dashes or dots along the middle of the band, from where the shape's
 * path starts and in its direction. `*drawn` is false when the value is not valid (the outline is then the rectangle's).
 */
GLAYPAINT_Result glaypaint__border_shape_outline(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, double from, double half, double width,
    bool twin, GLAYPAINT_OutlinePattern pattern, const double rgba[4], bool * drawn);

/**
 * The box shadows of a box with `border-shape`, outer or `inset`: an outer one is cast by the outer path (the stroke's outer edge,
 * for one shape) as if it were opaque, an inner one by what is outside the inner path, each moved, spread and blurred as a box
 * shadow is and seen outside the outer path, or inside the inner one.
 */
GLAYPAINT_Result glaypaint__border_shape_shadows(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, bool inset);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_BORDERSHAPE_H
