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
#include "group.h"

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
    return glaypaint_report_refuse(s->report, "border-shape", "5.10.1");
  }
  /* The border radii are ignored (as if zero) under `border-shape`: the reference box is square. */
  r = glaypaint__basic_shape_path(s->painter, g->zoom, s->dpr, sh->fn[k], &edge.r, out, rule, valid, &empty);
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
    return GLAYPAINT_OK; /* a shape of no area keeps nothing of the background either; it is as `none` here */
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
