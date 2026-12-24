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
 * Basic shapes and `clip-path` (CSS Shapes 1, "Supported Shapes" and "The shape() Function"; CSS Masking 1, "Clipping Shape"
 * and Appendix A). A shape function is read from its computed value, flattened to the tokens markup leaves, into a path in the
 * reference box's own space; the shape of a box edge is the edge's rounded rectangle. See documentation/design.md, section 18.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "clipmath.h"
#include "clippath.h"

#include "effects.h"

#include <ghoti.io/shape-geometry/arc.h>
#include <ghoti.io/shape-geometry/map.h>
#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-geometry/shapes.h>

#include <string.h>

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

/* ---------------------------------------------------------------------------------------------------------------- */
/* Tokens                                                                                                             */
/* ---------------------------------------------------------------------------------------------------------------- */

typedef struct Env {
  const GLAYPAINT_Painter * painter;
  double zoom;
  GLAYPAINT_Rect ref;
  const GLAYPAINT_Tok * t;
  size_t n, at;
  bool bad;   ///< The value is not one the grammar allows (it cannot be, after markup, but a reader is not to trust it).
} Env;

static bool is_word(const GLAYPAINT_Tok * t, const char * w) {
  return t->v && glaypaint__tok_is(t, w);
}

static bool is_slash(const GLAYPAINT_Tok * t) {
  return t->v && t->v->kind == GMARK_CSS_VAL_TOKEN && t->v->text.length == 1 && t->v->text.data && t->v->text.data[0] == '/';
}

static bool next_is(Env * e, const char * w) {
  return e->at < e->n && is_word(&e->t[e->at], w);
}

static bool eat(Env * e, const char * w) {
  if (next_is(e, w)) {
    e->at++;
    return true;
  }
  return false;
}

static bool eat_comma(Env * e) {
  if (e->at < e->n && e->t[e->at].comma) {
    e->at++;
    return true;
  }
  return false;
}

/** A length-percentage at the cursor, in device pixels, a percentage of `basis`. */
static bool read_lp(Env * e, double basis, double * out) {
  if (e->at >= e->n || !e->t[e->at].v || e->t[e->at].comma) {
    return false;
  }
  if (!glaypaint__read_length(e->t[e->at].v, e->zoom, basis, out)) {
    return false;
  }
  e->at++;
  return true;
}

/** Whether the token at the cursor is a length-percentage (a number, a dimension or a calculation). */
static bool next_is_lp(const Env * e) {
  const GMARK_CSS_Value * v;
  if (e->at >= e->n || !(v = e->t[e->at].v)) {
    return false;
  }
  return v->kind == GMARK_CSS_VAL_ZERO || v->kind == GMARK_CSS_VAL_DIMENSION || v->kind == GMARK_CSS_VAL_PERCENTAGE ||
      (v->kind == GMARK_CSS_VAL_FUNCTION && v->math);
}

/** A `<position>` at the cursor as a point of the reference box, in the space the path is made in. */
static bool read_pos(Env * e, double * x, double * y) {
  const double basis[2] = {e->ref.w, e->ref.h};
  GLAYPAINT_Axis a[2];
  size_t at = e->at, end = at;
  while (end < e->n && !e->t[end].comma && e->t[end].v && !is_slash(&e->t[end]) && !is_word(&e->t[end], "with") &&
      !is_word(&e->t[end], "of") && !is_word(&e->t[end], "cw") && !is_word(&e->t[end], "ccw") && !is_word(&e->t[end], "large") &&
      !is_word(&e->t[end], "small") && !is_word(&e->t[end], "rotate") && !is_word(&e->t[end], "from")) {
    end++;
  }
  /* A position is at most four tokens; what follows is another part of the command. */
  if (end - at > 4) {
    end = at + 4;
  }
  if (!glaypaint__read_position(e->t, end, &at, e->zoom, basis, a)) {
    return false;
  }
  *x = e->ref.x + a[0].pct * e->ref.w + a[0].len;
  *y = e->ref.y + a[1].pct * e->ref.h + a[1].len;
  e->at = at;
  return true;
}


/* ---------------------------------------------------------------------------------------------------------------- */
/* inset(), circle(), ellipse()                                                                                       */
/* ---------------------------------------------------------------------------------------------------------------- */

/** Up to four length-percentages at the cursor, as the values themselves (the side each is of is known after they are expanded). */
static size_t collect_lp(Env * e, const GMARK_CSS_Value ** out) {
  size_t n = 0;
  while (n < 4 && next_is_lp(e)) {
    out[n++] = e->t[e->at++].v;
  }
  return n;
}

