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
 * The scrollbars of a scroll container (CSS Scrollbars 1; CSS Overflow 3, 5), as the flat shapes the painter draws: a
 * track that fills the gutter layout reserved, a thumb on it and, where two scrollbars meet, the corner.
 *
 * What the text decides is where the scrollbars are (layout's gutters and the flags of which ones show), their thickness
 * (the gutter's), the two colors `scrollbar-color` gives (the thumb's and the track's) and that `scrollbar-width: none`
 * has none. How a thumb looks is the user agent's ("the scrollbar thumb... UA-defined"): the pinned browsers draw
 * different platform scrollbars (arrow buttons in one, a thin pill in the other), and Chromium's screenshot cuts the
 * viewport's own off. So this painter draws one flat design, the same for every box: a track the width of the gutter, a
 * pill a quarter of the thickness (rounded to a device pixel) in from each edge, whose length is the scrollport's share of the scrolling area of the
 * track (no shorter than twice the thickness, nor longer than the track less its insets) and whose place along the
 * track is the offset's share of the offset's range, from the end the content starts at. A scrollbar with nothing to
 * scroll, an axis the box does not overflow in, has its track and no thumb.
 */

#include "scroll.h"

#include <ghoti.io/markup/css/css_forced_colors.h>

#include <math.h>
#include <string.h>

static double dmax(double a, double b) {
  return a > b ? a : b;
}

static double dmin(double a, double b) {
  return a < b ? a : b;
}

/** The colors a scrollbar uses when `scrollbar-color` is `auto` and the used color scheme is light (CSS Scrollbars 1,
    2: "auto: Implementation-defined colors appropriate for the user's platform"): Chromium's, measured. */
static const double DEFAULT_THUMB[4] = {139.0 / 255, 139.0 / 255, 139.0 / 255, 1};
static const double DEFAULT_TRACK[4] = {252.0 / 255, 252.0 / 255, 252.0 / 255, 1};
/** The pair of the dark scheme: the track and the thumb the pinned Chromium draws under `color-scheme: dark` (tools/pixels/PROBES.md, section 6). */
static const double DARK_THUMB[4] = {159.0 / 255, 159.0 / 255, 159.0 / 255, 1};
static const double DARK_TRACK[4] = {44.0 / 255, 44.0 / 255, 44.0 / 255, 1};

static void fill(GLAYPAINT_BarFill * out, size_t * count, double x, double y, double w, double h, double radius, const double rgba[4]) {
  if (w <= 0 || h <= 0 || rgba[3] <= 0) {
    return;
  }
  out[*count].x = x;
  out[*count].y = y;
  out[*count].w = w;
  out[*count].h = h;
  out[*count].radius = radius;
  out[*count].triangle = false;
  memcpy(out[*count].rgba, rgba, sizeof out[*count].rgba);
  (*count)++;
}

/** A triangle with corners (x0, y0), (x1, y1) and (x2, y2): an arrow of a scrollbar button. */
static void triangle(GLAYPAINT_BarFill * out, size_t * count, const double x[3], const double y[3], const double rgba[4]) {
  double x0 = dmin(x[0], dmin(x[1], x[2])), x1 = dmax(x[0], dmax(x[1], x[2]));
  double y0 = dmin(y[0], dmin(y[1], y[2])), y1 = dmax(y[0], dmax(y[1], y[2]));
  if (rgba[3] <= 0) {
    return;
  }
  fill(out, count, x0, y0, x1 - x0, y1 - y0, 0, rgba);
  out[*count - 1].triangle = true;
  for (int i = 0; i < 3; i++) {
    out[*count - 1].px[i] = x[i];
    out[*count - 1].py[i] = y[i];
  }
}

/** One axis of a scrollbar: where its track is and how its thumb lies on it. */
typedef struct Bar {
  bool shown;
  double x, y, w, h; ///< The strip the track fills, which runs the box's whole side.
  double lo, hi;     ///< The track's extent along the axis, which is the strip less the other bar's, where there is one.
  double thick;
  bool vertical;
  double port, area, offset, min, max; ///< The scrollport and the scrolling area along the axis, the offset and its range, in device px.
  bool reversed;                       ///< The content starts at the far end of the track.
  double button;                       ///< The length of the arrow button at each end of the track, 0 for none.
} Bar;

static double rnd(double v) {
  return floor(v + 0.5);
}

static void thumb(const Bar * b, const double rgba[4], GLAYPAINT_BarFill * out, size_t * count) {
  double inset = rnd(b->thick / 4), avail = (b->hi - b->lo) - 2 * b->button - 2 * inset, length, frac, at, cross = b->thick - 2 * inset;
  if (b->max <= b->min || b->area <= b->port || avail <= 0 || cross <= 0) {
    return; /* nothing to scroll: the track alone */
  }
  length = rnd(dmin(avail, dmax(2 * b->thick, avail * b->port / b->area)));
  frac = (b->offset - b->min) / (b->max - b->min);
  at = rnd((avail - length) * (b->reversed ? 1 - frac : frac));
  if (b->vertical) {
    fill(out, count, b->x + inset, b->lo + b->button + inset + at, cross, length, cross / 2, rgba);
  }
  else {
    fill(out, count, b->lo + b->button + inset + at, b->y + inset, length, cross, cross / 2, rgba);
  }
}

/**
 * The two arrows of a bar's buttons: a square of the bar's thickness at each end of the track, whose arrow is a right-angled
 * triangle in the thumb's color, `a` pixels high and `2a` wide with `a` a quarter of the thickness (at least one pixel),
 * centered in its square on whole pixels, the apex toward the end of the bar the button is at.
 */
static void arrows(const Bar * b, const double rgba[4], GLAYPAINT_BarFill * out, size_t * count) {
  double a = floor(b->thick / 4), t = b->thick;
  if (a < 1) {
    a = 1;
  }
  for (int end = 0; end < 2; end++) {
    double s0 = end == 0 ? b->lo : b->hi - t;        /* where the button's square starts along the bar */
    double lat = floor((t - 2 * a) / 2), alo = floor((t - a) / 2);
    double x[3], y[3];
    if (b->vertical) {
      double left = b->x + lat, top = s0 + alo;
      x[0] = left;         x[1] = left + 2 * a; x[2] = left + a;
      if (end == 0) { y[0] = top + a; y[1] = top + a; y[2] = top; }
      else          { y[0] = top;     y[1] = top;     y[2] = top + a; }
    }
    else {
      double left = s0 + alo, top = b->y + lat;
      y[0] = top;          y[1] = top + 2 * a; y[2] = top + a;
      if (end == 0) { x[0] = left + a; x[1] = left + a; x[2] = left; }
      else          { x[0] = left;     x[1] = left;     x[2] = left + a; }
    }
    triangle(out, count, x, y, rgba);
  }
}

GLAYPAINT_Result glaypaint__scrollbar_fills(const GLAYPAINT_Painter * painter, GLAY_Context * context, const GLAY_Environment * env,
    const GMARK_CSS_Computed_Style * style, const GLAY_Fragment * fragment, double dpr, const double pad[4], GLAYPAINT_BarFill out[],
    size_t * count, const char ** refused) {
  const GLAY_FragmentScroll * sc = fragment ? glay_fragment_scroll(fragment) : NULL;
  const GMARK_CSS_Flow * flow = fragment ? glay_fragment_flow(fragment) : NULL;
  GLAYPAINT_ScrollGeometry g;
  double gutter[4], gx_left, gx_right, gy_top, gy_bottom;
  double thumb_rgba[4], track_rgba[4];
  Bar v, h;
  bool horizontal_flow;
  *count = 0;
  *refused = NULL;
  if (!sc || !flow || !style || !sc->scroll_container || !(sc->inline_scrollbar || sc->block_scrollbar) ||
      !glaypaint__scroll_geometry(context, env, fragment, &g)) {
    return GLAYPAINT_OK;
  }
  glaypaint__physical_gutters(fragment, gutter);
  gx_left = glaypaint__snap(gutter[GMARK_CSS_SIDE_LEFT] * dpr);
  gx_right = glaypaint__snap(gutter[GMARK_CSS_SIDE_RIGHT] * dpr);
  gy_top = glaypaint__snap(gutter[GMARK_CSS_SIDE_TOP] * dpr);
  gy_bottom = glaypaint__snap(gutter[GMARK_CSS_SIDE_BOTTOM] * dpr);
  horizontal_flow = g.horizontal;

  /* The colors: `auto`, or the thumb's and the track's. */
  if (gmark_css_computed_forced_colors(style)) {
    /* Forced colors: the bar is drawn in the system colors, a `Canvas` track and a `CanvasText` thumb (scrollbar-color computes to `auto`). */
    if (!glaypaint__system_color(painter, style, "CanvasText", glaypaint__dark(style), thumb_rgba) ||
        !glaypaint__system_color(painter, style, "Canvas", glaypaint__dark(style), track_rgba)) {
      return GLAYPAINT_ERR_INTERNAL;
    }
  }
  else if (glaypaint__dark(style)) {
    memcpy(thumb_rgba, DARK_THUMB, sizeof thumb_rgba);
    memcpy(track_rgba, DARK_TRACK, sizeof track_rgba);
  }
  else {
    memcpy(thumb_rgba, DEFAULT_THUMB, sizeof thumb_rgba);
    memcpy(track_rgba, DEFAULT_TRACK, sizeof track_rgba);
  }
  {
    GMARK_CSS_Property_Id id = gmark_css_registry_find_property(painter->registry, "scrollbar-color", 15);
    const GMARK_CSS_Value * value = id ? gmark_css_computed_root(style, id) : NULL;
    if (value && !glaypaint__is_keyword(value, "auto")) {
      const GMARK_CSS_Value * first = value->kind == GMARK_CSS_VAL_LIST && value->child_count == 2 ? &value->children[0] : NULL;
      const GMARK_CSS_Value * second = first ? &value->children[1] : NULL;
      GLAYPAINT_ColorKind k1, k2;
      if (!first) {
        return GLAYPAINT_ERR_INTERNAL;
      }
      k1 = glaypaint__read_color(painter, style, first, thumb_rgba);
      k2 = glaypaint__read_color(painter, style, second, track_rgba);
      if (k1 == GLAYPAINT_COLOR_ERROR || k2 == GLAYPAINT_COLOR_ERROR) {
        return GLAYPAINT_ERR_INTERNAL;
      }
      if (k1 == GLAYPAINT_COLOR_UNRESOLVED || k2 == GLAYPAINT_COLOR_UNRESOLVED) {
        *refused = "color-space";
        return GLAYPAINT_OK;
      }
    }
  }

  memset(&v, 0, sizeof v);
  memset(&h, 0, sizeof h);
  v.vertical = true;
  /* Which axis of the fragment each scrollbar scrolls, and whether it shows. */
  v.shown = horizontal_flow ? sc->block_scrollbar : sc->inline_scrollbar;
  h.shown = horizontal_flow ? sc->inline_scrollbar : sc->block_scrollbar;
  {
    /* Each scrollbar lies in the gutter that is not empty; with both gutters it takes the one at the end of its axis. */
    bool v_left = gx_left > 0 && (gx_right <= 0 || (horizontal_flow ? gmark_css_flow_inline_side(flow, true) == GMARK_CSS_SIDE_LEFT
                                                                    : gmark_css_flow_block_side(flow, true) == GMARK_CSS_SIDE_LEFT &&
                                                                          (env->scrollbar_placement & GLAY_SCROLLBAR_RL_LEFT)));
    bool h_top = gy_top > 0 && gy_bottom <= 0;
    double gx = v_left ? gx_left : gx_right, gy = h_top ? gy_top : gy_bottom;
    v.thick = gx;
    h.thick = gy;
    v.x = v_left ? pad[0] : pad[0] + pad[2] - gx;
    v.y = pad[1];
    v.w = gx;
    v.h = pad[3];
    h.x = pad[0] + (v.shown && v_left ? gx : 0);
    h.y = h_top ? pad[1] : pad[1] + pad[3] - gy;
    h.w = pad[2] - (v.shown ? gx : 0);
    h.h = gy;
    v.lo = pad[1] + (h.shown && h_top ? gy : 0);
    v.hi = pad[1] + pad[3] - (h.shown && !h_top ? gy : 0);
    h.lo = h.x;
    h.hi = h.x + h.w;
    v.shown = v.shown && gx > 0;
    h.shown = h.shown && gy > 0;
  }
  /* The scrolling area and the offset along each axis, which logical axis each is. */
  {
    double iport = g.inline_port * dpr, iarea = g.inline_area * dpr, ioff = g.inline_offset * dpr, imax = g.inline_max * dpr;
    double bport = g.block_port * dpr, barea = g.block_area * dpr, boff = g.block_offset * dpr, bmax = g.block_max * dpr,
           bmin = g.block_min * dpr;
    Bar * for_inline = horizontal_flow ? &h : &v, * for_block = horizontal_flow ? &v : &h;
    for_inline->port = iport;
    for_inline->area = iarea;
    for_inline->offset = ioff;
    for_inline->min = g.inline_min * dpr;
    for_inline->max = imax + g.inline_min * dpr;
    for_inline->reversed = g.inline_reversed;
    for_block->port = bport;
    for_block->area = barea;
    for_block->offset = boff;
    for_block->min = bmin;
    for_block->max = bmax + bmin;
    for_block->reversed = g.block_reversed;
  }
  /* The tracks, then the thumbs; the corner is the part of the vertical strip beside the horizontal bar. */
  if (v.shown) {
    fill(out, count, v.x, v.y, v.w, v.h, 0, track_rgba);
  }
  if (h.shown) {
    fill(out, count, h.x, h.y, h.w, h.h, 0, track_rgba);
  }
  if (painter->scrollbar_buttons) {
    /* A bar with room for two buttons has them; a shorter one stays a track. */
    if (v.shown && v.hi - v.lo >= 2 * v.thick) {
      v.button = v.thick;
    }
    if (h.shown && h.hi - h.lo >= 2 * h.thick) {
      h.button = h.thick;
    }
    if (v.button > 0) {
      arrows(&v, thumb_rgba, out, count);
    }
    if (h.button > 0) {
      arrows(&h, thumb_rgba, out, count);
    }
  }
  if (v.shown) {
    thumb(&v, thumb_rgba, out, count);
  }
  if (h.shown) {
    thumb(&h, thumb_rgba, out, count);
  }
  return GLAYPAINT_OK;
}
