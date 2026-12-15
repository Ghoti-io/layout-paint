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
 * The matrices of a paint list's transform nodes (CSS Transforms 1 and 2): the product along a chain, the map a flat chain gives
 * the plane an element is drawn in, and which way an element faces. Layout builds each node's matrix (the origin, the individual
 * properties, the offset transform of Motion Path 1 and the `transform` list all folded in) and says whether the node flattens;
 * what is here is the arithmetic the painter does with them. Nothing here is installed.
 *
 * A matrix is sixteen numbers in column-major order, as the paint list has it: entry `(row, column)` is `m[4 * column + row]`, a
 * point is a column of `(x, y, z, w)`, and a matrix applied after another is the left factor.
 */

#ifndef GHOTI_IO_GLAYPAINT_TRANSFORM_H
#define GHOTI_IO_GLAYPAINT_TRANSFORM_H

#include <ghoti.io/layout-paint/macros.h>

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Whether `m` is a matrix of the plane: its third row and column are those of the identity and it has no perspective. */
bool glaypaint__matrix_is_2d(const double m[16]);

/** `out = a * b`: what `b` does to a point first and `a` second. `out` may be `a` or `b`. */
void glaypaint__matrix_multiply(double out[16], const double a[16], const double b[16]);

/** The translation by `(x, y)`, a matrix of the plane. */
void glaypaint__matrix_translate(double out[16], double x, double y);

/**
 * @brief A node's matrix, which is in CSS pixels, as it is in device pixels at the ratio `dpr`: `S * m * S^-1` for the scale `S`
 *   of the pixels' size, which scales a translation and a perspective term and leaves the rest.
 *
 * @param flattens The node drops the z of the points it maps (a parent that does not preserve 3D): the third row of the matrix is
 *   then zero.
 */
void glaypaint__matrix_device(double out[16], const double m[16], double dpr, bool flattens);

/**
 * @brief The map `m` gives the plane z = 0 when it is an affine one of that plane: `x' = a x + c y + e`, `y' = b x + d y + f`,
 *   `aff` being `{a, b, c, d, e, f}`.
 *
 * What a point of the plane maps to does not depend on the third column of `m`, and the map is affine when it does not divide by
 * a w that varies, so the third row and column need not be those of the identity: a rotation about the y axis seen with no
 * perspective is a narrower box. False for a map that is not affine (a perspective), or one that divides by zero.
 */
bool glaypaint__matrix_plane_affine(const double m[16], double aff[6]);

/**
 * @brief Whether the back of the plane `m` maps from faces the viewer (CSS Transforms 2, "backface-visibility"): the z of the
 *   normal of the plane, taken through the inverse transpose, is negative.
 *
 * Both pinned browsers decide it so (`PROBES.md`, section 14), which is what the text's note says its test means, and not by the
 * sign of the third entry of the diagonal that the text's own steps give (the issue it carries says that cannot be done by
 * looking at that entry alone). A matrix that cannot be inverted has no back that faces anyone.
 */
bool glaypaint__matrix_back_faces(const double m[16]);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_TRANSFORM_H
