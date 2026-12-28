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
 * A line is drawn as whole device pixel rows, its top edge rounded and its height the thickness in whole rows: a length is rounded,
 * and the line is placed by the rounded one; an `auto` thickness and a font's are truncated, and the line is placed by them as they
 * were. Along the line the edges are rounded too.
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

/** The thickest a line is drawn and the farthest it is offset, in device pixels: past this the geometry has no use for more. */
#define DECOR_FAR 1048576.0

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
  bool side_left, side_right; ///< `text-underline-position: left` or `right` (in a column of the vertical typographic mode: which side the underline is on).
  GLAYINLINE_DecorationSkipInk skip_ink;
  bool spelling, grammar;    ///< `spelling-error` or `grammar-error`: the user agent's own line, which takes no other sub-property.
  bool inset_auto;           ///< `text-decoration-inset: auto`: both ends by an amount that follows from the thickness (`apply_inset`).
  bool inset_start_pct, inset_end_pct;
  double inset_start, inset_end; ///< `text-decoration-inset`: layout px (zoomed), or a share of the decorating box's inline size with the flag; positive trims.
  /// What of these is a calculation, which may add a share to a length: it is read against its basis where that is known. NULL for the rest.
  const GMARK_CSS_Value * thick_calc, * offset_calc, * inset_start_calc, * inset_end_calc;
  double zoom;               ///< The zoom of the lengths in them.
  bool clone;                ///< `box-decoration-break: clone`: each fragment is trimmed on its own.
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

/** The calculation that a computed <length-percentage> is, or NULL. */
static const GMARK_CSS_Value * calc_of(const GMARK_CSS_Value * v) {
  v = v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1 ? &v->children[0] : v;
  return v && v->kind == GMARK_CSS_VAL_FUNCTION ? v : NULL;
}

/** A length of a decoration: `calc` against `basis`, or without one `length`, which `share` says is a share of it. */
static double used_length(const Decor * d, const GMARK_CSS_Value * calc, double length, bool share, double basis) {
  double out = 0;
  if (!calc) {
    return share ? length * basis : length;
  }
  return glaypaint__read_length(calc, d->zoom, basis, &out) ? out : length;
}

/** Whether `text-decoration-inset` may move an end of the line. */
static bool trims(const Decor * d) {
  return d->inset_auto || d->inset_start != 0.0 || d->inset_end != 0.0 || d->inset_start_calc || d->inset_end_calc;
}

