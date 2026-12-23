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
 * Pictures: a CSS `<image>` made ready to draw (a raster the caller decoded, a gradient, a flat color), the one function
 * that draws a sized picture into a region (CSS Images 3, 5), the reading of `<position>`, and replaced content with
 * `object-fit` and `object-position` (CSS Images 3, 5.5 and 5.6).
 *
 * No libm (check-libm): the few square roots are the Newton iteration below, the angles are the shape waist's.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "svgdoc.h"
#include "contour.h"
#include "crossfade.h"
#include "filterimage.h"
#include "effects.h"
#include "group.h"
#include "paintimg.h"

#include <ghoti.io/color/transform.h>
#include <ghoti.io/image/ops.h>
#include <ghoti.io/layout/paint.h>
#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-scene/image.h>
#include <ghoti.io/shape-scene/image_paint.h>
#include <ghoti.io/shape-scene/pattern.h>

#include <stdint.h>
#include <string.h>

/* ---------------------------------------------------------------------------------------------------------------- */
/* Small things                                                                                                      */
/* ---------------------------------------------------------------------------------------------------------------- */

GLAYPAINT_Aff glaypaint__aff_identity(void) {
  GLAYPAINT_Aff m = {1, 0, 0, 1, 0, 0};
  return m;
}

GLAYPAINT_Aff glaypaint__aff_compose(GLAYPAINT_Aff o, GLAYPAINT_Aff i) {
  GLAYPAINT_Aff m;
  m.a = o.a * i.a + o.c * i.b;
  m.b = o.b * i.a + o.d * i.b;
  m.c = o.a * i.c + o.c * i.d;
  m.d = o.b * i.c + o.d * i.d;
  m.e = o.a * i.e + o.c * i.f + o.e;
  m.f = o.b * i.e + o.d * i.f + o.f;
  return m;
}

GLAYPAINT_Aff glaypaint__aff_translate(double x, double y) {
  GLAYPAINT_Aff m = {1, 0, 0, 1, x, y};
  return m;
}

GLAYPAINT_Aff glaypaint__aff_scale(double x, double y) {
  GLAYPAINT_Aff m = {x, 0, 0, y, 0, 0};
  return m;
}

GSHGEOM_Map glaypaint__aff_map(GLAYPAINT_Aff m) {
  GSHGEOM_Map map;
  const double lin[4] = {m.a, m.c, m.b, m.d};
  const double t[2] = {m.e, m.f};
  if (gshgeom_map_from_matrix(2, lin, t, &map) != GSHGEOM_OK) {
    gshgeom_map_identity(2, &map);
  }
  return map;
}

double glaypaint__sqrt(double v) {
  double scale = 1, x = 1;
  if (!(v > 0) || v > 1.0e300) {
    return 0;
  }
  while (v > 4) {
    v *= 0.25;
    scale *= 2;
  }
  while (v < 0.25) {
    v *= 4;
    scale *= 0.5;
  }
  for (int i = 0; i < 12; i++) {
    x = 0.5 * (x + v / x);
  }
  return x * scale;
}

