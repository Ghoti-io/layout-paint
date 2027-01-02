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

/* HINT_STEPS: the stops of a hint drawn along its curve. HINT_PIECES: those of one drawn as the browsers draw it. */
enum { HINT_STEPS = 256, HINT_PIECES = 9, STOPS_MAX = 4096 };

typedef enum GradKind { GK_LINEAR, GK_RADIAL, GK_CONIC } GradKind;
typedef enum RadSize { RS_FARTHEST_CORNER = 0, RS_CLOSEST_SIDE, RS_CLOSEST_CORNER, RS_FARTHEST_SIDE, RS_EXPLICIT } RadSize;

/** A stop as written: its color, up to two positions kept as values (resolved when the box is known) or a hint. */
typedef struct SpecStop {
  double rgba[4];
  const GMARK_CSS_Value * pos; ///< NULL: no position written.
  bool hint;                   ///< A color hint: `pos` is its position and `rgba` is unused.
  GMARK_CSS_Color_Value value; ///< The color in the space the standard computes it in, unmapped: what is interpolated.
  bool legacy;                 ///< Written as sRGB in the old syntax (a keyword, hex, `rgb()`, `hsl()`, `hwb()`).
} SpecStop;

struct GLAYPAINT_GradientSpec {
  GLAYPAINT_Painter * painter;
  GradKind kind;
  bool repeating;
  double zoom;
  /* linear */
  bool to_corner_or_side;
  bool corner_to_corner; /* a -webkit- corner: the line runs from that corner to the opposite one, no magic angle */
  double dir_x, dir_y;     ///< For `to ...`: the direction as a ratio to the box (side: unit; corner: (h, w) pattern), see below.
  int to_sx, to_sy;        ///< -1, 0, 1: the side(s) `to` names (x: left -1, right 1; y: top -1, bottom 1).
  double angle;            ///< Degrees, CSS (0 is up, clockwise).
  /* radial */
  bool circle;
  RadSize size;
  GLAYPAINT_Axis rx, ry;   ///< Explicit radii: `pct` of the box width (x) or height (y), plus `len`.
  /* radial and conic */
  GLAYPAINT_Axis at[2];
  const GMARK_CSS_Value * at_calc[4]; ///< The words of the position where one is a calculation with a percentage, read once the box is known.
  size_t at_count;                    ///< How many; 0 where `at` holds it.
  double from;             ///< Conic: the starting angle in degrees.
  /* all */
  GSHSCENE_Color_Space space;
  bool space_set;
  bool has_in;                    ///< `in <space>` was written.
  GMARK_CSS_Color_Space mix_space; ///< The interpolation space of the draft (Color 4, "Interpolation").
  GMARK_CSS_Hue_Method hue;
  bool sampled;                   ///< The scene cannot interpolate the line itself: see sample_line().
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
  /* Under half the smallest number a double holds, e^y is 0; the halvings below are as many as y is large, and a hint at
     one end of a long segment makes y a thousand million. */
  if (y < -746) {
    return 0;
  }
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

/** Whether a color value is written in the syntax that predates color spaces, which keeps a gradient interpolating in sRGB. */
static bool is_legacy(const GMARK_CSS_Value * v) {
  const GMARK_CSS_Color * c;
  if (!v || v->kind != GMARK_CSS_VAL_COLOR || !(c = v->color)) {
    return true; /* `transparent`, `currentcolor` as a keyword */
  }
  if (c->kind == GMARK_CSS_COLOR_KEYWORD || c->kind == GMARK_CSS_COLOR_HEX) {
    return true;
  }
  return c->kind == GMARK_CSS_COLOR_FUNCTION && !c->origin &&
      (c->function == GMARK_CSS_COLOR_FN_RGB || c->function == GMARK_CSS_COLOR_FN_HSL || c->function == GMARK_CSS_COLOR_FN_HWB);
}

/** `in <space> [<hue> hue]` of a gradient: the space, the hue method and whether the scene can interpolate there. */
static bool parse_space(const GLAYPAINT_Tok * toks, size_t n, size_t * at, GLAYPAINT_GradientSpec * g) {
  GLAYPAINT_MixSpace m;
  if (!glaypaint__read_mix_space(toks, n, at, &m)) {
    return false;
  }
  g->space = m.scene;
  g->space_set = g->space.primaries != 0;
  g->has_in = true;
  g->mix_space = m.space;
  g->hue = m.hue;
  g->sampled = !m.scene_has;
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
    return t->v->kind == GMARK_CSS_VAL_PERCENTAGE || (t->v->flags & GMARK_CSS_VFLAG_MATH) || glaypaint__read_angle_degrees(t->v, &d);
  }
  return is_lp_tok(t);
}

