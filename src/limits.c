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
 * The limits table: one row per field of GLAYPAINT_Limits, in declaration order.
 */

#include <ghoti.io/layout-paint/macros.h>

#include <ghoti.io/layout-paint/limits.h>

#include <stddef.h>

typedef struct {
  const char * name;
  size_t offset;
  uint64_t default_value;
  uint64_t hard_max;
} Row;

#define ROW(field, d, h) {#field, offsetof(GLAYPAINT_Limits, field), (uint64_t)(d), (uint64_t)(h)}

static const Row rows[] = {
  ROW(max_depth, 1ull << 20, 1ull << 26),
  ROW(max_items, 1ull << 24, 1ull << 30),
  ROW(max_groups, 1ull << 20, 1ull << 26),
  ROW(max_filter_depth, 1ull << 10, 1ull << 16),
  ROW(max_mask_depth, 1ull << 10, 1ull << 16),
  ROW(max_picture_bytes, 1ull << 28, 1ull << 32),
  ROW(max_image_bytes, 1ull << 28, 1ull << 32),
  ROW(max_glyph_runs, 1ull << 22, 1ull << 28),
  ROW(max_planes, 1ull << 12, 1ull << 20),
};

#define ROW_COUNT (sizeof rows / sizeof rows[0])

_Static_assert(sizeof(GLAYPAINT_Limits) == ROW_COUNT * sizeof(uint64_t), "a field of GLAYPAINT_Limits has no row");

static uint64_t * field_of(GLAYPAINT_Limits * limits, const Row * row) {
  return (uint64_t *)((char *)limits + row->offset);
}

GLAYPAINT_Result glaypaint_limits_resolve(const GLAYPAINT_Limits * in, GLAYPAINT_Limits * out, const char ** field) {
  GLAYPAINT_Limits resolved;
  if (field) {
    *field = NULL;
  }
  if (!out) {
    return GLAYPAINT_ERR_INVALID;
  }
  if (in) {
    resolved = *in;
  } else {
    resolved = (GLAYPAINT_Limits){0};
  }
  for (size_t i = 0; i < ROW_COUNT; i++) {
    uint64_t * value = field_of(&resolved, &rows[i]);
    if (*value == 0) {
      *value = rows[i].default_value;
    } else if (*value > rows[i].hard_max) {
      if (field) {
        *field = rows[i].name;
      }
      return GLAYPAINT_ERR_INVALID;
    }
  }
  *out = resolved;
  return GLAYPAINT_OK;
}

unsigned glaypaint_limits_field_count(void) {
  return (unsigned)ROW_COUNT;
}

bool glaypaint_limits_field_info(unsigned index, const char ** name, uint64_t * default_value, uint64_t * hard_max) {
  if (index >= ROW_COUNT) {
    return false;
  }
  if (name) {
    *name = rows[index].name;
  }
  if (default_value) {
    *default_value = rows[index].default_value;
  }
  if (hard_max) {
    *hard_max = rows[index].hard_max;
  }
  return true;
}