/** What the style asks of a decoration; `*refused` is set where something it asks for is not drawn (and reported). */
static GLAYPAINT_Result read_decor(GLAYPAINT_Text * t, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style, double zoom, Decor * d) {
  const GMARK_CSS_Value * v;
  const TextProps * p = &t->p;
  GLAYPAINT_ColorKind k;
  memset(d, 0, sizeof *d);
  d->zoom = zoom;
  v = gmark_css_computed_root(style, p->decoration_line);
  d->under = has_word(v, "underline");
  d->over = has_word(v, "overline");
  d->through = has_word(v, "line-through");
  d->spelling = has_word(v, "spelling-error");
  d->grammar = has_word(v, "grammar-error");
  v = gmark_css_computed_root(style, p->decoration_style);
  d->style = glaypaint__is_keyword(v, "double")   ? DECOR_DOUBLE
             : glaypaint__is_keyword(v, "dotted") ? DECOR_DOTTED
             : glaypaint__is_keyword(v, "dashed") ? DECOR_DASHED
             : glaypaint__is_keyword(v, "wavy")   ? DECOR_WAVY
                                                  : DECOR_SOLID;
  k = glaypaint__read_forced(t->h.painter, box ? glay_box_node(box) : NULL, style, p->decoration_color,
      gmark_css_computed_root(style, p->decoration_color), d->rgba);
  if (k == GLAYPAINT_COLOR_UNRESOLVED) {
    return t->h.refuse(t->h.user, "color-space", "5.7.1");
  }
  if (k != GLAYPAINT_COLOR_OK) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (t->mask_on) {
    d->rgba[0] = d->rgba[1] = d->rgba[2] = 0.0; /* the text color has no effect on `background-clip: text` (a mask is opaque) */
    d->rgba[3] = 1.0;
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
    else if (!glaypaint__read_length(v, zoom, 0.0, &d->thick_length)) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    d->thick_calc = calc_of(v);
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
    else if (!glaypaint__read_length(v, zoom, 0.0, &d->offset_length)) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    d->offset_calc = calc_of(v);
  }
  v = gmark_css_computed_root(style, p->underline_position);
  d->position = has_word(v, "under") ? POS_UNDER : has_word(v, "from-font") ? POS_FROM_FONT : POS_AUTO;
  d->side_left = has_word(v, "left");
  d->side_right = has_word(v, "right");
  v = gmark_css_computed_root(style, p->decoration_inset);
  d->inset_auto = v && glaypaint__is_keyword(v, "auto");
  if (v && !d->inset_auto) {
    /* One value is both ends; two are the start and the end. */
    const GMARK_CSS_Value * one = v->kind == GMARK_CSS_VAL_LIST && v->child_count ? &v->children[0] : v;
    const GMARK_CSS_Value * two = v->kind == GMARK_CSS_VAL_LIST && v->child_count > 1 ? &v->children[1] : one;
    for (int k = 0; k < 2; k++) {
      const GMARK_CSS_Value * e = k ? two : one;
      double len = 0;
      bool pct = false;
      if (e->kind == GMARK_CSS_VAL_PERCENTAGE) {
        pct = true;
        len = e->number / 100.0;
      }
      else if (!glaypaint__read_length(e, zoom, 0.0, &len)) {
        return GLAYPAINT_ERR_INTERNAL;
      }
      if (k) {
        d->inset_end = len;
        d->inset_end_pct = pct;
        d->inset_end_calc = calc_of(e);
      }
      else {
        d->inset_start = len;
        d->inset_start_pct = pct;
        d->inset_start_calc = calc_of(e);
      }
    }
  }
  v = gmark_css_computed_root(style, t->p.break_decoration);
  d->clone = glaypaint__is_keyword(v, "clone");
  v = gmark_css_computed_root(style, p->decoration_skip_ink);
  d->skip_ink = glaypaint__is_keyword(v, "none") ? GLAYINLINE_DECORATION_SKIP_INK_NONE
                : glaypaint__is_keyword(v, "all") ? GLAYINLINE_DECORATION_SKIP_INK_ALL
                                                  : GLAYINLINE_DECORATION_SKIP_INK_AUTO;
  return GLAYPAINT_OK;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Shapes                                                                                                             */
/* ---------------------------------------------------------------------------------------------------------------- */

/**
 * Where a line is drawn. Every length of a decoration is worked out in the line's own frame: `u` along the line, in the direction it is
 * read, and `v` across it, growing toward the under side, as horizontal text has x and y. A row of horizontal text is that frame
 * itself; a column is the frame turned a quarter (CSS Text Decoration 4: the lines are the horizontal geometry rotated, with the
 * over side on the right, as CSS Writing Modes 4 has it, and on the left in `sideways-lr`, whose lines are read upward). A shape
 * made in the frame is carried to the page by `fr_point()`.
 */
typedef struct Frame {
  bool vertical;
  int s;       ///< +1: the column is read downward and its over side is on the right; -1: it is read upward and its over side is on the left.
  double bx;   ///< The page x, in device px, of the alphabetic baseline of a column; the frame's `v` is measured from it (zero there).
  bool typographic; ///< The column is in a vertical typographic mode (`writing-mode: vertical-rl` or `vertical-lr`), not a sideways one: the lines stand off the em box.
  double ink;                ///< How far across the line (y in a row, x in a column) the glyphs are drawn from where the line has them.
} Frame;

/** The page point of frame point (u, v). */
static GSHGEOM_Point fr_point(const Frame * f, double u, double v) {
  GSHGEOM_Point p;
  p.z = 0.0;
  if (!f->vertical) {
    p.x = u;
    p.y = v;
  }
  else {
    p.x = f->bx - (double)f->s * v;
    p.y = (double)f->s * u;
  }
  return p;
}

/** A rectangle [u, u + du) by [v, v + dv) of the frame, into `path`. */
static GSHGEOM_Result fr_rect(GSHGEOM_Path * path, const Frame * f, double u, double v, double du, double dv) {
  if (!f->vertical) {
    return gshgeom_path_add_rect(path, u, v, du, dv, 0, 0);
  }
  {
    GSHGEOM_Point a = fr_point(f, u, v), b = fr_point(f, u + du, v + dv);
    return gshgeom_path_add_rect(path, a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.x < b.x ? b.x - a.x : a.x - b.x, a.y < b.y ? b.y - a.y : a.y - b.y, 0, 0);
  }
}

static GLAYPAINT_Result from_geom(GSHGEOM_Result r) {
  return r == GSHGEOM_OK ? GLAYPAINT_OK : r == GSHGEOM_ERR_OOM ? GLAYPAINT_ERR_OOM : r == GSHGEOM_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_INTERNAL;
}

/** A disc of diameter `d` whose box begins at (u, v) of the frame, four cubic arcs. */
static GSHGEOM_Result add_disc(GSHGEOM_Path * path, const Frame * f, double u, double v, double d) {
  const double k = 0.5522847498307936 * d / 2.0, c = d / 2.0;
  GSHGEOM_Result r;
  if ((r = gshgeom_path_move_to(path, fr_point(f, u + d, v + c))) != GSHGEOM_OK) return r;
  if ((r = gshgeom_path_cubic_to(path, fr_point(f, u + d, v + c + k), fr_point(f, u + c + k, v + d), fr_point(f, u + c, v + d))) != GSHGEOM_OK) return r;
  if ((r = gshgeom_path_cubic_to(path, fr_point(f, u + c - k, v + d), fr_point(f, u, v + c + k), fr_point(f, u, v + c))) != GSHGEOM_OK) return r;
  if ((r = gshgeom_path_cubic_to(path, fr_point(f, u, v + c - k), fr_point(f, u + c - k, v), fr_point(f, u + c, v))) != GSHGEOM_OK) return r;
  if ((r = gshgeom_path_cubic_to(path, fr_point(f, u + c + k, v), fr_point(f, u + d, v + c - k), fr_point(f, u + d, v + c))) != GSHGEOM_OK) return r;
  return gshgeom_path_close(path);
}

/** The part of a line of dots or dashes that is drawn. */
typedef struct Window {
  double w0, w1; ///< The marks whose middle is in [w0, w1): where the line goes on in the next run, whose marks are the others.
  double c0, c1; ///< What is drawn of them: they are cut where the line is, clear of ink.
} Window;

/** What `win` leaves of a mark over [u, u + length), `thick` tall: a rectangle, or with `round` a disc. */
static GSHGEOM_Result add_mark(GSHGEOM_Path * path, const Frame * f, double u, double length, double row, double thick, bool round, const Window * win) {
  const double a = u < win->c0 ? win->c0 : u, z = u + length > win->c1 ? win->c1 : u + length;
  GSHGEOM_Result r = GSHGEOM_OK;
  if (z <= a) {
    return GSHGEOM_OK;
  }
  if (!round) {
    return fr_rect(path, f, a, row, z - a, thick);
  }
  if (a == u && z == u + length) {
    return add_disc(path, f, u, row, thick);
  }
  /* A disc cut across: its outline, and the chord where a point of that is past the cut. */
  enum { POINTS = 64 };
  for (int i = 0; i < POINTS && r == GSHGEOM_OK; i++) {
    const double turn = 6.283185307179586 * i / POINTS, x = u + thick / 2.0 * (1.0 + gmath_cos(turn));
    const GSHGEOM_Point p = fr_point(f, x < a ? a : x > z ? z : x, row + thick / 2.0 * (1.0 + gmath_sin(turn)));
    r = i ? gshgeom_path_line_to(path, p) : gshgeom_path_move_to(path, p);
  }
  return r == GSHGEOM_OK ? gshgeom_path_close(path) : r;
}

/** One line over [u0, u1) in device px, its top edge `row` and `thick` tall, in the style, into `path`, the lengths along it those of a line
    of `rows` whole rows: of its dots or dashes, those `win` has, so that a line drawn a run at a time, and piece by piece, is the one line of its decorating box. */
static GSHGEOM_Result add_dashes(GSHGEOM_Path * path, const Frame * f, double u0, double u1, const Window * win, double row, double rows,
    double thick, DecorStyle style) {
  double len = u1 - u0;
  double dash, gap;
  long n;
  if (len <= 0) {
    return GSHGEOM_OK;
  }
  if (style == DECOR_DOTTED && rows < 4) {
    /* Square dots, as wide as the line is thick, with as much between, from the start; the last may be cut. */
    for (double u = u0; u < u1; u += 2 * rows) {
      double e = u + rows > u1 ? u1 : u + rows;
      if ((u + e) / 2 < win->w0 || (u + e) / 2 >= win->w1) {
        continue;
      }
      GSHGEOM_Result r = add_mark(path, f, u, e - u, row, thick, false, win);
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
    return style == DECOR_DOTTED ? add_mark(path, f, u0, thick, row, thick, true, win) : add_mark(path, f, u0, len, row, thick, false, win);
  }
  gap = (len - (double)n * dash) / (double)(n - 1);
  for (long i = 0; i < n; i++) {
    double u = u0 + (double)i * (dash + gap);
    const double middle = u + (style == DECOR_DOTTED ? rows : dash) / 2.0;
    if (middle < win->w0 || middle >= win->w1) {
      continue;
    }
    GSHGEOM_Result r = style == DECOR_DOTTED ? add_mark(path, f, u + (rows - thick) / 2.0, thick, row, thick, true, win) : add_mark(path, f, u, dash, row, thick, false, win);
    if (r != GSHGEOM_OK) {
      return r;
    }
  }
  return GSHGEOM_OK;
}

/** A wave along [u0, u1), `phase_u0` the u it began at, about the line `center`, as a polyline. */
static GSHGEOM_Result add_wave(GSHGEOM_Path * path, const Frame * f, double u0, double u1, double phase_u0, double center, double amplitude,
    double period) {
  GSHGEOM_Result r;
  /* Half a pixel, and coarser only for a line so long that half a pixel is more points than any screen shows. */
  double step = (u1 - u0) / (1 << 17) > 0.5 ? (u1 - u0) / (1 << 17) : 0.5;
  bool first = true;
  for (double u = u0;; u += step) {
    double uu = u > u1 ? u1 : u;
    double v = center + amplitude * gmath_sin(6.283185307179586 * (uu - phase_u0) / period);
    GSHGEOM_Point p = fr_point(f, uu, v);
    r = first ? gshgeom_path_move_to(path, p) : gshgeom_path_line_to(path, p);
    if (r != GSHGEOM_OK) {
      return r;
    }
    first = false;
    if (uu >= u1) {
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
  double fu0, fv0;     ///< The glyph origin in the line's frame, device px.
  double a, b, c, d;   ///< A point (x, y) of the glyph in device px, y up, is at u = fu0 + a x + c y, v = fv0 + b x + d y of the frame.
  double sx, sy;       ///< Device px per 26.6 outline unit, x and y (y is up in the outline).
  double y0, y1;       ///< The band, device px, v of the frame.
  double px, py;       ///< The current point, device px, (u, v) of the frame.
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

/** The frame point of an outline point. */
static void ink_at(const InkWalk * w, GFNT_Point to, double * u, double * v) {
  const double x = (double)to.x * w->sx, y = (double)to.y * w->sy;
  *u = w->fu0 + w->a * x + w->c * y;
  *v = w->fv0 + w->b * x + w->d * y;
}

static GFNT_Result ink_move(void * u, GFNT_Point to) {
  InkWalk * w = u;
  ink_at(w, to, &w->px, &w->py);
  w->sx0 = w->px;
  w->sy0 = w->py;
  return GFNT_OK;
}

static GFNT_Result ink_line(void * u, GFNT_Point to) {
  InkWalk * w = u;
  double x, y;
  ink_at(w, to, &x, &y);
  ink_edge(w, w->px, w->py, x, y);
  w->px = x;
  w->py = y;
  return GFNT_OK;
}

static GFNT_Result ink_quad(void * u, GFNT_Point c, GFNT_Point to) {
  InkWalk * w = u;
  double cx, cy, x1, y1;
  double x0 = w->px, y0 = w->py;
  ink_at(w, c, &cx, &cy);
  ink_at(w, to, &x1, &y1);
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
  double ax, ay, bx, by, x1, y1;
  double x0 = w->px, y0 = w->py;
  ink_at(w, c1, &ax, &ay);
  ink_at(w, c2, &bx, &by);
  ink_at(w, to, &x1, &y1);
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
 * The stretches of the band [y0, y1] (device px, v of the frame) that the run's glyphs have ink in, each widened by `dilation` on
 * both sides: the pieces of each outline inside the band and the spans a few rows of the band cross (so that a stem that
 * runs the band's height is one stretch and not two edges). In a column the glyphs are turned (or stand upright) and the frame
 * is the column's: the outline is carried into it point by point.
 */
static GLAYPAINT_Result ink_gaps(const GLAY_TextRun * run, const TextGlyphs * g, const Frame * fr, double baseline, double y0, double y1,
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
    w.sx = run->run->size * scale / (double)upm / 64.0;
    w.sy = w.sx;
    if (g->combine_scale > 0) {
      w.sx *= g->combine_scale;
    }
    if (!fr->vertical) {
      w.fu0 = (g->x + p->x);
      w.fv0 = baseline + fr->ink;
      w.a = 1.0;
      w.d = -1.0;
    }
    else {
      /* The glyph's origin on the page, and where a point of the glyph (turned about the origin by the run's quarter turns) lies. */
      const double ox = (g->x + p->x) + fr->ink, oy = (g->y + p->y);
      if (g->quarter_turns == 0) {
        w.fu0 = oy;
        w.fv0 = fr->bx - ox;
        w.c = -1.0;
        w.b = -1.0;
      }
      else {
        w.fu0 = (double)fr->s * oy;
        w.fv0 = (double)fr->s * (fr->bx - ox);
        w.a = 1.0;
        w.d = -1.0;
      }
    }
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

/** The stretch of the line, device px of the frame's u, that a segment layout-inline gives (a rectangle of the fragment) covers. */
static void seg_u(const Frame * fr, const TextGlyphs * g, const GLAYINLINE_Rect * b, double * lo, double * hi) {
  if (!fr->vertical) {
    *lo = (g->x + b->x);
    *hi = (g->x + b->x + b->width);
  }
  else {
    double a = (g->y + b->y), z = (g->y + b->y + b->height);
    *lo = fr->s > 0 ? a : -z;
    *hi = fr->s > 0 ? z : -a;
  }
}

/** The stretch of the line a placed glyph's advance covers: from its pen along the reading direction. */
static void glyph_u(const Frame * fr, const TextGlyphs * g, const GLAYINLINE_PlacedGlyph * p, double * lo, double * hi) {
  if (!fr->vertical) {
    *lo = (g->x + p->pen_x);
    *hi = (g->x + p->pen_x + p->advance);
  }
  else {
    *lo = (double)fr->s * (g->y + p->pen_y);
    *hi = *lo + p->advance;
  }
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Skipping spaces, trimming and extending the ends                                                                   */
/* ---------------------------------------------------------------------------------------------------------------- */

/** The bits of `text-decoration-skip-spaces`. */
enum { SPACES_START = 1, SPACES_END = 2, SPACES_ALL = 4 };

/** Whether `cp` is a spacer (a Zs character but U+202F) and, with `all`, a word separator (CSS Text 4, "word separators"). */
static bool is_spacer(uint32_t cp, bool all) {
  if (cp == 0x20u || cp == 0xA0u || cp == 0x1680u || (cp >= 0x2000u && cp <= 0x200Au) || cp == 0x205Fu || cp == 0x3000u) {
    return true;
  }
  return all && (cp == 0x1361u || cp == 0x10100u || cp == 0x10101u || cp == 0x1039Fu || cp == 0x1091Fu);
}

static uint32_t code_point_at(const char * text, size_t length, size_t at) {
  const unsigned char * b = (const unsigned char *)text + at;
  size_t left = at < length ? length - at : 0;
  if (!left) {
    return 0;
  }
  if (b[0] < 0x80u || left < 2) {
    return b[0];
  }
  if (b[0] < 0xE0u) {
    return ((uint32_t)(b[0] & 0x1Fu) << 6) | (b[1] & 0x3Fu);
  }
  if (b[0] < 0xF0u || left < 4) {
    return left < 3 ? b[0] : ((uint32_t)(b[0] & 0x0Fu) << 12) | ((uint32_t)(b[1] & 0x3Fu) << 6) | (b[2] & 0x3Fu);
  }
  return ((uint32_t)(b[0] & 0x07u) << 18) | ((uint32_t)(b[1] & 0x3Fu) << 12) | ((uint32_t)(b[2] & 0x3Fu) << 6) | (b[3] & 0x3Fu);
}

/** How many runs the line `run` is drawn on has: the item's line's, or its annotation's while one is drawn. */
static size_t runs_beside(const GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_LineText * line) {
  return t->annotation ? glay_text_annotation_run_count(item->fragment, t->annotation_index) : line->run_count;
}

/** Run `i` of them, and in `ann` what an annotation's run has besides (zeroed for a line's). */
static bool run_beside(const GLAYPAINT_Text * t, const GLAY_PaintItem * item, size_t i, GLAY_TextRun * run, GLAY_TextAnnotationRun * ann) {
  memset(ann, 0, sizeof *ann);
  if (!t->annotation) {
    return glay_text_run(item->fragment, i, run);
  }
  if (!glay_text_annotation_run(item->fragment, t->annotation_index, i, ann)) {
    return false;
  }
  *run = ann->text;
  return true;
}

/** The character the glyphs of byte `cluster` of the run's text are of. */
static uint32_t cluster_char(const GLAY_LineText * line, const GLAY_TextRun * run, const GLAY_TextAnnotationRun * ann, size_t cluster) {
  if (!ann || !ann->bytes) {
    return code_point_at(line->text, line->length, cluster);
  }
  return cluster < run->span_start ? 0 : code_point_at(ann->bytes, run->span_end - run->span_start, cluster - run->span_start);
}

/** The stretch of the line a run of an annotation's text covers: its glyphs' cells, and at the ends of the annotation the room its spread leaves
    there; false for what hangs, and a run of nothing. */
static bool annotation_stretch(const Frame * fr, const TextGlyphs * g, const GLAY_TextAnnotationRun * ann, double * lo, double * hi) {
  const GLAYINLINE_LineRun * run = ann->text.run;
  if (run->hanging || !run->glyph_count) {
    return false;
  }
  for (size_t i = 0; i < run->glyph_count; i++) {
    double a, z;
    glyph_u(fr, g, &run->glyphs[i], &a, &z);
    *lo = i == 0 || a < *lo ? a : *lo;
    *hi = i == 0 || z > *hi ? z : *hi;
  }
  *lo -= fr->s < 0 && fr->vertical ? ann->room_after : ann->room_before;
  *hi += fr->s < 0 && fr->vertical ? ann->room_before : ann->room_after;
  return true;
}

/** glay_text_box_shift() among the boxes the run being drawn is in: the line's, or its annotation's. */
static double box_shift(const GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_Box * box) {
  return t->annotation ? glay_text_annotation_box_shift(item->fragment, t->annotation_index, t->annotation->text.index, box)
                       : glay_text_box_shift(item->fragment, box);
}

/** The mode `style` asks of `text-decoration-skip-spaces`. Its initial value is `start end`, which neither pinned browser applies (the draft itself
    asks whether it should be none, for web compatibility), so only a value somebody wrote is. */
static unsigned spaces_mode(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, t->p.decoration_skip_spaces);
  bool initial = true;
  if (!v || gmark_css_computed_is_initial_status(style, t->p.decoration_skip_spaces, &initial) != GMARK_CSS_OK || initial) {
    return 0;
  }
  if (has_word(v, "none")) {
    return 0;
  }
  if (has_word(v, "all")) {
    return SPACES_ALL;
  }
  return (has_word(v, "start") ? SPACES_START : 0u) | (has_word(v, "end") ? SPACES_END : 0u);
}

/** Remove from `spans` (count pairs, room for count + cuts pairs more) the stretches `cuts` hold, sorted by their start. */
static void spans_cut(double * spans, size_t * count, size_t capacity, const double * cuts, size_t cut_count) {
  size_t n = *count;
  for (size_t c = 0; c < cut_count; c++) {
    double lo = cuts[c * 2], hi = cuts[c * 2 + 1];
    for (size_t i = 0; i < n; i++) {
      double a = spans[i * 2], b = spans[i * 2 + 1];
      if (hi <= a || lo >= b) {
        continue;
      }
      if (lo > a && hi < b) {
        if (n >= capacity) {
          continue;
        }
        spans[n * 2] = hi;
        spans[n * 2 + 1] = b;
        spans[i * 2 + 1] = lo;
        n++;
      }
      else if (lo > a) {
        spans[i * 2 + 1] = lo;
      }
      else if (hi < b) {
        spans[i * 2] = hi;
      }
      else {
        spans[i * 2] = spans[i * 2 + 1] = a;
      }
    }
  }
  *count = n;
}

/** The cells of the glyphs of `run` that `mode` skips: all spacers, or those before the first and after the last glyph of the line that is not one. */
static GLAYPAINT_Result spacer_cells(const GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_LineText * line, const GLAY_TextRun * run, const TextGlyphs * g,
    const Frame * fr, unsigned mode, Gaps * gp) {
  const bool all = (mode & SPACES_ALL) != 0;
  const bool rtl = (run->run->level & 1u) != 0;
  const bool lead = (mode & (rtl ? SPACES_END : SPACES_START)) != 0, trail = (mode & (rtl ? SPACES_START : SPACES_END)) != 0;
  size_t first_run = SIZE_MAX, first_glyph = 0, last_run = 0, last_glyph = 0;
  if (!all) {
    /* The first and last glyph of the line, in visual order, that is not a spacer. */
    for (size_t i = 0, n = runs_beside(t, item, line); i < n; i++) {
      GLAY_TextRun r;
      GLAY_TextAnnotationRun ann;
      if (!run_beside(t, item, i, &r, &ann)) {
        return GLAYPAINT_ERR_INTERNAL;
      }
      if (t->annotation && ann.track != t->annotation->track) {
        continue;
      }
      if (r.kind != GLAY_TEXT_RUN_TEXT && r.kind != GLAY_TEXT_RUN_MARKER) {
        continue;
      }
      for (size_t k = 0; k < r.run->glyph_count; k++) {
        if (!is_spacer(cluster_char(line, &r, &ann, r.run->glyphs[k].cluster), false)) {
          if (first_run == SIZE_MAX) {
            first_run = i;
            first_glyph = k;
          }
          last_run = i;
          last_glyph = k;
        }
      }
    }
  }
  for (size_t k = 0; k < run->run->glyph_count; k++) {
    const GLAYINLINE_PlacedGlyph * p = &run->run->glyphs[k];
    bool cut;
    if (!is_spacer(cluster_char(line, run, t->annotation, p->cluster), all)) {
      continue;
    }
    cut = all || (lead && (first_run == SIZE_MAX || run->index < first_run || (run->index == first_run && k < first_glyph))) ||
          (trail && (first_run == SIZE_MAX || run->index > last_run || (run->index == last_run && k > last_glyph)));
    if (cut) {
      double lo, hi;
      glyph_u(fr, g, p, &lo, &hi);
      gaps_add(gp, lo, hi);
    }
  }
  return gp->failed ? GLAYPAINT_ERR_OOM : GLAYPAINT_OK;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* One line of one decoration over one run                                                                            */
/* ---------------------------------------------------------------------------------------------------------------- */

typedef struct Face {
  double asc, desc;          ///< Rounded to whole device px.
  double size;               ///< Device px.
  double em;                 ///< Device px of the computed font size: what a percentage is of.
  double post_position;      ///< Device px below the baseline of the face's underline position; valid with `has_post`.
  double post_thickness;     ///< Device px; valid with `has_post`.
  bool has_post;
  double text_asc, text_desc, text_size; ///< `asc`, `desc` and `size` of the text itself, for what stands off its em box or crosses it: an initial letter's are its own.
  double typo_desc;          ///< Device px, positive: the descender the font's OS/2 gives for its typographic metrics (hhea's without one); not rounded.
} Face;

static void face_of(const GLAY_TextRun * run, double scale, Face * f) {
  const GFNT_Post * post = NULL;
  uint16_t upm = 0;
  memset(f, 0, sizeof *f);
  f->size = f->em = run->run->size * scale;
  f->asc = rnd(run->run->ascent * scale);
  f->desc = rnd(run->run->descent * scale);
  f->text_asc = f->asc;
  f->text_desc = f->desc;
  f->text_size = f->size;
  f->typo_desc = run->run->descent * scale;
  if (gfnt_face_units_per_em(run->run->face, &upm, NULL) == GFNT_OK && upm) {
    const GFNT_Os2 * os2 = NULL;
    const GFNT_Hhea * hhea = NULL;
    if (gfnt_face_os2(run->run->face, &os2, NULL) == GFNT_OK && os2 && os2->typo_descender < 0) {
      f->typo_desc = -(double)os2->typo_descender * f->size / (double)upm;
    }
    else if (gfnt_face_hhea(run->run->face, &hhea, NULL) == GFNT_OK && hhea && hhea->descender < 0) {
      f->typo_desc = -(double)hhea->descender * f->size / (double)upm;
    }
  }
  if (upm &&
      gfnt_face_post(run->run->face, &post, NULL) == GFNT_OK && post && post->underline_thickness > 0) {
    /* Of a variable face, at the location the text is set at (MVAR). */
    int32_t thickness = post->underline_thickness, position = post->underline_position;
    (void)gfnt_face_mvar_value(run->run->face, GFNT_TAG('u', 'n', 'd', 's'), thickness, run->run->variation, &thickness, NULL);
    (void)gfnt_face_mvar_value(run->run->face, GFNT_TAG('u', 'n', 'd', 'o'), position, run->run->variation, &position, NULL);
    f->has_post = true;
    f->post_thickness = (double)thickness * f->size / (double)upm;
    f->post_position = -(double)position * f->size / (double)upm;
  }
}

/** The thickness of the line in device px, as the float the positions use and the whole rows it is painted in. */
static void thickness_of(const Decor * d, const Face * f, double * t_f, double * rows) {
  if (d->thick_from_font && f->has_post) {
    *t_f = f->post_thickness < 1.0 ? 1.0 : f->post_thickness;
    *rows = floor(*t_f) < 1.0 ? 1.0 : floor(*t_f);
  }
  else if (d->thick_auto || d->thick_from_font) {
    *t_f = f->size / 10.0 < 1.0 ? 1.0 : f->size / 10.0;
    *rows = floor(*t_f) < 1.0 ? 1.0 : floor(*t_f);
  }
  else {
    /* A length is rounded first, and all that depends on the thickness on the rounded one (CSS Text Decoration 4: "The UA should
       round the actual value to the nearest integer device pixel, and ensure it is at least one device pixel"). */
    const double given = used_length(d, d->thick_calc, d->thick_length, d->thick_percent, f->em);
    *t_f = *rows = rnd(given) < 1.0 ? 1.0 : rnd(given);
  }
  if (*t_f > DECOR_FAR) {
    *t_f = *rows = DECOR_FAR;
  }
}

/** What a decoration of one decorating box covers on this line, in device px of the frame's u: from its first run's start to its last run's end. */
static GLAYPAINT_Result decorated_extent(const GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_LineText * line, const GLAY_TextDecoration * td, const TextGlyphs * g,
    const Frame * fr, double * lo, double * hi) {
  size_t from = SIZE_MAX, to = 0;
  GLAYINLINE_DecorationLayout lay;
  GLAY_Error err;
  bool found = false;
  *lo = *hi = 0;
  for (size_t i = 0, n = runs_beside(t, item, line); i < n; i++) {
    GLAY_TextRun r;
    GLAY_TextAnnotationRun ann;
    if (!run_beside(t, item, i, &r, &ann) || !r.run->glyph_count) {
      continue;
    }
    for (size_t k = 0; k < r.decoration_count; k++) {
      if (r.decorations[k].box == td->box && r.decorations[k].first_line == td->first_line) {
        double a, z;
        if (t->annotation) {
          if (annotation_stretch(fr, g, &ann, &a, &z)) {
            *lo = !found || a < *lo ? a : *lo;
            *hi = !found || z > *hi ? z : *hi;
            found = true;
          }
          continue;
        }
        from = r.run->start < from ? r.run->start : from;
        to = r.run->end > to ? r.run->end : to;
      }
    }
  }
  if (from == SIZE_MAX) {
    return GLAYPAINT_OK;
  }
  memset(&lay, 0, sizeof lay);
  memset(&err, 0, sizeof err);
  if (glay_text_decoration_layout(item->fragment, from, to, GLAYINLINE_DECORATION_UNDERLINE, 0.0, 1.0, GLAYINLINE_DECORATION_SKIP_INK_NONE, &lay, &err) !=
      GLAY_OK) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  for (size_t i = 0; i < lay.segment_count; i++) {
    double a, z;
    seg_u(fr, g, &lay.segments[i].box, &a, &z);
    if (i == 0 || a < *lo) {
      *lo = a;
    }
    if (i == 0 || z > *hi) {
      *hi = z;
    }
  }
  glayinline_decoration_layout_free(&lay);
  return GLAYPAINT_OK;
}

/** What two places along a line may be apart and be one. */
#define NEAR (1.0 / 32.0)

/**
 * `at`, an end of the line under `run` (`end`: its greater one), on a whole device pixel where the line goes on there under another run of the decorating box. The
 * two are one line, and each would cover a part of the pixel between them, one over the other, which leaves some of what is behind.
 */
static double joined(const GLAY_PaintItem * item, const GLAY_LineText * line, const GLAY_TextDecoration * td, const GLAY_TextRun * run, const TextGlyphs * g,
    const Frame * fr, double at, bool end) {
  for (size_t i = 0; i < line->run_count; i++) {
    GLAY_TextRun r;
    bool decorated = false;
    if (!glay_text_run(item->fragment, i, &r) || r.run == run->run || !r.run->glyph_count) {
      continue;
    }
    for (size_t k = 0; k < r.decoration_count; k++) {
      decorated = decorated || (r.decorations[k].box == td->box && r.decorations[k].first_line == td->first_line);
    }
    for (size_t k = 0; decorated && k < r.run->glyph_count; k++) {
      double a, z;
      glyph_u(fr, g, &r.run->glyphs[k], &a, &z);
      if (z - a >= NEAR && fabs((end ? a : z) - at) < NEAR) {
        return rnd(at);
      }
    }
  }
  return at;
}

static double clamp_to(double v, double lo, double hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

static double dmax_(double a, double b) {
  return a > b ? a : b;
}

/**
 * `text-decoration-inset` (CSS Text Decoration 4): the start of the first fragment of the decorating box and the end of its last are moved
 * in by the amounts (out where they are negative); under `box-decoration-break: clone` each fragment is trimmed on its own, and percentages
 * are of the box's total inline size (slice) or the fragment's. An amount longer than a fragment goes on into the next.
 * `kept` receives the ends the line then has. What `auto` is the text leaves to the user agent: half of `thickness`, from one device pixel to two, as in Chromium.
 */
static GLAYPAINT_Result apply_inset(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_LineText * line, const GLAY_TextDecoration * td, const GLAY_TextRun * run,
    const TextGlyphs * g, const Frame * fr, const Decor * d, double thickness, double * spans, size_t * count, double kept[2]) {
  const double run_zoom = run->zoom;
  double lo, hi, ext, base, s, e, trim_s, trim_e, before, after, k0, k1;
  GLAY_TextBoxFragments f;
  bool first, last;
  GLAYPAINT_Result r = decorated_extent(t, item, line, td, g, fr, &lo, &hi);
  if (r != GLAYPAINT_OK || hi <= lo) {
    return r;
  }
  ext = hi - lo;
  memset(&f, 0, sizeof f);
  if (d->clone || td->first_line || t->annotation || !glay_text_box_fragments(item->fragment, td->box, &f)) {
    f.first = f.last = true;
    f.total = ext;
    f.before = 0;
  }
  base = (d->clone ? ext : f.total);
  if ((d->inset_start_pct || d->inset_end_pct || d->inset_start_calc || d->inset_end_calc) && td->style) {
    /* The decorating box's size is its border box's: what layout measures is its content. */
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)td->style;
    for (int k = fr->vertical ? 0 : 1; k < 4; k += 2) {
      double pad = 0, edge = 0;
      (void)glaypaint__read_length(gmark_css_computed_root(style, t->p.padding[k]), run_zoom, 0.0, &pad);
      if (!glaypaint__is_keyword(gmark_css_computed_root(style, t->p.border_style[k]), "none")) {
        (void)glaypaint__read_length(gmark_css_computed_root(style, t->p.border_width[k]), run_zoom, 0.0, &edge);
      }
      base += pad + edge;
    }
  }
  s = used_length(d, d->inset_start_calc, d->inset_start, d->inset_start_pct, base);
  e = used_length(d, d->inset_end_calc, d->inset_end, d->inset_end_pct, base);
  if (d->inset_auto) {
    s = e = clamp_to(thickness / 2.0, 1.0, 2.0);
  }
  before = f.before;
  after = f.total - before - ext;
  first = f.first;
  last = f.last;
  /* An amount goes past the fragment only where a fragment follows to take the rest: the last one is trimmed by all of it, which
     moves the start past the box's own end when the end is moved out further still. */
  trim_s = s >= 0 ? (last ? dmax_(s - before, 0) : clamp_to(s - before, 0, ext)) : (first ? s : 0);
  trim_e = e >= 0 ? (first ? dmax_(e - after, 0) : clamp_to(e - after, 0, ext)) : (last ? e : 0);
  /* The start is the right end in right-to-left text. */
  {
    /* The decorating box's own direction: a stretch of the other direction inside it does not turn its ends round. */
    const bool rtl = td->style && glaypaint__is_keyword(gmark_css_computed_root((const GMARK_CSS_Computed_Style *)td->style, t->p.direction), "rtl");
    k0 = rtl ? lo + trim_e : lo + trim_s;
    k1 = rtl ? hi - trim_s : hi - trim_e;
    kept[0] = k0;
    kept[1] = k1;
  }
  {
    size_t n = 0;
    for (size_t i = 0; i < *count; i++) {
      double a = spans[i * 2], b = spans[i * 2 + 1];
      if (k0 < lo && a <= lo + 0.5) {
        a = k0;
      }
      if (k1 > hi && b >= hi - 0.5) {
        b = k1;
      }
      a = a < k0 ? k0 : a;
      b = b > k1 ? k1 : b;
      if (b > a) {
        spans[n * 2] = a;
        spans[n * 2 + 1] = b;
        n++;
      }
    }
    *count = n;
  }
  return GLAYPAINT_OK;
}

typedef enum Kind { K_UNDER, K_OVER, K_THROUGH } Kind;

/** The stretches of the line, in device px of the frame's u, that a line over the run covers, a pair each: layout's, but in an annotation the run's own. */
static GLAYPAINT_Result stretches_of(const GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g, const Frame * fr,
    GLAYINLINE_DecorationLine kind, double offset, double rows, double ** out, size_t * count) {
  GLAYINLINE_DecorationLayout lay;
  GLAY_Error err;
  GLAY_Result gr;
  *out = NULL;
  *count = 0;
  if (t->annotation) {
    if (!(*out = malloc(2 * sizeof **out))) {
      return GLAYPAINT_ERR_OOM;
    }
    *count = annotation_stretch(fr, g, t->annotation, &(*out)[0], &(*out)[1]) ? 1 : 0;
    return GLAYPAINT_OK;
  }
  memset(&lay, 0, sizeof lay);
  memset(&err, 0, sizeof err);
  gr = glay_text_decoration_layout(item->fragment, run->run->start, run->run->end, kind, offset, rows, GLAYINLINE_DECORATION_SKIP_INK_NONE, &lay, &err);
  if (gr != GLAY_OK) {
    return gr == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : gr == GLAY_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_INTERNAL;
  }
  if (lay.segment_count && !(*out = malloc(lay.segment_count * 2 * sizeof **out))) {
    glayinline_decoration_layout_free(&lay);
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; i < lay.segment_count; i++) {
    seg_u(fr, g, &lay.segments[i].box, &(*out)[i * 2], &(*out)[i * 2 + 1]);
  }
  *count = lay.segment_count;
  glayinline_decoration_layout_free(&lay);
  return GLAYPAINT_OK;
}

static GLAYPAINT_Result one_line(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_LineText * line, const GLAY_TextDecoration * td,
    unsigned spaces, const GLAY_TextRun * run, const TextGlyphs * g, const Frame * fr, const Decor * d, Kind kind, double baseline, const Face * f, double zoom) {
  double t_f, rows, gap, top_f, top, dashes, dashes_top;
  double * segs = NULL;
  size_t seg_count = 0;
  GSHGEOM_Path * path = NULL;
  GLAYPAINT_Result r;
  double wave_x0 = 0, run_lo = 0, run_hi = 0, line_lo = 0, line_hi = 0;
  double kept[2] = {-HUGE_VAL, HUGE_VAL}; /* where `text-decoration-inset` ends the line */
  GLAYINLINE_DecorationLine layout_kind =
      kind == K_UNDER ? GLAYINLINE_DECORATION_UNDERLINE : kind == K_OVER ? GLAYINLINE_DECORATION_OVERLINE : GLAYINLINE_DECORATION_LINE_THROUGH;
  (void)item;
  (void)zoom;
  thickness_of(d, f, &t_f, &rows);
  if (t_f <= 0) {
    return GLAYPAINT_OK;
  }
  gap = ceil(t_f / 2.0) < 1.0 ? 1.0 : ceil(t_f / 2.0);
  if (kind == K_UNDER) {
    double offset = d->offset_auto ? 0.0 : used_length(d, d->offset_calc, d->offset_length, d->offset_percent, f->em);
    offset = offset > DECOR_FAR ? DECOR_FAR : offset < -DECOR_FAR ? -DECOR_FAR : offset;
    if (fr->typographic) {
      /* A column of a vertical typographic mode: the line stands off the edge of the em box, the em box being a square of the font size
         about the central baseline, which is half the difference of the rounded ascent and descent from the alphabetic one (CSS Text
         Decoration 4: "aligned as for under"; `auto` may be any place at or under the alphabetic baseline, and both pinned browsers put it
         there, on the left). The pinned Chromium leaves a pixel beyond the edge's whole pixels (tools/pixels/PROBES.md, section 19). */
      const double edge = d->side_right ? f->text_size / 2.0 + (f->text_asc - f->text_desc) / 2.0 : f->text_size / 2.0 - (f->text_asc - f->text_desc) / 2.0;
      const double off = d->offset_auto ? 0.0 : offset;
      top_f = d->side_right ? baseline - (floor(edge + 1.0) + off) - rows : baseline + floor(edge + 1.0) + off;
    }
    else if (d->position == POS_UNDER && fr->vertical) {
      /* A sideways column's `under`: below the typographic descender, a pixel clear, whatever the thickness. */
      top_f = baseline + floor(f->typo_desc + 1.0) + offset;
    }
    else if (d->position == POS_UNDER) {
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
    if (fr->typographic && d->side_right) {
      /* The underline took the over side, so the overline is drawn on the under side. */
      top_f = baseline + floor(f->text_size / 2.0 - (f->text_asc - f->text_desc) / 2.0 + 1.0);
    }
    else {
      top_f = baseline - f->text_asc - rows;
    }
    top = rnd(top_f);
  }
  else {
    top_f = baseline - f->text_asc / 3.0 - t_f / 2.0;
    top = rnd(top_f);
  }
  /* Dots and dashes are a stroke about a whole pixel, the one at or above the line's middle, or half a pixel below it where the thickness
     rounds to an odd number; the stroke is as wide as the thickness was before it was rounded (PROBES.md, sections 12 and 20). */
  dashes = rnd(t_f);
  dashes_top = floor(kind == K_THROUGH ? baseline - f->text_asc / 3.0 : top_f + t_f / 2.0) + (((long)dashes % 2) != 0 ? 0.5 : 0.0) - t_f / 2.0;
  if (!((top - baseline) - (top - baseline) == 0.0) || !(rows - rows == 0.0)) {
    return GLAYPAINT_OK; /* a face of no size has no place for a line */
  }
  if ((r = stretches_of(t, item, run, g, fr, layout_kind, (top - baseline), rows, &segs, &seg_count)) != GLAYPAINT_OK) {
    return r;
  }
  /* The stretches of the line, in device px: layout's, less where the line stays clear of ink. */
  {
    double * spans = NULL;
    size_t span_count = 0, span_cap = 0;
    Gaps gaps;
    memset(&gaps, 0, sizeof gaps);
    if (d->skip_ink != GLAYINLINE_DECORATION_SKIP_INK_NONE && kind != K_THROUGH && seg_count) {
      /* The line keeps its own thickness clear on either side of the ink, whose place the specification leaves open ("a small
         distance"), and both browsers stop growing that at 13 pixels, Firefox of CSS and Chromium of the device (PROBES.md, section 12). */
      const double dilation = rows < 1.0 ? 1.0 : rows > 13.0 ? 13.0 : rows;
      if ((r = ink_gaps(run, g, fr, baseline, top, top + rows, dilation, &gaps)) != GLAYPAINT_OK) {
        free(gaps.a);
        free(spans);
        free(segs);
        return r;
      }
      /* The pieces end on whole pixels, rounded to the nearest: the pinned Chromium cuts the stripe by a clip of whole device pixels, in a
         row as in a column (PROBES.md, sections 12 and 20). Half a pixel goes toward the page's start in a row. */
      for (size_t k = 0; k < gaps.count * 2; k++) {
        gaps.a[k] = fr->vertical && fr->s > 0 ? floor(gaps.a[k] + 0.5) : ceil(gaps.a[k] - 0.5);
      }
      if (gaps.count) {
        qsort(gaps.a, gaps.count, 2 * sizeof(double), cmp_gap); /* no gaps is no array */
      }
    }
    /* Each gap can cut one more piece out of a segment. */
    span_cap = seg_count + gaps.count + run->run->glyph_count + 2;
    spans = malloc(span_cap * 2 * sizeof *spans);
    if (!spans) {
      free(gaps.a);
      free(segs);
      return GLAYPAINT_ERR_OOM;
    }
    /* The line covers the run's own spaces too (white space kept at an end of the line is text that is decorated; whether it is skipped is
       text-decoration-skip-spaces's to say, below), which layout-inline's segments leave out. */
    double ext0 = 0, ext1 = 0, seg_lo = 0, seg_hi = 0;
    double edge_lo = 0, edge_hi = 0; /* the ends of what the run has of the line, before anything cuts it */
    double trim_lo = 0, trim_hi = 0; /* the ends of the line, where an inset moves them (`trimmed`) */
    const bool trimmed = trims(d);
    for (size_t i = 0; i < run->run->glyph_count; i++) {
      double a, z;
      glyph_u(fr, g, &run->run->glyphs[i], &a, &z);
      ext0 = i == 0 || a < ext0 ? a : ext0;
      ext1 = i == 0 || z > ext1 ? z : ext1;
    }
    line_lo = ext0;
    line_hi = ext1;
    /* A run of nothing but preserved spaces at an end of the line (hanging ones, or an inline box's own) has no segment of
       layout-inline's, which leaves those spaces out. Both browsers decorate them. Removed spaces have no advance, and so nothing to
       decorate. */
    if (!seg_count && ext1 > ext0) {
      double * one = realloc(segs, 2 * sizeof *one);
      if (!one) {
        free(gaps.a);
        free(spans);
        free(segs);
        return GLAYPAINT_ERR_OOM;
      }
      segs = one;
      segs[0] = ext0;
      segs[1] = ext1;
      seg_count = 1;
    }
    for (size_t i = 0; i < seg_count; i++) {
      double a, z;
      a = segs[i * 2];
      z = segs[i * 2 + 1];
      seg_lo = i == 0 || a < seg_lo ? a : seg_lo;
      seg_hi = i == 0 || z > seg_hi ? z : seg_hi;
    }
    for (size_t i = 0; i < seg_count; i++) {
      double x0, x1, cursor;
      x0 = segs[i * 2];
      x1 = segs[i * 2 + 1];
      if (x0 <= seg_lo + 1e-6 && ext0 < x0) {
        x0 = ext0;
      }
      if (x1 >= seg_hi - 1e-6 && ext1 > x1) {
        x1 = ext1;
      }
      edge_lo = i == 0 || x0 < edge_lo ? x0 : edge_lo;
      edge_hi = i == 0 || x1 > edge_hi ? x1 : edge_hi;
      cursor = x0;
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
    if (seg_count) {
      run_lo = segs[0];
      run_hi = segs[1];
      wave_x0 = run_lo;
      for (size_t i = 1; i < seg_count; i++) {
        double a, z;
        a = segs[i * 2];
        z = segs[i * 2 + 1];
        run_lo = a < run_lo ? a : run_lo;
        run_hi = z > run_hi ? z : run_hi;
      }
    }
    free(segs);
    r = GLAYPAINT_OK;
    if (span_count && trimmed) {
      r = apply_inset(t, item, line, td, run, g, fr, d, t_f, spans, &span_count, kept);
      if (kept[0] > -HUGE_VAL) { /* there was an end to move */
        trim_lo = kept[0];
        trim_hi = kept[1];
      }
    }
    if (r == GLAYPAINT_OK && span_count && spaces) {
      Gaps cells;
      memset(&cells, 0, sizeof cells);
      r = spacer_cells(t, item, line, run, g, fr, spaces, &cells);
      if (r == GLAYPAINT_OK && cells.count) {
        qsort(cells.a, cells.count, 2 * sizeof(double), cmp_gap);
        spans_cut(spans, &span_count, span_cap, cells.a, cells.count);
      }
      free(cells.a);
    }
    if (r != GLAYPAINT_OK) {
      free(spans);
      return r;
    }
    if (d->style == DECOR_WAVY) {
      double lo = 0, hi = 0;
      if ((r = decorated_extent(t, item, line, td, g, fr, &lo, &hi)) != GLAYPAINT_OK) {
        free(spans);
        return r;
      }
      wave_x0 = hi > lo ? lo : wave_x0; /* one wave along all that the box decorates on the line, whatever runs that is in */
      /* The wave is drawn as a stroke of its center line: the period and the swing grow with the thickness. */
      const bool own = d->spelling || d->grammar;
      const double px = t->h.ratio; /* the user agent's own line is of CSS px: a wave 6 long and 1.4 to a side, 1 thick */
      double period = own ? 6.0 * px : 4.0 * t_f + 3.0, amp = own && px > 1 ? 1.4 * px : t_f, center = top + t_f + (t_f < 2.0 ? 1.0 : 1.5);
      /* Both pinned browsers put a wave over the text, or through it, nearer the over side than an underline's is to its line: by
         twice the thickness and two pixels for the overline, by half that for the line-through (PROBES.md, sections 12 and 20). */
      if (kind != K_UNDER) {
        const double shift = 2.0 * t_f + (t_f < 2.0 ? 1.5 : 2.0);
        center -= kind == K_OVER ? shift : shift / 2.0;
      }
      /* A line one pixel thick is drawn lighter than the stroke of that width: Chromium's covers four fifths of it (and
         a spelling error's, whose wave is lower there too, less: PROBES.md, section 32). */
      double width = own ? (px > 1 ? px : 0.73) : t_f < 2.0 ? 0.8 * t_f : t_f;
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
        /* Where the text goes on in another run so does the stroke, which the rectangle below cuts there. */
        const double past = 2.0 * width, u0 = x0 <= run_lo && run_lo > lo ? x0 - past : x0, u1 = x1 >= run_hi && run_hi < hi ? x1 + past : x1;
        if ((s = add_wave(wave, fr, u0, u1, own ? wave_x0 + period / 4.0 : wave_x0, center, amp, period)) != GSHGEOM_OK) {
          gshgeom_path_destroy(wave);
          r = from_geom(s);
          break;
        }
        {
          /* The wave is kept to the band it swings in: its rectangle, which in a column is the page's rectangle that contains the frame's. */
          const GSHGEOM_Point c0 = fr_point(fr, x0, top - 6.0 * t_f - 6.0), c1 = fr_point(fr, x1, top + 4.0 * t_f + 8.0 + rows);
          r = glaypaint__text_stroke_path(t, g->node, wave, width, d->rgba,
              (const double[4]){c0.x < c1.x ? c0.x : c1.x, c0.y < c1.y ? c0.y : c1.y, c0.x < c1.x ? c1.x : c0.x, c0.y < c1.y ? c1.y : c0.y});
        }
      }
    }
    else if (span_count) {
      double lo = spans[0], hi = spans[1];
      for (size_t i = 0; i < span_count; i++) {
        lo = spans[i * 2] < lo ? spans[i * 2] : lo;
        hi = spans[i * 2 + 1] > hi ? spans[i * 2 + 1] : hi;
      }
      if (d->style == DECOR_DOTTED || d->style == DECOR_DASHED) {
        if ((r = trimmed ? GLAYPAINT_OK : decorated_extent(t, item, line, td, g, fr, &trim_lo, &trim_hi)) != GLAYPAINT_OK) {
          free(spans);
          return r;
        }
        line_lo = trim_lo;
        line_hi = trim_hi;
        if (line_hi > line_lo) {
          /* (The run's own spaces at an end are past what layout-inline's segments cover.) */
          lo = trimmed || line_lo < edge_lo ? line_lo : edge_lo;
          hi = trimmed || line_hi > edge_hi ? line_hi : edge_hi;
        }
        if (trimmed) {
          edge_lo = edge_lo < line_lo ? line_lo : edge_lo;
          edge_hi = edge_hi > line_hi ? line_hi : edge_hi;
        }
        if (!fr->vertical) {
          /* The marks are laid between whole device pixels, both ends cut down to one (PROBES.md, section 12). */
          lo = floor(lo + 1e-6);
          hi = floor(hi + 1e-6);
        }
      }
      r = glaypaint__text_path_new(t, &path);
      for (size_t i = 0; i < span_count && r == GLAYPAINT_OK; i++) {
        double x0 = spans[i * 2], x1 = spans[i * 2 + 1];
        GSHGEOM_Result s = GSHGEOM_OK;
        if (d->style == DECOR_SOLID || d->style == DECOR_DOUBLE) {
          x0 = fabs(x0 - line_lo) < NEAR && !(fabs(x0 - kept[0]) < NEAR) ? joined(item, line, td, run, g, fr, x0, false) : x0;
          x1 = fabs(x1 - line_hi) < NEAR && !(fabs(x1 - kept[1]) < NEAR) ? joined(item, line, td, run, g, fr, x1, true) : x1;
        }
        if (x1 <= x0) {
          continue;
        }
        switch (d->style) {
          case DECOR_SOLID: s = fr_rect(path, fr, x0, top, x1 - x0, rows); break;
          case DECOR_DOUBLE:
            s = fr_rect(path, fr, x0, top, x1 - x0, rows);
            if (s == GSHGEOM_OK) {
              /* The second line lies further from the text: below an underline or a line-through, above an overline. It is a pixel past
                 the thickness before that was cut to whole rows, and a line-through's whole pixels of that (section 12). */
              const double past = kind == K_THROUGH ? floor(t_f + 1.0) : t_f + 1.0;
              const double second = kind == K_THROUGH ? top : top_f;
              s = fr_rect(path, fr, x0, rnd(kind == K_OVER ? second - past : second + past), x1 - x0, rows);
            }
            break;
          case DECOR_DOTTED:
          case DECOR_DASHED: {
            /* All that the box decorates on the line is one row of dots, whatever runs that is in; ink, and the spaces a value skips, cut it
               and do not begin another (both pinned browsers: PROBES.md, section 12). */
            const bool from = x0 <= edge_lo + 1e-6, to = x1 >= edge_hi - 1e-6;
            Window win = {-HUGE_VAL, HUGE_VAL, from ? -HUGE_VAL : x0, to ? HUGE_VAL : x1};
            if (from && lo < x0 - 0.5) {
              win.w0 = x0;
            }
            if (to && hi > x1 + 0.5) {
              win.w1 = x1;
            }
            s = add_dashes(path, fr, lo, hi, &win, dashes_top, dashes, t_f, d->style);
            break;
          }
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
  return glaypaint__read_length(gmark_css_computed_root(style, t->p.font_size), 1.0, 0.0, &px) ? px : 0.0;
}

/** The style whose font the lines of `td` have their thickness, place and percentages of. */
static const GMARK_CSS_Computed_Style * font_style(const GLAY_TextDecoration * td) {
  return (const GMARK_CSS_Computed_Style *)(td->font_box ? glay_box_style(td->font_box) : td->style);
}

/**
 * How far `position: relative` moves the decoration of `td` across the line: as the decorating box and its ancestors are,
 * and not by a descendant's offset, which moves its text and the stretch of the line under it along the line, but leaves the
 * line where the decorating box puts it (Chromium: tools/pixels/PROBES.md, section 12). Layout gives the
 * displacement of a run, which is the sum along the whole chain of boxes above it, so it is read off a run that sits
 * directly in the decorating box, or, where none does on this line, the least moved of the runs it decorates.
 */
static void displacement_of(const GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_LineText * line, const GLAY_TextDecoration * td, double * dx, double * dy) {
  double best = -1;
  *dx = *dy = 0;
  for (size_t i = 0, n = runs_beside(t, item, line); i < n; i++) {
    GLAY_TextRun r;
    GLAY_TextAnnotationRun ann;
    bool decorated = false, direct;
    if (!run_beside(t, item, i, &r, &ann) || !r.run->glyph_count) {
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

/** The kinds of line (bits: 1 underline, 2 overline, 4 line-through) an ancestor's decoration may not draw over the text of `run`: the boxes between the run
    and the decorating box that say `text-decoration-skip-self` (CSS Text Decoration 4: "skip this element ... don't draw across it, don't propagate to it"). */
static unsigned skipped_kinds(GLAYPAINT_Text * t, const GLAY_TextRun * run, const GLAY_TextDecoration * td) {
  unsigned mask = 0;
  for (const GLAY_Box * b = run->box, * split; b && b != td->box; b = (split = glay_box_split_inline(b)) ? split : glay_box_parent(b)) {
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
    const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, t->p.decoration_skip_self) : NULL;
    if (!v) {
      continue;
    }
    if (has_word(v, "skip-all")) {
      mask |= 7u;
    }
    mask |= (has_word(v, "skip-underline") ? 1u : 0u) | (has_word(v, "skip-overline") ? 2u : 0u) | (has_word(v, "skip-line-through") ? 4u : 0u);
  }
  return mask;
}

/**
 * The page x, in device px, of the alphabetic baseline of a column's run. A run turned a quarter has its glyphs' origins on it; an upright
 * run stands on the line's central axis (the pen's x), and its alphabetic baseline lies where the same face turned would have it, the
 * half of the difference of the ascent and the descent toward the under side of the axis. Where the half falls on a pixel edge it is
 * the over side's that is whole (Chromium: the leading above the text is the half-leading rounded down).
 */
static double column_baseline(const GLAY_TextRun * run, const TextGlyphs * where, const Frame * fr) {
  const GLAYINLINE_PlacedGlyph * p = &run->run->glyphs[0];
  Face own;
  double raw;
  if (run->quarter_turns != 0) {
    raw = (where->x + p->x);
  }
  else {
    face_of(run, 1.0, &own);
    raw = (where->x + p->pen_x) - (double)fr->s * (own.asc - own.desc) / 2.0;
  }
  return rnd(raw);
}

void glaypaint__column_extent(const GLAY_TextRun * run, const TextGlyphs * g, double * x0, double * x1) {
  Frame fr;
  Face f;
  double base;
  memset(&fr, 0, sizeof fr);
  fr.s = run->quarter_turns == 3 ? -1 : 1;
  face_of(run, 1.0, &f);
  if (!run->quarter_turns) {
    /* An upright run stands centered on the line's central axis. */
    const double center = (g->x + run->run->glyphs[0].pen_x);
    *x0 = center - (f.asc + f.desc) / 2.0;
    *x1 = center + (f.asc + f.desc) / 2.0;
    return;
  }
  base = column_baseline(run, g, &fr);
  *x0 = base - (fr.s > 0 ? f.desc : f.asc);
  *x1 = base + (fr.s > 0 ? f.asc : f.desc);
}

double glaypaint__decor_reach(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const GMARK_CSS_Computed_Style * over) {
  GLAY_LineText line;
  double reach = 0;
  if (!glay_fragment_line_text(item->fragment, &line)) {
    return 0;   /* nothing is drawn either */
  }
  for (size_t n = 0; n < run->decoration_count; n++) {
    const GLAY_TextDecoration * td = &run->decorations[n];
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)td->style, * read = over ? over : style;
    double em, thick = 0, offset = 0, dx, dy, far;
    if (!style) {
      continue;
    }
    em = font_px(t, font_style(td)) * run->zoom;
    /* `auto` and `from-font` are left to the ems: a font's own numbers are of 16 bits, and seldom more than a tenth of one. */
    (void)glaypaint__read_length(gmark_css_computed_root(read, t->p.decoration_thickness), run->zoom, em, &thick);
    (void)glaypaint__read_length(gmark_css_computed_root(read, t->p.underline_offset), run->zoom, em, &offset);
    displacement_of(t, item, &line, td, &dx, &dy);
    /* A double line is three thicknesses high and a wave four, on one side of its place or the other. */
    far = 64 * em + 4 * gmath_fabs(thick) + gmath_fabs(offset) + gmath_fabs(dx - run->dx) + gmath_fabs(dy - run->dy) +
          gmath_fabs(box_shift(t, item, td->box) - box_shift(t, item, run->box));
    reach = far > reach ? far : reach;
  }
  return reach;
}

GLAYPAINT_Result glaypaint__decor_draw(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g, bool through) {
  return glaypaint__decor_draw_ex(t, item, run, g, through, NULL, NULL);
}

GLAYPAINT_Result glaypaint__decor_draw_ex(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g, bool through,
    const GMARK_CSS_Computed_Style * over, const double * recolor) {
  GLAY_LineText line;
  double baseline, across;
  GLAYPAINT_Result r;
  double own_size;
  unsigned spaces;
  bool letter;
  Frame fr;
  if (!run->decoration_count || !run->run->glyph_count) {
    return GLAYPAINT_OK;
  }
  if (!glay_fragment_line_text(item->fragment, &line)) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  memset(&fr, 0, sizeof fr);
  fr.vertical = run->vertical || run->quarter_turns != 0;
  fr.s = run->quarter_turns == 3 ? -1 : 1;
  if (fr.vertical && run->style) {
    const GMARK_CSS_Value * wm = gmark_css_computed_root((const GMARK_CSS_Computed_Style *)run->style, t->p.writing_mode);
    fr.typographic = glaypaint__is_keyword(wm, "vertical-rl") || glaypaint__is_keyword(wm, "vertical-lr");
    if (fr.typographic) {
      /* `text-orientation: sideways` sets every glyph of the column on the alphabetic baseline, as the sideways modes do, and the
         pinned Chromium places the lines by that baseline then (PROBES.md, section 20). */
      const GMARK_CSS_Property_Id orient = gmark_css_registry_find_property(t->h.painter->registry, "text-orientation", 16);
      const GMARK_CSS_Value * ov = orient ? gmark_css_computed_root((const GMARK_CSS_Computed_Style *)run->style, orient) : NULL;
      fr.typographic = !(ov && (glaypaint__is_keyword(ov, "sideways") || glaypaint__is_keyword(ov, "sideways-right")));
    }
  }
  own_size = font_px(t, (const GMARK_CSS_Computed_Style *)run->style);
  letter = glay_text_letter(item->fragment, NULL, NULL, NULL);
  if (letter && run->zoom > 0) {
    own_size = run->run->size / run->zoom; /* the size the alignment gave an initial letter, whatever its `font-size` */
  }
  spaces = spaces_mode(t, (const GMARK_CSS_Computed_Style *)run->style);
  /* `decorations` is innermost first; the outermost is painted first. */
  for (size_t n = run->decoration_count; n-- > 0;) {
    const GLAY_TextDecoration * td = &run->decorations[n];
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)td->style;
    TextGlyphs where = *g;
    Face face;
    Decor d;
    double dx, dy, size = style ? font_px(t, font_style(td)) : 0.0;
    unsigned skipped;
    if (!style) {
      continue;
    }
    if ((r = read_decor(t, td->box, over ? over : style, run->zoom, &d)) != GLAYPAINT_OK) {
      return r;
    }
    d.side_right = d.side_right || (!d.side_left && td->underline_right);
    if (d.spelling || d.grammar) {
      const bool spelling = d.spelling, grammar = d.grammar;
      /* The user agent's own line: it disregards every other sub-property, and the color is its own (the pinned Chromium's: red for a
         misspelling, silver for a grammar error, a wavy line of the automatic thickness). */
      memset(&d, 0, sizeof d);
      d.spelling = spelling;
      d.grammar = grammar;
      d.under = true;
      d.style = DECOR_WAVY;
      d.thick_length = t->h.ratio;
      d.offset_auto = true;
      d.position = POS_AUTO;
      d.skip_ink = GLAYINLINE_DECORATION_SKIP_INK_NONE;
      d.rgba[0] = style && gmark_css_computed_root(style, t->p.decoration_line) && has_word(gmark_css_computed_root(style, t->p.decoration_line), "grammar-error")
                      ? 192.0 / 255.0
                      : 1.0;
      d.rgba[1] = d.rgba[0] == 1.0 ? 0.0 : 192.0 / 255.0;
      d.rgba[2] = d.rgba[1];
      d.rgba[3] = 1.0;
    }
    if (recolor) {
      memcpy(d.rgba, recolor, sizeof d.rgba);
    }
    if (!(through ? d.through : d.under || d.over)) {
      continue;
    }
    skipped = skipped_kinds(t, run, td);
    /* A line is the decorating box's: its thickness and position come from that box's font, over every run it covers. In a block inside that
       box it is the block's own anonymous inline box that decorates (CSS Text Decoration 4, 2.1). */
    face_of(run, own_size > 0 && size > 0 ? size / own_size : 1.0, &face);
    if (size > 0) {
      face.em = size * run->zoom; /* a percentage is of the computed size, not the one `font-size-adjust` uses */
    }
    if (letter) {
      /* An overline is over the letter and a line-through crosses the letter (CSS Text Decoration 4, "Determining the Position and
         Thickness of Line Decorations": the first is at the highest over edge of the text, the second is placed anew in text of another
         size, that it "remains effectively crossed out"), and a column's lines stand off its em box; the rest is the decorating box's
         font's, from the letter's own baseline. */
      Face own;
      face_of(run, 1.0, &own);
      face.text_asc = own.asc;
      face.text_desc = own.desc;
      face.text_size = own.size;
    }
    displacement_of(t, item, &line, td, &dx, &dy);
    /* The text's own stretch moves with it; only the line's place across is the decorating box's, which `vertical-align` of a box inside
       that one does not move (CSS Text Decoration 4, "Determining the Position and Thickness of Line Decorations"). */
    across = box_shift(t, item, td->box) - box_shift(t, item, run->box);
    if (!fr.vertical) {
      where.y = g->y - run->dy + dy + across;
      baseline = rnd(where.y + run->run->glyphs[0].y);
      fr.ink = rnd(g->y + run->run->glyphs[0].y) - baseline;
    }
    else {
      where.x = g->x - run->dx + dx + across;
      baseline = 0.0;
      fr.bx = column_baseline(run, &where, &fr);
      fr.ink = g->x - where.x;
    }
    if (!through) {
      if (d.under && !(skipped & 1u) && (r = one_line(t, item, &line, td, spaces, run, &where, &fr, &d, K_UNDER, baseline, &face, run->zoom)) != GLAYPAINT_OK) {
        return r;
      }
      if (d.over && !(skipped & 2u) && (r = one_line(t, item, &line, td, spaces, run, &where, &fr, &d, K_OVER, baseline, &face, run->zoom)) != GLAYPAINT_OK) {
        return r;
      }
    }
    else if (!(skipped & 4u) && (r = one_line(t, item, &line, td, spaces, run, &where, &fr, &d, K_THROUGH, baseline, &face, run->zoom)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}
