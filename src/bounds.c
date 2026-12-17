/**
 * @file
 *
 * The limits that are properties of the finished list: groups, glyph runs, the nesting of filters and of masks, and the bytes of each
 * picture (design.md, section 10). The items are bounded while the list is built, so this walk is bounded by them.
 *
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

#include "bounds.h"

#include <ghoti.io/shape-scene/shape-scene.h>

#include <string.h>

/** What one list holds, its pictures included: counts that saturate, and the deepest nesting. */
typedef struct Sum {
  uint64_t groups, runs, filters, masks;
} Sum;

typedef struct Seen {
  const GSHSCENE_Resource * picture;
  Sum sum;
} Seen;

typedef struct Walk {
  const GLAYPAINT_Allocator * al;
  const GLAYPAINT_Limits * limits;
  Seen * seen; /**< The pictures already summed: a picture drawn many times is walked once. */
  size_t seen_count, seen_cap;
} Walk;

static uint64_t plus(uint64_t a, uint64_t b) {
  return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

static uint64_t most(uint64_t a, uint64_t b) {
  return a > b ? a : b;
}

static GLAYPAINT_Result list_sum(Walk * w, const GSHSCENE_List * list, Sum * out);

static GLAYPAINT_Result picture_sum(Walk * w, const GSHSCENE_Resource * picture, Sum * out) {
  const GSHSCENE_List * list;
  GLAYPAINT_Result r;
  memset(out, 0, sizeof *out);
  if (!picture) {
    return GLAYPAINT_OK;
  }
  for (size_t i = 0; i < w->seen_count; i++) {
    if (w->seen[i].picture == picture) {
      *out = w->seen[i].sum;
      return GLAYPAINT_OK;
    }
  }
  list = gshscene_resource_picture(picture);
  if (!list) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (gshscene_list_bytes(list) > w->limits->max_picture_bytes) {
    return GLAYPAINT_ERR_LIMIT;
  }
  if ((r = list_sum(w, list, out)) != GLAYPAINT_OK) {
    return r;
  }
  if (w->seen_count == w->seen_cap) {
    size_t cap = w->seen_cap ? w->seen_cap * 2 : 16;
    Seen * more = w->al->realloc_fn(w->al->ctx, w->seen, cap * sizeof *more);
    if (!more) {
      return GLAYPAINT_ERR_OOM;
    }
    w->seen = more;
    w->seen_cap = cap;
  }
  w->seen[w->seen_count].picture = picture;
  w->seen[w->seen_count++].sum = *out;
  return GLAYPAINT_OK;
}

/** Adds what a picture drawn at a point of `list` holds, under the `filters` and `masks` open there. */
static GLAYPAINT_Result drawn(Walk * w, const GSHSCENE_Resource * picture, uint64_t filters, uint64_t masks, Sum * out) {
  Sum inner;
  GLAYPAINT_Result r = picture_sum(w, picture, &inner);
  out->groups = plus(out->groups, inner.groups);
  out->runs = plus(out->runs, inner.runs);
  out->filters = most(out->filters, filters + inner.filters);
  out->masks = most(out->masks, masks + inner.masks);
  return r;
}

static GLAYPAINT_Result list_sum(Walk * w, const GSHSCENE_List * list, Sum * out) {
  size_t count = gshscene_list_count(list), depth = 0, cap = 0;
  unsigned char * open = NULL; /* per open group: 1 filtered, 2 masked */
  uint64_t filters = 0, masks = 0;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  for (size_t i = 0; r == GLAYPAINT_OK && i < count; i++) {
    const GSHSCENE_Item * it = NULL;
    if (gshscene_list_item(list, i, &it) != GSHSCENE_OK) {
      r = GLAYPAINT_ERR_INTERNAL;
    }
    else if (it->kind == GSHSCENE_ITEM_GROUP_PUSH) {
      unsigned char flags = (unsigned char)((it->group.filter ? 1 : 0) | (it->group.soft_mask ? 2 : 0));
      GSHSCENE_Filter filter;
      GSHSCENE_Mask mask;
      if (depth == cap) {
        unsigned char * more = w->al->realloc_fn(w->al->ctx, open, cap ? cap * 2 : 32);
        if (!more) {
          r = GLAYPAINT_ERR_OOM;
          break;
        }
        open = more;
        cap = cap ? cap * 2 : 32;
      }
      open[depth++] = flags;
      filters += flags & 1;
      masks += flags >> 1;
      out->groups = plus(out->groups, 1);
      out->filters = most(out->filters, filters);
      out->masks = most(out->masks, masks);
      if (it->group.filter && gshscene_resource_filter(it->group.filter, &filter) == GSHSCENE_OK) {
        r = drawn(w, filter.picture, filters, masks, out);
      }
      if (r == GLAYPAINT_OK && it->group.soft_mask && gshscene_resource_mask(it->group.soft_mask, &mask) == GSHSCENE_OK) {
        r = drawn(w, mask.picture, filters, masks, out);
      }
    }
    else if (it->kind == GSHSCENE_ITEM_GROUP_POP && depth) {
      unsigned char flags = open[--depth];
      filters -= flags & 1;
      masks -= flags >> 1;
    }
    else if (it->resource && gshscene_resource_kind(it->resource) == GSHSCENE_RESOURCE_GLYPH_RUN) {
      out->runs = plus(out->runs, 1);
    }
    else if (it->resource && gshscene_resource_kind(it->resource) == GSHSCENE_RESOURCE_PICTURE) {
      r = drawn(w, it->resource, filters, masks, out);
    }
    if (r == GLAYPAINT_OK && it && it->paint.resource && gshscene_resource_kind(it->paint.resource) == GSHSCENE_RESOURCE_PATTERN) {
      GSHSCENE_Pattern pattern;
      if (gshscene_resource_pattern(it->paint.resource, &pattern) == GSHSCENE_OK) {
        r = drawn(w, pattern.tile, filters, masks, out);
      }
    }
  }
  w->al->free_fn(w->al->ctx, open);
  return r;
}

GLAYPAINT_Result glaypaint__bounds_check(const GLAYPAINT_Allocator * al, const GSHSCENE_List * list, const GLAYPAINT_Limits * limits) {
  Walk w;
  Sum sum;
  GLAYPAINT_Result r;
  memset(&w, 0, sizeof w);
  memset(&sum, 0, sizeof sum);
  w.al = al;
  w.limits = limits;
  r = list_sum(&w, list, &sum);
  if (r == GLAYPAINT_OK && (sum.groups > limits->max_groups || sum.runs > limits->max_glyph_runs ||
                               sum.filters > limits->max_filter_depth || sum.masks > limits->max_mask_depth)) {
    r = GLAYPAINT_ERR_LIMIT;
  }
  al->free_fn(al->ctx, w.seen);
  return r;
}
