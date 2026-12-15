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
 * Background layers: the images and gradients of `background-image` and the area, size, position and repeat they are
 * drawn with (CSS Backgrounds 3, 2.1 to 2.10).
 */

#include <ghoti.io/layout-paint/macros.h>

#include "paintimg.h"

void glaypaint__images_free(GLAYPAINT_Painter * painter) {
  if (painter && painter->images) {
    painter->allocator.free_fn(painter->allocator.ctx, painter->images);
    painter->images = NULL;
  }
}

GLAYPAINT_Result glaypaint__draw_layers(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g) {
  (void)s;
  (void)g;
  return GLAYPAINT_OK;
}
