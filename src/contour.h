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
 * The outline of a rectangle whose corners have a shape (CSS Borders 4, "corner-shape"): each corner is a quarter of a
 * superellipse, `|a/rx|^n + |b/ry|^n = 1` with `n = 2^|K|`, drawn convex for a positive K (round 1, bevel 0, squircle 2)
 * and concave for a negative one (scoop -1), and the limits are a square corner (K = +infinity) and a notch (K = -infinity).
 * Geometry only; nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_CONTOUR_H
#define GHOTI_IO_GLAYPAINT_CONTOUR_H

#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/shape-geometry/curve.h>
#include <ghoti.io/shape-geometry/shapes.h>

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Add the closed outline of the rectangle (x, y, w, h) to `path`, clockwise from the top-left corner. The corners are in
 * the order top-left, top-right, bottom-right, bottom-left, each with its radii (`c[i].rx`, `c[i].ry`) and its `K`
 * (`k[i]`; 1e300 and above, positive or negative, are the two limits). A concave corner (K < 0) is cut from the box whose
 * corner is (`ax[i]`, `ay[i]`) and its radii are measured from there, so that the inner edge of a border, which lies inside
 * that box, has a curve that is the outer one grown by the border's width, clipped to the inner box. A corner whose radius is
 * zero is square. The curves are flattened to about 1/256 of a pixel.
 */
GSHGEOM_Result glaypaint__path_add_shaped(GSHGEOM_Path * path, double x, double y, double w, double h, const GSHGEOM_Corner c[4],
    const double k[4], const double ax[4], const double ay[4]);

/**
 * The points of one corner's boundary, in the frame of the box the corner was cut from: `a` along the horizontal edge,
 * `b` along the vertical one, both from that box's corner and into it. `sr` and `er` are the radii along the two edges,
 * `(wx, wy)` is where the current box's own corner lies in that frame (zero for the box itself, a border's widths for its
 * inner edge; negative for an edge outside the box). `coverage` is twice the lesser of each radius over the box's size in
 * its direction, which an outset radius is adjusted by. The points run from the horizontal edge to the vertical one and lie
 * in the current box; they are the border contour path of CSS Borders 4 (corner clip-out), clipped to it. A corner the curve
 * does not reach is the one point `(wx, wy)`. `out` holds at least `2 * GLAYPAINT_CONTOUR_MAX + 12` points. Returns the count.
 */
size_t glaypaint__corner_points(double K, double sr, double er, double wx, double wy, double coverage, double (*out)[2]);

/**
 * The factor (at most 1) every radius is scaled by so that the hulls of two opposite corners do not overlap, when some corner is
 * concave (CSS Borders 4, "opposite corner scale factor"). `w` and `h` are the box's size.
 */
double glaypaint__opposite_scale(double w, double h, const GSHGEOM_Corner c[4], const double k[4]);

#define GLAYPAINT_CONTOUR_MAX 512

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_CONTOUR_H
