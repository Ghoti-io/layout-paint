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


#include "partial.h"

#include <stdlib.h>
#include <string.h>

typedef struct Part {
  double length; ///< Device pixels, or the weight of a `fr` part.
  bool flex;
} Part;

static double dmin(double a, double b) {
  return a < b ? a : b;
}

static double dmax(double a, double b) {
  return a > b ? a : b;
}

static void * alloc(const GLAYPAINT_Painter * p, size_t n, size_t size) {
  return p->allocator.calloc_fn(p->allocator.ctx, n ? n : 1, size);
}

static void release(const GLAYPAINT_Painter * p, void * ptr) {
  if (ptr) {
    p->allocator.free_fn(p->allocator.ctx, ptr);
  }
}

size_t glaypaint__spans_intersect(const double * a, size_t na, const double * b, size_t nb, double * out) {
  size_t i = 0, j = 0, n = 0;
  while (i < na && j < nb) {
    double lo = dmax(a[2 * i], b[2 * j]), hi = dmin(a[2 * i + 1], b[2 * j + 1]);
    if (hi > lo) {
      out[2 * n] = lo;
      out[2 * n + 1] = hi;
      n++;
    }
    if (a[2 * i + 1] < b[2 * j + 1]) {
      i++;
    }
    else {
      j++;
    }
  }
  return n;
}

static bool is_none(const GMARK_CSS_Value * v) {
  return !v || glaypaint__is_keyword(v, "none");
}

/** The parts of a `border-*-clip` value, lengths and percentages (of `side`) resolved, `fr` parts as weights. */
static GLAYPAINT_Result clip_parts(const GLAYPAINT_Painter * painter, const GMARK_CSS_Value * v, double zoom, double dpr, double side,
    Part ** out, size_t * count) {
  size_t n = v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  Part * parts = alloc(painter, n, sizeof *parts);
  if (!parts) {
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * e = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (e->kind == GMARK_CSS_VAL_DIMENSION && e->unit == GMARK_CSS_UNIT_FR) {
      parts[i].flex = true;
      parts[i].length = e->number > 0 ? e->number : 0;
    }
    else if (!glaypaint__read_length(e, zoom, dpr, side, &parts[i].length)) {
      release(painter, parts);
      return GLAYPAINT_ERR_INTERNAL;
    }
    else if (parts[i].length < 0) {
      parts[i].length = 0;
    }
  }
  *out = parts;
  *count = n;
  return GLAYPAINT_OK;
}

/** Lay `parts` along a side of `side` px (CSS Borders 4, border-clip): lengths first, the rest shared by the `fr` parts, `1fr` last when there is none. */
static GLAYPAINT_Result clip_spans(const GLAYPAINT_Painter * painter, const Part * parts, size_t n, double side, double ** out, size_t * count) {
  double fixed = 0, weights = 0, share = 0, at = 0;
  size_t total = n, k = 0;
  double * spans;
  bool implied = true;
  for (size_t i = 0; i < n; i++) {
    if (parts[i].flex) {
      weights += parts[i].length;
      implied = false;
    }
    else {
      fixed += parts[i].length;
    }
  }
  if (implied) {
    total++;
  }
  if (fixed < side) {
    double rest = side - fixed;
    if (implied) {
      share = rest;
    }
    else if (weights > 0) {
      share = rest / weights;
    }
  }
  spans = alloc(painter, total, 2 * sizeof *spans);
  if (!spans) {
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; i < total; i++) {
    double len = i == n ? share : parts[i].flex ? parts[i].length * share : parts[i].length, from = at, to = at + len;
    at = to;
    if (i % 2 == 0 && dmin(to, side) > dmax(from, 0)) {
      spans[2 * k] = dmax(from, 0);
      spans[2 * k + 1] = dmin(to, side);
      k++;
    }
  }
  *out = spans;
  *count = k;
  return GLAYPAINT_OK;
}

/** One `border-limit` side's stretch: `ex0` and `ex1` are the corner areas at the start and end of the side, `side` its length. */
static GLAYPAINT_Result limit_spans(const GLAYPAINT_Painter * painter, int side_index, int mode, bool has, double dist, double side, double ex0,
    double ex1, double ** out, size_t * count, bool * limited) {
  /* mode: 0 all, 1 sides, 2 corners, 3 left, 4 right, 5 top, 6 bottom (the keyword); `dist` is device pixels, or a share of the side when negative. */
  bool horizontal = side_index == GLAYPAINT_TOP || side_index == GLAYPAINT_BOTTOM;
  double a0 = 0, b0 = 0, a1 = 0, b1 = 0; /* the two stretches: [a0, b0] at the start, [a1, b1] at the end */
  bool start = false, end = false;
  double * spans;
  size_t k = 0;
  double reach = 0;
  *limited = true;
  if (mode == 0 || ((mode == 3 || mode == 4) && !horizontal) || ((mode == 5 || mode == 6) && horizontal)) {
    *limited = false;
    *out = NULL;
    *count = 0;
    return GLAYPAINT_OK;
  }
  if (mode == 1) {
    double lo = ex0, hi = side - ex1, mid = (lo + hi) / 2;
    if (hi < lo) {
      hi = lo;
      mid = lo;
    }
    if (has) {
      double len = dist < 0 ? -dist * side : dist, half = dmin(len, hi - lo) / 2;
      lo = mid - half;
      hi = mid + half;
    }
    spans = alloc(painter, 1, 2 * sizeof *spans);
    if (!spans) {
      return GLAYPAINT_ERR_OOM;
    }
    if (hi > lo) {
      spans[0] = lo;
      spans[1] = hi;
      k = 1;
    }
    *out = spans;
    *count = k;
    return GLAYPAINT_OK;
  }
  /* corners, and the side keywords on the sides they limit: both corner areas are drawn (a keyword's entire sides own the corners
   * at their ends, and a corner is drawn whole, both halves); the distance goes into the side from the corner the keyword
   * names, both for `corners`. */
  start = true;
  end = true;
  {
    bool far_start = mode == 2 || mode == 3 || mode == 5, far_end = mode == 2 || mode == 4 || mode == 6;
    reach = ex0;
    if (has && far_start) {
      reach = dist < 0 ? dmax(ex0, -dist * side) : ex0 + dist;
    }
    a0 = 0;
    b0 = dmin(reach, side);
    reach = ex1;
    if (has && far_end) {
      reach = dist < 0 ? dmax(ex1, -dist * side) : ex1 + dist;
    }
    a1 = dmax(side - reach, 0);
    b1 = side;
  }
  spans = alloc(painter, 2, 2 * sizeof *spans);
  if (!spans) {
    return GLAYPAINT_ERR_OOM;
  }
  if (start && b0 > a0) {
    spans[2 * k] = a0;
    spans[2 * k + 1] = b0;
    k++;
  }
  if (end && b1 > a1) {
    if (k && a1 <= spans[2 * k - 1]) {
      spans[2 * k - 1] = b1; /* the two meet: one stretch */
    }
    else {
      spans[2 * k] = a1;
      spans[2 * k + 1] = b1;
      k++;
    }
  }
  *out = spans;
  *count = k;
  return GLAYPAINT_OK;
}

