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
 * What the chain's scroll, sticky and anchor nodes move what is under them by (CSS Overflow 3, 2; CSS Positioned Layout
 * 3, "sticky positioning"; CSS Anchor Positioning 1, "default scroll shift"), and the geometry of a scroll container
 * that its scrollbars are drawn from.
 *
 * Layout places a box the same at any scroll offset. The offsets are the caller's (the environment's view source), so a
 * scroll costs a repaint and no layout. Each node's own shift is worked out once, in CSS px and physical directions;
 * the lowering composes it into the node's map.
 */

#include "scroll.h"

#include <ghoti.io/markup/css/css_logical.h>

#include <stdint.h>
#include <string.h>

/** The element a scroll container's state is asked for: its own, or for the viewport the root element's. */
static bool container_element(GLAY_Context * context, const GLAY_Fragment * fragment, GLAY_Node * element, int * pseudo) {
  const GLAY_Box * box = glay_fragment_box(fragment);
  *element = NULL;
  *pseudo = 0;
  if (!box) {
    return false;
  }
  if (glay_context_box_element(context, box, element) == GLAY_OK && *element) {
    *pseudo = (int)glay_box_pseudo(box);
    return true;
  }
  /* The viewport's box has no element: the state of the root element stands for it. */
  *element = NULL;
  for (const GLAY_Box * k = glay_box_first_child(box); k; k = glay_box_next_sibling(k)) {
    if (!glay_box_anonymous(k) && glay_box_pseudo(k) == GLAY_PSEUDO_NONE && glay_context_box_element(context, k, element) == GLAY_OK &&
        *element) {
      return true;
    }
  }
  return false;
}

/** What the caller's view says of `fragment`'s scroll position, zero when it says nothing. */
static bool read_state(GLAY_Context * context, const GLAY_Environment * env, const GLAY_Fragment * fragment, GLAY_ScrollState * state) {
  const GLAY_ViewSource * view = env->view;
  GLAY_Node element;
  int pseudo;
  memset(state, 0, sizeof *state);
  state->size = sizeof *state;
  if (!view || view->size < offsetof(GLAY_ViewSource, state) + sizeof view->state || !view->state) {
    return false;
  }
  if (!container_element(context, fragment, &element, &pseudo)) {
    return false;
  }
  return view->state(view->user, element, pseudo, state);
}

static double unit_px(GLAY_Unit u) {
  return glay_unit_to_px(u);
}

bool glaypaint__scroll_geometry(GLAY_Context * context, const GLAY_Environment * env, const GLAY_Fragment * fragment,
    GLAYPAINT_ScrollGeometry * out) {
  const GLAY_FragmentScroll * sc = fragment ? glay_fragment_scroll(fragment) : NULL;
  const GMARK_CSS_Flow * flow = fragment ? glay_fragment_flow(fragment) : NULL;
  GLAY_LogicalRect area;
  GLAY_ScrollState state;
  GLAY_ScrollRange range;
  double inline_offset, block_offset;
  GMARK_CSS_Side is, bs;
  memset(out, 0, sizeof *out);
  if (!sc || !flow || !glay_fragment_scrolling_area(fragment, &area) || !glay_fragment_scroll_range(fragment, &range)) {
    return false;
  }
  read_state(context, env, fragment, &state);
  /* Layout says where the caller's position is: on whole device px, in the range the scrolling area leaves (Overflow 3, 2.2). */
  if (!glay_fragment_scroll_position(fragment, &state, &state)) {
    return false;
  }
  /* The scrollport and the scrolling area, along the axes of the fragment, in device px. */
  out->inline_port = unit_px(sc->scrollport.size.inline_size);
  out->block_port = unit_px(sc->scrollport.size.block_size);
  out->inline_area = unit_px(area.size.inline_size);
  out->block_area = unit_px(area.size.block_size);
  out->inline_reach = unit_px(sc->inline_start_reach);
  out->block_reach = unit_px(sc->block_start_reach);
  inline_offset = unit_px(state.inline_offset);
  block_offset = unit_px(state.block_offset);
  out->inline_offset = inline_offset;
  out->block_offset = block_offset;
  out->inline_min = unit_px(range.inline_min);
  out->inline_max = unit_px(range.inline_max);
  out->block_min = unit_px(range.block_min);
  out->block_max = unit_px(range.block_max);
  /* The physical directions the logical ends are in. */
  is = gmark_css_flow_inline_side(flow, true);
  bs = gmark_css_flow_block_side(flow, true);
  out->horizontal = glay_flow_inline_is_horizontal(flow);
  out->inline_reversed = is == GMARK_CSS_SIDE_LEFT || is == GMARK_CSS_SIDE_TOP;
  out->block_reversed = bs == GMARK_CSS_SIDE_LEFT || bs == GMARK_CSS_SIDE_TOP;
  /* How far the content has moved toward the right and downward, the opposite of the offsets' physical direction. */
  out->dx = 0;
  out->dy = 0;
  {
    double i = out->inline_reversed ? -inline_offset : inline_offset, b = out->block_reversed ? -block_offset : block_offset;
    if (out->horizontal) {
      out->dx += i;
      out->dy += b;
    }
    else {
      out->dy += i;
      out->dx += b;
    }
  }
  return true;
}