/** A radius: a length, or a percentage of the box (kept as a fraction); a calculation with a percentage is not read. */
static bool read_radius(const GMARK_CSS_Value * v, double zoom, GLAYPAINT_Axis * out) {
  double px;
  if (v->kind == GMARK_CSS_VAL_PERCENTAGE && !(v->flags & GMARK_CSS_VFLAG_MATH)) {
    out->pct = v->number / 100.0;
    out->len = 0;
    return v->number >= 0;
  }
  if ((v->flags & GMARK_CSS_VFLAG_MATH_PERCENT) || !glaypaint__read_length(v, zoom, 0, &px) || px < 0) {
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

/* The position after `at`, into the gradient's center. Read into a local: GCC under -fsanitize=thread loses the size of
 * `g->at` and refuses the direct call (-Werror=stringop-overflow). */
static bool read_center(const GLAYPAINT_Tok * toks, size_t n, size_t * at, double zoom, const double basis[2],
    GLAYPAINT_GradientSpec * g) {
  const double some[2] = {100, 100};
  GLAYPAINT_Axis center[2];
  size_t from = *at;
  g->at_count = 0;
  if (glaypaint__read_position(toks, n, at, zoom, basis, center)) {
    memcpy(g->at, center, sizeof center);
    return true;
  }
  if (!glaypaint__read_position(toks, n, at, zoom, some, center) || *at - from > 4) {
    return false;
  }
  for (size_t i = from; i < *at; i++) {
    g->at_calc[g->at_count++] = toks[i].v;
  }
  return true;
}

/**
 * The first arguments of a -webkit- gradient (css3-images-20110217 5.1.1 and 5.2.1, which the Compatibility Standard
 * names for the four prefixed functions). A linear one has the side or corner the line starts at, or an angle counted
 * counterclockwise from east. A radial one has a position without `at`, then a shape and a size or two radii, each
 * ended by a comma. @p at is left on the last comma read, or at 0 when the arguments are color stops alone.
 *
 * @return false on a form that draws nothing.
 */
static bool read_legacy_config(const GLAYPAINT_Tok * toks, size_t n, size_t * at, double zoom, GLAYPAINT_GradientSpec * g) {
  const double unknown[2] = {NAN, NAN}; /* no box yet; a negative basis is a real one */
  double d;
  if (n == 0 || is_color_tok(&toks[0])) {
    return true;
  }
  if (g->kind == GK_LINEAR) {
    if (toks[0].v && glaypaint__read_turn_degrees(toks[0].v, &d)) {
      g->angle = 90 - d;
      *at = 1;
      return true;
    }
    g->to_sx = g->to_sy = 0;
    for (; *at < n && !toks[*at].comma; (*at)++) {
      if (glaypaint__tok_is(&toks[*at], "left") && g->to_sx == 0) g->to_sx = 1;
      else if (glaypaint__tok_is(&toks[*at], "right") && g->to_sx == 0) g->to_sx = -1;
      else if (glaypaint__tok_is(&toks[*at], "top") && g->to_sy == 0) g->to_sy = 1;
      else if (glaypaint__tok_is(&toks[*at], "bottom") && g->to_sy == 0) g->to_sy = -1;
      else return false;
    }
    g->to_corner_or_side = true;
    g->corner_to_corner = true;
    return *at > 0;
  }
  if (!read_center(toks, n, at, zoom, unknown, g)) {
    *at = 0; /* no position: a shape, a size */
  }
  if (*at > 0) {
    if (*at >= n || !toks[*at].comma) {
      return false;
    }
    if (*at + 1 < n && is_color_tok(&toks[*at + 1])) {
      return true;
    }
    (*at)++;
  }
  if (*at + 1 < n && is_lp_tok(&toks[*at]) && !toks[*at + 1].comma) {
    if (!is_lp_tok(&toks[*at + 1]) || !read_radius(toks[*at].v, zoom, &g->rx) || !read_radius(toks[*at + 1].v, zoom, &g->ry)) {
      return false;
    }
    g->size = RS_EXPLICIT;
    *at += 2;
    return true;
  }
  {
    bool saw_shape = false, saw_size = false;
    for (; *at < n && !toks[*at].comma; (*at)++) {
      const GLAYPAINT_Tok * t = &toks[*at];
      if (!saw_shape && (glaypaint__tok_is(t, "circle") || glaypaint__tok_is(t, "ellipse"))) {
        g->circle = glaypaint__tok_is(t, "circle");
        saw_shape = true;
      }
      else if (!saw_size && (glaypaint__tok_is(t, "closest-side") || glaypaint__tok_is(t, "contain"))) {
        g->size = RS_CLOSEST_SIDE;
        saw_size = true;
      }
      else if (!saw_size && (glaypaint__tok_is(t, "farthest-corner") || glaypaint__tok_is(t, "cover"))) {
        g->size = RS_FARTHEST_CORNER;
        saw_size = true;
      }
      else if (!saw_size && (glaypaint__tok_is(t, "closest-corner") || glaypaint__tok_is(t, "farthest-side"))) {
        g->size = glaypaint__tok_is(t, "closest-corner") ? RS_CLOSEST_CORNER : RS_FARTHEST_SIDE;
        saw_size = true;
      }
      else {
        return false;
      }
    }
    return true;
  }
}

GLAYPAINT_Result glaypaint__gradient_parse(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom,
    const GMARK_CSS_Value * fn, GLAYPAINT_GradientSpec ** out, bool * refused) {
  GLAYPAINT_Painter * painter = s->painter;
  GLAYPAINT_GradientSpec * g = NULL;
  GLAYPAINT_Tok * toks = NULL;
  size_t n = 0, at = 0, cap = 0;
  GLAYPAINT_Result r;
  bool legacy = false;
  bool bad = false, has_config;
  const double unknown[2] = {NAN, NAN}; /* no box yet; a negative basis is a real one */
  const char * refuse_what = NULL, * refuse_owner = "5.7.1";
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
  {
    GMARK_CSS_Value plain = *fn; /* the name without the prefix of an old WebKit gradient */
    legacy = fn->text.length > 8 && memcmp(fn->text.data, "-webkit-", 8) == 0;
    if (legacy) {
      plain.text.data += 8;
      plain.text.length -= 8;
    }
    g->repeating = plain.text.length > 9 && memcmp(plain.text.data, "repeating", 9) == 0;
    g->kind = name_is(&plain, "linear-gradient") || name_is(&plain, "repeating-linear-gradient")   ? GK_LINEAR
              : name_is(&plain, "radial-gradient") || name_is(&plain, "repeating-radial-gradient") ? GK_RADIAL
                                                                                                    : GK_CONIC;
  }
  g->angle = 180; /* `to bottom` */
  g->circle = false;
  g->size = RS_FARTHEST_CORNER;
  g->at[0].pct = g->at[1].pct = 0.5;
  has_config = !legacy && n > 0 && !is_color_tok(&toks[0]);
  if (legacy && n > 0 && !is_color_tok(&toks[0])) {
    bad = !read_legacy_config(toks, n, &at, zoom, g) || at >= n || !toks[at].comma;
    if (!bad) {
      at++; /* the comma */
    }
  }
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
        else if (t->v && glaypaint__read_turn_degrees(t->v, &d)) {
          g->angle = d;
          g->to_corner_or_side = false;
          at++;
        }
        else {
          bad = true;
        }
      }
      else if (g->kind == GK_CONIC) {
        if (glaypaint__tok_is(t, "from") && at + 1 < n && toks[at + 1].v && glaypaint__read_turn_degrees(toks[at + 1].v, &d)) {
          g->from = d;
          at += 2;
        }
        else if (glaypaint__tok_is(t, "at") && !saw_at) {
          at++;
          saw_at = true;
          if (!read_center(toks, n, &at, zoom, unknown, g)) bad = true;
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
          if (!read_radius(t->v, zoom, &g->rx)) {
            bad = true;
            break;
          }
          at++;
          if (at < n && !toks[at].comma && is_lp_tok(&toks[at])) {
            if (g->circle || !read_radius(toks[at].v, zoom, &g->ry)) {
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
          if (!read_center(toks, n, &at, zoom, unknown, g)) bad = true;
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
      GLAYPAINT_ColorKind ck = glaypaint__read_color(s->painter, style, toks[at].v, st.rgba);
      if (ck == GLAYPAINT_COLOR_OK) {
        ck = glaypaint__color_value(s->painter, style, toks[at].v, &st.value);
        st.legacy = is_legacy(toks[at].v);
      }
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
  if (!bad) {
    /* Which color line the scene cannot draw from the stops themselves (it interpolates in sRGB or one of four other RGB
       spaces, and only colors it holds): a space it lacks, a hue method, colors written in the newer syntax with no space named
       (Oklab then), a color outside sRGB, one with a component of `none`, which is another color to each neighbor, or a hint in a
       named space. Such a line is sampled (see sample_line()). */
    bool all_legacy = true, outside = false, hinted = false, missing = false;
    for (size_t i = 0; i < g->stop_count; i++) {
      const SpecStop * p = &g->stops[i];
      double c[4];
      if (p->hint) {
        hinted = true;
        continue;
      }
      all_legacy = all_legacy && p->legacy;
      for (int k = 0; k < 4; k++) {
        missing = missing || p->value.missing[k];
      }
      if (gmark_css_color_value_convert(&p->value, GMARK_CSS_SPACE_SRGB, GMARK_CSS_GAMUT_NONE, c) == GMARK_CSS_OK) {
        for (int k = 0; k < 3; k++) {
          outside = outside || c[k] < -1e-6 || c[k] > 1.0 + 1e-6;
        }
      }
    }
    if (!g->has_in) {
      g->mix_space = all_legacy ? GMARK_CSS_SPACE_SRGB : GMARK_CSS_SPACE_OKLAB;
      g->sampled = !all_legacy;
    }
    g->sampled = g->sampled || g->hue == GMARK_CSS_HUE_LONGER || g->hue == GMARK_CSS_HUE_INCREASING ||
        g->hue == GMARK_CSS_HUE_DECREASING || outside || missing || (hinted && g->space_set);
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
  GMARK_CSS_Color_Value value;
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
    if (v->math) {
      /* An <angle-percentage>: a percentage is of one turn (CSS Images 4, "Conic Gradients"). */
      GMARK_CSS_Math_Env env;
      bool resolved = false;
      memset(&env, 0, sizeof env);
      env.has_percent_basis = true;
      env.percent_basis = 360.0;
      if (gmark_css_math_resolve(v->math, &env, NULL, &d, &resolved) == GMARK_CSS_OK && resolved && d > -1e9 && d < 1e9) {
        *out = d / 360.0;
        return true;
      }
    }
    return false;
  }
  return glaypaint__read_length(v, g->zoom, basis, out);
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

/** A hint this close to one of its stops, as a part of the whole color line, is drawn along the curve the text gives:
    inside it the pinned browsers part (one draws the straight pieces, the other a hard stop), outside it they agree
    (PROBES.md section 8). */
#define HINT_AT_END (1.0 / 4096.0)

static bool hint_near_end(double hp, double span_of_line) {
  return (hp < 0.5 ? hp : 1 - hp) * span_of_line < HINT_AT_END;
}

/** The places, as parts of the segment, of the stops both pinned browsers draw a hint at `hp` with, each of the curve's
    color there, straight between: on the longer side of the hint the hint itself and six more, thirteenths of that side
    apart, and on the shorter side its two thirds (measured, PROBES.md section 8). CSS Images has the curve itself. */
static void hint_pieces(double hp, double t[HINT_PIECES]) {
  int n = 0;
  if (hp > 0.5) {
    for (int i = 7; i <= 13; i++) {
      t[n++] = hp * i / 13.0;
    }
    t[n++] = hp + (1 - hp) / 3;
    t[n++] = hp + (1 - hp) * 2 / 3;
  }
  else {
    t[n++] = hp / 3;
    t[n++] = hp * 2 / 3;
    for (int i = 0; i <= 6; i++) {
      t[n++] = hp + (1 - hp) * i / 13.0;
    }
  }
}

/* One segment of a sampled color line: the two colors, the space and hue they mix in, and the exponent of a hint. */
typedef struct Segment {
  const GLAYPAINT_GradientSpec * g;
  const RStop * a, * b;
  double k; ///< 1: no hint.
} Segment;

typedef struct Line {
  const GLAYPAINT_Painter * painter;
  GSHSCENE_Gradient_Stop * stops;
  size_t count, cap;
  double max_dev;
} Line;

static GLAYPAINT_Result line_push(Line * l, double offset, const double rgba[4]) {
  if (l->count + 2 >= l->cap) { /* room for the two conic_fill_turn() may add */
    size_t cap = l->cap ? l->cap * 2 : 64;
    GSHSCENE_Gradient_Stop * q = l->painter->allocator.realloc_fn(l->painter->allocator.ctx, l->stops, cap * sizeof *q);
    if (!q) {
      return GLAYPAINT_ERR_OOM;
    }
    l->stops = q;
    l->cap = cap;
  }
  memset(&l->stops[l->count], 0, sizeof l->stops[0]);
  l->stops[l->count].color.kind = GSHSCENE_PAINT_SOLID;
  memcpy(l->stops[l->count].color.rgba, rgba, 4 * sizeof *rgba);
  l->stops[l->count++].offset = offset;
  return GLAYPAINT_OK;
}

/** The color at parameter `t` of a segment, sRGB and mapped into the target's gamut (CSS Color 4: interpolate, then map). */
static GLAYPAINT_Result segment_color(const Segment * s, GMARK_CSS_Gamut gamut, double t, double rgba[4]) {
  GMARK_CSS_Color_Value m;
  const double w = t <= 0 ? 0 : t >= 1 ? 1 : s->k == 1 ? t : exp_(s->k * ln_(t));
  if (gmark_css_color_value_mix(&s->a->value, &s->b->value, w, s->g->mix_space, s->g->hue, &m) != GMARK_CSS_OK ||
      gmark_css_color_value_convert(&m, GMARK_CSS_SPACE_SRGB, gamut, rgba) != GMARK_CSS_OK) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  return GLAYPAINT_OK;
}

/* Halve [t0, t1] until the straight (premultiplied) line between its ends is within half a level of the curve at the middle. */
static GLAYPAINT_Result segment_split(Line * l, const Segment * s, double from, double to, double t0, const double c0[4],
    double t1, const double c1[4], int depth) {
  double tm = (t0 + t1) / 2, cm[4], p0[4], p1[4], pm[4], dev = 0;
  GLAYPAINT_Result r = segment_color(s, glaypaint__gamut(l->painter), tm, cm);
  if (r != GLAYPAINT_OK) {
    return r;
  }
  premul(c0, p0);
  premul(c1, p1);
  premul(cm, pm);
  for (int k = 0; k < 4; k++) {
    double d = pm[k] - (p0[k] + p1[k]) / 2;
    d = d < 0 ? -d : d;
    dev = d > dev ? d : dev;
  }
  if (dev > 1.0 / 510.0 && depth < 8) {
    if ((r = segment_split(l, s, from, to, t0, c0, tm, cm, depth + 1)) != GLAYPAINT_OK) {
      return r;
    }
    return segment_split(l, s, from, to, tm, cm, t1, c1, depth + 1);
  }
  l->max_dev = dev > l->max_dev ? dev : l->max_dev;
  /* The ends are the stops' own offsets to the bit: a sum of them rounded would step back from the next segment's start. */
  return line_push(l, t1 >= 1 ? to : from + (to - from) * t1, c1);
}

/** The color line of a gradient the scene cannot interpolate itself, as stops close enough that a straight line between
    neighbors in sRGB follows it. */
static GLAYPAINT_Result sample_line(Line * l, const GLAYPAINT_GradientSpec * g, const RStop * r, size_t n, double den) {
  const GMARK_CSS_Gamut gamut = glaypaint__gamut(l->painter);
  const RStop * prev = NULL, * hint = NULL;
  GLAYPAINT_Result rr = GLAYPAINT_OK;
  for (size_t i = 0; i < n && rr == GLAYPAINT_OK; i++) {
    double c[4];
    Segment s;
    if (r[i].hint) {
      hint = &r[i];
      continue;
    }
    s.g = g;
    s.a = prev;
    s.b = &r[i];
    s.k = 1;
    if (!prev || !(r[i].pos - prev->pos > 0)) {
      s.a = &r[i];
      if ((rr = segment_color(&s, gamut, 0, c)) == GLAYPAINT_OK) {
        rr = line_push(l, r[i].pos / den, c);
      }
    }
    else {
      const double from = prev->pos / den, to = r[i].pos / den;
      double hp = hint ? (hint->pos - prev->pos) / (r[i].pos - prev->pos) : 0.5;
      if (hp <= 0 || hp >= 1) {
        /* The hint is at an end: one color throughout the segment, the other's at once. */
        if ((rr = segment_color(&s, gamut, hp <= 0 ? 1 : 0, c)) == GLAYPAINT_OK &&
            (rr = line_push(l, from, c)) == GLAYPAINT_OK && (rr = line_push(l, to, c)) == GLAYPAINT_OK) {
          rr = segment_color(&s, gamut, 1, c);
          if (rr == GLAYPAINT_OK) {
            rr = line_push(l, to, c);
          }
        }
      }
      else {
        double c0[4], c1[4], t0 = 0;
        if (!(hp > 0.4999999999 && hp < 0.5000000001)) {
          s.k = ln_(0.5) / ln_(hp);
        }
        rr = segment_color(&s, gamut, 0, c0);
        /* A stop with a missing component has the one of the color it is mixed with (CSS Color 4, 12.2), so where the two around it
           differ it is one color at this segment's start and another at the end of the one before. */
        if (rr == GLAYPAINT_OK && l->count && memcmp(l->stops[l->count - 1].color.rgba, c0, sizeof c0) != 0) {
          rr = line_push(l, from, c0);
        }
        /* Sixteen pieces to start with, so that a curve that returns to its own chord at the middle is still seen. With a hint
           at an end all of the change is there, too narrow for halving to find: the pieces are then equal steps of the weight. */
        const bool at_end = s.k != 1 && hint_near_end(hp, to - from);
        const int pieces = at_end ? 64 : 16;
        for (int k = 1; k <= pieces && rr == GLAYPAINT_OK; k++) {
          const double t1 = at_end && k < pieces ? exp_(ln_((double)k / pieces) / s.k) : (double)k / pieces;
          if ((rr = segment_color(&s, gamut, t1, c1)) == GLAYPAINT_OK) {
            rr = segment_split(l, &s, from, to, t0, c0, t1, c1, 0);
          }
          memcpy(c0, c1, sizeof c0);
          t0 = t1;
        }
      }
    }
    prev = &r[i];
    hint = NULL;
  }
  return rr;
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
  double least = 0.015625; /* a repeated length no device shows the colors of: a part of a pixel, or of a turn */
  bool flat = false;
  GLAYPAINT_Result rr = GLAYPAINT_OK;
  GSHSCENE_Result sr;
  GSHGEOM_Result gr;
  GLAYPAINT_Axis center[2];
  *res = NULL;
  memset(&sg, 0, sizeof sg);
  gshgeom_map_identity(2, &sg.map);
  memcpy(center, g->at, sizeof center);
  if (g->at_count) {
    const double box[2] = {w, h};
    GLAYPAINT_Tok toks[4];
    size_t read = 0;
    memset(toks, 0, sizeof toks);
    for (size_t i = 0; i < g->at_count; i++) {
      toks[i].v = g->at_calc[i];
    }
    if (!glaypaint__read_position(toks, g->at_count, &read, g->zoom, box, center)) {
      return glaypaint_report_refuse(s->report, "gradient-position", "5.4.2");
    }
  }

  /* The geometry fixes the length percentages and offsets are of. */
  switch (g->kind) {
    case GK_LINEAR: {
      double dx, dy, c, sn, len;
      if (g->to_corner_or_side) {
        if (g->to_sx != 0 && g->to_sy != 0 && g->corner_to_corner) {
          dx = g->to_sx * w;
          dy = g->to_sy * h;
        }
        else if (g->to_sx != 0 && g->to_sy != 0) {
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
      cx = center[0].pct * w + center[0].len;
      cy = center[1].pct * h + center[1].len;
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
      /* A radius of zero (CSS Images 3, "Degenerate Radial Gradients"): a very small circle, an ellipse very high and thin, or one
         very wide and flat, whose gradient line its stops then cross in no height at all. */
      if (rx <= 0 && ry <= 0 && g->circle) {
        rx = ry = 0.01;
      }
      else if (rx <= 0) {
        rx = 0.01;
        ry = 1.0e6;
      }
      else if (ry <= 0) {
        rx = 1.0e6;
        ry = 0.01;
        flat = true;
      }
      /* A radius or a center may be any length (`calc(infinity * 1px)`): past any picture's size it looks as at this one, and
         the map is kept invertible. */
      /* Written so that a NaN takes the small radius and the origin. */
      rx = !(rx > 0) ? 0.01 : rx > 1.0e6 ? 1.0e6 : rx;
      ry = !(ry > 0) ? 0.01 : ry > 1.0e6 ? 1.0e6 : ry;
      cx = !(cx > -1.0e9) ? -1.0e9 : cx > 1.0e9 ? 1.0e9 : cx;
      cy = !(cy > -1.0e9) ? -1.0e9 : cy > 1.0e9 ? 1.0e9 : cy;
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
      cx = center[0].pct * w + center[0].len;
      cy = center[1].pct * h + center[1].len;
      sg.kind = GSHSCENE_GRADIENT_SWEEP;
      sg.center[0] = cx;
      sg.center[1] = cy;
      sg.angle_unit = GSHGEOM_ANGLE_DEGREES;
      sg.a0 = g->from - 90.0;
      sg.a1 = sg.a0 + 360.0;
      L = 1;
      den = 1;
      least = 1e-6;
      break;
  }
  sg.extend_start = sg.extend_end = g->repeating ? GSHSCENE_EXTEND_REPEAT : GSHSCENE_EXTEND_PAD;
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
    r[i].value = g->stops[i].value;
    if (g->stops[i].pos) {
      if (!stop_pos(g, g->stops[i].pos, L, &r[i].pos)) {
        rr = glaypaint_report_refuse(s->report, "gradient-stop-position", "5.4.2");
        goto done;
      }
      /* An infinite or enormous position (`calc(infinity * 1px)`) is taken as a very large one, and NaN as zero. */
      r[i].pos = r[i].pos > 1.0e9 ? 1.0e9 : r[i].pos >= -1.0e9 ? r[i].pos : r[i].pos < 0 ? -1.0e9 : 0;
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
  if (g->sampled) {
    Line line = {painter, NULL, 0, 0, 0};
    rr = sample_line(&line, g, r, n, den);
    out = line.stops;
    outn = line.count;
    if (rr != GLAYPAINT_OK) {
      goto done;
    }
    glaypaint_report_note(s->report, GLAYPAINT_DIAGNOSTIC_APPROXIMATION, line.max_dev,
        "a gradient's interpolation is drawn as stops, each segment straight in sRGB");
    sg.space.primaries = GCOL_PRIMARIES_SRGB;
    sg.space.transfer = GCOL_TRANSFER_SRGB;
    sg.space.gamma = 0;
  }
  else if (!(out = painter->allocator.calloc_fn(painter->allocator.ctx, n + hints * HINT_STEPS + 2, sizeof *out))) {
    rr = GLAYPAINT_ERR_OOM;
    goto done;
  }
  else {
    double max_dev = 0;
    for (size_t i = 0; i < n; i++) {
      if (r[i].hint) {
        continue;
      }
      if (i > 0 && r[i - 1].hint) {
        const RStop * A = &r[i - 2], * H = &r[i - 1], * B = &r[i];
        double span = B->pos - A->pos, hp = span > 0 ? (H->pos - A->pos) / span : 0.5;
        if (span > 0 && hp <= 0) {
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
          double k = ln_(0.5) / ln_(hp), pa[4], pb[4], at[HINT_PIECES];
          premul(A->rgba, pa);
          premul(B->rgba, pb);
          const bool at_end = hint_near_end(hp, span / den);
          const int pieces = at_end ? HINT_STEPS - 1 : HINT_PIECES;
          if (!at_end) {
            hint_pieces(hp, at);
          }
          double prev_t = 0, prev_w = 0;
          for (int st = 0; st <= pieces; st++) {
            /* The last turn is B's own end, which only the deviation wants. Along the curve the steps are equal in weight, so
               no piece is more than one step from it however narrow the change is. */
            double t = 1, wgt = 1, m[4], u[4];
            if (st < pieces) {
              t = at_end ? exp_(ln_((double)(st + 1) / HINT_STEPS) / k) : at[st];
              wgt = at_end ? (double)(st + 1) / HINT_STEPS : exp_(k * ln_(t));
            }
            for (int part = 1; part < 4 && t > prev_t; part++) {
              const double tc = prev_t + (t - prev_t) * part / 4;
              double dev = exp_(k * ln_(tc)) - (prev_w + (wgt - prev_w) * part / 4);
              dev = dev < 0 ? -dev : dev;
              max_dev = dev > max_dev ? dev : max_dev;
            }
            prev_t = t;
            prev_w = wgt;
            if (st == pieces) {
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
  /* A repeating gradient whose first and last stops are at one place is the last one's color, in both pinned browsers and in the tests
     of web-platform-tests; CSS Images 3, 3.5 has it be the average color, as it has one whose stops are too near for any device to
     show, which is drawn so. */
  if (g->repeating && outn > 0 && (!(r[n - 1].pos - r[0].pos >= least) || flat)) {
    const double total = r[n - 1].pos - r[0].pos;
    double acc[4] = {0, 0, 0, 0}, pm[4], avg[4];
    if (total > 0) {
      const size_t none = (size_t)-1;
      for (size_t i = 0, was = none; i < n; i++) {
        if (r[i].hint) {
          continue;
        }
        if (was != none) {
          const double weight = (r[i].pos - r[was].pos) / total / 2;
          premul(r[was].rgba, pm);
          for (int c4 = 0; c4 < 4; c4++) acc[c4] += pm[c4] * weight;
          premul(r[i].rgba, pm);
          for (int c4 = 0; c4 < 4; c4++) acc[c4] += pm[c4] * weight;
        }
        was = i;
      }
      unpremul(acc, avg);
    }
    else {
      memcpy(avg, r[n - 1].rgba, sizeof avg);
    }
    for (int c4 = 0; c4 < 4; c4++) {
      out[0].color.rgba[c4] = out[1].color.rgba[c4] = avg[c4];
    }
    out[0].offset = 0;
    out[1].offset = 1;
    outn = 2;
    sg.extend_start = sg.extend_end = GSHSCENE_EXTEND_PAD;
  }
  if (g->kind == GK_CONIC && !g->repeating && sg.extend_start == GSHSCENE_EXTEND_PAD) {
    conic_fill_turn(out, &outn);
    sg.extend_start = sg.extend_end = GSHSCENE_EXTEND_REPEAT;
  }
  if (g->space_set || sg.space.primaries != 0) {
    for (size_t i = 0; i < outn; i++) {
      out[i].color.space.primaries = GCOL_PRIMARIES_SRGB;
      out[i].color.space.transfer = GCOL_TRANSFER_SRGB;
    }
  }
  /* Last: the stops the repeating and conic rules above make carry no space of their own. */
  glaypaint__label_space(painter, &sg.space);
  for (size_t i = 0; i < outn; i++) {
    glaypaint__label_paint(painter, out[i].color.rgba, &out[i].color.space);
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