static int limit_mode(const GMARK_CSS_Value * v, const GMARK_CSS_Value ** distance) {
  static const char * const names[] = {"all", "sides", "corners", "left", "right", "top", "bottom"};
  const GMARK_CSS_Value * first = v && v->kind == GMARK_CSS_VAL_LIST && v->child_count ? &v->children[0] : v;
  *distance = v && v->kind == GMARK_CSS_VAL_LIST && v->child_count > 1 ? &v->children[1] : NULL;
  for (int i = 0; i < 7; i++) {
    if (first && glaypaint__is_keyword(first, names[i])) {
      return i;
    }
  }
  return 0;
}

GLAYPAINT_Result glaypaint__partial_read(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, double zoom,
    double dpr, double w, double h, const double rx[4], const double ry[4], GLAYPAINT_Partial * out) {
  const GLAYPAINT_Props * P = &painter->props;
  const GMARK_CSS_Value * lv = gmark_css_computed_root(style, P->border_limit), * dist = NULL;
  int mode = limit_mode(lv, &dist);
  bool has = dist != NULL;
  double d = 0;
  /* Corner areas along each side, from its start to its end. */
  const double ex[4][2] = {{rx[GLAYPAINT_TL], rx[GLAYPAINT_TR]}, {ry[GLAYPAINT_TR], ry[GLAYPAINT_BR]},
      {rx[GLAYPAINT_BL], rx[GLAYPAINT_BR]}, {ry[GLAYPAINT_TL], ry[GLAYPAINT_BL]}};
  GLAYPAINT_Result r = GLAYPAINT_OK;
  memset(out, 0, sizeof *out);
  if (has) {
    if (dist->kind == GMARK_CSS_VAL_PERCENTAGE) {
      d = -dist->number / 100.0;
    }
    else if (!glaypaint__read_length(dist, zoom, dpr, 0, &d) || d < 0) {
      return GLAYPAINT_ERR_INTERNAL;
    }
  }
  for (int s = 0; s < 4; s++) {
    bool horizontal = s == GLAYPAINT_TOP || s == GLAYPAINT_BOTTOM;
    double side = horizontal ? w : h, * limit = NULL, * clip = NULL, * both = NULL;
    size_t nl = 0, nc = 0;
    bool limited = false;
    const GMARK_CSS_Value * cv = gmark_css_computed_root(style, P->border_clip[s]);
    if ((r = limit_spans(painter, s, mode, has, d, side, ex[s][0], ex[s][1], &limit, &nl, &limited)) != GLAYPAINT_OK) {
      return r;
    }
    if (!is_none(cv)) {
      Part * parts = NULL;
      size_t n = 0;
      if ((r = clip_parts(painter, cv, zoom, dpr, side, &parts, &n)) != GLAYPAINT_OK ||
          (r = clip_spans(painter, parts, n, side, &clip, &nc)) != GLAYPAINT_OK) {
        release(painter, parts);
        release(painter, limit);
        glaypaint__partial_free(painter, out);
        return r;
      }
      release(painter, parts);
      if (limited) {
        both = alloc(painter, nl + nc, 2 * sizeof *both);
        if (!both) {
          release(painter, limit);
          release(painter, clip);
          glaypaint__partial_free(painter, out);
          return GLAYPAINT_ERR_OOM;
        }
        nc = glaypaint__spans_intersect(limit, nl, clip, nc, both);
        release(painter, clip);
        clip = both;
        release(painter, limit);
      }
      out->limited[s] = true;
      out->n[s] = nc;
      out->span[s] = clip;
    }
    else if (limited) {
      out->limited[s] = true;
      out->n[s] = nl;
      out->span[s] = limit;
    }
    else {
      release(painter, limit);
    }
  }
  return GLAYPAINT_OK;
}

void glaypaint__partial_free(const GLAYPAINT_Painter * painter, GLAYPAINT_Partial * partial) {
  for (int s = 0; s < 4; s++) {
    release(painter, partial->span[s]);
  }
  memset(partial, 0, sizeof *partial);
}
