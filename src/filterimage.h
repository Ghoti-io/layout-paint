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
 * `filter( <image>, <filter-value-list> )` (Filter Effects 1, "Filter CSS <image> values"): the picture of a filtered image. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_FILTERIMAGE_H
#define GHOTI_IO_GLAYPAINT_FILTERIMAGE_H

#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/layout-paint/painter.h>

#include "paintimg.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Resolve the arguments of the `filter()` `fn` into `out` (kind GLAYPAINT_PIC_FILTER of the image's own dimensions, or none for an image that is none). */
GLAYPAINT_Result glaypaint__filterimage_resolve(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom,
    const GMARK_CSS_Value * fn, GLAYPAINT_Picture * out);

/** Draw `pic` as `glaypaint__picture_draw` does the other kinds: the image at the size it is drawn, then the functions, in the pixels of the box. */
GLAYPAINT_Result glaypaint__filterimage_draw(const GLAYPAINT_Surface * s, GLAYPAINT_Aff fill_map, GLAYPAINT_Picture * pic, double size_w,
    double size_h, GLAYPAINT_Aff to_local, GLAYPAINT_Rect clip, const GLAYPAINT_Rect * window);

/** Release what `pic` holds of its image. */
void glaypaint__filterimage_release(const GLAYPAINT_Surface * s, GLAYPAINT_Picture * pic);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_FILTERIMAGE_H