static GLAYPAINT_Result from_scene(GSHSCENE_Result r) {
  switch (r) {
    case GSHSCENE_OK: return GLAYPAINT_OK;
    case GSHSCENE_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    case GSHSCENE_ERR_OOM: return GLAYPAINT_ERR_OOM;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

static GLAYPAINT_Result from_geom(GSHGEOM_Result r) {
  switch (r) {
    case GSHGEOM_OK: return GLAYPAINT_OK;
    case GSHGEOM_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    case GSHGEOM_ERR_OOM: return GLAYPAINT_ERR_OOM;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The properties                                                                                                    */
/* ---------------------------------------------------------------------------------------------------------------- */

void glaypaint__images_free(GLAYPAINT_Painter * painter) {
  if (painter && painter->images) {
    painter->allocator.free_fn(painter->allocator.ctx, painter->images);
    painter->images = NULL;
  }
}

const GLAYPAINT_ImageProps * glaypaint__image_props(GLAYPAINT_Painter * painter, const char ** missing) {
  GLAYPAINT_ImageProps * p;
  if (painter->images) {
    return painter->images;
  }
  p = painter->allocator.calloc_fn(painter->allocator.ctx, 1, sizeof *p);
  if (!p) {
    return NULL;
  }
#define FIND(field, name)                                                                                            \
  do {                                                                                                               \
    if (!((field) = gmark_css_registry_find_property(painter->registry, (name), strlen(name)))) {                    \
      if (missing) {                                                                                                 \
        *missing = (name);                                                                                           \
      }                                                                                                              \
      painter->allocator.free_fn(painter->allocator.ctx, p);                                                         \
      return NULL;                                                                                                   \
    }                                                                                                                \
  } while (0)
  FIND(p->bg_image, "background-image");
  FIND(p->bg_repeat, "background-repeat");
  FIND(p->bg_position, "background-position");
  FIND(p->bg_repeat_x, "background-repeat-x");
  FIND(p->bg_repeat_y, "background-repeat-y");
  FIND(p->bg_size, "background-size");
  FIND(p->bg_position_x, "background-position-x");
  FIND(p->bg_position_y, "background-position-y");
  FIND(p->bg_origin, "background-origin");
  FIND(p->bg_attachment, "background-attachment");
  FIND(p->bg_clip, "background-clip");
  FIND(p->border_image_source, "border-image-source");
  FIND(p->border_image_slice, "border-image-slice");
  FIND(p->border_image_width, "border-image-width");
  FIND(p->border_image_outset, "border-image-outset");
  FIND(p->border_image_repeat, "border-image-repeat");
  FIND(p->object_fit, "object-fit");
  FIND(p->object_position, "object-position");
  FIND(p->object_view_box, "object-view-box");
  FIND(p->image_rendering, "image-rendering");
  FIND(p->image_orientation, "image-orientation");
  FIND(p->image_resolution, "image-resolution");
  FIND(p->list_style_image, "list-style-image");
  FIND(p->image_animation, "image-animation");
  FIND(p->content, "content");
  FIND(p->mask_image, "mask-image");
  FIND(p->mask_mode, "mask-mode");
  FIND(p->mask_repeat, "mask-repeat");
  FIND(p->mask_position, "mask-position");
  FIND(p->mask_size, "mask-size");
  FIND(p->mask_origin, "mask-origin");
  FIND(p->mask_clip, "mask-clip");
  FIND(p->mask_composite, "mask-composite");
  FIND(p->mask_border_source, "mask-border-source");
  FIND(p->mask_border_slice, "mask-border-slice");
  FIND(p->mask_border_width, "mask-border-width");
  FIND(p->mask_border_outset, "mask-border-outset");
  FIND(p->mask_border_repeat, "mask-border-repeat");
  FIND(p->mask_border_mode, "mask-border-mode");
#undef FIND
  painter->images = p;
  return p;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Tokens: a value's leaves in order                                                                                  */
/* ---------------------------------------------------------------------------------------------------------------- */

typedef struct TokBuf {
  GLAYPAINT_Painter * painter;
  GLAYPAINT_Tok * t;
  size_t n, cap;
  bool oom;
} TokBuf;

static void tok_push(TokBuf * b, const GMARK_CSS_Value * v, bool comma) {
  if (b->oom) {
    return;
  }
  if (b->n == b->cap) {
    size_t ncap = b->cap ? b->cap * 2 : 32;
    GLAYPAINT_Tok * q = b->painter->allocator.realloc_fn(b->painter->allocator.ctx, b->t, ncap * sizeof *q);
    if (!q) {
      b->oom = true;
      return;
    }
    b->t = q;
    b->cap = ncap;
  }
  b->t[b->n].v = v;
  b->t[b->n].comma = comma;
  b->n++;
}

enum { TOK_DEPTH_MAX = 48 };

static void tok_flatten(TokBuf * b, const GMARK_CSS_Value * v, int depth) {
  if (depth > TOK_DEPTH_MAX) {
    b->oom = true; /* a value this deep is refused like running out of room */
    return;
  }
  if (v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      if (i > 0 && v->separator == GMARK_CSS_SEP_COMMA) {
        tok_push(b, NULL, true);
      }
      tok_flatten(b, &v->children[i], depth + 1);
    }
    return;
  }
  if (v->kind == GMARK_CSS_VAL_TOKEN && v->text.length == 1 && v->text.data && v->text.data[0] == ',') {
    tok_push(b, NULL, true);
    return;
  }
  tok_push(b, v, false);
}

GLAYPAINT_Result glaypaint__toks_make(GLAYPAINT_Painter * painter, const GMARK_CSS_Value * v, GLAYPAINT_Tok ** out, size_t * count) {
  TokBuf b;
  memset(&b, 0, sizeof b);
  b.painter = painter;
  if (!v) {
    *out = NULL;
    *count = 0;
    return GLAYPAINT_OK;
  }
  if (v->kind == GMARK_CSS_VAL_FUNCTION) {
    for (size_t i = 0; i < v->child_count; i++) {
      tok_flatten(&b, &v->children[i], 1);
    }
  }
  else {
    tok_flatten(&b, v, 0);
  }
  if (b.oom) {
    painter->allocator.free_fn(painter->allocator.ctx, b.t);
    return GLAYPAINT_ERR_OOM;
  }
  *out = b.t;
  *count = b.n;
  return GLAYPAINT_OK;
}

void glaypaint__toks_free(GLAYPAINT_Painter * painter, GLAYPAINT_Tok * toks) {
  painter->allocator.free_fn(painter->allocator.ctx, toks);
}

bool glaypaint__tok_is(const GLAYPAINT_Tok * t, const char * word) {
  return t && !t->comma && t->v && t->v->kind == GMARK_CSS_VAL_KEYWORD && glaypaint__is_keyword(t->v, word);
}

bool glaypaint__read_angle_degrees(const GMARK_CSS_Value * v, double * deg) {
  if (!v) {
    return false;
  }
  if (v->kind == GMARK_CSS_VAL_ZERO) {
    *deg = 0;
    return true;
  }
  if (v->kind != GMARK_CSS_VAL_DIMENSION) {
    return false;
  }
  switch (v->unit) {
    case GMARK_CSS_UNIT_DEG: *deg = v->number; return true;
    case GMARK_CSS_UNIT_GRAD: *deg = v->number * 0.9; return true;
    case GMARK_CSS_UNIT_TURN: *deg = v->number * 360.0; return true;
    case GMARK_CSS_UNIT_RAD: *deg = v->number * 57.29577951308232; return true;
    default: return false;
  }
}

bool glaypaint__read_turn_degrees(const GMARK_CSS_Value * v, double * deg) {
  const double range = 1.0e9; /* a double still holds a ten-millionth of a degree here */
  if (!glaypaint__read_angle_degrees(v, deg)) {
    return false;
  }
  if (!(*deg >= -range && *deg <= range)) {
    *deg = 0; /* (a NaN, which a calculation makes zero, too) */
  }
  return true;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* <position>                                                                                                         */
/* ---------------------------------------------------------------------------------------------------------------- */

typedef enum PosWord { PW_NONE, PW_LEFT, PW_RIGHT, PW_TOP, PW_BOTTOM, PW_CENTER } PosWord;

static PosWord pos_word(const GLAYPAINT_Tok * t) {
  if (!t || t->comma || !t->v || t->v->kind != GMARK_CSS_VAL_KEYWORD) {
    return PW_NONE;
  }
  if (glaypaint__is_keyword(t->v, "left")) return PW_LEFT;
  if (glaypaint__is_keyword(t->v, "right")) return PW_RIGHT;
  if (glaypaint__is_keyword(t->v, "top")) return PW_TOP;
  if (glaypaint__is_keyword(t->v, "bottom")) return PW_BOTTOM;
  if (glaypaint__is_keyword(t->v, "center")) return PW_CENTER;
  return PW_NONE;
}

static bool is_lp(const GLAYPAINT_Tok * t) {
  if (!t || t->comma || !t->v) {
    return false;
  }
  return t->v->kind == GMARK_CSS_VAL_PERCENTAGE || t->v->kind == GMARK_CSS_VAL_DIMENSION || t->v->kind == GMARK_CSS_VAL_ZERO ||
      (t->v->flags & GMARK_CSS_VFLAG_MATH);
}

/** A length-percentage as an axis value measured from the start edge. */
static bool lp_axis(const GLAYPAINT_Tok * t, double zoom, double basis, GLAYPAINT_Axis * out) {
  double px;
  if (basis != basis && (t->v->flags & (GMARK_CSS_VFLAG_MATH_PERCENT | GMARK_CSS_VFLAG_MATH))) {
    return false; /* a calculation with a percentage needs the box, which the caller does not have yet */
  }
  if (t->v->kind == GMARK_CSS_VAL_PERCENTAGE && !(t->v->flags & GMARK_CSS_VFLAG_MATH)) {
    out->pct = t->v->number / 100.0;
    out->len = 0;
    return true;
  }
  if (!glaypaint__read_length(t->v, zoom, basis, &px)) {
    return false;
  }
  out->pct = 0;
  out->len = px;
  return true;
}

/** One axis from an edge word and an optional offset. `vertical` selects which words it may be. */
static bool edge_axis(PosWord w, const GLAYPAINT_Tok * offset, double zoom, double basis, GLAYPAINT_Axis * out) {
  GLAYPAINT_Axis o = {0, 0};
  if (offset && !lp_axis(offset, zoom, basis, &o)) {
    return false;
  }
  switch (w) {
    case PW_LEFT:
    case PW_TOP:
      out->pct = o.pct;
      out->len = o.len;
      return true;
    case PW_RIGHT:
    case PW_BOTTOM:
      out->pct = 1.0 - o.pct;
      out->len = -o.len;
      return true;
    case PW_CENTER:
      out->pct = 0.5;
      out->len = 0;
      return !offset;
    default:
      return false;
  }
}

bool glaypaint__read_position(const GLAYPAINT_Tok * toks, size_t count, size_t * at, double zoom, const double basis[2],
    GLAYPAINT_Axis out[2]) {
  size_t i = *at, n = 0;
  const GLAYPAINT_Tok * t[4];
  while (n < 4 && i + n < count && (pos_word(&toks[i + n]) != PW_NONE || is_lp(&toks[i + n]))) {
    t[n] = &toks[i + n];
    n++;
  }
  if (n == 0) {
    return false;
  }
  if (n == 1) {
    PosWord w = pos_word(t[0]);
    GLAYPAINT_Axis center = {0.5, 0};
    if (w == PW_NONE) {
      if (!lp_axis(t[0], zoom, basis[0], &out[0])) return false;
      out[1] = center;
    }
    else if (w == PW_TOP || w == PW_BOTTOM) {
      out[0] = center;
      if (!edge_axis(w, NULL, zoom, basis[1], &out[1])) return false;
    }
    else {
      if (!edge_axis(w, NULL, zoom, basis[0], &out[0])) return false;
      out[1] = center;
    }
  }
  else if (n == 2) {
    PosWord a = pos_word(t[0]), b = pos_word(t[1]);
    if (a == PW_TOP || a == PW_BOTTOM || b == PW_LEFT || b == PW_RIGHT) {
      /* `top left`: the vertical word first. */
      const GLAYPAINT_Tok * x = t[1], * y = t[0];
      PosWord wx = b, wy = a;
      if ((wy == PW_NONE && !is_lp(y)) || (wx == PW_NONE && !is_lp(x)) || wx == PW_TOP || wx == PW_BOTTOM || wy == PW_LEFT || wy == PW_RIGHT) {
        return false;
      }
      if (wx == PW_NONE ? !lp_axis(x, zoom, basis[0], &out[0]) : !edge_axis(wx, NULL, zoom, basis[0], &out[0])) return false;
      if (wy == PW_NONE ? !lp_axis(y, zoom, basis[1], &out[1]) : !edge_axis(wy, NULL, zoom, basis[1], &out[1])) return false;
    }
    else {
      if (b == PW_LEFT || b == PW_RIGHT || a == PW_TOP || a == PW_BOTTOM) return false;
      if (a == PW_NONE ? !lp_axis(t[0], zoom, basis[0], &out[0]) : !edge_axis(a, NULL, zoom, basis[0], &out[0])) return false;
      if (b == PW_NONE ? !lp_axis(t[1], zoom, basis[1], &out[1]) : !edge_axis(b, NULL, zoom, basis[1], &out[1])) return false;
    }
  }
  else {
    /* Edge offsets: WORD [LP] WORD [LP]. */
    size_t k = 0;
    PosWord w[2] = {PW_NONE, PW_NONE};
    const GLAYPAINT_Tok * off[2] = {NULL, NULL};
    for (int part = 0; part < 2; part++) {
      if (k >= n || (w[part] = pos_word(t[k])) == PW_NONE) {
        return false;
      }
      k++;
      if (k < n && is_lp(t[k]) && pos_word(t[k]) == PW_NONE) {
        off[part] = t[k++];
      }
    }
    if (k != n) {
      return false;
    }
    {
      int xi = (w[0] == PW_LEFT || w[0] == PW_RIGHT) ? 0 : (w[1] == PW_LEFT || w[1] == PW_RIGHT) ? 1 : (w[0] == PW_CENTER ? 1 : 0);
      int yi = 1 - xi;
      if ((w[xi] == PW_TOP || w[xi] == PW_BOTTOM) || (w[yi] == PW_LEFT || w[yi] == PW_RIGHT)) {
        return false;
      }
      if (!edge_axis(w[xi], off[xi], zoom, basis[0], &out[0]) || !edge_axis(w[yi], off[yi], zoom, basis[1], &out[1])) {
        return false;
      }
    }
  }
  *at = i + n;
  return true;
}

bool glaypaint__read_axis(const GLAYPAINT_Tok * toks, size_t count, bool vertical, double zoom, double basis, GLAYPAINT_Axis * out) {
  PosWord w;
  if (count == 1) {
    w = pos_word(&toks[0]);
    if (w == PW_NONE) {
      return is_lp(&toks[0]) && lp_axis(&toks[0], zoom, basis, out);
    }
  }
  else if (count == 2) {
    w = pos_word(&toks[0]);
    if (w == PW_NONE || !is_lp(&toks[1])) {
      return false;
    }
  }
  else {
    return false;
  }
  if (vertical ? (w == PW_LEFT || w == PW_RIGHT) : (w == PW_TOP || w == PW_BOTTOM)) {
    return false;
  }
  return edge_axis(w, count == 2 ? &toks[1] : NULL, zoom, basis, out);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Scene helpers                                                                                                      */
/* ---------------------------------------------------------------------------------------------------------------- */

static GLAYPAINT_Result rect_path(GLAYPAINT_Rect r, GSHGEOM_Path ** out) {
  GSHGEOM_Result g = gshgeom_path_create(NULL, NULL, 2, out);
  if (g != GSHGEOM_OK) {
    return from_geom(g);
  }
  g = gshgeom_path_add_rect(*out, r.x, r.y, r.w, r.h, 0, 0);
  if (g != GSHGEOM_OK) {
    gshgeom_path_destroy(*out);
    *out = NULL;
  }
  return from_geom(g);
}

/** Fill `path`, which is released, with `paint`. */
static GLAYPAINT_Result fill_path_paint(const GLAYPAINT_Surface * s, GLAYPAINT_Aff map, GSHGEOM_Path * path, const GSHSCENE_Paint * paint) {
  const GSHSCENE_Resource * res = NULL;
  GSHGEOM_Map m = glaypaint__aff_map(map);
  GLAYPAINT_Result rr;
  GSHSCENE_Result sr = gshscene_store_intern_path(s->store, path, &res);
  gshgeom_path_destroy(path);
  if (sr != GSHSCENE_OK) {
    return from_scene(sr);
  }
  if ((rr = s->count(s->ctx)) != GLAYPAINT_OK) {
    gshscene_resource_release(res);
    return rr;
  }
  sr = gshscene_list_fill(s->list, res, &m, GSHGEOM_FILL_NONZERO, paint, 0, 0.0);
  gshscene_resource_release(res);
  return from_scene(sr);
}

/** Fill `r` through `map` with `paint`. */
static GLAYPAINT_Result fill_rect_paint(const GLAYPAINT_Surface * s, GLAYPAINT_Aff map, GLAYPAINT_Rect r, const GSHSCENE_Paint * paint) {
  GSHGEOM_Path * path = NULL;
  GLAYPAINT_Result rr;
  if (!(r.w > 0 && r.h > 0)) {
    return GLAYPAINT_OK;
  }
  return (rr = rect_path(r, &path)) != GLAYPAINT_OK ? rr : fill_path_paint(s, map, path, paint);
}

/** Fill what `pic` is drawn in: its outline, or `r` where it has none. */
static GLAYPAINT_Result fill_outline_paint(const GLAYPAINT_Surface * s, GLAYPAINT_Aff map, const GLAYPAINT_Picture * pic, GLAYPAINT_Rect r,
    const GSHSCENE_Paint * paint) {
  GSHGEOM_Path * path = NULL;
  GSHGEOM_Result g;
  if (!pic->outline) {
    return fill_rect_paint(s, map, r, paint);
  }
  if ((g = gshgeom_path_create(NULL, NULL, 2, &path)) != GSHGEOM_OK) {
    return from_geom(g);
  }
  if ((g = glaypaint__path_add_round_rect(path, pic->outline)) != GSHGEOM_OK) {
    gshgeom_path_destroy(path);
    return from_geom(g);
  }
  return fill_path_paint(s, map, path, paint);
}

GLAYPAINT_Result glaypaint__fill_rect(const GLAYPAINT_Surface * s, GLAYPAINT_Aff map, GLAYPAINT_Rect r, const double rgba[4]) {
  GSHSCENE_Paint paint;
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_SOLID;
  memcpy(paint.rgba, rgba, sizeof paint.rgba);
  glaypaint__label_paint(s->painter, paint.rgba, &paint.space);
  return fill_rect_paint(s, map, r, &paint);
}

GSHGEOM_Result glaypaint__path_add_round_rect(GSHGEOM_Path * path, const GLAYPAINT_RoundRect * rr) {
  GSHGEOM_Corner c[4];
  bool square = true;
  memcpy(c, rr->c, sizeof c);
  for (int k = 0; k < 4; k++) {
    if (c[k].rx <= 0 || c[k].ry <= 0) {
      c[k].rx = c[k].ry = 0;
    }
    square = square && c[k].rx == 0;
  }
  if (!rr->shaped && !square && gshgeom_rounded_rect_check(rr->r.w, rr->r.h, c) != GSHGEOM_OK) {
    for (int k = 0; k < 4; k++) {
      c[k].rx *= 1.0 - 9.094947017729282e-13;
      c[k].ry *= 1.0 - 9.094947017729282e-13;
    }
  }
  if (rr->shaped) {
    return glaypaint__path_add_shaped(path, rr->r.x, rr->r.y, rr->r.w, rr->r.h, rr->c, rr->k, rr->ax, rr->ay);
  }
  return square ? gshgeom_path_add_rect(path, rr->r.x, rr->r.y, rr->r.w, rr->r.h, 0, 0)
                : gshgeom_path_add_rounded_rect(path, rr->r.x, rr->r.y, rr->r.w, rr->r.h, c, 0, 0);
}

GLAYPAINT_Result glaypaint__clip_push_path(const GLAYPAINT_Surface * s, GLAYPAINT_Aff map, GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule) {
  const GSHSCENE_Resource * res = NULL;
  GSHGEOM_Map m = glaypaint__aff_map(map);
  GLAYPAINT_Result r;
  GSHSCENE_Result sr = gshscene_store_intern_path(s->store, path, &res);
  gshgeom_path_destroy(path);
  if (sr != GSHSCENE_OK) {
    return from_scene(sr);
  }
  if ((r = s->count(s->ctx)) != GLAYPAINT_OK) {
    gshscene_resource_release(res);
    return r;
  }
  sr = gshscene_list_clip_push(s->list, res, &m, rule, 0, 0.0);
  gshscene_resource_release(res);
  return from_scene(sr);
}

GLAYPAINT_Result glaypaint__clip_round_rect(const GLAYPAINT_Surface * s, GLAYPAINT_Aff map, const GLAYPAINT_RoundRect * rr) {
  GSHGEOM_Path * path = NULL;
  GSHGEOM_Result g;
  if ((g = gshgeom_path_create(NULL, NULL, 2, &path)) != GSHGEOM_OK) {
    return from_geom(g);
  }
  if ((g = glaypaint__path_add_round_rect(path, rr)) != GSHGEOM_OK) {
    gshgeom_path_destroy(path);
    return from_geom(g);
  }
  return glaypaint__clip_push_path(s, map, path, GSHGEOM_FILL_NONZERO);
}

GLAYPAINT_Result glaypaint__clip_pop(const GLAYPAINT_Surface * s) {
  return from_scene(gshscene_list_clip_pop(s->list));
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Pictures                                                                                                           */
/* ---------------------------------------------------------------------------------------------------------------- */

/* Both take `oom` to say that memory ran out, which is not the same as the value being the default one. */
static double read_resolution(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, const GLAYPAINT_ContentImage * c,
    bool * oom) {
  const GLAYPAINT_ImageProps * P = s->painter->images;
  GLAYPAINT_Tok * toks = NULL;
  size_t n = 0;
  double fixed = 1, own = c ? c->resolution : 0;
  bool from_image = false, have_fixed = false;
  if (glaypaint__toks_make(s->painter, gmark_css_computed_root(style, P->image_resolution), &toks, &n) != GLAYPAINT_OK) {
    *oom = true;
    return 1;
  }
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * v = toks[i].v;
    if (!v) {
      continue;
    }
    if (glaypaint__tok_is(&toks[i], "from-image")) {
      from_image = true;
    }
    else if (v->kind == GMARK_CSS_VAL_DIMENSION && v->number > 0) {
      switch (v->unit) {
        case GMARK_CSS_UNIT_DPPX:
        case GMARK_CSS_UNIT_X: fixed = v->number; have_fixed = true; break;
        case GMARK_CSS_UNIT_DPI: fixed = v->number / 96.0; have_fixed = true; break;
        case GMARK_CSS_UNIT_DPCM: fixed = v->number * 2.54 / 96.0; have_fixed = true; break;
        default: break;
      }
    }
  }
  glaypaint__toks_free(s->painter, toks);
  if (from_image && own > 0) {
    return own;
  }
  return have_fixed ? fixed : 1;
}

static int read_rendering(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, s->painter->images->image_rendering);
  if (glaypaint__is_keyword(v, "pixelated")) return 2;
  if (glaypaint__is_keyword(v, "crisp-edges")) return 3;
  if (glaypaint__is_keyword(v, "smooth") || glaypaint__is_keyword(v, "high-quality")) return 1;
  return 0;
}

static int read_orientation(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, const GLAYPAINT_ContentImage * c,
    bool * oom) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, s->painter->images->image_orientation);
  int o = c->orientation >= 1 && c->orientation <= 8 ? c->orientation : 1;
  if (glaypaint__is_keyword(v, "none")) {
    return 1;
  }
  if (glaypaint__is_keyword(v, "from-image")) {
    return o;
  }
  /* The forms of CSS Images 4, `<angle> || flip`, ignore the image's own datum. */
  {
    GLAYPAINT_Tok * toks = NULL;
    size_t n = 0;
    double deg = 0;
    bool flip = false;
    if (glaypaint__toks_make(s->painter, v, &toks, &n) != GLAYPAINT_OK) {
      *oom = true;
      return o;
    }
    for (size_t i = 0; i < n; i++) {
      double d;
      if (glaypaint__tok_is(&toks[i], "flip")) {
        flip = true;
      }
      else if (toks[i].v && glaypaint__read_turn_degrees(toks[i].v, &d)) {
        deg = d;
      }
    }
    glaypaint__toks_free(s->painter, toks);
    {
      /* Round to the nearest quarter turn, as the specification does, then: 0 -> 1, 90 -> 6, 180 -> 3, 270 -> 8; flip is a
         horizontal mirror after the turn. */
      double q = deg / 90.0;
      long k = (long)(q + (q < 0 ? -0.5 : 0.5));
      k = ((k % 4) + 4) % 4;
      {
        static const int turned[4] = {1, 6, 3, 8};
        static const int turned_flipped[4] = {2, 5, 4, 7};
        return flip ? turned_flipped[k] : turned[k];
      }
    }
  }
}

/* Whether the raster says its samples are something other than sRGB. */
static bool is_tagged(const GCOL_Color_Info * info) {
  if (info && !info->icc_size && !info->primaries_stated && info->transfer == GCOL_TRANSFER_GAMMA && info->gamma_value > 2.2 * 0.95 &&
      info->gamma_value < 2.2 * 1.05) {
    /* A PNG's gAMA alone, within a twentieth of 1/2.2, is how a file says sRGB to a reader that knows no sRGB: both pinned browsers
       show its samples as they are (tools/pixels/PROBES.md, section 4). */
    return false;
  }
  return info && (info->icc_size > 0 || (info->primaries_stated && gcol_gamut_identify(&info->gamut, 1e-3) != GCOL_PRIMARIES_SRGB) ||
                     (info->transfer != GCOL_TRANSFER_UNKNOWN && info->transfer != GCOL_TRANSFER_SRGB));
}

/**
 * A tagged raster's samples in the target's space (CSS Color 4, "Tagged images": converted from their own space; the scene's image
 * resource carries no profile). The image library converts, relative colorimetric, which clips an integer result to the destination's
 * gamut. `space` receives the space of the result: zero for sRGB. NULL where the library cannot make the conversion.
 */
static GIMG_Raster * in_target(const GLAYPAINT_Painter * painter, const GIMG_Raster * src, GSHSCENE_Color_Space * space) {
  GIMG_Color_Transform_Options to;
  GIMG_Raster * completed = NULL, * out = NULL;
  GCOL_Color_Info info = *gimg_raster_color_info_const(src);
  gimg_color_transform_options_srgb(&to);
  if (painter->target_space != GLAYPAINT_TARGET_SRGB) {
    const GCOL_Primaries p = painter->target_space == GLAYPAINT_TARGET_DISPLAY_P3 ? GCOL_PRIMARIES_DISPLAY_P3 : GCOL_PRIMARIES_BT2020;
    if (!gcol_color_info_set_gamut(&to.dest, p)) {
      return NULL;
    }
    space->primaries = p;
    space->transfer = GCOL_TRANSFER_SRGB;
  }
  if (info.transfer == GCOL_TRANSFER_PQ) {
    /* HDR into a target that shows nothing brighter than white: the highlights are rolled off (BT.2390), not clipped. That is what
       every value of `dynamic-range-limit` comes to on such a target (css-color-hdr-1). */
    to.flags |= GCOL_TRANSFORM_TONE_MAP;
  }
  if (gimg_ops_transform_color(src, &to, &out) != GIMG_OK) {
    /* A curve with no primaries (a PNG's gAMA alone) is that curve over sRGB's primaries. */
    out = NULL;
    if (info.icc_size == 0 && !info.primaries_stated && gcol_color_info_set_gamut(&info, GCOL_PRIMARIES_SRGB) &&
        gimg_raster_copy(src, &completed) == GIMG_OK) {
      if (gimg_raster_set_color_info(completed, &info) != GIMG_OK || gimg_ops_transform_color(completed, &to, &out) != GIMG_OK) {
        out = NULL;
      }
      gimg_raster_destroy(completed);
    }
  }
  return out;
}

/**
 * A CMYK raster with no profile that converts it, as straight RGBA8 by the naive conversion of its inks (CSS Color 4, "Converting
 * device-cmyk() to sRGB"; both pinned browsers show a CMYK JPEG so). NULL for a layout this does not read or no memory.
 */
static GIMG_Raster * naive_cmyk(const GIMG_Raster * src) {
  const GIMG_Pixel_Format * fmt = gimg_raster_format(src);
  const GCOL_Color_Info * info = gimg_raster_color_info_const(src);
  const bool stored_inverse = !info || info->cmyk_polarity != GCOL_CMYK_POLARITY_REFLECTION;
  const unsigned w = gimg_raster_width(src), h = gimg_raster_height(src);
  GIMG_Raster * out = NULL;
  const unsigned wide = fmt->bits_per_channel[0] > 8 ? 2 : 1;
  if (gimg_raster_create(w, h, &GIMG_PIXEL_RGBA8, GIMG_RASTER_OWNED, NULL, (size_t)w * 4, &out) != GIMG_OK) {
    return NULL;
  }
  for (unsigned y = 0; y < h; y++) {
    const uint8_t * in = (const uint8_t *)gimg_raster_pixels_const(src) + y * gimg_raster_stride_bytes(src);
    uint8_t * to = (uint8_t *)gimg_raster_pixels(out) + (size_t)y * w * 4;
    for (unsigned x = 0; x < w; x++, in += 4 * wide, to += 4) {
      unsigned v[4];
      for (int k = 0; k < 4; k++) {
        if (wide == 2) {
          uint16_t sample;
          memcpy(&sample, in + 2 * k, 2);
          v[k] = fmt->bits_per_channel[0] == 12 ? sample >> 4 : sample >> 8;
        }
        else {
          v[k] = in[k];
        }
        v[k] = stored_inverse ? v[k] : 255u - v[k]; /* how much light the ink leaves */
      }
      for (int k = 0; k < 3; k++) {
        to[k] = (uint8_t)((v[k] * v[3] + 127u) / 255u);
      }
      to[3] = 255;
    }
  }
  return out;
}

GLAYPAINT_Result glaypaint__link_parameters(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Value * url,
    const char * fragment, size_t length, GMARK_CSS_Link_Parameters * out) {
  GMARK_CSS_Status st;
  gmark_css_link_parameters_init(out, NULL);
  if (!style) {
    return GLAYPAINT_OK;
  }
  st = gmark_css_link_parameters_add_element(out, style);
  if (st == GMARK_CSS_OK && length) {
    st = gmark_css_link_parameters_add_fragment(out, style, fragment, length);
  }
  if (st == GMARK_CSS_OK && url) {
    st = gmark_css_link_parameters_add_value(out, style, url);
  }
  if (st == GMARK_CSS_OK) {
    return GLAYPAINT_OK;
  }
  gmark_css_link_parameters_clear(out);
  return st == GMARK_CSS_E_OOM ? GLAYPAINT_ERR_OOM : glaypaint_report_refuse(s->report, "link-parameters", "5.7.1");
}

/**
 * Read what the SVG image `pic` is passed (CSS Linked Parameters 1, 2): the `link-parameters` of `style`, the directives of its fragment and the
 * `param()` of `url`, which may be NULL. A value that cannot be worked out refuses the image, which draws nothing.
 */
static GLAYPAINT_Result link_parameters(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Value * url,
    GLAYPAINT_Picture * pic) {
  GLAYPAINT_Result r;
  gmark_css_link_parameters_clear(&pic->link);
  r = glaypaint__link_parameters(s, style, url, pic->fragment, pic->fragment ? strlen(pic->fragment) : 0, &pic->link);
  if (r != GLAYPAINT_OK) {
    glaypaint__picture_release(s, pic);
  }
  return r;
}

GLAYPAINT_Result glaypaint__picture_from_content(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom,
    const GLAYPAINT_ContentImage * content, GLAYPAINT_Picture * out) {
  GSHSCENE_Image_Params params;
  GSHSCENE_Result sr;
  GIMG_Raster * converted = NULL;
  const GIMG_Raster * raster = content->raster;
  double res;
  GLAYPAINT_Result r;
  memset(out, 0, sizeof *out);
  /* The caller's decoded pixels are bounded before anything is copied from them. */
  if (raster && (uint64_t)gimg_raster_stride_bytes(raster) * gimg_raster_height(raster) > s->painter->limits.max_image_bytes) {
    return GLAYPAINT_ERR_LIMIT;
  }
  if (content->size >= offsetof(GLAYPAINT_ContentImage, natural_ratio) + sizeof content->natural_ratio && content->svg) {
    const GLAYPAINT_Allocator * a = &s->painter->allocator;
    out->svg = a->malloc_fn(a->ctx, content->svg_length ? content->svg_length : 1);
    if (!out->svg) {
      return GLAYPAINT_ERR_OOM;
    }
    memcpy(out->svg, content->svg, content->svg_length);
    out->svg_length = content->svg_length;
    if (content->size >= offsetof(GLAYPAINT_ContentImage, svg_fragment) + sizeof content->svg_fragment && content->svg_fragment) {
      const size_t n = strlen(content->svg_fragment) + 1;
      if (!(out->fragment = a->malloc_fn(a->ctx, n))) {
        a->free_fn(a->ctx, out->svg);
        out->svg = NULL;
        return GLAYPAINT_ERR_OOM;
      }
      memcpy(out->fragment, content->svg_fragment, n);
    }
    out->kind = GLAYPAINT_PIC_SVG;
    out->unit = zoom;
    out->style = style;
    out->has_w = content->natural_width > 0;
    out->has_h = content->natural_height > 0;
    out->w = content->natural_width * out->unit;
    out->h = content->natural_height * out->unit;
    out->has_ratio = content->natural_ratio > 0;
    out->ratio = content->natural_ratio;
    return link_parameters(s, style, NULL, out);
  }
  if (!raster) {
    return GLAYPAINT_OK;
  }
  memset(&params, 0, sizeof params);
  params.space = content->space;
  if (gimg_raster_format(raster)->channel_model == GIMG_CHANNEL_CMYK) {
    const GCOL_Color_Info * info = gimg_raster_color_info_const(raster);
    converted = info && info->icc_size ? in_target(s->painter, raster, &params.space) : NULL;
    if (!converted) {
      memset(&params.space, 0, sizeof params.space);
      converted = naive_cmyk(raster);
    }
    if (!converted) {
      return GLAYPAINT_ERR_OOM;
    }
    raster = converted;
  }
  else if (params.space.primaries == 0 && params.space.transfer == 0 && is_tagged(gimg_raster_color_info_const(raster))) {
    /* A space the scene carries keeps the samples for a wider target (the sink converts them); anything else is converted here. */
    GSHSCENE_Color_Space named;
    if (s->painter->target_space != GLAYPAINT_TARGET_SRGB && gimg_raster_color_info_const(raster)->icc_size == 0 &&
        gshscene_color_space_from_info(gimg_raster_color_info_const(raster), &named) == GSHSCENE_OK) {
      params.space = named;
    }
    else if ((converted = in_target(s->painter, raster, &params.space))) {
      raster = converted;
    }
    else {
      /* A description no conversion takes (a gray profile on color samples, a kind of profile the color library does not
         apply): the samples are shown as an untagged image's, as browsers show a profile they cannot use. */
      memset(&params.space, 0, sizeof params.space);
      r = glaypaint_report_note(s->report, GLAYPAINT_DIAGNOSTIC_MISSING, 0, "an image's color description cannot be applied");
      if (r != GLAYPAINT_OK) {
        return r;
      }
    }
  }
  glaypaint__label_space(s->painter, &params.space);
  sr = gshscene_store_intern_image(s->store, raster, &params, &out->image);
  if (sr == GSHSCENE_ERR_UNSUPPORTED) {
    /* Not a layout the scene carries (indexed, planar, 10 bit...): take it to 16 bit RGBA, which loses nothing it can hold. */
    GIMG_Raster * flat = NULL;
    if (gimg_ops_convert_pixel_format(raster, &GIMG_PIXEL_RGBA16, &flat) != GIMG_OK) {
      gimg_raster_destroy(converted);
      glaypaint_report_refuse(s->report, "image-format", "5.7.1");
      return GLAYPAINT_OK;
    }
    sr = gshscene_store_intern_image(s->store, flat, &params, &out->image);
    gimg_raster_destroy(flat);
  }
  if (sr == GSHSCENE_ERR_UNSUPPORTED && (content->space.primaries != 0 || content->space.transfer != 0)) {
    glaypaint_report_refuse(s->report, "image-color", "5.7.1");
    out->image = NULL;
    return GLAYPAINT_OK;
  }
  if (sr != GSHSCENE_OK) {
    out->image = NULL;
    return from_scene(sr);
  }
  out->kind = GLAYPAINT_PIC_RASTER;
  out->iw = gimg_raster_width(raster);
  out->ih = gimg_raster_height(raster);
  {
    bool oom = false;
    out->orientation = read_orientation(s, style, content, &oom);
    res = read_resolution(s, style, content, &oom);
    if (oom) {
      return GLAYPAINT_ERR_OOM;
    }
  }
  out->rendering = read_rendering(s, style);
  {
    double w = (double)out->iw, h = (double)out->ih;
    if (out->orientation >= 5) {
      double t = w;
      w = h;
      h = t;
    }
    out->has_w = out->has_h = out->has_ratio = true;
    out->w = w / res * zoom;
    out->h = h / res * zoom;
    out->ratio = h > 0 ? w / h : 0;
  }
  gimg_raster_destroy(converted);
  return GLAYPAINT_OK;
}

void glaypaint__picture_release(const GLAYPAINT_Surface * s, GLAYPAINT_Picture * pic) {
  if (pic->image) {
    gshscene_resource_release(pic->image);
  }
  if (pic->prep) {
    gshscene_resource_release(pic->prep);
  }
  if (pic->gradient) {
    glaypaint__gradient_free(s, pic->gradient);
  }
  if (pic->cross) {
    glaypaint__crossfade_release(s, pic);
  }
  if (pic->filtered) {
    glaypaint__filterimage_release(s, pic);
  }
  if (pic->svg) {
    s->painter->allocator.free_fn(s->painter->allocator.ctx, pic->svg);
  }
  if (pic->fragment) {
    s->painter->allocator.free_fn(s->painter->allocator.ctx, pic->fragment);
  }
  if (pic->link.items) {
    gmark_css_link_parameters_clear(&pic->link);
  }
  memset(pic, 0, sizeof *pic);
}

static bool is_gradient_name(const GMARK_CSS_Value * f) {
  static const char * const names[] = {"linear-gradient", "radial-gradient", "conic-gradient", "repeating-linear-gradient",
      "repeating-radial-gradient", "repeating-conic-gradient", "-webkit-linear-gradient", "-webkit-radial-gradient",
      "-webkit-repeating-linear-gradient", "-webkit-repeating-radial-gradient"};
  for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
    if (f->text.length == strlen(names[i]) && memcmp(f->text.data, names[i], f->text.length) == 0) {
      return true;
    }
  }
  return false;
}

static bool fn_is(const GMARK_CSS_Value * f, const char * name) {
  return f->kind == GMARK_CSS_VAL_FUNCTION && f->text.data && f->text.length == strlen(name) && memcmp(f->text.data, name, f->text.length) == 0;
}

/** Whether a value of `content` is an `<image>`: a url() or an image function (and not a counter, a string, a quote or the like). */
static bool is_image_item(const GMARK_CSS_Value * v) {
  static const char * const names[] = {"image-set", "-webkit-image-set", "cross-fade", "-webkit-cross-fade", "image", "element", "-moz-element", "paint", "filter"};
  if (v->kind == GMARK_CSS_VAL_URL) {
    return true;
  }
  if (v->kind != GMARK_CSS_VAL_FUNCTION || !v->text.data) {
    return false;
  }
  if (is_gradient_name(v)) {
    return true;
  }
  for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
    if (fn_is(v, names[i])) {
      return true;
    }
  }
  return false;
}

const GMARK_CSS_Value * glaypaint__generated_image(const GLAYPAINT_ImageProps * P, const GMARK_CSS_Computed_Style * style, int pseudo, size_t ordinal) {
  const GMARK_CSS_Value * content = gmark_css_computed_root(style, P->content), * list, * found = NULL;
  size_t n, count = 0;
  if (pseudo == (int)GLAY_PSEUDO_MARKER && glaypaint__is_keyword(content, "normal")) {
    /* Lists 3, 3.2: the marker is the image of `list-style-image`, followed by a space. */
    const GMARK_CSS_Value * image = gmark_css_computed_root(style, P->list_style_image);
    return image && !glaypaint__is_keyword(image, "none") ? image : NULL;
  }
  if (!content || content->kind != GMARK_CSS_VAL_LIST || content->child_count == 0) {
    return NULL;
  }
  /* The list, then an optional alternative text after a slash, which is for accessibility and never drawn (Generated Content 3, 2.1). */
  list = &content->children[0];
  n = list->kind == GMARK_CSS_VAL_LIST ? list->child_count : 1;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * item = list->kind == GMARK_CSS_VAL_LIST ? &list->children[i] : list;
    if (is_image_item(item)) {
      count++;
      if (pseudo == 0 || count == (ordinal ? ordinal : 1)) { /* 0: the box is replaced by its one image */
        found = item;
      }
    }
  }
  if (pseudo == 0 && n != 1) {
    return NULL; /* the element is replaced by its content only when the content is one image */
  }
  return found; /* layout says which of several images the box is for (glay_box_content_image()) */
}

