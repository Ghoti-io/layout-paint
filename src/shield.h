/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout Paint.
 *
 * Ghoti.io Layout Paint is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3 as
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
 * Keeps SVG reference filters off the pixels of a cross-origin or restricted nested document (Filter Effects 1, "Clickjacking
 * Attacks"). Nothing here is installed.
 *
 * A painting notes the picture of every such document as it places it, and which filter resources are CSS filter functions, which
 * may read those pixels. Before the list is handed out, every group with another filter is taken apart where it holds such a
 * picture: what is painted before and after it is filtered, each run by itself, and the picture is drawn between them as it is, in
 * paint order and under the same clips and groups.
 */

#ifndef GHOTI_IO_GLAYPAINT_SHIELD_H
#define GHOTI_IO_GLAYPAINT_SHIELD_H

#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/layout-paint/allocator.h>
#include <ghoti.io/layout-paint/painter.h>

#include <ghoti.io/shape-scene/list.h>
#include <ghoti.io/shape-scene/resource.h>

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Resources kept by handle, each with a reference. */
typedef struct GLAYPAINT_Handles {
  const GSHSCENE_Resource ** at;
  size_t count, capacity;
} GLAYPAINT_Handles;

/** What one painting knows of the pixels a reference filter may not read. Zeroed to begin with. */
typedef struct GLAYPAINT_Shield {
  GLAYPAINT_Handles foreign;   ///< The pictures of cross-origin and restricted documents.
  GLAYPAINT_Handles functions; ///< The filter resources made of CSS filter functions.
} GLAYPAINT_Shield;

/** Note a picture whose pixels no reference filter may read. */
GLAYPAINT_Result glaypaint__shield_foreign(const GLAYPAINT_Allocator * al, GLAYPAINT_Shield * shield, const GSHSCENE_Resource * picture);

/** Note a filter made of CSS filter functions. */
GLAYPAINT_Result glaypaint__shield_function(const GLAYPAINT_Allocator * al, GLAYPAINT_Shield * shield, const GSHSCENE_Resource * filter);

/**
 * Take the pixels noted as foreign out of the reach of every other filter of the closed list `*list`, which is replaced (and the
 * old one destroyed) when something noted is in it. `limit` bounds the items written.
 */
GLAYPAINT_Result glaypaint__shield_apply(const GLAYPAINT_Allocator * al, GSHSCENE_Store * store, const GLAYPAINT_Shield * shield,
    size_t limit, GSHSCENE_List ** list);

/** Release what `shield` holds. */
void glaypaint__shield_free(const GLAYPAINT_Allocator * al, GLAYPAINT_Shield * shield);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_SHIELD_H
