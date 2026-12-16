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
 * `mask-image`, `mask-mode`, `mask-repeat`, `mask-position`, `mask-size`, `mask-origin`, `mask-clip`, `mask-composite` and
 * `mask-border-*` (CSS Masking 1, "Masking"): the mask layers of a box are composited into one alpha picture that the box's
 * scene group is weighed by. See documentation/design.md, section 18.
 */

#ifndef GHOTI_IO_GLAYPAINT_MASK_H
#define GHOTI_IO_GLAYPAINT_MASK_H

#include <ghoti.io/layout-paint/macros.h>

#include "paintimg.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A closed picture of `list` (which is destroyed) as an alpha mask resource of `s->store`. */
GLAYPAINT_Result glaypaint__alpha_mask(const GLAYPAINT_Surface * s, GSHSCENE_List * list, const GSHSCENE_Resource ** out);

/** Whether `style` has a mask layer other than `none`, or a `mask-border-source` other than `none`. */
bool glaypaint__mask_active(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style);

/**
 * @brief Build the mask of a box: its layers composited bottom to top by `mask-composite`, each in the mode `mask-mode` names, and
 *   the mask border image on top of them (the box is masked by both, one after the other).
 *
 * @param out The mask resource, for the caller to release, or NULL when there is no layer and no border image (all `none`). An image
 *   that cannot be shown is a layer of transparent black.
 */
GLAYPAINT_Result glaypaint__mask_build(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GSHSCENE_Resource ** out);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_MASK_H
