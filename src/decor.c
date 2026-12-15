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
 * Text decorations: underline, overline and line-through in the five styles (CSS Text Decoration 4, 2.1 to 2.8), their
 * thickness and position, and the interruption of a line at the ink of the glyphs it crosses.
 *
 * The geometry along the line is layout-inline's (glay_text_decoration_layout(): the stretch a decoration covers, with the
 * gaps skip-ink leaves). Across the line it is the pinned Chromium's, because the specification leaves the used thickness
 * and position of an `auto` line to the user agent and the two pinned browsers differ there (tools/pixels/PROBES.md,
 * section 12): in device pixels, from the face's ascent and descent rounded to whole pixels,
 *
 *   thickness  auto: the font size over ten, at least one pixel; from-font: the face's own, at least one; else the length.
 *   gap        the half of the thickness rounded up, at least one pixel.
 *   underline  the baseline plus the gap, or plus `text-underline-offset`; from-font: the face's own underline position;
 *              under: the descent and the gap below the baseline.
 *   overline   its bottom edge on the top of the ascent.
 *   through    its middle a third of the ascent above the baseline.
 *
 * A line is drawn as whole device pixel rows, its top edge rounded and its height the thickness rounded (for an `auto`
 * thickness, truncated). Along the line the edges are rounded too.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "text_internal.h"

#include <ghoti.io/font/metrics.h>
#include <ghoti.io/font/outline.h>
#include <ghoti.io/math/math.h>
#include <ghoti.io/shape-geometry/curve.h>
#include <ghoti.io/shape-geometry/shapes.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef enum DecorStyle { DECOR_SOLID, DECOR_DOUBLE, DECOR_DOTTED, DECOR_DASHED, DECOR_WAVY } DecorStyle;

typedef enum DecorPosition { POS_AUTO, POS_FROM_FONT, POS_UNDER } DecorPosition;

/** One decorating box's decoration, read from its style. */
typedef struct Decor {
  bool under, over, through;
  DecorStyle style;
  double rgba[4];
  bool thick_auto, thick_from_font;
  double thick_length;       ///< With neither: in layout px (zoomed), or a share of the font size when `thick_percent`.
  bool thick_percent;
  bool offset_auto;
  bool offset_percent;
  double offset_length;      ///< Layout px, or a share of the font size when `offset_percent`.
  DecorPosition position;
  GLAYINLINE_DecorationSkipInk skip_ink;
} Decor;

static double rnd(double v) {
  return glaypaint__snap(v);
}

/** Whether a computed list (or a lone keyword) holds the keyword. */
static bool has_word(const GMARK_CSS_Value * v, const char * word) {
  if (!v) {
    return false;
  }
  if (v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      if (glaypaint__is_keyword(&v->children[i], word)) {
        return true;
      }
    }
    return false;
  }
  return glaypaint__is_keyword(v, word);
}

