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
 * What scroll.c, clip.c and scrollbar.c share with the lowering: where a scroll container is scrolled to, what the
 * nodes of the chain shift, and the shapes of a clip and of a scrollbar. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_SCROLL_H
#define GHOTI_IO_GLAYPAINT_SCROLL_H

#include <ghoti.io/layout-paint/macros.h>

#include "clipmath.h"
#include "internal.h"

#include <ghoti.io/layout/paint.h>
#include <ghoti.io/shape-geometry/shapes.h>

/**
 * A scroll container's scroll position and extents, in device px, held to what the scrolling area allows (Overflow 3, 2.2).
 * The logical members are along the fragment's own axes; `dx` and `dy` are how far the content has moved toward the
 * right and downward (so a content scrolled toward its end edges has them negative).
 */
typedef struct GLAYPAINT_ScrollGeometry {
  double inline_port, block_port;     ///< The scrollport.
  double inline_area, block_area;     ///< The scrolling area.
  double inline_offset, block_offset; ///< The offset from the initial scroll position toward the end edges, held to its range.
  double inline_max, block_max;       ///< The largest offsets, from the initial scroll position.
  double inline_min, block_min;       ///< The smallest offsets: 0, or less what the scrolling area reaches past the start.
  double inline_reach, block_reach;   ///< How far the scrolling area reaches past the start, which need not be whole px.
  bool horizontal;                    ///< The inline axis is horizontal.
  bool inline_reversed, block_reversed; ///< The end edge of that axis is at the left or at the top.
  double dx, dy;
} GLAYPAINT_ScrollGeometry;

/** @brief The scroll geometry of `fragment` at the position the environment's view says; false for a fragment that is not a scroll container. */
bool glaypaint__scroll_geometry(GLAY_Context * context, const GLAY_Environment * env, const GLAY_Fragment * fragment,
    GLAYPAINT_ScrollGeometry * out);

/**
 * @brief Where a scroll container's scrollport and scrolling area lie when it is not scrolled, in device px and the space of
 *   its padding box `pad` (x, y, width, height).
 *
 * The scrollport is the padding box less the scrollbar gutters. The scrolling area has the size layout gives it
 * (`scrollWidth` by `scrollHeight`), starts at the scrollport's start edge in each axis and ends at its end edge where the axis runs
 * from the right or the bottom; it is what a `local` background is positioned in. False for a fragment that is not a scroll
 * container.
 */
bool glaypaint__scroll_rects(GLAY_Context * context, const GLAY_Environment * env, const GLAY_Fragment * fragment,
    const double pad[4], double port[4], double area[4]);

/**
 * @brief What each node of `list` shifts what is under it by, in device px, physical (positive toward the right and downward).
 *
 * Arrays of node_count + 1 entries each. A scroll node shifts by the negative of its scroll position; a sticky node by what
 * layout resolves for it at its containers' positions; an anchor node by the move of its anchor's chain less its parent's,
 * plus the remembered offset, in the axes it compensates in; every other node by nothing.
 */
GLAYPAINT_Result glaypaint__scroll_shifts(const GLAYPAINT_Painter * painter, GLAY_Context * context, const GLAY_LayoutResult * result,
    const GLAY_Environment * env, const GLAY_PaintList * list, double * dx, double * dy);

/** A clip edge as a rounded rectangle in device px (x, y, w, h and the four corners, in the order top-left, top-right, bottom-right, bottom-left). */
typedef struct GLAYPAINT_ClipShape {
  double x, y, w, h;
  GSHGEOM_Corner c[4];
  bool shaped;         ///< Some corner is not round (`corner-shape`): `c` are then the radii of the border box, and the corners follow from `k` and the anchors.
  double k[4];         ///< The `K` of each corner's superellipse, when `shaped`.
  double ax[4], ay[4]; ///< The corner of the border box each corner was cut from, when `shaped`.
  bool boxed;          ///< `border` and `inset` are set: the edge is a box's own.
  double border[4];    ///< The border box: x, y, width, height.
  double inset[4];     ///< From the border box in to the edge, per side (top, right, bottom, left).
} GLAYPAINT_ClipShape;

