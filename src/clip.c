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
 * The shapes the clip and scroll nodes of the chain cut with (CSS Overflow 3, 3.1.2 "corner-clipping" and 3.2; CSS
 * Overflow 4, 3.2 `overflow-clip-margin`; CSS Backgrounds 3, 5.5 "border-radius-outset").
 *
 * Layout says where each clip edge is: the scrollport of a scroll container, the overflow clip edge of a box that clips
 * (with its `overflow-clip-margin` already added), in the fragment's own flow. This file says what shape it is. A clip in
 * both axes follows the curve of the edge: the border radii, moved to the clip edge by the distance between the two
 * (less the border widths for the padding edge, more by the margin for a clip margin), each corner's radius adjusted for
 * an outset as the text says. A clip in one axis only is a rectangle, unbounded in the other (the text rounds the corners
 * "when overflow on both axes is not visible").
 */

#include "scale.h"
#include "scroll.h"

#include <ghoti.io/shape-geometry/curve.h>

#include <string.h>

static double unit_px(GLAY_Unit u) {
  return glay_unit_to_px(u);
}

static double dmax(double a, double b) {
  return a > b ? a : b;
}

static double dmin(double a, double b) {
  return a < b ? a : b;
}

/** `radius` of one dimension of a corner, expanded by `outset` (negative to contract): CSS Backgrounds 3, 5.5. */
double glaypaint__adjusted_radius(double coverage, double radius, double outset) {
  if (outset <= 0 || radius > outset || coverage > 1) {
    return dmax(0, radius + outset);
  }
  {
    double ratio = radius / outset, v = 1 - ratio;
    return radius + outset * (1 - v * v * v * (1 - coverage * coverage * coverage));
  }
}

/** The physical gutters of `fragment`, in CSS px: left, top, right, bottom (the order GLAYPAINT_LEFT..BOTTOM does not have: this is x then y). */
static void gutters_physical(const GLAY_Fragment * fragment, double g[4]) {
  const GLAY_FragmentScroll * sc = glay_fragment_scroll(fragment);
  const GMARK_CSS_Flow * flow = glay_fragment_flow(fragment);
  const double sides[4] = {unit_px(sc->gutter_inline_start), unit_px(sc->gutter_inline_end), unit_px(sc->gutter_block_start),
      unit_px(sc->gutter_block_end)};
  const GMARK_CSS_Side where[4] = {gmark_css_flow_inline_side(flow, false), gmark_css_flow_inline_side(flow, true),
      gmark_css_flow_block_side(flow, false), gmark_css_flow_block_side(flow, true)};
  memset(g, 0, 4 * sizeof *g);
  for (int k = 0; k < 4; k++) {
    g[where[k]] += sides[k]; /* GMARK_CSS_SIDE_TOP, RIGHT, BOTTOM, LEFT = 0..3 */
  }
}

void glaypaint__physical_gutters(const GLAY_Fragment * fragment, double out[4]) {
  gutters_physical(fragment, out);
}

