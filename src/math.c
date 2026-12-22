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
 * What a formula draws besides its text (MathML Core's "extra graphical items"): the bar of a fraction, the sign and the overbar of a
 * root, stretched and large operators, the strokes of an enclosure. Layout has placed every one; each is drawn, where the element is
 * visible, in its `color`, and in nothing else that a text run takes: "the fraction bar must be painted with the color of the <mfrac>
 * element", and so for the others. So there is no `-webkit-text-fill-color` or stroke, shadow, decoration or highlight on them,
 * and they are no part of the text that `background-clip: text` cuts a background to.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "math.h"
#include "text_internal.h"

#include <ghoti.io/layout/geometry.h>
#include <ghoti.io/math/elementary.h>
#include <ghoti.io/shape-geometry/shapes.h>

#include <string.h>

static double px(GLAY_Unit u) {
  return glay_unit_to_px(u);
}

static double least(double a, double b) {
  return a < b ? a : b;
}

static double most(double a, double b) {
  return a > b ? a : b;
}

static GLAYPAINT_Result from_geom(GSHGEOM_Result r) {
  return r == GSHGEOM_OK ? GLAYPAINT_OK : r == GSHGEOM_ERR_OOM ? GLAYPAINT_ERR_OOM : r == GSHGEOM_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_INTERNAL;
}

/** A point of the fragment's flow, in physical px from its top left corner. */
static bool point(const GMARK_CSS_Flow * flow, GLAY_Unit width, GLAY_Unit height, GLAY_LogicalOffset at, double * x, double * y) {
  GLAY_LogicalRect r;
  GLAY_PhysicalRect p;
  bool clamped = false;
  memset(&r, 0, sizeof r);
  r.offset = at;
  if (glay_logical_to_physical(flow, width, height, &r, &p, &clamped) != GLAY_OK) {
    return false;
  }
  *x = px(p.x);
  *y = px(p.y);
  return true;
}

/** The length of a bar on device pixels: each end at the nearest. */
static void bar_length(double from, double size, double dpr, double * at, double * length) {
  *at = glaypaint__snap(from * dpr);
  *length = glaypaint__snap((from + size) * dpr) - *at;
}

/** The thickness of a bar on device pixels, and never less than one of them. No text says how a bar whose edges fall between pixels is
 * drawn and the two browsers differ, so this is as Chromium draws it: as a line. Its middle goes to the nearest edge of a pixel, or to
 * the middle of the pixel after that where the thickness covers an odd number from there, and its two edges each to the nearest. */
static void bar_thickness(double from, double size, double dpr, double * at, double * length) {
  const double w = size * dpr, middle = (from + size / 2) * dpr, line = glaypaint__snap(middle);
  const double half = (glaypaint__snap(middle + w) - line) / 2;
  const double p = half != glaypaint__snap(half) ? line + 0.5 : line;
  *at = glaypaint__snap(p - w / 2);
  *length = most(glaypaint__snap(p + w / 2) - *at, 1);
}

static GSHGEOM_Point at(double x, double y) {
  GSHGEOM_Point p = {x, y, 0};
  return p;
}

/** A straight stroke as the rectangle it covers, its ends cut square. */
static GLAYPAINT_Result line_shape(double x0, double y0, double x1, double y1, double thickness, GSHGEOM_Path * path) {
  const double dx = x1 - x0, dy = y1 - y0, length = gmath_hypot(dx, dy);
  GSHGEOM_Result r;
  double nx, ny;
  if (!(length > 0)) {
    return GLAYPAINT_OK; /* a butt-capped stroke of no length covers nothing */
  }
  nx = -dy / length * (thickness / 2);
  ny = dx / length * (thickness / 2);
  if ((r = gshgeom_path_move_to(path, at(x0 + nx, y0 + ny))) != GSHGEOM_OK || (r = gshgeom_path_line_to(path, at(x1 + nx, y1 + ny))) != GSHGEOM_OK ||
      (r = gshgeom_path_line_to(path, at(x1 - nx, y1 - ny))) != GSHGEOM_OK || (r = gshgeom_path_line_to(path, at(x0 - nx, y0 - ny))) != GSHGEOM_OK) {
    return from_geom(r);
  }
  return from_geom(gshgeom_path_close(path));
}

static GLAYPAINT_Result round_rect(GSHGEOM_Path * path, double x, double y, double w, double h, double rx, double ry) {
  GSHGEOM_Corner corner[4];
  if (!(w > 0) || !(h > 0)) {
    return GLAYPAINT_OK;
  }
  for (int i = 0; i < 4; i++) {
    corner[i].rx = least(most(rx, 0), w / 2);
    corner[i].ry = least(most(ry, 0), h / 2);
  }
  return from_geom(gshgeom_path_add_rounded_rect(path, x, y, w, h, corner, 0, 0));
}

GLAYPAINT_Result glaypaint__math_shape(const GLAY_MathItem * item, const GMARK_CSS_Flow * flow, GLAY_Unit width, GLAY_Unit height, double x,
    double y, double dpr, GSHGEOM_Path * path) {
  const double t = px(item->thickness) * dpr;
  GLAY_PhysicalRect p;
  bool clamped = false;
  if (item->kind == GLAY_MATH_ITEM_LINE) {
    double x0, y0, x1, y1;
    if (!point(flow, width, height, item->from, &x0, &y0) || !point(flow, width, height, item->to, &x1, &y1)) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    return line_shape((x + x0) * dpr, (y + y0) * dpr, (x + x1) * dpr, (y + y1) * dpr, t, path);
  }
  if (glay_logical_to_physical(flow, width, height, &item->rect, &p, &clamped) != GLAY_OK) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (item->kind == GLAY_MATH_ITEM_BAR) {
    double bx, by, bw, bh;
    if (!(p.width.raw > 0) || !(p.height.raw > 0)) {
      return GLAYPAINT_OK;
    }
    if (glay_flow_inline_is_horizontal(flow)) {
      bar_length(x + px(p.x), px(p.width), dpr, &bx, &bw);
      bar_thickness(y + px(p.y), px(p.height), dpr, &by, &bh);
    }
    else {
      bar_thickness(x + px(p.x), px(p.width), dpr, &bx, &bw);
      bar_length(y + px(p.y), px(p.height), dpr, &by, &bh);
    }
    return bw > 0 && bh > 0 ? from_geom(gshgeom_path_add_rect(path, bx, by, bw, bh, 0, 0)) : GLAYPAINT_OK;
  }
  if (item->kind == GLAY_MATH_ITEM_ROUND) {
    const bool along = glay_flow_inline_is_horizontal(flow);
    const double rx = px(along ? item->radius.inline_size : item->radius.block_size) * dpr;
    const double ry = px(along ? item->radius.block_size : item->radius.inline_size) * dpr;
    const double left = (x + px(p.x)) * dpr, top = (y + px(p.y)) * dpr, w = px(p.width) * dpr, h = px(p.height) * dpr;
    GLAYPAINT_Result r = round_rect(path, left, top, w, h, rx, ry);
    return r != GLAYPAINT_OK ? r : round_rect(path, left + t, top + t, w - 2 * t, h - 2 * t, rx - t, ry - t);
  }
  return GLAYPAINT_ERR_INTERNAL;
}

/** The glyphs of an item, as one run in the element's color. */
static GLAYPAINT_Result draw_sign(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_MathItem * m, const GMARK_CSS_Computed_Style * style,
    double x, double y, const double rgba[4]) {
  const GLAYPAINT_Allocator * a = &t->h.painter->allocator;
  GLAY_MathGlyphs walk;
  GLAY_MathPlacedGlyph at;
  GLAYINLINE_PlacedGlyph * placed;
  GLAYPAINT_Result r;
  TextGlyphs g;
  TextSynth synth;
  if (!glay_math_glyphs(item->fragment, item->index, &walk)) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (!walk.count) {
    return GLAYPAINT_OK;
  }
  if (walk.count > SIZE_MAX / sizeof *placed || !(placed = a->calloc_fn(a->ctx, walk.count, sizeof *placed))) {
    return GLAYPAINT_ERR_OOM;
  }
  memset(&g, 0, sizeof g);
  g.quarter_turns = walk.quarter_turns;
  while (g.count < walk.count && glay_math_glyphs_next(&walk, &at)) {
    GLAYINLINE_PlacedGlyph * p = &placed[g.count++];
    p->glyph = at.glyph;
    p->x = p->pen_x = at.x;
    p->y = p->pen_y = at.y;
  }
  g.face = m->face;
  g.variation = m->variation;
  g.glyphs = placed;
  g.size = m->size_px;
  g.snap_baseline = walk.quarter_turns == 0;
  g.x = x;
  g.y = y;
  g.node = item->node;
  g.style = style;
  g.hint = GSHSCENE_HINT_NONE; /* the parts meet each other, and a sign its bar, where their outlines say; both browsers do the same */
  glaypaint__text_synthesis(t, style, m->face, &synth);
  r = glaypaint__text_draw_glyphs(t, &g, &synth, rgba);
  a->free_fn(a->ctx, placed);
  return r;
}

GLAYPAINT_Result glaypaint__text_math(GLAYPAINT_Text * t, const GLAY_PaintItem * item) {
  const GLAY_FragmentMath * math = item->fragment ? glay_fragment_math(item->fragment) : NULL;
  const GMARK_CSS_Computed_Style * style = item->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(item->box) : NULL;
  const GMARK_CSS_Flow * flow;
  const GLAY_MathItem * m;
  GLAY_LogicalSize size;
  GLAY_Unit width, height;
  GLAY_PhysicalRect own;
  GLAYPAINT_ColorKind k;
  bool clamped = false;
  double rgba[4], x, y;
  if (!math || item->index >= math->count || !style) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (!glaypaint__text_visible(t, style)) {
    return GLAYPAINT_OK;
  }
  m = &math->items[item->index];
  flow = glay_fragment_flow(item->fragment);
  size = glay_fragment_size(item->fragment);
  width = glay_flow_inline_is_horizontal(flow) ? size.inline_size : size.block_size;
  height = glay_flow_inline_is_horizontal(flow) ? size.block_size : size.inline_size;
  if (glay_logical_to_physical(flow, width, height, &m->rect, &own, &clamped) != GLAY_OK) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  /* The item is where its rectangle is in the fragment, so what is left is the fragment's place. */
  x = px(item->rect.x) - px(own.x);
  y = px(item->rect.y) - px(own.y);
  k = glaypaint__read_color(t->h.painter, style, gmark_css_computed_root(style, t->h.painter->props.color), rgba);
  if (k != GLAYPAINT_COLOR_OK) {
    return k == GLAYPAINT_COLOR_UNRESOLVED ? t->h.refuse(t->h.user, "color-space", "5.7.1") : GLAYPAINT_ERR_INTERNAL;
  }
  if (m->kind == GLAY_MATH_ITEM_GLYPHS) {
    return draw_sign(t, item, m, style, x, y, rgba);
  }
  {
    GSHGEOM_Path * path = NULL;
    GLAYPAINT_Result r = glaypaint__text_path_new(t, &path);
    if (r == GLAYPAINT_OK) {
      r = glaypaint__math_shape(m, flow, width, height, x, y, t->h.dpr, path);
    }
    if (r != GLAYPAINT_OK || !gshgeom_path_element_count(path) || rgba[3] <= 0) {
      gshgeom_path_destroy(path);
      return r;
    }
    return glaypaint__text_fill_path(t, item->node, path, GSHGEOM_FILL_EVEN_ODD, rgba, 0, 0);
  }
}
