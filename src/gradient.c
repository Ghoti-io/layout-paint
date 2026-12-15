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
 * CSS gradients (CSS Images 3, 3; the color interpolation of CSS Images 4, 3.5 and CSS Color 4, 12): the functions are
 * read from the computed value into a specification that holds no sizes, and lowered into a shape-scene gradient for a
 * box of a given size.
 *
 * Browsers differ here only in dithering (Chromium dithers, Firefox does not; PROBES.md section 8): the painter does not
 * dither, so a smooth gradient is within one level of both, and flat and hard-stop gradients are exact.
 *
 * No libm (check-libm): the logarithm and exponential a color hint needs are series below.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "paintimg.h"

#include <stdint.h>
#include <string.h>

enum { HINT_STEPS = 256, STOPS_MAX = 4096 };

typedef enum GradKind { GK_LINEAR, GK_RADIAL, GK_CONIC } GradKind;
typedef enum RadSize { RS_FARTHEST_CORNER = 0, RS_CLOSEST_SIDE, RS_CLOSEST_CORNER, RS_FARTHEST_SIDE, RS_EXPLICIT } RadSize;

/** A stop as written: its color, up to two positions kept as values (resolved when the box is known) or a hint. */
typedef struct SpecStop {
  double rgba[4];
  const GMARK_CSS_Value * pos; ///< NULL: no position written.
  bool hint;                   ///< A color hint: `pos` is its position and `rgba` is unused.
} SpecStop;

struct GLAYPAINT_GradientSpec {
  GLAYPAINT_Painter * painter;
  GradKind kind;
  bool repeating;
  double zoom, dpr;
  /* linear */
  bool to_corner_or_side;
  double dir_x, dir_y;     ///< For `to ...`: the direction as a ratio to the box (side: unit; corner: (h, w) pattern), see below.
  int to_sx, to_sy;        ///< -1, 0, 1: the side(s) `to` names (x: left -1, right 1; y: top -1, bottom 1).
  double angle;            ///< Degrees, CSS (0 is up, clockwise).
  /* radial */
  bool circle;
  RadSize size;
  GLAYPAINT_Axis rx, ry;   ///< Explicit radii: `pct` of the box width (x) or height (y), plus `len`.
  /* radial and conic */
  GLAYPAINT_Axis at[2];
  double from;             ///< Conic: the starting angle in degrees.
  /* all */
  GSHSCENE_Color_Space space;
  bool space_set;
  SpecStop * stops;
  size_t stop_count;
};

/* ---------------------------------------------------------------------------------------------------------------- */
/* Series: no libm                                                                                                    */
/* ---------------------------------------------------------------------------------------------------------------- */

/** The natural logarithm of x in (0, inf): range reduced to [0.75, 1.5), then 2 atanh((m-1)/(m+1)). */
static double ln_(double x) {
  const double ln2 = 0.6931471805599453;
  int e = 0;
  double m, y, y2, term, sum = 0;
  while (x >= 1.5) {
    x *= 0.5;
    e++;
  }
  while (x < 0.75) {
    x *= 2.0;
    e--;
  }
  m = x;
  y = (m - 1.0) / (m + 1.0);
  y2 = y * y;
  term = y;
  for (int k = 1; k < 60; k += 2) {
    sum += term / (double)k;
    term *= y2;
  }
  return 2.0 * sum + (double)e * ln2;
}