/** What a clip edge has of the box that its fragment is a part of, by ::GMARK_CSS_Side. */
typedef struct GLAYPAINT_ClipWhole {
  bool cut[4];     ///< The box goes on past this side of the fragment.
  double past[4];  ///< Where `cut`: from this side of the fragment to the border edge of the undivided box, in device px.
  double inset[4]; ///< Where `cut`: from that edge in to the clip edge there.
} GLAYPAINT_ClipWhole;

/**
 * @brief The shape a clip or scroll node cuts with, in device px, before the node's own parent chain maps it.
 *
 * @param part 0 for the clip edge (a scroll container's padding edge, a clipping box's overflow clip edge, rounded by the
 *   border radii moved to that edge), 1 for a scroll container's scrollport, which is a rectangle inside the padding edge
 *   by the width of its scrollbars (a node with no scrollbar has only part 0).
 * @param whole Of a box that was divided and is drawn as one that was cut: how far the edge of the undivided box is past the edge of this
 *   fragment on each physical side, and how far inside its border box it is there (GLAYPAINT_ClipWhole). The shape is then the undivided box's.
 *   NULL: the fragment is the box.
 */
GLAYPAINT_Result glaypaint__clip_shape(const GLAYPAINT_Painter * painter, const GLAY_PaintNode * node, int part, const GLAYPAINT_ClipWhole * whole,
    GLAYPAINT_ClipShape * out);

/** @brief The scrollbar gutters of a scroll container's fragment, physical, in device px, in the order top, right, bottom, left. */
void glaypaint__physical_gutters(const GLAY_Fragment * fragment, double out[4]);

/**
 * @brief The border radii of a box whose border box is (x, y, w, h) in device px, with the scaling of CSS Backgrounds 3, 5.5
 *   (the lowering's own reading, shared with the clip shapes).
 */
GLAYPAINT_Result glaypaint__style_radii(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, double x,
    double y, double w, double h, GSHGEOM_Corner out[4]);

/** The same, and the shape of each corner: `k` (see glaypaint__read_corner_shape) and the corner of the border box it is cut from. */
GLAYPAINT_Result glaypaint__style_corners(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, double x,
    double y, double w, double h, GSHGEOM_Corner out[4], double k[4], double ax[4], double ay[4], bool * shaped);

/** One flat shape of a scrollbar, in device px: a rectangle, or a pill where `radius` is not zero, or a triangle. */
typedef struct GLAYPAINT_BarFill {
  double x, y, w, h, radius;
  double rgba[4];
  bool triangle;   ///< The shape is the triangle (px[i], py[i]) of an arrow button, and x, y, w and h are its bounding box.
  double px[3], py[3];
} GLAYPAINT_BarFill;

/** The most fills one scroll container's scrollbars make: two tracks, two thumbs and, with buttons, four arrows. */
enum { GLAYPAINT_BAR_FILLS = 8 };

/**
 * @brief The track, thumb and corner shapes of the scrollbars of the scroll container `fragment` (scrollbar.c), in device px.
 *
 * @param style The container's computed style, which `scrollbar-color` is read from.
 * @param pad The container's padding box (x, y, width, height) in device px, which the gutters lie inside.
 * @param out Room for GLAYPAINT_BAR_FILLS shapes, in the order they are drawn.
 * @param count Receives how many.
 * @param refused Receives the name of the property whose value cannot be drawn yet (a color not converted), or NULL; then
 *   `count` is 0.
 */
GLAYPAINT_Result glaypaint__scrollbar_fills(const GLAYPAINT_Painter * painter, GLAY_Context * context, const GLAY_Environment * env,
    const GMARK_CSS_Computed_Style * style, const GLAY_Fragment * fragment, const double pad[4], GLAYPAINT_BarFill out[],
    size_t * count, const char ** refused);

#endif // GHOTI_IO_GLAYPAINT_SCROLL_H
