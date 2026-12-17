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
 * The corners `stroke-linejoin` asks for that the scene has no join for (fill-stroke-3, "stroke-linejoin"): `miter round`,
 * `arcs round` and `arcs fallback`. Geometry only, with no scene and no style. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_JOIN_H
#define GHOTI_IO_GLAYPAINT_JOIN_H

#include <ghoti.io/layout-paint/macros.h>

#include <stdbool.h>
#include <stddef.h>

/** Which join: what `stroke-linejoin` says that the scene cannot. */
typedef enum GLAYPAINT_Corner {
  GLAYPAINT_CORNER_NONE = 0,    ///< The scene's own join is the one asked for.
  GLAYPAINT_CORNER_MITER_ROUND, ///< A miter, rounded where the limit cuts it.
  GLAYPAINT_CORNER_ARCS_ROUND,  ///< Arcs, rounded where the limit cuts them.
  GLAYPAINT_CORNER_ARCS_FALLBACK ///< Arcs, a bevel where the limit cuts them.
} GLAYPAINT_Corner;

/** The most points of a corner's outline. */
#define GLAYPAINT_CORNER_POINTS 96

/** One vertex of a centerline: where it is, the unit tangents arriving and leaving, and the signed curvatures there
    (positive turning from +x toward +y). */
typedef struct GLAYPAINT_Vertex {
  double x, y;
  double in_x, in_y, out_x, out_y;
  double in_k, out_k;
} GLAYPAINT_Vertex;

/**
 * @brief The outline of the corner `kind` at `v` of a stroke of half width `half`, to be added to a beveled stroke.
 *
 * A rounded corner is the largest circle that touches both stroke edges and the cut the limit makes, so that at a limit of 1
 * it is the round join.
 *
 * @param points Receives x, y pairs, GLAYPAINT_CORNER_POINTS of them at most: a closed polygon from the vertex.
 * @return How many points; 0 where the bevel already there is the whole corner.
 */
size_t glaypaint__corner(GLAYPAINT_Corner kind, const GLAYPAINT_Vertex * v, double half, double limit, double * points);

#endif
