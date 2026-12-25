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
 * `filter`, `-webkit-filter` and `backdrop-filter` (Filter Effects 1, "Filter Functions"; Filter Effects 2): the list of filter
 * functions of a style lowered to the scene's filter primitives, one primitive (two for none) to a function, in list order.
 */

#ifndef GHOTI_IO_GLAYPAINT_FILTER_H
#define GHOTI_IO_GLAYPAINT_FILTER_H

#include <ghoti.io/layout-paint/macros.h>

#include "paintimg.h"

#include <stddef.h>

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Whether `style` has a `filter` (or, with `backdrop`, a `backdrop-filter`) other than `none`. */
bool glaypaint__filter_active(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, bool backdrop);

/** The most steps a filter list is lowered to: one for each run of functions and one for each `url()` between them. */
#define GLAYPAINT_FILTER_STEPS 8

/** One filter resource, and the space it is applied in. */
typedef struct GLAYPAINT_FilterStep {
  const GSHSCENE_Resource * filter;
  bool skew;         ///< The content is drawn in a picture of its own and filtered in the space of `map`, then drawn back through it.
  GLAYPAINT_Aff map; ///< With `skew`, that space to the target's.
} GLAYPAINT_FilterStep;

/** A filter list lowered: the steps in the order they apply. */
typedef struct GLAYPAINT_FilterChain {
  size_t count;
  bool hides; ///< A referenced filter that is in error hides what it filters.
  GLAYPAINT_FilterStep step[GLAYPAINT_FILTER_STEPS];
} GLAYPAINT_FilterChain;

/** Whether the `filter` of `style` names a `filter` element with `url()`. */
bool glaypaint__filter_refers(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style);

/** How far the `blur()`s and `drop-shadow()`s of the `filter` of `style` draw past their source: `out` is left, top, right, bottom, in device px. */
GLAYPAINT_Result glaypaint__filter_outsets(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom, double out[4]);

/**
 * @brief How far past its content the filters of `chain` draw.
 *
 * `*reach` is in the group's space. A step with a region of its own draws in it wherever the content is: the regions are joined into
 * `region` (x0, y0, x1, y1), when `*have_region`. False when neither can be said.
 */
bool glaypaint__filter_chain_reach(const GLAYPAINT_FilterChain * chain, double * reach, double region[4], bool * have_region);

/** Release the resources of `chain`. */
void glaypaint__filter_chain_release(GLAYPAINT_FilterChain * chain);

/**
 * @brief The filter of `style`, interned in `s->store`, as steps.
 *
 * Lengths are the style's, in device pixels (`zoom` and the ratio applied). A step is in the group's space, where `s->map`, the box's
 * own map to the device, scales a blur and turns an offset; where that map stretches the axes unevenly after turning, a blur or a
 * shadow cannot be said in the group's space and the step asks for a picture in the box's own (`skew`). `box` is the element's border
 * box, which a `url()` names its units by and a backdrop's blur mirrors at. A form not drawn is refused by name (owner 5.9.2). The
 * chain is empty when the list has no effect.
 */
GLAYPAINT_Result glaypaint__filter_read(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom, bool backdrop,
    const GLAYPAINT_Rect * box, GLAYPAINT_FilterChain * chain);

/**
 * @brief The list of the image function `filter()`, as glaypaint__filter_read() gives that of a style: the functions are the `n` `toks`, and `region` is
 * the image's rectangle, which every step is cut to and a blur takes the edge of. `s->map` is the identity: the steps are in the box's space.
 */
GLAYPAINT_Result glaypaint__filter_read_image(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom,
    const GLAYPAINT_Tok * toks, size_t n, const GLAYPAINT_Rect * region, GLAYPAINT_FilterChain * chain);

/**
 * @brief Draw `content`, a list that is consumed, into `s->list` through `step`.
 *
 * The content's items are in the target's space. A step that is not `skew` is a filtered group of them; a `skew` one puts them in
 * the step's space, filters them there, and draws the result back through the step's map.
 */
GLAYPAINT_Result glaypaint__filtered_instance(const GLAYPAINT_Surface * s, GSHSCENE_List * content, const GLAYPAINT_FilterStep * step);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_FILTER_H