/** What the style asks of a decoration; `*refused` is set where something it asks for is not drawn (and reported). */
static GLAYPAINT_Result read_decor(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, double zoom, Decor * d) {
  const GMARK_CSS_Value * v;
  const TextProps * p = &t->p;
  GLAYPAINT_ColorKind k;
  memset(d, 0, sizeof *d);
  v = gmark_css_computed_root(style, p->decoration_line);
  d->under = has_word(v, "underline");
  d->over = has_word(v, "overline");
  d->through = has_word(v, "line-through");
  if (has_word(v, "spelling-error") || has_word(v, "grammar-error")) {
    /* The user agent's own marks for a misspelling, which the pinned browsers draw by platform rules the specification does not give. */
    GLAYPAINT_Result r = t->h.refuse(t->h.user, "text-decoration-line", "5.3.1");
    if (r != GLAYPAINT_OK) {
      return r;
    }
  }
  v = gmark_css_computed_root(style, p->decoration_style);
  d->style = glaypaint__is_keyword(v, "double")   ? DECOR_DOUBLE
             : glaypaint__is_keyword(v, "dotted") ? DECOR_DOTTED
             : glaypaint__is_keyword(v, "dashed") ? DECOR_DASHED
             : glaypaint__is_keyword(v, "wavy")   ? DECOR_WAVY
                                                  : DECOR_SOLID;
  k = glaypaint__read_color(style, gmark_css_computed_root(style, p->decoration_color), d->rgba);
  if (k == GLAYPAINT_COLOR_NOT_SRGB) {
    return t->h.refuse(t->h.user, "color-space", "5.7");
  }
  if (k != GLAYPAINT_COLOR_OK) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  v = gmark_css_computed_root(style, p->decoration_thickness);
  if (glaypaint__is_keyword(v, "auto")) {
    d->thick_auto = true;
  }
  else if (glaypaint__is_keyword(v, "from-font")) {
    d->thick_from_font = true;
  }
  else {
    const GMARK_CSS_Value * one = v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1 ? &v->children[0] : v;
    if (one && one->kind == GMARK_CSS_VAL_PERCENTAGE) {
      d->thick_percent = true;
      d->thick_length = one->number / 100.0;
    }
    else if (!glaypaint__read_length(v, zoom, 1.0, 0.0, &d->thick_length)) {
      return GLAYPAINT_ERR_INTERNAL;
    }
  }
  v = gmark_css_computed_root(style, p->underline_offset);
  if (glaypaint__is_keyword(v, "auto")) {
    d->offset_auto = true;
  }
  else {
    const GMARK_CSS_Value * one = v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1 ? &v->children[0] : v;
    if (one && one->kind == GMARK_CSS_VAL_PERCENTAGE) {
      d->offset_percent = true;
      d->offset_length = one->number / 100.0;
    }
    else if (!glaypaint__read_length(v, zoom, 1.0, 0.0, &d->offset_length)) {
      return GLAYPAINT_ERR_INTERNAL;
    }
  }
  v = gmark_css_computed_root(style, p->underline_position);
  d->position = has_word(v, "under") ? POS_UNDER : has_word(v, "from-font") ? POS_FROM_FONT : POS_AUTO;
  {
    /* What a line may be pushed in from, kept clear of, or skipped over is drawn only in its initial form. */
    const char * name = NULL;
    v = gmark_css_computed_root(style, p->decoration_skip_box);
    if (v && !glaypaint__is_keyword(v, "none")) {
      name = "text-decoration-skip-box";
    }
    v = gmark_css_computed_root(style, p->decoration_skip_self);
    if (!name && v && !glaypaint__is_keyword(v, "auto")) {
      name = "text-decoration-skip-self";
    }
    v = gmark_css_computed_root(style, p->decoration_skip_spaces);
    if (!name && v && !(has_word(v, "start") && has_word(v, "end") && !has_word(v, "all") && !has_word(v, "none"))) {
      name = "text-decoration-skip-spaces";
    }
    v = gmark_css_computed_root(style, p->decoration_inset);
    if (!name && v && !glaypaint__is_keyword(v, "auto")) {
      size_t n = v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
      for (size_t i = 0; i < n; i++) {
        double len = 0;
        if (!glaypaint__read_length(v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v, zoom, 1.0, 0.0, &len) || len != 0.0) {
          name = "text-decoration-inset";
        }
      }
    }
    if (name) {
      GLAYPAINT_Result r = t->h.refuse(t->h.user, name, "5.3.1");
      if (r != GLAYPAINT_OK) {
        return r;
      }
    }
  }
  v = gmark_css_computed_root(style, p->decoration_skip_ink);
  d->skip_ink = glaypaint__is_keyword(v, "none") ? GLAYINLINE_DECORATION_SKIP_INK_NONE
                : glaypaint__is_keyword(v, "all") ? GLAYINLINE_DECORATION_SKIP_INK_ALL
                                                  : GLAYINLINE_DECORATION_SKIP_INK_AUTO;
  return GLAYPAINT_OK;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Shapes                                                                                                             */
/* ---------------------------------------------------------------------------------------------------------------- */

static GSHGEOM_Point pt(double x, double y) {
  GSHGEOM_Point p = {x, y, 0.0};
  return p;
}

static GLAYPAINT_Result from_geom(GSHGEOM_Result r) {
  return r == GSHGEOM_OK ? GLAYPAINT_OK : r == GSHGEOM_ERR_OOM ? GLAYPAINT_ERR_OOM : r == GSHGEOM_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_INTERNAL;
}

/** A disc of diameter `d` whose box begins at (x, y), four cubic arcs. */
static GSHGEOM_Result add_disc(GSHGEOM_Path * path, double x, double y, double d) {
  const double k = 0.5522847498307936 * d / 2.0, c = d / 2.0;
  GSHGEOM_Result r;
  if ((r = gshgeom_path_move_to(path, pt(x + d, y + c))) != GSHGEOM_OK) return r;
  if ((r = gshgeom_path_cubic_to(path, pt(x + d, y + c + k), pt(x + c + k, y + d), pt(x + c, y + d))) != GSHGEOM_OK) return r;
  if ((r = gshgeom_path_cubic_to(path, pt(x + c - k, y + d), pt(x, y + c + k), pt(x, y + c))) != GSHGEOM_OK) return r;
  if ((r = gshgeom_path_cubic_to(path, pt(x, y + c - k), pt(x + c - k, y), pt(x + c, y))) != GSHGEOM_OK) return r;
  if ((r = gshgeom_path_cubic_to(path, pt(x + c + k, y), pt(x + d, y + c - k), pt(x + d, y + c))) != GSHGEOM_OK) return r;
  return gshgeom_path_close(path);
}

/** One whole-row line over [x0, x1) in device px, its top row `row` and `rows` tall, in the style, into `path`. */
static GSHGEOM_Result add_dashes(GSHGEOM_Path * path, double x0, double x1, double row, double rows, DecorStyle style) {
  double len = x1 - x0;
  double dash, gap;
  long n;
  if (len <= 0) {
    return GSHGEOM_OK;
  }
  if (style == DECOR_DOTTED && rows < 4) {
    /* Square dots, as wide as the line is thick, with as much between, from the start; the last may be cut. */
    for (double x = x0; x < x1; x += 2 * rows) {
      double e = x + rows > x1 ? x1 : x + rows;
      GSHGEOM_Result r = gshgeom_path_add_rect(path, x, row, e - x, rows, 0, 0);
      if (r != GSHGEOM_OK) {
        return r;
      }
    }
    return GSHGEOM_OK;
  }
  if (style == DECOR_DOTTED) {
    dash = gap = rows;
  }
  else {
    dash = rows >= 3 ? 2 * rows : 3 * rows;
    gap = rows >= 3 ? rows : 2 * rows;
  }
  /* The nearest whole number of dashes to the line, the gaps stretched or shrunk to make the ends meet the line's. */
  n = (long)((len + gap) / (dash + gap) + 0.5);
  if (n < 2) {
    return style == DECOR_DOTTED ? add_disc(path, x0, row, rows) : gshgeom_path_add_rect(path, x0, row, len, rows, 0, 0);
  }
  gap = (len - (double)n * dash) / (double)(n - 1);
  for (long i = 0; i < n; i++) {
    double x = x0 + (double)i * (dash + gap);
    GSHGEOM_Result r = style == DECOR_DOTTED ? add_disc(path, x, row, rows) : gshgeom_path_add_rect(path, x, row, dash, rows, 0, 0);
    if (r != GSHGEOM_OK) {
      return r;
    }
  }
  return GSHGEOM_OK;
}

/** A wave along [x0, x1), `phase_x0` the x it began at, about the line `center`, as a polyline. */
static GSHGEOM_Result add_wave(GSHGEOM_Path * path, double x0, double x1, double phase_x0, double center, double amplitude,
    double period) {
  GSHGEOM_Result r;
  double step = 0.5;
  bool first = true;
  for (double x = x0;; x += step) {
    double xx = x > x1 ? x1 : x;
    double y = center + amplitude * gmath_sin(6.283185307179586 * (xx - phase_x0) / period);
    r = first ? gshgeom_path_move_to(path, pt(xx, y)) : gshgeom_path_line_to(path, pt(xx, y));
    if (r != GSHGEOM_OK) {
      return r;
    }
    first = false;
    if (xx >= x1) {
      break;
    }
  }
  return GSHGEOM_OK;
}


/* ---------------------------------------------------------------------------------------------------------------- */
/* Skipping ink                                                                                                       */
/* ---------------------------------------------------------------------------------------------------------------- */

/** x intervals, in device px, a line is to stay clear of. */
typedef struct Gaps {
  double * a;
  size_t count, cap;
  bool failed;
} Gaps;

static void gaps_add(Gaps * gp, double lo, double hi) {
  if (gp->failed) {
    return;
  }
  if (gp->count == gp->cap) {
    size_t cap = gp->cap ? gp->cap * 2 : 32;
    double * bigger = realloc(gp->a, cap * 2 * sizeof *bigger);
    if (!bigger) {
      gp->failed = true;
      return;
    }
    gp->a = bigger;
    gp->cap = cap;
  }
  gp->a[gp->count * 2] = lo;
  gp->a[gp->count * 2 + 1] = hi;
  gp->count++;
}

/** One glyph's outline, flattened to line segments in device px, and the band it is cut by. */
typedef struct InkWalk {
  Gaps * out;
  double ox, oy;       ///< The glyph origin in device px.
  double sx, sy;       ///< Device px per 26.6 outline unit, x and y (y is up in the outline).
  double y0, y1;       ///< The band, device px, y down.
  double px, py;       ///< The current point, device px.
  double sx0, sy0;     ///< The contour's start.
  double xs[3][64];
  int dir[3][64];
  size_t nx[3];
  double ys[3];
  GFNT_Result status;
} InkWalk;

static void ink_edge(InkWalk * w, double ax, double ay, double bx, double by) {
  double lo_y = ay < by ? ay : by, hi_y = ay < by ? by : ay;
  if (hi_y < w->y0 || lo_y > w->y1) {
    /* Outside the band: only the sample rows can see it, and they lie within. */
    return;
  }
  {
    /* The piece of the edge inside the band contributes its x extent. */
    double t0 = 0, t1 = 1;
    double xa, xb;
    if (by != ay) {
      double u0 = (w->y0 - ay) / (by - ay), u1 = (w->y1 - ay) / (by - ay);
      if (u0 > u1) {
        double tmp = u0;
        u0 = u1;
        u1 = tmp;
      }
      t0 = u0 > 0 ? u0 : 0;
      t1 = u1 < 1 ? u1 : 1;
    }
    xa = ax + (bx - ax) * t0;
    xb = ax + (bx - ax) * t1;
    gaps_add(w->out, xa < xb ? xa : xb, xa < xb ? xb : xa);
  }
  for (int r = 0; r < 3; r++) {
    double y = w->ys[r];
    if (((ay <= y && by > y) || (by <= y && ay > y)) && w->nx[r] < 64) {
      w->xs[r][w->nx[r]] = ax + (bx - ax) * (y - ay) / (by - ay);
      w->dir[r][w->nx[r]] = by > ay ? 1 : -1;
      w->nx[r]++;
    }
  }
}

static GFNT_Result ink_move(void * u, GFNT_Point to) {
  InkWalk * w = u;
  w->px = w->sx0 = w->ox + (double)to.x * w->sx;
  w->py = w->sy0 = w->oy - (double)to.y * w->sy;
  return GFNT_OK;
}

static GFNT_Result ink_line(void * u, GFNT_Point to) {
  InkWalk * w = u;
  double x = w->ox + (double)to.x * w->sx, y = w->oy - (double)to.y * w->sy;
  ink_edge(w, w->px, w->py, x, y);
  w->px = x;
  w->py = y;
  return GFNT_OK;
}

static GFNT_Result ink_quad(void * u, GFNT_Point c, GFNT_Point to) {
  InkWalk * w = u;
  double cx = w->ox + (double)c.x * w->sx, cy = w->oy - (double)c.y * w->sy;
  double x1 = w->ox + (double)to.x * w->sx, y1 = w->oy - (double)to.y * w->sy;
  double x0 = w->px, y0 = w->py;
  for (int i = 1; i <= 12; i++) {
    double t = i / 12.0, m = 1 - t;
    ink_edge(w, w->px, w->py, m * m * x0 + 2 * m * t * cx + t * t * x1, m * m * y0 + 2 * m * t * cy + t * t * y1);
    w->px = m * m * x0 + 2 * m * t * cx + t * t * x1;
    w->py = m * m * y0 + 2 * m * t * cy + t * t * y1;
  }
  return GFNT_OK;
}

static GFNT_Result ink_cubic(void * u, GFNT_Point c1, GFNT_Point c2, GFNT_Point to) {
  InkWalk * w = u;
  double ax = w->ox + (double)c1.x * w->sx, ay = w->oy - (double)c1.y * w->sy;
  double bx = w->ox + (double)c2.x * w->sx, by = w->oy - (double)c2.y * w->sy;
  double x1 = w->ox + (double)to.x * w->sx, y1 = w->oy - (double)to.y * w->sy;
  double x0 = w->px, y0 = w->py;
  for (int i = 1; i <= 16; i++) {
    double t = i / 16.0, m = 1 - t;
    double x = m * m * m * x0 + 3 * m * m * t * ax + 3 * m * t * t * bx + t * t * t * x1;
    double y = m * m * m * y0 + 3 * m * m * t * ay + 3 * m * t * t * by + t * t * t * y1;
    ink_edge(w, w->px, w->py, x, y);
    w->px = x;
    w->py = y;
  }
  return GFNT_OK;
}

static GFNT_Result ink_close(void * u) {
  InkWalk * w = u;
  ink_edge(w, w->px, w->py, w->sx0, w->sy0);
  w->px = w->sx0;
  w->py = w->sy0;
  return GFNT_OK;
}

/**
 * The stretches of the band [y0, y1] (device px, y down) that the run's glyphs have ink in, each widened by `dilation` on
 * both sides: the pieces of each outline inside the band and the spans a few rows of the band cross (so that a stem that
 * runs the band's height is one stretch and not two edges).
 */
static GLAYPAINT_Result ink_gaps(const GLAY_TextRun * run, const TextGlyphs * g, double dpr, double baseline, double y0, double y1,
    double dilation, Gaps * gp) {
  const GFNT_OutlineSink sink = {ink_move, ink_line, ink_quad, ink_cubic, ink_close};
  uint16_t upm = 0;
  if (gfnt_face_units_per_em(run->run->face, &upm, NULL) != GFNT_OK || !upm) {
    return GLAYPAINT_OK;
  }
  for (size_t i = 0; i < run->run->glyph_count; i++) {
    const GLAYINLINE_PlacedGlyph * p = &run->run->glyphs[i];
    GFNT_Outline * outline = NULL;
    InkWalk w;
    double scale = glaypaint__text_glyph_scale(g, p);
    size_t first = gp->count;
    if (gfnt_face_glyph_outline(run->run->face, p->glyph, run->run->variation, NULL, &outline, NULL) != GFNT_OK) {
      continue;
    }
    memset(&w, 0, sizeof w);
    w.out = gp;
    w.ox = (g->x + p->x) * dpr;
    w.oy = baseline;
    w.sx = run->run->size * dpr * scale / (double)upm / 64.0;
    w.sy = w.sx;
    w.y0 = y0;
    w.y1 = y1;
    w.ys[0] = y0 + 0.01;
    w.ys[1] = (y0 + y1) / 2.0;
    w.ys[2] = y1 - 0.01;
    (void)gfnt_outline_decompose(outline, &sink, &w, NULL);
    gfnt_outline_destroy(outline);
    for (int r = 0; r < 3; r++) {
      /* Spans of a row where the outline's winding is not zero: crossings sorted by x, the direction summed. */
      for (size_t a = 1; a < w.nx[r]; a++) {
        double x = w.xs[r][a];
        int d = w.dir[r][a];
        size_t b = a;
        while (b && w.xs[r][b - 1] > x) {
          w.xs[r][b] = w.xs[r][b - 1];
          w.dir[r][b] = w.dir[r][b - 1];
          b--;
        }
        w.xs[r][b] = x;
        w.dir[r][b] = d;
      }
      {
        int wind = 0;
        double start = 0;
        for (size_t a = 0; a < w.nx[r]; a++) {
          int before = wind;
          wind += w.dir[r][a];
          if (before == 0 && wind != 0) {
            start = w.xs[r][a];
          }
          else if (before != 0 && wind == 0) {
            gaps_add(gp, start, w.xs[r][a]);
          }
        }
      }
    }
    for (size_t k = first; k < gp->count; k++) {
      gp->a[k * 2] -= dilation;
      gp->a[k * 2 + 1] += dilation;
    }
    if (gp->failed) {
      return GLAYPAINT_ERR_OOM;
    }
  }
  return GLAYPAINT_OK;
}

static int cmp_gap(const void * a, const void * b) {
  double x = ((const double *)a)[0], y = ((const double *)b)[0];
  return x < y ? -1 : x > y;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* One line of one decoration over one run                                                                            */
/* ---------------------------------------------------------------------------------------------------------------- */

typedef struct Face {
  double asc, desc;          ///< Rounded to whole device px.
  double size;               ///< Device px.
  double post_position;      ///< Device px below the baseline of the face's underline position; valid with `has_post`.
  double post_thickness;     ///< Device px; valid with `has_post`.
  bool has_post;
} Face;

static void face_of(const GLAY_TextRun * run, double dpr, double scale, Face * f) {
  const GFNT_Post * post = NULL;
  uint16_t upm = 0;
  memset(f, 0, sizeof *f);
  f->size = run->run->size * dpr * scale;
  f->asc = rnd(run->run->ascent * dpr * scale);
  f->desc = rnd(run->run->descent * dpr * scale);
  if (gfnt_face_units_per_em(run->run->face, &upm, NULL) == GFNT_OK && upm &&
      gfnt_face_post(run->run->face, &post, NULL) == GFNT_OK && post && post->underline_thickness > 0) {
    f->has_post = true;
    f->post_thickness = (double)post->underline_thickness * f->size / (double)upm;
    f->post_position = -(double)post->underline_position * f->size / (double)upm;
  }
}

/** The thickness of the line in device px, as the float the positions use and the whole rows it is painted in. */
static void thickness_of(const Decor * d, const Face * f, double dpr, double * t_f, double * rows) {
  if (d->thick_from_font && f->has_post) {
    *t_f = f->post_thickness < 1.0 ? 1.0 : f->post_thickness;
    *rows = rnd(*t_f) < 1.0 ? 1.0 : rnd(*t_f);
  }
  else if (d->thick_auto || d->thick_from_font) {
    *t_f = f->size / 10.0 < 1.0 ? 1.0 : f->size / 10.0;
    *rows = floor(*t_f) < 1.0 ? 1.0 : floor(*t_f);
  }
  else {
    *t_f = d->thick_percent ? d->thick_length * f->size : d->thick_length * dpr;
    *rows = rnd(*t_f) < 1.0 ? 1.0 : rnd(*t_f);
  }
}

typedef enum Kind { K_UNDER, K_OVER, K_THROUGH } Kind;

static GLAYPAINT_Result one_line(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g,
    const Decor * d, Kind kind, double baseline, const Face * f, double zoom) {
  const double dpr = t->h.dpr;
  double t_f, rows, gap, top_f, top;
  GLAYINLINE_DecorationLayout lay;
  GLAY_Error err;
  GLAY_Result gr;
  GSHGEOM_Path * path = NULL;
  GLAYPAINT_Result r;
  double wave_x0 = 0;
  GLAYINLINE_DecorationLine layout_kind =
      kind == K_UNDER ? GLAYINLINE_DECORATION_UNDERLINE : kind == K_OVER ? GLAYINLINE_DECORATION_OVERLINE : GLAYINLINE_DECORATION_LINE_THROUGH;
  (void)item;
  (void)zoom;
  thickness_of(d, f, dpr, &t_f, &rows);
  if (t_f <= 0) {
    return GLAYPAINT_OK;
  }
  gap = ceil(t_f / 2.0) < 1.0 ? 1.0 : ceil(t_f / 2.0);
  if (kind == K_UNDER) {
    double offset = d->offset_auto ? 0.0 : d->offset_length * (d->offset_percent ? f->size : dpr);
    if (d->position == POS_UNDER) {
      top_f = baseline + f->desc + gap + offset;
    }
    else if (d->position == POS_FROM_FONT && f->has_post) {
      top_f = baseline + f->post_position + offset;
    }
    else {
      top_f = baseline + (d->offset_auto ? gap : offset);
    }
    top = rnd(top_f);
  }
  else if (kind == K_OVER) {
    top_f = baseline - f->asc - rows;
    top = rnd(top_f);
  }
  else {
    top_f = baseline - f->asc / 3.0 - t_f / 2.0;
    top = rnd(top_f);
  }
  memset(&lay, 0, sizeof lay);
  memset(&err, 0, sizeof err);
  gr = glay_text_decoration_layout(item->fragment, run->run->start, run->run->end, layout_kind, (top - baseline) / dpr, rows / dpr,
      GLAYINLINE_DECORATION_SKIP_INK_NONE, &lay, &err);
  if (gr != GLAY_OK) {
    return gr == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INTERNAL;
  }
  /* The stretches of the line, in device px: layout's, less where the line stays clear of ink. */
  {
    double * spans = NULL;
    size_t span_count = 0;
    Gaps gaps;
    memset(&gaps, 0, sizeof gaps);
    if (d->skip_ink != GLAYINLINE_DECORATION_SKIP_INK_NONE && kind != K_THROUGH && lay.segment_count) {
      double dilation = (rows < 1.0 ? 1.0 : rows) + 0.2;
      if ((r = ink_gaps(run, g, dpr, baseline, top, top + rows, dilation, &gaps)) != GLAYPAINT_OK) {
        free(gaps.a);
        free(spans);
        glayinline_decoration_layout_free(&lay);
        return r;
      }
      qsort(gaps.a, gaps.count, 2 * sizeof(double), cmp_gap);
    }
    /* Each gap can cut one more piece out of a segment. */
    spans = malloc((lay.segment_count + gaps.count + 1) * 2 * sizeof *spans);
    if (!spans) {
      free(gaps.a);
      glayinline_decoration_layout_free(&lay);
      return GLAYPAINT_ERR_OOM;
    }
    for (size_t i = 0; i < lay.segment_count; i++) {
      const GLAYINLINE_Rect * b = &lay.segments[i].box;
      double x0 = (g->x + b->x) * dpr, x1 = (g->x + b->x + b->width) * dpr, cursor = x0;
      for (size_t k = 0; k < gaps.count && cursor < x1; k++) {
        double lo = gaps.a[k * 2], hi = gaps.a[k * 2 + 1];
        if (hi <= cursor) {
          continue;
        }
        if (lo >= x1) {
          break;
        }
        if (lo > cursor) {
          spans[span_count * 2] = cursor;
          spans[span_count * 2 + 1] = lo;
          span_count++;
        }
        cursor = hi > cursor ? hi : cursor;
      }
      if (cursor < x1) {
        spans[span_count * 2] = cursor;
        spans[span_count * 2 + 1] = x1;
        span_count++;
      }
    }
    free(gaps.a);
    wave_x0 = lay.segment_count ? (g->x + lay.segments[0].box.x) * dpr : 0.0;
    glayinline_decoration_layout_free(&lay);
    r = GLAYPAINT_OK;
    if (d->style == DECOR_WAVY) {
      /* The wave is drawn as a stroke of its center line: the period and the swing grow with the thickness. */
      double period = 4.0 * t_f + 3.0, amp = t_f, center = top + t_f + (t_f < 2.0 ? 1.0 : 1.5);
      /* A line one pixel thick is drawn lighter than the stroke of that width: Chromium's covers four fifths of it. */
      double width = t_f < 2.0 ? 0.8 * t_f : t_f;
      for (size_t i = 0; i < span_count && r == GLAYPAINT_OK; i++) {
        double x0 = spans[i * 2], x1 = spans[i * 2 + 1];
        GSHGEOM_Path * wave = NULL;
        GSHGEOM_Result s;
        if (x1 - x0 <= 0) {
          continue;
        }
        if ((r = glaypaint__text_path_new(t, &wave)) != GLAYPAINT_OK) {
          break;
        }
        if ((s = add_wave(wave, x0, x1, wave_x0, center, amp, period)) != GSHGEOM_OK) {
          gshgeom_path_destroy(wave);
          r = from_geom(s);
          break;
        }
        r = glaypaint__text_stroke_path(t, g->node, wave, width, d->rgba, (const double[4]){x0, top - 4.0 * t_f - 4.0, x1, top + 4.0 * t_f + 8.0 + rows});
      }
    }
    else if (span_count) {
      r = glaypaint__text_path_new(t, &path);
      for (size_t i = 0; i < span_count && r == GLAYPAINT_OK; i++) {
        double x0 = spans[i * 2], x1 = spans[i * 2 + 1];
        GSHGEOM_Result s = GSHGEOM_OK;
        if (x1 <= x0) {
          continue;
        }
        switch (d->style) {
          case DECOR_SOLID: s = gshgeom_path_add_rect(path, x0, top, x1 - x0, rows, 0, 0); break;
          case DECOR_DOUBLE:
            s = gshgeom_path_add_rect(path, x0, top, x1 - x0, rows, 0, 0);
            if (s == GSHGEOM_OK) {
              /* The second line lies further from the text: below an underline or a line-through, above an overline. */
              s = gshgeom_path_add_rect(path, x0, kind == K_OVER ? top - rows - 1.0 : top + rows + 1.0, x1 - x0, rows, 0, 0);
            }
            break;
          case DECOR_DOTTED:
          case DECOR_DASHED: s = add_dashes(path, x0, x1, top, rows, d->style); break;
          case DECOR_WAVY: break;
        }
        if (s != GSHGEOM_OK) {
          r = from_geom(s);
        }
      }
      if (r != GLAYPAINT_OK) {
        gshgeom_path_destroy(path);
      }
      else {
        r = glaypaint__text_fill_path(t, g->node, path, GSHGEOM_FILL_NONZERO, d->rgba, 0.0, 0.0);
      }
    }
    free(spans);
    return r;
  }
}

/** A style's computed `font-size` in px (any zoom is the style's own and cancels in a ratio of two). */
static double font_px(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style) {
  double px = 0;
  return glaypaint__read_length(gmark_css_computed_root(style, t->p.font_size), 1.0, 1.0, 0.0, &px) ? px : 0.0;
}

/**
 * How far `position: relative` moves the decoration of `td` across the line: as the decorating box and its ancestors are,
 * and not by a descendant's offset, which moves its text and the stretch of the line under it along the line, but leaves the
 * line where the decorating box puts it (Chromium: tools/pixels/PROBES.md, section 12). Layout gives the
 * displacement of a run, which is the sum along the whole chain of boxes above it, so it is read off a run that sits
 * directly in the decorating box, or, where none does on this line, the least moved of the runs it decorates.
 */
static void displacement_of(const GLAY_PaintItem * item, const GLAY_LineText * line, const GLAY_TextDecoration * td, double * dx, double * dy) {
  double best = -1;
  *dx = *dy = 0;
  for (size_t i = 0; i < line->run_count; i++) {
    GLAY_TextRun r;
    bool decorated = false, direct;
    if (!glay_text_run(item->fragment, i, &r) || !r.run->glyph_count) {
      continue;
    }
    for (size_t k = 0; k < r.decoration_count; k++) {
      if (r.decorations[k].box == td->box && r.decorations[k].first_line == td->first_line) {
        decorated = true;
      }
    }
    if (!decorated) {
      continue;
    }
    direct = r.box && glay_box_parent(r.box) == td->box;
    if (direct) {
      *dx = r.dx;
      *dy = r.dy;
      return;
    }
    {
      double mag = (r.dx < 0 ? -r.dx : r.dx) + (r.dy < 0 ? -r.dy : r.dy);
      if (best < 0 || mag < best) {
        best = mag;
        *dx = r.dx;
        *dy = r.dy;
      }
    }
  }
}

GLAYPAINT_Result glaypaint__decor_draw(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g, bool through) {
  GLAY_LineText line;
  double baseline;
  GLAYPAINT_Result r;
  double own_size;
  if (!run->decoration_count || !run->run->glyph_count) {
    return GLAYPAINT_OK;
  }
  if (run->vertical || run->quarter_turns) {
    return t->h.refuse(t->h.user, "text-decoration-line", "5.3.1");
  }
  if (!glay_fragment_line_text(item->fragment, &line)) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  own_size = font_px(t, (const GMARK_CSS_Computed_Style *)run->style);
  /* `decorations` is innermost first; the outermost is painted first. */
  for (size_t n = run->decoration_count; n-- > 0;) {
    const GLAY_TextDecoration * td = &run->decorations[n];
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)td->style;
    TextGlyphs where = *g;
    Face face;
    Decor d;
    double dx, dy, size = style ? font_px(t, style) : 0.0;
    if (!style) {
      continue;
    }
    if ((r = read_decor(t, style, run->zoom, &d)) != GLAYPAINT_OK) {
      return r;
    }
    if (!(through ? d.through : d.under || d.over)) {
      continue;
    }
    /* A line is the decorating box's: its thickness and position come from that box's font, over every run it covers. */
    face_of(run, t->h.dpr, own_size > 0 && size > 0 ? size / own_size : 1.0, &face);
    displacement_of(item, &line, td, &dx, &dy);
    (void)dx; /* the text's own stretch moves with it; only the line's place across is the decorating box's */
    where.y = g->y - run->dy + dy;
    baseline = rnd((where.y + run->run->glyphs[0].y) * t->h.dpr);
    if (!through) {
      if (d.under && (r = one_line(t, item, run, &where, &d, K_UNDER, baseline, &face, run->zoom)) != GLAYPAINT_OK) {
        return r;
      }
      if (d.over && (r = one_line(t, item, run, &where, &d, K_OVER, baseline, &face, run->zoom)) != GLAYPAINT_OK) {
        return r;
      }
    }
    else if ((r = one_line(t, item, run, &where, &d, K_THROUGH, baseline, &face, run->zoom)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}
