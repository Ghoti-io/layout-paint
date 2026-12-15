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
 * The arithmetic of a clip edge's corners, which needs nothing of layout or the scene (so a test can include it alone).
 */

#ifndef GHOTI_IO_GLAYPAINT_CLIPMATH_H
#define GHOTI_IO_GLAYPAINT_CLIPMATH_H

#include <ghoti.io/layout-paint/macros.h>

#ifdef __cplusplus
extern "C" {
#endif

/** `radius` of one dimension of a corner, grown by `outset` (shrunk when negative) as an outer box shadow of that spread
    does (CSS Backgrounds 3, 5.5 "border-radius-outset"); `coverage` is twice the larger share of the border box the radius
    takes in either dimension. Never below zero. */
double glaypaint__adjusted_radius(double coverage, double radius, double outset);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_CLIPMATH_H
