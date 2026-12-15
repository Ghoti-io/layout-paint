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
 * What image.c, gradient.c and layer.c share: the properties they read, the surface the lowering lends them, and the
 * shapes they pass between them. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_PAINTIMG_H
#define GHOTI_IO_GLAYPAINT_PAINTIMG_H

#include "internal.h"

#include <ghoti.io/layout/layout.h>
#include <ghoti.io/shape-geometry/map.h>
#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-scene/shape-scene.h>

/** The properties of images and layers, found on first use. */
typedef struct GLAYPAINT_ImageProps {
  GMARK_CSS_Property_Id bg_image, bg_repeat_x, bg_repeat_y, bg_size, bg_position_x, bg_position_y, bg_origin, bg_attachment,
      bg_clip, bg_blend_mode;
  GMARK_CSS_Property_Id border_image_source, border_image_slice, border_image_width, border_image_outset, border_image_repeat;
  GMARK_CSS_Property_Id object_fit, object_position, object_view_box, image_rendering, image_orientation, image_resolution;
  GMARK_CSS_Property_Id overflow_x_unused;
} GLAYPAINT_ImageProps;

/** An axis-aligned rectangle in device pixels. */
typedef struct GLAYPAINT_Rect {
  double x, y, w, h;
} GLAYPAINT_Rect;

/** A rounded rectangle: a rectangle and four radii in the shape waist's order (top-left, top-right, bottom-right, bottom-left). */
typedef struct GLAYPAINT_RoundRect {
  GLAYPAINT_Rect r;
  GSHGEOM_Corner c[4];
} GLAYPAINT_RoundRect;

/**
 * What the lowering lends the files that draw images: where the item is drawn through (the chain's map to device
 * pixels) and the scene it is drawn into.
 */
typedef struct GLAYPAINT_Surface {
  GLAYPAINT_Painter * painter;
  GSHSCENE_Store * store;
  GSHSCENE_List * list;
  GLAYPAINT_Report * report;
  double dpr;
  double map[6];      ///< The item's chain: x' = a x + c y + e, y' = b x + d y + f as a, b, c, d, e, f.
  double root_map[6]; ///< The viewport's chain (node 0), which a `fixed` background is drawn through.
  /** Counts one more scene item against the limit; not OK when it is past. */
  GLAYPAINT_Result (*count)(void * ctx);
  void * ctx;
  double viewport_w, viewport_h; ///< The viewport in device pixels.
} GLAYPAINT_Surface;

/** What is known of the box whose background and border image are drawn. */
typedef struct GLAYPAINT_BoxGeometry {
  const GMARK_CSS_Computed_Style * style;
  GLAYPAINT_RoundRect border;  ///< The border box, rounded by the radii as they stand (after a cut of `box-decoration-break`).
  double bw[4];                ///< The used border widths in device pixels: top, right, bottom, left.
  double scroll_dx, scroll_dy; ///< The box's own scroll offset in device pixels (for `background-attachment: local`).
  bool is_root;                ///< The root element's background (its positioning area under `fixed` is the viewport; unused by `scroll`).
  bool first, last;            ///< The first and last fragment of a box broken over several.
  double zoom;
} GLAYPAINT_BoxGeometry;

/** Free what a painter keeps of its image properties. */

/** The properties, found on first use. NULL on out of memory; sets `*missing` to a property the registry lacks. */
const GLAYPAINT_ImageProps * glaypaint__image_props(GLAYPAINT_Painter * painter, const char ** missing);

/**
 * Draw the background layers of a box, last layer first (below), each in the area its `background-clip` names, over the
 * color the caller has already drawn (CSS Backgrounds 3, 2.1: the color is below every layer).
 */
GLAYPAINT_Result glaypaint__draw_layers(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g);

#endif // GHOTI_IO_GLAYPAINT_PAINTIMG_H
