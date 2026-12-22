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

/** A bar on the page: whether it is thin from left to right, and its two edges in each axis, x first, in layout px. */
typedef struct Bar {
  bool upright;
  GLAY_PhysicalRect at;
} Bar;

static GLAYPAINT_Result bar_read(const GLAY_MathItem * item, const GMARK_CSS_Flow * flow, GLAY_Unit width, GLAY_Unit height, Bar * out) {
  bool clamped = false;
  out->upright = glay_flow_inline_is_horizontal(flow) == item->upright;
  return glay_logical_to_physical(flow, width, height, &item->rect, &out->at, &clamped) == GLAY_OK ? GLAYPAINT_OK : GLAYPAINT_ERR_INTERNAL;
}

static bool bar_empty(const Bar * b) {
  return !(b->at.width.raw > 0) || !(b->at.height.raw > 0);
}

/** Where the end of a bar is drawn that is at `end` (raw) along it: with the edge of a bar across it that is there, or at the nearest
 * pixel. `own` is that pixel. */
static GLAYPAINT_Result bar_end(const GLAY_FragmentMath * math, const Bar * bar, int64_t end, const GMARK_CSS_Flow * flow, GLAY_Unit width,
    GLAY_Unit height, double origin, double dpr, double * own) {
  for (size_t i = 0; i < math->count; i++) {
    Bar other;
    GLAY_Unit from, size;
    double edge, thick;
    GLAYPAINT_Result r;
    if (math->items[i].kind != GLAY_MATH_ITEM_BAR) {
      continue;
    }
    if ((r = bar_read(&math->items[i], flow, width, height, &other)) != GLAYPAINT_OK) {
      return r;
    }
    from = other.upright ? other.at.x : other.at.y;
    size = other.upright ? other.at.width : other.at.height;
    if (other.upright == bar->upright || bar_empty(&other) || (end != from.raw && end != from.raw + size.raw)) {
      continue;
    }
    bar_thickness(origin + px(from), px(size), dpr, &edge, &thick);
    *own = end == from.raw ? edge : edge + thick;
    return GLAYPAINT_OK;
  }
  return GLAYPAINT_OK;
}

static GLAYPAINT_Result bar_shape(const GLAY_FragmentMath * math, size_t index, const GMARK_CSS_Flow * flow, GLAY_Unit width, GLAY_Unit height,
    double x, double y, double dpr, GSHGEOM_Path * path) {
  Bar b;
  GLAY_Unit from, size;
  double at_along, length, at_across, thick, end, origin;
  GLAYPAINT_Result r = bar_read(&math->items[index], flow, width, height, &b);
  if (r != GLAYPAINT_OK || bar_empty(&b)) {
    return r;
  }
  origin = b.upright ? y : x;
  from = b.upright ? b.at.y : b.at.x;
  size = b.upright ? b.at.height : b.at.width;
  bar_length(origin + px(from), px(size), dpr, &at_along, &length);
  end = at_along + length;
  if ((r = bar_end(math, &b, from.raw, flow, width, height, origin, dpr, &at_along)) != GLAYPAINT_OK ||
      (r = bar_end(math, &b, from.raw + size.raw, flow, width, height, origin, dpr, &end)) != GLAYPAINT_OK) {
    return r;
  }
  length = end - at_along;
  if (b.upright) {
    bar_thickness(x + px(b.at.x), px(b.at.width), dpr, &at_across, &thick);
  }
  else {
    bar_thickness(y + px(b.at.y), px(b.at.height), dpr, &at_across, &thick);
  }
  if (!(length > 0)) {
    return GLAYPAINT_OK;
  }
  return from_geom(b.upright ? gshgeom_path_add_rect(path, at_across, at_along, thick, length, 0, 0)
                             : gshgeom_path_add_rect(path, at_along, at_across, length, thick, 0, 0));
}

/** A round stroke. One with straight sides has each where the bar there would be, so that a box is as sharp as its four sides are; an
 * ellipse has none, and is where it is. */
static GLAYPAINT_Result round_shape(const GLAY_MathItem * item, const GMARK_CSS_Flow * flow, GLAY_Unit width, GLAY_Unit height, double x,
    double y, double dpr, GSHGEOM_Path * path) {
  const bool along = glay_flow_inline_is_horizontal(flow);
  const double rx = px(along ? item->radius.inline_size : item->radius.block_size) * dpr;
  const double ry = px(along ? item->radius.block_size : item->radius.inline_size) * dpr;
  const double t = px(item->thickness);
  GLAY_PhysicalRect p;
  bool clamped = false;
  double left, top, right, bottom, tl, tt, tr, tb;
  GLAYPAINT_Result r;
  if (glay_logical_to_physical(flow, width, height, &item->rect, &p, &clamped) != GLAY_OK) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (rx * 2 < px(p.width) * dpr && ry * 2 < px(p.height) * dpr) {
    bar_thickness(x + px(p.x), t, dpr, &left, &tl);
    bar_thickness(y + px(p.y), t, dpr, &top, &tt);
    bar_thickness(x + px(p.x) + px(p.width) - t, t, dpr, &right, &tr);
    bar_thickness(y + px(p.y) + px(p.height) - t, t, dpr, &bottom, &tb);
    right += tr;
    bottom += tb;
  }
  else {
    left = (x + px(p.x)) * dpr;
    top = (y + px(p.y)) * dpr;
    right = left + px(p.width) * dpr;
    bottom = top + px(p.height) * dpr;
    tl = tt = tr = tb = t * dpr;
  }
  if ((r = round_rect(path, left, top, right - left, bottom - top, rx, ry)) != GLAYPAINT_OK) {
    return r;
  }
  return round_rect(path, left + tl, top + tt, right - left - tl - tr, bottom - top - tt - tb, rx - t * dpr, ry - t * dpr);
}