/** The exponential of y, for |y| below 700: n ln 2 + r, the series of r, then the doubling by n. */
static double exp_(double y) {
  const double ln2 = 0.6931471805599453;
  long n = (long)(y / ln2 + (y < 0 ? -0.5 : 0.5));
  double r = y - (double)n * ln2, term = 1, sum = 1;
  for (int k = 1; k < 30; k++) {
    term *= r / (double)k;
    sum += term;
  }
  while (n > 0) {
    sum *= 2.0;
    n--;
  }
  while (n < 0) {
    sum *= 0.5;
    n++;
  }
  return sum;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Parsing                                                                                                            */
/* ---------------------------------------------------------------------------------------------------------------- */

static bool is_color_tok(const GLAYPAINT_Tok * t) {
  return t->v && (t->v->kind == GMARK_CSS_VAL_COLOR || glaypaint__tok_is(t, "currentcolor") || glaypaint__tok_is(t, "transparent"));
}

static bool is_lp_tok(const GLAYPAINT_Tok * t) {
  return t->v && (t->v->kind == GMARK_CSS_VAL_PERCENTAGE || t->v->kind == GMARK_CSS_VAL_DIMENSION || t->v->kind == GMARK_CSS_VAL_ZERO ||
                  (t->v->flags & GMARK_CSS_VFLAG_MATH));
}

/** `in <space>`: sets the interpolation space; false when it is one the scene does not carry (the caller refuses). */
static bool parse_space(const GLAYPAINT_Tok * toks, size_t n, size_t * at, GLAYPAINT_GradientSpec * g) {
  const GLAYPAINT_Tok * t;
  if (*at + 1 >= n) {
    return false;
  }
  t = &toks[*at + 1];
  memset(&g->space, 0, sizeof g->space);
  if (glaypaint__tok_is(t, "srgb")) {
    /* The target's own space: what a browser interpolates in. */
  }
  else if (glaypaint__tok_is(t, "srgb-linear")) {
    g->space.primaries = GCOL_PRIMARIES_SRGB;
    g->space.transfer = GCOL_TRANSFER_LINEAR;
  }
  else if (glaypaint__tok_is(t, "display-p3")) {
    g->space.primaries = GCOL_PRIMARIES_DISPLAY_P3;
    g->space.transfer = GCOL_TRANSFER_SRGB;
  }
  else if (glaypaint__tok_is(t, "a98-rgb")) {
    g->space.primaries = GCOL_PRIMARIES_ADOBE_RGB;
    g->space.transfer = GCOL_TRANSFER_GAMMA;
    g->space.gamma = 563.0 / 256.0;
  }
  else if (glaypaint__tok_is(t, "rec2020")) {
    g->space.primaries = GCOL_PRIMARIES_BT2020;
    g->space.transfer = GCOL_TRANSFER_SRGB;
  }
  else {
    return false;
  }
  g->space_set = g->space.primaries != 0;
  *at += 2;
  return true;
}

static bool read_corner_words(const GLAYPAINT_Tok * toks, size_t n, size_t * at, GLAYPAINT_GradientSpec * g) {
  int count = 0;
  g->to_sx = g->to_sy = 0;
  (*at)++; /* `to` */
  while (*at < n && !toks[*at].comma && count < 2) {
    if (glaypaint__tok_is(&toks[*at], "left") && g->to_sx == 0) g->to_sx = -1;
    else if (glaypaint__tok_is(&toks[*at], "right") && g->to_sx == 0) g->to_sx = 1;
    else if (glaypaint__tok_is(&toks[*at], "top") && g->to_sy == 0) g->to_sy = -1;
    else if (glaypaint__tok_is(&toks[*at], "bottom") && g->to_sy == 0) g->to_sy = 1;
    else break;
    count++;
    (*at)++;
  }
  g->to_corner_or_side = true;
  return count >= 1;
}

/** One position as a length-percentage value, or an angle for a conic; the value is kept for when the box is known. */
static bool pos_ok(const GLAYPAINT_Tok * t, GradKind kind) {
  if (!t->v || t->comma) {
    return false;
  }
  if (kind == GK_CONIC) {
    double d;
    return t->v->kind == GMARK_CSS_VAL_PERCENTAGE || glaypaint__read_angle_degrees(t->v, &d);
  }
  return is_lp_tok(t);
}

/** A radius: a length, or a percentage of the box (kept as a fraction); a calculation with a percentage is not read. */
static bool read_radius(const GMARK_CSS_Value * v, double zoom, double dpr, GLAYPAINT_Axis * out) {
  double px;
  if (v->kind == GMARK_CSS_VAL_PERCENTAGE && !(v->flags & GMARK_CSS_VFLAG_MATH)) {
    out->pct = v->number / 100.0;
    out->len = 0;
    return v->number >= 0;
  }
  if ((v->flags & GMARK_CSS_VFLAG_MATH_PERCENT) || !glaypaint__read_length(v, zoom, dpr, 0, &px) || px < 0) {
    return false;
  }
  out->pct = 0;
  out->len = px;
  return true;
}

static GLAYPAINT_Result push_stop(GLAYPAINT_GradientSpec * g, size_t * cap, const SpecStop * st) {
  if (g->stop_count == *cap) {
    size_t ncap = *cap ? *cap * 2 : 8;
    SpecStop * q;
    if (ncap > STOPS_MAX) {
      return GLAYPAINT_ERR_LIMIT;
    }
    q = g->painter->allocator.realloc_fn(g->painter->allocator.ctx, g->stops, ncap * sizeof *q);
    if (!q) {
      return GLAYPAINT_ERR_OOM;
    }
    g->stops = q;
    *cap = ncap;
  }
  g->stops[g->stop_count++] = *st;
  return GLAYPAINT_OK;
}

void glaypaint__gradient_free(const GLAYPAINT_Surface * s, GLAYPAINT_GradientSpec * g) {
  (void)s;
  if (g) {
    g->painter->allocator.free_fn(g->painter->allocator.ctx, g->stops);
    g->painter->allocator.free_fn(g->painter->allocator.ctx, g);
  }
}

static bool name_is(const GMARK_CSS_Value * f, const char * name) {
  return f->text.length == strlen(name) && memcmp(f->text.data, name, f->text.length) == 0;
}

GLAYPAINT_Result glaypaint__gradient_parse(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom,
    const GMARK_CSS_Value * fn, GLAYPAINT_GradientSpec ** out, bool * refused) {
  GLAYPAINT_Painter * painter = s->painter;
  GLAYPAINT_GradientSpec * g = NULL;
  GLAYPAINT_Tok * toks = NULL;
  size_t n = 0, at = 0, cap = 0;
  GLAYPAINT_Result r;
  bool bad = false, has_config;
  const double unknown[2] = {-1, -1};
  const char * refuse_what = NULL, * refuse_owner = "5.7";
  *out = NULL;
  *refused = false;
  if ((r = glaypaint__toks_make(painter, fn, &toks, &n)) != GLAYPAINT_OK) {
    return r;
  }
  g = painter->allocator.calloc_fn(painter->allocator.ctx, 1, sizeof *g);
  if (!g) {
    glaypaint__toks_free(painter, toks);
    return GLAYPAINT_ERR_OOM;
  }
  g->painter = painter;
  g->zoom = zoom;
  g->dpr = s->dpr;
  g->repeating = fn->text.length > 9 && memcmp(fn->text.data, "repeating", 9) == 0;
  g->kind = name_is(fn, "linear-gradient") || name_is(fn, "repeating-linear-gradient")   ? GK_LINEAR
            : name_is(fn, "radial-gradient") || name_is(fn, "repeating-radial-gradient") ? GK_RADIAL
                                                                                          : GK_CONIC;
  g->angle = 180; /* `to bottom` */
  g->circle = false;
  g->size = RS_FARTHEST_CORNER;
  g->at[0].pct = g->at[1].pct = 0.5;
  has_config = n > 0 && !is_color_tok(&toks[0]);
  if (has_config) {
    bool saw_shape = false, saw_size = false, saw_at = false;
    while (at < n && !toks[at].comma && !bad) {
      const GLAYPAINT_Tok * t = &toks[at];
      double d;
      if (glaypaint__tok_is(t, "in")) {
        if (!parse_space(toks, n, &at, g)) {
          refuse_what = "gradient-interpolation";
          bad = true;
        }
        continue;
      }
      if (g->kind == GK_LINEAR) {
        if (glaypaint__tok_is(t, "to")) {
          if (!read_corner_words(toks, n, &at, g)) bad = true;
        }
        else if (t->v && glaypaint__read_angle_degrees(t->v, &d)) {
          g->angle = d;
          g->to_corner_or_side = false;
          at++;
        }
        else {
          bad = true;
        }
      }
      else if (g->kind == GK_CONIC) {
        if (glaypaint__tok_is(t, "from") && at + 1 < n && toks[at + 1].v && glaypaint__read_angle_degrees(toks[at + 1].v, &d)) {
          g->from = d;
          at += 2;
        }
        else if (glaypaint__tok_is(t, "at") && !saw_at) {
          at++;
          saw_at = true;
          if (!glaypaint__read_position(toks, n, &at, zoom, s->dpr, unknown, g->at)) bad = true;
        }
        else {
          bad = true;
        }
      }
      else {
        if (glaypaint__tok_is(t, "circle") && !saw_shape) {
          g->circle = saw_shape = true;
          at++;
        }
        else if (glaypaint__tok_is(t, "ellipse") && !saw_shape) {
          saw_shape = true;
          at++;
        }
        else if ((glaypaint__tok_is(t, "closest-side") || glaypaint__tok_is(t, "farthest-side") || glaypaint__tok_is(t, "closest-corner") ||
                     glaypaint__tok_is(t, "farthest-corner")) && !saw_size) {
          g->size = glaypaint__tok_is(t, "closest-side")     ? RS_CLOSEST_SIDE
                    : glaypaint__tok_is(t, "farthest-side")  ? RS_FARTHEST_SIDE
                    : glaypaint__tok_is(t, "closest-corner") ? RS_CLOSEST_CORNER
                                                              : RS_FARTHEST_CORNER;
          saw_size = true;
          at++;
        }
        else if (is_lp_tok(t) && !saw_size) {
          if (!read_radius(t->v, zoom, s->dpr, &g->rx)) {
            bad = true;
            break;
          }
          at++;
          if (at < n && !toks[at].comma && is_lp_tok(&toks[at])) {
            if (g->circle || !read_radius(toks[at].v, zoom, s->dpr, &g->ry)) {
              bad = true;
              break;
            }
            at++;
          }
          else {
            g->circle = true; /* one length: a circle */
            g->ry = g->rx;
          }
          g->size = RS_EXPLICIT;
          saw_size = true;
        }
        else if (glaypaint__tok_is(t, "at") && !saw_at) {
          at++;
          saw_at = true;
          if (!glaypaint__read_position(toks, n, &at, zoom, s->dpr, unknown, g->at)) bad = true;
        }
        else {
          bad = true;
        }
      }
    }
    if (at < n && !toks[at].comma) {
      bad = true;
    }
    if (g->kind == GK_RADIAL && g->size == RS_EXPLICIT && g->circle && (g->rx.pct != 0)) {
      bad = true; /* a circle's radius is a length */
    }
    if (!bad) {
      at++; /* the comma */
    }
  }
  /* The color stops and hints. */
  while (!bad && at < n) {
    SpecStop st;
    memset(&st, 0, sizeof st);
    if (toks[at].comma) {
      bad = true;
      break;
    }
    if (is_color_tok(&toks[at])) {
      GLAYPAINT_ColorKind ck = glaypaint__read_color(style, toks[at].v, st.rgba);
      if (ck != GLAYPAINT_COLOR_OK) {
        refuse_what = "gradient-color";
        bad = true;
        break;
      }
      at++;
      {
        const GMARK_CSS_Value * p[2] = {NULL, NULL};
        int count = 0;
        while (count < 2 && at < n && !toks[at].comma && pos_ok(&toks[at], g->kind)) {
          p[count++] = toks[at++].v;
        }
        if (at < n && !toks[at].comma) {
          bad = true;
          break;
        }
        st.pos = p[0];
        if ((r = push_stop(g, &cap, &st)) != GLAYPAINT_OK) {
          goto fail;
        }
        if (count == 2) {
          st.pos = p[1];
          if ((r = push_stop(g, &cap, &st)) != GLAYPAINT_OK) {
            goto fail;
          }
        }
      }
    }
    else if (pos_ok(&toks[at], g->kind)) {
      st.hint = true;
      st.pos = toks[at].v;
      at++;
      if (at < n && !toks[at].comma) {
        bad = true;
        break;
      }
      if ((r = push_stop(g, &cap, &st)) != GLAYPAINT_OK) {
        goto fail;
      }
    }
    else {
      bad = true;
      break;
    }
    if (at < n) {
      at++; /* the comma */
      if (at >= n) {
        bad = true;
      }
    }
  }
  /* Valid: two or more color stops, hints only between color stops. */
  if (!bad) {
    size_t colors = 0;
    for (size_t i = 0; i < g->stop_count; i++) {
      if (g->stops[i].hint) {
        if (i == 0 || i + 1 == g->stop_count || g->stops[i - 1].hint || g->stops[i + 1].hint) {
          bad = true;
        }
      }
      else {
        colors++;
      }
    }
    if (colors < 1) {
      bad = true;
    }
  }
  if (bad) {
    if (refuse_what) {
      *refused = true;
      r = glaypaint_report_refuse(s->report, refuse_what, refuse_owner);
    }
    else {
      r = GLAYPAINT_OK; /* a form the grammar does not allow draws nothing, as an invalid declaration is dropped */
    }
    glaypaint__toks_free(painter, toks);
    glaypaint__gradient_free(s, g);
    return r;
  }
  glaypaint__toks_free(painter, toks);
  *out = g;
  return GLAYPAINT_OK;
fail:
  glaypaint__toks_free(painter, toks);
  glaypaint__gradient_free(s, g);
  return r;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Lowering                                                                                                           */
/* ---------------------------------------------------------------------------------------------------------------- */

typedef struct RStop {
  double pos;      ///< In the gradient's own unit (device px along the line or the ray; turns for a conic).
  double rgba[4];  ///< Straight sRGB.
  bool hint;
  bool has_pos;
} RStop;

static GLAYPAINT_Result from_scene_r(GSHSCENE_Result r) {
  switch (r) {
    case GSHSCENE_OK: return GLAYPAINT_OK;
    case GSHSCENE_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    case GSHSCENE_ERR_OOM: return GLAYPAINT_ERR_OOM;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

/** The position a stop's value gives, or false when it cannot be read (a form of calc the painter does not resolve). */
static bool stop_pos(const GLAYPAINT_GradientSpec * g, const GMARK_CSS_Value * v, double basis, double * out) {
  double d;
  if (g->kind == GK_CONIC) {
    if (v->kind == GMARK_CSS_VAL_PERCENTAGE && !(v->flags & GMARK_CSS_VFLAG_MATH)) {
      *out = v->number / 100.0;
      return true;
    }
    if (glaypaint__read_angle_degrees(v, &d)) {
      *out = d / 360.0;
      return true;
    }
    return false;
  }
  return glaypaint__read_length(v, g->zoom, g->dpr, basis, out);
}

static void premul(const double in[4], double out[4]) {
  out[0] = in[0] * in[3];
  out[1] = in[1] * in[3];
  out[2] = in[2] * in[3];
  out[3] = in[3];
}

static void unpremul(const double in[4], double out[4]) {
  if (in[3] > 0) {
    out[0] = in[0] / in[3];
    out[1] = in[1] / in[3];
    out[2] = in[2] / in[3];
  }
  else {
    out[0] = out[1] = out[2] = 0;
  }
  out[3] = in[3];
}

/** The color of the stops at offset `t`: premultiplied linear between the two around it, the end colors beyond. */
static void color_at(const GSHSCENE_Gradient_Stop * st, size_t n, double t, double rgba[4]) {
  size_t i = 0;
  while (i + 1 < n && st[i + 1].offset <= t) {
    i++;
  }
  if (t <= st[0].offset || n == 1 || (i + 1 == n && t >= st[i].offset)) {
    memcpy(rgba, t <= st[0].offset ? st[0].color.rgba : st[n - 1].color.rgba, 4 * sizeof(double));
    return;
  }
  {
    const GSHSCENE_Gradient_Stop * a = &st[i], * b = &st[i + 1];
    double span = b->offset - a->offset, f = span > 0 ? (t - a->offset) / span : 1, pa[4], pb[4], m[4];
    premul(a->color.rgba, pa);
    premul(b->color.rgba, pb);
    for (int c4 = 0; c4 < 4; c4++) {
      m[c4] = pa[c4] + (pb[c4] - pa[c4]) * f;
    }
    unpremul(m, rgba);
  }
}

/**
 * A conic gradient's color line is the one turn from 0 to 1: the scene's sweep takes an angle in [0, one turn), so one
 * that starts at `from` wraps, which is a repeating color line. A line that does not fill the turn is made to, with the
 * end colors continued to 0 and 1 (CSS Images 4, 3.3: before the first stop and after the last the color is theirs).
 * `st` has room for two more stops.
 */
static void conic_fill_turn(GSHSCENE_Gradient_Stop * st, size_t * n) {
  double first[4], last[4];
  size_t lo = 0, hi = *n, kept;
  color_at(st, *n, 0.0, first);
  color_at(st, *n, 1.0, last);
  while (lo < hi && st[lo].offset <= 0.0) {
    lo++;
  }
  while (hi > lo && st[hi - 1].offset >= 1.0) {
    hi--;
  }
  kept = hi - lo;
  memmove(st + 1, st + lo, kept * sizeof *st);
  memset(&st[0], 0, sizeof st[0]);
  st[0].color.kind = GSHSCENE_PAINT_SOLID;
  memcpy(st[0].color.rgba, first, sizeof first);
  st[0].offset = 0.0;
  memset(&st[kept + 1], 0, sizeof st[0]);
  st[kept + 1].color = st[0].color;
  memcpy(st[kept + 1].color.rgba, last, sizeof last);
  st[kept + 1].offset = 1.0;
  *n = kept + 2;
}

GLAYPAINT_Result glaypaint__gradient_make(const GLAYPAINT_Surface * s, const GLAYPAINT_GradientSpec * g, double w, double h,
    const GSHSCENE_Resource ** res) {
  GLAYPAINT_Painter * painter = s->painter;
  GSHSCENE_Gradient sg;
  GSHSCENE_Gradient_Stop * out = NULL;
  RStop * r = NULL;
  size_t n = g->stop_count, outn = 0, hints = 0;
  double L = 1, den = 1; /* the length the percentages of a position are of, and the length offset 1 is */
  double cx = 0, cy = 0, rx = 0, ry = 0;
  GLAYPAINT_Result rr = GLAYPAINT_OK;
  GSHSCENE_Result sr;
  GSHGEOM_Result gr;
  bool hint_refused = false;
  *res = NULL;
  memset(&sg, 0, sizeof sg);
  gshgeom_map_identity(2, &sg.map);

  /* The geometry fixes the length percentages and offsets are of. */
  switch (g->kind) {
    case GK_LINEAR: {
      double dx, dy, c, sn, len;
      if (g->to_corner_or_side) {
        if (g->to_sx != 0 && g->to_sy != 0) {
          dx = g->to_sx * h;
          dy = g->to_sy * w;
        }
        else {
          dx = g->to_sx;
          dy = g->to_sy;
        }
        len = glaypaint__sqrt(dx * dx + dy * dy);
        dx /= len;
        dy /= len;
      }
      else {
        if (gshgeom_sincos(GSHGEOM_ANGLE_DEGREES, g->angle, &c, &sn) != GSHGEOM_OK) {
          return GLAYPAINT_ERR_INTERNAL;
        }
        dx = sn;
        dy = -c;
      }
      L = (dx < 0 ? -dx : dx) * w + (dy < 0 ? -dy : dy) * h;
      den = L;
      sg.kind = GSHSCENE_GRADIENT_LINEAR;
      sg.p0[0] = w / 2 - dx * L / 2;
      sg.p0[1] = h / 2 - dy * L / 2;
      sg.p1[0] = w / 2 + dx * L / 2;
      sg.p1[1] = h / 2 + dy * L / 2;
      break;
    }
    case GK_RADIAL: {
      double dl, dr, dt, db, ax, ay;
      cx = g->at[0].pct * w + g->at[0].len;
      cy = g->at[1].pct * h + g->at[1].len;
      dl = cx < 0 ? -cx : cx;
      dr = w - cx < 0 ? cx - w : w - cx;
      dt = cy < 0 ? -cy : cy;
      db = h - cy < 0 ? cy - h : h - cy;
      {
        double minx = dl < dr ? dl : dr, maxx = dl < dr ? dr : dl, miny = dt < db ? dt : db, maxy = dt < db ? db : dt;
        if (g->size == RS_EXPLICIT) {
          rx = g->rx.pct * w + g->rx.len;
          ry = g->circle ? rx : g->ry.pct * h + g->ry.len;
        }
        else if (g->circle) {
          double cmin = glaypaint__sqrt(minx * minx + miny * miny), cmax = glaypaint__sqrt(maxx * maxx + maxy * maxy);
          switch (g->size) {
            case RS_CLOSEST_SIDE: rx = minx < miny ? minx : miny; break;
            case RS_FARTHEST_SIDE: rx = maxx > maxy ? maxx : maxy; break;
            case RS_CLOSEST_CORNER: rx = cmin; break;
            default: rx = cmax; break;
          }
          ry = rx;
        }
        else {
          const double root2 = 1.4142135623730951;
          switch (g->size) {
            case RS_CLOSEST_SIDE: rx = minx; ry = miny; break;
            case RS_FARTHEST_SIDE: rx = maxx; ry = maxy; break;
            case RS_CLOSEST_CORNER: rx = minx * root2; ry = miny * root2; break;
            default: rx = maxx * root2; ry = maxy * root2; break;
          }
        }
      }
      (void)ax;
      (void)ay;
      /* A zero radius is a very thin ellipse (CSS Images 3, 3.2.1), not a missing gradient. */
      if (rx <= 0 || ry <= 0) {
        if (rx <= 0 && ry <= 0) {
          rx = 0.01;
          ry = 1.0e6;
        }
        else if (rx <= 0) {
          rx = 0.01;
        }
        else {
          ry = 0.01;
        }
      }
      L = rx;
      den = rx;
      sg.kind = GSHSCENE_GRADIENT_RADIAL;
      sg.r0 = 0;
      sg.r1 = 1;
      {
        const double lin[4] = {rx, 0, 0, ry};
        const double t[2] = {cx, cy};
        gr = gshgeom_map_from_matrix(2, lin, t, &sg.map);
        if (gr != GSHGEOM_OK) {
          return GLAYPAINT_ERR_INTERNAL;
        }
      }
      break;
    }
    default:
      cx = g->at[0].pct * w + g->at[0].len;
      cy = g->at[1].pct * h + g->at[1].len;
      sg.kind = GSHSCENE_GRADIENT_SWEEP;
      sg.center[0] = cx;
      sg.center[1] = cy;
      sg.angle_unit = GSHGEOM_ANGLE_DEGREES;
      sg.a0 = g->from - 90.0;
      sg.a1 = sg.a0 + 360.0;
      L = 1;
      den = 1;
      break;
  }
  sg.extend = g->repeating ? GSHSCENE_EXTEND_REPEAT : GSHSCENE_EXTEND_PAD;
  sg.space = g->space;
  sg.premultiplied = 1;

  /* Positions: written ones, then the fixing up of CSS Images 3, 3.4.3. */
  r = painter->allocator.calloc_fn(painter->allocator.ctx, n, sizeof *r);
  if (!r) {
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; i < n; i++) {
    memcpy(r[i].rgba, g->stops[i].rgba, sizeof r[i].rgba);
    r[i].hint = g->stops[i].hint;
    if (g->stops[i].pos) {
      if (!stop_pos(g, g->stops[i].pos, L, &r[i].pos)) {
        rr = glaypaint_report_refuse(s->report, "gradient-stop-position", "5.4.1");
        goto done;
      }
      r[i].has_pos = true;
    }
  }
  if (!r[0].has_pos) {
    r[0].pos = 0;
    r[0].has_pos = true;
  }
  if (!r[n - 1].has_pos) {
    r[n - 1].pos = L;
    r[n - 1].has_pos = true;
  }
  {
    double run = r[0].pos;
    for (size_t i = 1; i < n; i++) {
      if (r[i].has_pos) {
        if (r[i].pos < run) {
          r[i].pos = run;
        }
        run = r[i].pos;
      }
    }
    for (size_t i = 1; i + 1 < n; i++) {
      if (!r[i].has_pos) {
        size_t j = i;
        double a = r[i - 1].pos, b;
        while (!r[j].has_pos) {
          j++;
        }
        b = r[j].pos;
        for (size_t k = i; k < j; k++) {
          r[k].pos = a + (b - a) * (double)(k - (i - 1)) / (double)(j - (i - 1));
          r[k].has_pos = true;
        }
        i = j;
      }
    }
  }
  for (size_t i = 0; i < n; i++) {
    hints += r[i].hint ? 1 : 0;
  }
  out = painter->allocator.calloc_fn(painter->allocator.ctx, n + hints * HINT_STEPS + 2, sizeof *out);
  if (!out) {
    rr = GLAYPAINT_ERR_OOM;
    goto done;
  }
  {
    double max_dev = 0;
    for (size_t i = 0; i < n; i++) {
      if (r[i].hint) {
        continue;
      }
      if (i > 0 && r[i - 1].hint) {
        const RStop * A = &r[i - 2], * H = &r[i - 1], * B = &r[i];
        double span = B->pos - A->pos, hp = span > 0 ? (H->pos - A->pos) / span : 0.5;
        if (g->space_set) {
          if (!hint_refused) {
            hint_refused = true;
            glaypaint_report_refuse(s->report, "gradient-hint-space", "5.7");
          }
        }
        else if (span > 0 && hp <= 0) {
          /* The color is B's at once: B's own stop follows at the same place. */
          for (int c4 = 0; c4 < 4; c4++) {
            out[outn].color.rgba[c4] = B->rgba[c4];
          }
          out[outn].color.kind = GSHSCENE_PAINT_SOLID;
          out[outn].offset = A->pos / den;
          outn++;
        }
        else if (span > 0 && hp >= 1) {
          for (int c4 = 0; c4 < 4; c4++) {
            out[outn].color.rgba[c4] = A->rgba[c4];
          }
          out[outn].color.kind = GSHSCENE_PAINT_SOLID;
          out[outn].offset = B->pos / den;
          outn++;
        }
        else if (span > 0 && !(hp > 0.4999999999 && hp < 0.5000000001)) {
          double k = ln_(0.5) / ln_(hp), pa[4], pb[4];
          premul(A->rgba, pa);
          premul(B->rgba, pb);
          /* Below the midpoint exponent one the curve climbs steeply from its start, so the samples are packed there (the cube of
             an even step); above it the curve is smooth and the steps are even. */
          int pw = k < 1 ? 3 : 1;
          double prev_t = 0, prev_w = 0;
          for (int st = 1; st <= HINT_STEPS; st++) {
            double sf = (double)st / HINT_STEPS, sm = ((double)st - 0.5) / HINT_STEPS, t = sf, tm = sm, wgt, wm, m[4], u[4];
            for (int e = 1; e < pw; e++) {
              t *= sf;
              tm *= sm;
            }
            wgt = st == HINT_STEPS ? 1 : exp_(k * ln_(t));
            wm = exp_(k * ln_(tm));
            {
              /* The midpoint of the parameter step is not the midpoint of the chord's span: measure at the chord's own middle. */
              double tc = (prev_t + t) / 2, wc = exp_(k * ln_(tc)), dev = wc - (prev_w + wgt) / 2;
              (void)wm;
              if (dev < 0) dev = -dev;
              if (dev > max_dev) max_dev = dev;
            }
            prev_t = t;
            prev_w = wgt;
            if (st == HINT_STEPS) {
              break;
            }
            for (int c4 = 0; c4 < 4; c4++) {
              m[c4] = pa[c4] + (pb[c4] - pa[c4]) * wgt;
            }
            unpremul(m, u);
            for (int c4 = 0; c4 < 4; c4++) {
              out[outn].color.rgba[c4] = u[c4];
            }
            out[outn].color.kind = GSHSCENE_PAINT_SOLID;
            out[outn].offset = (A->pos + span * t) / den;
            outn++;
          }
          glaypaint_report_note(s->report, GLAYPAINT_DIAGNOSTIC_APPROXIMATION, max_dev,
              "a gradient color hint is drawn as stops, each segment straight");
        }
      }
      for (int c4 = 0; c4 < 4; c4++) {
        out[outn].color.rgba[c4] = r[i].rgba[c4];
      }
      out[outn].color.kind = GSHSCENE_PAINT_SOLID;
      out[outn].offset = r[i].pos / den;
      outn++;
    }
  }
  if (g->space_set) {
    for (size_t i = 0; i < outn; i++) {
      out[i].color.space.primaries = GCOL_PRIMARIES_SRGB;
      out[i].color.space.transfer = GCOL_TRANSFER_SRGB;
    }
  }
  /* A repeating gradient with no length to repeat is the average color of its stops (CSS Images 3, 3.5). */
  if (g->repeating && outn > 0 && !(out[outn - 1].offset - out[0].offset > 0)) {
    double acc[4] = {0, 0, 0, 0}, pm[4], avg[4];
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
      if (!r[i].hint) {
        premul(r[i].rgba, pm);
        for (int c4 = 0; c4 < 4; c4++) acc[c4] += pm[c4];
        cnt++;
      }
    }
    for (int c4 = 0; c4 < 4; c4++) acc[c4] /= (double)cnt;
    unpremul(acc, avg);
    for (int c4 = 0; c4 < 4; c4++) {
      out[0].color.rgba[c4] = out[1].color.rgba[c4] = avg[c4];
    }
    out[0].offset = 0;
    out[1].offset = 1;
    outn = 2;
    sg.extend = GSHSCENE_EXTEND_PAD;
  }
  if (g->kind == GK_CONIC && !g->repeating && sg.extend == GSHSCENE_EXTEND_PAD) {
    conic_fill_turn(out, &outn);
    sg.extend = GSHSCENE_EXTEND_REPEAT;
  }
  sg.stop_count = outn;
  sg.stops = out;
  sr = gshscene_store_intern_gradient(s->store, &sg, res);
  rr = from_scene_r(sr);
done:
  painter->allocator.free_fn(painter->allocator.ctx, out);
  painter->allocator.free_fn(painter->allocator.ctx, r);
  return rr;
}
