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
 * The geometry of 3D rendering contexts (CSS Transforms 2, "3D Rendering Contexts"): the planes of a context, the depth sort of
 * them with the splitting of the ones that intersect, and the homography a plane is drawn through. A plane is the surface z = 0 of
 * an element's own space, which a 4 by 4 matrix (column-major, as transform.h has it) takes into the space the context is seen in.
 * That space is the one after the perspective: a point `(X, Y, Z, W)` is at `(X/W, Y/W)` on the screen and has the depth `Z/W`, and
 * the viewer is at infinity on the side of the larger depth, so a plane maps to a plane and a line to a line. Nothing here is
 * installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_PLANE_H
#define GHOTI_IO_GLAYPAINT_PLANE_H

#include <ghoti.io/layout-paint/allocator.h>
#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/layout-paint/painter.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The most vertices of a convex piece, which is what the scene's projective item allows. */
#define GLAYPAINT_POLY_MAX 64

/** A convex polygon of the plane's own coordinates. */
typedef struct GLAYPAINT_Poly {
  size_t n;
  double v[GLAYPAINT_POLY_MAX][2];
} GLAYPAINT_Poly;

/** The polygon's area (zero for fewer than three vertices). */
double glaypaint__poly_area(const GLAYPAINT_Poly * poly);

/**
 * Keep the part of the convex polygon where `a x + b y + c >= 0`. False, with the polygon as it was, when the part would have more
 * vertices than ::GLAYPAINT_POLY_MAX. A polygon of nothing left has `n` zero.
 */
bool glaypaint__poly_clip(GLAYPAINT_Poly * poly, double a, double b, double c);

/**
 * @brief The plane `m` gives z = 0 as a 4-vector `h` with `h . (X, Y, Z, W) = 0` for the points `(X, Y, Z, W) = m (x, y, 0, 1)`, turned
 *   so that a positive value is on the side of the viewer (larger depth).
 *
 * False for a plane that is seen edge on (the viewer's direction lies in it, so it covers no area) or that `m` crushes to a line or a point.
 */
bool glaypaint__plane_equation(const double m[16], double h[4]);

/**
 * The value `h . (m (x, y, 0, 1))` as a function of `(x, y)`: `out[0] x + out[1] y + out[2]`, and in `tol` the magnitude it is
 * compared with to call a value zero (a bound for the rounding of its terms), as `tol[0] |x| + tol[1] |y| + tol[2]`.
 */
void glaypaint__plane_line(const double h[4], const double m[16], double out[3], double tol[3]);

/** The 3 by 3 homography (row-major) that `m` gives the plane: rows and columns 0, 1 and 3. */
void glaypaint__homography(const double m[16], double out[9]);

/** The largest factor the homography `h` (row-major) stretches a length by at `(x, y)`; 0 where `w` is not positive. */
double glaypaint__homography_stretch(const double h[9], double x, double y);

/** One convex piece of a plane that is drawn, in the order of drawing. */
typedef struct GLAYPAINT_Sorted {
  size_t plane;         ///< Which of the planes given.
  GLAYPAINT_Poly poly;  ///< In that plane's own coordinates.
} GLAYPAINT_Sorted;

/**
 * @brief Order the planes of one context back to front, cutting a plane where another passes through it.
 *
 * The planes are given in paint order. Each is the polygon `polys[i]` of its own coordinates, in front of the viewer
 * already, with the matrix `m[i]`. The order is that of a binary space partition: a plane is drawn after what is behind
 * it and before what is in front, and planes that lie in one surface are drawn in paint order. A plane seen edge on draws nothing.
 *
 * @param max_pieces The most pieces to make; once there are that many a plane that would be cut is drawn whole, on the side of
 *   the larger part of it, and `*limited` is set.
 * @param out The pieces, back to front; the caller frees it with the allocator. NULL when there are none.
 * @return ::GLAYPAINT_OK, ::GLAYPAINT_ERR_OOM.
 */
GLAYPAINT_Result glaypaint__planes_sort(const GLAYPAINT_Allocator * allocator, size_t count, const double (*m)[16],
    const GLAYPAINT_Poly * polys, size_t max_pieces, GLAYPAINT_Sorted ** out, size_t * out_count, bool * limited);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_PLANE_H
