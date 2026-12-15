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

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Whether `style` has a `filter` (or, with `backdrop`, a `backdrop-filter`) other than `none`. */
bool glaypaint__filter_active(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, bool backdrop);

/**
 * @brief The filter of `style`, interned in `s->store`.
 *
 * Lengths are the style's, in device pixels (`zoom` and the ratio applied) and in the group's space: `s->map`, the box's own map
 * to the device, scales a blur and turns an offset. A map that stretches the two axes unevenly after turning is refused (owner
 * 5.9.1), as is the `url()` form (owner 5.9.1). `*out` is a reference the caller releases, or NULL when the list has no effect
 * (every function is the identity) or was refused.
 */
GLAYPAINT_Result glaypaint__filter_read(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom, bool backdrop,
    const GSHSCENE_Resource ** out);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_FILTER_H
