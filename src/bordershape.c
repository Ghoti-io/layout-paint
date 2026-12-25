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
 * `border-shape` (CSS Borders 4, "Border Shaping"). The shapes are read as `clip-path`'s are (clippath.c), against the geometry box
 * each names: with two shapes the first defaults to the border box and the second to the padding box, with one it defaults to the
 * half border box. The area between two shapes is the outer one filled with the inner one cut out of it; a single shape is stroked.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "bordershape.h"
#include "clippath.h"
#include "dash.h"
#include "filter.h"
#include "group.h"
#include "mask.h"
#include "shadow.h"

#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>
#include <ghoti.io/shape-geometry/along.h>
#include <ghoti.io/shape-geometry/shapes.h>
#include <ghoti.io/shape-scene/shape-scene.h>

#include <string.h>

static GLAYPAINT_Result from_scene(GSHSCENE_Result r) {
  switch (r) {
    case GSHSCENE_OK: return GLAYPAINT_OK;
    case GSHSCENE_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    case GSHSCENE_ERR_OOM: return GLAYPAINT_ERR_OOM;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

static const GMARK_CSS_Value * value_of(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style) {
  GMARK_CSS_Property_Id id = gmark_css_registry_find_property(painter->registry, "border-shape", 12);
  bool initial = true;
  if (!style || !id || gmark_css_computed_is_initial_status(style, id, &initial) != GMARK_CSS_OK || initial) {
    return NULL;
  }
  return gmark_css_computed_root(style, id);
}

bool glaypaint__border_shape_active(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = value_of(painter, style);
  return v && !glaypaint__is_keyword(v, "none");
}

typedef struct Shapes {
  const GMARK_CSS_Value * fn[2];
  const char * box[2];
  size_t count;
} Shapes;

static bool is_box(const GMARK_CSS_Value * v) {
  static const char * const names[] = {"border-box", "padding-box", "content-box", "margin-box", "half-border-box", "fill-box", "stroke-box", "view-box"};
  for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
    if (glaypaint__is_keyword(v, names[i])) {
      return true;
    }
  }
  return false;
}

/** `v` as one or two shapes, each with its geometry box, or false when it is neither. */
static bool read_shapes(const GMARK_CSS_Value * v, Shapes * out) {
  memset(out, 0, sizeof *out);
  if (v->kind == GMARK_CSS_VAL_FUNCTION) {
    out->fn[out->count++] = v;
    return true;
  }
  if (v->kind != GMARK_CSS_VAL_LIST) {
    return false;
  }
  for (size_t i = 0; i < v->child_count; i++) {
    const GMARK_CSS_Value * c = &v->children[i];
    if (c->kind == GMARK_CSS_VAL_FUNCTION) {
      if (out->count == 2) {
        return false;
      }
      out->fn[out->count++] = c;
    }
    else if (c->kind == GMARK_CSS_VAL_LIST) {
      Shapes inner;
      if (!read_shapes(c, &inner)) {
        return false;
      }
      for (size_t k = 0; k < inner.count; k++) {
        if (out->count == 2) {
          return false;
        }
        out->fn[out->count] = inner.fn[k];
        out->box[out->count] = inner.box[k];
        out->count++;
      }
    }
    else if (is_box(c) && out->count > 0) {
      out->box[out->count - 1] = c->text.data;
    }
    else {
      return false;
    }
  }
  return out->count > 0;
}

/** Shape `k` as a path, the rule it is filled by, and whether it was valid and had area. */
static GLAYPAINT_Result shape_path(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const Shapes * sh, size_t k, GSHGEOM_Path ** out,
    GSHGEOM_Fill_Rule * rule, bool * valid) {
  static const char * const defaults[3] = {"half-border-box", "border-box", "padding-box"};
  const char * box = sh->box[k] ? sh->box[k] : defaults[sh->count == 1 ? 0 : 1 + k];
  GLAYPAINT_RoundRect edge;
  bool empty = false;
  GLAYPAINT_Result r;
  *out = NULL;
  *valid = true;
  if (!glaypaint__shape_box(s, g, box, &edge)) {
    return glaypaint_report_refuse(s->report, "border-shape", "5.9.2");
  }
  /* The border radii are ignored (as if zero) under `border-shape`: the reference box is square. */
  r = glaypaint__basic_shape_path(s->painter, g->zoom, sh->fn[k], &edge.r, out, rule, valid, &empty);
  if (r == GLAYPAINT_OK && empty) {
    *valid = true;
  }
  return r;
}

static GLAYPAINT_Result paths_of(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, Shapes * sh, GSHGEOM_Path * paths[2],
    GSHGEOM_Fill_Rule rules[2], bool * valid) {
  const GMARK_CSS_Value * v = value_of(s->painter, g->style);
  GLAYPAINT_Result r = GLAYPAINT_OK;
  paths[0] = paths[1] = NULL;
  rules[0] = rules[1] = GSHGEOM_FILL_NONZERO;
  *valid = false;
  if (!v || !read_shapes(v, sh)) {
    return GLAYPAINT_OK;
  }
  *valid = true;
  for (size_t k = 0; k < sh->count && r == GLAYPAINT_OK; k++) {
    bool ok;
    r = shape_path(s, g, sh, k, &paths[k], &rules[k], &ok);
    *valid = *valid && ok;
  }
  if (r != GLAYPAINT_OK || !*valid) {
    for (int k = 0; k < 2; k++) {
      if (paths[k]) {
        gshgeom_path_destroy(paths[k]);
        paths[k] = NULL;
      }
    }
  }
  return r;
}

bool glaypaint__border_shape_reach(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, double width, GLAYPAINT_Rect * out) {
  Shapes sh;
  GSHGEOM_Path * paths[2];
  GSHGEOM_Fill_Rule rules[2];
  GSHGEOM_Bounds b;
  bool valid, ok;
  if (paths_of(s, g, &sh, paths, rules, &valid) != GLAYPAINT_OK || !valid) {
    return false;
  }
  ok = paths[0] && gshgeom_path_bounds(paths[0], &b) == GSHGEOM_OK && !b.empty;
  for (int k = 0; k < 2; k++) {
    if (paths[k]) {
      gshgeom_path_destroy(paths[k]);
    }
  }
  if (ok) {
    /* A miter of a stroke goes further out than half its width. */
    /* And a pixel more, so that the area's own edge covers no pixel the mask covers in part. */
    const double grow = (sh.count == 1 ? 2 * width : 0) + 1;
    out->x = b.min.x - grow;
    out->y = b.min.y - grow;
    out->w = b.max.x - b.min.x + 2 * grow;
    out->h = b.max.y - b.min.y + 2 * grow;
  }
  return ok;
}

GLAYPAINT_Result glaypaint__border_shape_clip(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, bool * pushed) {
  Shapes sh;
  GSHGEOM_Path * paths[2];
  GSHGEOM_Fill_Rule rules[2];
  bool valid;
  GLAYPAINT_Result r = paths_of(s, g, &sh, paths, rules, &valid);
  *pushed = false;
  if (r != GLAYPAINT_OK || !valid) {
    return r;
  }
  if (paths[1]) {
    gshgeom_path_destroy(paths[1]);
  }
  if (!paths[0]) {
    /* A shape of no area keeps nothing of the background. */
    if (gshgeom_path_create(NULL, NULL, 2, &paths[0]) != GSHGEOM_OK) {
      return GLAYPAINT_ERR_OOM;
    }
    if (gshgeom_path_add_rect(paths[0], 0, 0, 0, 0, 0, 0) != GSHGEOM_OK) {
      gshgeom_path_destroy(paths[0]);
      return GLAYPAINT_ERR_INTERNAL;
    }
  }
  *pushed = true;
  return glaypaint__clip_push_path(s, s->map, paths[0], rules[0]);
}

static GLAYPAINT_Result fill_path(const GLAYPAINT_Surface * s, GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule, const double rgba[4]) {
  const GSHSCENE_Resource * res = NULL;
  GSHGEOM_Map m = glaypaint__aff_map(s->map);
  GSHSCENE_Paint paint;
  GSHSCENE_Result sr = gshscene_store_intern_path(s->store, path, &res);
  GLAYPAINT_Result r;
  gshgeom_path_destroy(path);
  if (sr != GSHSCENE_OK) {
    return from_scene(sr);
  }
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_SOLID;
  memcpy(paint.rgba, rgba, sizeof paint.rgba);
  glaypaint__label_paint(s->painter, paint.rgba, &paint.space);
  if ((r = s->count(s->ctx)) != GLAYPAINT_OK) {
    gshscene_resource_release(res);
    return r;
  }
  sr = gshscene_list_fill(s->list, res, &m, rule, &paint, 0, 0.0);
  gshscene_resource_release(res);
  return from_scene(sr);
}

GLAYPAINT_Result glaypaint__border_shape_draw(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, double width, const double rgba[4], bool * drawn) {
  Shapes sh;
  GSHGEOM_Path * paths[2];
  GSHGEOM_Fill_Rule rules[2];
  bool valid;
  GLAYPAINT_Result r = paths_of(s, g, &sh, paths, rules, &valid), q;
  *drawn = false;
  if (r != GLAYPAINT_OK || !valid) {
    return r;
  }
  *drawn = true;
  if (!(rgba[3] > 0)) {
    for (int k = 0; k < 2; k++) {
      if (paths[k]) {
        gshgeom_path_destroy(paths[k]);
      }
    }
    return GLAYPAINT_OK;
  }
  if (sh.count == 2) {
    /* The outer shape filled, the inner one cut out of it by a group that removes what it covers. */
    GLAYPAINT_GroupEffect e;
    GSHGEOM_Path * outer = paths[0], * inner = paths[1];
    if (!outer) {
      if (inner) {
        gshgeom_path_destroy(inner);
      }
      return GLAYPAINT_OK;
    }
    memset(&e, 0, sizeof e);
    e.opacity = 1.0;
    e.blend = GSHSCENE_COMPOSITE_SRC_OVER;
    if ((r = s->count(s->ctx)) != GLAYPAINT_OK || (r = glaypaint__group_push(s->list, &e)) != GLAYPAINT_OK) {
      gshgeom_path_destroy(outer);
      if (inner) {
        gshgeom_path_destroy(inner);
      }
      return r;
    }
    r = fill_path(s, outer, rules[0], rgba);
    if (r == GLAYPAINT_OK && inner) {
      static const double opaque[4] = {0, 0, 0, 1};
      e.blend = GSHSCENE_COMPOSITE_DEST_OUT;
      if ((r = s->count(s->ctx)) == GLAYPAINT_OK && (r = glaypaint__group_push(s->list, &e)) == GLAYPAINT_OK) {
        r = fill_path(s, inner, rules[1], opaque);
        q = glaypaint__group_pop(s->list);
        r = r != GLAYPAINT_OK ? r : q;
      }
      else {
        gshgeom_path_destroy(inner);
      }
    }
    else if (inner) {
      gshgeom_path_destroy(inner);
    }
    q = glaypaint__group_pop(s->list);
    return r != GLAYPAINT_OK ? r : q;
  }
  /* One shape: a stroke along it. */
  if (!paths[0]) {
    return GLAYPAINT_OK;
  }
  if (!(width > 0)) {
    gshgeom_path_destroy(paths[0]);
    return GLAYPAINT_OK;
  }
  {
    const GSHSCENE_Resource * centerline = NULL, * style_res = NULL;
    GSHSCENE_Stroke_Style style;
    GSHSCENE_Paint paint;
    GSHGEOM_Map m = glaypaint__aff_map(s->map);
    GSHSCENE_Result sr;
    gshscene_stroke_style_init(&style);
    style.width = width;
    memset(&paint, 0, sizeof paint);
    paint.kind = GSHSCENE_PAINT_SOLID;
    memcpy(paint.rgba, rgba, sizeof paint.rgba);
    glaypaint__label_paint(s->painter, paint.rgba, &paint.space);
    sr = gshscene_store_intern_path(s->store, paths[0], &centerline);
    gshgeom_path_destroy(paths[0]);
    if (sr != GSHSCENE_OK) {
      return from_scene(sr);
    }
    if ((sr = gshscene_store_intern_stroke_style(s->store, &style, &style_res)) != GSHSCENE_OK) {
      gshscene_resource_release(centerline);
      return from_scene(sr);
    }
    if ((r = s->count(s->ctx)) == GLAYPAINT_OK) {
      sr = gshscene_list_stroke(s->list, centerline, style_res, &m, &paint, 0, 0.0);
      r = from_scene(sr);
    }
    gshscene_resource_release(centerline);
    gshscene_resource_release(style_res);
    return r;
  }
}

/* What is within `reach` of the area of a path: the area and a stroke twice as wide along its edge. */
static GLAYPAINT_Result grown(const GLAYPAINT_Surface * s, const GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule, double reach, const double rgba[4]) {
  const GSHSCENE_Resource * res = NULL, * style_res = NULL;
  GSHSCENE_Stroke_Style style;
  GSHSCENE_Paint paint;
  GSHGEOM_Map m = glaypaint__aff_map(s->map);
  GSHSCENE_Result sr = gshscene_store_intern_path(s->store, path, &res);
  GLAYPAINT_Result r;
  if (sr != GSHSCENE_OK) {
    return from_scene(sr);
  }
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_SOLID;
  memcpy(paint.rgba, rgba, sizeof paint.rgba);
  glaypaint__label_paint(s->painter, paint.rgba, &paint.space);
  if ((r = s->count(s->ctx)) == GLAYPAINT_OK) {
    r = from_scene(gshscene_list_fill(s->list, res, &m, rule, &paint, 0, 0.0));
  }
  if (r == GLAYPAINT_OK && reach > 0) {
    gshscene_stroke_style_init(&style);
    style.width = 2 * reach;
    sr = gshscene_store_intern_stroke_style(s->store, &style, &style_res);
    if (sr != GSHSCENE_OK) {
      r = from_scene(sr);
    }
    else if ((r = s->count(s->ctx)) == GLAYPAINT_OK) {
      r = from_scene(gshscene_list_stroke(s->list, res, style_res, &m, &paint, 0, 0.0));
    }
  }
  gshscene_resource_release(style_res);
  gshscene_resource_release(res);
  return r;
}

/** How far apart the points of an offset line are taken, in device px, and how many at the most along one subpath. */
#define OFFSET_STEP 1.5
#define OFFSET_POINTS_MAX 4096

/** A point of the offset line, and its direction there. */
typedef struct OffsetPoint {
  double x, y, tx, ty;
} OffsetPoint;

/**
 * The line `d` outside subpath `[begin, end]` of a measured path, as a polyline: points taken along the path and moved out
 * along its normal, and where it turns a corner the meeting of the two moved sides (a miter). `out` holds
 * `2 * OFFSET_POINTS_MAX` points. Returns their count, 0 where the subpath has no length.
 */
static size_t offset_line(const GSHGEOM_Measured * measured, const GSHGEOM_Measured_Subpath * sub, double d, OffsetPoint * out) {
  const double length = sub->end - sub->begin;
  OffsetPoint at[2], first = {0, 0, 0, 0}, last = {0, 0, 0, 0};
  double area = 0, sign, p0x = 0, p0y = 0, px = 0, py = 0;
  size_t n, count = 0, taken = 0;
  GSHGEOM_Measured_Frame f;
  if (!(length > 0)) {
    return 0;
  }
  n = length / OFFSET_STEP > OFFSET_POINTS_MAX ? OFFSET_POINTS_MAX : (size_t)gmath_ceil(length / OFFSET_STEP);
  n = n < 8 ? 8 : n;
  /* Which way the subpath winds (the shoelace sum), so that "out" is away from what it encloses. */
  for (size_t i = 0; i < n; i++) {
    if (gshgeom_measured_at_clamped(measured, sub->begin + length * (double)i / (double)n, &f) != GSHGEOM_OK) {
      return 0;
    }
    if (i == 0) {
      p0x = f.point.x;
      p0y = f.point.y;
    }
    else {
      area += (px - p0x) * (f.point.y - p0y) - (f.point.x - p0x) * (py - p0y);
    }
    px = f.point.x;
    py = f.point.y;
  }
  sign = area < 0 ? -1 : 1;
  for (size_t i = 0; i < n + (sub->closed ? 0 : 1); i++) {
    /* Half a step in from the ends of the subpath, where a side of the path may end and another begin. */
    const double s = sub->begin + length * (double)i / (double)n;
    if (gshgeom_measured_at_clamped(measured, i == 0 ? s + length * 1e-9 : s, &f) != GSHGEOM_OK || !f.has_tangent) {
      continue;
    }
    at[0].x = f.point.x + sign * f.tangent.y * d;
    at[0].y = f.point.y - sign * f.tangent.x * d;
    at[0].tx = f.tangent.x;
    at[0].ty = f.tangent.y;
    if (taken && last.tx * at[0].tx + last.ty * at[0].ty < 0.94) {
      const double det = last.tx * at[0].ty - last.ty * at[0].tx;
      if (det > 1e-9 || det < -1e-9) {
        const double u = ((at[0].x - last.x) * at[0].ty - (at[0].y - last.y) * at[0].tx) / det;
        at[1].x = last.x + u * last.tx;
        at[1].y = last.y + u * last.ty;
        if (gmath_hypot(at[1].x - last.x, at[1].y - last.y) <= 4 * d + 2 * OFFSET_STEP) {
          at[1].tx = at[0].tx;
          at[1].ty = at[0].ty;
          out[count++] = at[1];
        }
      }
    }
    out[count++] = at[0];
    if (!taken++) {
      first = at[0];
    }
    last = at[0];
  }
  if (sub->closed && taken > 1 && last.tx * first.tx + last.ty * first.ty < 0.94) {
    const double det = last.tx * first.ty - last.ty * first.tx;
    if (det > 1e-9 || det < -1e-9) {
      const double u = ((first.x - last.x) * first.ty - (first.y - last.y) * first.tx) / det;
      const double x = last.x + u * last.tx, y = last.y + u * last.ty;
      if (gmath_hypot(x - last.x, y - last.y) <= 4 * d + 2 * OFFSET_STEP) {
        /* The line starts where the path does, at the corner, so that a dash begins there. */
        memmove(out + 1, out, count * sizeof *out);
        out[0].x = x;
        out[0].y = y;
        count++;
      }
    }
  }
  return count;
}

/** The dashes or dots of one offset line, `width` wide, laid out along its length. */
static GLAYPAINT_Result stroke_marks(const GLAYPAINT_Surface * s, const OffsetPoint * p, size_t count, bool closed, double width, bool dotted,
    const double rgba[4]) {
  const GSHSCENE_Resource * line = NULL, * style_res = NULL;
  GSHGEOM_Path * path = NULL;
  GSHSCENE_Stroke_Style style;
  GSHSCENE_Paint paint;
  GSHGEOM_Map m = glaypaint__aff_map(s->map);
  GLAYPAINT_DashPlan plan;
  GSHGEOM_Result g;
  GSHSCENE_Result sr;
  GLAYPAINT_Result r;
  double length = 0, dashes[2];
  if (count < 2) {
    return GLAYPAINT_OK;
  }
  for (size_t i = 1; i < count + (closed ? 1 : 0); i++) {
    length += gmath_hypot(p[i % count].x - p[i - 1].x, p[i % count].y - p[i - 1].y);
  }
  plan = glaypaint__dash_plan(dotted, width, gmath_floor(length + 1.0e-9), closed);
  if ((g = gshgeom_path_create(NULL, NULL, 2, &path)) != GSHGEOM_OK) {
    return g == GSHGEOM_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INTERNAL;
  }
  for (size_t i = 0; i < count && g == GSHGEOM_OK; i++) {
    GSHGEOM_Point q = {p[i].x, p[i].y, 0};
    g = i == 0 ? gshgeom_path_move_to(path, q) : gshgeom_path_line_to(path, q);
  }
  if (g == GSHGEOM_OK && closed) {
    g = gshgeom_path_close(path);
  }
  if (g != GSHGEOM_OK) {
    gshgeom_path_destroy(path);
    return g == GSHGEOM_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INTERNAL;
  }
  gshscene_stroke_style_init(&style);
  style.width = width;
  style.cap = dotted && !plan.square ? GSHSCENE_STROKE_CAP_ROUND : GSHSCENE_STROKE_CAP_BUTT;
  style.degenerate = GSHSCENE_STROKE_DEGENERATE_DRAW;
  if (!plan.solid) {
    /* The plan is for a whole number of pixels, as a box's is; along this line it is spread over all of its length, so that the
       last dash ends where the first begins. */
    const double fit = closed && !plan.square ? length / gmath_floor(length + 1.0e-9) : 1;
    dashes[0] = plan.dash * fit;
    dashes[1] = plan.gap * fit;
    style.dash_count = 2;
    style.dashes = dashes;
  }
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_SOLID;
  memcpy(paint.rgba, rgba, sizeof paint.rgba);
  glaypaint__label_paint(s->painter, paint.rgba, &paint.space);
  sr = gshscene_store_intern_path(s->store, path, &line);
  gshgeom_path_destroy(path);
  if (sr == GSHSCENE_OK) {
    sr = gshscene_store_intern_stroke_style(s->store, &style, &style_res);
  }
  r = from_scene(sr);
  if (r == GLAYPAINT_OK && (r = s->count(s->ctx)) == GLAYPAINT_OK) {
    r = from_scene(gshscene_list_stroke(s->list, line, style_res, &m, &paint, 0, 0.0));
  }
  gshscene_resource_release(line);
  gshscene_resource_release(style_res);
  return r;
}

/** The dashes or dots of an outline `width` wide whose middle is `d` outside `path`. */
static GLAYPAINT_Result outline_marks(const GLAYPAINT_Surface * s, const GSHGEOM_Path * path, double d, double width, bool dotted,
    const double rgba[4]) {
  const GLAYPAINT_Allocator * a = &s->painter->allocator;
  GSHGEOM_Measured * measured = NULL;
  OffsetPoint * points;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  GSHGEOM_Result g = gshgeom_measured_create(NULL, NULL, path, 0, &measured);
  if (g != GSHGEOM_OK) {
    return g == GSHGEOM_ERR_OOM ? GLAYPAINT_ERR_OOM : g == GSHGEOM_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_INTERNAL;
  }
  if (!(points = a->malloc_fn(a->ctx, 2 * OFFSET_POINTS_MAX * sizeof *points + sizeof *points))) {
    gshgeom_measured_destroy(measured);
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; i < gshgeom_measured_subpath_count(measured) && r == GLAYPAINT_OK; i++) {
    GSHGEOM_Measured_Subpath sub;
    if (gshgeom_measured_subpath(measured, i, &sub) == GSHGEOM_OK) {
      const size_t count = offset_line(measured, &sub, d, points);
      r = stroke_marks(s, points, count, sub.closed != 0, width, dotted, rgba);
    }
  }
  a->free_fn(a->ctx, points);
  gshgeom_measured_destroy(measured);
  return r;
}

GLAYPAINT_Result glaypaint__border_shape_outline(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, double from, double half, double width,
    bool twin, GLAYPAINT_OutlinePattern pattern, const double rgba[4], bool * drawn) {
  static const double opaque[4] = {0, 0, 0, 1};
  Shapes sh;
  GSHGEOM_Path * paths[2];
  GSHGEOM_Fill_Rule rules[2];
  bool valid;
  GLAYPAINT_Result r = paths_of(s, g, &sh, paths, rules, &valid), q;
  *drawn = false;
  if (r != GLAYPAINT_OK || !valid) {
    return r;
  }
  *drawn = true;
  from += sh.count == 1 ? half : 0;
  from = from > 0 ? from : 0;
  if (pattern != GLAYPAINT_OUTLINE_SOLID && paths[0] && width > 0) {
    /* The marks along the middle of the band, kept inside it: where the path turns a concave corner the line moved out along
       the normals loops past itself. */
    GLAYPAINT_GroupEffect e;
    memset(&e, 0, sizeof e);
    e.opacity = 1.0;
    e.blend = GSHSCENE_COMPOSITE_SRC_OVER;
    if ((r = s->count(s->ctx)) == GLAYPAINT_OK && (r = glaypaint__group_push(s->list, &e)) == GLAYPAINT_OK) {
      r = grown(s, paths[0], rules[0], from + width, opaque);
      e.blend = GSHSCENE_COMPOSITE_DEST_OUT;
      if (r == GLAYPAINT_OK && (r = s->count(s->ctx)) == GLAYPAINT_OK && (r = glaypaint__group_push(s->list, &e)) == GLAYPAINT_OK) {
        r = grown(s, paths[0], rules[0], from, opaque);
        q = glaypaint__group_pop(s->list);
        r = r != GLAYPAINT_OK ? r : q;
      }
      e.blend = GSHSCENE_COMPOSITE_SRC_IN;
      if (r == GLAYPAINT_OK && (r = s->count(s->ctx)) == GLAYPAINT_OK && (r = glaypaint__group_push(s->list, &e)) == GLAYPAINT_OK) {
        r = outline_marks(s, paths[0], from + width / 2, width, pattern == GLAYPAINT_OUTLINE_DOTTED, rgba);
        q = glaypaint__group_pop(s->list);
        r = r != GLAYPAINT_OK ? r : q;
      }
      q = glaypaint__group_pop(s->list);
      r = r != GLAYPAINT_OK ? r : q;
    }
  }
  for (int band = 0; band < (twin ? 2 : 1) && r == GLAYPAINT_OK && pattern == GLAYPAINT_OUTLINE_SOLID && paths[0] && width > 0; band++) {
    const double inner = twin && band ? from + width * 2 / 3 : from;
    const double outer = twin && !band ? from + width / 3 : from + width;
    GLAYPAINT_GroupEffect e;
    memset(&e, 0, sizeof e);
    e.opacity = 1.0;
    e.blend = GSHSCENE_COMPOSITE_SRC_OVER;
    if ((r = s->count(s->ctx)) != GLAYPAINT_OK || (r = glaypaint__group_push(s->list, &e)) != GLAYPAINT_OK) {
      break;
    }
    r = grown(s, paths[0], rules[0], outer, rgba);
    e.blend = GSHSCENE_COMPOSITE_DEST_OUT;
    if (r == GLAYPAINT_OK && (r = s->count(s->ctx)) == GLAYPAINT_OK && (r = glaypaint__group_push(s->list, &e)) == GLAYPAINT_OK) {
      r = grown(s, paths[0], rules[0], inner, opaque);
      q = glaypaint__group_pop(s->list);
      r = r != GLAYPAINT_OK ? r : q;
    }
    q = glaypaint__group_pop(s->list);
    r = r != GLAYPAINT_OK ? r : q;
  }
  for (int k = 0; k < 2; k++) {
    if (paths[k]) {
      gshgeom_path_destroy(paths[k]);
    }
  }
  return r;
}

double glaypaint__border_shape_width(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, const double bw[4]) {
  static const char * const names[4] = {"border-top-style", "border-right-style", "border-bottom-style", "border-left-style"};
  GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  const GMARK_CSS_Side order[4] = {gmark_css_flow_block_side(&flow, false), gmark_css_flow_inline_side(&flow, false),
      gmark_css_flow_block_side(&flow, true), gmark_css_flow_inline_side(&flow, true)};
  for (int k = 0; k < 4; k++) {
    const char * name = names[order[k]];
    GMARK_CSS_Property_Id id = gmark_css_registry_find_property(painter->registry, name, strlen(name));
    const GMARK_CSS_Value * v = id ? gmark_css_computed_root(style, id) : NULL;
    if (v && !glaypaint__is_keyword(v, "none") && !glaypaint__is_keyword(v, "hidden")) {
      return bw[order[k]];
    }
  }
  return 0;
}

/** A rectangle holding everything a shape of the box can reach, and more. */
static const double FAR_OFF = 1048576.0;

static GLAYPAINT_Result group_begin(const GLAYPAINT_Surface * s, double opacity, GSHSCENE_Composite composite) {
  GLAYPAINT_GroupEffect e;
  GLAYPAINT_Result r = s->count(s->ctx);
  memset(&e, 0, sizeof e);
  e.opacity = opacity;
  e.blend = composite;
  return r != GLAYPAINT_OK ? r : glaypaint__group_push(s->list, &e);
}

static GLAYPAINT_Result group_end(const GLAYPAINT_Surface * s, GLAYPAINT_Result r) {
  GLAYPAINT_Result q = glaypaint__group_pop(s->list);
  return r != GLAYPAINT_OK ? r : q;
}

/** `path`, filled by `rule` and grown (`grow` above 0) or shrunk by `grow` from its edge, in the color `rgba`, through `map`. */
static GLAYPAINT_Result region(const GLAYPAINT_Surface * s, GLAYPAINT_Aff map, const GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule, double grow,
    const double rgba[4]) {
  const GSHSCENE_Resource * res = NULL, * style_res = NULL;
  GSHSCENE_Stroke_Style style;
  GSHSCENE_Paint paint;
  GSHGEOM_Map m = glaypaint__aff_map(map);
  GSHSCENE_Result sr = gshscene_store_intern_path(s->store, path, &res);
  GLAYPAINT_Result r = GLAYPAINT_OK;
  bool grouped = false;
  if (sr != GSHSCENE_OK) {
    return from_scene(sr);
  }
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_SOLID;
  memcpy(paint.rgba, rgba, sizeof paint.rgba);
  glaypaint__label_paint(s->painter, paint.rgba, &paint.space);
  if (grow != 0) {
    r = group_begin(s, 1.0, GSHSCENE_COMPOSITE_SRC_OVER);
    grouped = r == GLAYPAINT_OK;
  }
  if (r == GLAYPAINT_OK && (r = s->count(s->ctx)) == GLAYPAINT_OK) {
    r = from_scene(gshscene_list_fill(s->list, res, &m, rule, &paint, 0, 0.0));
  }
  if (r == GLAYPAINT_OK && grow != 0) {
    gshscene_stroke_style_init(&style);
    style.width = 2 * (grow < 0 ? -grow : grow);
    style.join = GSHSCENE_STROKE_JOIN_MITER; /* a spread keeps a sharp corner sharp */
    if ((sr = gshscene_store_intern_stroke_style(s->store, &style, &style_res)) != GSHSCENE_OK) {
      r = from_scene(sr);
    }
    else if (grow > 0 || (r = group_begin(s, 1.0, GSHSCENE_COMPOSITE_DEST_OUT)) == GLAYPAINT_OK) {
      if ((r = s->count(s->ctx)) == GLAYPAINT_OK) {
        r = from_scene(gshscene_list_stroke(s->list, res, style_res, &m, &paint, 0, 0.0));
      }
      if (grow < 0) {
        r = group_end(s, r);
      }
    }
  }
  if (grouped) {
    r = group_end(s, r);
  }
  gshscene_resource_release(style_res);
  gshscene_resource_release(res);
  return r;
}

GLAYPAINT_Result glaypaint__border_shape_overflow(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, unsigned * pushed,
    const GSHSCENE_Resource ** mask) {
  static const double white[4] = {1, 1, 1, 1};
  Shapes sh;
  GSHGEOM_Path * paths[2] = {NULL, NULL};
  GSHGEOM_Fill_Rule rules[2];
  bool valid;
  GLAYPAINT_Result r = paths_of(s, g, &sh, paths, rules, &valid);
  double width = 0;
  *pushed = 0;
  *mask = NULL;
  if (r == GLAYPAINT_OK && valid && sh.count == 1 && paths[0]) {
    width = glaypaint__border_shape_width(s->painter, g->style, g->bw);
  }
  if (r == GLAYPAINT_OK && valid && sh.count == 2 && paths[1]) {
    *pushed = 1;
    r = glaypaint__clip_push_path(s, s->map, paths[1], rules[1]);
    paths[1] = NULL;
  }
  else if (r == GLAYPAINT_OK && valid && sh.count == 1 && paths[0] && width <= 0) {
    *pushed = 1;
    r = glaypaint__clip_push_path(s, s->map, paths[0], rules[0]);
    paths[0] = NULL;
  }
  else if (r == GLAYPAINT_OK && valid && sh.count == 1 && paths[0]) {
    /* The inner edge of the stroke: inside the shape, and outside the stroke along it. No clip of the scene subtracts, so it is a mask. */
    GLAYPAINT_Surface own = *s;
    GSHSCENE_List * list = NULL;
    if (gshscene_list_create(NULL, NULL, s->store, &list) != GSHSCENE_OK) {
      r = GLAYPAINT_ERR_OOM;
    }
    else {
      own.list = list;
      if ((r = region(&own, s->map, paths[0], rules[0], -width / 2, white)) != GLAYPAINT_OK) {
        gshscene_list_destroy(list);
      }
      else {
        r = glaypaint__alpha_mask(s, list, mask);
      }
    }
  }
  for (int i = 0; i < 2; i++) {
    if (paths[i]) {
      gshgeom_path_destroy(paths[i]);
    }
  }
  return r;
}

/** What casts one shadow, into `s->list`: `half` is half the stroke's width, 0 for two shapes. */
static GLAYPAINT_Result shadow_cast(const GLAYPAINT_Surface * s, const GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule, double half,
    const GLAYPAINT_Shadow * sh, const double color[4]) {
  static const double opaque[4] = {0, 0, 0, 1};
  const GLAYPAINT_Aff moved = glaypaint__aff_compose(s->map, glaypaint__aff_translate(sh->dx, sh->dy));
  GSHGEOM_Path * all = NULL;
  GLAYPAINT_Result r;
  if (!sh->inset) {
    const double solid[4] = {color[0], color[1], color[2], 1.0};
    return region(s, moved, path, rule, half + sh->spread, solid);
  }
  if (gshgeom_path_create(NULL, NULL, 2, &all) != GSHGEOM_OK) {
    return GLAYPAINT_ERR_OOM;
  }
  if (gshgeom_path_add_rect(all, -FAR_OFF / 64, -FAR_OFF / 64, FAR_OFF / 32, FAR_OFF / 32, 0, 0) != GSHGEOM_OK) {
    gshgeom_path_destroy(all);
    return GLAYPAINT_ERR_INTERNAL;
  }
  r = region(s, s->map, all, GSHGEOM_FILL_NONZERO, 0, color);
  gshgeom_path_destroy(all);
  if (r == GLAYPAINT_OK && (r = group_begin(s, 1.0, GSHSCENE_COMPOSITE_DEST_OUT)) == GLAYPAINT_OK) {
    r = group_end(s, region(s, moved, path, rule, -half - sh->spread, opaque));
  }
  return r;
}

/** One shadow: what casts it, blurred, and cut by the shape. */
static GLAYPAINT_Result shadow_one(const GLAYPAINT_Surface * s, const GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule, double half,
    const GLAYPAINT_Shadow * sh) {
  static const double opaque[4] = {0, 0, 0, 1};
  const GSHSCENE_Resource * filter = NULL;
  GLAYPAINT_Surface own = *s;
  GSHSCENE_List * content = NULL;
  double kx = 1, ky = 1;
  bool skew = false;
  GLAYPAINT_Result r;
  /* An outer shadow is cast opaque and takes its alpha as a whole: the shapes it is made of overlap. */
  if ((r = group_begin(s, sh->inset ? 1.0 : sh->rgba[3], GSHSCENE_COMPOSITE_SRC_OVER)) != GLAYPAINT_OK) {
    return r;
  }
  if (sh->blur > 0) {
    skew = !glaypaint__map_scales(&s->map, &kx, &ky);
    if (skew) {
      kx = ky = 1;
    }
    r = glaypaint__blur_filter(s->store, sh->blur / 2 * kx, sh->blur / 2 * ky, &filter);
    if (r == GLAYPAINT_OK && skew) {
      if (gshscene_list_create(NULL, NULL, s->store, &content) != GSHSCENE_OK) {
        r = GLAYPAINT_ERR_OOM;
      }
      own.list = content;
    }
    else if (r == GLAYPAINT_OK && (r = s->count(s->ctx)) == GLAYPAINT_OK) {
      r = glaypaint__filter_group_push(s->list, filter, NULL, false, 1.0, (unsigned)GSHSCENE_COMPOSITE_SRC_OVER);
    }
  }
  if (r == GLAYPAINT_OK) {
    double color[4];
    memcpy(color, sh->rgba, sizeof color);
    r = shadow_cast(&own, path, rule, half, sh, color);
  }
  if (content) {
    if (r == GLAYPAINT_OK) {
      GLAYPAINT_FilterStep step = {filter, true, s->map};
      r = glaypaint__filtered_instance(s, content, &step);
    }
    else {
      gshscene_list_destroy(content);
    }
  }
  else if (filter && r == GLAYPAINT_OK) {
    r = group_end(s, r);
  }
  gshscene_resource_release(filter);
  /* Seen outside the outer path, or inside the inner one. */
  if (r == GLAYPAINT_OK && (r = group_begin(s, 1.0, sh->inset ? GSHSCENE_COMPOSITE_DEST_IN : GSHSCENE_COMPOSITE_DEST_OUT)) == GLAYPAINT_OK) {
    r = group_end(s, region(s, s->map, path, rule, sh->inset ? -half : half, opaque));
  }
  return group_end(s, r);
}

GLAYPAINT_Result glaypaint__border_shape_shadows(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, bool inset) {
  GLAYPAINT_Shadow * list = NULL;
  Shapes sh;
  GSHGEOM_Path * paths[2] = {NULL, NULL};
  GSHGEOM_Fill_Rule rules[2];
  size_t n = 0, k;
  bool valid = false;
  double half;
  GLAYPAINT_Result r;
  if ((r = glaypaint__shadows_read(s->painter, g->style, g->zoom, false, s->report, NULL, NULL, &list, &n)) != GLAYPAINT_OK || !n) {
    return r;
  }
  r = paths_of(s, g, &sh, paths, rules, &valid);
  k = r == GLAYPAINT_OK && valid && sh.count == 2 && inset ? 1 : 0;
  half = r == GLAYPAINT_OK && valid && sh.count == 1 ? glaypaint__border_shape_width(s->painter, g->style, g->bw) / 2 : 0;
  for (size_t i = n; i-- > 0 && r == GLAYPAINT_OK && valid && paths[k];) {
    if (list[i].inset == inset) {
      r = shadow_one(s, paths[k], rules[k], half, &list[i]);
    }
  }
  for (int i = 0; i < 2; i++) {
    if (paths[i]) {
      gshgeom_path_destroy(paths[i]);
    }
  }
  glaypaint__shadows_free(s->painter, list);
  return r;
}

bool glaypaint__border_shape_masks(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style) {
  static const double unit[4] = {1, 1, 1, 1};
  const GMARK_CSS_Value * v = value_of(painter, style);
  Shapes sh;
  return v && !glaypaint__is_keyword(v, "none") && read_shapes(v, &sh) && sh.count == 1 && glaypaint__border_shape_width(painter, style, unit) > 0;
}
