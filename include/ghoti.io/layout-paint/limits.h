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
 * @file limits.h
 *
 * The resource limits of a painting. Pages come from the network, so every resource a page can make large has a named
 * limit and a distinct error, never a crash, a wrapped value or a silent truncation.
 */

#ifndef GHOTI_IO_GLAYPAINT_LIMITS_H
#define GHOTI_IO_GLAYPAINT_LIMITS_H

#include <ghoti.io/layout-paint/core.h>
#include <ghoti.io/layout-paint/macros.h>

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Limits on what one painting may use. A field of 0 is the default; a value above the field's hard maximum is
 * ::GLAYPAINT_ERR_INVALID. A caller zero-initialises the struct and sets what it wants to change.
 *
 * The defaults and maxima are chosen so that a deep or large page of the kind real documents make is far inside them
 * and a hostile one is stopped long before memory is. They have not been measured against a corpus or a fuzzer, and
 * are revised when those exist; the value of a limit is not part of what a caller may depend on, but the existence of
 * each is.
 */
typedef struct GLAYPAINT_Limits {
  uint64_t max_depth;        ///< Nesting of boxes, stacking contexts, clips and groups, on an explicit stack and not the call stack. Default 2^20, hard 2^26.
  uint64_t max_items;        ///< Paint items lowered into one list. Default 2^24, hard 2^30.
  uint64_t max_groups;       ///< Groups (opacity, blend, filter, mask) open or made in one list. Default 2^20, hard 2^26.
  uint64_t max_filter_depth; ///< Filters and backdrop filters nested in one another. Default 2^10, hard 2^16.
  uint64_t max_mask_depth;   ///< Masks, clip paths and mask layers nested in one another. Default 2^10, hard 2^16.
  uint64_t max_picture_bytes;///< Bytes of one picture (a nested painting, a canvas, a widget's answer). Default 2^28, hard 2^32.
  uint64_t max_image_bytes;  ///< Bytes of decoded pixels of one image. Default 2^28, hard 2^32.
  uint64_t max_glyph_runs;   ///< Glyph runs in one list. Default 2^22, hard 2^28.
  uint64_t max_planes;       ///< Planes in one 3D rendering context, after the splitting of intersecting ones. Default 2^12, hard 2^20.
} GLAYPAINT_Limits;

/**
 * @brief The limits to use: every 0 field replaced by its default, every other checked against its hard maximum.
 *
 * @param in The caller's limits, or NULL for all defaults.
 * @param out Receives the resolved limits; it may be the same struct as `in`. Untouched on failure.
 * @param field Receives the name of the field above its hard maximum, or NULL.
 * @return ::GLAYPAINT_OK, or ::GLAYPAINT_ERR_INVALID (no `out`, or a value above the hard maximum, named in `field`).
 */
GLAYPAINT_API GLAYPAINT_Result glaypaint_limits_resolve(const GLAYPAINT_Limits * in, GLAYPAINT_Limits * out,
    const char ** field);

/** @brief The number of fields of ::GLAYPAINT_Limits, for a test that every one has a default and a maximum. */
GLAYPAINT_API unsigned glaypaint_limits_field_count(void);

/**
 * @brief The name, default and hard maximum of field `index` of ::GLAYPAINT_Limits, in declaration order.
 *
 * @return false if `index` is not below ::glaypaint_limits_field_count().
 */
GLAYPAINT_API bool glaypaint_limits_field_info(unsigned index, const char ** name, uint64_t * default_value,
    uint64_t * hard_max);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_LIMITS_H
