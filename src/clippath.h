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
 * `clip-path` and `clip` (CSS Masking 1, "Clipping Paths" and Appendix A) and the basic shapes they and `border-shape` take
 * (CSS Shapes 1 and 2): a computed value read into a path in the reference box's own space, in device pixels.
 */

#ifndef GHOTI_IO_GLAYPAINT_CLIPPATH_H
#define GHOTI_IO_GLAYPAINT_CLIPPATH_H

#include <ghoti.io/layout-paint/macros.h>

#include "paintimg.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Whether `style` has a `clip-path` other than `none`, or (`legacy`) a `clip` other than `auto`. */
bool glaypaint__clip_path_active(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, bool legacy);

/** How far the top left corner of the rectangle of the `clip` of `style` is from that of the border box; 0 for `auto`. */
GLAYPAINT_Result glaypaint__clip_corner(GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, double zoom, double * left, double * top);

/**
 * @brief Read a basic shape function (`inset()`, `circle()`, `ellipse()`, `polygon()`, `path()`, `shape()`; `rect()` and `xywh()`
 *   arrive from markup as an `inset()`) into a path.
 *
 * Lengths are in device pixels (`zoom` applied), a percentage is of the reference box `ref` (also in device pixels, in
 * the space the path is made in), and the path is positioned from the reference box's top left corner.
 *
 * @param out A new path the caller destroys, or NULL when the shape is invalid (`*valid` false: a `path()` string that is not path
 *   data) or has no area, in which case `*empty` is true and nothing is clipped in.
 */
GLAYPAINT_Result glaypaint__basic_shape_path(const GLAYPAINT_Painter * painter, double zoom, const GMARK_CSS_Value * fn,
    const GLAYPAINT_Rect * ref, GSHGEOM_Path ** out, GSHGEOM_Fill_Rule * rule, bool * valid, bool * empty);

/** The edges of the reference box `name` (`border-box`, `padding-box`, `content-box`, `margin-box`, `half-border-box`, `fill-box`,
    `stroke-box`, `view-box`) of a CSS box, rounded as the box is. False when `margin-box` is asked of a box whose used margins are not known. */
bool glaypaint__shape_box(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const char * name, GLAYPAINT_RoundRect * out);

/**
 * Push the scene clips that `clip-path` (or, `legacy`, `clip`) of the box asks for, through the surface's map. `*pushed` says how
 * many were: a `url()` names a `clipPath` element, which vector lowers to one clip or several. The caller pops each with
 * ::glaypaint__clip_pop. A form not drawn is reported as a refusal and nothing is pushed.
 */
GLAYPAINT_Result glaypaint__clip_path_push(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, bool legacy, unsigned * pushed);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_CLIPPATH_H
