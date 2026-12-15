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

/**
 * Draw the border: with two shapes the area between them, in `rgba`; with one a stroke `width` wide along it. `*drawn` is false
 * when the value is not valid (the border is then the ordinary one).
 */
GLAYPAINT_Result glaypaint__border_shape_draw(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, double width, const double rgba[4], bool * drawn);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_BORDERSHAPE_H
