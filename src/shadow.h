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
 * Shadows (CSS Borders 4, "box-shadow"; CSS Text Decoration 4, "text-shadow"): the shadows a style asks for, in device pixels, and
 * the drawing of a box's. A shadow is a shape filled in its color, blurred by a Gaussian filter of the scene (a group with a
 * `feGaussianBlur` filter), and clipped by the ring the text names. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_SHADOW_H
#define GHOTI_IO_GLAYPAINT_SHADOW_H

#include <ghoti.io/layout-paint/macros.h>

#include "paintimg.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** One shadow of a list, in device pixels (the style's zoom and the ratio applied). */
typedef struct GLAYPAINT_Shadow {
  double dx, dy;    ///< The offset.
  double blur;      ///< The blur radius, not negative: the Gaussian's standard deviation is half of it.
  double spread;    ///< The spread distance (a text shadow's is never negative).
  bool inset;       ///< An inner shadow.
  double rgba[4];   ///< The color, straight, in sRGB.
} GLAYPAINT_Shadow;

/** Where a refusal found while reading goes, when it is not the report's. */
typedef GLAYPAINT_Result (*GLAYPAINT_ShadowRefuse)(void * user, const char * property, const char * owner);

/**
 * @brief The `box-shadow` (or, with `text`, the `text-shadow`) of `style`, from the first of the list to the last.
 *
 * `box-shadow` is the coordinated list of its longhands, whose base is `box-shadow-offset` (CSS Borders 4, "Layering, Layout,
 * and Other Details"): a longhand that has fewer entries than the offset repeats to its length. A color the painter cannot give numbers
 * to is refused (`color-space`, 5.7.1) and its shadow left out.
 *
 * @param report Where a refusal is reported, unless `refuse` is given: it is called with `user` instead.
 * @param out Written only on success: an array the caller releases with glaypaint__shadows_free, or NULL for none.
 */
GLAYPAINT_Result glaypaint__shadows_read(const GLAYPAINT_Painter * painter, double dpr, const GMARK_CSS_Computed_Style * style, double zoom,
    bool text, GLAYPAINT_Report * report, GLAYPAINT_ShadowRefuse refuse, void * user, GLAYPAINT_Shadow ** out, size_t * count);
void glaypaint__shadows_free(const GLAYPAINT_Painter * painter, GLAYPAINT_Shadow * shadows);

/**
 * @brief Draw the outer (`inset` false) or the inner shadows of a box, last of the list first (the first is on top).
 *
 * `g->border` is the box's border edge with its radii; the outer shadows are drawn under the background, the inner ones over it
 * and under the borders. A box broken over lines under `box-decoration-break: slice` casts the shadows of the unbroken box, cut at each break.
 */
GLAYPAINT_Result glaypaint__box_shadows_draw(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, bool inset);

/**
 * @brief A filter of one Gaussian blur of standard deviation (`sx`, `sy`) device pixels over the group's own picture, in sRGB, its
 *   region derived by the sink from the content; `*out` is a reference the caller releases.
 */
GLAYPAINT_Result glaypaint__blur_filter(GSHSCENE_Store * store, double sx, double sy, const GSHSCENE_Resource ** out);

/** Begin an isolated group whose picture `filter` processes at its end (and, with `backdrop`, whose backdrop it processes instead). */
GLAYPAINT_Result glaypaint__filter_group_push(GSHSCENE_List * list, const GSHSCENE_Resource * filter, const GSHSCENE_Resource * mask, bool backdrop, double opacity,
    unsigned composite);

/** The scale that a chain map `m` gives a length in the group's space, per axis; false when the map turns or shears unevenly. */
bool glaypaint__map_scales(const GLAYPAINT_Aff * m, double * sx, double * sy);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_SHADOW_H