int glaypaint__animation_of(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style) {
  const GLAYPAINT_ImageProps * P = glaypaint__image_props(s->painter, NULL);
  const GMARK_CSS_Value * v;
  if (s->animation_style) {
    style = s->animation_style;
  }
  v = P && style ? gmark_css_computed_root(style, P->image_animation) : NULL;
  if (glaypaint__is_keyword(v, "paused")) {
    return GLAYPAINT_ANIMATION_PAUSED;
  }
  if (glaypaint__is_keyword(v, "stopped")) {
    return GLAYPAINT_ANIMATION_STOPPED;
  }
  if (glaypaint__is_keyword(v, "running")) {
    return GLAYPAINT_ANIMATION_RUNNING;
  }
  return GLAYPAINT_ANIMATION_NORMAL;
}

GLAYPAINT_Result glaypaint__url_request(const GMARK_CSS_Value * url, GMARK_CSS_Url_Request ** out) {
  const GMARK_CSS_Status st = gmark_css_url_request_from_value(url, out);
  return st == GMARK_CSS_OK ? GLAYPAINT_OK : st == GMARK_CSS_E_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INTERNAL;
}

static GLAYPAINT_Result resolve_url(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom, const GMARK_CSS_Value * v,
    GLAYPAINT_Picture * out) {
  const GLAYPAINT_Content * content = s->painter->content;
  GLAYPAINT_ContentImage ci;
  GMARK_CSS_Url_Request * request = NULL;
  bool found = false;
  GLAYPAINT_Result r;
  memset(out, 0, sizeof *out);
  if (!content || !content->image || content->size < offsetof(GLAYPAINT_Content, image) + sizeof content->image) {
    glaypaint_report_note(s->report, GLAYPAINT_DIAGNOSTIC_MISSING, 0, "an image url() has no content table to ask");
    return GLAYPAINT_OK;
  }
  if ((r = glaypaint__url_request(v, &request)) != GLAYPAINT_OK) {
    return r;
  }
  if (request && (content->size < offsetof(GLAYPAINT_Content, image_request) + sizeof content->image_request || !content->image_request)) {
    gmark_css_url_request_free(request);
    return glaypaint_report_refuse(s->report, GLAYPAINT_URL_REQUEST, "5.4.2");
  }
  memset(&ci, 0, sizeof ci);
  ci.size = sizeof ci;
  ci.animation = glaypaint__animation_of(s, style);
  r = request ? content->image_request(content->user, v->text.data, v->text.length, request, &ci, &found)
              : content->image(content->user, v->text.data, v->text.length, &ci, &found);
  gmark_css_url_request_free(request);
  if (r != GLAYPAINT_OK) {
    return r;
  }
  if (!found) {
    glaypaint_report_note(s->report, GLAYPAINT_DIAGNOSTIC_MISSING, 0, "the content table has no picture for an image url()");
    return GLAYPAINT_OK;
  }
  if ((r = glaypaint__picture_from_content(s, style, zoom, &ci, out)) != GLAYPAINT_OK || !out->svg) {
    return r;
  }
  if (!out->fragment) {
    /* The URL's own fragment names a view or a target of the image. */
    const char * hash = memchr(v->text.data, '#', v->text.length);
    const size_t n = hash ? v->text.length - (size_t)(hash + 1 - v->text.data) : 0;
    if (n) {
      if (!(out->fragment = s->painter->allocator.malloc_fn(s->painter->allocator.ctx, n + 1))) {
        glaypaint__picture_release(s, out);
        return GLAYPAINT_ERR_OOM;
      }
      memcpy(out->fragment, hash + 1, n);
      out->fragment[n] = '\0';
    }
  }
  return link_parameters(s, style, v, out);
}

