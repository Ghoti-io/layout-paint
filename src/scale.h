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

/* The scale lengths of a style are used at. */

#ifndef GHOTI_IO_GLAYPAINT_SRC_SCALE_H
#define GHOTI_IO_GLAYPAINT_SRC_SCALE_H

#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/markup/css/css_computed.h>

/* What a length of `style` (in CSS px, unscaled) is multiplied by before it is drawn, in device px: the effective zoom of
   the element (CSS Viewport 1) times the device pixels in a CSS px; 1 for NULL. A length of a fragment is in device px
   already (<ghoti.io/layout/unit.h>). The one place in the library that asks for either (tools/check-scale.sh). */
static inline double glaypaint__used_zoom(const GMARK_CSS_Computed_Style * style) {
  return gmark_css_computed_effective_zoom(style) * gmark_css_computed_device_pixel_ratio(style);
}

#endif /* GHOTI_IO_GLAYPAINT_SRC_SCALE_H */
