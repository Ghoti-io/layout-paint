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
 * Shadows: reading `box-shadow` and `text-shadow`, the shape of a box shadow, and the blur. See shadow.h and
 * documentation/design.md, section 16.
 */

#include "shadow.h"
#include <ghoti.io/math/basic.h>

#include "filter.h"

#include "clipmath.h"
#include "contour.h"

#include <ghoti.io/shape-geometry/shapes.h>

#include <stdint.h>
#include <string.h>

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

static double dmax(double a, double b) {
  return a > b ? a : b;
}

static double dmin(double a, double b) {
  return a < b ? a : b;
}

static double dabs(double a) {
  return a < 0 ? -a : a;
}

static GMARK_CSS_Property_Id find(const GLAYPAINT_Painter * painter, const char * name) {
  return gmark_css_registry_find_property(painter->registry, name, strlen(name));
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Reading                                                                                                           */
/* ---------------------------------------------------------------------------------------------------------------- */

/** Item `i` of a coordinated list: the list repeats to the length of the one that sets it (CSS Values 4, "Linked properties"). */
static const GMARK_CSS_Value * item_of(const GMARK_CSS_Value * list, size_t i) {
  if (!list) {
    return NULL;
  }
  if (list->kind != GMARK_CSS_VAL_LIST) {
    return list;
  }
  return list->child_count ? &list->children[i % list->child_count] : NULL;
}

static bool is_length(const GMARK_CSS_Value * v) {
  return v && (v->kind == GMARK_CSS_VAL_DIMENSION || v->kind == GMARK_CSS_VAL_ZERO || v->kind == GMARK_CSS_VAL_PERCENTAGE ||
                  (v->kind != GMARK_CSS_VAL_COLOR && v->kind != GMARK_CSS_VAL_KEYWORD && v->kind != GMARK_CSS_VAL_LIST && v->math != NULL));
}

/** What a read needs of its caller: the painter, and where a refusal goes (the report, or the function when given). */
typedef struct Reader {
  const GLAYPAINT_Painter * painter;
  GLAYPAINT_Report * report;
  GLAYPAINT_ShadowRefuse refuse;
  void * user;
} Reader;

static GLAYPAINT_Result take_color(const Reader * s, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Value * v, const char * property,
    double rgba[4], bool * ok) {
  GLAYPAINT_ColorKind k = glaypaint__read_color(s->painter, style, v, rgba);
  *ok = k == GLAYPAINT_COLOR_OK;
  if (k == GLAYPAINT_COLOR_UNRESOLVED) {
    return s->refuse ? s->refuse(s->user, property, "5.7.1") : glaypaint_report_refuse(s->report, property, "5.7.1");
  }
  return k == GLAYPAINT_COLOR_ERROR ? GLAYPAINT_ERR_INTERNAL : GLAYPAINT_OK;
}

static GLAYPAINT_Result read_one_length(const GMARK_CSS_Value * v, double zoom, double * out) {
  return glaypaint__read_length(v, zoom, 0, out) ? GLAYPAINT_OK : GLAYPAINT_ERR_INTERNAL;
}

static GLAYPAINT_Result read_box(const Reader * s, const GMARK_CSS_Computed_Style * style, double zoom, GLAYPAINT_Shadow * out,
    size_t * count) {
  const GLAYPAINT_Painter * painter = s->painter;
  GMARK_CSS_Property_Id offset = find(painter, "box-shadow-offset"), blur = find(painter, "box-shadow-blur"),
                        spread = find(painter, "box-shadow-spread"), color = find(painter, "box-shadow-color"),
                        position = find(painter, "box-shadow-position");
  const GMARK_CSS_Value * lo, * lb, * ls, * lc, * lp;
  size_t n;
  GLAYPAINT_Result r;
  *count = 0;
  if (!offset || !blur || !spread || !color || !position) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  lo = gmark_css_computed_root(style, offset);
  lb = gmark_css_computed_root(style, blur);
  ls = gmark_css_computed_root(style, spread);
  lc = gmark_css_computed_root(style, color);
  lp = gmark_css_computed_root(style, position);
  if (!lo) {
    return GLAYPAINT_OK;
  }
  n = lo->kind == GMARK_CSS_VAL_LIST ? lo->child_count : 1;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * o = item_of(lo, i), * b = item_of(lb, i), * sp = item_of(ls, i), * c = item_of(lc, i), * p = item_of(lp, i);
    GLAYPAINT_Shadow sh;
    bool ok;
    if (!o || o->kind != GMARK_CSS_VAL_LIST || o->child_count != 2) {
      continue; /* `none`: a layer with no offset casts no shadow */
    }
    memset(&sh, 0, sizeof sh);
    if ((r = read_one_length(&o->children[0], zoom, &sh.dx)) != GLAYPAINT_OK ||
        (r = read_one_length(&o->children[1], zoom, &sh.dy)) != GLAYPAINT_OK ||
        (b && (r = read_one_length(b, zoom, &sh.blur)) != GLAYPAINT_OK) ||
        (sp && (r = read_one_length(sp, zoom, &sh.spread)) != GLAYPAINT_OK)) {
      return r;
    }
    sh.blur = dmax(0, sh.blur);
    sh.inset = glaypaint__is_keyword(p, "inset");
    if ((r = take_color(s, style, c, "box-shadow-color", sh.rgba, &ok)) != GLAYPAINT_OK) {
      return r;
    }
    if (ok) {
      out[(*count)++] = sh;
    }
  }
  return GLAYPAINT_OK;
}