/** Whether an `image-set()` option's `type()` names a format that is decoded here (MIME types compare without regard to case). */
static bool set_type_supported(const GLAYPAINT_Surface * s, const GMARK_CSS_Value * f) {
  static const char * const types[] = {"image/png", "image/apng", "image/jpeg", "image/gif", "image/webp", "image/bmp", "image/x-icon",
      "image/vnd.microsoft.icon", "image/svg+xml"};
  GLAYPAINT_Tok * toks = NULL;
  size_t n = 0;
  bool yes = false;
  if (glaypaint__toks_make(s->painter, f, &toks, &n) != GLAYPAINT_OK) {
    return false;
  }
  if (n == 1 && toks[0].v && toks[0].v->kind == GMARK_CSS_VAL_STRING) {
    for (size_t i = 0; i < sizeof types / sizeof types[0] && !yes; i++) {
      const size_t len = strlen(types[i]);
      size_t k = 0;
      while (k < len && len == toks[0].v->text.length && (toks[0].v->text.data[k] | (toks[0].v->text.data[k] >= 'A' && toks[0].v->text.data[k] <= 'Z' ? 32 : 0)) == types[i][k]) {
        k++;
      }
      yes = k == len;
    }
  }
  glaypaint__toks_free(s->painter, toks);
  return yes;
}

