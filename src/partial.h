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
 * Partial borders (CSS Borders 4, "border-limit" and "border-clip"): which stretches of each side of a border are
 * drawn. Geometry and style only, no scene. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_PARTIAL_H
#define GHOTI_IO_GLAYPAINT_PARTIAL_H

#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/layout-paint/painter.h>

#include "internal.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The stretches of each side that are drawn, in device pixels along the side from its start (the left end of a horizontal
 * side, the top end of a vertical one), measured over the whole side of the border box (the corners' stretches included).
 * `limited[side]` is false when the whole side is drawn, and then `n[side]` is 0.
 */
typedef struct GLAYPAINT_Partial {
  bool limited[4];
  size_t n[4];
  double * span[4]; ///< `n` pairs: start, end; in order, apart, each non-empty.
} GLAYPAINT_Partial;

/**
 * Read `border-limit` and the four `border-*-clip` of `style`, for a border box of `w` by `h` whose corners reach `rx[corner]`
 * along the horizontal sides and `ry[corner]` along the vertical ones (the corner areas), corners in the order of
 * GLAYPAINT_TL.. . Lengths are device pixels at `zoom` and `dpr`. `out` is released by glaypaint__partial_free().
 */
GLAYPAINT_Result glaypaint__partial_read(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, double zoom,
    double dpr, double w, double h, const double rx[4], const double ry[4], GLAYPAINT_Partial * out);

/** Release what glaypaint__partial_read() allocated; safe on a zeroed or already released one. */
void glaypaint__partial_free(const GLAYPAINT_Painter * painter, GLAYPAINT_Partial * partial);

/**
 * Intersect two lists of spans (each in order and apart) into `out`, which holds room for `na + nb` pairs. Returns how
 * many pairs. Exposed for the unit test.
 */
size_t glaypaint__spans_intersect(const double * a, size_t na, const double * b, size_t nb, double * out);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_PARTIAL_H