GLAYPAINT_Result glaypaint__math_shape(const GLAY_FragmentMath * math, size_t index, const GMARK_CSS_Flow * flow, GLAY_Unit width, GLAY_Unit height,
    double x, double y, double dpr, GSHGEOM_Path * path) {
  const GLAY_MathItem * item = &math->items[index];
  switch (item->kind) {
    case GLAY_MATH_ITEM_LINE: {
      double x0, y0, x1, y1;
      if (!point(flow, width, height, item->from, &x0, &y0) || !point(flow, width, height, item->to, &x1, &y1)) {
        return GLAYPAINT_ERR_INTERNAL;
      }
      return line_shape((x + x0) * dpr, (y + y0) * dpr, (x + x1) * dpr, (y + y1) * dpr, px(item->thickness) * dpr, path);
    }
    case GLAY_MATH_ITEM_BAR:
      return bar_shape(math, index, flow, width, height, x, y, dpr, path);
    case GLAY_MATH_ITEM_ROUND:
      return round_shape(item, flow, width, height, x, y, dpr, path);
    case GLAY_MATH_ITEM_GLYPHS:
      break;
  }
  return GLAYPAINT_ERR_INTERNAL;
}

/** The glyphs of an item, as one run in the element's color. */
static GLAYPAINT_Result draw_sign(GLAYPAINT_Text * t, const GLAY_PaintItem * item, size_t index, const GMARK_CSS_Computed_Style * style, double x,
    double y, const double rgba[4]) {
  const GLAY_MathItem * m = &glay_fragment_math(item->fragment)->items[index];
  const GLAYPAINT_Allocator * a = &t->h.painter->allocator;
  GLAY_MathGlyphs walk;
  GLAY_MathPlacedGlyph at;
  GLAYINLINE_PlacedGlyph * placed;
  GLAYPAINT_Result r;
  TextGlyphs g;
  TextSynth synth;
  if (!glay_math_glyphs(item->fragment, index, &walk)) {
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
  GLAY_LogicalSize size;
  GLAY_Unit width, height;
  GLAY_PhysicalRect own;
  GLAYPAINT_ColorKind k;
  GLAYPAINT_Result r;
  bool clamped = false, group;
  double rgba[4], x, y;
  if (!math || item->index >= math->count || !style) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (item->index || !glaypaint__text_visible(t, style)) {
    return GLAYPAINT_OK; /* the items of an element are drawn together, with the first */
  }
  flow = glay_fragment_flow(item->fragment);
  size = glay_fragment_size(item->fragment);
  width = glay_flow_inline_is_horizontal(flow) ? size.inline_size : size.block_size;
  height = glay_flow_inline_is_horizontal(flow) ? size.block_size : size.inline_size;
  if (glay_logical_to_physical(flow, width, height, &math->items[0].rect, &own, &clamped) != GLAY_OK) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  /* The item is where its rectangle is in the fragment, so what is left is the fragment's place. */
  x = px(item->rect.x) - px(own.x);
  y = px(item->rect.y) - px(own.y);
  k = glaypaint__read_color(t->h.painter, style, gmark_css_computed_root(style, t->h.painter->props.color), rgba);
  if (k != GLAYPAINT_COLOR_OK) {
    return k == GLAYPAINT_COLOR_UNRESOLVED ? t->h.refuse(t->h.user, "color-space", "5.7.1") : GLAYPAINT_ERR_INTERNAL;
  }
  if (rgba[3] <= 0) {
    return GLAYPAINT_OK;
  }
  /* What an element draws is one drawing, in one color: where two strokes of it cross, a color that lets the page through does so once. */
  group = math->count > 1 && rgba[3] < 1;
  if (group) {
    if ((r = t->h.activate(t->h.user, item->node)) != GLAYPAINT_OK ||
        (r = glaypaint__text_group_begin(t, rgba[3], GSHSCENE_COMPOSITE_SRC_OVER)) != GLAYPAINT_OK) {
      return r;
    }
    rgba[3] = 1;
  }
  r = GLAYPAINT_OK;
  for (size_t i = 0; i < math->count && r == GLAYPAINT_OK; i++) {
    GSHGEOM_Path * path = NULL;
    if (math->items[i].kind == GLAY_MATH_ITEM_GLYPHS) {
      r = draw_sign(t, item, i, style, x, y, rgba);
      continue;
    }
    if ((r = glaypaint__text_path_new(t, &path)) != GLAYPAINT_OK) {
      break;
    }
    r = glaypaint__math_shape(math, i, flow, width, height, x, y, t->h.dpr, path);
    if (r != GLAYPAINT_OK || !gshgeom_path_element_count(path)) {
      gshgeom_path_destroy(path);
      continue;
    }
    r = glaypaint__text_fill_path(t, item->node, path, GSHGEOM_FILL_EVEN_ODD, rgba, 0, 0);
  }
  return group ? glaypaint__text_group_end(t, r) : r;
}