/** The `image-set()` candidate for the device pixel ratio: the smallest resolution at or above it, else the largest. */
static GLAYPAINT_Result resolve_image_set(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom, const GMARK_CSS_Value * f,
    GLAYPAINT_Picture * out) {
  GLAYPAINT_Tok * toks = NULL;
  size_t n = 0, i = 0;
  const GMARK_CSS_Value * best = NULL;
  double best_res = 0;
  GLAYPAINT_Result r;
  if ((r = glaypaint__toks_make(s->painter, f, &toks, &n)) != GLAYPAINT_OK) {
    return r;
  }
  while (i < n) {
    const GMARK_CSS_Value * src = NULL;
    double res = 1;
    bool have_res = false, typed_out = false;
    while (i < n && !toks[i].comma) {
      const GMARK_CSS_Value * v = toks[i].v;
      if (v && v->kind == GMARK_CSS_VAL_FUNCTION && fn_is(v, "type")) {
        typed_out = !set_type_supported(s, v); /* an option of a type that is not decoded is left out (CSS Images 4, 2.3) */
      }
      else if (v && (v->kind == GMARK_CSS_VAL_URL || v->kind == GMARK_CSS_VAL_FUNCTION || v->kind == GMARK_CSS_VAL_STRING)) {
        src = v;
      }
      else if (v && v->kind == GMARK_CSS_VAL_DIMENSION && !have_res) {
        switch (v->unit) {
          case GMARK_CSS_UNIT_DPPX:
          case GMARK_CSS_UNIT_X: res = v->number; have_res = true; break;
          case GMARK_CSS_UNIT_DPI: res = v->number / 96.0; have_res = true; break;
          case GMARK_CSS_UNIT_DPCM: res = v->number * 2.54 / 96.0; have_res = true; break;
          default: break;
        }
      }
      i++;
    }
    if (i < n) {
      i++; /* the comma */
    }
    if (src && res > 0 && !typed_out) {
      bool better = !best || (best_res < s->ratio ? res > best_res : (res >= s->ratio && res < best_res));
      if (better) {
        best = src;
        best_res = res;
      }
    }
  }
  if (best) {
    GMARK_CSS_Value as_url = *best;
    if (best->kind == GMARK_CSS_VAL_STRING) {
      as_url.kind = GMARK_CSS_VAL_URL; /* a string in `image-set()` is a URL */
      best = &as_url;
    }
    r = glaypaint__picture_resolve(s, style, zoom, best, out);
    /* The image is shown at its chosen resolution: its natural size is divided by it (CSS Images 4, 2.3). */
    if (r == GLAYPAINT_OK && out->kind == GLAYPAINT_PIC_RASTER && best_res > 0 && best->kind != GMARK_CSS_VAL_FUNCTION) {
      out->w /= best_res;
      out->h /= best_res;
    }
  }
  else {
    memset(out, 0, sizeof *out);
    r = GLAYPAINT_OK;
  }
  glaypaint__toks_free(s->painter, toks);
  return r;
}

