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
 * The shapes of the graphical items of a math box that are not glyphs (math.c): bars, straight strokes and round ones.
 */

#ifndef GHOTI_IO_GLAYPAINT_MATH_H
#define GHOTI_IO_GLAYPAINT_MATH_H

#include <ghoti.io/layout-paint/macros.h>

#include "internal.h"

#include <ghoti.io/layout/math.h>
#include <ghoti.io/shape-geometry/path.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Add the shape of item `index` of `math`, which is not one of glyphs, to `path` in device px, to be filled by the even-odd
 * rule. An item that covers nothing adds nothing. Where a bar ends at the edge of another that crosses it, it is drawn to where that
 * edge is drawn.
 *
 * @param flow, width, height The flow and the physical size of the fragment whose item it is.
 * @param x, y The fragment's top left corner on the page, in layout px.
 */
GLAYPAINT_Result glaypaint__math_shape(const GLAY_FragmentMath * math, size_t index, const GMARK_CSS_Flow * flow, GLAY_Unit width, GLAY_Unit height,
    double x, double y, double dpr, GSHGEOM_Path * path);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_MATH_H