GLAYPAINT_Result glaypaint__clip_shape(const GLAYPAINT_Painter * painter, const GLAY_PaintNode * n, int part, const GLAYPAINT_ClipWhole * whole,
    GLAYPAINT_ClipShape * out) {
  const GLAY_Box * box = n->fragment ? glay_fragment_box(n->fragment) : NULL;
  const GMARK_CSS_Computed_Style * style = box ? (const GMARK_CSS_Computed_Style *)glay_box_style(box) : NULL;
  const GLAY_FragmentScroll * sc = n->fragment ? glay_fragment_scroll(n->fragment) : NULL;
  const GMARK_CSS_Flow * flow = n->fragment ? glay_fragment_flow(n->fragment) : NULL;
  double gutter[4] = {0, 0, 0, 0}; /* physical, in the order of GMARK_CSS_Side: top, right, bottom, left */
  double left, top, right, bottom;
  bool both = true;
  memset(out, 0, sizeof *out);
  /* The edge's rectangle in the list's coordinates, in CSS px. */
  left = unit_px(n->rect.x);
  top = unit_px(n->rect.y);
  right = left + unit_px(n->rect.width);
  bottom = top + unit_px(n->rect.height);
  if (n->kind == GLAY_PAINT_NODE_SCROLL && sc && flow) {
    gutters_physical(n->fragment, gutter);
    if (part == 0) {
      /* The scroll container's edge is the padding edge: the scrollport and the gutters round it. */
      left -= gutter[GMARK_CSS_SIDE_LEFT];
      top -= gutter[GMARK_CSS_SIDE_TOP];
      right += gutter[GMARK_CSS_SIDE_RIGHT];
      bottom += gutter[GMARK_CSS_SIDE_BOTTOM];
    }
  }
  if (n->kind == GLAY_PAINT_NODE_CLIP_RECT) {
    /* `clip`: the rectangle where it is, as `rect()` gives it to a stacking context (clippath.c). */
    out->x = left;
    out->y = top;
    out->w = (right - left);
    out->h = (bottom - top);
    return GLAYPAINT_OK;
  }
  if (n->kind == GLAY_PAINT_NODE_CLIP && n->clip_x != n->clip_y) {
    both = false;
  }
  out->x = glaypaint__snap(left);
  out->y = glaypaint__snap(top);
  out->w = dmax(0, glaypaint__snap(right) - out->x);
  out->h = dmax(0, glaypaint__snap(bottom) - out->y);
  if (!both) {
    /* One axis only: the other is unbounded, and the corners are square. */
    const double far = 1048576.0;
    if (!n->clip_x) {
      out->x = -far;
      out->w = 2 * far;
    }
    else {
      out->y = -far;
      out->h = 2 * far;
    }
    return GLAYPAINT_OK;
  }
  if (part == 1 || !style || !sc || !flow || !n->fragment) {
    return GLAYPAINT_OK; /* the scrollport is a rectangle, and so is the viewport's edge */
  }
  {
    /* The border box: the edge less what lies between (physical, CSS px, from the fragment's own flow). */
    GLAY_LogicalSize size = glay_fragment_size(n->fragment);
    bool horizontal = glay_flow_inline_is_horizontal(flow);
    double bw = unit_px(horizontal ? size.inline_size : size.block_size), bh = unit_px(horizontal ? size.block_size : size.inline_size);
    double in[4]; /* distance from the border edge in to the clip edge, per physical side (top, right, bottom, left) */
    double zoom = glaypaint__used_zoom(style);
    double bwd[4];
    GLAY_LogicalRect edge = n->kind == GLAY_PAINT_NODE_SCROLL ? sc->scrollport : sc->clip;
    double ls = unit_px(edge.offset.inline_offset), le = unit_px(size.inline_size) - ls - unit_px(edge.size.inline_size);
    double bs = unit_px(edge.offset.block_offset), be = unit_px(size.block_size) - bs - unit_px(edge.size.block_size);
    GMARK_CSS_Side where[4] = {gmark_css_flow_inline_side(flow, false), gmark_css_flow_inline_side(flow, true),
        gmark_css_flow_block_side(flow, false), gmark_css_flow_block_side(flow, true)};
    double dist[4] = {ls, le, bs, be};
    GSHGEOM_Corner base[4];
    GLAYPAINT_Result r;
    double ew, eh, coverage;
    (void)bwd;
    (void)zoom;
    for (int k = 0; k < 4; k++) {
      in[where[k]] = dist[k];
    }
    if (n->kind == GLAY_PAINT_NODE_SCROLL) {
      /* The scrollport is inside the padding edge by the gutters. */
      for (int k = 0; k < 4; k++) {
        in[k] -= gutter[k];
      }
    }
    ew = bw;
    eh = bh;
    for (int k = 0; whole && k < 4; k++) {
      if (whole->cut[k]) {
        /* The edge moves out to where the undivided box has it. */
        const double by = whole->past[k] - whole->inset[k] + in[k];
        const bool across = k == GMARK_CSS_SIDE_LEFT || k == GMARK_CSS_SIDE_RIGHT;
        *(across ? &out->w : &out->h) += by;
        *(across ? &ew : &eh) += whole->past[k];
        if (k == GMARK_CSS_SIDE_LEFT) {
          out->x -= by;
        }
        else if (k == GMARK_CSS_SIDE_TOP) {
          out->y -= by;
        }
        in[k] = whole->inset[k];
      }
    }
    /* A fieldset's overflow is its content box's (HTML, 15.3.13), which has the fieldset's radii itself and no border:
       the corners are the edge's own, as both pinned browsers round them. */
    if (glay_fragment_fieldset(n->fragment)) {
      memset(in, 0, sizeof in);
      ew = out->w;
      eh = out->h;
    }
    out->boxed = true;
    out->border[0] = out->x - in[GMARK_CSS_SIDE_LEFT];
    out->border[1] = out->y - in[GMARK_CSS_SIDE_TOP];
    out->border[2] = ew;
    out->border[3] = eh;
    memcpy(out->inset, in, sizeof out->inset);
    r = glaypaint__style_corners(painter, style, out->x - in[GMARK_CSS_SIDE_LEFT], out->y - in[GMARK_CSS_SIDE_TOP], ew, eh, base,
        out->k, out->ax, out->ay, &out->shaped);
    if (r != GLAYPAINT_OK) {
      return r;
    }
    if (out->shaped) {
      /* The corners are made from the border box's radii and how far inside it this edge lies. */
      memcpy(out->c, base, sizeof out->c);
      return GLAYPAINT_OK;
    }
    /* Each corner's radius moves to the clip edge by the outset of the two sides it joins (negative inside the border edge). */
    for (int k = 0; k < 4; k++) {
      double hs = k == GLAYPAINT_TL || k == GLAYPAINT_BL ? GMARK_CSS_SIDE_LEFT : GMARK_CSS_SIDE_RIGHT;
      double vs = k == GLAYPAINT_TL || k == GLAYPAINT_TR ? GMARK_CSS_SIDE_TOP : GMARK_CSS_SIDE_BOTTOM;
      double ox = -in[(int)hs], oy = -in[(int)vs];
      if (base[k].rx <= 0 || base[k].ry <= 0) {
        /* A square corner stays square when contracted, and is the limit of the adjustment when expanded. */
        out->c[k].rx = out->c[k].ry = 0;
        continue;
      }
      coverage = 2 * dmin(ew > 0 ? base[k].rx / ew : 0, eh > 0 ? base[k].ry / eh : 0);
      out->c[k].rx = glaypaint__adjusted_radius(coverage, base[k].rx, ox);
      out->c[k].ry = glaypaint__adjusted_radius(coverage, base[k].ry, oy);
      if (out->c[k].rx <= 0 || out->c[k].ry <= 0) {
        out->c[k].rx = out->c[k].ry = 0;
      }
    }
  }
  return GLAYPAINT_OK;
}