/** `image( <url> , <color> )`: the first source that loads, else the color (CSS Images 4, 3.3). */
static GLAYPAINT_Result resolve_image_fn(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom, const GMARK_CSS_Value * f,
    GLAYPAINT_Picture * out) {
  GLAYPAINT_Tok * toks = NULL;
  size_t n = 0;
  GLAYPAINT_Result r;
  double rgba[4];
  bool have_color = false;
  memset(out, 0, sizeof *out);
  if ((r = glaypaint__toks_make(s->painter, f, &toks, &n)) != GLAYPAINT_OK) {
    return r;
  }
  for (size_t i = 0; i < n && out->kind == GLAYPAINT_PIC_NONE; i++) {
    const GMARK_CSS_Value * v = toks[i].v;
    if (!v) {
      continue;
    }
    if (v->kind == GMARK_CSS_VAL_URL || (v->kind == GMARK_CSS_VAL_STRING)) {
      GLAYPAINT_Picture p;
      GMARK_CSS_Value as_url = *v;
      as_url.kind = GMARK_CSS_VAL_URL;
      if ((r = resolve_url(s, style, zoom, &as_url, &p)) != GLAYPAINT_OK) {
        glaypaint__toks_free(s->painter, toks);
        return r;
      }
      if (p.kind != GLAYPAINT_PIC_NONE) {
        *out = p;
      }
    }
    else if (v->kind == GMARK_CSS_VAL_COLOR || (v->kind == GMARK_CSS_VAL_KEYWORD && glaypaint__is_keyword(v, "currentcolor"))) {
      if (glaypaint__read_color(s->painter, style, v, rgba) == GLAYPAINT_COLOR_OK) {
        have_color = true;
      }
      else {
        glaypaint_report_refuse(s->report, "background-image", "5.4.2");
      }
    }
  }
  glaypaint__toks_free(s->painter, toks);
  if (out->kind == GLAYPAINT_PIC_NONE && have_color) {
    out->kind = GLAYPAINT_PIC_COLOR;
    memcpy(out->rgba, rgba, sizeof out->rgba);
  }
  return GLAYPAINT_OK;
}

/** The box under `box` whose element has the id `id`, the first in tree order. */
static const GLAY_Box * box_of_id(const GLAY_Box * box, const char * id, size_t length) {
  for (; box; box = glay_box_next_sibling(box)) {
    const GMARK_Tree_Node * node = glay_box_node(box);
    const GLAY_Box * found;
    GMARK_Tree_Attribute at;
    if (node && gmark_tree_element_get_attribute(node, NULL, "id", &at) && at.value_length == length && !memcmp(at.value, id, length)) {
      return box;
    }
    if ((found = box_of_id(glay_box_first_child(box), id, length))) {
      return found;
    }
  }
  return NULL;
}

/**
 * `element(#id)` (CSS Images 4): the element of that id, painted as it is without its own transform and its ancestors' effects,
 * at the size of its border box. An id that names nothing that is rendered, and an element asked for by its own painting, is an
 * invalid image, which draws nothing.
 */
static GLAYPAINT_Result resolve_element(const GLAYPAINT_Surface * s, const GMARK_CSS_Value * v, GLAYPAINT_Picture * out) {
  GLAYPAINT_Painter child = *s->painter;
  GLAYPAINT_Element element;
  const GMARK_CSS_Value * a = v->child_count ? &v->children[0] : NULL;
  const GLAY_Fragment * root = child.result ? glay_layout_result_fragment(child.result) : NULL;
  GSHSCENE_List * list = NULL, * placed = NULL;
  const GSHSCENE_Resource * picture = NULL;
  GLAYPAINT_Error error;
  GLAYPAINT_Result r;
  GSHSCENE_Result sr;
  const char * id;
  size_t length;
  if (!a || !root || !a->text.data) {
    return GLAYPAINT_OK;
  }
  id = a->text.data;
  length = a->text.length;
  if (length && *id == '#') {
    id++;
    length--;
  }
  memset(&element, 0, sizeof element);
  element.box = box_of_id(glay_fragment_box(root), id, length);
  element.outer = child.element;
  for (const GLAYPAINT_Element * e = element.outer; e; e = e->outer) {
    if (e->box == element.box) {
      return GLAYPAINT_OK;
    }
  }
  if (!element.box) {
    return GLAYPAINT_OK;
  }
  if (child.nesting >= 8) {
    return glaypaint_report_refuse(s->report, "element-nesting", "limit");
  }
  child.nesting++;
  child.element = &element;
  if (gshscene_list_create(NULL, NULL, s->store, &list) != GSHSCENE_OK) {
    return GLAYPAINT_ERR_OOM;
  }
  memset(&error, 0, sizeof error);
  r = glaypaint__lower(&child, child.context, child.result, child.environment, s->store, list, s->report, &error);
  s->painter->images = child.images;
  if (r == GLAYPAINT_OK && element.found && element.w > 0 && element.h > 0) {
    /* What was drawn is where the element is on the page; the picture is in the element's own space, from its corner. */
    const double * m = element.map;
    const double det = m[0] * m[3] - m[1] * m[2];
    if (det != 0) {
      const GSHGEOM_Map back = glaypaint__aff_map((GLAYPAINT_Aff){m[3] / det, -m[1] / det, -m[2] / det, m[0] / det,
          (m[2] * m[5] - m[3] * m[4]) / det - element.x, (m[1] * m[4] - m[0] * m[5]) / det - element.y});
      if ((sr = gshscene_list_close(list)) == GSHSCENE_OK && (sr = gshscene_store_intern_picture(s->store, list, &picture)) == GSHSCENE_OK) {
        sr = gshscene_list_create(NULL, NULL, s->store, &placed);
      }
      if (sr == GSHSCENE_OK && (sr = gshscene_list_instance(placed, picture, &back, 0, 0.0)) == GSHSCENE_OK &&
          (sr = gshscene_list_close(placed)) == GSHSCENE_OK) {
        sr = gshscene_store_intern_picture(s->store, placed, &out->prep);
      }
      if (sr != GSHSCENE_OK) {
        r = sr == GSHSCENE_ERR_OOM ? GLAYPAINT_ERR_OOM : sr == GSHSCENE_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_INTERNAL;
      }
      else {
        out->kind = GLAYPAINT_PIC_ELEMENT;
        out->has_w = out->has_h = out->has_ratio = true;
        out->w = element.w;
        out->h = element.h;
        out->ratio = element.w / element.h;
        out->unit = 1;
        out->prep_w = element.w;
        out->prep_h = element.h;
      }
    }
  }
  gshscene_resource_release(picture);
  gshscene_list_destroy(placed);
  gshscene_list_destroy(list);
  return r;
}