static GLAYPAINT_Result read_text(const Reader * s, const GMARK_CSS_Computed_Style * style, double zoom, GLAYPAINT_Shadow * out,
    size_t * count) {
  GMARK_CSS_Property_Id id = find(s->painter, "text-shadow");
  const GMARK_CSS_Value * l;
  size_t n;
  GLAYPAINT_Result r;
  *count = 0;
  if (!id) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  l = gmark_css_computed_root(style, id);
  if (!l || (l->kind == GMARK_CSS_VAL_KEYWORD && glaypaint__is_keyword(l, "none"))) {
    return GLAYPAINT_OK;
  }
  n = l->kind == GMARK_CSS_VAL_LIST ? l->child_count : 1;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * it = l->kind == GMARK_CSS_VAL_LIST ? &l->children[i] : l;
    GLAYPAINT_Shadow sh;
    const GMARK_CSS_Value * color = NULL;
    double len[4] = {0, 0, 0, 0};
    size_t k = 0;
    bool ok;
    memset(&sh, 0, sizeof sh);
    if (it->kind != GMARK_CSS_VAL_LIST) {
      continue;
    }
    for (size_t j = 0; j < it->child_count; j++) {
      const GMARK_CSS_Value * f = &it->children[j];
      if (f->kind == GMARK_CSS_VAL_COLOR || (f->kind == GMARK_CSS_VAL_KEYWORD && !glaypaint__is_keyword(f, "inset"))) {
        color = f;
      }
      else if (glaypaint__is_keyword(f, "inset")) {
        sh.inset = true;
      }
      else if (is_length(f) && k < 4) {
        if ((r = read_one_length(f, zoom, &len[k++])) != GLAYPAINT_OK) {
          return r;
        }
      }
    }
    sh.dx = len[0];
    sh.dy = len[1];
    sh.blur = dmax(0, len[2]);
    sh.spread = len[3];
    if (!color) {
      /* The computed value always has a color; one that is left out is `currentcolor`. */
      static const GMARK_CSS_Value current = {.kind = GMARK_CSS_VAL_KEYWORD, .text = {.data = "currentcolor", .length = 12}};
      color = &current;
    }
    if ((r = take_color(s, style, color, "text-shadow", sh.rgba, &ok)) != GLAYPAINT_OK) {
      return r;
    }
    if (ok) {
      out[(*count)++] = sh;
    }
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__shadows_read(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, double zoom,
    bool text, GLAYPAINT_Report * report, GLAYPAINT_ShadowRefuse refuse, void * user, GLAYPAINT_Shadow ** out, size_t * count) {
  const Reader rd = {painter, report, refuse, user};
  const Reader * s = &rd;
  GMARK_CSS_Property_Id id = find(s->painter, text ? "text-shadow" : "box-shadow-offset");
  const GMARK_CSS_Value * v;
  size_t n;
  GLAYPAINT_Shadow * list;
  GLAYPAINT_Result r;
  *out = NULL;
  *count = 0;
  if (!id) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  v = style ? gmark_css_computed_root(style, id) : NULL;
  if (!v || (v->kind == GMARK_CSS_VAL_KEYWORD) || (!text && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1 &&
      v->children[0].kind == GMARK_CSS_VAL_KEYWORD)) {
    return GLAYPAINT_OK;
  }
  n = v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  list = s->painter->allocator.calloc_fn(s->painter->allocator.ctx, n ? n : 1, sizeof *list);
  if (!list) {
    return GLAYPAINT_ERR_OOM;
  }
  r = text ? read_text(s, style, zoom, list, count) : read_box(s, style, zoom, list, count);
  if (r != GLAYPAINT_OK || !*count) {
    s->painter->allocator.free_fn(s->painter->allocator.ctx, list);
    return r;
  }
  *out = list;
  return GLAYPAINT_OK;
}

void glaypaint__shadows_free(const GLAYPAINT_Painter * painter, GLAYPAINT_Shadow * shadows) {
  painter->allocator.free_fn(painter->allocator.ctx, shadows);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The blur                                                                                                          */
/* ---------------------------------------------------------------------------------------------------------------- */

bool glaypaint__map_scales(const GLAYPAINT_Aff * m, double * sx, double * sy) {
  /* A Gaussian of standard deviation s in the box's own space is, in the group's, the Gaussian whose covariance is s*s*M*M^T. The
     scene filters along the axes of the group's space, so the covariance has to be diagonal: no off-diagonal term, which says that the
     two rows of the map are orthogonal (a rotation of a quarter turn, a scale, a mirror, and a rotation of any angle with a uniform
     scale all are). */
  double xx = m->a * m->a + m->c * m->c, yy = m->b * m->b + m->d * m->d, off = m->a * m->b + m->c * m->d;
  if (dabs(off) > 1.0e-9 * (xx + yy)) {
    return false;
  }
  *sx = glaypaint__sqrt(xx);
  *sy = glaypaint__sqrt(yy);
  return true;
}

GLAYPAINT_Result glaypaint__blur_filter(GSHSCENE_Store * store, double sx, double sy, const GSHSCENE_Resource ** out) {
  GSHSCENE_Filter_Primitive p;
  GSHSCENE_Filter f;
  static const GSHSCENE_Filter_Input previous = {GSHSCENE_FILTER_INPUT_PREVIOUS, 0};
  memset(&p, 0, sizeof p);
  memset(&f, 0, sizeof f);
  p.kind = GSHSCENE_FILTER_GAUSSIAN_BLUR;
  p.color_space = GSHSCENE_FILTER_SPACE_INHERIT;
  p.input_count = 1;
  p.inputs = &previous;
  p.sx = sx;
  p.sy = sy;
  p.edge_mode = GSHSCENE_FILTER_EDGE_NONE;
  f.region_mode = GSHSCENE_FILTER_REGION_AUTO;
  f.color_space = GSHSCENE_FILTER_SPACE_SRGB;
  f.primitive_count = 1;
  f.primitives = &p;
  return from_scene(gshscene_store_intern_filter(store, &f, out));
}

GLAYPAINT_Result glaypaint__filter_group_push(GSHSCENE_List * list, const GSHSCENE_Resource * filter,
    const GSHSCENE_Resource * mask, bool backdrop, double opacity, unsigned composite) {
  GSHSCENE_Group g;
  memset(&g, 0, sizeof g);
  g.opacity = opacity;
  g.composite = composite;
  g.isolation = GSHSCENE_ISOLATION_ISOLATED;
  g.filter = filter;
  g.soft_mask = mask; /* the placement map stays zero-filled: the mask's space is the items' */
  g.filter_mode = backdrop ? GSHSCENE_FILTER_MODE_BACKDROP : GSHSCENE_FILTER_MODE_OWN;
  return from_scene(gshscene_list_group_push(list, &g, 0, 0.0));
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Box shadows                                                                                                       */
/* ---------------------------------------------------------------------------------------------------------------- */

static GLAYPAINT_Result count(const GLAYPAINT_Surface * s) {
  return s->count(s->ctx);
}

static GLAYPAINT_Result rr_add(GSHGEOM_Path * path, const GLAYPAINT_RoundRect * rr) {
  GSHGEOM_Corner c[4];
  GSHGEOM_Result g;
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
    g = glaypaint__path_add_shaped(path, rr->r.x, rr->r.y, rr->r.w, rr->r.h, rr->c, rr->k, rr->ax, rr->ay);
  }
  else if (square) {
    g = gshgeom_path_add_rect(path, rr->r.x, rr->r.y, rr->r.w, rr->r.h, 0, 0);
  }
  else {
    g = gshgeom_path_add_rounded_rect(path, rr->r.x, rr->r.y, rr->r.w, rr->r.h, c, 0, 0);
  }
  return from_geom(g);
}

static GLAYPAINT_Result rect_add(GSHGEOM_Path * path, double x, double y, double w, double h) {
  return from_geom(gshgeom_path_add_rect(path, x, y, w, h, 0, 0));
}

/** Intern `path` (which is destroyed) as a resource. */
static GLAYPAINT_Result intern(const GLAYPAINT_Surface * s, GSHGEOM_Path * path, const GSHSCENE_Resource ** res) {
  GSHSCENE_Result sr = gshscene_store_intern_path(s->store, path, res);
  gshgeom_path_destroy(path);
  return from_scene(sr);
}

static GLAYPAINT_Result clip_push(const GLAYPAINT_Surface * s, GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule) {
  const GSHSCENE_Resource * res = NULL;
  GSHGEOM_Map m = glaypaint__aff_map(s->map);
  GLAYPAINT_Result r;
  GSHSCENE_Result sr;
  if ((r = intern(s, path, &res)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = count(s)) != GLAYPAINT_OK) {
    gshscene_resource_release(res);
    return r;
  }
  sr = gshscene_list_clip_push(s->list, res, &m, rule, 0, 0.0);
  gshscene_resource_release(res);
  return from_scene(sr);
}

static GLAYPAINT_Result fill(const GLAYPAINT_Surface * s, GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule, const double rgba[4]) {
  const GSHSCENE_Resource * res = NULL;
  GSHGEOM_Map m = glaypaint__aff_map(s->map);
  GSHSCENE_Paint paint;
  GLAYPAINT_Result r;
  GSHSCENE_Result sr;
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_SOLID;
  memcpy(paint.rgba, rgba, sizeof paint.rgba);
  glaypaint__label_paint(s->painter, paint.rgba, &paint.space);
  if ((r = intern(s, path, &res)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = count(s)) != GLAYPAINT_OK) {
    gshscene_resource_release(res);
    return r;
  }
  sr = gshscene_list_fill(s->list, res, &m, rule, &paint, 0, 0.0);
  gshscene_resource_release(res);
  return from_scene(sr);
}

static GLAYPAINT_Result path_new(GSHGEOM_Path ** out) {
  return from_geom(gshgeom_path_create(NULL, NULL, 2, out));
}

/** The box shadow's blur as a filter: in the group's space, or, where the chain's map would blur unevenly there, in the box's own
    (`*skew`), in which the shadow is then drawn as a picture of its own. */
static GLAYPAINT_Result blur_filter_for(const GLAYPAINT_Surface * s, double sigma, const GSHSCENE_Resource ** out, bool * skew) {
  double kx, ky;
  *out = NULL;
  *skew = false;
  if (!(sigma > 0)) {
    return GLAYPAINT_OK;
  }
  if (!glaypaint__map_scales(&s->map, &kx, &ky)) {
    *skew = true;
    kx = ky = 1;
  }
  return glaypaint__blur_filter(s->store, sigma * kx, sigma * ky, out);
}

/** The edge of a shadow of `sh` cast by the border box `b`: outset by the spread and moved by the offset (a spread of a shaped box moves its edge, and its corners follow). */
static GLAYPAINT_RoundRect outer_shape(const GLAYPAINT_RoundRect * b, const GLAYPAINT_Shadow * sh) {
  GLAYPAINT_RoundRect o = *b;
  double sp = sh->spread;
  o.r.x = b->r.x - sp + sh->dx;
  o.r.y = b->r.y - sp + sh->dy;
  o.r.w = dmax(0, b->r.w + 2 * sp);
  o.r.h = dmax(0, b->r.h + 2 * sp);
  if (b->shaped) {
    for (int k = 0; k < 4; k++) {
      o.ax[k] = b->ax[k] + sh->dx;
      o.ay[k] = b->ay[k] + sh->dy;
    }
    return o;
  }
  for (int k = 0; k < 4; k++) {
    if (b->c[k].rx <= 0 || b->c[k].ry <= 0) {
      o.c[k].rx = o.c[k].ry = 0; /* a square corner stays square */
      continue;
    }
    {
      double coverage = 2 * dmin(b->r.w > 0 ? b->c[k].rx / b->r.w : 0, b->r.h > 0 ? b->c[k].ry / b->r.h : 0);
      o.c[k].rx = glaypaint__adjusted_radius(coverage, b->c[k].rx, sp);
      o.c[k].ry = glaypaint__adjusted_radius(coverage, b->c[k].ry, sp);
    }
  }
  return o;
}

/** The padding edge: the border edge taken in by the border widths (top, right, bottom, left), its radii by the same. */
static GLAYPAINT_RoundRect padding_edge(const GLAYPAINT_RoundRect * b, const double bw[4]) {
  GLAYPAINT_RoundRect i = *b;
  i.r.x += bw[GLAYPAINT_LEFT];
  i.r.y += bw[GLAYPAINT_TOP];
  i.r.w = dmax(0, b->r.w - bw[GLAYPAINT_LEFT] - bw[GLAYPAINT_RIGHT]);
  i.r.h = dmax(0, b->r.h - bw[GLAYPAINT_TOP] - bw[GLAYPAINT_BOTTOM]);
  if (b->shaped) {
    return i; /* a shaped box keeps the radii of the box it was cut from */
  }
  i.c[GLAYPAINT_TL].rx = dmax(0, b->c[GLAYPAINT_TL].rx - bw[GLAYPAINT_LEFT]);
  i.c[GLAYPAINT_TL].ry = dmax(0, b->c[GLAYPAINT_TL].ry - bw[GLAYPAINT_TOP]);
  i.c[GLAYPAINT_TR].rx = dmax(0, b->c[GLAYPAINT_TR].rx - bw[GLAYPAINT_RIGHT]);
  i.c[GLAYPAINT_TR].ry = dmax(0, b->c[GLAYPAINT_TR].ry - bw[GLAYPAINT_TOP]);
  i.c[GLAYPAINT_BR].rx = dmax(0, b->c[GLAYPAINT_BR].rx - bw[GLAYPAINT_RIGHT]);
  i.c[GLAYPAINT_BR].ry = dmax(0, b->c[GLAYPAINT_BR].ry - bw[GLAYPAINT_BOTTOM]);
  i.c[GLAYPAINT_BL].rx = dmax(0, b->c[GLAYPAINT_BL].rx - bw[GLAYPAINT_LEFT]);
  i.c[GLAYPAINT_BL].ry = dmax(0, b->c[GLAYPAINT_BL].ry - bw[GLAYPAINT_BOTTOM]);
  return i;
}

/** The edge an inner shadow leaves clear: the padding edge taken in by the spread and moved by the offset, its radii taken in by the spread. */
static GLAYPAINT_RoundRect inner_shape(const GLAYPAINT_RoundRect * pad, const GLAYPAINT_Shadow * sh) {
  GLAYPAINT_RoundRect o = *pad;
  double sp = sh->spread;
  o.r.x = pad->r.x + sp + sh->dx;
  o.r.y = pad->r.y + sp + sh->dy;
  o.r.w = dmax(0, pad->r.w - 2 * sp);
  o.r.h = dmax(0, pad->r.h - 2 * sp);
  if (pad->shaped) {
    for (int k = 0; k < 4; k++) {
      o.ax[k] = pad->ax[k] + sh->dx;
      o.ay[k] = pad->ay[k] + sh->dy;
    }
    return o;
  }
  for (int k = 0; k < 4; k++) {
    if (pad->c[k].rx <= 0 || pad->c[k].ry <= 0) {
      o.c[k].rx = o.c[k].ry = 0; /* a square corner stays square under a negative spread too, as in both browsers */
      continue;
    }
    o.c[k].rx = dmax(0, pad->c[k].rx - sp);
    o.c[k].ry = dmax(0, pad->c[k].ry - sp);
    if (o.c[k].rx <= 0 || o.c[k].ry <= 0) {
      o.c[k].rx = o.c[k].ry = 0;
    }
  }
  return o;
}

/** How far a blur of standard deviation `sigma` reaches, in whole pixels (the three-box rule's and the truncated Gaussian's reach are both within three). */
static double reach_of(double sigma) {
  return gmath_trunc(3.0 * sigma) + 2.0;
}

/** Fill `path` in the shadow's color: through a group that blurs it, when the shadow has a blur. */
static GLAYPAINT_Result cast(const GLAYPAINT_Surface * s, GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule, const GLAYPAINT_Shadow * sh,
    const GSHSCENE_Resource * filter, bool skew) {
  GLAYPAINT_Result r;
  if (!filter) {
    return fill(s, path, rule, sh->rgba);
  }
  if (skew) {
    GLAYPAINT_Surface own = *s;
    GLAYPAINT_FilterStep step = {filter, true, s->map};
    GSHSCENE_List * content = NULL;
    if (gshscene_list_create(NULL, NULL, s->store, &content) != GSHSCENE_OK) {
      gshgeom_path_destroy(path);
      return GLAYPAINT_ERR_OOM;
    }
    own.list = content;
    if ((r = fill(&own, path, rule, sh->rgba)) != GLAYPAINT_OK) {
      gshscene_list_destroy(content);
      return r;
    }
    return glaypaint__filtered_instance(s, content, &step);
  }
  if ((r = count(s)) != GLAYPAINT_OK || (r = glaypaint__filter_group_push(s->list, filter, NULL, false, 1.0, (unsigned)GSHSCENE_COMPOSITE_SRC_OVER)) != GLAYPAINT_OK) {
    gshgeom_path_destroy(path);
    return r;
  }
  if ((r = fill(s, path, rule, sh->rgba)) != GLAYPAINT_OK) {
    return r;
  }
  return from_scene(gshscene_list_group_pop(s->list));
}

static GLAYPAINT_Result draw_outer(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GLAYPAINT_Shadow * sh) {
  GLAYPAINT_RoundRect shape = outer_shape(&g->border, sh);
  const GSHSCENE_Resource * filter = NULL;
  GSHGEOM_Path * path = NULL;
  double reach = reach_of(sh->blur / 2), x0, y0, x1, y1;
  GLAYPAINT_Result r;
  bool skew;
  if (!(shape.r.w > 0 && shape.r.h > 0)) {
    return GLAYPAINT_OK; /* a shadow of no area casts nothing */
  }
  if ((r = blur_filter_for(s, sh->blur / 2, &filter, &skew)) != GLAYPAINT_OK) {
    return r;
  }
  /* The shadow is not seen under the border box: a ring clip, the rectangle that holds the shadow and its blur with the border box
     cut out of it by the even-odd rule. */
  x0 = dmin(shape.r.x, g->border.r.x) - reach;
  y0 = dmin(shape.r.y, g->border.r.y) - reach;
  x1 = dmax(shape.r.x + shape.r.w, g->border.r.x + g->border.r.w) + reach;
  y1 = dmax(shape.r.y + shape.r.h, g->border.r.y + g->border.r.h) + reach;
  if ((r = path_new(&path)) != GLAYPAINT_OK) {
    goto done;
  }
  if ((r = rect_add(path, x0, y0, x1 - x0, y1 - y0)) != GLAYPAINT_OK || (r = rr_add(path, &g->border)) != GLAYPAINT_OK) {
    gshgeom_path_destroy(path);
    goto done;
  }
  if ((r = clip_push(s, path, GSHGEOM_FILL_EVEN_ODD)) != GLAYPAINT_OK) {
    goto done;
  }
  if ((r = path_new(&path)) != GLAYPAINT_OK) {
    goto popped;
  }
  if ((r = rr_add(path, &shape)) != GLAYPAINT_OK) {
    gshgeom_path_destroy(path);
    goto popped;
  }
  r = cast(s, path, GSHGEOM_FILL_NONZERO, sh, filter, skew);
popped:
  {
    GLAYPAINT_Result q = from_scene(gshscene_list_clip_pop(s->list));
    if (r == GLAYPAINT_OK) {
      r = q;
    }
  }
done:
  gshscene_resource_release(filter);
  return r;
}

static GLAYPAINT_Result draw_inner(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GLAYPAINT_Shadow * sh) {
  GLAYPAINT_RoundRect pad = padding_edge(&g->border, g->bw), hole = inner_shape(&pad, sh);
  const GSHSCENE_Resource * filter = NULL;
  GSHGEOM_Path * path = NULL;
  double reach = reach_of(sh->blur / 2) + dmax(dabs(sh->dx), dabs(sh->dy)) + dabs(sh->spread), x0, y0, x1, y1;
  GLAYPAINT_Result r;
  bool skew;
  if (!(pad.r.w > 0 && pad.r.h > 0)) {
    return GLAYPAINT_OK; /* no padding box to cast onto */
  }
  if ((r = blur_filter_for(s, sh->blur / 2, &filter, &skew)) != GLAYPAINT_OK) {
    return r;
  }
  /* The shadow is seen inside the padding edge only. */
  if ((r = path_new(&path)) != GLAYPAINT_OK) {
    goto done;
  }
  if ((r = rr_add(path, &pad)) != GLAYPAINT_OK) {
    gshgeom_path_destroy(path);
    goto done;
  }
  if ((r = clip_push(s, path, GSHGEOM_FILL_NONZERO)) != GLAYPAINT_OK) {
    goto done;
  }
  /* What casts it is everything outside the shadow's shape: a rectangle far enough out to hold the blur of the clipped part, with the
     shape cut out of it by the even-odd rule (a shape of no area leaves the rectangle whole). */
  x0 = pad.r.x - reach;
  y0 = pad.r.y - reach;
  x1 = pad.r.x + pad.r.w + reach;
  y1 = pad.r.y + pad.r.h + reach;
  if ((r = path_new(&path)) != GLAYPAINT_OK) {
    goto popped;
  }
  if ((r = rect_add(path, x0, y0, x1 - x0, y1 - y0)) != GLAYPAINT_OK ||
      (hole.r.w > 0 && hole.r.h > 0 && (r = rr_add(path, &hole)) != GLAYPAINT_OK)) {
    gshgeom_path_destroy(path);
    goto popped;
  }
  r = cast(s, path, GSHGEOM_FILL_EVEN_ODD, sh, filter, skew);
popped:
  {
    GLAYPAINT_Result q = from_scene(gshscene_list_clip_pop(s->list));
    if (r == GLAYPAINT_OK) {
      r = q;
    }
  }
done:
  gshscene_resource_release(filter);
  return r;
}

GLAYPAINT_Result glaypaint__box_shadows_draw(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, bool inset) {
  GLAYPAINT_Shadow * list = NULL;
  GLAYPAINT_BoxGeometry whole;
  bool clipped = false;
  size_t n = 0;
  GLAYPAINT_Result r;
  if ((r = glaypaint__shadows_read(s->painter, g->style, g->zoom, false, s->report, NULL, NULL, &list, &n)) != GLAYPAINT_OK || !n) {
    return r;
  }
  if (g->sliced) {
    /* The shadows of a box broken over lines under `slice` are the unbroken box's, cut at each break (CSS Break 4, "Fragmented
       Borders and Backgrounds"): nothing is cut on a side that is not a break. */
    double x0 = g->cut[GLAYPAINT_LEFT] ? g->border.r.x : -1e6, y0 = g->cut[GLAYPAINT_TOP] ? g->border.r.y : -1e6;
    double x1 = g->cut[GLAYPAINT_RIGHT] ? g->border.r.x + g->border.r.w : 1e6, y1 = g->cut[GLAYPAINT_BOTTOM] ? g->border.r.y + g->border.r.h : 1e6;
    GSHGEOM_Path * path = NULL;
    whole = *g;
    whole.border = g->whole_border;
    memcpy(whole.bw, g->bw_full, sizeof whole.bw);
    g = &whole;
    if ((r = path_new(&path)) == GLAYPAINT_OK) {
      if ((r = rect_add(path, x0, y0, x1 - x0, y1 - y0)) != GLAYPAINT_OK) {
        gshgeom_path_destroy(path);
      }
      else {
        r = clip_push(s, path, GSHGEOM_FILL_NONZERO);
        clipped = r == GLAYPAINT_OK;
      }
    }
  }
  for (size_t i = n; i-- > 0 && r == GLAYPAINT_OK;) {
    if (list[i].inset != inset) {
      continue;
    }
    r = inset ? draw_inner(s, g, &list[i]) : draw_outer(s, g, &list[i]);
  }
  if (clipped) {
    GLAYPAINT_Result q = from_scene(gshscene_list_clip_pop(s->list));
    r = r != GLAYPAINT_OK ? r : q;
  }
  glaypaint__shadows_free(s->painter, list);
  return r;
}