bool glaypaint__scroll_rects(GLAY_Context * context, const GLAY_Environment * env, const GLAY_Fragment * fragment,
    const double pad[4], double port[4], double area[4]) {
  GLAYPAINT_ScrollGeometry g;
  double gutter[4], gl, gr, gt, gb, aw, ah, reach;
  bool reversed_x, reversed_y;
  if (!glaypaint__scroll_geometry(context, env, fragment, &g)) {
    return false;
  }
  glaypaint__physical_gutters(fragment, gutter);
  gl = glaypaint__snap(gutter[GMARK_CSS_SIDE_LEFT]);
  gr = glaypaint__snap(gutter[GMARK_CSS_SIDE_RIGHT]);
  gt = glaypaint__snap(gutter[GMARK_CSS_SIDE_TOP]);
  gb = glaypaint__snap(gutter[GMARK_CSS_SIDE_BOTTOM]);
  port[0] = pad[0] + gl;
  port[1] = pad[1] + gt;
  port[2] = pad[2] - gl - gr;
  port[3] = pad[3] - gt - gb;
  /* The scrolling area lies from the scrollport's start edge in each axis, or ends at its end edge where the axis runs
     from the right or the bottom (the offset is measured from there); either axis also reaches back toward its start by what
     overflows there in a reversed flex container, the block axis by what content alignment gave it. */
  aw = (g.horizontal ? g.inline_area : g.block_area);
  ah = (g.horizontal ? g.block_area : g.inline_area);
  reversed_x = g.horizontal ? g.inline_reversed : g.block_reversed;
  reversed_y = g.horizontal ? g.block_reversed : g.inline_reversed;
  area[2] = aw;
  area[3] = ah;
  area[0] = reversed_x ? port[0] + port[2] - aw : port[0];
  area[1] = reversed_y ? port[1] + port[3] - ah : port[1];
  /* What reaches past the start side: the left in one axis, the top in the other; reversed, the far side. */
  reach = g.horizontal ? g.inline_reach : g.block_reach;
  if (reach > 0) {
    area[0] += reversed_x ? reach : -reach;
  }
  reach = g.horizontal ? g.block_reach : g.inline_reach;
  if (reach > 0) {
    area[1] += reversed_y ? reach : -reach;
  }
  return true;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Sticky shifts, once for each scroll container                                                                      */
/* ---------------------------------------------------------------------------------------------------------------- */

/** The nodes whose fragment is a sticky box, by fragment pointer: an open-addressed table, so that a container's shifts
    find their nodes in one lookup each. */
typedef struct StickyTable {
  const GLAY_Fragment ** fragment;
  size_t * node;
  size_t * shifted; /* the scroll container that added to `node` last, by its node, or SIZE_MAX for the viewport; 0: none */
  size_t cap;
  bool repeats;     /* a fragment has several nodes: a repeated table header or footer holds it */
} StickyTable;

static size_t pointer_hash(const void * p, size_t cap) {
  return (size_t)(((uintptr_t)p >> 4) * 11400714819323198485ull) & (cap - 1);
}

static void sticky_put(StickyTable * t, const GLAY_Fragment * f, size_t node) {
  size_t h = pointer_hash(f, t->cap);
  while (t->fragment[h]) {
    t->repeats = t->repeats || t->fragment[h] == f;
    h = (h + 1) & (t->cap - 1);
  }
  t->fragment[h] = f;
  t->node[h] = node;
}

/* Whether node `n` is under node `under`. */
static bool node_in(const GLAY_PaintList * list, size_t n, size_t under) {
  while (n && n != under) {
    n = glay_paint_list_node(list, n)->parent;
  }
  return n == under;
}

/* A node of fragment `f` that scroll container `by` has not shifted yet: its node, or SIZE_MAX for the viewport where that has none.
   Where a table's header is repeated its fragments are in each place, with a shift for each. */
static bool sticky_get(StickyTable * t, const GLAY_PaintList * list, const GLAY_Fragment * f, size_t by, size_t * node) {
  size_t h = pointer_hash(f, t->cap);
  while (t->fragment[h]) {
    if (t->fragment[h] == f && (!t->repeats || (t->shifted[h] != by && (by == SIZE_MAX || node_in(list, t->node[h], by))))) {
      *node = t->node[h];
      t->shifted[h] = by;
      return true;
    }
    h = (h + 1) & (t->cap - 1);
  }
  return false;
}

/** Add what scroll container `container` shifts below it, at its declared state, to the sticky nodes' shifts; `by`
    is as for sticky_get(). */
static GLAYPAINT_Result add_sticky(const GLAYPAINT_Painter * painter, GLAY_Context * context, const GLAY_Environment * env,
    const GLAY_PaintList * list, const GLAY_Fragment * container, size_t by, StickyTable * table, double * dx, double * dy) {
  const GLAYPAINT_Allocator * a = &painter->allocator;
  GLAY_ScrollState state;
  GLAY_StickyShift * buf;
  size_t count = 0;
  bool have = read_state(context, env, container, &state);
  if (glay_fragment_sticky_shifts(container, have ? &state : NULL, NULL, 0, &count, NULL) != GLAY_OK) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (!count) {
    return GLAYPAINT_OK;
  }
  buf = (GLAY_StickyShift *)a->calloc_fn(a->ctx, count, sizeof *buf);
  if (!buf) {
    return GLAYPAINT_ERR_OOM;
  }
  if (glay_fragment_sticky_shifts(container, have ? &state : NULL, buf, count, &count, NULL) != GLAY_OK) {
    a->free_fn(a->ctx, buf);
    return GLAYPAINT_ERR_INTERNAL;
  }
  for (size_t i = 0; i < count; i++) {
    size_t node;
    if (sticky_get(table, list, buf[i].fragment, by, &node)) {
      dx[node] += unit_px(buf[i].x);
      dy[node] += unit_px(buf[i].y);
    }
  }
  a->free_fn(a->ctx, buf);
  return GLAYPAINT_OK;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The anchors' shifts                                                                                                */
/* ---------------------------------------------------------------------------------------------------------------- */

/**
 * How far the chain of node `node` has moved what is under it, in each axis: the scrolls and the sticky and anchor
 * shifts on it, summed to the root. A node's is its parent's plus its own shift; an anchor node's own shift is the move
 * of its anchor's chain less its parent's, plus the offset remembered, in the axes it compensates in (CSS Anchor
 * Positioning 1, "default scroll shift"). The anchor's chain may be a node that comes after the anchor node in the list,
 * and may hold further anchor nodes, so each node's is worked out once, on an explicit stack.
 */
static GLAYPAINT_Result moves_work(const GLAYPAINT_Painter * painter, const GLAY_PaintList * list, double * dx, double * dy) {
  const GLAYPAINT_Allocator * a = &painter->allocator;
  size_t n = glay_paint_list_node_count(list), top = 0;
  double * mx = (double *)a->calloc_fn(a->ctx, n + 1, sizeof *mx), * my = (double *)a->calloc_fn(a->ctx, n + 1, sizeof *my);
  uint8_t * state = (uint8_t *)a->calloc_fn(a->ctx, n + 1, 1); /* 0 unseen, 1 on the stack, 2 done */
  size_t * stack = (size_t *)a->calloc_fn(a->ctx, n + 1, sizeof *stack);
  GLAYPAINT_Result r = GLAYPAINT_OK;
  if (!mx || !my || !state || !stack) {
    r = GLAYPAINT_ERR_OOM;
    goto done;
  }
  for (size_t root = 0; root < n; root++) {
    if (state[root] == 2) {
      continue;
    }
    stack[top++] = root;
    state[root] = 1;
    while (top) {
      size_t i = stack[top - 1];
      const GLAY_PaintNode * k = glay_paint_list_node(list, i);
      size_t up = i == 0 ? 0 : k->parent, anchor = k->anchor;
      bool anchored = i != 0 && k->kind == GLAY_PAINT_NODE_ANCHOR;
      bool waiting = false;
      if (i != 0 && state[up] != 2) {
        if (state[up] == 1) {
          r = GLAYPAINT_ERR_INTERNAL; /* a chain that is its own parent's */
          goto done;
        }
        stack[top++] = up;
        state[up] = 1;
        waiting = true;
      }
      if (anchored && anchor < n && state[anchor] != 2) {
        if (state[anchor] == 1) {
          r = GLAYPAINT_ERR_INTERNAL; /* an anchor whose chain holds the box that is anchored to it */
          goto done;
        }
        stack[top++] = anchor;
        state[anchor] = 1;
        waiting = true;
      }
      if (waiting) {
        continue;
      }
      top--;
      mx[i] = i == 0 ? 0 : mx[up];
      my[i] = i == 0 ? 0 : my[up];
      if (i != 0) {
        if (anchored) {
          double ax = anchor < n ? mx[anchor] - mx[up] + unit_px(k->remembered_x) : 0;
          double ay = anchor < n ? my[anchor] - my[up] + unit_px(k->remembered_y) : 0;
          dx[i] = k->clip_x ? ax : 0;
          dy[i] = k->clip_y ? ay : 0;
        }
        mx[i] += dx[i];
        my[i] += dy[i];
      }
      state[i] = 2;
    }
  }
done:
  a->free_fn(a->ctx, mx);
  a->free_fn(a->ctx, my);
  a->free_fn(a->ctx, state);
  a->free_fn(a->ctx, stack);
  return r;
}

GLAYPAINT_Result glaypaint__scroll_shifts(const GLAYPAINT_Painter * painter, GLAY_Context * context, const GLAY_LayoutResult * result,
    const GLAY_Environment * env, const GLAY_PaintList * list, double * dx, double * dy) {
  const GLAYPAINT_Allocator * a = &painter->allocator;
  size_t n = glay_paint_list_node_count(list), stickies = 0, cap = 16;
  const GLAY_Fragment * icb = glay_layout_result_fragment(result);
  StickyTable table;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  memset(&table, 0, sizeof table);
  memset(dx, 0, (n + 1) * sizeof *dx);
  memset(dy, 0, (n + 1) * sizeof *dy);
  for (size_t i = 1; i < n; i++) {
    stickies += glay_paint_list_node(list, i)->kind == GLAY_PAINT_NODE_STICKY;
  }
  while (cap < stickies * 2) {
    cap *= 2;
  }
  table.cap = cap;
  table.fragment = (const GLAY_Fragment **)a->calloc_fn(a->ctx, cap, sizeof *table.fragment);
  table.node = (size_t *)a->calloc_fn(a->ctx, cap, sizeof *table.node);
  table.shifted = (size_t *)a->calloc_fn(a->ctx, cap, sizeof *table.shifted);
  if (!table.fragment || !table.node || !table.shifted) {
    r = GLAYPAINT_ERR_OOM;
    goto done;
  }
  for (size_t i = 1; i < n; i++) {
    const GLAY_PaintNode * k = glay_paint_list_node(list, i);
    if (k->kind == GLAY_PAINT_NODE_STICKY && k->fragment) {
      sticky_put(&table, k->fragment, i);
      dx[i] = unit_px(k->fixed_x); /* a page's, which nothing scrolls */
      dy[i] = unit_px(k->fixed_y);
    }
  }
  /* The scrolls: each scroll container moves its content back by its offset. */
  for (size_t i = 1; i < n; i++) {
    const GLAY_PaintNode * k = glay_paint_list_node(list, i);
    GLAYPAINT_ScrollGeometry g;
    if (k->kind == GLAY_PAINT_NODE_SCROLL && k->fragment && glaypaint__scroll_geometry(context, env, k->fragment, &g)) {
      dx[i] = -g.dx;
      dy[i] = -g.dy;
    }
  }
  /* The sticky shifts, container by container: the viewport's and each scroll node's. */
  if (stickies) {
    bool icb_listed = false;
    for (size_t i = 1; i < n && r == GLAYPAINT_OK; i++) {
      const GLAY_PaintNode * k = glay_paint_list_node(list, i);
      if (k->kind == GLAY_PAINT_NODE_SCROLL && k->fragment) {
        icb_listed = icb_listed || k->fragment == icb;
        r = add_sticky(painter, context, env, list, k->fragment, i, &table, dx, dy);
      }
    }
    if (r == GLAYPAINT_OK && !icb_listed && icb) {
      r = add_sticky(painter, context, env, list, icb, SIZE_MAX, &table, dx, dy);
    }
  }
  if (r == GLAYPAINT_OK) {
    r = moves_work(painter, list, dx, dy);
  }
done:
  a->free_fn(a->ctx, table.fragment);
  a->free_fn(a->ctx, table.node);
  a->free_fn(a->ctx, table.shifted);
  return r;
}