/** The four corner values of a list of one to four, in the order top-left, top-right, bottom-right, bottom-left (as `margin` expands). */
static void expand_four(const GMARK_CSS_Value * const * in, size_t n, const GMARK_CSS_Value ** out) {
  static const int pick[5][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
  for (int k = 0; k < 4; k++) {
    out[k] = in[pick[n][k]];
  }
}

/** The overlap factor of CSS Backgrounds 3, 5.5, applied. */
static void scale_corners(double w, double h, GSHGEOM_Corner c[4]) {
  double f = 1;
  if (c[0].rx + c[1].rx > 0) f = dmin(f, w / (c[0].rx + c[1].rx));
  if (c[3].rx + c[2].rx > 0) f = dmin(f, w / (c[3].rx + c[2].rx));
  if (c[0].ry + c[3].ry > 0) f = dmin(f, h / (c[0].ry + c[3].ry));
  if (c[1].ry + c[2].ry > 0) f = dmin(f, h / (c[1].ry + c[2].ry));
  for (int k = 0; k < 4; k++) {
    if (f < 1) {
      c[k].rx *= f;
      c[k].ry *= f;
    }
    if (c[k].rx <= 0 || c[k].ry <= 0) {
      c[k].rx = c[k].ry = 0;
    }
  }
}

/** `round <'border-radius'>` at the cursor: the corners, each radius a percentage of the side it lies along, of `w` by `h`. */
static bool read_radii(Env * e, double w, double h, GSHGEOM_Corner c[4]) {
  const GMARK_CSS_Value * hv[4], * vv[4], * hx[4], * vx[4];
  size_t hn = collect_lp(e, hv), vn = 0;
  double px;
  if (!hn) {
    return false;
  }
  if (e->at < e->n && is_slash(&e->t[e->at])) {
    e->at++;
    if (!(vn = collect_lp(e, vv))) {
      return false;
    }
  }
  expand_four(hv, hn, hx);
  expand_four(vn ? vv : hv, vn ? vn : hn, vx);
  for (int k = 0; k < 4; k++) {
    if (!glaypaint__read_length(hx[k], e->zoom, w, &px)) {
      return false;
    }
    c[k].rx = dmax(0, px);
    if (!glaypaint__read_length(vx[k], e->zoom, h, &px)) {
      return false;
    }
    c[k].ry = dmax(0, px);
  }
  return true;
}

static GLAYPAINT_Result shape_inset(Env * e, GSHGEOM_Path * path, bool * empty) {
  const GMARK_CSS_Value * iv[4], * sv[4];
  size_t n = collect_lp(e, iv);
  double in[4], x0, y0, x1, y1, px;
  GSHGEOM_Corner c[4];
  const double w = e->ref.w, h = e->ref.h;
  bool round = false;
  memset(c, 0, sizeof c);
  if (!n) {
    e->bad = true;
    return GLAYPAINT_OK;
  }
  /* top, right, bottom, left, as `margin`; a side's percentage is of the height for the top and bottom and of the width for the others. */
  {
    static const int pick[5][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
    (void)sv;
    for (int k = 0; k < 4; k++) {
      if (!glaypaint__read_length(iv[pick[n][k]], e->zoom, (k % 2 == 0) ? h : w, &px)) {
        e->bad = true;
        return GLAYPAINT_OK;
      }
      in[k] = px;
    }
  }
  if (eat(e, "round")) {
    round = true;
    if (!read_radii(e, w, h, c)) {
      e->bad = true;
      return GLAYPAINT_OK;
    }
  }
  /* Insets that add up to more than the side are reduced in proportion to the side (CSS Shapes 1, inset()). */
  if (in[0] + in[2] > h && in[0] + in[2] > 0) {
    double f = h / (in[0] + in[2]);
    in[0] *= f;
    in[2] *= f;
  }
  if (in[1] + in[3] > w && in[1] + in[3] > 0) {
    double f = w / (in[1] + in[3]);
    in[1] *= f;
    in[3] *= f;
  }
  x0 = e->ref.x + in[3];
  y0 = e->ref.y + in[0];
  x1 = e->ref.x + w - in[1];
  y1 = e->ref.y + h - in[2];
  if (!(x1 > x0 && y1 > y0)) {
    *empty = true;
    return GLAYPAINT_OK;
  }
  if (round) {
    scale_corners(x1 - x0, y1 - y0, c);
    if (c[0].rx || c[1].rx || c[2].rx || c[3].rx) {
      if (gshgeom_rounded_rect_check(x1 - x0, y1 - y0, c) != GSHGEOM_OK) {
        scale_corners(x1 - x0, y1 - y0, c);
        for (int k = 0; k < 4; k++) {
          c[k].rx *= 1.0 - 9.094947017729282e-13;
          c[k].ry *= 1.0 - 9.094947017729282e-13;
        }
      }
      return from_geom(gshgeom_path_add_rounded_rect(path, x0, y0, x1 - x0, y1 - y0, c, 0, 0));
    }
  }
  return from_geom(gshgeom_path_add_rect(path, x0, y0, x1 - x0, y1 - y0, 0, 0));
}

/** The radius of a `circle()` or `ellipse()`, from the center and the sides of the reference box. */
static bool read_radial(Env * e, double cx, double cy, bool ellipse, double * rx, double * ry) {
  const double l = dabs(cx - e->ref.x), r = dabs(e->ref.x + e->ref.w - cx), t = dabs(cy - e->ref.y), b = dabs(e->ref.y + e->ref.h - cy);
  const double w = e->ref.w, h = e->ref.h;
  /* A percentage radius of a circle is of the direction-agnostic size, sqrt(w * w + h * h) / sqrt(2) (CSS Shapes 1, circle()). */
  const double diag = glaypaint__sqrt((w * w + h * h) / 2);
  double v[2] = {0, 0};
  bool kw[2] = {false, false}, far[2] = {false, false}, corner[2] = {false, false};
  size_t n = 0, want = ellipse ? 2 : 1;
  while (n < want) {
    if (eat(e, "closest-side")) {
      kw[n] = true;
    }
    else if (eat(e, "farthest-side")) {
      kw[n] = far[n] = true;
    }
    else if (eat(e, "closest-corner")) {
      kw[n] = corner[n] = true;
    }
    else if (eat(e, "farthest-corner")) {
      kw[n] = far[n] = corner[n] = true;
    }
    else if (next_is_lp(e) && read_lp(e, ellipse ? (n == 0 ? w : h) : diag, &v[n])) {
      /* a length-percentage */
    }
    else {
      break;
    }
    n++;
  }
  if (n == 0) {
    kw[0] = kw[1] = true; /* omitted: closest-side */
  }
  else if (n != want) {
    return false;
  }
  if (ellipse) {
    *rx = kw[0] ? (far[0] ? dmax(l, r) : dmin(l, r)) : v[0];
    *ry = kw[1] ? (far[1] ? dmax(t, b) : dmin(t, b)) : v[1];
  }
  else {
    *rx = *ry = kw[0] ? (far[0] ? dmax(dmax(l, r), dmax(t, b)) : dmin(dmin(l, r), dmin(t, b))) : v[0];
  }
  /* A corner keyword is the distance to that corner, for an ellipse on either axis (as both pinned browsers have it). */
  for (int k = 0; k < 2; k++) {
    if (kw[k] && corner[k]) {
      const double dx = far[k] ? dmax(l, r) : dmin(l, r), dy = far[k] ? dmax(t, b) : dmin(t, b);
      const double to = glaypaint__sqrt(dx * dx + dy * dy);
      if (k == 0) {
        *rx = to;
        if (!ellipse) {
          *ry = to;
        }
      }
      else {
        *ry = to;
      }
    }
  }
  return true;
}

static GLAYPAINT_Result shape_radial(Env * e, GSHGEOM_Path * path, bool ellipse, bool * empty) {
  double cx = e->ref.x + e->ref.w / 2, cy = e->ref.y + e->ref.h / 2, rx = 0, ry = 0;
  Env at = *e;
  /* The keywords of the radius measure from the center, which comes after the radius: read the center first. */
  while (at.at < at.n && !is_word(&at.t[at.at], "at")) {
    at.at++;
  }
  if (at.at < at.n) {
    at.at++;
    if (!read_pos(&at, &cx, &cy)) {
      e->bad = true;
      return GLAYPAINT_OK;
    }
  }
  if (!read_radial(e, cx, cy, ellipse, &rx, &ry) || rx < 0 || ry < 0) {
    e->bad = true;
    return GLAYPAINT_OK;
  }
  if (!(rx > 0 && ry > 0)) {
    *empty = true;
    return GLAYPAINT_OK;
  }
  return from_geom(gshgeom_path_add_ellipse(path, cx, cy, rx, ry, 0, 0));
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* polygon()                                                                                                          */
/* ---------------------------------------------------------------------------------------------------------------- */

typedef struct Pt {
  double x, y;
} Pt;

static GSHGEOM_Point gp(double x, double y) {
  GSHGEOM_Point p;
  p.x = x;
  p.y = y;
  return p;
}

/**
 * The closed polygon of `p` (`n` at least one vertex), each vertex rounded by a circle of radius `r` tangent to both of its sides
 * (CSS Shapes 1, polygon()): the circle is never larger than tan(angle / 2) times half of the shorter side, and a vertex whose
 * sides are in line, or fold back, has no rounding.
 */
static GLAYPAINT_Result polygon_path(const GLAYPAINT_Painter * painter, GSHGEOM_Path * path, const Pt * p, size_t n, double r) {
  GSHGEOM_Result g = GSHGEOM_OK;
  Pt * tan_in = NULL, * tan_out;
  double * rad = NULL;
  if (!(r > 0) || n < 3) {
    g = gshgeom_path_move_to(path, gp(p[0].x, p[0].y));
    for (size_t i = 1; g == GSHGEOM_OK && i < n; i++) {
      g = gshgeom_path_line_to(path, gp(p[i].x, p[i].y));
    }
    return from_geom(g == GSHGEOM_OK ? gshgeom_path_close(path) : g);
  }
  tan_in = painter->allocator.calloc_fn(painter->allocator.ctx, n * 2, sizeof *tan_in);
  rad = painter->allocator.calloc_fn(painter->allocator.ctx, n, sizeof *rad);
  if (!tan_in || !rad) {
    painter->allocator.free_fn(painter->allocator.ctx, tan_in);
    painter->allocator.free_fn(painter->allocator.ctx, rad);
    return GLAYPAINT_ERR_OOM;
  }
  tan_out = tan_in + n;
  for (size_t i = 0; i < n; i++) {
    const Pt v = p[i], a = p[(i + n - 1) % n], b = p[(i + 1) % n];
    double ux = a.x - v.x, uy = a.y - v.y, wx = b.x - v.x, wy = b.y - v.y;
    const double lu = glaypaint__sqrt(ux * ux + uy * uy), lw = glaypaint__sqrt(wx * wx + wy * wy);
    tan_in[i] = tan_out[i] = v;
    rad[i] = 0;
    if (!(lu > 0) || !(lw > 0)) {
      continue;
    }
    ux /= lu;
    uy /= lu;
    wx /= lw;
    wy /= lw;
    {
      const double c = ux * wx + uy * wy;
      double t, d;
      if (c <= -1.0 + 1e-12 || c >= 1.0 - 1e-12) {
        continue;
      }
      t = glaypaint__sqrt((1 - c) / (1 + c)); /* tan(angle / 2) */
      rad[i] = dmin(r, t * dmin(lu, lw) / 2);
      d = rad[i] / t;
      tan_in[i].x = v.x + ux * d;
      tan_in[i].y = v.y + uy * d;
      tan_out[i].x = v.x + wx * d;
      tan_out[i].y = v.y + wy * d;
    }
  }
  g = gshgeom_path_move_to(path, gp(tan_out[0].x, tan_out[0].y));
  for (size_t k = 1; g == GSHGEOM_OK && k <= n; k++) {
    const size_t i = k % n;
    const Pt a = p[(i + n - 1) % n], v = p[i], b = p[(i + 1) % n];
    const double cross = (v.x - a.x) * (b.y - v.y) - (v.y - a.y) * (b.x - v.x);
    g = gshgeom_path_line_to(path, gp(tan_in[i].x, tan_in[i].y));
    if (g == GSHGEOM_OK && rad[i] > 0) {
      /* In y-down space a positive cross product turns clockwise, which is the positive sweep of an arc. */
      g = gshgeom_path_arc_endpoint_to(path, gp(tan_out[i].x, tan_out[i].y), rad[i], rad[i], 0, GSHGEOM_ANGLE_DEGREES, 0, cross > 0 ? 1 : 0, NULL);
    }
  }
  if (g == GSHGEOM_OK) {
    g = gshgeom_path_close(path);
  }
  painter->allocator.free_fn(painter->allocator.ctx, tan_in);
  painter->allocator.free_fn(painter->allocator.ctx, rad);
  return from_geom(g);
}

static GLAYPAINT_Result shape_polygon(Env * e, GSHGEOM_Path * path, GSHGEOM_Fill_Rule * rule) {
  Pt * pts = NULL;
  size_t n = 0, cap = 0;
  double round_r = 0;
  GLAYPAINT_Result res = GLAYPAINT_OK;
  const GLAYPAINT_Painter * painter = e->painter;
  bool option = false;
  if (eat(e, "evenodd")) {
    *rule = GSHGEOM_FILL_EVEN_ODD;
    option = true;
  }
  else if (eat(e, "nonzero")) {
    option = true;
  }
  if (eat(e, "round")) {
    option = true;
    if (!read_lp(e, 0, &round_r)) {
      e->bad = true;
      return GLAYPAINT_OK;
    }
  }
  if (option && !eat_comma(e)) {
    e->bad = true;
    return GLAYPAINT_OK;
  }
  for (;;) {
    double x, y;
    if (!read_lp(e, e->ref.w, &x) || !read_lp(e, e->ref.h, &y)) {
      e->bad = true;
      break;
    }
    if (n == cap) {
      size_t nc = cap ? cap * 2 : 16;
      Pt * q = painter->allocator.realloc_fn(painter->allocator.ctx, pts, nc * sizeof *q);
      if (!q) {
        res = GLAYPAINT_ERR_OOM;
        break;
      }
      pts = q;
      cap = nc;
    }
    pts[n].x = e->ref.x + x;
    pts[n].y = e->ref.y + y;
    n++;
    if (!eat_comma(e)) {
      break;
    }
  }
  if (res == GLAYPAINT_OK && !e->bad && n > 0 && e->at == e->n) {
    res = polygon_path(painter, path, pts, n, round_r);
  }
  else if (res == GLAYPAINT_OK) {
    e->bad = true;
  }
  painter->allocator.free_fn(painter->allocator.ctx, pts);
  return res;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* A path under construction, and path()'s data                                                                       */
/* ---------------------------------------------------------------------------------------------------------------- */

enum { LAST_NONE, LAST_CUBIC, LAST_QUAD };

typedef struct PB {
  GSHGEOM_Path * path;
  double cx, cy, sx, sy; ///< The current point and the start of the subpath.
  double lx, ly;         ///< The last control point of a curve, for what follows it.
  int last;
  bool open;             ///< A subpath is open (a close ends it; the next drawing command starts a new one at its start).
  bool drew;             ///< Something other than a move was added.
  GSHGEOM_Result g;
} PB;

static void pb_start(PB * b) {
  if (!b->open && b->g == GSHGEOM_OK) {
    b->g = gshgeom_path_move_to(b->path, gp(b->cx, b->cy));
    b->sx = b->cx;
    b->sy = b->cy;
    b->open = true;
  }
}

static void pb_move(PB * b, double x, double y) {
  if (b->g == GSHGEOM_OK) {
    b->g = gshgeom_path_move_to(b->path, gp(x, y));
  }
  b->cx = b->sx = x;
  b->cy = b->sy = y;
  b->open = true;
  b->last = LAST_NONE;
}

static void pb_line(PB * b, double x, double y) {
  pb_start(b);
  if (b->g == GSHGEOM_OK) {
    b->g = gshgeom_path_line_to(b->path, gp(x, y));
  }
  b->cx = x;
  b->cy = y;
  b->drew = true;
  b->last = LAST_NONE;
}

static void pb_cubic(PB * b, double x1, double y1, double x2, double y2, double x, double y) {
  pb_start(b);
  if (b->g == GSHGEOM_OK) {
    b->g = gshgeom_path_cubic_to(b->path, gp(x1, y1), gp(x2, y2), gp(x, y));
  }
  b->cx = x;
  b->cy = y;
  b->lx = x2;
  b->ly = y2;
  b->drew = true;
  b->last = LAST_CUBIC;
}

static void pb_quad(PB * b, double x1, double y1, double x, double y) {
  pb_start(b);
  if (b->g == GSHGEOM_OK) {
    b->g = gshgeom_path_quadratic_to(b->path, gp(x1, y1), gp(x, y));
  }
  b->cx = x;
  b->cy = y;
  b->lx = x1;
  b->ly = y1;
  b->drew = true;
  b->last = LAST_QUAD;
}

static void pb_arc(PB * b, double x, double y, double rx, double ry, double phi, int large, int sweep) {
  pb_start(b);
  if (b->g == GSHGEOM_OK) {
    b->g = gshgeom_path_arc_endpoint_to(b->path, gp(x, y), dabs(rx), dabs(ry), phi, GSHGEOM_ANGLE_DEGREES, large, sweep, NULL);
  }
  b->cx = x;
  b->cy = y;
  b->drew = true;
  b->last = LAST_NONE;
}

static void pb_close(PB * b) {
  if (b->open && b->g == GSHGEOM_OK) {
    b->g = gshgeom_path_close(b->path);
  }
  b->cx = b->sx;
  b->cy = b->sy;
  b->open = false;
  b->drew = true;
  b->last = LAST_NONE;
}

typedef struct PD {
  const char * s;
  size_t i, n;
} PD;

static void pd_skip(PD * d) {
  while (d->i < d->n && (d->s[d->i] == ' ' || d->s[d->i] == '\t' || d->s[d->i] == '\n' || d->s[d->i] == '\r' || d->s[d->i] == '\f')) {
    d->i++;
  }
}

/** Skip white space and at most one comma. */
static void pd_sep(PD * d) {
  pd_skip(d);
  if (d->i < d->n && d->s[d->i] == ',') {
    d->i++;
    pd_skip(d);
  }
}

/** An SVG number (SVG 1.1, 8.3.9): the locale has no say, and nothing but the grammar's own forms are numbers. */
static bool pd_number(PD * d, double * out) {
  double mant = 0, scale = 1;
  int exp10 = 0, digits = 0, frac = 0;
  bool neg = false, point = false;
  size_t i = d->i;
  if (i < d->n && (d->s[i] == '+' || d->s[i] == '-')) {
    neg = d->s[i] == '-';
    i++;
  }
  while (i < d->n && ((d->s[i] >= '0' && d->s[i] <= '9') || (d->s[i] == '.' && !point))) {
    if (d->s[i] == '.') {
      point = true;
    }
    else {
      mant = mant * 10 + (d->s[i] - '0');
      digits++;
      if (point) {
        frac++;
      }
    }
    i++;
  }
  if (!digits) {
    return false;
  }
  if (i < d->n && (d->s[i] == 'e' || d->s[i] == 'E')) {
    size_t j = i + 1;
    bool eneg = false;
    int ev = 0, ed = 0;
    if (j < d->n && (d->s[j] == '+' || d->s[j] == '-')) {
      eneg = d->s[j] == '-';
      j++;
    }
    while (j < d->n && d->s[j] >= '0' && d->s[j] <= '9') {
      ev = ev < 10000 ? ev * 10 + (d->s[j] - '0') : ev;
      ed++;
      j++;
    }
    if (ed) {
      exp10 = eneg ? -ev : ev;
      i = j;
    }
  }
  exp10 -= frac;
  if (exp10 > 400 || exp10 < -400) {
    return false;
  }
  for (int k = 0; k < (exp10 < 0 ? -exp10 : exp10); k++) {
    scale *= 10;
  }
  mant = exp10 < 0 ? mant / scale : mant * scale;
  *out = neg ? -mant : mant;
  d->i = i;
  return true;
}

static bool pd_flag(PD * d, int * out) {
  if (d->i < d->n && (d->s[d->i] == '0' || d->s[d->i] == '1')) {
    *out = d->s[d->i++] - '0';
    return true;
  }
  return false;
}

/** The data of `path()` (SVG 1.1, 8.3): false when it is not path data, or defines no segment. `k` is CSS px to device px. */
static bool path_data(const char * s, size_t n, double ox, double oy, double k, PB * b) {
  PD d = {s, 0, n};
  char cmd = 0;
  bool first = true;
  pd_skip(&d);
  while (d.i < d.n) {
    char c = d.s[d.i];
    bool rel;
    double v[7];
    int cnt = 0, flags[2] = {0, 0};
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
      cmd = c;
      d.i++;
    }
    else if (!cmd || cmd == 'z' || cmd == 'Z') {
      return false;
    }
    else if (cmd == 'm') {
      cmd = 'l';
    }
    else if (cmd == 'M') {
      cmd = 'L';
    }
    if (first && cmd != 'M' && cmd != 'm') {
      return false;
    }
    rel = cmd >= 'a';
    switch (cmd | 0x20) {
      case 'm': case 'l': case 't': cnt = 2; break;
      case 'h': case 'v': cnt = 1; break;
      case 'c': cnt = 6; break;
      case 's': case 'q': cnt = 4; break;
      case 'a': cnt = 7; break;
      case 'z': cnt = 0; break;
      default: return false;
    }
    pd_skip(&d);
    for (int i = 0; i < cnt; i++) {
      if ((cmd | 0x20) == 'a' && (i == 3 || i == 4)) {
        if (!pd_flag(&d, &flags[i - 3])) {
          return false;
        }
        v[i] = 0;
      }
      else if (!pd_number(&d, &v[i])) {
        return false;
      }
      pd_sep(&d);
    }
    {
      const double bx = rel ? b->cx : ox, by = rel ? b->cy : oy; /* relative: from the current point; absolute: from the box */
      switch (cmd | 0x20) {
        case 'm': pb_move(b, bx + v[0] * k, by + v[1] * k); break;
        case 'l': pb_line(b, bx + v[0] * k, by + v[1] * k); break;
        case 'h': pb_line(b, bx + v[0] * k, b->cy); break;
        case 'v': pb_line(b, b->cx, by + v[0] * k); break;
        case 'c': pb_cubic(b, bx + v[0] * k, by + v[1] * k, bx + v[2] * k, by + v[3] * k, bx + v[4] * k, by + v[5] * k); break;
        case 's': {
          double x1 = b->last == LAST_CUBIC ? 2 * b->cx - b->lx : b->cx, y1 = b->last == LAST_CUBIC ? 2 * b->cy - b->ly : b->cy;
          pb_cubic(b, x1, y1, bx + v[0] * k, by + v[1] * k, bx + v[2] * k, by + v[3] * k);
          break;
        }
        case 'q': pb_quad(b, bx + v[0] * k, by + v[1] * k, bx + v[2] * k, by + v[3] * k); break;
        case 't': {
          double x1 = b->last == LAST_QUAD ? 2 * b->cx - b->lx : b->cx, y1 = b->last == LAST_QUAD ? 2 * b->cy - b->ly : b->cy;
          pb_quad(b, x1, y1, bx + v[0] * k, by + v[1] * k);
          break;
        }
        case 'a': pb_arc(b, bx + v[5] * k, by + v[6] * k, v[0] * k, v[1] * k, v[2], flags[0], flags[1]); break;
        default: pb_close(b); break;
      }
    }
    first = false;
    pd_skip(&d);
  }
  return !first && b->drew;
}

static GLAYPAINT_Result shape_path(Env * e, GSHGEOM_Path * path, GSHGEOM_Fill_Rule * rule) {
  PB b;
  const GMARK_CSS_Value * str;
  memset(&b, 0, sizeof b);
  b.path = path;
  b.g = GSHGEOM_OK;
  b.cx = e->ref.x;
  b.cy = e->ref.y;
  if (eat(e, "evenodd")) {
    *rule = GSHGEOM_FILL_EVEN_ODD;
    eat_comma(e);
  }
  else if (eat(e, "nonzero")) {
    eat_comma(e);
  }
  if (e->at >= e->n || !(str = e->t[e->at].v) || str->kind != GMARK_CSS_VAL_STRING || !str->text.data) {
    e->bad = true;
    return GLAYPAINT_OK;
  }
  if (!path_data(str->text.data, str->text.length, e->ref.x, e->ref.y, e->zoom, &b)) {
    e->bad = true; /* not path data, or no segment: the whole function is invalid (CSS Shapes 1, path()) */
    return GLAYPAINT_OK;
  }
  if (b.g == GSHGEOM_OK && b.open) {
    b.g = gshgeom_path_close(path); /* a closed loop is needed: the path is closed if it is not (CSS Shapes 1, path()) */
  }
  return from_geom(b.g);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* shape()                                                                                                            */
/* ---------------------------------------------------------------------------------------------------------------- */

/** `<coordinate-pair>` at the cursor: a percentage is of the width for the first and of the height for the second. */
static bool read_pair(Env * e, double * x, double * y) {
  return next_is_lp(e) && read_lp(e, e->ref.w, x) && next_is_lp(e) && read_lp(e, e->ref.h, y);
}

/** The end of the part of a command that a position or a control point may take. */
static size_t window_end(const Env * e) {
  size_t end = e->at;
  while (end < e->n && !e->t[end].comma && !is_slash(&e->t[end])) {
    end++;
  }
  return end;
}

/** `<command-end-point>`: `to <position>` or `by <coordinate-pair>`, to an absolute point. */
static bool read_end(Env * e, const PB * b, double * x, double * y) {
  if (eat(e, "to")) {
    return read_pos(e, x, y);
  }
  if (eat(e, "by")) {
    double dx, dy;
    if (!read_pair(e, &dx, &dy)) {
      return false;
    }
    *x = b->cx + dx;
    *y = b->cy + dy;
    return true;
  }
  return false;
}

/** A control point: a `<position>` after `to`, or a coordinate pair with `from start|end|origin` (else from the start). */
static bool read_ctl(Env * e, bool absolute_ok, double sx, double sy, double ex, double ey, double * x, double * y) {
  const size_t wend = window_end(e);
  bool from = false;
  for (size_t i = e->at; i < wend; i++) {
    from = from || is_word(&e->t[i], "from");
  }
  if (from || !absolute_ok) {
    double dx, dy, ox = sx, oy = sy;
    if (!read_pair(e, &dx, &dy)) {
      return false;
    }
    if (eat(e, "from")) {
      if (eat(e, "end")) {
        ox = ex;
        oy = ey;
      }
      else if (eat(e, "origin")) {
        ox = e->ref.x;
        oy = e->ref.y;
      }
      else if (!eat(e, "start")) {
        return false;
      }
    }
    *x = ox + dx;
    *y = oy + dy;
    return true;
  }
  return read_pos(e, x, y);
}

static GLAYPAINT_Result shape_shape(Env * e, GSHGEOM_Path * path, GSHGEOM_Fill_Rule * rule) {
  PB b;
  double x, y;
  memset(&b, 0, sizeof b);
  b.path = path;
  b.g = GSHGEOM_OK;
  if (eat(e, "evenodd")) {
    *rule = GSHGEOM_FILL_EVEN_ODD;
  }
  else {
    eat(e, "nonzero");
  }
  if (!eat(e, "from") || !read_pos(e, &x, &y) || !eat_comma(e)) {
    e->bad = true;
    return GLAYPAINT_OK;
  }
  pb_move(&b, x, y);
  while (e->at < e->n && !e->bad) {
    const double sx = b.cx, sy = b.cy;
    double ex, ey, c1x, c1y, c2x, c2y;
    if (eat(e, "close")) {
      pb_close(&b);
    }
    else if (eat(e, "move")) {
      if (!read_end(e, &b, &ex, &ey)) {
        e->bad = true;
        break;
      }
      pb_move(&b, ex, ey);
    }
    else if (eat(e, "line")) {
      if (!read_end(e, &b, &ex, &ey)) {
        e->bad = true;
        break;
      }
      pb_line(&b, ex, ey);
    }
    else if (next_is(e, "hline") || next_is(e, "vline")) {
      const bool h = next_is(e, "hline");
      double v;
      e->at++;
      if (eat(e, "by")) {
        if (!read_lp(e, h ? e->ref.w : e->ref.h, &v)) {
          e->bad = true;
          break;
        }
        v += h ? b.cx : b.cy;
      }
      else if (eat(e, "to")) {
        const double lo = h ? e->ref.x : e->ref.y, len = h ? e->ref.w : e->ref.h;
        if (eat(e, h ? "left" : "top") || eat(e, h ? "x-start" : "y-start")) {
          v = lo;
        }
        else if (eat(e, h ? "right" : "bottom") || eat(e, h ? "x-end" : "y-end")) {
          v = lo + len;
        }
        else if (eat(e, "center")) {
          v = lo + len / 2;
        }
        else if (read_lp(e, len, &v)) {
          v += lo;
        }
        else {
          e->bad = true;
          break;
        }
      }
      else {
        e->bad = true;
        break;
      }
      if (h) {
        pb_line(&b, v, b.cy);
      }
      else {
        pb_line(&b, b.cx, v);
      }
    }
    else if (eat(e, "curve")) {
      bool absolute = next_is(e, "to");
      if (!read_end(e, &b, &ex, &ey) || !eat(e, "with") || !read_ctl(e, absolute, sx, sy, ex, ey, &c1x, &c1y)) {
        e->bad = true;
        break;
      }
      if (e->at < e->n && is_slash(&e->t[e->at])) {
        e->at++;
        if (!read_ctl(e, absolute, sx, sy, ex, ey, &c2x, &c2y)) {
          e->bad = true;
          break;
        }
        pb_cubic(&b, c1x, c1y, c2x, c2y, ex, ey);
      }
      else {
        pb_quad(&b, c1x, c1y, ex, ey);
      }
    }
    else if (eat(e, "smooth")) {
      bool absolute = next_is(e, "to");
      if (!read_end(e, &b, &ex, &ey)) {
        e->bad = true;
        break;
      }
      if (eat(e, "with")) {
        if (!read_ctl(e, absolute, sx, sy, ex, ey, &c2x, &c2y)) {
          e->bad = true;
          break;
        }
        c1x = b.last == LAST_CUBIC ? 2 * sx - b.lx : sx;
        c1y = b.last == LAST_CUBIC ? 2 * sy - b.ly : sy;
        pb_cubic(&b, c1x, c1y, c2x, c2y, ex, ey);
      }
      else {
        c1x = b.last == LAST_QUAD ? 2 * sx - b.lx : sx;
        c1y = b.last == LAST_QUAD ? 2 * sy - b.ly : sy;
        pb_quad(&b, c1x, c1y, ex, ey);
      }
    }
    else if (eat(e, "arc")) {
      double rx = 0, ry = 0, phi = 0;
      int sweep = 0, large = 0;
      bool have_r = false;
      if (!read_end(e, &b, &ex, &ey)) {
        e->bad = true;
        break;
      }
      while (e->at < e->n && !e->t[e->at].comma) {
        if (eat(e, "of")) {
          const double diag = glaypaint__sqrt((e->ref.w * e->ref.w + e->ref.h * e->ref.h) / 2);
          const GMARK_CSS_Value * first = e->at < e->n ? e->t[e->at].v : NULL;
          size_t at = e->at;
          if (!next_is_lp(e) || !glaypaint__read_length(first, e->zoom, diag, &rx)) {
            e->bad = true;
            break;
          }
          e->at++;
          if (next_is_lp(e)) {
            e->at = at;
            if (!read_lp(e, e->ref.w, &rx) || !read_lp(e, e->ref.h, &ry)) {
              e->bad = true;
              break;
            }
          }
          else {
            ry = rx;
          }
          have_r = true;
        }
        else if (eat(e, "cw")) {
          sweep = 1;
        }
        else if (eat(e, "ccw")) {
          sweep = 0;
        }
        else if (eat(e, "large")) {
          large = 1;
        }
        else if (eat(e, "small")) {
          large = 0;
        }
        else if (eat(e, "rotate")) {
          if (e->at >= e->n || !e->t[e->at].v || !glaypaint__read_turn_degrees(e->t[e->at].v, &phi)) {
            e->bad = true;
            break;
          }
          e->at++;
        }
        else {
          e->bad = true;
          break;
        }
      }
      if (e->bad || !have_r) {
        e->bad = true;
        break;
      }
      pb_arc(&b, ex, ey, rx, ry, phi, large, sweep);
    }
    else {
      e->bad = true;
      break;
    }
    if (e->at < e->n && !eat_comma(e)) {
      e->bad = true;
    }
  }
  if (e->bad) {
    return GLAYPAINT_OK;
  }
  if (b.g == GSHGEOM_OK && b.open) {
    b.g = gshgeom_path_close(path);
  }
  return from_geom(b.g);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The shape of a value                                                                                               */
/* ---------------------------------------------------------------------------------------------------------------- */

GLAYPAINT_Result glaypaint__basic_shape_path(const GLAYPAINT_Painter * painter, double zoom, const GMARK_CSS_Value * fn,
    const GLAYPAINT_Rect * ref, GSHGEOM_Path ** out, GSHGEOM_Fill_Rule * rule, bool * valid, bool * empty) {
  Env e;
  GLAYPAINT_Tok * toks = NULL;
  size_t count = 0;
  GSHGEOM_Path * path = NULL;
  GLAYPAINT_Result r;
  const char * name = fn && fn->kind == GMARK_CSS_VAL_FUNCTION && fn->text.data ? fn->text.data : "";
  *out = NULL;
  *rule = GSHGEOM_FILL_NONZERO;
  *valid = true;
  *empty = false;
  if (fn->child_count == 0) {
    toks = NULL; /* circle() and ellipse() with no argument */
  }
  else if (fn->child_count == 1) {
    if ((r = glaypaint__toks_make((GLAYPAINT_Painter *)painter, &fn->children[0], &toks, &count)) != GLAYPAINT_OK) {
      return r;
    }
  }
  else {
    *valid = false;
    return GLAYPAINT_OK;
  }
  memset(&e, 0, sizeof e);
  e.painter = painter;
  e.zoom = zoom;
  e.ref = *ref;
  e.t = toks;
  e.n = count;
  if (gshgeom_path_create(NULL, NULL, 2, &path) != GSHGEOM_OK) {
    glaypaint__toks_free((GLAYPAINT_Painter *)painter, toks);
    return GLAYPAINT_ERR_OOM;
  }
  if (strcmp(name, "inset") == 0) {
    r = shape_inset(&e, path, empty);
  }
  else if (strcmp(name, "circle") == 0 || strcmp(name, "ellipse") == 0) {
    r = shape_radial(&e, path, name[0] == 'e', empty);
  }
  else if (strcmp(name, "polygon") == 0) {
    r = shape_polygon(&e, path, rule);
  }
  else if (strcmp(name, "path") == 0) {
    r = shape_path(&e, path, rule);
  }
  else if (strcmp(name, "shape") == 0) {
    r = shape_shape(&e, path, rule);
  }
  else {
    e.bad = true;
    r = GLAYPAINT_OK;
  }
  if (toks) {
    glaypaint__toks_free((GLAYPAINT_Painter *)painter, toks);
  }
  if (r != GLAYPAINT_OK || e.bad || *empty) {
    gshgeom_path_destroy(path);
    *valid = !e.bad;
    return r;
  }
  *out = path;
  return GLAYPAINT_OK;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Reference boxes                                                                                                    */
/* ---------------------------------------------------------------------------------------------------------------- */

static GMARK_CSS_Property_Id find_prop(const GLAYPAINT_Painter * painter, const char * name) {
  return gmark_css_registry_find_property(painter->registry, name, strlen(name));
}

bool glaypaint__shape_box(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const char * name, GLAYPAINT_RoundRect * out) {
  if (strcmp(name, "padding-box") == 0) {
    glaypaint__box_edge(s, g, 1, out);
    return true;
  }
  if (strcmp(name, "content-box") == 0 || strcmp(name, "fill-box") == 0) {
    glaypaint__box_edge(s, g, 2, out);
    return true;
  }
  if (strcmp(name, "half-border-box") == 0) {
    GLAYPAINT_RoundRect b = g->border;
    double h[4];
    for (int k = 0; k < 4; k++) {
      h[k] = g->bw[k] / 2;
    }
    b.r.x += h[GLAYPAINT_LEFT];
    b.r.y += h[GLAYPAINT_TOP];
    b.r.w = dmax(0, b.r.w - h[GLAYPAINT_LEFT] - h[GLAYPAINT_RIGHT]);
    b.r.h = dmax(0, b.r.h - h[GLAYPAINT_TOP] - h[GLAYPAINT_BOTTOM]);
    if (!b.shaped) {
      static const int hs[4] = {GLAYPAINT_LEFT, GLAYPAINT_RIGHT, GLAYPAINT_RIGHT, GLAYPAINT_LEFT};
      static const int vs[4] = {GLAYPAINT_TOP, GLAYPAINT_TOP, GLAYPAINT_BOTTOM, GLAYPAINT_BOTTOM};
      for (int k = 0; k < 4; k++) {
        b.c[k].rx = dmax(0, b.c[k].rx - h[hs[k]]);
        b.c[k].ry = dmax(0, b.c[k].ry - h[vs[k]]);
      }
    }
    *out = b;
    return true;
  }
  if (strcmp(name, "margin-box") == 0) {
    GLAYPAINT_RoundRect b = g->border;
    const double * m = g->margin;
    static const int hs[4] = {GLAYPAINT_LEFT, GLAYPAINT_RIGHT, GLAYPAINT_RIGHT, GLAYPAINT_LEFT};
    static const int vs[4] = {GLAYPAINT_TOP, GLAYPAINT_TOP, GLAYPAINT_BOTTOM, GLAYPAINT_BOTTOM};
    if (!g->margin_used) {
      return false; /* layout gives the used margins of every box it lays out: there are none without a fragment */
    }
    /* A shaped box's corners keep their radii, each cut from the corner that the margins move. */
    for (int k = 0; b.shaped && k < 4; k++) {
      b.ax[k] += hs[k] == GLAYPAINT_LEFT ? -m[GLAYPAINT_LEFT] : m[GLAYPAINT_RIGHT];
      b.ay[k] += vs[k] == GLAYPAINT_TOP ? -m[GLAYPAINT_TOP] : m[GLAYPAINT_BOTTOM];
    }
    /* The outset-adjusted border radius (CSS Borders 4, "border contour path" for a positive margin). */
    for (int k = 0; !b.shaped && k < 4; k++) {
      double cov = 2 * dmin(g->border.r.w > 0 ? g->border.c[k].rx / g->border.r.w : 0, g->border.r.h > 0 ? g->border.c[k].ry / g->border.r.h : 0);
      if (g->border.c[k].rx > 0 && g->border.c[k].ry > 0) {
        b.c[k].rx = glaypaint__adjusted_radius(cov, g->border.c[k].rx, m[hs[k]]);
        b.c[k].ry = glaypaint__adjusted_radius(cov, g->border.c[k].ry, m[vs[k]]);
      }
    }
    b.r.x -= m[GLAYPAINT_LEFT];
    b.r.y -= m[GLAYPAINT_TOP];
    b.r.w = dmax(0, b.r.w + m[GLAYPAINT_LEFT] + m[GLAYPAINT_RIGHT]);
    b.r.h = dmax(0, b.r.h + m[GLAYPAINT_TOP] + m[GLAYPAINT_BOTTOM]);
    *out = b;
    return true;
  }
  /* border-box, and stroke-box and view-box, which a CSS box takes as the border box (CSS Masking 1, clip-path). */
  *out = g->border;
  return true;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* clip-path and clip                                                                                                 */
/* ---------------------------------------------------------------------------------------------------------------- */

static const GMARK_CSS_Value * clip_value(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, bool legacy) {
  GMARK_CSS_Property_Id id = find_prop(painter, legacy ? "clip" : "clip-path");
  bool initial = true;
  if (!id || gmark_css_computed_is_initial_status(style, id, &initial) != GMARK_CSS_OK || initial) {
    return NULL;
  }
  return gmark_css_computed_root(style, id);
}

bool glaypaint__clip_path_active(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, bool legacy) {
  const GMARK_CSS_Value * v = style ? clip_value(painter, style, legacy) : NULL;
  if (!v) {
    return false;
  }
  return !(v->kind == GMARK_CSS_VAL_KEYWORD && (glaypaint__is_keyword(v, "none") || glaypaint__is_keyword(v, "auto")));
}

static bool is_box_name(const GMARK_CSS_Value * v) {
  static const char * const names[] = {"border-box", "padding-box", "content-box", "margin-box", "half-border-box", "fill-box", "stroke-box", "view-box"};
  for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
    if (glaypaint__is_keyword(v, names[i])) {
      return true;
    }
  }
  return false;
}

/** The empty clip: a rectangle of no area, which keeps nothing. */
static GLAYPAINT_Result push_nothing(const GLAYPAINT_Surface * s) {
  GSHGEOM_Path * path = NULL;
  GSHGEOM_Result g = gshgeom_path_create(NULL, NULL, 2, &path);
  if (g == GSHGEOM_OK) {
    g = gshgeom_path_move_to(path, gp(0, 0));
  }
  if (g == GSHGEOM_OK) {
    g = gshgeom_path_line_to(path, gp(0, 0));
  }
  if (g == GSHGEOM_OK) {
    g = gshgeom_path_close(path);
  }
  if (g != GSHGEOM_OK) {
    if (path) {
      gshgeom_path_destroy(path);
    }
    return from_geom(g);
  }
  return glaypaint__clip_push_path(s, s->map, path, GSHGEOM_FILL_NONZERO);
}

/** The offsets of `clip: rect(top, right, bottom, left)`, an `auto` as one of `autos`. `*ok` is false for a value of another form. */
static GLAYPAINT_Result clip_sides(GLAYPAINT_Painter * painter, const GMARK_CSS_Value * v, double zoom, const double autos[4], double side[4], bool * ok) {
  GLAYPAINT_Tok * toks = NULL;
  size_t n = 0, k = 0;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  *ok = v->kind == GMARK_CSS_VAL_FUNCTION && v->child_count == 1;
  if (!*ok || (r = glaypaint__toks_make(painter, &v->children[0], &toks, &n)) != GLAYPAINT_OK) {
    return *ok ? r : GLAYPAINT_OK;
  }
  for (size_t i = 0; i < n && *ok; i++) {
    if (toks[i].comma) {
      continue;
    }
    if (k >= 4) {
      *ok = false;
    }
    else if (glaypaint__tok_is(&toks[i], "auto")) {
      side[k] = autos[k];
      k++;
    }
    else {
      *ok = glaypaint__read_length(toks[i].v, zoom, 0, &side[k]);
      k++;
    }
  }
  glaypaint__toks_free(painter, toks);
  *ok = *ok && k == 4;
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__clip_corner(GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, double zoom, double * left, double * top) {
  static const double autos[4] = {0, 0, 0, 0};
  const GMARK_CSS_Value * v = clip_value(painter, style, true);
  double side[4];
  bool ok = false;
  GLAYPAINT_Result r = v ? clip_sides(painter, v, zoom, autos, side, &ok) : GLAYPAINT_OK;
  *left = ok ? side[3] : 0;
  *top = ok ? side[0] : 0;
  return r;
}

/** `clip: rect(top, right, bottom, left)`, offsets from the border box's top left corner; `auto` is the border box's own edge. */
static GLAYPAINT_Result push_legacy(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GMARK_CSS_Value * v, unsigned * pushed) {
  const double autos[4] = {0, g->border.r.w, g->border.r.h, 0}; /* top, right, bottom, left */
  double side[4], x0, y0, x1, y1;
  bool ok;
  GSHGEOM_Path * path = NULL;
  GSHGEOM_Result gg;
  GLAYPAINT_Result r = clip_sides(s->painter, v, g->zoom, autos, side, &ok);
  if (r != GLAYPAINT_OK || !ok) {
    return r;
  }
  /* auto: the top and left edges are the border box's (0); the right and bottom edges are its far edges. */
  x0 = g->border.r.x + side[3];
  y0 = g->border.r.y + side[0];
  x1 = g->border.r.x + side[1];
  y1 = g->border.r.y + side[2];
  if (!(x1 > x0 && y1 > y0)) {
    *pushed = 1;
    return push_nothing(s);
  }
  if ((gg = gshgeom_path_create(NULL, NULL, 2, &path)) != GSHGEOM_OK) {
    return from_geom(gg);
  }
  if ((gg = gshgeom_path_add_rect(path, x0, y0, x1 - x0, y1 - y0, 0, 0)) != GSHGEOM_OK) {
    gshgeom_path_destroy(path);
    return from_geom(gg);
  }
  *pushed = 1;
  return glaypaint__clip_push_path(s, s->map, path, GSHGEOM_FILL_NONZERO);
}

/** `clip-path: url(#id)`: the `clipPath` element of an `svg` element of the page, its reference box the border box. */
static GLAYPAINT_Result push_url(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GMARK_CSS_Value * v, unsigned * pushed) {
  GVEC_Effect effect;
  GLAYPAINT_Aff local;
  const GLAYPAINT_Rect * box = g->sliced ? &g->whole : &g->border.r;
  GLAYPAINT_Result r = glaypaint__effect(s, g->style, box, g->zoom, v, GVEC_EFFECT_CLIP, 0, "clip-path", false, &effect, &local);
  if (r != GLAYPAINT_OK) {
    return r;
  }
  if (effect.state == GVEC_EFFECT_HIDES) {
    *pushed = 1;
    r = push_nothing(s);
  }
  for (size_t i = 0; effect.state == GVEC_EFFECT_APPLY && i < effect.clip_count && r == GLAYPAINT_OK; i++) {
    const GVEC_Effect_Clip * c = &effect.clips[i];
    if ((r = s->count(s->ctx)) == GLAYPAINT_OK) {
      GSHSCENE_Result sr = gshscene_list_clip_push(s->list, c->resource, &c->map, c->rule, 0, 0.0);
      r = sr == GSHSCENE_OK ? GLAYPAINT_OK : sr == GSHSCENE_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : sr == GSHSCENE_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INTERNAL;
      *pushed += r == GLAYPAINT_OK;
    }
  }
  gvec_effect_release(&effect);
  return r;
}

GLAYPAINT_Result glaypaint__clip_path_push(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, bool legacy, unsigned * pushed) {
  const GMARK_CSS_Value * v = clip_value(s->painter, g->style, legacy);
  const GMARK_CSS_Value * fn = NULL, * box = NULL;
  const char * missing = NULL;
  GLAYPAINT_RoundRect edge;
  GSHGEOM_Path * path = NULL;
  GSHGEOM_Fill_Rule rule = GSHGEOM_FILL_NONZERO;
  GLAYPAINT_Result r;
  bool valid = true, empty = false;
  *pushed = 0;
  if (!v || !glaypaint__clip_path_active(s->painter, g->style, legacy)) {
    return GLAYPAINT_OK;
  }
  if (!glaypaint__image_props(s->painter, &missing)) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (legacy) {
    /* `clip` applies to absolutely positioned elements only (CSS Masking 1, Appendix A). */
    GMARK_CSS_Property_Id pos = find_prop(s->painter, "position");
    const GMARK_CSS_Value * pv = pos ? gmark_css_computed_root(g->style, pos) : NULL;
    if (!pv || !(glaypaint__is_keyword(pv, "absolute") || glaypaint__is_keyword(pv, "fixed"))) {
      return GLAYPAINT_OK;
    }
    return push_legacy(s, g, v, pushed);
  }
  if (v->kind == GMARK_CSS_VAL_URL) {
    return push_url(s, g, v, pushed);
  }
  if (v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      const GMARK_CSS_Value * c = &v->children[i];
      if (c->kind == GMARK_CSS_VAL_FUNCTION) {
        fn = c;
      }
      else if (is_box_name(c)) {
        box = c;
      }
      else {
        return GLAYPAINT_OK; /* a form the grammar does not give: no clip */
      }
    }
  }
  else {
    return GLAYPAINT_OK;
  }
  if (!glaypaint__shape_box(s, g, box ? box->text.data : "border-box", &edge)) {
    return glaypaint_report_refuse(s->report, "clip-path", "5.9.2");
  }
  if (!fn) {
    /* A box by itself: its edge, corners included. */
    GSHGEOM_Result gg = gshgeom_path_create(NULL, NULL, 2, &path);
    if (gg != GSHGEOM_OK) {
      return from_geom(gg);
    }
    if (!(edge.r.w > 0 && edge.r.h > 0)) {
      gshgeom_path_destroy(path);
      *pushed = 1;
      return push_nothing(s);
    }
    if ((gg = glaypaint__path_add_round_rect(path, &edge)) != GSHGEOM_OK) {
      gshgeom_path_destroy(path);
      return from_geom(gg);
    }
    *pushed = 1;
    return glaypaint__clip_push_path(s, s->map, path, GSHGEOM_FILL_NONZERO);
  }
  {
    GLAYPAINT_Rect ref = edge.r;
    if ((r = glaypaint__basic_shape_path(s->painter, g->zoom, fn, &ref, &path, &rule, &valid, &empty)) != GLAYPAINT_OK) {
      return r;
    }
  }
  if (!valid) {
    return GLAYPAINT_OK; /* the declaration is not valid: as if it were `none` */
  }
  *pushed = 1;
  if (empty || !path) {
    return push_nothing(s);
  }
  return glaypaint__clip_push_path(s, s->map, path, rule);
}