GLAYPAINT_Result glaypaint__picture_resolve(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom,
    const GMARK_CSS_Value * v, GLAYPAINT_Picture * out) {
  GLAYPAINT_Result r;
  bool refused = false;
  memset(out, 0, sizeof *out);
  if (!v) {
    return GLAYPAINT_OK;
  }
  if (v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1) {
    v = &v->children[0];
  }
  if (glaypaint__is_keyword(v, "none")) {
    return GLAYPAINT_OK;
  }
  if (v->kind == GMARK_CSS_VAL_URL) {
    return resolve_url(s, style, zoom, v, out);
  }
  if (v->kind == GMARK_CSS_VAL_FUNCTION) {
    if (is_gradient_name(v)) {
      GLAYPAINT_Picture pic;
      memset(&pic, 0, sizeof pic);
      if ((r = glaypaint__gradient_parse(s, style, zoom, v, &pic.gradient, &refused)) != GLAYPAINT_OK) {
        return r;
      }
      if (pic.gradient) {
        pic.kind = GLAYPAINT_PIC_GRADIENT;
        *out = pic;
      }
      return GLAYPAINT_OK;
    }
    if (fn_is(v, "image-set") || fn_is(v, "-webkit-image-set")) { /* (an alias: CSS Images 4, appendix A) */
      return resolve_image_set(s, style, zoom, v, out);
    }
    if (fn_is(v, "image")) {
      return resolve_image_fn(s, style, zoom, v, out);
    }
    if (fn_is(v, "cross-fade")) {
      return glaypaint__crossfade_resolve(s, style, zoom, v, out);
    }
    if (fn_is(v, "filter")) {
      return glaypaint__filterimage_resolve(s, style, zoom, v, out);
    }
    if (fn_is(v, "element") || fn_is(v, "-moz-element")) {
      return resolve_element(s, v, out);
    }
    if (fn_is(v, "paint")) {
      return glaypaint_report_refuse(s->report, "paint()", "9");
    }
    return glaypaint_report_refuse(s->report, "background-image", "5.4.2");
  }
  return glaypaint_report_refuse(s->report, "background-image", "5.4.2");
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Drawing a picture                                                                                                  */
/* ---------------------------------------------------------------------------------------------------------------- */

/** The matrix that takes a stored texel position to the displayed picture of `dw` by `dh` texels (EXIF orientation 1 to 8). */
static GLAYPAINT_Aff orient(int o, double w, double h) {
  GLAYPAINT_Aff m = glaypaint__aff_identity();
  switch (o) {
    case 2: m.a = -1; m.e = w; break;                                     /* mirror horizontally */
    case 3: m.a = -1; m.d = -1; m.e = w; m.f = h; break;                  /* turn 180 */
    case 4: m.d = -1; m.f = h; break;                                     /* mirror vertically */
    case 5: m.a = 0; m.b = 1; m.c = 1; m.d = 0; break;                    /* transpose */
    case 6: m.a = 0; m.b = 1; m.c = -1; m.d = 0; m.e = h; break;          /* a quarter turn clockwise */
    case 7: m.a = 0; m.b = -1; m.c = -1; m.d = 0; m.e = h; m.f = w; break; /* transverse */
    case 8: m.a = 0; m.b = -1; m.c = 1; m.d = 0; m.f = w; break;          /* a quarter turn counterclockwise */
    default: break;
  }
  return m;
}

static GLAYPAINT_Result draw_raster(const GLAYPAINT_Surface * s, GLAYPAINT_Aff fill_map, GLAYPAINT_Picture * pic, double size_w, double size_h,
    GLAYPAINT_Aff to_local, GLAYPAINT_Rect clip, const GLAYPAINT_Rect * window) {
  GSHSCENE_Image_Paint ip;
  GSHSCENE_Paint paint;
  const GSHSCENE_Resource * res = NULL;
  GLAYPAINT_Result r;
  GSHSCENE_Result sr;
  double w = (double)pic->iw, h = (double)pic->ih, dw = pic->orientation >= 5 ? h : w, dh = pic->orientation >= 5 ? w : h;
  GLAYPAINT_Aff m;
  if (!(size_w > 0 && size_h > 0)) {
    return GLAYPAINT_OK;
  }
  m = glaypaint__aff_compose(to_local, glaypaint__aff_compose(glaypaint__aff_scale(size_w / dw, size_h / dh), orient(pic->orientation, w, h)));
  if (pic->rendering >= 2) {
    /* A device pixel whose center falls exactly on the edge between two texels takes the earlier one, as the browsers do. */
    m.e += 1.0 / 4096;
    m.f += 1.0 / 4096;
  }
  gshscene_image_paint_init(&ip);
  ip.image = pic->image;
  ip.map = glaypaint__aff_map(m);
  {
    /* The axes of the picture as it is shown; a quarter turn of the stored one swaps them. */
    bool turned = pic->orientation >= 5;
    ip.extend_x = (turned ? pic->repeat_y : pic->repeat_x) ? GSHSCENE_IMAGE_EXTEND_REPEAT : GSHSCENE_IMAGE_EXTEND_PAD;
    ip.extend_y = (turned ? pic->repeat_x : pic->repeat_y) ? GSHSCENE_IMAGE_EXTEND_REPEAT : GSHSCENE_IMAGE_EXTEND_PAD;
  }
  ip.magnify = ip.minify = pic->rendering >= 2 ? GSHSCENE_IMAGE_FILTER_NEAREST : GSHSCENE_IMAGE_FILTER_LINEAR;
  if (pic->rendering < 2) {
    ip.minify = GSHSCENE_IMAGE_FILTER_AREA;
  }
  if (window && pic->orientation == 1) {
    double x0 = window->x * dw / size_w, y0 = window->y * dh / size_h, x1 = (window->x + window->w) * dw / size_w,
           y1 = (window->y + window->h) * dh / size_h;
    int64_t ix0 = glaypaint__i64(x0 + 0.5), iy0 = glaypaint__i64(y0 + 0.5), ix1 = glaypaint__i64(x1 + 0.5), iy1 = glaypaint__i64(y1 + 0.5);
    if (ix0 < 0) ix0 = 0;
    if (iy0 < 0) iy0 = 0;
    if (ix1 > (int64_t)pic->iw) ix1 = (int64_t)pic->iw;
    if (iy1 > (int64_t)pic->ih) iy1 = (int64_t)pic->ih;
    if (ix1 <= ix0 || iy1 <= iy0) {
      return GLAYPAINT_OK;
    }
    ip.window[0] = (uint32_t)ix0;
    ip.window[1] = (uint32_t)iy0;
    ip.window[2] = (uint32_t)ix1;
    ip.window[3] = (uint32_t)iy1;
  }
  if ((sr = gshscene_store_intern_image_paint(s->store, &ip, &res)) != GSHSCENE_OK) {
    return from_scene(sr);
  }
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_IMAGE;
  paint.rgba[3] = 1.0;
  paint.resource = res;
  r = fill_outline_paint(s, fill_map, pic, clip, &paint);
  gshscene_resource_release(res);
  return r;
}

static GLAYPAINT_Result draw_gradient(const GLAYPAINT_Surface * s, GLAYPAINT_Aff fill_map, GLAYPAINT_Picture * pic, double size_w, double size_h,
    GLAYPAINT_Aff to_local, GLAYPAINT_Rect clip, const GLAYPAINT_Rect * window) {
  GSHSCENE_Paint paint;
  GLAYPAINT_Rect region, back;
  double x0, y0, x1, y1;
  GLAYPAINT_Result r;
  if (!(size_w > 0 && size_h > 0)) {
    return GLAYPAINT_OK;
  }
  /* The gradient lives in its own space, the sized picture's, with its top-left corner at the origin. */
  if (!pic->prep || pic->prep_w != size_w || pic->prep_h != size_h) {
    if (pic->prep) {
      gshscene_resource_release(pic->prep);
      pic->prep = NULL;
    }
    if ((r = glaypaint__gradient_make(s, pic->gradient, size_w, size_h, &pic->prep)) != GLAYPAINT_OK) {
      return r;
    }
    pic->prep_w = size_w;
    pic->prep_h = size_h;
  }
  if (!pic->prep) {
    return GLAYPAINT_OK; /* a degenerate gradient draws nothing, as the scene says */
  }
  /* to_local is a scale and a translation: the clip region's preimage is a rectangle of the picture's space. */
  if (!(to_local.a > 0 && to_local.d > 0 && to_local.b == 0 && to_local.c == 0)) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  x0 = (clip.x - to_local.e) / to_local.a;
  y0 = (clip.y - to_local.f) / to_local.d;
  x1 = (clip.x + clip.w - to_local.e) / to_local.a;
  y1 = (clip.y + clip.h - to_local.f) / to_local.d;
  back.x = x0;
  back.y = y0;
  back.w = x1 - x0;
  back.h = y1 - y0;
  region = back;
  if (window) {
    double wx1 = window->x + window->w, wy1 = window->y + window->h;
    region.x = back.x > window->x ? back.x : window->x;
    region.y = back.y > window->y ? back.y : window->y;
    region.w = (x1 < wx1 ? x1 : wx1) - region.x;
    region.h = (y1 < wy1 ? y1 : wy1) - region.y;
  }
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_GRADIENT;
  paint.rgba[3] = 1.0;
  paint.resource = pic->prep;
  if (pic->outline && to_local.a == 1 && to_local.d == 1) {
    /* All over an area with round corners: the outline, in the picture's space. */
    GLAYPAINT_RoundRect moved = *pic->outline;
    const GLAYPAINT_RoundRect * outline = pic->outline;
    moved.r.x -= to_local.e;
    moved.r.y -= to_local.f;
    for (int k = 0; k < 4; k++) {
      moved.ax[k] -= to_local.e;
      moved.ay[k] -= to_local.f;
    }
    pic->outline = &moved;
    r = fill_outline_paint(s, glaypaint__aff_compose(fill_map, to_local), pic, region, &paint);
    pic->outline = outline;
    return r;
  }
  return fill_rect_paint(s, glaypaint__aff_compose(fill_map, to_local), region, &paint);
}

/**
 * The length `*w` drawn from `*a` on, along an axis moved by `shift` on which the picture is `length` long from `from`: it ends at whole pixels.
 * Where the picture itself ends there its edge covers a pixel in part already, so that the pixel is only left out where that is less than
 * half; where the picture is cut the cut is moved to the pixel.
 */
static void whole_edges(double * a, double * w, double shift, double from, double length) {
  static const double near = 1.0 / 65536;
  const double b = *a + *w, first = glaypaint__snap(*a + shift) - shift, last = glaypaint__snap(b + shift) - shift;
  const bool begins = *a - from < near, ends = from + length - b < near;
  const double lo = begins && first < *a ? *a : first, hi = ends && last > b ? b : last;
  if (hi > lo) {
    *a = lo;
    *w = hi - lo;
  }
}

/** An SVG image at `size_w` by `size_h` device px: lowered in that viewport and clipped to the region the fill covers. */
static GLAYPAINT_Result draw_svg(const GLAYPAINT_Surface * s, GLAYPAINT_Aff fill_map, GLAYPAINT_Picture * pic, double size_w, double size_h,
    GLAYPAINT_Aff to_local, GLAYPAINT_Rect clip, const GLAYPAINT_Rect * window) {
  GSHGEOM_Map m;
  GLAYPAINT_Result r;
  GSHSCENE_Result sr;
  GLAYPAINT_RoundRect edge;
  const bool viewed = pic->view_w > 0 && pic->view_h > 0;
  const double view_w = viewed ? pic->view_w : size_w, view_h = viewed ? pic->view_h : size_h;
  if (!(size_w > 0 && size_h > 0 && pic->unit > 0)) {
    return GLAYPAINT_OK;
  }
  if (pic->kind == GLAYPAINT_PIC_SVG && (!pic->prep || pic->prep_w != view_w || pic->prep_h != view_h)) {
    if (pic->prep) {
      gshscene_resource_release(pic->prep);
      pic->prep = NULL;
    }
    if ((r = glaypaint__svg_image(s, pic->style, pic->svg, pic->svg_length, pic->fragment, &pic->link, view_w / pic->unit, view_h / pic->unit,
             &pic->prep)) != GLAYPAINT_OK) {
      return r;
    }
    pic->prep_w = view_w;
    pic->prep_h = view_h;
  }
  if (!pic->prep) {
    return GLAYPAINT_OK;
  }
  /* The region the fill covers, and no more of it than the picture's own rectangle (a `window` of it is that part only). */
  memset(&edge, 0, sizeof edge);
  edge.r = clip;
  if (window) {
    double x0 = window->x * to_local.a + to_local.e, y0 = window->y * to_local.d + to_local.f;
    double x1 = (window->x + window->w) * to_local.a + to_local.e, y1 = (window->y + window->h) * to_local.d + to_local.f;
    double cx1 = clip.x + clip.w, cy1 = clip.y + clip.h;
    edge.r.x = x0 > clip.x ? x0 : clip.x;
    edge.r.y = y0 > clip.y ? y0 : clip.y;
    edge.r.w = (x1 < cx1 ? x1 : cx1) - edge.r.x;
    edge.r.h = (y1 < cy1 ? y1 : cy1) - edge.r.y;
    if (!(edge.r.w > 0 && edge.r.h > 0)) {
      return GLAYPAINT_OK;
    }
  }
  /* An SVG image is lowered at its own size, the size drawn but for its rounding; an element's painting is scaled to it. */
  m = glaypaint__aff_map(glaypaint__aff_compose(fill_map, glaypaint__aff_compose(to_local, pic->kind == GLAYPAINT_PIC_SVG
      ? glaypaint__aff_scale(pic->unit * size_w / view_w, pic->unit * size_h / view_h) : glaypaint__aff_scale(size_w / pic->w, size_h / pic->h))));
  /* Moved to between pixels, both browsers end an image that a box cuts at a whole pixel, and Chromium leaves out one that the image's own edge
     covers by less than half: else a faint line stands past the image (PROBES.md, section 40). */
  if (!pic->in_cell && fill_map.a == 1 && fill_map.d == 1 && fill_map.b == 0 && fill_map.c == 0) {
    whole_edges(&edge.r.x, &edge.r.w, fill_map.e, to_local.e, to_local.a * size_w);
    whole_edges(&edge.r.y, &edge.r.h, fill_map.f, to_local.f, to_local.d * size_h);
  }
  /* In a pattern's tile the cell is what cuts it. A clip there, wherever its edge is, is cut to the cell too, and would weigh the
     picture's edge once more (shape-scene's PT6). */
  if (!pic->in_cell && (r = glaypaint__clip_round_rect(s, fill_map, &edge)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = s->count(s->ctx)) == GLAYPAINT_OK && (sr = gshscene_list_instance(s->list, pic->prep, &m, 0, 0.0)) != GSHSCENE_OK) {
    r = from_scene(sr);
  }
  if (pic->in_cell) {
    return r;
  }
  {
    GLAYPAINT_Result q = glaypaint__clip_pop(s);
    return r != GLAYPAINT_OK ? r : q;
  }
}

/**
 * The outline of `pic`, filled with the pattern of one tile that covers all of it. Beside the tile are its mirror images, so that a pixel at an
 * edge that the outline moves off the pixels has the color of that edge, where a repeat has the other end's. The four lattices, the tile and
 * its images across, down and both, have no cell in common: their coverages add up to one everywhere.
 */
static GLAYPAINT_Result fill_mirrored(const GLAYPAINT_Surface * s, GLAYPAINT_Aff fill_map, const GLAYPAINT_Picture * pic, GSHSCENE_Pattern * pattern,
    GLAYPAINT_Aff to_local, GLAYPAINT_Rect clip) {
  const GLAYPAINT_Rect area = {clip.x - 1, clip.y - 1, clip.w + 2, clip.h + 2};
  GLAYPAINT_GroupEffect e;
  GLAYPAINT_Result r, q;
  memset(&e, 0, sizeof e);
  e.opacity = 1.0;
  e.blend = GSHSCENE_COMPOSITE_SRC_OVER;
  pattern->x_step = 2 * pattern->w;
  pattern->y_step = 2 * pattern->h;
  if ((r = glaypaint__clip_round_rect(s, fill_map, pic->outline)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = s->count(s->ctx)) == GLAYPAINT_OK && (r = glaypaint__group_push(s->list, &e)) == GLAYPAINT_OK) {
    e.blend = GSHSCENE_COMPOSITE_PLUS;
    for (int k = 0; k < 4 && r == GLAYPAINT_OK; k++) {
      const GSHSCENE_Resource * res = NULL;
      GSHSCENE_Paint paint;
      GSHSCENE_Result sr;
      pattern->map = glaypaint__aff_map(glaypaint__aff_compose(to_local, glaypaint__aff_scale(k & 1 ? -1 : 1, k & 2 ? -1 : 1)));
      if ((sr = gshscene_store_intern_pattern(s->store, pattern, &res)) != GSHSCENE_OK) {
        r = from_scene(sr);
        break;
      }
      memset(&paint, 0, sizeof paint);
      paint.kind = GSHSCENE_PAINT_PATTERN;
      paint.rgba[3] = 1.0;
      paint.resource = res;
      if ((r = s->count(s->ctx)) == GLAYPAINT_OK && (r = glaypaint__group_push(s->list, &e)) == GLAYPAINT_OK) {
        r = fill_rect_paint(s, fill_map, area, &paint);
        q = glaypaint__group_pop(s->list);
        r = r != GLAYPAINT_OK ? r : q;
      }
      gshscene_resource_release(res);
    }
    q = glaypaint__group_pop(s->list);
    r = r != GLAYPAINT_OK ? r : q;
  }
  q = glaypaint__clip_pop(s);
  return r != GLAYPAINT_OK ? r : q;
}

/**
 * `pic` as the one tile of a pattern that goes on both ways, each `size_w` by `size_h`, the first at `to_local`: the copies are summed at a
 * pixel, so that two that meet inside it cover it once (shape-scene's PT6).
 */
static GLAYPAINT_Result draw_pattern(const GLAYPAINT_Surface * s, GLAYPAINT_Aff fill_map, GLAYPAINT_Picture * pic, double size_w, double size_h,
    GLAYPAINT_Aff to_local, GLAYPAINT_Rect clip) {
  /* Drawn past the cell, which is what cuts it: an edge of its own there would be covered twice. */
  const GLAYPAINT_Rect all = {-1, -1, size_w + 2, size_h + 2};
  const GSHSCENE_Resource * tile = NULL, * res = NULL;
  const GLAYPAINT_RoundRect * outline = pic->outline;
  GLAYPAINT_Surface one = *s;
  GSHSCENE_Pattern pattern;
  GSHSCENE_Paint paint;
  GSHSCENE_Result sr;
  GLAYPAINT_Result r;
  if (!(size_w > 0 && size_h > 0)) {
    return GLAYPAINT_OK;
  }
  one.list = NULL;
  if ((sr = gshscene_list_create(NULL, NULL, s->store, &one.list)) != GSHSCENE_OK) {
    return from_scene(sr);
  }
  one.map = glaypaint__aff_identity();
  pic->pattern = false;
  pic->outline = NULL;
  pic->in_cell = true;
  r = glaypaint__picture_draw(&one, one.map, pic, size_w, size_h, one.map, all, NULL);
  pic->pattern = true;
  pic->outline = outline;
  pic->in_cell = false;
  if (r == GLAYPAINT_OK && ((sr = gshscene_list_close(one.list)) != GSHSCENE_OK ||
      (sr = gshscene_store_intern_picture(s->store, one.list, &tile)) != GSHSCENE_OK)) {
    r = from_scene(sr);
  }
  gshscene_list_destroy(one.list);
  if (r != GLAYPAINT_OK) {
    return r;
  }
  gshscene_pattern_init(&pattern);
  pattern.tile = tile;
  pattern.w = pattern.x_step = size_w;
  pattern.h = pattern.y_step = size_h;
  if (pic->lone && pic->outline && pic->kind == GLAYPAINT_PIC_SVG) {
    r = fill_mirrored(s, fill_map, pic, &pattern, to_local, clip);
    gshscene_resource_release(tile);
    return r;
  }
  pattern.map = glaypaint__aff_map(to_local);
  sr = gshscene_store_intern_pattern(s->store, &pattern, &res);
  gshscene_resource_release(tile);
  if (sr != GSHSCENE_OK) {
    return from_scene(sr);
  }
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_PATTERN;
  paint.rgba[3] = 1.0;
  paint.resource = res;
  r = fill_outline_paint(s, fill_map, pic, clip, &paint);
  gshscene_resource_release(res);
  return r;
}

GLAYPAINT_Result glaypaint__picture_draw(const GLAYPAINT_Surface * s, GLAYPAINT_Aff fill_map, GLAYPAINT_Picture * pic, double size_w,
    double size_h, GLAYPAINT_Aff to_local, GLAYPAINT_Rect clip, const GLAYPAINT_Rect * window) {
  if (!(clip.w > 0 && clip.h > 0)) {
    return GLAYPAINT_OK;
  }
  if (pic->pattern) {
    return draw_pattern(s, fill_map, pic, size_w, size_h, to_local, clip);
  }
  switch (pic->kind) {
    case GLAYPAINT_PIC_COLOR:
      return glaypaint__fill_rect(s, fill_map, clip, pic->rgba);
    case GLAYPAINT_PIC_RASTER:
      return draw_raster(s, fill_map, pic, size_w, size_h, to_local, clip, window);
    case GLAYPAINT_PIC_GRADIENT:
      return draw_gradient(s, fill_map, pic, size_w, size_h, to_local, clip, NULL);
    case GLAYPAINT_PIC_SVG:
    case GLAYPAINT_PIC_ELEMENT:
      return draw_svg(s, fill_map, pic, size_w, size_h, to_local, clip, window);
    case GLAYPAINT_PIC_CROSSFADE:
      return glaypaint__crossfade_draw(s, fill_map, pic, size_w, size_h, to_local, clip, window);
    case GLAYPAINT_PIC_FILTER:
      return glaypaint__filterimage_draw(s, fill_map, pic, size_w, size_h, to_local, clip, window);
    default:
      return GLAYPAINT_OK;
  }
}
