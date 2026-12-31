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
 * The lowering: a layout's paint list (CSS Positioned Layout 4, "Painting order") walked from its first item to its
 * last, once, on no recursion, into a scene list in device pixels. The paint list says what is drawn and in what
 * order; this file draws it: the canvas, the background color and its clip, the borders, the outlines, and the chain of
 * clips, scroll offsets and two dimensional transforms each item is drawn through.
 *
 * Coordinates. A layout's lengths are in 1/64 device px, and the list is made in device pixels; a style's are in CSS px, and
 * become device pixels by glaypaint__used_zoom(). A box edge, a border edge and an outline edge is then rounded to the nearest device pixel
 * (glaypaint__snap), which is what both pinned browsers do (PROBES.md, section 2). The chain's maps are in device
 * pixels too, so the snapping happens in the space the box is laid out in, before any transform moves it.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "scale.h"
#include "dash.h"
#include "gaps.h"
#include "internal.h"
#include "scroll.h"
#include "paintimg.h"
#include "contour.h"
#include "partial.h"
#include "text.h"
#include "group.h"
#include "clippath.h"
#include "mask.h"
#include "bordershape.h"
#include "effects.h"
#include "svgdoc.h"
#include "filter.h"
#include "shadow.h"
#include "plane.h"
#include "transform.h"

#include <ghoti.io/layout/fragment_index.h>
#include <ghoti.io/layout/frameset.h>
#include <ghoti.io/layout/paint.h>
#include <ghoti.io/layout/paint_box.h>
#include <ghoti.io/layout/paint_text.h>
#include <ghoti.io/layout/table.h>
#include <ghoti.io/markup/css/css_logical.h>
#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>
#include <ghoti.io/shape-geometry/along.h>
#include <ghoti.io/shape-geometry/curve.h>
#include <ghoti.io/shape-geometry/map.h>
#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-geometry/shapes.h>
#include <ghoti.io/shape-scene/projective.h>
#include <ghoti.io/shape-scene/stroke.h>

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------------------------------------------------------- */
/* Affine maps in device pixels                                                                                      */
/* ---------------------------------------------------------------------------------------------------------------- */

/** x' = a x + c y + e, y' = b x + d y + f. */
typedef struct Aff {
  double a, b, c, d, e, f;
} Aff;

static Aff aff_identity(void) {
  Aff m = {1, 0, 0, 1, 0, 0};
  return m;
}

/** The map that applies `i` first and `o` second. */
static Aff aff_compose(Aff o, Aff i) {
  Aff m;
  m.a = o.a * i.a + o.c * i.b;
  m.b = o.b * i.a + o.d * i.b;
  m.c = o.a * i.c + o.c * i.d;
  m.d = o.b * i.c + o.d * i.d;
  m.e = o.a * i.e + o.c * i.f + o.e;
  m.f = o.b * i.e + o.d * i.f + o.f;
  return m;
}

static Aff aff_translate(double x, double y) {
  Aff m = {1, 0, 0, 1, x, y};
  return m;
}

static bool aff_is_identity(Aff m) {
  return m.a == 1 && m.b == 0 && m.c == 0 && m.d == 1 && m.e == 0 && m.f == 0;
}

static GSHGEOM_Map aff_to_map(Aff m) {
  GSHGEOM_Map map;
  const double lin[4] = {m.a, m.c, m.b, m.d};
  const double t[2] = {m.e, m.f};
  if (gshgeom_map_from_matrix(2, lin, t, &map) != GSHGEOM_OK) {
    gshgeom_map_identity(2, &map);
  }
  return map;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The state of one lowering                                                                                         */
/* ---------------------------------------------------------------------------------------------------------------- */

typedef struct Outline {
  const GLAY_Box * box;
  GLAY_PhysicalRect rect;
  size_t node;
  const GMARK_CSS_Computed_Style * style; /* the box's, or on a first line a ::first-line styles its style there */
  bool shaped;                      /* the box has a `border-shape`, which the outline follows */
  GLAYPAINT_BoxGeometry geometry;   /* that box's, for the shape; read only when `shaped` */
  double shape_width;               /* the width of a single shape's border */
} Outline;

typedef struct Piece {
  const void * of;      ///< Hash key with `pseudo` and `copy`, of glaypaint__piece_key(); NULL for a free slot.
  GLAY_Pseudo pseudo;   ///< Of an inline box, whose `of` is its element: which of its boxes.
  size_t copy;          ///< GLAY_PaintItem::copy: what is shown over again in a repeated table header is no more pieces of one box.
  size_t count;         ///< Its DECORATIONS items in that copy, on all pages.
  size_t seen;          ///< How many of those are on the pages before.
  double total;         ///< The inline extents of all its pieces, in device pixels: the unbroken box's inline size.
  double start;         ///< The inline extents of the pieces on the pages before.
  double before;        ///< Those of the pieces before the one being drawn.
  bool bordered;        ///< It is a table's grid whose collapsed borders the walk has drawn.
  size_t first, last;   ///< The first and the last of its DECORATIONS items, plus 1; Ctx::places has those between them.
  size_t line_last;     ///< The last of those that are in the group of a first line the others are not on, plus 1; 0 where all are alike.
  size_t line;          ///< How many groups of first lines `last` is in.
  bool divided;         ///< A fragmentainer ends in it: its pieces are cut across the block axis.
} Piece;

/** Where a DECORATIONS item is among the pieces of its box, in the order the box has them: the list has the group of a first line where
 * that is painted, which may be after the lines that follow it. */
typedef struct Place {
  size_t next;   ///< The next one of its box, plus 1; 0 for the last.
  size_t seen;   ///< How many there are before it, those on the pages before with them.
  double before; ///< The inline extents of those.
} Place;

typedef struct Rect {
  double x, y, w, h;
} Rect;

typedef struct RRect {
  Rect r;
  GSHGEOM_Corner c[4];
  double k[4];  ///< The `K` of each corner's superellipse (corner-shape); only read when `shaped`.
  double ax[4], ay[4]; ///< The corner point of the box a concave corner (K < 0) was cut from: its curve is centered there whatever the box.
  bool shaped;  ///< Some corner is not round: the outline is made by glaypaint__path_add_shaped.
} RRect;

/** A fragment of a box that a fragmentainer's end divided, and the box it is a part of (CSS Fragmentation 3, 5.4, `slice`). */
typedef struct Slice {
  const GLAY_Fragment * fragment; ///< The fragment; NULL for no slice.
  Rect piece;                     ///< Its border box, on device pixels.
  Rect whole;                     ///< The undivided box's: `piece` made longer at the sides that are cut.
  double width, height;           ///< The size of the undivided box as laid out.
  bool cut[4];                    ///< The sides of `piece` the box goes on past, by ::GMARK_CSS_Side.
  const GLAY_Fragment * end[4];   ///< The fragment that has the box's own edge of each side, NULL where it was not laid out.
} Slice;

/** One plane of a paint (see chain_make): what is drawn in it, the clips open in its list, and how far its ink reaches. */
typedef struct Plane {
  size_t node;            ///< The transform node that is the plane; 0 for the plane of an element that begins a context and has none.
  size_t anchor;          ///< For that plane: the node its content is drawn through.
  const GLAY_Box * owner; ///< The box at whose end the plane is drawn into the plane above: a context's root, or the plane's own box.
  const GLAY_Box * face;  ///< The box whose `backface-visibility` holds for the plane.
  GSHSCENE_List * list;
  size_t * open;          ///< The clip nodes open in the list, outermost first, while the list is not the one being drawn into.
  size_t open_count;
  size_t floor;           ///< The list's `clip_floor`, kept as `open` is: a floor counts the clips of one list.
  double bb[4];           ///< The extent of what the plane draws, in the plane's own device pixels: x0, y0, x1, y1.
  bool have_bb, unbounded, done;
  double reach;                 ///< How far a filter in the plane reaches: what is drawn at a point may be made of what is that far from it.
  size_t groups;          ///< The scene groups of stacking contexts that are open in the list.
} Plane;

/** An element that begins a 3D rendering context and has no transform node: the planes of its content are drawn in this one. */
typedef struct Virtual {
  size_t anchor;          ///< The node its content is drawn through.
  size_t plane;           ///< Its plane, 0 until something is drawn in it.
  const GLAY_Box * box;
} Virtual;

/** What an open stacking context pushed: how many scene groups to pop, and the picture its content is drawn into, if it is. */
typedef struct Group {
  unsigned pops;               ///< Scene groups to pop.
  GSHSCENE_List * outer;       ///< With `chain`: the list to draw the filtered content into.
  GLAYPAINT_FilterChain * chain; ///< The steps the captured content goes through, or NULL.
  size_t floor;                ///< `clip_floor` as it was before this context.
  double reach;                ///< How far past what is drawn in it its filters draw, and those of the contexts around it, in its space.
} Group;

typedef struct Ctx {
  GLAYPAINT_Painter * painter;
  GLAY_Context * context;
  const GLAY_LayoutResult * result;
  const GLAY_Environment * env;
  double view_w, view_h; /* what is drawn on, device px: the viewport, or the whole page */
  RRect canvas;          /* what the canvas covers, device px: all of that, or the border box of the page with its corners */
  bool page;             /* a page is drawn, and no viewport */
  GSHSCENE_Store * store;
  GSHSCENE_List * list;
  GLAYPAINT_Report * report;
  const GLAY_PaintList * plist;
  double ratio; ///< Device pixels in a CSS px.
  bool border_once; ///< A border is being drawn as an area to clip to (background-clip: border-area): each dot and dash once.
  const void * area_sides; ///< The four Side of the box being drawn, for the mask of `border-area` (surface_make's clip_border).
  const void * area_outer; ///< Its border box (an RRect).
  Aff area_map;            ///< And the map it is drawn through.
  const GLAYPAINT_BoxGeometry * area_shape; ///< The box's geometry where it has a `border-shape`, whose border that is; else NULL.
  double area_shape_width;                  ///< The width a single shape is stroked with.
  bool ring_clipped; ///< The clip of a shaped box's border area is pushed around its dots and dashes.
  size_t items_made;
  uint64_t rule_work; ///< Segments of gaps looked at for rules (gaps.h).

  /* The chain. */
  Aff * map;              ///< Per node, the map of its content to the plane it is drawn in: scroll offsets, sticky shifts and the transforms of
                          ///< the chain between them. With no plane above the node this is the map to device pixels.
  size_t * plane_of;      ///< Per node, the nearest node at or above it that is a plane (see chain_make); 0 for none.
  size_t * node_plane;    ///< Per node that is a plane, the plane's number in `planes` (1 on), 0 until it is made.
  size_t * bpar;          ///< Per node, the node whose content the chain's flattening point is in; SIZE_MAX for the device itself.
  double (*raw4)[16];     ///< Per node, its matrix from the nearest flattening node (that one's included), in device pixels, not flattened.
  unsigned char * root_node; ///< Per node: the transform node of an element that begins a 3D rendering context.
  size_t max_clip_depth;
  double * shift_x, * shift_y; ///< Per node, what a scroll, sticky or anchor node shifts its content by, in CSS px (scroll.c).
  bool * clip_twice;        ///< Per node, its clip is two scene clips: the shape of an undivided box, and the fragment of it.
  bool * clip_group;        ///< Per node, its clip is a masked group, not a scene clip (`border-shape`).
  const GSHSCENE_Resource ** take_mask; /**< While set, a masked overflow clip hands its mask here and pushes nothing. */
  size_t * clip_parent;   ///< Per node, the nearest ancestor node (not itself) that is a clip.
  size_t * clip_depth;    ///< Per node, how many clips are in its chain, itself included.
  bool * is_clip;
  size_t node_count;
  size_t * open;          ///< The clip nodes currently pushed in the scene list, outermost first.
  size_t open_count;
  size_t * pending;       ///< Scratch for activate(): the clips to push.
  size_t clip_floor;      ///< How many open clips are around the innermost filtered group: they stay open until it ends.

  /* The groups: where each one's pending outlines begin. */
  Outline * outlines;
  size_t outline_count, outline_cap;
  size_t * frames;
  size_t fflag_cap;
  unsigned char * fflags; ///< Per open frame: which scene clips of its own it holds (FRAME_CLIP_PATH, FRAME_CLIP), clippath.c.
  uint64_t clip_paths;    ///< The open frames that hold a `clip-path`, bounded by `max_mask_depth`.
  size_t frame_count, frame_cap;

  /* Boxes that are drawn in more than one piece. */
  const GLAY_Fragment ** first_line; /* the fragments on a ::first-line's line whose boxes have a style there */
  size_t first_line_count, first_line_cap;
  Piece * pieces;
  GLAYPAINT_Partial partial_data;    ///< What `partial` points at, released when the next box is drawn.
  const GLAYPAINT_Partial * partial; ///< The stretches of each border side that are drawn (border-limit, border-clip); NULL when the whole border is.
  size_t piece_cap;
  const GLAY_FragmentIndex * index; ///< The boxes that fragmentainers divided: those of all pages of a printed document, or #own_index.
  GLAY_FragmentIndex * own_index;   ///< That of this layout alone.
  size_t page_at;                   ///< Which of the painter's pages this layout is; SIZE_MAX for none.
  Slice slice;              ///< The one the box being drawn is of.
  Place * places;           ///< Per item; of the DECORATIONS items alone.
  size_t at;                ///< The item the walk is at.
  uint32_t tag;             ///< The caller's tag of that item's element, which text that waits has too.

  /* The canvas. */
  const GLAY_Box * body;         ///< The box whose background the canvas took, or NULL.
  bool root_propagates;          ///< The root's own background went to the canvas.
  const GMARK_CSS_Computed_Style * canvas_style; ///< The style whose background images the canvas shows (the root's or the body's), or NULL.
  const GLAY_Box * root_box;
  bool canvas_only;             ///< Of the root element only the canvas's layers are being drawn, on a page.

  GLAYPAINT_Text * text; ///< The text lowering's state for this paint (text.c).
  const GLAY_Box * mask_box; ///< The box whose `background-clip: text` is being drawn: its text is the mask.
  bool mask_lock;            ///< The mask is being drawn: the clip state is not changed by the items, whose own clips are pushed round each.

  /* The groups (group.c): which stacking contexts are scene groups, and which of the open ones are. */
  GLAYPAINT_GroupPlan plan;
  struct Group * groups;  ///< Per open stacking context, from the outermost.
  GLAYPAINT_Effects * effects; ///< The `url()` effects of boxes (effects.h).
  size_t group_count, group_cap;
  bool canvas_group;      ///< An isolated group holds the canvas's color and layers (`background-blend-mode` on the canvas).
  size_t canvas_depth;    ///< The number of open contexts when it began.

  /* The planes (chain_make): planes[0] is the device's, drawn into `list` as the list was given. */
  Plane * planes;
  size_t plane_count, plane_cap;
  size_t cur;               ///< The plane `list`, `open` and `open_count` are those of.
  Virtual * virtuals;       ///< The open contexts whose root has no transform node, innermost last.
  size_t virtual_count, virtual_cap;

  /* Styles already checked for what is not drawn. */
  const void ** checked;
  size_t checked_count, checked_cap;
  unsigned square_corners;  ///< The corners (a bit each) a sliced piece does not have, while its radii are read.
} Ctx;

static GLAYPAINT_Result plane_for(Ctx * c, size_t node, const GLAY_PaintItem * it, size_t * id);

static GLAYPAINT_Result from_scene(GSHSCENE_Result r) {
  switch (r) {
    case GSHSCENE_OK: return GLAYPAINT_OK;
    case GSHSCENE_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    case GSHSCENE_ERR_OOM: return GLAYPAINT_ERR_OOM;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

static GLAYPAINT_Result from_geom(GSHGEOM_Result r) {
  switch (r) {
    case GSHGEOM_OK: return GLAYPAINT_OK;
    case GSHGEOM_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    case GSHGEOM_ERR_OOM: return GLAYPAINT_ERR_OOM;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

static void * grow(Ctx * c, void * p, size_t * cap, size_t need, size_t size) {
  size_t n = *cap ? *cap : 16;
  void * q;
  if (need <= *cap) {
    return p;
  }
  while (n < need) {
    n *= 2;
  }
  q = c->painter->allocator.realloc_fn(c->painter->allocator.ctx, p, n * size);
  if (!q) {
    return NULL;
  }
  *cap = n;
  return q;
}

static GLAYPAINT_Result refuse(Ctx * c, const char * property, const char * owner) {
  return glaypaint_report_refuse(c->report, property, owner);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Scene emission                                                                                                     */
/* ---------------------------------------------------------------------------------------------------------------- */

/** Count an item that is about to be drawn; a run of text that waits for the next is drawn before it. */
static GLAYPAINT_Result count_item(Ctx * c) {
  GLAYPAINT_Result r = glaypaint__text_settle(c->text);
  if (r != GLAYPAINT_OK) {
    return r;
  }
  if (++c->items_made > c->painter->limits.max_items) {
    return GLAYPAINT_ERR_LIMIT;
  }
  return GLAYPAINT_OK;
}

static GLAYPAINT_Result count_item_cb(void * ctx) {
  return count_item((Ctx *)ctx);
}

static double dmax(double a, double b) {
  return a > b ? a : b;
}

static double dmin(double a, double b) {
  return a < b ? a : b;
}

/**
 * The radii of corner `k` of `o` after its edge moves out by `dx` and `dy` (in when negative). A round corner's curve moves
 * with the edge, so its radius grows with it. A shaped box keeps the radii of the box it was cut from: its corners are made
 * from those and from how far the edge has moved (glaypaint__corner_points).
 */
static void radii_moved(const RRect * o, int k, double dx, double dy, double * rx, double * ry) {
  if (o->shaped || o->c[k].rx <= 0 || o->c[k].ry <= 0) {
    *rx = o->c[k].rx;
    *ry = o->c[k].ry;
    return;
  }
  *rx = dmax(0, o->c[k].rx + dx);
  *ry = dmax(0, o->c[k].ry + dy);
}

static bool rrect_is_round(const RRect * rr) {
  for (int k = 0; k < 4; k++) {
    if (rr->c[k].rx > 0 && rr->c[k].ry > 0) {
      return true;
    }
  }
  return false;
}

/** Whether a corner of the border is round. */
static bool corner_round(const RRect * outer, int corner) {
  return outer->c[corner].rx > 0 && outer->c[corner].ry > 0;
}

/** Whether a corner at either end of side `s` is round. */
static bool side_curved(const RRect * outer, int s) {
  return corner_round(outer, s) || corner_round(outer, (s + 1) & 3);
}

/** The rounded rectangle inset by `ins` (top, right, bottom, left), its radii reduced by the same: the padding edge of a border edge. */
static RRect rrect_inset(const RRect * o, const double ins[4]) {
  RRect i = *o;
  i.r.x += ins[GLAYPAINT_LEFT];
  i.r.y += ins[GLAYPAINT_TOP];
  i.r.w = dmax(0, o->r.w - ins[GLAYPAINT_LEFT] - ins[GLAYPAINT_RIGHT]);
  i.r.h = dmax(0, o->r.h - ins[GLAYPAINT_TOP] - ins[GLAYPAINT_BOTTOM]);
  {
    /* Which sides a corner joins: its horizontal edge is the top or the bottom, its vertical one the left or the right. */
    static const int horizontal[4] = {GLAYPAINT_LEFT, GLAYPAINT_RIGHT, GLAYPAINT_RIGHT, GLAYPAINT_LEFT};
    static const int vertical[4] = {GLAYPAINT_TOP, GLAYPAINT_TOP, GLAYPAINT_BOTTOM, GLAYPAINT_BOTTOM};
    for (int k = 0; k < 4; k++) {
      radii_moved(o, k, -ins[horizontal[k]], -ins[vertical[k]], &i.c[k].rx, &i.c[k].ry);
    }
  }
  return i;
}

/** The blossom of the cubic `p` at `(a, b, c)`: its point at `t` is `(t, t, t)`, and a part of it is given by four of these. */
static GSHGEOM_Point cubic_blossom(const GSHGEOM_Point p[4], double a, double b, double c) {
  const double at[3] = {a, b, c};
  GSHGEOM_Point q[4];
  memcpy(q, p, sizeof q);
  for (int level = 0; level < 3; level++) {
    for (int i = 0; i < 3 - level; i++) {
      q[i].x += (q[i + 1].x - q[i].x) * at[level];
      q[i].y += (q[i + 1].y - q[i].y) * at[level];
    }
  }
  return q[0];
}

/**
 * A rounded rectangle one of whose curves is longer than the box (the inner edge of a border whose outer radius is larger than
 * the padding box: CSS Backgrounds 3, "Corner Shaping", takes the inner radius as the outer one less the border width): each
 * curve is the part of its quarter ellipse that lies in the rectangle, as both browsers draw it. Only one corner of a side can
 * be that long (its neighbor on the side is then square), so the parts do not cross.
 */
static GSHGEOM_Result path_add_cut_rrect(GSHGEOM_Path * path, double x, double y, double w, double h, const GSHGEOM_Corner c[4]) {
  const double corner[4][2] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
  GSHGEOM_Result g = GSHGEOM_OK;
  for (int k = 0; k < 4 && g == GSHGEOM_OK; k++) {
    const double sx = k == 0 || k == 3 ? 1.0 : -1.0, sy = k < 2 ? 1.0 : -1.0, kappa = 0.55228474983079339;
    GSHGEOM_Point p[4], on_side = {corner[k][0], corner[k][1] + sy * c[k].ry, 0}, on_end = {corner[k][0] + sx * c[k].rx, corner[k][1], 0}, start;
    double t0 = 0.0, t1 = 1.0;
    p[0] = k % 2 == 0 ? on_side : on_end;
    p[3] = k % 2 == 0 ? on_end : on_side;
    for (int end = 0; end < 2; end++) {
      const GSHGEOM_Point from = p[end ? 3 : 0];
      const GSHGEOM_Point control = {from.x + kappa * (corner[k][0] - from.x), from.y + kappa * (corner[k][1] - from.y), 0};
      p[end ? 2 : 1] = control;
    }
    /* The curve runs from one side of the rectangle to the next, each coordinate one way: the parts beyond the far sides are
       at its ends. */
    for (int end = 0; end < 2; end++) {
      double out = end ? 1.0 : 0.0, in = 0.5;
      const GSHGEOM_Point at = p[end ? 3 : 0];
      if (at.x >= x && at.x <= x + w && at.y >= y && at.y <= y + h) {
        continue;
      }
      for (int i = 0; i < 60; i++) {
        const double mid = (out + in) / 2;
        const GSHGEOM_Point m = cubic_blossom(p, mid, mid, mid);
        if (m.x >= x && m.x <= x + w && m.y >= y && m.y <= y + h) {
          in = mid;
        }
        else {
          out = mid;
        }
      }
      *(end ? &t1 : &t0) = in;
    }
    start = cubic_blossom(p, t0, t0, t0);
    g = k == 0 ? gshgeom_path_move_to(path, start) : gshgeom_path_line_to(path, start);
    if (g == GSHGEOM_OK && c[k].rx > 0 && t1 > t0) {
      g = gshgeom_path_cubic_to(path, cubic_blossom(p, t0, t0, t1), cubic_blossom(p, t0, t1, t1), cubic_blossom(p, t1, t1, t1));
    }
  }
  return g == GSHGEOM_OK ? gshgeom_path_close(path) : g;
}

/** The radii of `rr` as the shape builders take them: a corner with either radius zero is square, and curves that overlap by a rounding do not. */
static void builder_corners(const RRect * rr, GSHGEOM_Corner c[4]) {
  memcpy(c, rr->c, 4 * sizeof c[0]);
  for (int k = 0; k < 4; k++) {
    if (c[k].rx <= 0 || c[k].ry <= 0) {
      c[k].rx = c[k].ry = 0;
    }
  }
  if (!rr->shaped && gshgeom_rounded_rect_check(rr->r.w, rr->r.h, c) != GSHGEOM_OK) {
    for (int k = 0; k < 4; k++) {
      c[k].rx *= 1.0 - 9.094947017729282e-13;
      c[k].ry *= 1.0 - 9.094947017729282e-13;
    }
  }
}

/**
 * Add the rounded rectangle to `path`. Radii the shape waist refuses (two curves that overlap by a rounding error after
 * the scaling of CSS Backgrounds 3, 5.5) are taken in by one part in 2^40, which no pixel shows.
 */
static GLAYPAINT_Result path_add_rrect(GSHGEOM_Path * path, const RRect * rr) {
  GSHGEOM_Corner c[4];
  GSHGEOM_Result g;
  builder_corners(rr, c);
  if (rr->shaped) {
    g = glaypaint__path_add_shaped(path, rr->r.x, rr->r.y, rr->r.w, rr->r.h, c, rr->k, rr->ax, rr->ay);
  }
  else if (c[0].rx == 0 && c[1].rx == 0 && c[2].rx == 0 && c[3].rx == 0) {
    g = gshgeom_path_add_rect(path, rr->r.x, rr->r.y, rr->r.w, rr->r.h, 0, 0);
  }
  else if (gshgeom_rounded_rect_check(rr->r.w, rr->r.h, c) != GSHGEOM_OK) {
    g = path_add_cut_rrect(path, rr->r.x, rr->r.y, rr->r.w, rr->r.h, c);
  }
  else {
    g = gshgeom_path_add_rounded_rect(path, rr->r.x, rr->r.y, rr->r.w, rr->r.h, c, 0, 0);
  }
  return from_geom(g);
}

/**
 * Add `outer` with the hole `inner` in it, and say in `rule` how the two are filled. The hole turns the other way where a builder can make it
 * turn: the coverage of a pixel that both edges cross is then the difference of the two areas, where the even-odd rule folds their sum (a
 * band that thins out along a curve would be nearly opaque there).
 */
static GLAYPAINT_Result path_add_band(GSHGEOM_Path * path, const RRect * outer, const RRect * inner, GSHGEOM_Fill_Rule * rule) {
  GSHGEOM_Corner own[4], c[4];
  GLAYPAINT_Result r = path_add_rrect(path, outer);
  if (r != GLAYPAINT_OK) {
    return r;
  }
  builder_corners(inner, own);
  for (int k = 0; k < 4; k++) {
    c[k] = own[k ^ 1]; /* the corners as the mirror meets them */
  }
  if (outer->shaped || inner->shaped || gshgeom_rounded_rect_check(inner->r.w, inner->r.h, own) != GSHGEOM_OK) {
    *rule = GSHGEOM_FILL_EVEN_ODD;
    return path_add_rrect(path, inner);
  }
  *rule = GSHGEOM_FILL_NONZERO;
  if (c[0].rx == 0 && c[1].rx == 0 && c[2].rx == 0 && c[3].rx == 0) {
    return from_geom(gshgeom_path_add_rect(path, inner->r.x, inner->r.y, inner->r.w, inner->r.h, 1, 0));
  }
  return from_geom(gshgeom_path_add_rounded_rect(path, inner->r.x, inner->r.y, inner->r.w, inner->r.h, c, 1, 0));
}

static GLAYPAINT_Result path_new(Ctx * c, GSHGEOM_Path ** out) {
  GSHGEOM_Result g = gshgeom_path_create(NULL, NULL, 2, out);
  (void)c;
  return from_geom(g);
}

/** Intern `path` (which is then destroyed) and fill it through the current chain with a solid color. */
static GLAYPAINT_Result fill_path(Ctx * c, GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule, const double rgba[4], Aff map) {
  const GSHSCENE_Resource * res = NULL;
  GSHSCENE_Paint paint;
  GSHGEOM_Map m = aff_to_map(map);
  GSHSCENE_Result s;
  GLAYPAINT_Result r;
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_SOLID;
  memcpy(paint.rgba, rgba, sizeof paint.rgba);
  glaypaint__label_paint(c->painter, paint.rgba, &paint.space);
  s = gshscene_store_intern_path(c->store, path, &res);
  gshgeom_path_destroy(path);
  if (s != GSHSCENE_OK) {
    return from_scene(s);
  }
  if ((r = count_item(c)) != GLAYPAINT_OK) {
    gshscene_resource_release(res);
    return r;
  }
  s = gshscene_list_fill(c->list, res, &m, rule, &paint, 0, 0.0);
  gshscene_resource_release(res);
  return from_scene(s);
}

static GLAYPAINT_Result clip_push_path(Ctx * c, GSHGEOM_Path * path, Aff map) {
  const GSHSCENE_Resource * res = NULL;
  GSHGEOM_Map m = aff_to_map(map);
  GSHSCENE_Result s = gshscene_store_intern_path(c->store, path, &res);
  GLAYPAINT_Result r;
  gshgeom_path_destroy(path);
  if (s != GSHSCENE_OK) {
    return from_scene(s);
  }
  if ((r = count_item(c)) != GLAYPAINT_OK) {
    gshscene_resource_release(res);
    return r;
  }
  s = gshscene_list_clip_push(c->list, res, &m, GSHGEOM_FILL_NONZERO, 0, 0.0);
  gshscene_resource_release(res);
  return from_scene(s);
}

static GLAYPAINT_Result clip_pop(Ctx * c) {
  return from_scene(gshscene_list_clip_pop(c->list));
}

/** Clip to everything round `border` but the rectangle `gap`, which spans it in one axis. */
static GLAYPAINT_Result clip_around(Ctx * c, const Rect * gap, const Rect * border, Aff map) {
  const double reach = 4 * (border->w + border->h) + 4096;
  const double x0 = border->x - reach, y0 = border->y - reach, x1 = border->x + border->w + reach, y1 = border->y + border->h + reach;
  const double gx1 = gap->x + gap->w, gy1 = gap->y + gap->h;
  const double parts[4][4] = {{x0, y0, gap->x - x0, y1 - y0}, {gx1, y0, x1 - gx1, y1 - y0},
      {gap->x, y0, gap->w, gap->y - y0}, {gap->x, gy1, gap->w, y1 - gy1}};
  GSHGEOM_Path * path = NULL;
  GLAYPAINT_Result r;
  if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
    return r;
  }
  for (int k = 0; k < 4; k++) {
    if (parts[k][2] > 0 && parts[k][3] > 0 && gshgeom_path_add_rect(path, parts[k][0], parts[k][1], parts[k][2], parts[k][3], 0, 0) != GSHGEOM_OK) {
      gshgeom_path_destroy(path);
      return GLAYPAINT_ERR_OOM;
    }
  }
  return clip_push_path(c, path, map);
}

/** Whether `box` is not part of what is being painted: with `element()`, everything but the element and what is in it. */
static bool outside(const Ctx * c, const GLAY_Box * box) {
  const GLAYPAINT_Element * e = c->painter->element;
  if (!e) {
    return false;
  }
  for (; box; box = glay_box_parent(box)) {
    if (box == e->box) {
      return false;
    }
  }
  return true;
}

/** Whether nothing of `box`'s text, formula or table parts is drawn, whatever its style says of its `visibility`. */
static bool unseen(const Ctx * c, const GLAY_Box * box) {
  return outside(c, box) || (box && glay_box_force_hidden(box));
}

/** Pop what the clip node `id` pushed: a scene clip, or the masked group of a `border-shape` of one shape. */
static GLAYPAINT_Result node_pop(Ctx * c, size_t id) {
  if (c->clip_twice && c->clip_twice[id]) {
    GLAYPAINT_Result r = clip_pop(c);
    if (r != GLAYPAINT_OK) {
      return r;
    }
  }
  return c->clip_group && c->clip_group[id] ? glaypaint__group_pop(c->list) : clip_pop(c);
}

/** Pop the innermost open clip node. */
static GLAYPAINT_Result node_clip_pop(Ctx * c) {
  return node_pop(c, c->open[c->open_count - 1]);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The chain: roots, clips, scroll offsets, sticky shifts and transforms                                             */
/* ---------------------------------------------------------------------------------------------------------------- */

static double unit_px(GLAY_Unit u) {
  return glay_unit_to_px(u);
}

/** A length of the environment, which is in CSS px, in device px. */
static double viewport_px(GLAY_Unit css, double ratio) {
  return glay_unit_to_px(glay_unit_from_css_px(glay_unit_to_px(css), ratio, NULL));
}

/** The scroll offset of the scroll container `fragment`, in physical px: positive when the content has moved up and to the left. */
static void scroll_offset(Ctx * c, const GLAY_Fragment * fragment, double * dx, double * dy) {
  GLAYPAINT_ScrollGeometry g;
  *dx = *dy = 0;
  if (glaypaint__scroll_geometry(c->context, c->env, fragment, &g)) {
    *dx = -g.dx;
    *dy = -g.dy;
  }
}

/* A chain is drawn in planes (CSS Transforms 2, "3D Rendering Contexts"). A node of the chain is a *plane* when what is under it is not
   drawn into the plane its parent is drawn in by a map of the plane: it does not flatten (it is in a 3D rendering context, or
   under a perspective, and keeps its depth), it is the transform node of the element that begins a context (its own box takes part
   in the depth sort of the context), or its matrix varies `w` with a point of the plane (a perspective that is its own). What is
   under a plane is drawn in a list of its own, as a picture of the plane's own space, and the picture is drawn into the list of the
   plane above through a homography (plane.c, flush_planes). The map of a node is then relative: from its content to the plane it is
   in, and the plane's own node has the identity. A node that is not a plane is an affine map of the plane above it, and nodes of
   no plane at all are drawn in the device's, as they were before planes were. */

/** The 4 by 4 matrix of the affine map `m` of the plane. */
static void aff_to_m4(const Aff * m, double out[16]) {
  memset(out, 0, 16 * sizeof *out);
  out[0] = m->a;
  out[1] = m->b;
  out[4] = m->c;
  out[5] = m->d;
  out[10] = out[15] = 1;
  out[12] = m->e;
  out[13] = m->f;
}

/** The inverse of the affine map `m`; false when it has none. */
static bool aff_inverse(Aff m, Aff * out) {
  double det = m.a * m.d - m.b * m.c;
  if (!(fabs(det) > 1e-12) || !(det - det == 0.0)) {
    return false;
  }
  out->a = m.d / det;
  out->b = -m.b / det;
  out->c = -m.c / det;
  out->d = m.a / det;
  out->e = -(out->a * m.e + out->c * m.f);
  out->f = -(out->b * m.e + out->d * m.f);
  return true;
}

/** Node `i`, which has taken its parent `p`'s chain, adds a shift of `(x, y)` device pixels inside it. */
static void chain_shift(Ctx * c, size_t i, double x, double y) {
  double t[16];
  c->map[i] = aff_compose(c->map[i], aff_translate(x, y));
  glaypaint__matrix_translate(t, x, y);
  glaypaint__matrix_multiply(c->raw4[i], c->raw4[i], t);
}

/** Node `i` takes its parent `p`'s chain, which it then adds to. */
static void chain_inherit(Ctx * c, size_t i, size_t p) {
  c->map[i] = c->map[p];
  c->plane_of[i] = c->plane_of[p];
  c->bpar[i] = c->bpar[p];
  memcpy(c->raw4[i], c->raw4[p], sizeof c->raw4[i]);
}

/**
 * A transformed box is drawn with its border box snapped to device pixels, as every box is, so its transform turns about the
 * snapped box: `m` (column-major, in device pixels) is moved by the distance the box's corner is snapped, M' = T(d) M T(-d).
 */
static void matrix_about_snapped(double m[16], double dx, double dy) {
  for (int row = 0; row < 4; row++) {
    m[12 + row] -= dx * m[row] + dy * m[4 + row];
  }
  for (int col = 0; col < 4; col++) {
    m[col * 4] += dx * m[col * 4 + 3];
    m[col * 4 + 1] += dy * m[col * 4 + 3];
  }
}

/**
 * Whether `under` times `m` puts a corner of the box (`x`, `y`, `w`, `h` in device pixels) at or behind the eye: such a box is cut
 * where it crosses the eye plane, and a fraction of a pixel there is a large part of the picture, so its matrix is left as layout gave it.
 */
static bool reaches_the_eye(const double under[16], const double m[16], double x, double y, double w, double h) {
  double both[16];
  glaypaint__matrix_multiply(both, under, m);
  for (int k = 0; k < 4; k++) {
    if (both[3] * (x + (k & 1) * w) + both[7] * (y + (k >> 1) * h) + both[15] < 1.0 / 16.0) {
      return true;
    }
  }
  return false;
}

/** Node `i`, which has taken its parent `p`'s chain, adds the matrix of the transform node `n` (in CSS pixels) inside it. */
static void chain_transform(Ctx * c, size_t i, size_t p, const GLAY_PaintNode * n) {
  double raw[16], flat[16], a[6];
  bool affine;
  glaypaint__matrix_device(raw, n->matrix.m, false);
  glaypaint__matrix_device(flat, n->matrix.m, n->flattens);
  {
    const double x = unit_px(n->rect.x), y = unit_px(n->rect.y);
    if (!reaches_the_eye(c->raw4[p], raw, x, y, unit_px(n->rect.width), unit_px(n->rect.height))) {
      matrix_about_snapped(raw, glaypaint__snap(x) - x, glaypaint__snap(y) - y);
      matrix_about_snapped(flat, glaypaint__snap(x) - x, glaypaint__snap(y) - y);
    }
  }
  affine = glaypaint__matrix_plane_affine(flat, a);
  if (n->flattens) {
    /* The depth of what is under it is dropped here: the chain above is a flat one, and this is where a rendering context ends. */
    memcpy(c->raw4[i], raw, sizeof raw);
    c->bpar[i] = p;
  }
  else {
    glaypaint__matrix_multiply(c->raw4[i], c->raw4[p], raw);
  }
  if (!n->flattens || c->root_node[i] || !affine) {
    c->plane_of[i] = i;
    c->map[i] = aff_identity();
    c->clip_parent[i] = 0;
    c->clip_depth[i] = 0;
    return;
  }
  {
    Aff t = {a[0], a[1], a[2], a[3], a[4], a[5]};
    c->map[i] = aff_compose(c->map[p], t);
  }
}

/** Work every node's map and clip chain out, once, in the order the list gives them (a parent comes first). */
static GLAYPAINT_Result chain_make(Ctx * c) {
  c->node_count = glay_paint_list_node_count(c->plist);
  c->map = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, c->node_count + 1, sizeof *c->map);
  c->plane_of = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, c->node_count + 1, sizeof *c->plane_of);
  c->node_plane = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, c->node_count + 1, sizeof *c->node_plane);
  c->bpar = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, c->node_count + 1, sizeof *c->bpar);
  c->raw4 = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, c->node_count + 1, sizeof *c->raw4);
  c->root_node = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, c->node_count + 1, sizeof *c->root_node);
  /* A scroll container with scrollbars cuts twice: its padding edge, rounded, and its scrollport, a rectangle inside it. The
     second cut is a clip of its own in the chain, numbered node_count + the node's, so the arrays below hold both. */
  c->clip_parent = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, 2 * c->node_count + 2, sizeof *c->clip_parent);
  c->clip_depth = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, 2 * c->node_count + 2, sizeof *c->clip_depth);
  c->is_clip = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, 2 * c->node_count + 2, sizeof *c->is_clip);
  c->open = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, 2 * c->node_count + 2, sizeof *c->open);
  c->pending = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, 2 * c->node_count + 2, sizeof *c->pending);
  c->shift_x = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, c->node_count + 1, sizeof *c->shift_x);
  c->shift_y = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, c->node_count + 1, sizeof *c->shift_y);
  c->clip_group = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, 2 * c->node_count + 2, sizeof *c->clip_group);
  c->clip_twice = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, 2 * c->node_count + 2, sizeof *c->clip_twice);
  if (!c->clip_group || !c->clip_twice || !c->map || !c->plane_of || !c->node_plane || !c->bpar || !c->raw4 || !c->root_node || !c->clip_parent || !c->clip_depth || !c->is_clip || !c->open || !c->pending || !c->shift_x || !c->shift_y) {
    return GLAYPAINT_ERR_OOM;
  }
  /* The transform node of an element that begins a 3D rendering context is a plane: the box's own paint takes part in the depth sort. */
  for (size_t k = 0, items = glay_paint_list_count(c->plist); k < items; k++) {
    const GLAY_PaintItem * it = glay_paint_list_item(c->plist, k);
    if (it->kind == GLAY_PAINT_CONTEXT_BEGIN && !it->first_line && it->box && it->rendering_context == it->box && it->node < c->node_count) {
      const GLAY_PaintNode * rn = glay_paint_list_node(c->plist, it->node);
      if (rn && rn->kind == GLAY_PAINT_NODE_TRANSFORM && rn->fragment && glay_fragment_box(rn->fragment) == it->box) {
        c->root_node[it->node] = 1;
      }
    }
  }
  {
    GLAYPAINT_Result sr = glaypaint__scroll_shifts(c->painter, c->context, c->result, c->env, c->plist, c->shift_x, c->shift_y);
    if (sr != GLAYPAINT_OK) {
      return sr;
    }
  }
  for (size_t i = 0; i < c->node_count; i++) {
    const GLAY_PaintNode * n = glay_paint_list_node(c->plist, i);
    size_t p = i == 0 ? 0 : n->parent;
    if (i == 0) {
      /* The initial containing block's fragment is the viewport's scrollport (layout, "The viewport"), laid out from its own origin:
         it lies where the scrollbar gutters at the start sides leave room, which is the left and top of the viewport, in whichever
         axis those gutters are. */
      const GLAY_Fragment * icb = glay_layout_result_fragment(c->result);
      double gutter[4] = {0, 0, 0, 0};
      c->map[0] = aff_identity();
      if (icb && glay_fragment_scroll(icb)) {
        glaypaint__physical_gutters(icb, gutter);
        c->map[0] = aff_translate(glaypaint__snap(gutter[GMARK_CSS_SIDE_LEFT]), glaypaint__snap(gutter[GMARK_CSS_SIDE_TOP]));
      }
      aff_to_m4(&c->map[0], c->raw4[0]);
      c->bpar[0] = SIZE_MAX;
      continue;
    }
    if (p >= i) {
      return GLAYPAINT_ERR_INTERNAL; /* the list says a parent comes first */
    }
    chain_inherit(c, i, p);
    c->clip_parent[i] = c->is_clip[p] ? p : c->clip_parent[p];
    c->clip_depth[i] = c->clip_depth[p];
    switch (n->kind) {
      case GLAY_PAINT_NODE_ROOT:
        break;
      case GLAY_PAINT_NODE_SCROLL: {
        double gutter[4] = {0, 0, 0, 0};
        c->is_clip[i] = true;
        c->clip_depth[i]++;
        if (n->fragment && glay_fragment_scroll(n->fragment)) {
          glaypaint__physical_gutters(n->fragment, gutter);
        }
        if (gutter[0] > 0 || gutter[1] > 0 || gutter[2] > 0 || gutter[3] > 0) {
          /* The scrollport is cut by a second clip, ahead of this one in the chain: node_count + i. */
          size_t v = c->node_count + i;
          c->is_clip[v] = true;
          c->clip_parent[v] = c->clip_parent[i];
          c->clip_depth[v] = c->clip_depth[i];
          c->clip_parent[i] = v;
          c->clip_depth[i]++;
        }
        chain_shift(c, i, c->shift_x[i], c->shift_y[i]);
        break;
      }
      case GLAY_PAINT_NODE_CLIP:
        c->is_clip[i] = true;
        c->clip_depth[i]++;
        break;
      case GLAY_PAINT_NODE_CLIP_RECT:
        if (!n->grouped) { /* a stacking context's goes round its group: clip_frame_begin() */
          c->is_clip[i] = true;
          c->clip_depth[i]++;
        }
        break;
      case GLAY_PAINT_NODE_TRANSFORM:
        chain_transform(c, i, p, n);
        break;
      case GLAY_PAINT_NODE_STICKY:
      case GLAY_PAINT_NODE_ANCHOR:
        chain_shift(c, i, c->shift_x[i], c->shift_y[i]);
        break;
      default:
        return GLAYPAINT_ERR_INTERNAL;
    }
  }
  for (size_t i = 0; i < c->node_count; i++) {
    c->max_clip_depth = c->clip_depth[i] > c->max_clip_depth ? c->clip_depth[i] : c->max_clip_depth;
  }
  return GLAYPAINT_OK;
}

/**
 * The radii of a box of this style that is drawn at `border`, in device px. A percentage is of the box as laid out, `width` by `height`, and not of
 * the box moved to whole pixels: half of 106.5 px is 53.25 px, and the box drawn 107 px wide has half a pixel between its curves (both browsers).
 */
static GLAYPAINT_Result style_radii(Ctx * c, const GMARK_CSS_Computed_Style * style, Rect border, double width, double height, RRect * out);

static void surface_make(Ctx * c, Aff map, GLAYPAINT_Surface * surface);
static Rect device_border_box(const GLAY_PaintItem * it);

/** Whether `box-decoration-break` has each fragment of the box drawn as a box of its own. */
static bool box_cloned(const Ctx * c, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Property_Id id = gmark_css_registry_find_property(c->painter->registry, "box-decoration-break", 20);
  return id && glaypaint__is_keyword(gmark_css_computed_root(style, id), "clone");
}

/**
 * Whether `fragment`, whose border box is `rect` as laid out and `piece` on device pixels, was cut from a longer box: `*out` is then that box.
 * The fragmentainers' gaps are not in it, and what a fieldset's legend takes at its start is not of the border box that is drawn.
 */
static bool slice_find(const Ctx * c, const GLAY_Fragment * fragment, const GLAY_PhysicalRect * rect, const Rect * piece, Slice * out) {
  GLAY_FragmentIndexEntry at;
  memset(out, 0, sizeof *out);
  if (!fragment || !glay_fragment_index_find(c->index, fragment, &at) || at.past || !(at.start_broken || at.end_broken)) {
    return false;
  }
  const GMARK_CSS_Flow * flow = glay_fragment_flow(fragment);
  const GMARK_CSS_Side start = gmark_css_flow_block_side(flow, false), end = gmark_css_flow_block_side(flow, true);
  const bool across = start == GMARK_CSS_SIDE_LEFT || start == GMARK_CSS_SIDE_RIGHT;
  const bool forward = start == GMARK_CSS_SIDE_TOP || start == GMARK_CSS_SIDE_LEFT;
  const double from = unit_px(across ? rect->x : rect->y), size = unit_px(across ? rect->width : rect->height);
  const double before = unit_px(at.before), whole = unit_px(at.whole);
  /* The box from its block-start edge to its block-end one, along the axis. */
  const double a = forward ? from - before : from + size + before, b = forward ? a + whole : a - whole;
  double lo = glaypaint__snap(dmin(a, b)), hi = glaypaint__snap(dmax(a, b));
  /* The first and the last fragment of the box in this copy of it. */
  const size_t n = glay_fragment_index_count(c->index, at.box);
  for (size_t i = 0; i < n; i++) {
    const GLAY_FragmentIndexEntry * p = glay_fragment_index_at(c->index, at.box, i);
    if (p->copy == at.copy && !p->past && p->index == 0 && !p->start_broken) {
      out->end[start] = p->fragment;
    }
    if (p->copy == at.copy && !p->past && p->index + 1 == p->count && !p->end_broken) {
      out->end[end] = p->fragment;
    }
  }
  if (at.start_broken && out->end[start]) {
    const GLAY_FragmentFieldset * fs = glay_fragment_fieldset(out->end[start]);
    if (fs) {
      const double offset = glaypaint__snap(unit_px(fs->border_offset));
      *(forward ? &lo : &hi) += forward ? offset : -offset;
    }
  }
  out->fragment = fragment;
  out->piece = *piece;
  out->whole = *piece;
  out->cut[start] = at.start_broken;
  out->cut[end] = at.end_broken;
  {
    /* A side that is not cut stays where the piece has it. */
    const double was_lo = across ? piece->x : piece->y, was_hi = was_lo + (across ? piece->w : piece->h);
    lo = out->cut[forward ? start : end] ? dmin(lo, was_lo) : was_lo;
    hi = out->cut[forward ? end : start] ? dmax(hi, was_hi) : was_hi;
  }
  *(across ? &out->whole.x : &out->whole.y) = lo;
  *(across ? &out->whole.w : &out->whole.h) = hi - lo;
  out->width = across ? whole : unit_px(rect->width);
  out->height = across ? unit_px(rect->height) : whole;
  return true;
}

/**
 * The box by which the effects of the fragment that `it` is or begins the group of are made, a clip, a mask or a filter, where that is not
 * the fragment itself: the undivided one (CSS Fragmentation 3, 5.4). After the end of the box, where only what overflows it is, it is an
 * empty box where that fragment begins (5.5), which the fragment is.
 */
static bool slice_effects(const Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, Slice * out) {
  const Rect border = device_border_box(it);
  return !box_cloned(c, style) && slice_find(c, it->fragment, &it->rect, &border, out);
}

/** Clip to the fragment `s`, at the sides that are cut: past the others there are shadows and the like. */
static GLAYPAINT_Result slice_clip(Ctx * c, const Slice * s, Aff map) {
  const double reach = 4 * (s->whole.w + s->whole.h) + 4096;
  const double x0 = s->piece.x - (s->cut[GMARK_CSS_SIDE_LEFT] ? 0 : reach), y0 = s->piece.y - (s->cut[GMARK_CSS_SIDE_TOP] ? 0 : reach);
  const double x1 = s->piece.x + s->piece.w + (s->cut[GMARK_CSS_SIDE_RIGHT] ? 0 : reach), y1 = s->piece.y + s->piece.h + (s->cut[GMARK_CSS_SIDE_BOTTOM] ? 0 : reach);
  GSHGEOM_Path * path = NULL;
  GLAYPAINT_Result r = path_new(c, &path);
  if (r != GLAYPAINT_OK) {
    return r;
  }
  if (gshgeom_path_add_rect(path, x0, y0, x1 - x0, y1 - y0, 0, 0) != GSHGEOM_OK) {
    gshgeom_path_destroy(path);
    return GLAYPAINT_ERR_OOM;
  }
  return clip_push_path(c, path, map);
}

/** Whether any corner of `rr` is not a point. */
static bool has_corners(const GSHGEOM_Corner corner[4]) {
  for (int k = 0; k < 4; k++) {
    if (corner[k].rx > 0 && corner[k].ry > 0) {
      return true;
    }
  }
  return false;
}

/** The clip edge of the undivided box, where the clip node `n` is of a fragment of a box that is drawn as one that was cut. */
static bool clip_whole(const Ctx * c, const GLAY_PaintNode * n, GLAYPAINT_ClipWhole * out) {
  /* (A scroll container that pages divide, as `overflow: hidden` makes one, is cut and has its corners as a clipping box has.) */
  const GLAY_Box * box = n->fragment && (n->kind == GLAY_PAINT_NODE_CLIP || n->kind == GLAY_PAINT_NODE_SCROLL) ? glay_fragment_box(n->fragment) : NULL;
  const GMARK_CSS_Computed_Style * style = box ? (const GMARK_CSS_Computed_Style *)glay_box_style(box) : NULL;
  const GMARK_CSS_Flow * flow = box ? glay_fragment_flow(n->fragment) : NULL;
  GLAY_FragmentIndexEntry at;
  memset(out, 0, sizeof *out);
  if (!style || !glay_fragment_index_find(c->index, n->fragment, &at) || !(at.start_broken || at.end_broken) || at.past || box_cloned(c, style)) {
    return false;
  }
  const GMARK_CSS_Side start = gmark_css_flow_block_side(flow, false), end = gmark_css_flow_block_side(flow, true);
  out->cut[start] = at.start_broken;
  out->cut[end] = at.end_broken;
  out->past[start] = unit_px(at.before);
  out->past[end] = dmax(0, unit_px(at.whole) - unit_px(at.before) - unit_px(glay_fragment_size(n->fragment).block_size));
  for (size_t i = 0, count = glay_fragment_index_count(c->index, box); i < count; i++) {
    const GLAY_FragmentIndexEntry * p = glay_fragment_index_at(c->index, box, i);
    const GLAY_FragmentScroll * sc = glay_fragment_scroll(p->fragment);
    if (p->copy != at.copy || p->past || !sc) {
      continue;
    }
    const double first = unit_px(sc->clip.offset.block_offset);
    if (p->index == 0 && !p->start_broken) {
      out->inset[start] = first;
    }
    if (p->index + 1 == p->count && !p->end_broken) {
      out->inset[end] = unit_px(glay_fragment_size(p->fragment).block_size) - first - unit_px(sc->clip.size.block_size);
    }
  }
  return true;
}

static GLAYPAINT_Result box_surface(Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, GLAYPAINT_Surface * surface,
    GLAYPAINT_BoxGeometry * geometry);

/**
 * Push the `clip` that node `n` is of, where its fragment was cut from a longer box: the rectangle is that box's. `*pushed` is 0, and
 * nothing is, for any other.
 */
static GLAYPAINT_Result clip_rect_divided(Ctx * c, const GLAY_PaintNode * n, unsigned * pushed) {
  const GLAY_Box * box = n->fragment ? glay_fragment_box(n->fragment) : NULL;
  const GMARK_CSS_Computed_Style * style = box ? (const GMARK_CSS_Computed_Style *)glay_box_style(box) : NULL;
  GLAYPAINT_Surface surface;
  GLAYPAINT_BoxGeometry geometry;
  GLAYPAINT_Result r;
  GLAY_PaintItem it;
  GLAY_Unit x, y;
  double left, top;
  Slice slice;
  *pushed = 0;
  if (!style || glay_fragment_index_count(c->index, box) < 2) {
    return GLAYPAINT_OK;
  }
  if ((r = glaypaint__clip_corner(c->painter, style, glaypaint__used_zoom(style), &left, &top)) != GLAYPAINT_OK) {
    return r;
  }
  /* The fragment's border box, from which the node's rectangle was measured. */
  memset(&it, 0, sizeof it);
  it.kind = GLAY_PAINT_DECORATIONS;
  it.box = box;
  it.fragment = n->fragment;
  it.node = n->space;
  it.rect.x = glay_unit_from_px(left, &x, NULL) ? glay_unit_sub(n->rect.x, x, NULL) : n->rect.x;
  it.rect.y = glay_unit_from_px(top, &y, NULL) ? glay_unit_sub(n->rect.y, y, NULL) : n->rect.y;
  {
    const GLAY_LogicalSize size = glay_fragment_size(n->fragment);
    const GMARK_CSS_Side start = gmark_css_flow_block_side(glay_fragment_flow(n->fragment), false);
    const bool across = start == GMARK_CSS_SIDE_LEFT || start == GMARK_CSS_SIDE_RIGHT;
    it.rect.width = across ? size.block_size : size.inline_size;
    it.rect.height = across ? size.inline_size : size.block_size;
  }
  if (!slice_effects(c, &it, style, &slice)) {
    return GLAYPAINT_OK;
  }
  c->slice = slice;
  r = box_surface(c, &it, style, &surface, &geometry);
  memset(&c->slice, 0, sizeof c->slice);
  return r == GLAYPAINT_OK ? glaypaint__clip_path_push(&surface, &geometry, true, pushed) : r;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The caller's tags                                                                                                  */
/* ---------------------------------------------------------------------------------------------------------------- */

/** The caller's tag of what is drawn for `box` (NULL: for no element); 0 with no callback. */
static uint32_t tag_of(const Ctx * c, const GLAY_Box * box, GLAYPAINT_TagPart part, bool repeated) {
  GLAYPAINT_TagRequest q = {sizeof q, NULL, (int)GLAY_PSEUDO_NONE, (int)part, repeated, NULL};
  if (!c->painter->tag) {
    return 0;
  }
  /* An anonymous box has no node, and a box of text has its text node: the element is that of a box above. */
  while (box && (!glay_box_node(box) || (glay_box_pseudo(box) == GLAY_PSEUDO_NONE && glay_box_text(box, &(size_t){0})))) {
    if (!q.text) {
      q.text = glay_box_node(box);
    }
    box = glay_box_parent(box);
  }
  if (box) {
    q.element = glay_box_node(box);
    q.pseudo = (int)glay_box_pseudo(box);
  }
  return c->painter->tag(c->painter->tag_user, &q);
}

/** Give `tag` to the items of `list` from `from` on that have none. */
static GLAYPAINT_Result tag_from(GSHSCENE_List * list, size_t from, uint32_t tag) {
  const size_t count = tag ? gshscene_list_count(list) : 0;
  for (size_t i = from; i < count; i++) {
    const GSHSCENE_Item * item = NULL;
    if (gshscene_list_item(list, i, &item) != GSHSCENE_OK) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if (!item->tag && item->kind != GSHSCENE_ITEM_CLIP_POP && item->kind != GSHSCENE_ITEM_GROUP_POP &&
        gshscene_list_set_tag(list, i, tag) != GSHSCENE_OK) {
      return GLAYPAINT_ERR_INTERNAL;
    }
  }
  return GLAYPAINT_OK;
}

/** Draw the text that waits, with the tag of the items it was waiting from. */
static GLAYPAINT_Result tag_settle(Ctx * c) {
  GSHSCENE_List * list = c->list;
  const size_t from = gshscene_list_count(list);
  const GLAYPAINT_Result r = glaypaint__text_settle(c->text);
  return r != GLAYPAINT_OK ? r : tag_from(list, from, c->tag);
}

static GLAYPAINT_Result clip_node_push_untagged(Ctx * c, size_t id);

/** A clip of the chain is pushed for whatever is first drawn inside it: it takes the tag of its own element. */
static GLAYPAINT_Result clip_node_push(Ctx * c, size_t id) {
  GSHSCENE_List * list = c->list;
  const size_t from = gshscene_list_count(list);
  const GLAYPAINT_Result r = clip_node_push_untagged(c, id);
  if (r != GLAYPAINT_OK || !c->painter->tag) {
    return r;
  }
  const GLAY_PaintNode * n = glay_paint_list_node(c->plist, id >= c->node_count ? id - c->node_count : id);
  return tag_from(list, from, tag_of(c, n->fragment ? glay_fragment_box(n->fragment) : NULL, GLAYPAINT_TAG_GROUP, false));
}

static GLAYPAINT_Result clip_node_push_untagged(Ctx * c, size_t id) {
  /* An id past the nodes is the scrollport clip of a scroll container with scrollbars (see chain_make). */
  bool port = id >= c->node_count;
  size_t i = port ? id - c->node_count : id;
  const GLAY_PaintNode * n = glay_paint_list_node(c->plist, i);
  GLAYPAINT_ClipShape shape, of_whole;
  GLAYPAINT_ClipWhole whole;
  GSHGEOM_Path * path = NULL;
  RRect rr;
  unsigned pushed = 0;
  bool twice = false;
  GLAYPAINT_Result r;
  if ((r = glaypaint__clip_shape(c->painter, n, port ? 1 : 0, NULL, &shape)) != GLAYPAINT_OK) {
    return r;
  }
  if (!port && shape.boxed && clip_whole(c, n, &whole)) {
    /* The corners are the undivided box's, wherever the ends of the fragmentainers cut them: its edge, cut again to this fragment's. */
    if ((r = glaypaint__clip_shape(c->painter, n, 0, &whole, &of_whole)) != GLAYPAINT_OK) {
      return r;
    }
    twice = has_corners(of_whole.c);
    memset(shape.c, 0, sizeof shape.c);
    shape.shaped = false;
  }
  memset(&rr, 0, sizeof rr);
  rr.r.x = shape.x;
  rr.r.y = shape.y;
  rr.r.w = shape.w;
  rr.r.h = shape.h;
  memcpy(rr.c, shape.c, sizeof rr.c);
  rr.shaped = shape.shaped;
  memcpy(rr.k, shape.k, sizeof rr.k);
  memcpy(rr.ax, shape.ax, sizeof rr.ax);
  memcpy(rr.ay, shape.ay, sizeof rr.ay);
  if (!port && shape.boxed) {
    /* `border-shape`: overflow is clipped by the inner shape (CSS Borders 4, "Interaction with Overflow and Clipping"). */
    const GLAY_Box * box = glay_fragment_box(n->fragment);
    const GMARK_CSS_Computed_Style * style = box ? (const GMARK_CSS_Computed_Style *)glay_box_style(box) : NULL;
    if (style && box != c->root_box && glaypaint__border_shape_active(c->painter, style)) {
      GLAYPAINT_Surface surface;
      GLAYPAINT_BoxGeometry geometry;
      const GSHSCENE_Resource * mask = NULL;
      unsigned count = 0;
      surface_make(c, c->map[n->parent], &surface);
      memset(&geometry, 0, sizeof geometry);
      geometry.style = style;
      geometry.zoom = glaypaint__used_zoom(style);
      geometry.border.r.x = shape.border[0];
      geometry.border.r.y = shape.border[1];
      geometry.border.r.w = shape.border[2];
      geometry.border.r.h = shape.border[3];
      memcpy(geometry.bw, shape.inset, sizeof geometry.bw);
      memcpy(geometry.bw_full, shape.inset, sizeof geometry.bw_full);
      if ((r = glaypaint__border_shape_overflow(&surface, &geometry, &count, &mask)) != GLAYPAINT_OK) {
        return r;
      }
      if (mask && c->take_mask) {
        *c->take_mask = mask; /* the caller's now (backdrop_clips_push) */
        return GLAYPAINT_OK;
      }
      if (mask) {
        GLAYPAINT_GroupEffect e;
        memset(&e, 0, sizeof e);
        e.opacity = 1.0;
        e.blend = GSHSCENE_COMPOSITE_SRC_OVER;
        r = glaypaint__group_push_full(c->list, &e, NULL, mask);
        gshscene_resource_release(mask);
        c->clip_group[id] = r == GLAYPAINT_OK;
        return r;
      }
      if (count) {
        return GLAYPAINT_OK;
      }
    }
  }
  if (c->painter->element && outside(c, glay_fragment_box(n->fragment))) {
    rr.r.x = rr.r.y = -1e6; /* an ancestor's clip is not part of the element: one that cuts nothing keeps the stack */
    rr.r.w = rr.r.h = 2e6;
    memset(rr.c, 0, sizeof rr.c);
    rr.shaped = false;
  }
  else if (!port && n->kind == GLAY_PAINT_NODE_CLIP_RECT && ((r = clip_rect_divided(c, n, &pushed)) != GLAYPAINT_OK || pushed)) {
    return r;
  }
  if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = path_add_rrect(path, &rr)) != GLAYPAINT_OK) {
    gshgeom_path_destroy(path);
    return r;
  }
  r = clip_push_path(c, path, c->map[n->kind == GLAY_PAINT_NODE_CLIP_RECT ? n->space : n->parent]);
  if (r != GLAYPAINT_OK || !twice) {
    return r;
  }
  rr.r.x = of_whole.x;
  rr.r.y = of_whole.y;
  rr.r.w = of_whole.w;
  rr.r.h = of_whole.h;
  memcpy(rr.c, of_whole.c, sizeof rr.c);
  rr.shaped = of_whole.shaped;
  memcpy(rr.k, of_whole.k, sizeof rr.k);
  memcpy(rr.ax, of_whole.ax, sizeof rr.ax);
  memcpy(rr.ay, of_whole.ay, sizeof rr.ay);
  path = NULL;
  if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = path_add_rrect(path, &rr)) != GLAYPAINT_OK) {
    gshgeom_path_destroy(path);
    return r;
  }
  if ((r = clip_push_path(c, path, c->map[n->parent])) == GLAYPAINT_OK) {
    c->clip_twice[id] = true;
  }
  return r;
}

/** Put the scene list in the clip state of `node`: pop the clips it is not inside and push the ones it is. */
static GLAYPAINT_Result activate(Ctx * c, size_t node) {
  if (c->mask_lock) {
    return GLAYPAINT_OK; /* inside a group the clips below it cannot be popped (text_mask) */
  }
  size_t b = c->is_clip[node] ? node : c->clip_parent[node]; /* 0: no clip */
  size_t db = c->clip_depth[node], da = c->open_count, pending = 0;
  GLAYPAINT_Result r;
  if ((r = glaypaint__text_settle_at(c->text, node)) != GLAYPAINT_OK) {
    return r;
  }
  while (db > da) {
    c->pending[pending++] = b;
    b = c->clip_parent[b];
    db--;
  }
  while (da > db && da > c->clip_floor) {
    if ((r = node_clip_pop(c)) != GLAYPAINT_OK) {
      return r;
    }
    c->open_count = --da;
  }
  while (da > c->clip_floor && c->open[da - 1] != b) {
    if ((r = node_clip_pop(c)) != GLAYPAINT_OK) {
      return r;
    }
    c->open_count = --da;
    c->pending[pending++] = b;
    b = c->clip_parent[b];
  }
  while (pending) {
    size_t n = c->pending[--pending];
    if ((r = clip_node_push(c, n)) != GLAYPAINT_OK) {
      return r;
    }
    c->open[c->open_count++] = n;
  }
  return GLAYPAINT_OK;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Boxes: radii, backgrounds, borders, outlines                                                                       */
/* ---------------------------------------------------------------------------------------------------------------- */

typedef enum BorderStyle {
  BS_NONE = 0,
  BS_HIDDEN,
  BS_DOTTED,
  BS_DASHED,
  BS_SOLID,
  BS_DOUBLE,
  BS_GROOVE,
  BS_RIDGE,
  BS_INSET,
  BS_OUTSET
} BorderStyle;

/** Whether a side of this style has the width it computes to: `none` and `hidden` make it zero (CSS Backgrounds 3, "border-width"). */
static bool style_has_width(BorderStyle style) {
  return style != BS_NONE && style != BS_HIDDEN;
}

static BorderStyle read_border_style(const GMARK_CSS_Value * v) {
  static const char * const names[] = {"none", "hidden", "dotted", "dashed", "solid", "double", "groove", "ridge", "inset", "outset"};
  for (int i = 0; i < 10; i++) {
    if (glaypaint__is_keyword(v, names[i])) {
      return (BorderStyle)i;
    }
  }
  return BS_NONE;
}

static const GMARK_CSS_Value * value_at(const GMARK_CSS_Value * v, size_t i) {
  if (v && v->kind == GMARK_CSS_VAL_LIST) {
    return i < v->child_count ? &v->children[i] : NULL;
  }
  return i == 0 ? v : NULL;
}

static GLAYPAINT_Result style_radii(Ctx * c, const GMARK_CSS_Computed_Style * style, Rect border, double width, double height, RRect * out) {
  double zoom = glaypaint__used_zoom(style), f = 1;
  memset(out, 0, sizeof *out);
  out->r = border;
  if (glaypaint__border_shape_active(c->painter, style)) {
    /* `border-shape` is not compatible with `border-radius` and `corner-shape`: they are as if zero (CSS Borders 4, "Interaction with border-radius"). */
    for (int k = 0; k < 4; k++) {
      out->k[k] = 1;
      out->ax[k] = k == GLAYPAINT_TL || k == GLAYPAINT_BL ? border.x : border.x + border.w;
      out->ay[k] = k == GLAYPAINT_TL || k == GLAYPAINT_TR ? border.y : border.y + border.h;
    }
    return GLAYPAINT_OK;
  }
  for (int k = 0; k < 4; k++) {
    const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->painter->props.radius[k]);
    const GMARK_CSS_Value * h = value_at(v, 0), * w = value_at(v, 1);
    double rx = 0, ry = 0;
    if (!w) {
      w = h;
    }
    if (!h || !glaypaint__read_length(h, zoom, width, &rx) || !glaypaint__read_length(w, zoom, height, &ry)) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    out->c[k].rx = c->square_corners >> k & 1 ? 0 : dmax(0, rx);
    out->c[k].ry = c->square_corners >> k & 1 ? 0 : dmax(0, ry);
    out->k[k] = glaypaint__read_corner_shape(gmark_css_computed_root(style, c->painter->props.corner_shape[k]));
    out->shaped = out->shaped || out->k[k] != 1;
    out->ax[k] = k == GLAYPAINT_TL || k == GLAYPAINT_BL ? border.x : border.x + border.w;
    out->ay[k] = k == GLAYPAINT_TL || k == GLAYPAINT_TR ? border.y : border.y + border.h;
  }
  /* CSS Backgrounds 3, 5.5: when two curves would overlap, every radius is scaled by the smallest ratio. */
  {
    double top = out->c[GLAYPAINT_TL].rx + out->c[GLAYPAINT_TR].rx, bottom = out->c[GLAYPAINT_BL].rx + out->c[GLAYPAINT_BR].rx;
    double left = out->c[GLAYPAINT_TL].ry + out->c[GLAYPAINT_BL].ry, right = out->c[GLAYPAINT_TR].ry + out->c[GLAYPAINT_BR].ry;
    if (top > border.w && top > 0) f = dmin(f, border.w / top);
    if (bottom > border.w && bottom > 0) f = dmin(f, border.w / bottom);
    if (left > border.h && left > 0) f = dmin(f, border.h / left);
    if (right > border.h && right > 0) f = dmin(f, border.h / right);
    if (out->shaped) {
      /* CSS Borders 4, corner-shape-constrain-radii: concave corners may not overlap the corner opposite them. */
      f = dmin(f, glaypaint__opposite_scale(border.w, border.h, out->c, out->k));
    }
    if (f < 1) {
      for (int k = 0; k < 4; k++) {
        out->c[k].rx *= f;
        out->c[k].ry *= f;
      }
    }
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__style_corners(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, double x,
    double y, double w, double h, GSHGEOM_Corner out[4], double k[4], double ax[4], double ay[4], bool * shaped) {
  Ctx probe;
  Rect border = {x, y, w, h};
  RRect rr;
  GLAYPAINT_Result r;
  memset(&probe, 0, sizeof probe);
  probe.painter = (GLAYPAINT_Painter *)painter;
  r = style_radii(&probe, style, border, w, h, &rr);
  if (r == GLAYPAINT_OK) {
    memcpy(out, rr.c, 4 * sizeof *out);
    memcpy(k, rr.k, 4 * sizeof *k);
    memcpy(ax, rr.ax, 4 * sizeof *ax);
    memcpy(ay, rr.ay, 4 * sizeof *ay);
    *shaped = rr.shaped;
  }
  return r;
}

GLAYPAINT_Result glaypaint__style_radii(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, double x,
    double y, double w, double h, GSHGEOM_Corner out[4]) {
  Ctx probe;
  Rect border = {x, y, w, h};
  RRect rr;
  GLAYPAINT_Result r;
  memset(&probe, 0, sizeof probe);
  probe.painter = (GLAYPAINT_Painter *)painter; /* style_radii reads the painter's properties, nothing else */
  r = style_radii(&probe, style, border, w, h, &rr);
  if (r == GLAYPAINT_OK) {
    memcpy(out, rr.c, 4 * sizeof *out);
  }
  return r;
}

/** The color of `property` of `box`'s element, as forced colors mode may have forced it; a color outside sRGB is refused. */
static GLAYPAINT_Result take_forced(Ctx * c, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property,
    const GMARK_CSS_Value * v, double rgba[4], bool * ok) {
  GLAYPAINT_ColorKind k = glaypaint__read_forced(c->painter, box ? glay_box_node(box) : NULL, style, property, v, rgba);
  *ok = false;
  if (k == GLAYPAINT_COLOR_OK) {
    *ok = true;
    return GLAYPAINT_OK;
  }
  if (k == GLAYPAINT_COLOR_UNRESOLVED) {
    return refuse(c, "color-space", "5.7.1");
  }
  return GLAYPAINT_ERR_INTERNAL;
}

static GLAYPAINT_Result ring(Ctx * c, Aff map, const RRect * outer, const double a[4], const double b[4], const double rgba[4]) {
  GSHGEOM_Path * path = NULL;
  GSHGEOM_Fill_Rule rule;
  RRect o = rrect_inset(outer, a), i = rrect_inset(outer, b);
  GLAYPAINT_Result r;
  if (rgba[3] <= 0) {
    return GLAYPAINT_OK;
  }
  if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = path_add_band(path, &o, &i, &rule)) != GLAYPAINT_OK) {
    gshgeom_path_destroy(path);
    return r;
  }
  return fill_path(c, path, rule, rgba, map);
}

/* groove, ridge, inset and outset darken or lighten the color the way the box makes it look raised or sunken. The factors are
   Chromium's (the pinned references split from each other here, tools/pixels/rulings.tsv). */
static void shade(const double in[4], bool darker, double out[4]) {
  /* Chromium's Color::Dark() and Color::Light(): the largest channel v, scaled by (v - 0.33) / v, or by min(1, v + 0.33) / v,
     and each channel cut off at a byte of 255.99997 steps. Black goes to a fixed gray when lightened. A color as dark as #202020 or
     darker, by its luminance, is lightened before either, so that the two tones of a black border differ. */
  double base[3] = {in[0], in[1], in[2]}, v = dmax(in[0], dmax(in[1], in[2]));
  out[3] = in[3];
  if (glaypaint__luminance(in) <= 0.01444385) {
    const double mult = v > 0 ? (v + 0.33) / v : 0;
    for (int k = 0; k < 3; k++) {
      base[k] = v > 0 ? gmath_trunc(mult * in[k] * 255.99997) / 255.0 : 0x54 / 255.0;
    }
    if (darker) {
      memcpy(out, base, sizeof base);
      return;
    }
    v = dmax(base[0], dmax(base[1], base[2]));
  }
  if (v == 0) {
    out[0] = out[1] = out[2] = darker ? 0 : 0x54 / 255.0;
    return;
  }
  {
    double mult = darker ? dmax(0, (v - 0.33) / v) : dmin(1.0, v + 0.33) / v;
    for (int k = 0; k < 3; k++) {
      out[k] = gmath_trunc(mult * base[k] * 255.99997) / 255.0;
    }
  }
}

typedef struct Side {
  BorderStyle style;
  double w;
  double rgba[4];
} Side;

/** Where the cut between two sides that both draw meets the middle of the box: from the outer corner through the inner one,
    extended until it reaches the horizontal or the vertical through the center. Past the inner corner the cut matters
    where a corner's radius leaves border material inside the inner box. */
static void cut_end(const double o[2], const double in[2], const double center[2], double out[2]) {
  double dx = in[0] - o[0], dy = in[1] - o[1], u = 1.0e30;
  if (dx != 0) {
    double ux = (center[0] - o[0]) / dx;
    if (ux >= 1.0 && ux < u) {
      u = ux;
    }
  }
  if (dy != 0) {
    double uy = (center[1] - o[1]) / dy;
    if (uy >= 1.0 && uy < u) {
      u = uy;
    }
  }
  if (u > 1.0e29) {
    u = 1.0;
  }
  out[0] = o[0] + u * dx;
  out[1] = o[1] + u * dy;
}

/** How the wedge of a run ends at a corner. */
typedef enum WedgeEnd {
  END_MITER,  ///< Cut by the line from the outer corner through the inner one: the neighbor draws the other half.
  END_SQUARE, ///< The run takes the whole corner, out to the outer edge.
  END_TAPER   ///< The neighbor has no width: the run takes the whole curve of a round corner, which thins out to nothing along that edge.
} WedgeEnd;

/** The box a border is cut into wedges in: its outer and inner edges, and how far the outer curve of each corner reaches. */
typedef struct WedgeBox {
  Rect o;
  Rect in;
  double rx[4];
  double ry[4];
} WedgeBox;

/**
 * Where along side `s`, which has no width, the two sides next to it part: any place between the ends of their curves (or of their widths at
 * a square corner) will do, since neither paints there. The middle of the box when it is one, else the nearest such place, so that a curve
 * longer than half the box is not cut.
 */
static double taper_split(const WedgeBox * b, int s, double middle) {
  bool horizontal = s == GLAYPAINT_TOP || s == GLAYPAINT_BOTTOM;
  int near = s == GLAYPAINT_TOP || s == GLAYPAINT_LEFT ? 0 : s == GLAYPAINT_RIGHT ? 1 : 3; /* the corner at the left or upper end */
  int far = s == GLAYPAINT_TOP ? 1 : s == GLAYPAINT_LEFT ? 3 : 2;
  double from = horizontal ? b->o.x : b->o.y, to = from + (horizontal ? b->o.w : b->o.h);
  double lo = horizontal ? dmax(from + b->rx[near], b->in.x) : dmax(from + b->ry[near], b->in.y);
  double hi = horizontal ? dmin(to - b->rx[far], b->in.x + b->in.w) : dmin(to - b->ry[far], b->in.y + b->in.h);
  return lo > hi ? (lo + hi) / 2 : dmin(dmax(middle, lo), hi);
}

/** The points of a wedge at one end, from the outer corner `corner` to the center: at most two. `side` is the run's side there. */
static int end_points(const WedgeBox * b, const double o[2], const double in[2], const double center[2], int side, int neighbor, WedgeEnd end,
    double out[2][2]) {
  bool horizontal = side == GLAYPAINT_TOP || side == GLAYPAINT_BOTTOM;
  if (end == END_MITER) {
    cut_end(o, in, center, out[0]);
    return 1;
  }
  if (end == END_TAPER) {
    /* Along the neighbor's edge to where the two sides next to it part, then straight in. */
    double split = taper_split(b, neighbor, horizontal ? center[1] : center[0]);
    out[0][0] = horizontal ? o[0] : split;
    out[0][1] = horizontal ? split : o[1];
    out[1][0] = horizontal ? center[0] : split;
    out[1][1] = horizontal ? split : center[1];
    return 2;
  }
  /* Out to the outer edge, then along the side's inner edge to the middle. */
  out[0][0] = horizontal ? o[0] : in[0];
  out[0][1] = horizontal ? in[1] : o[1];
  out[1][0] = horizontal ? center[0] : in[0];
  out[1][1] = horizontal ? in[1] : center[1];
  return 2;
}

/** The region of `n` consecutive sides from `first`, clockwise, as a polygon: the outer corners they pass, then back by
    the cuts to the center. */
static int run_points(const WedgeBox * b, int first, int n, WedgeEnd start, WedgeEnd end, double pts[12][2]) {
  const Rect * o = &b->o, * in = &b->in;
  double oc[4][2] = {{o->x, o->y}, {o->x + o->w, o->y}, {o->x + o->w, o->y + o->h}, {o->x, o->y + o->h}};
  double ic[4][2] = {{in->x, in->y}, {in->x + in->w, in->y}, {in->x + in->w, in->y + in->h}, {in->x, in->y + in->h}};
  /* Where the wedges meet: the middle of the inner rectangle, so that the line from an outer corner to its inner one is not cut short when
     the widths of opposite sides differ (a box of no content with two borders is a whole triangle). */
  double center[2] = {in->x + in->w / 2, in->y + in->h / 2}, e[2][2];
  int count = 0, last = (first + n - 1) & 3, end_corner = (first + n) & 3, m;
  for (int k = 0; k <= n; k++) {
    pts[count][0] = oc[(first + k) & 3][0];
    pts[count][1] = oc[(first + k) & 3][1];
    count++;
  }
  m = end_points(b, oc[end_corner], ic[end_corner], center, last, (last + 1) & 3, end, e);
  for (int k = 0; k < m; k++, count++) {
    memcpy(pts[count], e[k], sizeof e[k]);
  }
  pts[count][0] = center[0];
  pts[count][1] = center[1];
  count++;
  m = end_points(b, oc[first], ic[first], center, first, (first + 3) & 3, start, e);
  for (int k = m - 1; k >= 0; k--, count++) {
    memcpy(pts[count], e[k], sizeof e[k]);
  }
  return count;
}

/** The style a side `w` device pixels wide is drawn in: a groove or ridge of one pixel is too thin for two tones and is drawn in its own color. */
static BorderStyle drawn_style(BorderStyle style, double w) {
  return (style == BS_GROOVE || style == BS_RIDGE) && w <= 1 ? BS_SOLID : style;
}

/**
 * The outer band of side `s` of a groove or ridge `w` device pixels wide: whole pixels, so an odd width has one band a pixel wider than the
 * other. CSS Backgrounds 3 leaves that to the user agent. As in Chromium, the wider is the upper or left band of a side of a square border
 * (on the bottom and right sides that is the inner one), and the inner band of every side of a border with a round corner.
 */
static double outer_band(double w, int s, bool round) {
  return !round && (s == GLAYPAINT_TOP || s == GLAYPAINT_LEFT) ? gmath_ceil(w / 2.0) : gmath_floor(w / 2.0);
}

/** One side's own drawing: the ring of the whole border in the side's style, to be clipped to the side's wedge. */
static GLAYPAINT_Result side_ring(Ctx * c, Aff map, const RRect * outer, const Side sides[4], int s) {
  static const double zero[4] = {0, 0, 0, 0};
  double w[4], at[4], at2[4], col[4];
  for (int k = 0; k < 4; k++) {
    w[k] = sides[k].w;
  }
  switch (sides[s].style) {
    case BS_SOLID:
      return ring(c, map, outer, zero, w, sides[s].rgba);
    case BS_DOUBLE: {
      /* Chromium's thirds: a width under 3 device pixels is solid, otherwise each line is floor((w + 1) / 3) wide. */
      GLAYPAINT_Result r;
      for (int k = 0; k < 4; k++) {
        double third = w[k] < 3.0 ? w[k] : gmath_trunc((w[k] + 1.0) / 3.0);
        at[k] = third;
        at2[k] = w[k] - third;
      }
      if ((r = ring(c, map, outer, zero, at, sides[s].rgba)) != GLAYPAINT_OK) {
        return r;
      }
      return w[0] < 3.0 && w[1] < 3.0 && w[2] < 3.0 && w[3] < 3.0 ? GLAYPAINT_OK : ring(c, map, outer, at2, w, sides[s].rgba);
    }
    case BS_GROOVE:
    case BS_RIDGE:
    case BS_INSET:
    case BS_OUTSET: {
      /* The top and left sides of an inset and the bottom and right of an outset are dark; a groove is an inset's outer half
         and an outset's inner half, a ridge the other way round. */
      bool tl = s == GLAYPAINT_TOP || s == GLAYPAINT_LEFT;
      GLAYPAINT_Result r;
      double band[4];
      for (int k = 0; k < 4; k++) {
        band[k] = outer_band(w[k], s, rrect_is_round(outer)); /* the side's own rule for all four, so that its band ends on the diagonal of a corner */
      }
      if (sides[s].style == BS_INSET || sides[s].style == BS_OUTSET) {
        bool dark = tl == (sides[s].style == BS_INSET);
        shade(sides[s].rgba, dark, col);
        return ring(c, map, outer, zero, w, col);
      }
      {
        bool outer_dark = tl == (sides[s].style == BS_GROOVE);
        shade(sides[s].rgba, outer_dark, col);
        /* Along a curve the two bands share pixels, which would let the background through: there the outer tone fills the whole width and the
           inner band is drawn over it, as Chromium does. On whole pixels nothing is shared, and a slanted cut would show twice. */
        if ((r = ring(c, map, outer, zero, rrect_is_round(outer) ? w : band, col)) != GLAYPAINT_OK) {
          return r;
        }
        shade(sides[s].rgba, !outer_dark, col);
        return ring(c, map, outer, band, w, col);
      }
    }
    default:
      return GLAYPAINT_OK;
  }
}

/**
 * Adjacent sides that are one run: alike in style and color, and a style whose pieces do not depend on the side. Along a radius the dots and
 * dashes of two widths are two patterns, each cut at the corner, so those sides are not alike; nor is a side that no curve touches like one
 * that is part of the closed line (see run_stroke).
 */
static bool side_merges(const Side sides[4], const RRect * outer, int a, int b);

/** Whether a radius of round corner `k` is more than the border is wide there (`more`), or one is not: with one that is not, the inner edge is square there. */
static bool corner_side(const Side sides[4], const RRect * outer, int k, bool more) {
  const double x = outer->c[k].rx - sides[k == GLAYPAINT_TR || k == GLAYPAINT_BR ? GLAYPAINT_RIGHT : GLAYPAINT_LEFT].w;
  const double y = outer->c[k].ry - sides[k == GLAYPAINT_TL || k == GLAYPAINT_TR ? GLAYPAINT_TOP : GLAYPAINT_BOTTOM].w;
  return corner_round(outer, k) && (more ? x > 0 || y > 0 : x <= 0 || y <= 0);
}

/**
 * Whether the dots or dashes of side `s` are part of the closed line along the border's curves. They are where the border's inner edge curves
 * at either end of the side; where neither radius there is more than the border is wide, the side is a line of its own, from corner to corner,
 * that the outer curve cuts (Chromium).
 */
static bool line_curved(const Side sides[4], const RRect * outer, int s) {
  if (outer->shaped) {
    return side_curved(outer, s);
  }
  return corner_side(sides, outer, s, true) || corner_side(sides, outer, (s + 1) & 3, true);
}

static bool side_visible(const Side * s) {
  return s->w > 0 && s->style != BS_NONE && s->style != BS_HIDDEN && s->rgba[3] > 0;
}

/**
 * How a run ends beside side `s`. CSS Backgrounds 3, "Corner Transitions": the corner is split by the line from its outer to its inner corner
 * where both sides have a width and a style, and that whether or not the other one shows (a transparent color: the classic border triangle).
 * A side with no width (one that is `hidden` or `none` has none) splits nothing: the run takes the corner, all of the curve of a round one.
 */
static WedgeEnd side_end(const Side * s) {
  return s->w <= 0 ? END_TAPER : s->style == BS_NONE || s->style == BS_HIDDEN ? END_SQUARE : END_MITER;
}

static bool side_merges(const Side sides[4], const RRect * outer, int ia, int ib) {
  const Side * a = &sides[ia], * b = &sides[ib];
  bool shaded = a->style >= BS_GROOVE;
  if (!side_visible(a) || !side_visible(b) || a->style != b->style || memcmp(a->rgba, b->rgba, sizeof a->rgba) != 0) {
    return false;
  }
  if (shaded) {
    /* The top and left are one tone and the bottom and right the other: only those pairs are alike. */
    bool tla = ia == GLAYPAINT_TOP || ia == GLAYPAINT_LEFT, tlb = ib == GLAYPAINT_TOP || ib == GLAYPAINT_LEFT;
    return tla == tlb;
  }
  if (a->style == BS_DOTTED || a->style == BS_DASHED) {
    bool curved = line_curved(sides, outer, ia);
    return curved == line_curved(sides, outer, ib) && (!curved || a->w == b->w);
  }
  return a->style == BS_SOLID || a->style == BS_DOUBLE;
}

/** Stroke `path` (which is then destroyed) as a line of dots or dashes `width` wide: dots are zero length dashes under round caps. */
static GLAYPAINT_Result stroke_dashed(Ctx * c, Aff map, GSHGEOM_Path * path, double width, bool dotted, GLAYPAINT_DashPlan plan,
    const double rgba[4]) {
  const GSHSCENE_Resource * centerline = NULL, * style_res = NULL;
  GSHSCENE_Stroke_Style style;
  GSHSCENE_Paint paint;
  GSHGEOM_Map m = aff_to_map(map);
  double dashes[2];
  GSHSCENE_Result s;
  GLAYPAINT_Result r;
  gshscene_stroke_style_init(&style);
  style.width = width;
  style.cap = dotted ? GSHSCENE_STROKE_CAP_ROUND : GSHSCENE_STROKE_CAP_BUTT;
  style.degenerate = GSHSCENE_STROKE_DEGENERATE_DRAW;
  if (!plan.solid) {
    dashes[0] = plan.dash;
    dashes[1] = plan.gap;
    style.dash_count = plan.each ? plan.count : 2;
    style.dashes = plan.each ? plan.each : dashes;
    style.dash_offset = plan.offset;
  }
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_SOLID;
  memcpy(paint.rgba, rgba, sizeof paint.rgba);
  glaypaint__label_paint(c->painter, paint.rgba, &paint.space);
  s = gshscene_store_intern_path(c->store, path, &centerline);
  gshgeom_path_destroy(path);
  if (s != GSHSCENE_OK) {
    return from_scene(s);
  }
  if ((s = gshscene_store_intern_stroke_style(c->store, &style, &style_res)) != GSHSCENE_OK) {
    gshscene_resource_release(centerline);
    return from_scene(s);
  }
  if ((r = count_item(c)) != GLAYPAINT_OK) {
    gshscene_resource_release(centerline);
    gshscene_resource_release(style_res);
    return r;
  }
  s = gshscene_list_stroke(c->list, centerline, style_res, &m, &paint, 0, 0.0);
  gshscene_resource_release(centerline);
  gshscene_resource_release(style_res);
  return from_scene(s);
}

/** The square dots of a thin dotted line along `x0, y0` by `length` (horizontal or not): each on whole pixels, as Chromium sets them. */
static GLAYPAINT_Result stroke_squares(Ctx * c, Aff map, double x0, double y0, double length, bool horizontal, double w,
    const double rgba[4]) {
  GSHGEOM_Path * path = NULL;
  double at, size;
  GLAYPAINT_Result r;
  if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
    return r;
  }
  for (size_t k = 0; glaypaint__dash_square_dot(w, length, k, &at, &size); k++) {
    GSHGEOM_Result g = gshgeom_path_add_rect(path, horizontal ? x0 + at : x0, horizontal ? y0 : y0 + at, horizontal ? size : w,
        horizontal ? w : size, 0, 0);
    if (g != GSHGEOM_OK) {
      gshgeom_path_destroy(path);
      return from_geom(g); /* a line longer than the path's limit holds dots for */
    }
  }
  return fill_path(c, path, GSHGEOM_FILL_NONZERO, rgba, map);
}

/** The dots or dashes of one straight side, as closed shapes added to `path` (the area a border paints, when it is a clip). */
static GLAYPAINT_Result add_side_shapes(GSHGEOM_Path * path, const RRect * outer, const Side sides[4], int s) {
  double w = sides[s].w, x = outer->r.x, y = outer->r.y, len;
  bool horizontal = s == GLAYPAINT_TOP || s == GLAYPAINT_BOTTOM, dotted = sides[s].style == BS_DOTTED;
  GLAYPAINT_DashPlan plan;
  double band_x, band_y, period;
  len = horizontal ? outer->r.w : outer->r.h;
  band_x = horizontal ? x : s == GLAYPAINT_LEFT ? x : x + outer->r.w - w;
  band_y = horizontal ? (s == GLAYPAINT_TOP ? y : y + outer->r.h - w) : y;
  if (w <= 0 || len <= 0) {
    return GLAYPAINT_OK;
  }
  plan = glaypaint__dash_plan(dotted, w, dotted && !glaypaint__dash_square(dotted, w) ? len - w : len, false);
  if (plan.solid) {
    /* (Round dots that touch are a line with round ends, a width shorter than the side.) */
    const double r = dotted && !glaypaint__dash_square(dotted, w) ? w / 2 : 0;
    const GSHGEOM_Corner end[4] = {{r, r}, {r, r}, {r, r}, {r, r}};
    return from_geom(gshgeom_path_add_rounded_rect(path, band_x, band_y, horizontal ? len : w, horizontal ? w : len, end, 0, 0));
  }
  period = plan.dash + plan.gap;
  if (dotted && !plan.square) {
    for (double k = 0; k == 0 || k * period <= len - w + 1.0e-9; k++) {
      double at = k * period + w / 2;
      GSHGEOM_Result g = gshgeom_path_add_ellipse(path, horizontal ? x + at : band_x + w / 2, horizontal ? band_y + w / 2 : y + at,
          w / 2, w / 2, 0, 0);
      if (g != GSHGEOM_OK) {
        return from_geom(g);
      }
    }
    return GLAYPAINT_OK;
  }
  for (size_t k = 0;; k++) {
    double at = (double)k * period, size = plan.dash;
    if (plan.square ? !glaypaint__dash_square_dot(w, len, k, &at, &size) : at > len - plan.dash + 1.0e-9) {
      break;
    }
    GSHGEOM_Result g = gshgeom_path_add_rect(path, horizontal ? x + at : band_x, horizontal ? band_y : y + at,
        horizontal ? size : w, horizontal ? w : size, 0, 0);
    if (g != GSHGEOM_OK) {
      return from_geom(g);
    }
  }
  return GLAYPAINT_OK;
}

/**
 * A closed line round a box: its four straight parts and its four corners by turns, from the end of the top left corner clockwise. Chromium
 * lays dots and dashes out along its curves as if they were chords (PROBES.md section 10), so each part has the length measured so and its own.
 */
typedef struct ClosedLine {
  double measured[8];
  double length[8];
  double total; ///< Of `measured`.
} ClosedLine;

static ClosedLine closed_line(const RRect * mid) {
  ClosedLine line;
  line.total = 0;
  for (int s = 0; s < 4; s++) {
    int next = (s + 1) & 3;
    bool horizontal = s == GLAYPAINT_TOP || s == GLAYPAINT_BOTTOM;
    double straight = horizontal ? mid->r.w : mid->r.h;
    for (int k = 0; k < 2; k++) {
      int corner = k == 0 ? s : next;
      straight -= corner_round(mid, corner) ? horizontal ? mid->c[corner].rx : mid->c[corner].ry : 0;
    }
    line.measured[2 * s] = line.length[2 * s] = dmax(0, straight);
    line.measured[2 * s + 1] = corner_round(mid, next) ? glaypaint__dash_corner_length(mid->c[next].rx, mid->c[next].ry, 0.5) : 0;
    line.length[2 * s + 1] = corner_round(mid, next) ? glaypaint__dash_corner_length(mid->c[next].rx, mid->c[next].ry, 1.0 / 1024) : 0;
    line.total += line.measured[2 * s] + line.measured[2 * s + 1];
  }
  return line;
}

/** Where along the line itself the measured position `at` is. */
static double closed_line_at(const ClosedLine * line, double at) {
  double out = 0;
  for (int k = 0; k < 8; k++) {
    if (at < line->measured[k]) {
      return out + at * (line->length[k] / line->measured[k]);
    }
    at -= line->measured[k];
    out += line->length[k];
  }
  return out;
}

/** How much of the last dash of a closed line is before the line's start at the least, in device pixels: enough for a join with the first. */
#define CLOSED_LINE_JOIN (1.0 / 1024)

/** Stroke the closed line `mid` with `plan` laid out along its measured length: every dash and gap has a length of its own. */
static GLAYPAINT_Result stroke_closed_line(Ctx * c, Aff map, const RRect * mid, const ClosedLine * line, double width, bool dotted,
    GLAYPAINT_DashPlan plan, const double rgba[4]) {
  GSHGEOM_Path * path = NULL;
  double * each = NULL;
  double period = plan.dash + plan.gap;
  const GLAYPAINT_Allocator * al = &c->painter->allocator;
  GLAYPAINT_Result r;
  if (!plan.solid && line->total / period < GSHSCENE_STROKE_DASHES_MAX / 2 - 2) { /* past the scene's limit: the plain pattern */
    size_t room = (size_t)(line->total / period) + 2;
    if (!(each = al->malloc_fn(al->ctx, room * 2 * sizeof *each))) {
      return GLAYPAINT_ERR_OOM;
    }
    for (size_t k = 0; k < room && (double)k * period <= line->total; k++) {
      double start = closed_line_at(line, (double)k * period), end = closed_line_at(line, (double)k * period + plan.dash);
      double next = closed_line_at(line, (double)(k + 1) * period);
      if (k > 0 && plan.dash > 0 && !plan.square && (double)(k + 1) * period > line->total) {
        /* The last dash begins at the end of the line or is cut there: it is one with the first, joined over the start (Chromium). */
        plan.offset = dmax(end - start, CLOSED_LINE_JOIN);
        each[plan.count - 1] -= plan.offset - (end - start);
        each[0] += plan.offset;
        break;
      }
      each[plan.count++] = end - start;
      each[plan.count++] = (double)(k + 1) * period <= line->total ? next - end : line->total; /* past the end of the line: no dash follows */
    }
    plan.each = each;
  }
  if ((r = path_new(c, &path)) == GLAYPAINT_OK) {
    if ((r = path_add_rrect(path, mid)) != GLAYPAINT_OK) {
      gshgeom_path_destroy(path);
    }
    else {
      r = stroke_dashed(c, map, path, width, dotted, plan, rgba);
    }
  }
  if (each) {
    al->free_fn(al->ctx, each);
  }
  return r;
}

/** How many times a side's width its line is stroked wide where the border's own area cuts the line (Chromium). */
#define CUT_STROKE 2.2

/** How far inside the border's edge the closed line of its dots or dashes is: half the side's width, in whole pixels. */
static double line_inset(double w) {
  return gmath_floor(w / 2);
}

/** Clip to the band between `outer` and the inner edge of a border with these sides. */
static GLAYPAINT_Result clip_push_band(Ctx * c, Aff map, const RRect * outer, const Side sides[4]) {
  double w[4];
  RRect inner;
  GSHGEOM_Path * band = NULL;
  const GSHSCENE_Resource * res = NULL;
  GSHGEOM_Map m = aff_to_map(map);
  GSHGEOM_Fill_Rule rule;
  GSHSCENE_Result s;
  GLAYPAINT_Result r;
  for (int k = 0; k < 4; k++) {
    w[k] = sides[k].w;
  }
  inner = rrect_inset(outer, w);
  if ((r = path_new(c, &band)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = path_add_band(band, outer, &inner, &rule)) != GLAYPAINT_OK) {
    gshgeom_path_destroy(band);
    return r;
  }
  s = gshscene_store_intern_path(c->store, band, &res);
  gshgeom_path_destroy(band);
  if (s != GSHSCENE_OK) {
    return from_scene(s);
  }
  if ((r = count_item(c)) != GLAYPAINT_OK) {
    gshscene_resource_release(res);
    return r;
  }
  s = gshscene_list_clip_push(c->list, res, &m, rule, 0, 0.0);
  gshscene_resource_release(res);
  return from_scene(s);
}

/**
 * The dots or dashes of `n` adjacent sides from `first` that are alike. Along a radius the border is one closed line down the
 * middle of every side, laid out as a whole in the first side's width (the pattern runs on round the corners, whatever the colors of
 * the other sides are); a side between two square corners is its own line, from corner to corner (dots from the middle of the first dot to the middle
 * of the last), and the lines overlap at the corners where two sides meet, as both pinned browsers draw them.
 */
static GLAYPAINT_Result run_stroke(Ctx * c, Aff map, const RRect * outer, const Side sides[4], int first, int n) {
  bool dotted = sides[first].style == BS_DOTTED;
  /* A translucent border is one layer, composited once (Chromium opens a layer for it), so what its sides overlap shows once. */
  bool once = c->border_once || sides[first].rgba[3] < 1;
  GLAYPAINT_Result r;
  bool cut = false; /* a side that is a line of its own ends at a round corner */
  bool uneven = false; /* a side of another width, an odd one, or a corner that is square or whose inner edge is: the line is not down the middle of a smooth band */
  for (int k = 0; k < 4; k++) {
    uneven = uneven || sides[k].w != sides[first].w || line_inset(sides[k].w) != sides[k].w / 2 || !corner_round(outer, k) || corner_side(sides, outer, k, false);
  }
  for (int k = 0; k < n && !outer->shaped; k++) {
    cut = cut || (side_curved(outer, (first + k) & 3) && !line_curved(sides, outer, (first + k) & 3));
  }
  if (((outer->shaped && !dotted) || (uneven && !outer->shaped && line_curved(sides, outer, first)) || cut) && !c->ring_clipped) {
    /* Along a shaped corner, and where the line is not down the middle of the band, Chromium strokes the line wider than the border and cuts
       the stroke to the border's own area, so a dash that turns a corner is cut by the outer and the inner contours. */
    if ((r = clip_push_band(c, map, outer, sides)) != GLAYPAINT_OK) {
      return r;
    }
    c->ring_clipped = true;
    r = run_stroke(c, map, outer, sides, first, n);
    c->ring_clipped = false;
    {
      GLAYPAINT_Result q = clip_pop(c);
      return r != GLAYPAINT_OK ? r : q;
    }
  }
  if (outer->shaped ? rrect_is_round(outer) : line_curved(sides, outer, first)) {
    double w = sides[first].w, ins[4];
    RRect mid;
    GSHGEOM_Path * path = NULL;
    GLAYPAINT_DashPlan plan;
    double length;
    for (int k = 0; k < 4; k++) {
      ins[k] = outer->shaped ? w / 2 : line_inset(sides[k].w);
    }
    mid = rrect_inset(outer, ins);
    if (!outer->shaped) {
      ClosedLine line = closed_line(&mid);
      plan = glaypaint__dash_plan(dotted, w, gmath_floor(line.total + 1.0e-9), true);
      return stroke_closed_line(c, map, &mid, &line, c->ring_clipped && !(dotted && !plan.square) ? CUT_STROKE * w : w, dotted && !plan.square, plan,
          sides[first].rgba);
    }
    if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
      return r;
    }
    if ((r = path_add_rrect(path, &mid)) != GLAYPAINT_OK) {
      gshgeom_path_destroy(path);
      return r;
    }
    {
      GSHGEOM_Measured * measured = NULL;
      GSHGEOM_Result g = gshgeom_measured_create(NULL, NULL, path, 0, &measured);
      if (g != GSHGEOM_OK) {
        gshgeom_path_destroy(path);
        return from_geom(g);
      }
      length = gshgeom_measured_length(measured);
      gshgeom_measured_destroy(measured);
    }
    plan = glaypaint__dash_plan(dotted, w, length, true);
    if (!dotted && !plan.solid) {
      /* Fitted to the pinned Chromium on the shaped corners (PROBES.md section 10): a shaped contour's dashes start with a gap, each
         dash is half a pixel longer than the straight side's and its gap as much shorter, and the stroke is CUT_STROKE wide, which
         the ring clip trims. */
      plan.offset = plan.dash;
      plan.dash += 0.5;
      plan.gap -= 0.5;
    }
    return stroke_dashed(c, map, path, c->ring_clipped && !dotted ? CUT_STROKE * w : w, dotted && !plan.square, plan, sides[first].rgba);
  }
  if (once) {
    /* As an area the dots and dashes are one shape, whatever they overlap at the corners: painted once, they do not darken a
     * translucent color there. */
    GSHGEOM_Path * all = NULL;
    if ((r = path_new(c, &all)) != GLAYPAINT_OK) {
      return r;
    }
    for (int k = 0; k < n; k++) {
      if ((r = add_side_shapes(all, outer, sides, (first + k) & 3)) != GLAYPAINT_OK) {
        gshgeom_path_destroy(all);
        return r;
      }
    }
    return fill_path(c, all, GSHGEOM_FILL_NONZERO, sides[first].rgba, map);
  }
  for (int k = 0; k < n; k++) {
    int s = (first + k) & 3;
    double w = sides[s].w, x0 = outer->r.x, y0 = outer->r.y, x1 = outer->r.x + outer->r.w, y1 = outer->r.y + outer->r.h, length;
    bool horizontal = s == GLAYPAINT_TOP || s == GLAYPAINT_BOTTOM;
    GSHGEOM_Path * path = NULL;
    GSHGEOM_Point a, b;
    if (horizontal) {
      y0 = y1 = s == GLAYPAINT_TOP ? outer->r.y + w / 2 : outer->r.y + outer->r.h - w / 2;
      x0 += dotted ? w / 2 : 0;
      x1 -= dotted ? w / 2 : 0;
      length = x1 - x0;
    }
    else {
      x0 = x1 = s == GLAYPAINT_LEFT ? outer->r.x + w / 2 : outer->r.x + outer->r.w - w / 2;
      y0 += dotted ? w / 2 : 0;
      y1 -= dotted ? w / 2 : 0;
      length = y1 - y0;
    }
    if (w <= 0 || length + (dotted ? w : 0) <= 0) {
      continue;
    }
    if (length < 0) { /* a side shorter than a dot has the whole dot, from its start */
      *(horizontal ? &x1 : &y1) = horizontal ? x0 : y0;
      length = 0;
    }
    if (glaypaint__dash_square(dotted, w)) {
      GLAYPAINT_DashPlan plan = glaypaint__dash_plan(true, w, horizontal ? outer->r.w : outer->r.h, false);
      if (plan.square) {
        r = stroke_squares(c, map, horizontal ? outer->r.x : s == GLAYPAINT_LEFT ? outer->r.x : outer->r.x + outer->r.w - w,
            horizontal ? (s == GLAYPAINT_TOP ? outer->r.y : outer->r.y + outer->r.h - w) : outer->r.y,
            horizontal ? outer->r.w : outer->r.h, horizontal, w, sides[s].rgba);
        if (r != GLAYPAINT_OK) {
          return r;
        }
        continue;
      }
    }
    a.x = x0; a.y = y0; a.z = 0;
    b.x = x1; b.y = y1; b.z = 0;
    if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
      return r;
    }
    if (gshgeom_path_move_to(path, a) != GSHGEOM_OK || gshgeom_path_line_to(path, b) != GSHGEOM_OK) {
      gshgeom_path_destroy(path);
      return GLAYPAINT_ERR_INTERNAL;
    }
    if ((r = stroke_dashed(c, map, path, w, dotted, glaypaint__dash_plan(dotted, w, length, false), sides[s].rgba)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

/** `poly` (n points) cut to the half-plane where coordinate `axis` is at least `v` (`keep_ge`) or at most `v`; the points kept, at most n + 1. */
static int poly_halfplane(double poly[][2], int n, int axis, double v, bool keep_ge, double out[][2]) {
  int count = 0;
  for (int i = 0; i < n; i++) {
    const double * a = poly[i], * b = poly[(i + 1) % n];
    bool ain = keep_ge ? a[axis] >= v : a[axis] <= v, bin = keep_ge ? b[axis] >= v : b[axis] <= v;
    if (ain) {
      out[count][0] = a[0];
      out[count][1] = a[1];
      count++;
    }
    if (ain != bin) {
      double t = (v - a[axis]) / (b[axis] - a[axis]);
      out[count][0] = a[0] + t * (b[0] - a[0]);
      out[count][1] = a[1] + t * (b[1] - a[1]);
      count++;
    }
  }
  return count;
}

/** Add the polygon `pts` to `path` as one closed contour. Fewer than three points add nothing. */
static GLAYPAINT_Result add_polygon(GSHGEOM_Path * path, double pts[][2], int n) {
  GSHGEOM_Result g = GSHGEOM_OK;
  if (n < 3) {
    return GLAYPAINT_OK;
  }
  for (int i = 0; i < n && g == GSHGEOM_OK; i++) {
    GSHGEOM_Point q = {pts[i][0], pts[i][1], 0};
    g = i == 0 ? gshgeom_path_move_to(path, q) : gshgeom_path_line_to(path, q);
  }
  return from_geom(g == GSHGEOM_OK ? gshgeom_path_close(path) : g);
}

/** Add to `path` the part of side `s`'s wedge that lies in each of the stretches `partial` draws of it (a closed polygon each). */
static GLAYPAINT_Result add_side_stretches(GSHGEOM_Path * path, const WedgeBox * box, int s, WedgeEnd start, WedgeEnd end,
    const GLAYPAINT_Partial * partial) {
  double wedge[12][2];
  int n = run_points(box, s, 1, start, end, wedge);
  bool horizontal = s == GLAYPAINT_TOP || s == GLAYPAINT_BOTTOM;
  int axis = horizontal ? 0 : 1;
  double from = horizontal ? box->o.x : box->o.y;
  size_t spans = partial->limited[s] ? partial->n[s] : 1;
  for (size_t k = 0; k < spans; k++) {
    double a[26][2], b[26][2];
    int na = n;
    GLAYPAINT_Result r;
    memcpy(a, wedge, (size_t)n * sizeof a[0]);
    if (partial->limited[s]) {
      int nb = poly_halfplane(a, na, axis, from + partial->span[s][2 * k], true, b);
      na = poly_halfplane(b, nb, axis, from + partial->span[s][2 * k + 1], false, a);
    }
    if ((r = add_polygon(path, a, na)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

/** Whether the lines of a style leave parts of the border's area unpainted. */
static bool style_has_gaps(BorderStyle style) {
  return style == BS_DOUBLE || style == BS_DOTTED || style == BS_DASHED;
}

/** Whether a side of a style is drawn as two lines or bands, one inside the other. */
static bool style_is_banded(BorderStyle style) {
  return style == BS_DOUBLE || style == BS_GROOVE || style == BS_RIDGE;
}

/** The place of a style in the order the sides of a border are drawn in: one with gaps first, a solid one last. */
static int style_rank(BorderStyle style) {
  return style_has_gaps(style) ? 0 : style == BS_SOLID ? 2 : 1;
}

/** The runs of alike sides a border is drawn as, and what their order is decided from. */
typedef struct BorderRuns {
  const Side * sides;     ///< The four sides, their alpha relative to the group they are drawn in (see draw_border_runs).
  const double * alpha;   ///< The alpha of each side's own color.
  const RRect * outer;
  WedgeBox box;
  int run[4];             ///< The run each side is in, by its first side; -1 for one that is not drawn.
  bool by_run;            ///< Two runs of two sides whose corners are exact in either order: the second is drawn over the first at both.
} BorderRuns;

/**
 * Whether side `a` is drawn under its neighbor `b` (both visible, in runs of their own). The order is the pinned Chromium's (PROBES.md section
 * 5): the more transparent first, then by style_rank(), then the top and bottom before the left and right.
 */
static bool side_under(const BorderRuns * p, int a, int b) {
  int ra = style_rank(p->sides[a].style), rb = style_rank(p->sides[b].style);
  if (p->alpha[a] != p->alpha[b]) {
    return p->alpha[a] < p->alpha[b];
  }
  if (ra != rb) {
    return ra < rb;
  }
  if (p->by_run) {
    return p->run[a] < p->run[b];
  }
  return a == GLAYPAINT_TOP || a == GLAYPAINT_BOTTOM;
}

/** Whether a side drawn in stretches (or whole) draws all of its half of the corner it has at its left or upper end (`near`) or the other. */
static bool stretch_reaches(const Ctx * c, const BorderRuns * p, int s, bool near) {
  const GLAYPAINT_Partial * partial = c->partial;
  bool horizontal = s == GLAYPAINT_TOP || s == GLAYPAINT_BOTTOM;
  const Rect * o = &p->box.o, * in = &p->box.in;
  double len = horizontal ? o->w : o->h;
  double lo = near ? 0 : horizontal ? in->x + in->w - o->x : in->y + in->h - o->y, hi = !near ? len : horizontal ? in->x - o->x : in->y - o->y;
  if (!partial || !partial->limited[s]) {
    return true;
  }
  for (size_t k = 0; k < partial->n[s]; k++) {
    if (partial->span[s][2 * k] <= lo && partial->span[s][2 * k + 1] >= hi) {
      return true;
    }
  }
  return false;
}

/**
 * How the end of a run at side `s` is cut beside `neighbor`. Two halves of a corner that are each cut along the diagonal let what is behind the
 * border through in the pixels the diagonal crosses: half of one, then half of the other over it, is three quarters. So where the neighbor
 * is drawn later and covers its half without a gap, and `s` has no round corner, `s` is not cut there but drawn under it (PROBES.md section 5).
 * A side of two bands is cut all the same when any corner of the border is round.
 * Two sides of alike dots or dashes that are not one run (see side_merges) both run to a square corner between them, as they do in a square border,
 * and one that is a line of its own runs to any corner, while the closed line beside it is cut along the diagonal.
 */
static WedgeEnd run_end(const Ctx * c, const BorderRuns * p, int s, int neighbor) {
  WedgeEnd end = side_end(&p->sides[neighbor]);
  const Side * side = &p->sides[s], * next = &p->sides[neighbor];
  if ((side->style == BS_DOTTED || side->style == BS_DASHED) && side_visible(next) && next->style == side->style &&
      memcmp(next->rgba, side->rgba, sizeof side->rgba) == 0 &&
      (!line_curved(p->sides, p->outer, s) ||
          (line_curved(p->sides, p->outer, neighbor) && !corner_round(p->outer, neighbor == ((s + 1) & 3) ? neighbor : s)))) {
    return END_SQUARE;
  }
  if (end == END_MITER && side_visible(&p->sides[neighbor]) && !style_has_gaps(p->sides[neighbor].style) && !corner_round(p->outer, s) &&
      !corner_round(p->outer, (s + 1) & 3) && !(rrect_is_round(p->outer) && style_is_banded(p->sides[s].style)) && side_under(p, s, neighbor) &&
      stretch_reaches(c, p, neighbor, s == GLAYPAINT_TOP || s == GLAYPAINT_LEFT)) {
    return END_SQUARE;
  }
  return end;
}

/** Which part of a run is drawn: all of it, or the part above (or below) the middle of the box, which `y` bounds. */
typedef struct RunPart {
  bool cut;
  bool keep_below;
  double y;
} RunPart;

/** Draw the run of `n` alike sides from `first`: the whole border's rings or lines in its style, clipped to the run's wedge. */
static GLAYPAINT_Result draw_run(Ctx * c, Aff map, const BorderRuns * p, int first, int n, RunPart part) {
  GSHGEOM_Path * clip = NULL;
  WedgeEnd start = n == 4 ? END_MITER : run_end(c, p, first, (first + 3) & 3);
  WedgeEnd end = n == 4 ? END_MITER : run_end(c, p, (first + n - 1) & 3, (first + n) & 3);
  GLAYPAINT_Result r;
  if ((r = path_new(c, &clip)) != GLAYPAINT_OK) {
    return r;
  }
  if (c->partial) {
    /* The union of the wedges of the run's sides, each cut to its stretches, as one path: two that meet at a corner leave no seam. */
    for (int k = 0; k < n && r == GLAYPAINT_OK; k++) {
      r = add_side_stretches(clip, &p->box, (first + k) & 3, k == 0 ? start : END_MITER, k == n - 1 ? end : END_MITER, c->partial);
    }
  }
  else {
    double pts[12][2], half[26][2];
    int count = run_points(&p->box, first, n, start, end, pts);
    if (part.cut) {
      count = poly_halfplane(pts, count, 1, part.y, part.keep_below, half);
    }
    r = add_polygon(clip, part.cut ? half : pts, count);
  }
  if (r != GLAYPAINT_OK) {
    gshgeom_path_destroy(clip);
    return r;
  }
  if ((r = clip_push_path(c, clip, map)) != GLAYPAINT_OK) {
    return r;
  }
  if (p->sides[first].style == BS_DOTTED || p->sides[first].style == BS_DASHED) {
    r = run_stroke(c, map, p->outer, p->sides, first, n);
  }
  else {
    r = side_ring(c, map, p->outer, p->sides, first);
  }
  return r != GLAYPAINT_OK ? r : clip_pop(c);
}

/** Draw the runs of one opacity (`alpha`) and one style_rank(), in side_under()'s order. */
static GLAYPAINT_Result draw_run_level(Ctx * c, Aff map, const BorderRuns * p, double alpha, int rank) {
  static const RunPart whole = {false, false, 0};
  int first[4], length[4], count = 0;
  GLAYPAINT_Result r;
  for (int s = 0; s < 4; s++) {
    if (p->run[s] == s && p->alpha[s] == alpha && style_rank(p->sides[s].style) == rank) {
      first[count] = s;
      length[count] = 0;
      for (int k = 0; k < 4; k++) {
        length[count] += p->run[k] == s;
      }
      count++;
    }
  }
  if (count == 2 && length[0] == 2 && length[1] == 2 && !p->by_run && !c->partial) {
    /* Two runs of two sides, each of which is drawn over the other at one corner: the run with the left side stops half way down that side,
       and the rest of the side is drawn last. In device space the line is a row of whole pixels and cuts nothing in two; under a transform
       the two parts overlap by a pixel, since a shared edge would show. */
    int left = p->run[GLAYPAINT_LEFT] == first[0] ? 0 : 1;
    bool top = p->run[GLAYPAINT_TOP] == first[left];
    bool device = map.a == 1 && map.d == 1 && map.b == 0 && map.c == 0 && map.f == gmath_floor(map.f);
    double y = gmath_floor(p->box.in.y + p->box.in.h / 2), lap = device ? 0 : dmin(1.0, p->box.in.h / 4);
    RunPart early = {true, !top, top ? y + lap : y - lap}, late = {true, top, top ? y - lap : y + lap};
    if ((r = draw_run(c, map, p, first[left], 2, early)) != GLAYPAINT_OK || (r = draw_run(c, map, p, first[1 - left], 2, whole)) != GLAYPAINT_OK) {
      return r;
    }
    return draw_run(c, map, p, first[left], 2, late);
  }
  /* The runs of horizontal sides alone, then those with sides of both kinds, then those of vertical sides alone. */
  for (int pass = 0; pass < 3; pass++) {
    for (int k = 0; k < count; k++) {
      bool horizontal = p->run[GLAYPAINT_TOP] == first[k] || p->run[GLAYPAINT_BOTTOM] == first[k];
      bool vertical = p->run[GLAYPAINT_LEFT] == first[k] || p->run[GLAYPAINT_RIGHT] == first[k];
      if (pass != (horizontal && vertical ? 1 : vertical ? 2 : 0)) {
        continue;
      }
      if ((r = draw_run(c, map, p, first[k], length[k], whole)) != GLAYPAINT_OK) {
        return r;
      }
    }
  }
  return GLAYPAINT_OK;
}

/**
 * A border drawn in runs of alike sides, each clipped to its wedge. Sides that meet in a translucent color are drawn opaque relative to one
 * another inside nested isolated groups, one for each alpha: where one side is drawn over half of a pixel of another, the pixel is then the
 * mean of the two colors, as it is of two opaque ones, and what is under both does not show through.
 */
static GLAYPAINT_Result draw_border_runs(Ctx * c, Aff map, const RRect * outer, const Side given[4]) {
  Side sides[4];
  double w[4], alpha[4], level[4];
  BorderRuns p;
  int levels = 0, runs = 0, pushed = 0, end = 0;
  bool meets = false, square = true, layered = false; /* layered: a side draws one of its bands over the other, see side_ring() */
  GLAYPAINT_Result r;
  memset(&p, 0, sizeof p);
  for (int k = 0; k < 4; k++) {
    sides[k] = given[k];
    w[k] = given[k].w;
    alpha[k] = given[k].rgba[3];
    p.run[k] = -1;
    p.box.rx[k] = corner_round(outer, k) ? outer->c[k].rx : 0;
    p.box.ry[k] = corner_round(outer, k) ? outer->c[k].ry : 0;
    square = square && !corner_round(outer, k);
  }
  p.sides = sides;
  p.alpha = alpha;
  p.outer = outer;
  p.box.o = outer->r;
  p.box.in = rrect_inset(outer, w).r;
  /* A side starts a run when the one before it is not alike; four alike are one run from the top. */
  while (end < 4 && side_merges(sides, outer, (end + 3) & 3, end)) {
    end++;
  }
  for (int k = 0, s = end & 3; k < 4; k++, s = (s + 1) & 3) {
    if (side_visible(&sides[s])) {
      p.run[s] = k > 0 && side_merges(sides, outer, (s + 3) & 3, s) ? p.run[(s + 3) & 3] : s;
      runs += p.run[s] == s;
    }
  }
  for (int k = 0; k < 4; k++) {
    int next = (k + 1) & 3;
    meets = meets || (p.run[k] >= 0 && p.run[next] >= 0 && p.run[k] != p.run[next]);
    square = square && !(p.run[k] >= 0 && style_has_gaps(sides[k].style));
    layered = layered || (p.run[k] >= 0 && rrect_is_round(outer) && (sides[k].style == BS_GROOVE || sides[k].style == BS_RIDGE));
  }
  p.by_run = square && runs == 2 && !c->partial && p.run[0] >= 0 && p.run[1] >= 0 && p.run[2] >= 0 && p.run[3] >= 0 && p.run[0] != p.run[2] &&
      p.run[1] != p.run[3];
  /* The alphas, from the greatest. */
  for (int k = 0; k < 4; k++) {
    int at = 0;
    if (p.run[k] < 0) {
      continue;
    }
    while (at < levels && level[at] > alpha[k]) {
      at++;
    }
    if (at == levels || level[at] != alpha[k]) {
      memmove(&level[at + 1], &level[at], (size_t)(levels - at) * sizeof level[0]);
      level[at] = alpha[k];
      levels++;
    }
  }
  if (meets || layered) {
    for (int k = 0; k < levels; k++) {
      double ratio = level[k] / (k > 0 ? level[k - 1] : 1.0);
      if (ratio < 1) {
        GLAYPAINT_GroupEffect group;
        memset(&group, 0, sizeof group);
        group.opacity = ratio;
        group.blend = GSHSCENE_COMPOSITE_SRC_OVER;
        if ((r = count_item(c)) != GLAYPAINT_OK || (r = glaypaint__group_push(c->list, &group)) != GLAYPAINT_OK) {
          return r;
        }
        pushed++;
      }
    }
    for (int k = 0; k < 4; k++) {
      sides[k].rgba[3] = p.run[k] >= 0 ? 1.0 : sides[k].rgba[3];
    }
  }
  for (int k = levels - 1; k >= 0; k--) {
    for (int rank = 0; rank < 3; rank++) {
      if ((r = draw_run_level(c, map, &p, level[k], rank)) != GLAYPAINT_OK) {
        return r;
      }
    }
    if (pushed > 0 && level[k] / (k > 0 ? level[k - 1] : 1.0) < 1) {
      if ((r = glaypaint__group_pop(c->list)) != GLAYPAINT_OK) {
        return r;
      }
      pushed--;
    }
  }
  return GLAYPAINT_OK;
}

/** A border (or an outline, as one uniform border) around `outer`, each side in its own style, width and color. */
static GLAYPAINT_Result draw_border(Ctx * c, Aff map, const RRect * outer, const Side given[4]) {
  Side sides[4];
  bool any = false, plain = true;
  for (int k = 0; k < 4; k++) {
    sides[k] = given[k];
    sides[k].style = drawn_style(sides[k].style, sides[k].w); /* before the sides are compared: a thin one is alike with a solid one */
    any = any || side_visible(&sides[k]);
  }
  if (!any) {
    return GLAYPAINT_OK;
  }
  if (c->partial) {
    return draw_border_runs(c, map, outer, sides);
  }
  /* Four sides alike in style and color are one ring (or two): cutting them at the corners would leave a seam. */
  for (int k = 0; k < 4; k++) {
    plain = plain && side_visible(&sides[k]) && (sides[k].style == BS_SOLID || sides[k].style == BS_DOUBLE) &&
        sides[k].style == sides[0].style && memcmp(sides[k].rgba, sides[0].rgba, sizeof sides[0].rgba) == 0;
  }
  if (plain) {
    return side_ring(c, map, outer, sides, 0);
  }
  /* Four sides alike in dots or dashes are one line, laid out without a cut at the corners. */
  if (side_merges(sides, outer, 0, 1) && side_merges(sides, outer, 1, 2) && side_merges(sides, outer, 2, 3) && side_merges(sides, outer, 3, 0) &&
      (sides[0].style == BS_DOTTED || sides[0].style == BS_DASHED)) {
    return run_stroke(c, map, outer, sides, 0, 4);
  }
  return draw_border_runs(c, map, outer, sides);
}

/**
 * A rule: `rect` (device px, its edges whole) filled along its length in a border style, as a border side as thick as the rectangle is. It is what
 * a gap decoration and a column rule draw; what laid the rectangle out is no matter to it.
 */
static GLAYPAINT_Result draw_rule(Ctx * c, Aff map, Rect rect, bool horizontal, BorderStyle style, const double rgba[4]) {
  const int s = horizontal ? GLAYPAINT_TOP : GLAYPAINT_LEFT;
  RRect outer;
  Side sides[4];
  memset(&outer, 0, sizeof outer);
  memset(sides, 0, sizeof sides);
  /* As in the collapsed borders of a table, whose sides belong to no one box either: inset is drawn as ridge, outset as groove. */
  style = style == BS_INSET ? BS_RIDGE : style == BS_OUTSET ? BS_GROOVE : style;
  if (rect.w <= 0 || rect.h <= 0) {
    return GLAYPAINT_OK;
  }
  outer.r = rect;
  sides[s].w = horizontal ? rect.h : rect.w;
  sides[s].style = drawn_style(style, sides[s].w);
  memcpy(sides[s].rgba, rgba, sizeof sides[s].rgba);
  if (!side_visible(&sides[s])) {
    return GLAYPAINT_OK;
  }
  return style == BS_DOTTED || style == BS_DASHED ? run_stroke(c, map, &outer, sides, s, 1) : side_ring(c, map, &outer, sides, s);
}

static bool is_visible(Ctx * c, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->painter->props.visibility);
  return !glaypaint__is_keyword(v, "hidden") && !glaypaint__is_keyword(v, "collapse");
}

/** Whether `box` is an inline box. One in no other is not, whatever its style says: the box of a page and those of its margins have the
    initial `display`, which does not apply to them, and each page has its own. */
static bool is_inline(const GLAYPAINT_Painter * painter, const GLAY_Box * box) {
  const GMARK_CSS_Computed_Style * style = box && glay_box_parent(box) ? (const GMARK_CSS_Computed_Style *)glay_box_style(box) : NULL;
  return style && glaypaint__inline_flow(gmark_css_computed_root(style, painter->props.display));
}

/** Whether `box` is a footnote or in one, whose boxes are made anew by each layout of the pages. */
static bool is_footnote(const GLAYPAINT_Painter * painter, const GLAY_Box * box) {
  for (; box; box = glay_box_parent(box)) {
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
    if (style && !glay_box_anonymous(box) && glaypaint__is_keyword(gmark_css_computed_root(style, painter->props.float_), "footnote")) {
      return true;
    }
  }
  return false;
}

/** What tells the pieces of one box from those of another: the box, or for an inline box its element, since the parts of one that a block broke
    (CSS 2, 9.2.1.1) are boxes of their own and yet pieces of one box, with no border and no padding where it was broken. Each column's scroll
    marker is a box, though all of a container's are of one element (CSS Multi-column 2). What is in a footnote is told by its element too,
    so that a footnote that pages divide is one box for a page that is laid again. */
const void * glaypaint__piece_key(const GLAYPAINT_Painter * painter, const GLAY_Box * box, GLAY_Pseudo * pseudo) {
  const GLAY_Pseudo of = glay_box_pseudo(box);
  /* (An image of a pseudo-element's content has the pseudo-element's node and is no piece of its box.) */
  const bool alone = glay_box_anonymous(box) || of == GLAY_PSEUDO_COLUMN_SCROLL_MARKER || of == GLAY_PSEUDO_DETAILS_CONTENT_COLUMN_SCROLL_MARKER || glay_box_content_image(box) != 0;
  const void * node = alone || !(is_inline(painter, box) || is_footnote(painter, box)) ? NULL : glay_box_node(box);
  *pseudo = node ? of : GLAY_PSEUDO_NONE;
  return node ? node : box;
}

/** Whether the pieces of `a` and `b` are of one box. */
static bool same_box(const Ctx * c, const GLAY_Box * a, const GLAY_Box * b) {
  GLAY_Pseudo pa, pb;
  return a == b || (a && b && glaypaint__piece_key(c->painter, a, &pa) == glaypaint__piece_key(c->painter, b, &pb) && pa == pb);
}

/** The boxes with more than one DECORATIONS item (an inline box broken over lines): how many, and how many the walk has passed. */
static Piece * piece_find(Ctx * c, const GLAY_Box * box, size_t copy, bool insert) {
  GLAY_Pseudo pseudo;
  const void * of = glaypaint__piece_key(c->painter, box, &pseudo);
  size_t mask = c->piece_cap - 1, h = (size_t)((((uintptr_t)of >> 4) ^ copy ^ ((size_t)pseudo << 16)) * 11400714819323198485ull) & mask;
  for (size_t n = 0; n < c->piece_cap; n++, h = (h + 1) & mask) {
    if (c->pieces[h].of == of && c->pieces[h].pseudo == pseudo && c->pieces[h].copy == copy) {
      return &c->pieces[h];
    }
    if (!c->pieces[h].of) {
      if (insert) {
        c->pieces[h].of = of;
        c->pieces[h].pseudo = pseudo;
        c->pieces[h].copy = copy;
        return &c->pieces[h];
      }
      return NULL;
    }
  }
  return NULL;
}

/** The pieces of `box`, which is round something of the copy `copy`: those of that copy, or of the one place where the box is outside it. */
static const Piece * piece_round(Ctx * c, const GLAY_Box * box, size_t copy) {
  const Piece * p = piece_find(c, box, copy, false);
  return p || !copy ? p : piece_find(c, box, 0, false);
}

double glaypaint__piece_extent(const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, bool * forward) {
  GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  GMARK_CSS_Side start = gmark_css_flow_inline_side(&flow, false);
  bool horizontal = start == GMARK_CSS_SIDE_LEFT || start == GMARK_CSS_SIDE_RIGHT;
  double a = horizontal ? unit_px(it->rect.x) : unit_px(it->rect.y);
  double l = horizontal ? unit_px(it->rect.width) : unit_px(it->rect.height);
  if (forward) {
    *forward = start == GMARK_CSS_SIDE_LEFT || start == GMARK_CSS_SIDE_TOP;
  }
  return dmax(0, glaypaint__snap(a + l) - glaypaint__snap(a));
}

/**
 * What of the box `p` is before its first piece on `page`. A page's list may have pieces of pages 1 and 3 and none of page 2, where only
 * something else on page 1 comes as far as page 3, so the pieces are counted from the start of each page.
 */
static void piece_page(const Ctx * c, const Piece * p, size_t page, size_t * seen, double * before) {
  size_t count;
  double total;
  if (c->page_at != SIZE_MAX && !p->copy) {
    glaypaint__pages_pieces(c->painter->pages, page, p->of, p->pseudo, seen, &count, before, &total, NULL);
  }
}

/**
 * The list has the pieces of a line from left to right (top to bottom). Those of a box whose direction is the other way, which
 * reordering has split on a line, begin at the far end of it: each run on one line is turned round. A line's pieces are known by
 * their page and their extent across it.
 */
static void pieces_turn(Ctx * c, Piece * p) {
  size_t * link = &p->first;
  while (*link) {
    const size_t head = *link;
    const GLAY_PaintItem * a = glay_paint_list_item(c->plist, head - 1);
    const GMARK_CSS_Computed_Style * st = (const GMARK_CSS_Computed_Style *)glay_box_style(a->box);
    bool forward = true;
    if (st) {
      (void)glaypaint__piece_extent(a, st, &forward);
    }
    const GMARK_CSS_Flow flow = st ? gmark_css_computed_flow(st) : *glay_fragment_flow(a->fragment);
    const bool vertical = gmark_css_flow_axis(&flow, true) != GMARK_CSS_AXIS_HORIZONTAL;
    size_t turned = head, at = c->places[head - 1].next;
    c->places[head - 1].next = 0;
    while (!forward && at) {
      const GLAY_PaintItem * b = glay_paint_list_item(c->plist, at - 1);
      if (b->page != a->page || glay_unit_cmp(vertical ? b->rect.x : b->rect.y, vertical ? a->rect.x : a->rect.y) != 0 ||
          glay_unit_cmp(vertical ? b->rect.width : b->rect.height, vertical ? a->rect.width : a->rect.height) != 0) {
        break;
      }
      const size_t next = c->places[at - 1].next;
      c->places[at - 1].next = turned;
      turned = at;
      at = next;
    }
    *link = turned;
    c->places[head - 1].next = at;
    link = &c->places[head - 1].next;
  }
}

static GLAYPAINT_Result pieces_make(Ctx * c) {
  size_t n = glay_paint_list_count(c->plist), want = 16;
  size_t decorations = 0, line = 0;
  for (size_t i = 0; i < n; i++) {
    const GLAY_PaintKind kind = glay_paint_list_item(c->plist, i)->kind;
    decorations += kind == GLAY_PAINT_DECORATIONS || kind == GLAY_PAINT_TABLE_BORDERS;
  }
  while (want < decorations * 2) {
    want *= 2;
  }
  c->piece_cap = want;
  c->pieces = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, want, sizeof *c->pieces);
  c->places = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, n + 1, sizeof *c->places);
  if (!c->pieces || !c->places) {
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; i < n; i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(c->plist, i);
    line += it->first_line && it->kind == GLAY_PAINT_CONTEXT_BEGIN;
    line -= it->first_line && it->kind == GLAY_PAINT_CONTEXT_END;
    if (it->kind == GLAY_PAINT_TABLE_BORDERS && it->box) {
      (void)piece_find(c, it->box, 0, true); /* (whether they are drawn is asked of the box alone) */
    }
    if (it->kind == GLAY_PAINT_DECORATIONS && it->box) {
      Piece * p = piece_find(c, it->box, it->copy, true);
      if (!p) {
        return GLAYPAINT_ERR_INTERNAL;
      }
      p->count++;
      if (p->last && line > p->line) {
        /* On the first line, whose group is painted after the lines below it. */
        size_t * link = p->line_last ? &c->places[p->line_last - 1].next : &p->first;
        c->places[i].next = *link;
        *link = p->line_last = i + 1;
      }
      else {
        if (p->last && line < p->line) {
          p->line_last = p->last;
        }
        *(p->last ? &c->places[p->last - 1].next : &p->first) = i + 1;
        p->last = i + 1;
        p->line = line;
      }
      p->divided = p->divided || (it->fragment && (glay_fragment_part(it->fragment) == GLAY_FRAGMENT_CONTINUED || glay_fragment_break_token(it->fragment)));
      {
        const GMARK_CSS_Computed_Style * st = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
        if (st) {
          p->total += glaypaint__piece_extent(it, st, NULL);
        }
      }
    }
  }
  for (size_t i = 0; c->page_at != SIZE_MAX && i < want; i++) {
    Piece * p = &c->pieces[i];
    if (p->of && p->count && !p->copy) {
      /* (Its first piece here may be of an earlier page, which moved it onto this one.) */
      glaypaint__pages_pieces(c->painter->pages, glay_paint_list_item(c->plist, p->first - 1)->page, p->of, p->pseudo, &p->seen, &p->count, &p->start, &p->total, NULL);
    }
  }
  for (size_t i = 0; i < want; i++) {
    if (c->pieces[i].first) {
      pieces_turn(c, &c->pieces[i]);
    }
    double before = c->pieces[i].start;
    size_t seen = c->pieces[i].seen, page = c->pieces[i].first ? glay_paint_list_item(c->plist, c->pieces[i].first - 1)->page : 0;
    for (size_t at = c->pieces[i].first; at; at = c->places[at - 1].next) {
      const GLAY_PaintItem * it = glay_paint_list_item(c->plist, at - 1);
      const GMARK_CSS_Computed_Style * st = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
      if (it->page != page) {
        page = it->page;
        piece_page(c, &c->pieces[i], page, &seen, &before);
      }
      c->places[at - 1].seen = seen++;
      c->places[at - 1].before = before;
      before += st ? glaypaint__piece_extent(it, st, NULL) : 0;
    }
  }
  return GLAYPAINT_OK;
}

/**
 * The scrollbars of a scroll container, in its padding box (scrollbar.c says what they are). A rounded corner of the box does not
 * cut them: Chromium draws them square over the curve, and the text says nothing of a rounded corner next to a scrollbar.
 */
static GLAYPAINT_Result draw_scrollbars(Ctx * c, const GLAY_Fragment * fragment, const GMARK_CSS_Computed_Style * style, Aff map,
    const RRect * outer, const double bw[4]) {
  const GLAY_FragmentScroll * sc = fragment ? glay_fragment_scroll(fragment) : NULL;
  GLAYPAINT_BarFill fills[GLAYPAINT_BAR_FILLS];
  size_t count = 0;
  const char * refused = NULL;
  RRect padding = rrect_inset(outer, bw);
  double pad[4] = {padding.r.x, padding.r.y, padding.r.w, padding.r.h};
  GLAYPAINT_Result r;
  if (!sc || !sc->scroll_container || !(sc->inline_scrollbar || sc->block_scrollbar)) {
    return GLAYPAINT_OK;
  }
  if ((r = glaypaint__scrollbar_fills(c->painter, c->context, c->env, style, fragment, pad, fills, &count, &refused)) !=
      GLAYPAINT_OK) {
    return r;
  }
  if (refused) {
    return refuse(c, refused, "5.7.1");
  }
  for (size_t i = 0; i < count; i++) {
    GSHGEOM_Path * path = NULL;
    RRect shape;
    memset(&shape, 0, sizeof shape);
    shape.r.x = fills[i].x;
    shape.r.y = fills[i].y;
    shape.r.w = fills[i].w;
    shape.r.h = fills[i].h;
    for (int k = 0; k < 4; k++) {
      shape.c[k].rx = shape.c[k].ry = fills[i].radius;
    }
    if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
      return r;
    }
    if (fills[i].triangle) {
      /* An arrow of a button: three straight edges. */
      GSHGEOM_Point q[3];
      for (int k = 0; k < 3; k++) {
        q[k].x = fills[i].px[k];
        q[k].y = fills[i].py[k];
        q[k].z = 0;
      }
      if (gshgeom_path_move_to(path, q[0]) != GSHGEOM_OK || gshgeom_path_line_to(path, q[1]) != GSHGEOM_OK ||
          gshgeom_path_line_to(path, q[2]) != GSHGEOM_OK || gshgeom_path_close(path) != GSHGEOM_OK) {
        gshgeom_path_destroy(path);
        return GLAYPAINT_ERR_INTERNAL;
      }
    }
    else if ((r = path_add_rrect(path, &shape)) != GLAYPAINT_OK) {
      gshgeom_path_destroy(path);
      return r;
    }
    if ((r = fill_path(c, path, GSHGEOM_FILL_NONZERO, fills[i].rgba, map)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

/**
 * The viewport's scrollbars, over everything the page drew: the initial containing block's fragment is the scroll container, its
 * scrollport the viewport, and the style the root element's (which is where `scrollbar-color` and `scrollbar-width` of the
 * viewport are read, CSS Scrollbars 1, "Applying" the properties to the viewport). They are not moved by any scroll or clip.
 */
static GLAYPAINT_Result draw_viewport_scrollbars(Ctx * c) {
  if (c->painter->embedded) {
    return GLAYPAINT_OK;
  }
  const GLAY_Fragment * icb = glay_layout_result_fragment(c->result);
  const GLAY_FragmentScroll * sc = icb ? glay_fragment_scroll(icb) : NULL;
  RRect outer;
  static const double none[4] = {0, 0, 0, 0};
  GLAYPAINT_Result r;
  if (!sc || !sc->scroll_container || !(sc->inline_scrollbar || sc->block_scrollbar) || !c->root_box) {
    return GLAYPAINT_OK;
  }
  memset(&outer, 0, sizeof outer);
  outer.r.w = glaypaint__snap(c->view_w);
  outer.r.h = glaypaint__snap(c->view_h);
  if ((r = activate(c, 0)) != GLAYPAINT_OK) {
    return r;
  }
  return draw_scrollbars(c, icb, (const GMARK_CSS_Computed_Style *)glay_box_style(c->root_box), aff_identity(), &outer, none);
}

static GLAYPAINT_Result text_mask(void * user);
static GLAYPAINT_Result border_mask(void * user);
static GLAYPAINT_Result border_text_mask(void * user);

/** The surface the files that draw images are lent: the scene, the chain of the item and the viewport's. */
static void surface_make(Ctx * c, Aff map, GLAYPAINT_Surface * surface) {
  memset(surface, 0, sizeof *surface);
  surface->painter = c->painter;
  surface->store = c->store;
  surface->list = c->list;
  surface->report = c->report;
  surface->ratio = c->ratio;
  memcpy(&surface->map, &map, sizeof surface->map);
  memcpy(&surface->root_map, &c->map[0], sizeof surface->root_map);
  surface->count = &count_item_cb;
  surface->ctx = c;
  surface->effects = c->effects;
  surface->env = c->env;
  surface->clip_text = &text_mask;
  surface->clip_border = &border_mask;
  surface->clip_border_text = &border_text_mask;
  surface->viewport_w = glaypaint__snap(c->view_w);
  surface->viewport_h = glaypaint__snap(c->view_h);
}

/** The border box of the unbroken box of which `piece` is one: moved back by the pieces before it, and as long as all of them. */
static void piece_whole(Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, const Rect * piece, Rect * whole) {
  Piece * found = piece_find(c, it->box, it->copy, false);
  bool forward = true;
  GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  GMARK_CSS_Side start = gmark_css_flow_inline_side(&flow, false);
  double offset = found ? found->before : 0, total = found ? found->total : 0;
  (void)glaypaint__piece_extent(it, style, &forward);
  *whole = *piece;
  if (start == GMARK_CSS_SIDE_LEFT || start == GMARK_CSS_SIDE_RIGHT) {
    whole->w = total;
    whole->x = forward ? piece->x - offset : piece->x + piece->w + offset - total;
  }
  else {
    whole->h = total;
    whole->y = forward ? piece->y - offset : piece->y + piece->h + offset - total;
  }
}

/** What the box is: its border box (rounded), its border widths, its scroll offset. */
/**
 * The padding layout used, in device pixels: `exact` as it is, and `pad` so that the content edge, like the border edge, is on
 * a device pixel, the one the edge as laid out rounds to. False where the fragment recorded none.
 */
static void used_padding(const Ctx * c, const GLAY_PaintItem * it, const RRect * outer, const double bw[4], double pad[4], double exact[4]) {
  const double edge[4] = {unit_px(it->rect.y), (unit_px(it->rect.x) + unit_px(it->rect.width)),
      (unit_px(it->rect.y) + unit_px(it->rect.height)), unit_px(it->rect.x)};
  const double drawn[4] = {outer->r.y, outer->r.x + outer->r.w, outer->r.y + outer->r.h, outer->r.x};
  GLAY_Unit used[4];
  /* Layout records the padding of every box that has one. Where it records none padding does not apply (a row, a column), whatever the
     style says. */
  if (!it->fragment || !glay_fragment_padding(it->fragment, used)) {
    for (int k = 0; k < 4; k++) {
      used[k] = glay_unit_zero();
    }
  }
  for (int k = 0; k < 4; k++) {
    const double in = k == GMARK_CSS_SIDE_TOP || k == GMARK_CSS_SIDE_LEFT ? 1 : -1;
    if (c->slice.fragment && c->slice.fragment == it->fragment && c->slice.cut[k]) {
      /* The padding of a side that is cut is in another fragment. */
      GLAY_Unit there[4];
      used[k] = c->slice.end[k] && glay_fragment_padding(c->slice.end[k], there) ? there[k] : glay_unit_zero();
    }
    /* An edge that is not the box's own (a cut of a sliced box, a fieldset's border) is where it is drawn. */
    const double from = glaypaint__snap(edge[k]) == drawn[k] ? edge[k] : drawn[k];
    exact[k] = unit_px(used[k]);
    pad[k] = dmax(0, in * (glaypaint__snap(from + in * (bw[k] + exact[k])) - drawn[k]) - bw[k]);
  }
}

static void round_rect_of(const RRect * from, GLAYPAINT_RoundRect * to) {
  to->r.x = from->r.x;
  to->r.y = from->r.y;
  to->r.w = from->r.w;
  to->r.h = from->r.h;
  memcpy(to->c, from->c, sizeof to->c);
  to->shaped = from->shaped;
  memcpy(to->k, from->k, sizeof to->k);
  memcpy(to->ax, from->ax, sizeof to->ax);
  memcpy(to->ay, from->ay, sizeof to->ay);
}

static void geometry_make(Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, const RRect * outer, const double bw[4],
    double zoom, GLAYPAINT_BoxGeometry * geometry) {
  const GLAY_FragmentScroll * sc = it->fragment ? glay_fragment_scroll(it->fragment) : NULL;
  memset(geometry, 0, sizeof *geometry);
  geometry->style = style;
  round_rect_of(outer, &geometry->border);
  for (int k = 0; k < 4; k++) {
    geometry->bw[k] = bw[k];
    geometry->bw_full[k] = bw[k];
  }
  geometry->first = geometry->last = true;
  for (size_t n = it->node; n != 0;) {
    const GLAY_PaintNode * node = glay_paint_list_node(c->plist, n);
    if (node->kind == GLAY_PAINT_NODE_TRANSFORM) {
      geometry->transformed = true;
      break;
    }
    n = node->parent;
  }
  /* csswg-drafts 6951: `will-change: transform` renders a fixed background as a transform would, which is to say as `scroll`. */
  geometry->transformed = geometry->transformed || glaypaint__will_transform(c->painter, it->box);
  geometry->scroll_container = sc && sc->scroll_container;
  geometry->zoom = zoom;
  geometry->unsnapped.x = unit_px(it->rect.x);
  geometry->unsnapped.y = unit_px(it->rect.y);
  geometry->unsnapped.w = unit_px(it->rect.width);
  geometry->unsnapped.h = unit_px(it->rect.height);
  used_padding(c, it, outer, bw, geometry->pad, geometry->pad_exact);
  if (c->slice.fragment && c->slice.fragment == it->fragment) {
    geometry->cut_to_piece = true;
    geometry->piece.x = c->slice.piece.x;
    geometry->piece.y = c->slice.piece.y;
    geometry->piece.w = c->slice.piece.w;
    geometry->piece.h = c->slice.piece.h;
  }
  if (it->has_margin) {
    geometry->margin_used = true;
    for (int k = 0; k < 4; k++) {
      geometry->margin[k] = unit_px(it->margin[k]);
    }
  }
  if (it->fragment) {
    scroll_offset(c, it->fragment, &geometry->scroll_dx, &geometry->scroll_dy);
    if (geometry->scroll_container) {
      RRect padding = rrect_inset(outer, bw);
      double pad[4] = {padding.r.x, padding.r.y, padding.r.w, padding.r.h};
      geometry->local_ok = glaypaint__scroll_rects(c->context, c->env, it->fragment, pad, geometry->scrollport, geometry->scroll_area);
    }
  }
}

static GLAYPAINT_Result canvas_group_end(Ctx * c);

/** For a fieldset with a rendered legend: moves the block-start edge of `border`, in device pixels, down to where
    the border is drawn, and gives the rectangle the border is not drawn in, which is the legend's inline extent from the
    box's block-start edge to the inner edge of the drawn border or further. False for any other box. */
static bool fieldset_legend(const GLAY_PaintItem * it, Rect * border, Rect * gap) {
  const GLAY_FragmentFieldset * fs = it->fragment ? glay_fragment_fieldset(it->fragment) : NULL;
  if (!fs) {
    return false;
  }
  const GMARK_CSS_Flow * flow = glay_fragment_flow(it->fragment);
  const GMARK_CSS_Side start = gmark_css_flow_block_side(flow, false);
  const bool horizontal = start == GMARK_CSS_SIDE_TOP || start == GMARK_CSS_SIDE_BOTTOM;
  GLAY_PhysicalRect legend;
  bool clamped = false;
  if (glay_logical_to_physical(flow, it->rect.width, it->rect.height, &fs->legend, &legend, &clamped) != GLAY_OK) {
    return false;
  }
  const double left = unit_px(it->rect.x), top = unit_px(it->rect.y);
  const double offset = glaypaint__snap(unit_px(fs->border_offset));
  const double width = glaypaint__snap(unit_px(fs->border_block_start));
  /* Far enough that nothing of the border is outside it: the box itself. */
  const double reach = dmax(border->w, border->h);
  if (horizontal) {
    const double a = glaypaint__snap(left + unit_px(legend.x));
    const double b = glaypaint__snap(left + unit_px(legend.x) + unit_px(legend.width));
    border->h = dmax(0, border->h - offset);
    if (start == GMARK_CSS_SIDE_TOP) {
      border->y += offset;
    }
    gap->x = a;
    gap->w = dmax(0, b - a);
    gap->y = start == GMARK_CSS_SIDE_TOP ? border->y - reach : border->y + border->h - width;
    gap->h = reach + width;
  }
  else {
    const double a = glaypaint__snap(top + unit_px(legend.y));
    const double b = glaypaint__snap(top + unit_px(legend.y) + unit_px(legend.height));
    border->w = dmax(0, border->w - offset);
    if (start == GMARK_CSS_SIDE_LEFT) {
      border->x += offset;
    }
    gap->y = a;
    gap->h = dmax(0, b - a);
    gap->x = start == GMARK_CSS_SIDE_LEFT ? border->x - reach : border->x + border->w - width;
    gap->w = reach + width;
  }
  return true;
}

/** The box shadows of a box (shadow.c): the outer ones under its background, the inner ones over it and under its borders. */
static GLAYPAINT_Result draw_box_shadows(Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, const RRect * outer,
    const double bw[4], const double bw_full[4], double zoom, Aff map, bool first, bool last, bool cloned, bool inset) {
  GLAYPAINT_Surface surface;
  GLAYPAINT_BoxGeometry geometry;
  surface_make(c, map, &surface);
  geometry_make(c, it, style, outer, bw, zoom, &geometry);
  geometry.first = first;
  geometry.last = last;
  geometry.sliced = (!first || !last) && !cloned;
  if (geometry.sliced) {
    /* The shadows are the unbroken box's: its border box, rounded by its own radii, and its borders, cut where this piece is. */
    GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
    GMARK_CSS_Side start = gmark_css_flow_inline_side(&flow, false), end = gmark_css_flow_inline_side(&flow, true);
    Rect whole;
    RRect round;
    GLAYPAINT_Result r;
    piece_whole(c, it, style, &outer->r, &whole);
    if ((r = style_radii(c, style, whole, whole.w, whole.h, &round)) != GLAYPAINT_OK) {
      return r;
    }
    geometry.whole.x = whole.x;
    geometry.whole.y = whole.y;
    geometry.whole.w = whole.w;
    geometry.whole.h = whole.h;
    geometry.whole_border.r = geometry.whole;
    memcpy(geometry.whole_border.c, round.c, sizeof round.c);
    geometry.whole_border.shaped = round.shaped;
    memcpy(geometry.whole_border.k, round.k, sizeof round.k);
    memcpy(geometry.whole_border.ax, round.ax, sizeof round.ax);
    memcpy(geometry.whole_border.ay, round.ay, sizeof round.ay);
    memcpy(geometry.bw_full, bw_full, sizeof geometry.bw_full);
    if (!first) {
      geometry.cut[start] = true;
    }
    if (!last) {
      geometry.cut[end] = true;
    }
  }
  if (it->box != c->root_box && glaypaint__border_shape_active(c->painter, style)) {
    return glaypaint__border_shape_shadows(&surface, &geometry, inset);
  }
  return glaypaint__box_shadows_draw(&surface, &geometry, inset);
}

/** The node a root's canvas layers are drawn under: the root's chain without the transform nodes of the root's own fragment. */
static size_t canvas_node(const Ctx * c, const GLAY_PaintItem * it) {
  size_t node = it->node;
  while (node != 0) {
    const GLAY_PaintNode * n = glay_paint_list_node(c->plist, node);
    if (n->kind != GLAY_PAINT_NODE_TRANSFORM || n->fragment != it->fragment) {
      break;
    }
    node = n->parent;
  }
  return node;
}

/** The area a border paints has no shades: a groove, a ridge, an inset and an outset paint both their halves, so the whole band. */
static void area_styles(Side sides[4]) {
  for (int k = 0; k < 4; k++) {
    if (sides[k].style == BS_GROOVE || sides[k].style == BS_RIDGE || sides[k].style == BS_INSET || sides[k].style == BS_OUTSET) {
      sides[k].style = BS_SOLID;
    }
  }
}

/** The border of the box being drawn in opaque black: the mask a layer of `background-clip: border-area` is cut to. */
static GLAYPAINT_Result border_mask(void * user) {
  Ctx * c = user;
  const Side * from = c->area_sides;
  Side sides[4];
  GLAYPAINT_Result r;
  for (int k = 0; k < 4; k++) {
    sides[k] = from[k];
    sides[k].rgba[0] = sides[k].rgba[1] = sides[k].rgba[2] = 0;
    sides[k].rgba[3] = 1;
  }
  area_styles(sides);
  c->border_once = true;
  if (c->area_shape) {
    /* The border of a shaped box is its shape's (CSS Borders 4, "Border Shaping"). */
    static const double opaque[4] = {0, 0, 0, 1};
    GLAYPAINT_Surface surface;
    bool drawn = false;
    surface_make(c, c->area_map, &surface);
    r = glaypaint__border_shape_draw(&surface, c->area_shape, c->area_shape_width, opaque, &drawn);
    if (r != GLAYPAINT_OK || drawn) {
      c->border_once = false;
      return r;
    }
  }
  r = draw_border(c, c->area_map, c->area_outer, sides);
  c->border_once = false;
  return r;
}

static GLAYPAINT_Result border_text_mask(void * user) {
  GLAYPAINT_Result r = text_mask(user);
  return r == GLAYPAINT_OK ? border_mask(user) : r;
}

/** Whether a `background-clip` value is the two keywords `border-area` and `text`. */
static bool border_area_and_text(const GMARK_CSS_Value * v) {
  return v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 2 &&
         ((glaypaint__is_keyword(&v->children[0], "border-area") && glaypaint__is_keyword(&v->children[1], "text")) ||
             (glaypaint__is_keyword(&v->children[0], "text") && glaypaint__is_keyword(&v->children[1], "border-area")));
}

/**
 * How far under its border the background of a rounded box ends, for each side: halfway, where an opaque border covers it all the
 * way round, so that the pixels a curve covers in part have the border's color and none of the background's. Zero elsewhere.
 */
static void under_border(const Ctx * c, const GMARK_CSS_Computed_Style * style, const RRect * outer, const Side sides[4], double ins[4]) {
  const GLAYPAINT_ImageProps * images = glaypaint__image_props(c->painter, NULL);
  bool round = false;
  memset(ins, 0, 4 * sizeof *ins);
  for (int k = 0; k < 4; k++) {
    const int s = sides[k].style;
    if (!(s == BS_SOLID || s == BS_GROOVE || s == BS_RIDGE || s == BS_INSET || s == BS_OUTSET) || !(sides[k].w >= 1) || !(sides[k].rgba[3] >= 1)) {
      return;
    }
    round = round || (outer->c[k].rx > 0 && outer->c[k].ry > 0);
  }
  if (!round || c->partial || c->slice.fragment || !images ||
      !glaypaint__is_keyword(gmark_css_computed_root(style, images->border_image_source), "none")) {
    return;
  }
  for (int k = 0; k < 4; k++) {
    ins[k] = sides[k].w >= 2 ? gmath_floor(sides[k].w / 2) : sides[k].w / 2;
  }
}

/** What fills the border box in the `background-color` of a box whose `background-clip` is `text`. */
typedef struct TextColor {
  Ctx * c;
  const RRect * outer;
  const double * rgba;
  Aff map;
} TextColor;

static GLAYPAINT_Result paint_text_color(const GLAYPAINT_Surface * surface, void * arg) {
  const TextColor * tc = arg;
  GSHGEOM_Path * path = NULL;
  GLAYPAINT_Result r;
  (void)surface;
  if ((r = path_new(tc->c, &path)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = path_add_rrect(path, tc->outer)) != GLAYPAINT_OK) {
    gshgeom_path_destroy(path);
    return r;
  }
  return fill_path(tc->c, path, GSHGEOM_FILL_NONZERO, tc->rgba, tc->map);
}

/**
 * The box's native widget (CSS Basic UI 4, `appearance`): where the box's `appearance` is not `none` the toolkit's painter is asked for
 * a picture, which is instanced at the border box and replaces the box's own background and border painting. `*drawn` says whether it
 * did. Without a painter a box with a native `appearance` other than `auto` is noted missing (a control of the toolkit, not ours).
 */
static GLAYPAINT_Result widget_draw(Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, Aff map, const Rect * border, bool * drawn) {
  const GLAYPAINT_Props * P = &c->painter->props;
  const GLAY_Box * box = it->box;
  const GMARK_CSS_Value * appearance = gmark_css_computed_root(style, P->appearance);
  const GLAYPAINT_Widgets * w = c->painter->widgets;
  GLAYPAINT_WidgetRequest req;
  const GSHSCENE_Resource * picture = NULL;
  GLAYPAINT_Result r;
  GLAY_Node node = glay_box_node(box);
  const GMARK_CSS_Value * accent;
  *drawn = false;
  if (!appearance || glaypaint__is_keyword(appearance, "none") || !node || glay_box_anonymous(box) || glay_box_pseudo(box) != GLAY_PSEUDO_NONE ||
      glay_box_text_source(box, NULL, NULL) || border->w <= 0 || border->h <= 0) {
    return GLAYPAINT_OK;
  }
  if (!w || w->size < offsetof(GLAYPAINT_Widgets, paint) + sizeof w->paint || !w->paint) {
    if (!glaypaint__is_keyword(appearance, "auto")) {
      glaypaint_report_note(c->report, GLAYPAINT_DIAGNOSTIC_MISSING, 0, "a box has a native appearance and the options have no widget painter");
    }
    return GLAYPAINT_OK;
  }
  memset(&req, 0, sizeof req);
  req.size = sizeof req;
  req.element = node;
  {
    const GMARK_CSS_Value * v = appearance->kind == GMARK_CSS_VAL_LIST && appearance->child_count ? &appearance->children[0] : appearance;
    req.appearance = v->kind == GMARK_CSS_VAL_KEYWORD ? v->text.data : "";
    req.appearance_length = v->kind == GMARK_CSS_VAL_KEYWORD ? v->text.length : 0;
  }
  accent = gmark_css_computed_root(style, P->accent_color);
  req.accent_auto = !accent || glaypaint__is_keyword(accent, "auto");
  if (!req.accent_auto) {
    GLAYPAINT_ColorKind k = glaypaint__read_color(c->painter, style, accent, req.accent);
    if (k == GLAYPAINT_COLOR_UNRESOLVED) {
      return refuse(c, "color-space", "5.7.1");
    }
    if (k != GLAYPAINT_COLOR_OK) {
      return GLAYPAINT_ERR_INTERNAL;
    }
  }
  req.color_scheme = glaypaint__dark(style) ? (int)GMARK_CSS_SCHEME_DARK : (int)GMARK_CSS_SCHEME_LIGHT;
  req.forced_colors = gmark_css_computed_forced_colors(style);
  req.print_exact = glaypaint__is_keyword(gmark_css_computed_root(style, P->print_color_adjust), "exact");
  req.x = border->x;
  req.y = border->y;
  req.width = border->w;
  req.height = border->h;
  req.device_pixel_ratio = c->ratio;
  req.zoom = glaypaint__used_zoom(style) / c->ratio;
  if ((r = w->paint(w->user, &req, c->store, &picture)) != GLAYPAINT_OK) {
    return r;
  }
  if (!picture) {
    return GLAYPAINT_OK;
  }
  {
    GSHGEOM_Map m = aff_to_map(aff_compose(map, aff_translate(border->x, border->y)));
    GSHSCENE_Result s;
    if ((r = count_item(c)) != GLAYPAINT_OK) {
      gshscene_resource_release(picture);
      return r;
    }
    s = gshscene_list_instance(c->list, picture, &m, 0, 0.0);
    gshscene_resource_release(picture);
    if (s != GSHSCENE_OK) {
      return from_scene(s);
    }
  }
  *drawn = true;
  return GLAYPAINT_OK;
}

/** Whether `print-color-adjust: economy` drops the backgrounds of this element: the output is a print without background graphics. */
static bool economy_drops(const Ctx * c, const GMARK_CSS_Computed_Style * style) {
  return c->painter->print_economy && !glaypaint__is_keyword(gmark_css_computed_root(style, c->painter->props.print_color_adjust), "exact");
}

/* Keep the fragments under `f`, a line a ::first-line styles, whose boxes have a style of their own there. */
static GLAYPAINT_Result first_line_under(Ctx * c, const GLAY_Fragment * f) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * child = glay_fragment_child(f, i);
    GLAYPAINT_Result r;
    if (glay_box_first_line_style(glay_fragment_box(child))) {
      if (!(c->first_line = grow(c, c->first_line, &c->first_line_cap, c->first_line_count + 1, sizeof *c->first_line))) {
        return GLAYPAINT_ERR_OOM;
      }
      c->first_line[c->first_line_count++] = child;
    }
    if ((r = first_line_under(c, child)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

/* The style the fragment `it` is drawn in: its box's, or on a first line a ::first-line styles the box's style there. */
static const GMARK_CSS_Computed_Style * item_style(const Ctx * c, const GLAY_PaintItem * it) {
  for (size_t i = 0; i < c->first_line_count; i++) {
    if (c->first_line[i] == it->fragment) {
      return (const GMARK_CSS_Computed_Style *)glay_box_first_line_style(it->box);
    }
  }
  return it->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL;
}

/* The `background-clip` of the color: that of the last layer (CSS Backgrounds 3, `background-color`), the list being repeated or cut to
   the number of layers ("the list is repeated or truncated to fit"). */
static const GMARK_CSS_Value * color_clip(const Ctx * c, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * clip = gmark_css_computed_root(style, c->painter->props.background_clip);
  const GMARK_CSS_Value * images = gmark_css_computed_root(style, c->painter->props.background_image);
  const size_t layers = images && images->kind == GMARK_CSS_VAL_LIST && images->separator == GMARK_CSS_SEP_COMMA && images->child_count ? images->child_count : 1;
  return clip && clip->kind == GMARK_CSS_VAL_LIST && clip->separator == GMARK_CSS_SEP_COMMA && clip->child_count
             ? &clip->children[(layers - 1) % clip->child_count] : clip;
}

/** Whether every layer of the background, its color's with them, is cut to the border area alone. */
static bool border_area_only(const Ctx * c, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * clip = gmark_css_computed_root(style, c->painter->props.background_clip);
  if (!(clip && clip->kind == GMARK_CSS_VAL_LIST && clip->separator == GMARK_CSS_SEP_COMMA)) {
    return glaypaint__is_keyword(clip, "border-area");
  }
  for (size_t i = 0; i < clip->child_count; i++) {
    if (!glaypaint__is_keyword(&clip->children[i], "border-area")) {
      return false;
    }
  }
  return clip->child_count > 0;
}

/** Whether the background color scrolls with the content of a scroll container, as the last layer does. */
static bool color_scrolls(const Ctx * c, const GMARK_CSS_Computed_Style * style) {
  const char * missing = NULL;
  const GLAYPAINT_ImageProps * props = glaypaint__image_props(c->painter, &missing);
  const GMARK_CSS_Value * v = props ? gmark_css_computed_root(style, props->bg_attachment) : NULL;
  const GMARK_CSS_Value * images = gmark_css_computed_root(style, c->painter->props.background_image);
  const size_t layers = images && images->kind == GMARK_CSS_VAL_LIST && images->separator == GMARK_CSS_SEP_COMMA && images->child_count ? images->child_count : 1;
  return glaypaint__is_keyword(v && v->kind == GMARK_CSS_VAL_LIST && v->separator == GMARK_CSS_SEP_COMMA && v->child_count
             ? &v->children[(layers - 1) % v->child_count] : v, "local");
}

/* Keep the outline of the box of `it` for the end of its group. `shaped`: the geometry of a box with a `border-shape`. */
static GLAYPAINT_Result outline_keep(Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style,
    const GLAYPAINT_BoxGeometry * shaped, double shape_width) {
  Outline * o;
  if (glaypaint__is_keyword(gmark_css_computed_root(style, c->painter->props.outline_style), "none") || !c->frame_count || it->captioned) {
    return GLAYPAINT_OK;
  }
  if (!(c->outlines = grow(c, c->outlines, &c->outline_cap, c->outline_count + 1, sizeof *c->outlines))) {
    return GLAYPAINT_ERR_OOM;
  }
  o = &c->outlines[c->outline_count++];
  o->box = it->box;
  o->style = style;
  o->rect = it->rect;
  o->node = it->node;
  o->shaped = shaped != NULL;
  if (shaped) {
    o->geometry = *shaped;
    o->shape_width = shape_width;
  }
  return GLAYPAINT_OK;
}

/* The table record of the fragment `it` is of, NULL where it has none. */
static const GLAY_FragmentTable * item_table(const GLAY_PaintItem * it) {
  return it->fragment ? glay_fragment_table(it->fragment) : NULL;
}

/* Whether `empty-cells: hide` keeps the empty cell of `style` from being drawn (CSS 2, 17.6.1.1). */
static bool hides_empty(const Ctx * c, const GMARK_CSS_Computed_Style * style) {
  return glaypaint__is_keyword(gmark_css_computed_root(style, c->painter->props.empty_cells), "hide");
}

/* Whether the collapsed borders of the table that `box`, a cell or another part of one, is in are drawn already: the part is in a
   stacking context of its own in the table, or is positioned. What it draws would cover them. */
static bool over_borders(Ctx * c, const GLAY_Box * box) {
  /* A cell's row, its row group and the grid. */
  for (int up = 0; box && up < 4; up++, box = glay_box_parent(box)) {
    const Piece * piece = piece_find(c, box, 0, false);
    if (piece && piece->bordered) {
      return true;
    }
  }
  return false;
}

/* The rectangle from (x, y), `w` by `h`, in device pixels, each edge rounded to a whole one. */
static Rect snapped(double x, double y, double w, double h) {
  Rect r;
  r.x = glaypaint__snap(x);
  r.y = glaypaint__snap(y);
  r.w = dmax(0, glaypaint__snap(x + w) - r.x);
  r.h = dmax(0, glaypaint__snap(y + h) - r.y);
  return r;
}

/* Of a table or a cell in the collapsed model at `rect`, whose border box is drawn at `border`: the widths of its halves of the
   borders, up to where those are drawn. */
static void collapsed_widths(const GLAY_Unit half[4], const double edge[4], const Rect * border, double bw[4]) {
  const double drawn[4] = {border->y, border->x + border->w, border->y + border->h, border->x};
  for (int k = 0; k < 4; k++) {
    const double in = k == GMARK_CSS_SIDE_TOP || k == GMARK_CSS_SIDE_LEFT ? 1 : -1;
    bw[k] = dmax(0, in * (glaypaint__snap(edge[k] + in * unit_px(half[k])) - drawn[k]));
  }
}

/* What a row, a column or a group of them draws in one of its cells. */
typedef struct PartBackground {
  const GMARK_CSS_Computed_Style * style;
  GLAYPAINT_BoxGeometry geometry;
  bool colored;
  double rgba[4];
  RRect cell; /* the cell, inside its borders if the part is over them */
  Aff map;
} PartBackground;

/* The part's background in the cell `box`, positioned by the part's own box (CSS 2, 17.5.1). */
static GLAYPAINT_Result part_in_cell(Ctx * c, PartBackground * b, const GLAY_Box * box) {
  GLAYPAINT_Surface surface;
  GLAYPAINT_Result r;
  surface_make(c, b->map, &surface);
  c->mask_box = box;
  if (b->colored) {
    /* The painting area is the cell's whatever `background-clip` is, but for `text`, which both browsers cut the background to. */
    const GMARK_CSS_Value * last = color_clip(c, b->style);
    TextColor color = {c, &b->cell, b->rgba, b->map};
    r = glaypaint__is_keyword(last, "text") || border_area_and_text(last) ? glaypaint__text_clipped(&surface, paint_text_color, &color)
        : glaypaint__is_keyword(last, "border-area")                      ? GLAYPAINT_OK /* it has no border */
                                                                          : paint_text_color(&surface, &color);
    if (r != GLAYPAINT_OK) {
      return r;
    }
  }
  return glaypaint__draw_layers(&surface, &b->geometry);
}

/* The fragment of `box` in the same fragmentainer, and the same copy of a repeated part, as the fragment at `at`. */
static const GLAY_Fragment * fragment_beside(const Ctx * c, const GLAY_Box * box, const GLAY_FragmentIndexEntry * at) {
  for (size_t i = 0, n = glay_fragment_index_count(c->index, box); i < n; i++) {
    const GLAY_FragmentIndexEntry * p = glay_fragment_index_at(c->index, box, i);
    if (p->fragmentainer == at->fragmentainer && p->copy == at->copy && !p->past) {
      return p->fragment;
    }
  }
  return NULL;
}

/* The shadows of a row or a row group, which has no border; of one that was divided, those of the undivided one, cut. */
static GLAYPAINT_Result part_shadows(Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, const RRect * outer, double zoom, Aff map,
    const Slice * slice, bool inset) {
  static const double none[4] = {0, 0, 0, 0};
  GLAYPAINT_Result r;
  if (glaypaint__is_keyword(gmark_css_computed_root(style, c->painter->props.box_shadow_offset), "none")) {
    return GLAYPAINT_OK;
  }
  if (slice && (r = slice_clip(c, slice, map)) != GLAYPAINT_OK) {
    return r;
  }
  r = draw_box_shadows(c, it, style, outer, none, none, zoom, map, true, true, false, inset);
  return r == GLAYPAINT_OK && slice ? clip_pop(c) : r;
}

/* A row, a column or a group of them: its background, shown in its cells, and of a row and a row group the shadows and the outline
   around its own box. */
static GLAYPAINT_Result draw_part(Ctx * c, const GLAY_PaintItem * it) {
  static const double none[4] = {0, 0, 0, 0};
  const GLAYPAINT_Props * P = &c->painter->props;
  const GLAY_FragmentTable * t = item_table(it);
  const GMARK_CSS_Computed_Style * style = it->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL;
  const Aff map = c->map[it->node];
  const double x = unit_px(it->rect.x), y = unit_px(it->rect.y);
  const Rect border = snapped(x, y, unit_px(it->rect.width), unit_px(it->rect.height));
  PartBackground b;
  RRect outer;
  bool images, group = false;
  GLAYPAINT_Result r;
  if (!t || !style || glay_box_anonymous(it->box) || glay_box_force_hidden(it->box)) {
    return GLAYPAINT_OK;
  }
  const bool over = over_borders(c, it->box);
  const bool framed = !t->column && is_visible(c, style);
  const double zoom = glaypaint__used_zoom(style);
  GLAY_FragmentIndexEntry place;
  Slice slice, of_cell;
  memset(&place, 0, sizeof place);
  if (it->fragment && glay_fragment_index_find(c->index, it->fragment, &place) && place.past) {
    return framed ? outline_keep(c, it, style, NULL, 0) : GLAYPAINT_OK; /* it has ended before this fragment */
  }
  /* A part that was divided has its shadows and its images from the undivided one. */
  const bool sliced = !box_cloned(c, style) && slice_find(c, it->fragment, &it->rect, &border, &slice);
  if ((r = activate(c, it->node)) != GLAYPAINT_OK ||
      (r = sliced ? style_radii(c, style, slice.whole, slice.width, slice.height, &outer)
                  : style_radii(c, style, border, unit_px(it->rect.width), unit_px(it->rect.height), &outer)) != GLAYPAINT_OK) {
    return r;
  }
  if (framed && (r = part_shadows(c, it, style, &outer, zoom, map, sliced ? &slice : NULL, false)) != GLAYPAINT_OK) {
    return r;
  }
  memset(&b, 0, sizeof b);
  b.style = style;
  b.map = map;
  if ((r = take_forced(c, it->box, style, P->background_color, gmark_css_computed_root(style, P->background_color), b.rgba, &b.colored)) !=
      GLAYPAINT_OK) {
    return r;
  }
  b.colored = b.colored && b.rgba[3] > 0;
  images = !glaypaint__is_keyword(gmark_css_computed_root(style, P->background_image), "none");
  if ((b.colored || images) && !economy_drops(c, style)) {
    const GMARK_CSS_Flow * flow = glay_fragment_flow(it->fragment);
    if (sliced) {
      c->slice = slice;
    }
    geometry_make(c, it, style, &outer, none, zoom, &b.geometry);
    memset(&c->slice, 0, sizeof c->slice);
    b.geometry.part = true;
    /* It has neither padding nor borders, whatever its style says of them. */
    memset(b.geometry.pad, 0, sizeof b.geometry.pad);
    memset(b.geometry.pad_exact, 0, sizeof b.geometry.pad_exact);
    if (images && glaypaint__bbm_active(c->painter, style)) {
      GLAYPAINT_GroupEffect plain;
      memset(&plain, 0, sizeof plain);
      plain.opacity = 1.0;
      if ((r = count_item(c)) != GLAYPAINT_OK || (r = glaypaint__group_push(c->list, &plain)) != GLAYPAINT_OK) {
        return r;
      }
      group = true;
    }
    for (size_t i = 0; i < t->cell_count && r == GLAYPAINT_OK; i++) {
      const GLAY_TablePartCell * cell = &t->cell_parts[i];
      const GMARK_CSS_Computed_Style * own = (const GMARK_CSS_Computed_Style *)glay_box_style(cell->box);
      GLAY_PhysicalRect at;
      bool clamped = false;
      if (!own || glay_box_force_hidden(cell->box) || !is_visible(c, own) || (cell->empty && hides_empty(c, own))) {
        continue;
      }
      if (glay_logical_to_physical(flow, it->rect.width, it->rect.height, &t->cells[i], &at, &clamped) != GLAY_OK) {
        return GLAYPAINT_ERR_INTERNAL;
      }
      const double cx = x + unit_px(at.x), cy = y + unit_px(at.y), cw = unit_px(at.width), ch = unit_px(at.height);
      const Rect box = snapped(cx, cy, cw, ch);
      /* The cell's corners are the undivided cell's, of which this is a piece. */
      const GLAY_Fragment * piece = fragment_beside(c, cell->box, &place);
      const GLAY_PhysicalRect cell_rect = {glay_unit_add(it->rect.x, at.x, &clamped), glay_unit_add(it->rect.y, at.y, &clamped), at.width, at.height};
      const bool cut = piece && !box_cloned(c, own) && slice_find(c, piece, &cell_rect, &box, &of_cell);
      if ((r = style_radii(c, own, cut ? of_cell.whole : box, cut ? of_cell.width : cw, cut ? of_cell.height : ch, &b.cell)) != GLAYPAINT_OK ||
          (cut && (r = slice_clip(c, &of_cell, map)) != GLAYPAINT_OK)) {
        break;
      }
      if (over) {
        const double edge[4] = {cy, cx + cw, cy + ch, cx};
        double bw[4];
        collapsed_widths(cell->border, edge, &box, bw);
        b.cell = rrect_inset(&b.cell, bw);
      }
      round_rect_of(&b.cell, &b.geometry.cell);
      r = part_in_cell(c, &b, cell->box);
      if (r == GLAYPAINT_OK && cut) {
        r = clip_pop(c);
      }
    }
    if (r == GLAYPAINT_OK && group) {
      r = glaypaint__group_pop(c->list);
    }
    if (r != GLAYPAINT_OK) {
      return r;
    }
  }
  if (!framed) {
    return GLAYPAINT_OK;
  }
  if ((r = part_shadows(c, it, style, &outer, zoom, map, sliced ? &slice : NULL, true)) != GLAYPAINT_OK) {
    return r;
  }
  return outline_keep(c, it, style, NULL, 0);
}

/* The background of a `::first-line`, in the fictional inline box round its line's content. Of what else its style says of a box nothing
   is drawn: of those CSS Pseudo-Elements 4, 2.1.1 has only the backgrounds and `opacity` apply, which is that of the group round the line. */
static GLAYPAINT_Result draw_first_line(Ctx * c, const GLAY_PaintItem * it) {
  static const double none[4] = {0, 0, 0, 0};
  const GLAYPAINT_Props * P = &c->painter->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_first_line_style(it->box);
  const Aff map = c->map[it->node];
  GLAYPAINT_Surface surface;
  GLAYPAINT_BoxGeometry geometry;
  const GMARK_CSS_Value * clip;
  RRect box;
  double rgba[4];
  bool colored = false, group = false;
  GLAYPAINT_Result r;
  if (!style || glay_box_force_hidden(it->box) || !is_visible(c, style) || economy_drops(c, style)) {
    return GLAYPAINT_OK;
  }
  const bool images = !glaypaint__is_keyword(gmark_css_computed_root(style, P->background_image), "none");
  if ((r = take_forced(c, it->box, style, P->background_color, gmark_css_computed_root(style, P->background_color), rgba, &colored)) != GLAYPAINT_OK) {
    return r;
  }
  colored = colored && rgba[3] > 0;
  if (!colored && !images) {
    return GLAYPAINT_OK;
  }
  if ((r = activate(c, it->node)) != GLAYPAINT_OK) {
    return r;
  }
  memset(&box, 0, sizeof box);
  box.r = snapped(unit_px(it->rect.x), unit_px(it->rect.y), unit_px(it->rect.width), unit_px(it->rect.height));
  surface_make(c, map, &surface);
  surface.clip_border = surface.clip_border_text = NULL; /* it has no border to cut to */
  c->mask_box = it->box;
  if (images && glaypaint__bbm_active(c->painter, style)) {
    GLAYPAINT_GroupEffect plain;
    memset(&plain, 0, sizeof plain);
    plain.opacity = 1.0;
    if ((r = count_item(c)) != GLAYPAINT_OK || (r = glaypaint__group_push(c->list, &plain)) != GLAYPAINT_OK) {
      return r;
    }
    group = true;
  }
  clip = color_clip(c, style);
  if (colored && (glaypaint__is_keyword(clip, "text") || border_area_and_text(clip))) {
    TextColor color;
    color.c = c;
    color.outer = &box;
    color.rgba = rgba;
    color.map = map;
    r = glaypaint__text_clipped(&surface, paint_text_color, &color);
  }
  else if (colored && !glaypaint__is_keyword(clip, "border-area")) {
    GSHGEOM_Path * path = NULL;
    if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
      return r;
    }
    if ((r = path_add_rrect(path, &box)) != GLAYPAINT_OK) {
      gshgeom_path_destroy(path);
      return r;
    }
    r = fill_path(c, path, GSHGEOM_FILL_NONZERO, rgba, map);
  }
  if (r == GLAYPAINT_OK && images) {
    geometry_make(c, it, style, &box, none, glaypaint__used_zoom(style), &geometry);
    memset(geometry.pad, 0, sizeof geometry.pad);
    memset(geometry.pad_exact, 0, sizeof geometry.pad_exact);
    r = glaypaint__draw_layers(&surface, &geometry);
  }
  return r == GLAYPAINT_OK && group ? glaypaint__group_pop(c->list) : r;
}

/* The borders of a table in the collapsed model, a piece after the other. */
static GLAYPAINT_Result draw_table_borders(Ctx * c, const GLAY_PaintItem * it) {
  const GLAY_FragmentTable * t = item_table(it);
  const GMARK_CSS_Computed_Style * style = it->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL;
  const GLAYPAINT_Props * P = &c->painter->props;
  GLAYPAINT_Result r;
  if (!t || !style) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  Piece * piece = piece_find(c, it->box, 0, false);
  if (piece) {
    piece->bordered = true;
  }
  /* A table that is hidden has none, and a hidden row, column or cell has its share of them (Chromium; Firefox draws those of a cell
     alone, and CSS 2 does not say whose the borders between two cells are). */
  if (glay_box_force_hidden(it->box) || !is_visible(c, style)) {
    return GLAYPAINT_OK;
  }
  if ((r = activate(c, it->node)) != GLAYPAINT_OK) {
    return r;
  }
  const GMARK_CSS_Flow * flow = glay_fragment_flow(it->fragment);
  const GMARK_CSS_Side start = gmark_css_flow_inline_side(flow, false);
  const bool level = start == GMARK_CSS_SIDE_LEFT || start == GMARK_CSS_SIDE_RIGHT;
  for (size_t i = 0; i < t->border_count; i++) {
    const GLAY_TableBorderPiece * p = &t->borders[i];
    const GMARK_CSS_Computed_Style * from = (const GMARK_CSS_Computed_Style *)glay_box_style(p->box);
    const bool horizontal = p->side == GMARK_CSS_SIDE_TOP || p->side == GMARK_CSS_SIDE_BOTTOM;
    GLAY_LogicalRect whole = p->rect;
    GLAY_Unit * at = horizontal == level ? &whole.offset.inline_offset : &whole.offset.block_offset;
    GLAY_Unit * size = horizontal == level ? &whole.size.inline_size : &whole.size.block_size;
    GLAY_PhysicalRect rect;
    double rgba[4];
    bool ok = false, clamped = false;
    if (!from) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    *at = glay_unit_sub(*at, p->start_lap, &clamped);
    *size = glay_unit_add(*size, glay_unit_add(p->start_lap, p->end_lap, &clamped), &clamped);
    if (glay_logical_to_physical(flow, it->rect.width, it->rect.height, &whole, &rect, &clamped) != GLAY_OK) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if ((r = take_forced(c, p->box, from, P->border_color[p->side], gmark_css_computed_root(from, P->border_color[p->side]), rgba, &ok)) !=
        GLAYPAINT_OK) {
      return r;
    }
    if (ok && (r = draw_rule(c, c->map[it->node],
                   snapped(unit_px(it->rect.x) + unit_px(rect.x), unit_px(it->rect.y) + unit_px(rect.y), unit_px(rect.width), unit_px(rect.height)),
                   horizontal, read_border_style(gmark_css_computed_root(from, P->border_style[p->side])), rgba)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

/* What HTML says of the borders of the element of a frame or a frameset. Without a tree the painter knows nothing of it, and layout,
   which made room for borders, does: it has them, in gray. */
static GLAYPAINT_Result frame_says(const Ctx * c, const GLAY_Fragment * f, GLAY_HtmlRendering * out) {
  const GLAY_StyledTree * tree = c->painter->tree;
  const GLAY_Box * box = glay_fragment_box(f);
  memset(out, 0, sizeof *out);
  if (!tree || !tree->html_rendering || !box) {
    out->frame_border = true;
    memset(out->frame_border_color, 0x80, sizeof out->frame_border_color);
    return GLAYPAINT_OK;
  }
  switch (tree->html_rendering(tree->user, glay_box_node(box), out, NULL)) {
    case GLAY_OK:
      return GLAYPAINT_OK;
    case GLAY_ERR_OOM:
      return GLAYPAINT_ERR_OOM;
    default:
      return GLAYPAINT_ERR_INTERNAL;
  }
}

/* Which sides of `f` a frame with a border is at, by bits of ::GMARK_CSS_Side: all of a frame's, and of a frameset's those that
   a frame in it with a border reaches. */
static GLAYPAINT_Result frame_sides(const Ctx * c, const GLAY_Fragment * f, unsigned depth, unsigned * sides) {
  const GLAY_FragmentFrameset * g = glay_fragment_frameset(f);
  *sides = 0;
  if (!g) {
    GLAY_HtmlRendering says;
    GLAYPAINT_Result r = frame_says(c, f, &says);
    *sides = says.frame_border ? 15u : 0;
    return r;
  }
  if (depth >= c->painter->limits.max_depth) {
    return GLAYPAINT_ERR_LIMIT;
  }
  const size_t count = glay_fragment_child_count(f), columns = g->column_count;
  for (size_t i = 0; i < count && *sides != 15u; i++) {
    const unsigned at = (i < columns ? 1u << GMARK_CSS_SIDE_TOP : 0) | (i / columns + 1 == g->row_count ? 1u << GMARK_CSS_SIDE_BOTTOM : 0) |
                        (i % columns == 0 ? 1u << GMARK_CSS_SIDE_LEFT : 0) | (i % columns + 1 == columns ? 1u << GMARK_CSS_SIDE_RIGHT : 0);
    unsigned in = 0;
    if (at & ~*sides) {
      GLAYPAINT_Result r = frame_sides(c, glay_fragment_child(f, i), depth + 1, &in);
      if (r != GLAYPAINT_OK) {
        return r;
      }
    }
    *sides |= in & at;
  }
  return GLAYPAINT_OK;
}

/* One border of a frameset, at `r`: from three device pixels on, with a line along its first edge and one along its last. */
static GLAYPAINT_Result frame_border(Ctx * c, Aff map, Rect r, bool horizontal, const uint8_t color[3]) {
  static const double first[4] = {0xAA / 255.0, 0xAA / 255.0, 0xAA / 255.0, 1}, last[4] = {0, 0, 0, 1};
  const double rgba[4] = {color[0] / 255.0, color[1] / 255.0, color[2] / 255.0, 1};
  Rect a = r, b = r;
  GLAYPAINT_Result q = draw_rule(c, map, r, horizontal, BS_SOLID, rgba);
  if (q != GLAYPAINT_OK || (horizontal ? r.h : r.w) < 3) {
    return q;
  }
  *(horizontal ? &a.h : &a.w) = *(horizontal ? &b.h : &b.w) = 1;
  *(horizontal ? &b.y : &b.x) += (horizontal ? r.h : r.w) - 1;
  q = draw_rule(c, map, a, horizontal, BS_SOLID, first);
  return q == GLAYPAINT_OK ? draw_rule(c, map, b, horizontal, BS_SOLID, last) : q;
}

/* The borders between the frames of a frameset. HTML asks for "an outer set of borders" in the frameset's color and "an inner set" in
   each frame's, and says of neither how it looks. Drawn is Chromium's one border in each space, as long as the frameset, where a
   frame beside it has a border; the space after the last row that has a frame has none. */
static GLAYPAINT_Result draw_frame_borders(Ctx * c, const GLAY_PaintItem * it) {
  const GLAY_FragmentFrameset * g = it->fragment ? glay_fragment_frameset(it->fragment) : NULL;
  const GMARK_CSS_Computed_Style * style = it->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL;
  const GLAYPAINT_Allocator * a = &c->painter->allocator;
  const Aff map = c->map[it->node];
  GLAY_HtmlRendering says;
  GLAYPAINT_Result r;
  if (!g || !style) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (glay_box_force_hidden(it->box) || !is_visible(c, style)) {
    return GLAYPAINT_OK;
  }
  if ((r = frame_says(c, it->fragment, &says)) != GLAYPAINT_OK || (r = activate(c, it->node)) != GLAYPAINT_OK) {
    return r;
  }
  const size_t columns = g->column_count, rows = g->row_count, count = glay_fragment_child_count(it->fragment);
  /* Whether there is a border before each column and each row, and after the last. */
  bool * shown = a->calloc_fn(a->ctx, columns + rows + 2, sizeof *shown);
  if (!shown) {
    return GLAYPAINT_ERR_OOM;
  }
  bool * lines = shown + columns + 1;
  for (size_t i = 0; i < count && i / columns < rows && r == GLAYPAINT_OK; i++) {
    unsigned sides = 0;
    r = frame_sides(c, glay_fragment_child(it->fragment, i), 0, &sides);
    shown[i % columns] |= (sides >> GMARK_CSS_SIDE_LEFT & 1u) != 0;
    shown[i % columns + 1] |= (sides >> GMARK_CSS_SIDE_RIGHT & 1u) != 0;
    lines[i / columns] |= (sides >> GMARK_CSS_SIDE_TOP & 1u) != 0;
    lines[i / columns + 1] |= (sides >> GMARK_CSS_SIDE_BOTTOM & 1u) != 0;
  }
  const double x = unit_px(it->rect.x), y = unit_px(it->rect.y), width = unit_px(g->border_width);
  for (size_t i = 1; i < columns && r == GLAYPAINT_OK; i++) {
    if (shown[i]) {
      r = frame_border(c, map, snapped(x + unit_px(g->columns[i].start) - width, y, width, unit_px(it->rect.height)), false, says.frame_border_color);
    }
  }
  for (size_t i = 1; i < rows && i * columns < count && r == GLAYPAINT_OK; i++) {
    if (lines[i]) {
      r = frame_border(c, map, snapped(x, y + unit_px(g->rows[i].start) - width, unit_px(it->rect.width), width), true, says.frame_border_color);
    }
  }
  a->free_fn(a->ctx, shown);
  return r;
}

/* What the chain of `node` shifts its content by, in CSS px. */
static GLAYPAINT_Result chain_shifted(Ctx * c, size_t node, double at[2]) {
  at[0] = at[1] = 0;
  for (; node; node = glay_paint_list_node(c->plist, node)->parent) {
    if (++c->rule_work > c->painter->limits.max_items) {
      return GLAYPAINT_ERR_LIMIT;
    }
    at[0] += c->shift_x[node];
    at[1] += c->shift_y[node];
  }
  return GLAYPAINT_OK;
}

/* The padding edge of the piece `it` of a box, moved by `dx`, `dy` CSS px. */
static GLAYPAINT_Result padding_edge(Ctx * c, const GLAY_PaintItem * it, double dx, double dy, RRect * out) {
  const GMARK_CSS_Computed_Style * style = item_style(c, it);
  const GLAYPAINT_Props * P = &c->painter->props;
  const GLAY_FragmentTable * table = item_table(it);
  const double zoom = glaypaint__used_zoom(style);
  const double x = unit_px(it->rect.x) + dx, y = unit_px(it->rect.y) + dy, w = unit_px(it->rect.width), h = unit_px(it->rect.height);
  Rect border = snapped(x, y, w, h), gap;
  double bw[4];
  GLAYPAINT_Result r;
  (void)fieldset_legend(it, &border, &gap);
  for (int k = 0; k < 4; k++) {
    if (!glaypaint__read_length(gmark_css_computed_root(style, P->border_width[k]), zoom, 0, &bw[k])) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if ((table && table->collapsed) || !style_has_width(read_border_style(gmark_css_computed_root(style, P->border_style[k])))) {
      bw[k] = 0;
    }
  }
  if (table && table->has_border) {
    const double edge[4] = {y, x + w, y + h, x};
    collapsed_widths(table->border, edge, &border, bw);
  }
  if ((r = style_radii(c, style, border, w, h, out)) == GLAYPAINT_OK) {
    *out = rrect_inset(out, bw);
  }
  return r;
}

/**
 * `border-boundary: parent` (CSS Round Display 1, 5): "additional borders of the element could be drawn where the element's area and
 * the borders of its parent are met". The element's border once more, along the padding edge of its parent and inward from it, as far
 * as the element's own padding edge: within its own border there is a line already. An inline or broken parent has an edge for each piece.
 *
 * Both boxes are taken where layout and scrolling put them, so the lines go through the transforms of the element with the rest of it.
 */
static GLAYPAINT_Result draw_boundary(Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, Aff map, const RRect * outer,
    const double bw[4], const Side sides[4]) {
  const GMARK_CSS_Property_Id id = gmark_css_registry_find_property(c->painter->registry, "border-boundary", 15);
  const GLAY_Box * parent = glay_box_parent(it->box);
  const RRect own = rrect_inset(outer, bw);
  GSHGEOM_Path * path = NULL;
  double from[2], to[2];
  const Piece * piece;
  GLAYPAINT_Result r;
  if (!id || !glaypaint__is_keyword(gmark_css_computed_root(style, id), "parent")) {
    return GLAYPAINT_OK;
  }
  while (parent && !glay_box_node(parent)) {
    parent = glay_box_parent(parent); /* a box of no element */
  }
  if (!parent || !(piece = piece_round(c, parent, it->copy)) || !piece->first || !(own.r.w > 0) || !(own.r.h > 0)) {
    return GLAYPAINT_OK;
  }
  if ((r = chain_shifted(c, it->node, from)) != GLAYPAINT_OK || (r = path_new(c, &path)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = path_add_rrect(path, &own)) != GLAYPAINT_OK) {
    gshgeom_path_destroy(path);
    return r;
  }
  if ((r = clip_push_path(c, path, map)) != GLAYPAINT_OK) {
    return r;
  }
  for (size_t i = piece->first; i && r == GLAYPAINT_OK; i = c->places[i - 1].next) {
    const GLAY_PaintItem * at = glay_paint_list_item(c->plist, i - 1);
    RRect edge;
    if (++c->rule_work > c->painter->limits.max_items) {
      return GLAYPAINT_ERR_LIMIT;
    }
    if (!item_style(c, at)) {
      continue;
    }
    if ((r = chain_shifted(c, at->node, to)) != GLAYPAINT_OK || (r = padding_edge(c, at, to[0] - from[0], to[1] - from[1], &edge)) != GLAYPAINT_OK) {
      return r;
    }
    if (edge.r.x < own.r.x + own.r.w && own.r.x < edge.r.x + edge.r.w && edge.r.y < own.r.y + own.r.h && own.r.y < edge.r.y + edge.r.h) {
      r = draw_border(c, map, &edge, sides);
    }
  }
  return r == GLAYPAINT_OK ? clip_pop(c) : r;
}

/* Whether what is drawn of the box of `it`, divided between fragmentainers, depends on where it was cut: the sides, corners, shadows
   and images of the undivided box, of which each piece shows its part (CSS Fragmentation 3, 5.4). Only a plain color is the same
   either way, and so is a box whose pieces are each drawn whole (`clone`). */
static bool cut_shows(const Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style) {
  const GLAYPAINT_Props * P = &c->painter->props;
  GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  const GMARK_CSS_Side ends[2] = {gmark_css_flow_block_side(&flow, false), gmark_css_flow_block_side(&flow, true)};
  const double zoom = glaypaint__used_zoom(style);
  const GLAY_FragmentTable * table = item_table(it);
  const bool collapsed = table && (table->collapsed || table->has_border); /* (it has no border of its own) */
  const bool own_clip = !glaypaint__is_keyword(gmark_css_computed_root(style, P->background_clip), "border-box");
  double w = 0;
  if (box_cloned(c, style)) {
    return false;
  }
  for (int e = 0; e < 2; e++) {
    if ((!collapsed && style_has_width(read_border_style(gmark_css_computed_root(style, P->border_style[ends[e]]))) &&
            glaypaint__read_length(gmark_css_computed_root(style, P->border_width[ends[e]]), zoom, 0, &w) && w > 0) ||
        (own_clip && !(glaypaint__read_length(gmark_css_computed_root(style, P->padding[ends[e]]), zoom, 0, &w) && w == 0))) {
      return true;
    }
  }
  for (int k = 0; k < 4; k++) {
    const GMARK_CSS_Value * h = value_at(gmark_css_computed_root(style, P->radius[k]), 0);
    if (!h || !glaypaint__read_length(h, zoom, 1, &w) || w > 0) {
      return true;
    }
  }
  return !glaypaint__is_keyword(gmark_css_computed_root(style, P->background_image), "none") ||
      !glaypaint__is_keyword(gmark_css_computed_root(style, P->box_shadow_offset), "none") || glaypaint__border_shape_active(c->painter, style);
}

/** Whether `box` is `of`, or the grid box of `of`, a table's wrapper box: the table's background and borders are on the grid box (CSS 2,
    17.4), so what is asked of the root's or the body's background is asked there. */
static bool box_or_grid(const GLAY_Box * box, const GLAY_Box * of);

/** Whether `box` is a box of the element of `of`: itself, its grid box, or another where the element has several (`continue: fragments`, or in
    what such boxes hold). A background that went to the canvas is drawn on none of them. */
static bool same_element(const GLAY_Box * box, const GLAY_Box * of) {
  return box_or_grid(box, of) || (box && of && glay_box_node(of) && glay_box_node(box) == glay_box_node(of) && !glay_box_anonymous(box) &&
                                     glay_box_pseudo(box) == GLAY_PSEUDO_NONE && glay_box_pseudo(of) == GLAY_PSEUDO_NONE);
}

static bool box_or_grid(const GLAY_Box * box, const GLAY_Box * of) {
  if (!box || !of) {
    return false;
  }
  return box == of || (glay_box_parent(box) == of && glay_box_node(box) && glay_box_node(box) == glay_box_node(of) &&
                       glay_box_pseudo(box) == GLAY_PSEUDO_NONE && glay_box_pseudo(of) == GLAY_PSEUDO_NONE && !glay_box_anonymous(box));
}

static GLAYPAINT_Result draw_decorations(Ctx * c, const GLAY_PaintItem * it) {
  const GLAY_Box * box = it->box;
  const GMARK_CSS_Computed_Style * style = item_style(c, it);
  const GLAYPAINT_Props * P = &c->painter->props;
  GLAYPAINT_Result r;
  Aff map, cmap = {1, 0, 0, 1, 0, 0};
  size_t cnode = 0;
  Rect border, gap;
  RRect outer;
  Side sides[4];
  double zoom, pad[4], bw[4];
  bool first = true, last = true, cloned = false, ok, own_group = false, shape_clip = false, native = false, drop;
  Piece * piece;
  double x0, y0, x1, y1, bw_full[4];
  const GMARK_CSS_Value * v;

  if (!box || !style || glay_box_force_hidden(box)) {
    return GLAYPAINT_OK;
  }
  piece = piece_find(c, box, it->copy, false);
  if (piece && piece->divided) {
    /* Each piece has its inline sides, and none is a stretch of a line. */
    piece = NULL;
  }
  if (piece) {
    first = c->places[c->at].seen == 0;
    last = c->places[c->at].seen + 1 == piece->count;
    piece->before = c->places[c->at].before;
  }
  if (!is_visible(c, style)) {
    return GLAYPAINT_OK;
  }
  const GLAY_FragmentTable * table = item_table(it);
  /* An empty cell that is hidden is as one with `visibility: hidden`: nothing of it is drawn, its outline neither. */
  if (table && table->empty_cell && hides_empty(c, style)) {
    return GLAYPAINT_OK;
  }
  GLAY_FragmentIndexEntry place;
  if (it->fragment && glay_fragment_index_find(c->index, it->fragment, &place) && place.past) {
    return outline_keep(c, it, style, NULL, 0); /* the box has ended before it, and only an outline goes round what is there of it */
  }
  /* In the collapsed model a table and its cells draw no border of their own, nor an image of one. */
  const bool collapsed = table && (table->collapsed || table->has_border);
  const bool over = collapsed && !table->collapsed && over_borders(c, box);
  zoom = glaypaint__used_zoom(style);
  map = c->map[it->node];
  if ((r = activate(c, it->node)) != GLAYPAINT_OK) {
    return r;
  }
  c->mask_box = box; /* what a `background-clip: text` layer of this box is cut to (text_mask) */

  /* The border box, rounded to device pixels by its edges. */
  x0 = glaypaint__snap(unit_px(it->rect.x));
  y0 = glaypaint__snap(unit_px(it->rect.y));
  x1 = glaypaint__snap(unit_px(it->rect.x) + unit_px(it->rect.width));
  y1 = glaypaint__snap(unit_px(it->rect.y) + unit_px(it->rect.height));
  border.x = x0;
  border.y = y0;
  border.w = dmax(0, x1 - x0);
  border.h = dmax(0, y1 - y0);
  /* A fieldset with a rendered legend (HTML, 15.3.13) has its background and borders drawn from `border_offset` down from
     the block-start edge of its box, and its border is not drawn behind the legend. */
  const bool legend_gap = fieldset_legend(it, &border, &gap);
  /* Of a box that was divided what is drawn is the undivided box, clipped to this piece of it. */
  Slice slice;
  const bool divided = it->fragment && slice_find(c, it->fragment, &it->rect, &border, &slice);
  if (divided && cut_shows(c, it, style)) {
    if ((r = style_radii(c, style, slice.whole, slice.width, slice.height, &outer)) != GLAYPAINT_OK || (r = slice_clip(c, &slice, map)) != GLAYPAINT_OK) {
      return r;
    }
    c->slice = slice;
  }
  else if ((r = style_radii(c, style, border, unit_px(it->rect.width), unit_px(it->rect.height), &outer)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = widget_draw(c, it, style, map, &border, &native)) != GLAYPAINT_OK) {
    return r;
  }
  drop = native || economy_drops(c, style);

  for (int k = 0; k < 4; k++) {
    const GMARK_CSS_Value * cv = gmark_css_computed_root(style, P->border_color[k]);
    sides[k].style = read_border_style(gmark_css_computed_root(style, P->border_style[k]));
    if (!glaypaint__read_length(gmark_css_computed_root(style, P->border_width[k]), zoom, 0, &bw[k])) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if (it->fragment && glay_fragment_frameset(it->fragment)) {
      sides[k].style = BS_NONE; /* a frameset has no border of CSS, as in both pinned browsers */
    }
    if (collapsed) {
      sides[k].style = BS_NONE;
    }
    if (!style_has_width(sides[k].style)) {
      bw[k] = 0;
    }
    const GMARK_CSS_Flow own = gmark_css_computed_flow(style);
    if (it->fragment && box_cloned(c, style) &&
        (((GMARK_CSS_Side)k == gmark_css_flow_block_side(&own, false) && glay_fragment_edge_unrepeated(it->fragment, false)) ||
            ((GMARK_CSS_Side)k == gmark_css_flow_block_side(&own, true) && glay_fragment_edge_unrepeated(it->fragment, true)))) {
      sides[k].style = BS_NONE; /* a break that a slice goes through repeats no edge */
      bw[k] = 0;
    }
    memset(sides[k].rgba, 0, sizeof sides[k].rgba);
    /* A side that is not drawn needs no color: the initial one is `currentcolor`, a system color to start with. */
    if (bw[k] > 0 && sides[k].style != BS_NONE && sides[k].style != BS_HIDDEN) {
      if ((r = take_forced(c, box, style, P->border_color[k], cv, sides[k].rgba, &ok)) != GLAYPAINT_OK) {
        return r;
      }
      if (!ok) {
        sides[k].style = BS_NONE;
      }
    }
  }

  if (collapsed && table->has_border) {
    const double x = unit_px(it->rect.x), y = unit_px(it->rect.y), w = unit_px(it->rect.width), h = unit_px(it->rect.height);
    const double edge[4] = {y, x + w, y + h, x};
    collapsed_widths(table->border, edge, &border, bw);
    for (int k = 0; c->slice.fragment && k < 4; k++) {
      if (c->slice.cut[k]) {
        const GLAY_FragmentTable * there = c->slice.end[k] ? glay_fragment_table(c->slice.end[k]) : NULL;
        bw[k] = there ? glaypaint__snap(unit_px(there->border[k])) : 0;
      }
    }
  }
  if (native) {
    /* The toolkit's picture is the whole of the border. */
    for (int k = 0; k < 4; k++) {
      sides[k].style = BS_NONE;
    }
  }
  memcpy(bw_full, bw, sizeof bw_full);
  /* box-decoration-break: a box broken over lines is drawn as one box that was cut (slice), or each piece whole (clone). */
  v = gmark_css_computed_root(style, c->painter->props.box_sizing); /* placeholder read keeps P used on every path */
  (void)v;
  if (!first || !last) {
    GMARK_CSS_Property_Id bdb = gmark_css_registry_find_property(c->painter->registry, "box-decoration-break", 20);
    cloned = bdb && glaypaint__is_keyword(gmark_css_computed_root(style, bdb), "clone");
    if (!cloned) {
      GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
      GMARK_CSS_Side start = gmark_css_flow_inline_side(&flow, false), end = gmark_css_flow_inline_side(&flow, true);
      /* The sides at a cut have no border, and the corners at it are square. */
      if (!first) {
        bw[start] = 0;
        sides[start].style = BS_NONE;
      }
      if (!last) {
        bw[end] = 0;
        sides[end].style = BS_NONE;
      }
      for (int k = 0; k < 4; k++) {
        sides[k].w = bw[k];
      }
      {
        bool cut_start = !first, cut_end = !last;
        for (int corner = 0; corner < 4; corner++) {
          /* Which sides a corner joins: TL top+left, TR top+right, BR bottom+right, BL bottom+left. */
          GMARK_CSS_Side a = corner == GLAYPAINT_TL || corner == GLAYPAINT_TR ? GMARK_CSS_SIDE_TOP : GMARK_CSS_SIDE_BOTTOM;
          GMARK_CSS_Side b = corner == GLAYPAINT_TL || corner == GLAYPAINT_BL ? GMARK_CSS_SIDE_LEFT : GMARK_CSS_SIDE_RIGHT;
          bool square = (cut_start && (a == start || b == start)) || (cut_end && (a == end || b == end));
          if (square) {
            c->square_corners |= 1u << corner;
          }
        }
        /* The radii again with the cut corners square before the overlapping curves are scaled down: a corner this piece does not
           have takes no room from one it has. */
        r = style_radii(c, style, outer.r, unit_px(it->rect.width), unit_px(it->rect.height), &outer);
        c->square_corners = 0;
        if (r != GLAYPAINT_OK) {
          return r;
        }
      }
    }
  }
  for (int k = 0; k < 4; k++) {
    sides[k].w = bw[k];
  }

  /* Partial borders: the stretches of each side that are drawn. */
  glaypaint__partial_free(c->painter, &c->partial_data);
  c->partial = NULL;
  {
    double rx[4], ry[4];
    for (int k = 0; k < 4; k++) {
      rx[k] = outer.c[k].rx;
      ry[k] = outer.c[k].ry;
    }
    if ((r = glaypaint__partial_read(c->painter, style, zoom, outer.r.w, outer.r.h, rx, ry, &c->partial_data)) != GLAYPAINT_OK) {
      return r;
    }
    for (int k = 0; k < 4; k++) {
      if (c->partial_data.limited[k]) {
        c->partial = &c->partial_data;
      }
    }
  }

  c->area_sides = sides;
  c->area_outer = &outer;
  c->area_map = map;
  GLAYPAINT_BoxGeometry area_shape;
  c->area_shape = NULL;
  if (box != c->root_box && glaypaint__border_shape_active(c->painter, style)) {
    geometry_make(c, it, style, &outer, bw, zoom, &area_shape);
    c->area_shape = &area_shape;
    c->area_shape_width = glaypaint__border_shape_width(c->painter, style, bw);
  }
  double hidden[4] = {0, 0, 0, 0};
  if (!over && !legend_gap && !(box != c->root_box && glaypaint__border_shape_active(c->painter, style))) {
    under_border(c, style, &outer, sides, hidden);
  }

  /* The outer shadows are drawn immediately below the background (CSS Borders 4, "Layering, Layout, and Other Details"). */
  if (!over && !c->canvas_only && (r = draw_box_shadows(c, it, style, &outer, bw, bw_full, zoom, map, first, last, cloned, false)) != GLAYPAINT_OK) {
    return r;
  }

  /* `border-shape`: the background is painted inside the area the shape encloses (CSS Borders 4, "Border Shaping"). What the shape does
     to the box's shadows and to the clip of its overflow is not drawn: it is refused by name. */
  /* A background cut to the border area alone is cut to the shape's border, which goes past what the shape encloses. */
  if (box != c->root_box && glaypaint__border_shape_active(c->painter, style) && !border_area_only(c, style)) {
    GLAYPAINT_Surface surface;
    GLAYPAINT_BoxGeometry geometry;
    surface_make(c, map, &surface);
    geometry_make(c, it, style, &outer, bw, zoom, &geometry);
    if ((r = glaypaint__border_shape_clip(&surface, &geometry, &shape_clip)) != GLAYPAINT_OK) {
      return r;
    }
  }

  /* `background-blend-mode`: the color and the layers of an element's own background blend with each other, and with nothing behind
     the element, so they are one isolated group (Compositing and Blending 1, "background-blend-mode"). */
  if (!(same_element(box, c->root_box) ? c->root_propagates : same_element(box, c->body)) && !glaypaint__is_keyword(gmark_css_computed_root(style, P->background_image), "none") &&
      glaypaint__bbm_active(c->painter, style)) {
    GLAYPAINT_GroupEffect plain;
    memset(&plain, 0, sizeof plain);
    plain.opacity = 1.0;
    if ((r = count_item(c)) != GLAYPAINT_OK || (r = glaypaint__group_push(c->list, &plain)) != GLAYPAINT_OK) {
      return r;
    }
    own_group = true;
  }

  /* The background color, in the area background-clip names. The root's goes to the canvas, and the body's when it went too. */
  {
    double rgba[4];
    const GMARK_CSS_Value * bg = gmark_css_computed_root(style, P->background_color);
    bool propagated = same_element(box, c->root_box) ? c->root_propagates : same_element(box, c->body);
    if (!propagated && (r = take_forced(c, box, style, P->background_color, bg, rgba, &ok)) != GLAYPAINT_OK) {
      return r;
    }
    if (!propagated && !drop && ok && rgba[3] > 0) {
      const GMARK_CSS_Value * lastv = color_clip(c, style);
      const bool with_border = border_area_and_text(lastv);
      if (with_border || glaypaint__is_keyword(lastv, "text")) {
        /* The color is cut to the text, as a layer is (layer.c): the border box in a group of its own, cut by the text's geometry. */
        TextColor tc;
        GLAYPAINT_Surface surface;
        tc.c = c;
        tc.outer = &outer;
        tc.rgba = rgba;
        tc.map = map;
        surface_make(c, map, &surface);
        c->mask_box = box;
        r = with_border ? glaypaint__area_clipped(&surface, surface.clip_border_text, paint_text_color, &tc)
                        : glaypaint__text_clipped(&surface, paint_text_color, &tc);
        if (r != GLAYPAINT_OK) {
          return r;
        }
      }
      else if (glaypaint__is_keyword(lastv, "border-area") && c->area_shape) {
        GLAYPAINT_Surface surface;
        bool drawn = false;
        surface_make(c, map, &surface);
        if ((r = glaypaint__border_shape_draw(&surface, c->area_shape, c->area_shape_width, rgba, &drawn)) != GLAYPAINT_OK) {
          return r;
        }
      }
      else if (glaypaint__is_keyword(lastv, "border-area")) {
        /* The area the border paints (CSS Backgrounds 4, background-clip), whatever its colors: the border drawn in the background's
         * color, with the gap of a double, the holes of dots and dashes, and no side that is none or hidden. A groove, a ridge, an
         * inset and an outset paint both of their halves, which together are the whole band. */
        Side area_sides[4];
        for (int k = 0; k < 4; k++) {
          area_sides[k] = sides[k];
          memcpy(area_sides[k].rgba, rgba, sizeof area_sides[k].rgba);
        }
        area_styles(area_sides);
        c->border_once = true;
        r = draw_border(c, map, &outer, area_sides);
        c->border_once = false;
        if (r != GLAYPAINT_OK) {
          return r;
        }
      }
      else {
        double ins[4] = {hidden[0], hidden[1], hidden[2], hidden[3]};
        GSHGEOM_Path * path = NULL;
        RRect area;
        bool ported = false;
        if (over || glaypaint__is_keyword(lastv, "padding-box") || glaypaint__is_keyword(lastv, "content-box")) {
          for (int k = 0; k < 4; k++) {
            ins[k] = bw[k];
          }
        }
        if (glaypaint__is_keyword(lastv, "content-box")) {
          /* The padding layout used, so that a percentage (of the containing block's width) is already a length. */
          double exact[4];
          used_padding(c, it, &outer, bw, pad, exact);
          for (int k = 0; k < 4; k++) {
            ins[k] += pad[k];
          }
        }
        area = rrect_inset(&outer, ins);
        if (color_scrolls(c, style)) {
          GLAYPAINT_BoxGeometry scrolled;
          geometry_make(c, it, style, &outer, bw, zoom, &scrolled);
          GLAYPAINT_Surface surface;
          double port[4];
          surface_make(c, map, &surface);
          if (scrolled.scroll_container) {
            /* A border is not in the scrollport: one that hides the color is over it, and what would show it has none under it. */
            for (int k = 0; k < 4; k++) {
              ins[k] = hidden[k] > 0 ? ins[k] : dmax(ins[k], bw[k]);
            }
            area = rrect_inset(&outer, ins);
          }
          if (scrolled.scroll_container && scrolled.local_ok && glaypaint__whole_port(surface.map, scrolled.scrollport, port)) {
            /* It scrolls with the box, so that the scrollport cuts it, at whole pixels. */
            Slice cut;
            memset(&cut, 0, sizeof cut);
            for (int k = 0; k < 4; k++) {
              cut.cut[k] = !(bw[k] > 0);
            }
            cut.whole = outer.r;
            cut.piece.x = port[0];
            cut.piece.y = port[1];
            cut.piece.w = port[2];
            cut.piece.h = port[3];
            if ((r = slice_clip(c, &cut, map)) != GLAYPAINT_OK) {
              return r;
            }
            ported = true;
          }
        }
        if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
          return r;
        }
        if ((r = path_add_rrect(path, &area)) != GLAYPAINT_OK) {
          gshgeom_path_destroy(path);
          return r;
        }
        if ((r = fill_path(c, path, GSHGEOM_FILL_NONZERO, rgba, map)) != GLAYPAINT_OK || (ported && (r = clip_pop(c)) != GLAYPAINT_OK)) {
          return r;
        }
      }
    }
  }

  /* The background layers (images and gradients), over the color and under the border. The root's, or the body's when the root
     has none, are the canvas's: they are drawn here, in the root's box, over the whole canvas. */
  {
    bool canvas = box_or_grid(box, c->root_box) && c->canvas_style;
    if ((canvas || !(same_element(box, c->root_box) ? c->root_propagates : same_element(box, c->body))) && (canvas || !drop)) {
      GLAYPAINT_Surface surface;
      GLAYPAINT_BoxGeometry geometry;
      if (canvas) {
        /* The canvas is the viewport's, whatever the root is drawn under (CSS Transforms 1, "transform-property": the canvas
           background of a transformed root is not transformed): its layers are positioned against the root's box where it is
           with no transform of its own, in the chain without the root's own transform nodes. */
        cnode = c->page ? 0 : canvas_node(c, it); /* (what is on a page is under a clip at the page area, which the canvas goes past) */
        cmap = c->map[cnode];
        if (c->slice.fragment && (r = clip_pop(c)) != GLAYPAINT_OK) {
          return r; /* (no group is open in it: the root's own background is on the canvas) */
        }
        if ((r = activate(c, cnode)) != GLAYPAINT_OK) {
          return r;
        }
      }
      surface_make(c, canvas ? cmap : map, &surface);
      surface.animation_style = canvas ? style : NULL; /* only the root's image-animation reaches the canvas */
      if (canvas && c->page) {
        /* "It remains, however, positioned with respect to the root element or page area as usual" (CSS Paged Media 3), which for
           `background-attachment: fixed` is the page area. */
        const GLAY_Fragment * whole = glay_layout_result_fragment(c->result);
        const GLAY_LogicalOffset from = glay_fragment_child_offset(whole, 0); /* (the root element is on the page, so the page area is there) */
        const GLAY_LogicalSize size = glay_fragment_size(glay_fragment_child(whole, 0));
        const bool lines = glay_fragment_flow(glay_fragment_child(whole, 0))->writing_mode == GMARK_CSS_WRITING_MODE_HORIZONTAL_TB;
        const Aff at = {1, 0, 0, 1, unit_px(from.inline_offset), unit_px(from.block_offset)};
        memcpy(&surface.root_map, &at, sizeof surface.root_map);
        surface.viewport_w = unit_px(lines ? size.inline_size : size.block_size);
        surface.viewport_h = unit_px(lines ? size.block_size : size.inline_size);
      }
      if (canvas && divided && !box_cloned(c, style)) {
        /* They lie against the undivided root, on every page, and cover the page beyond this piece of it. */
        const Slice was = c->slice;
        RRect undivided;
        c->slice = slice;
        if ((r = style_radii(c, style, slice.whole, slice.width, slice.height, &undivided)) != GLAYPAINT_OK) {
          return r;
        }
        geometry_make(c, it, c->canvas_style, &undivided, bw, zoom, &geometry);
        geometry.cut_to_piece = false;
        c->slice = was;
      }
      else {
        geometry_make(c, it, canvas ? c->canvas_style : style, &outer, bw, zoom, &geometry);
      }
      geometry.first = first;
      geometry.last = last;
      geometry.sliced = (!first || !last) && !cloned;
      memcpy(geometry.bw_full, bw_full, sizeof bw_full);
      if (geometry.sliced) {
        /* The positioning area is the unbroken box. */
        Rect whole;
        piece_whole(c, it, style, &outer.r, &whole);
        geometry.whole.x = whole.x;
        geometry.whole.y = whole.y;
        geometry.whole.w = whole.w;
        geometry.whole.h = whole.h;
      }
      geometry.is_root = box_or_grid(box, c->root_box);
      geometry.inside_borders = over;
      memcpy(geometry.hidden, hidden, sizeof hidden);
      if (canvas) {
        /* The canvas is the viewport, in the box's own space. What is above the root is a scroll, which is a shift, and a zoom of
           the viewport as a whole; a chain that turns, or that is flat, cannot be here (its transform nodes are the root's own,
           which `canvas_node` left out), so that is an error of the caller. */
        if (cmap.b != 0 || cmap.c != 0 || cmap.a == 0 || cmap.d == 0) {
          r = GLAYPAINT_ERR_INTERNAL;
        }
        else {
          double x0c = (c->canvas.r.x - cmap.e) / cmap.a, y0c = (c->canvas.r.y - cmap.f) / cmap.d;
          geometry.canvas = true;
          round_rect_of(&c->canvas, &geometry.canvas_area);
          geometry.canvas_area.r.x = x0c;
          geometry.canvas_area.r.y = y0c;
          geometry.canvas_area.r.w = c->canvas.r.w / cmap.a;
          geometry.canvas_area.r.h = c->canvas.r.h / cmap.d;
          for (int k = 0; k < 4; k++) {
            geometry.canvas_area.c[k].rx /= cmap.a;
            geometry.canvas_area.c[k].ry /= cmap.d;
            geometry.canvas_area.ax[k] = (geometry.canvas_area.ax[k] - cmap.e) / cmap.a;
            geometry.canvas_area.ay[k] = (geometry.canvas_area.ay[k] - cmap.f) / cmap.d;
          }
          r = glaypaint__draw_layers(&surface, &geometry);
        }
        if (r == GLAYPAINT_OK) {
          r = activate(c, it->node);
        }
        if (r == GLAYPAINT_OK && c->slice.fragment) {
          r = slice_clip(c, &c->slice, map);
        }
      }
      else {
        if (c->area_shape) {
          geometry.shape_reaches = glaypaint__border_shape_reach(&surface, c->area_shape, c->area_shape_width, &geometry.shape_reach);
        }
        r = glaypaint__draw_layers(&surface, &geometry);
      }
      if (r != GLAYPAINT_OK) {
        return r;
      }
    }
  }

  if (own_group && (r = glaypaint__group_pop(c->list)) != GLAYPAINT_OK) {
    return r;
  }
  if (shape_clip) {
    GLAYPAINT_Surface surface;
    surface_make(c, map, &surface);
    if ((r = glaypaint__clip_pop(&surface)) != GLAYPAINT_OK) {
      return r;
    }
  }
  if (c->canvas_group && box_or_grid(box, c->root_box)) {
    /* The canvas's color and layers are done; the root's border and the rest are drawn over the group, in the chain's clips. */
    if ((r = canvas_group_end(c)) != GLAYPAINT_OK || (r = activate(c, it->node)) != GLAYPAINT_OK) {
      return r;
    }
  }

  if (c->canvas_only) {
    const bool sliced = c->slice.fragment != NULL;
    memset(&c->slice, 0, sizeof c->slice);
    return sliced ? clip_pop(c) : GLAYPAINT_OK;
  }

  /* The inner shadows are drawn immediately above the background, under the border and its image. */
  if ((r = draw_box_shadows(c, it, style, &outer, bw, bw_full, zoom, map, first, last, cloned, true)) != GLAYPAINT_OK) {
    return r;
  }

  GLAYPAINT_BoxGeometry geometry;
  bool shaped = false;
  double shape_width = 0;
  {
    GLAYPAINT_Surface surface;
    bool image_drawn = false;
    surface_make(c, map, &surface);
    geometry_make(c, it, style, &outer, bw, zoom, &geometry);
    if (box != c->root_box && glaypaint__border_shape_active(c->painter, style)) {
      /* A border is painted solid along a shape, whatever its style, in the color of the relevant side (CSS Borders 4, "Determining the
         Relevant Side"), as the one browser that draws `border-shape` has it. */
      const double width = glaypaint__border_shape_width(c->painter, style, bw);
      GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
      GMARK_CSS_Side order[4] = {gmark_css_flow_block_side(&flow, false), gmark_css_flow_inline_side(&flow, false), gmark_css_flow_block_side(&flow, true),
          gmark_css_flow_inline_side(&flow, true)};
      int side = (int)order[0];
      for (int k = 0; k < 4; k++) {
        if (sides[(int)order[k]].style != BS_NONE) {
          side = (int)order[k];
          break;
        }
      }
      if (sides[side].style == BS_NONE) {
        /* No side has a style, and two shapes are filled all the same, in the block-start color (no width is drawn for one). */
        bool ok;
        if ((r = take_forced(c, box, style, P->border_color[side], gmark_css_computed_root(style, P->border_color[side]), sides[side].rgba, &ok)) != GLAYPAINT_OK) {
          return r;
        }
      }
      if ((r = glaypaint__border_shape_draw(&surface, &geometry, width, sides[side].rgba, &image_drawn)) != GLAYPAINT_OK) {
        return r;
      }
      shaped = image_drawn;
      shape_width = width;
    }
    else if (!collapsed && (r = glaypaint__draw_border_image(&surface, &geometry, &image_drawn)) != GLAYPAINT_OK) {
      return r;
    }
    if (!image_drawn) {
      if (legend_gap && (r = clip_around(c, &gap, &border, map)) != GLAYPAINT_OK) {
        return r;
      }
      if ((r = draw_border(c, map, &outer, sides)) != GLAYPAINT_OK) {
        return r;
      }
      if (legend_gap && (r = clip_pop(c)) != GLAYPAINT_OK) {
        return r;
      }
    }
    c->partial = NULL; /* an outline is drawn whole whatever the border is, and so are the lines at the parent's */
    if (!image_drawn && !collapsed && (r = draw_boundary(c, it, style, map, &outer, bw, sides)) != GLAYPAINT_OK) {
      return r;
    }
  }
  if (c->slice.fragment) {
    memset(&c->slice, 0, sizeof c->slice);
    if ((r = clip_pop(c)) != GLAYPAINT_OK) {
      return r;
    }
  }
  if ((r = draw_scrollbars(c, it->fragment, style, map, &outer, bw)) != GLAYPAINT_OK) {
    return r;
  }
  /* An initial letter's glyphs belong to its box, not to a line of the block's text. */
  {
    const size_t before = c->painter->tag ? gshscene_list_count(c->list) : 0;
    if ((r = glaypaint__text_letter(c->text, it)) != GLAYPAINT_OK) {
      return r;
    }
    if (c->painter->tag &&
        ((r = glaypaint__text_settle(c->text)) != GLAYPAINT_OK ||
         (r = tag_from(c->list, before, tag_of(c, it->box, GLAYPAINT_TAG_CONTENT, it->copy != 0 || it->again))) != GLAYPAINT_OK)) {
      return r;
    }
  }

  /* The outline is drawn with the others of its group, after the content. */
  return outline_keep(c, it, style, shaped ? &geometry : NULL, shape_width);
}

/** `mid` grown by `g` (shrunk, when negative), a square corner staying square at 0 and a round one keeping its center. */
static RRect grown(const RRect * mid, double g) {
  RRect rr = *mid;
  rr.r.x -= g;
  rr.r.y -= g;
  rr.r.w = dmax(0, mid->r.w + 2 * g);
  rr.r.h = dmax(0, mid->r.h + 2 * g);
  for (int k = 0; k < 4; k++) {
    radii_moved(mid, k, g, g, &rr.c[k].rx, &rr.c[k].ry);
  }
  return rr;
}

/** The band between `mid` grown by `outer` and `mid` shrunk by `inner`. */
static GLAYPAINT_Result focus_band(Ctx * c, Aff map, const RRect * mid, double outer, double inner, const double rgba[4]) {
  GSHGEOM_Path * path = NULL;
  GSHGEOM_Fill_Rule rule;
  RRect a = grown(mid, outer), b = grown(mid, -inner);
  GLAYPAINT_Result r;
  if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = path_add_band(path, &a, &b, &rule)) != GLAYPAINT_OK) {
    gshgeom_path_destroy(path);
    return r;
  }
  return fill_path(c, path, rule, rgba, map);
}

/** The used `outline-offset`, device pixels. `inset` is the negative of the outline's width (CSS UI 4). */
static bool read_outline_offset(const GMARK_CSS_Computed_Style * style, const GLAYPAINT_Props * P, double zoom, double width, double * offset) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, P->outline_offset);
  if (glaypaint__is_keyword(v, "inset")) {
    *offset = -width;
    return true;
  }
  return glaypaint__read_length(v, zoom, 0, offset);
}

/**
 * The ring of `outline-style: auto`, which CSS UI 4 leaves to the user agent: Chromium's, as measured on the recordings
 * (tools/pixels/PROBES.md section 11). Its width is not the outline's: a band 2 CSS pixels wide down the border edge, grown by
 * the offset and, where all four sides have a border, pulled in by one pixel (or the width of the thinnest border, if less);
 * under it a white band of 1 pixel outside the band (and as far in as the middle of it), so that it shows on a dark page. Its corners are
 * the box's, or 3 pixels at the middle of the band where the box has none. With `outline-offset: inset` the outside of the white band is on
 * the border edge, so that all of it is inside the box (CSS UI 4).
 */
static GLAYPAINT_Result draw_focus_ring(Ctx * c, const Outline * o, const GMARK_CSS_Computed_Style * style, const Rect * border,
    const RRect * base, double offset, const double rgba[4]) {
  static const double white[4] = {1, 1, 1, 1};
  const GLAYPAINT_Props * P = &c->painter->props;
  double zoom = glaypaint__used_zoom(style), u = c->ratio, thinnest = 0, expand;
  Aff map = c->map[o->node];
  RRect mid;
  GLAYPAINT_Result r;
  for (int k = 0; k < 4; k++) {
    double bw;
    if (!glaypaint__read_length(gmark_css_computed_root(style, P->border_width[k]), zoom, 0, &bw)) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if (read_border_style(gmark_css_computed_root(style, P->border_style[k])) == BS_NONE) {
      bw = 0;
    }
    thinnest = k == 0 || bw < thinnest ? bw : thinnest;
  }
  expand = glaypaint__is_keyword(gmark_css_computed_root(style, P->outline_offset), "inset") ? -2 * u : offset - dmin(thinnest, u);
  mid = *base;
  mid.r.x = border->x - expand;
  mid.r.y = border->y - expand;
  mid.r.w = border->w + 2 * expand;
  mid.r.h = border->h + 2 * expand;
  if (mid.r.w < 0 || mid.r.h < 0) {
    return GLAYPAINT_OK;
  }
  for (int k = 0; k < 4; k++) {
    bool round = base->c[k].rx > 0 && base->c[k].ry > 0;
    if (round) {
      radii_moved(base, k, expand, expand, &mid.c[k].rx, &mid.c[k].ry);
    }
    else {
      mid.c[k].rx = mid.c[k].ry = 3 * u;
    }
  }
  /* The white band, from 2 pixels outside the middle of the ring to the middle, then the ring: 1 pixel each side of the middle. */
  if ((r = focus_band(c, map, &mid, 2 * u, 0, white)) != GLAYPAINT_OK) {
    return r;
  }
  return focus_band(c, map, &mid, u, u, rgba);
}

static GLAYPAINT_Result draw_outline(Ctx * c, const Outline * o) {
  const GMARK_CSS_Computed_Style * style = o->style;
  const GLAYPAINT_Props * P = &c->painter->props;
  double zoom, width, offset, rgba[4];
  GLAYPAINT_Result r;
  bool ok;
  Rect border;
  RRect base, outline;
  Side sides[4];
  BorderStyle bs;
  bool focus;
  double x0, y0, x1, y1;
  if (!style || glay_box_force_hidden(o->box) || !is_visible(c, style)) {
    return GLAYPAINT_OK;
  }
  focus = glaypaint__is_keyword(gmark_css_computed_root(style, P->outline_style), "auto");
  bs = focus ? BS_SOLID : read_border_style(gmark_css_computed_root(style, P->outline_style));
  zoom = glaypaint__used_zoom(style);
  if (!glaypaint__read_length(gmark_css_computed_root(style, P->outline_width), zoom, 0, &width) ||
      !read_outline_offset(style, P, zoom, width, &offset)) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  {
    /* `auto`, with an outline-style that is not `auto`, computes to currentcolor (CSS UI 4, outline-color). */
    const GMARK_CSS_Value * cv = gmark_css_computed_root(style, P->outline_color);
    GMARK_CSS_Value current;
    if (glaypaint__is_keyword(cv, "auto")) {
      memset(&current, 0, sizeof current);
      current.kind = GMARK_CSS_VAL_KEYWORD;
      current.text.data = "currentcolor";
      current.text.length = 12;
      cv = &current;
    }
    if ((r = take_forced(c, o->box, style, P->outline_color, cv, rgba, &ok)) != GLAYPAINT_OK || !ok) {
      return r;
    }
  }
  if ((r = activate(c, o->node)) != GLAYPAINT_OK) {
    return r;
  }
  if (o->shaped) {
    /* The outline follows the shape (CSS Borders 4, "border-shape"): outside the stroke of a single one, outside the outer of two. */
    GLAYPAINT_Surface surface;
    bool drawn = false;
    surface_make(c, c->map[o->node], &surface);
    r = glaypaint__border_shape_outline(&surface, &o->geometry, offset, o->shape_width / 2, width, bs == BS_DOUBLE,
        bs == BS_DASHED ? GLAYPAINT_OUTLINE_DASHED : bs == BS_DOTTED ? GLAYPAINT_OUTLINE_DOTTED : GLAYPAINT_OUTLINE_SOLID, rgba, &drawn);
    if (r != GLAYPAINT_OK || drawn) {
      return r;
    }
  }
  x0 = glaypaint__snap(unit_px(o->rect.x));
  y0 = glaypaint__snap(unit_px(o->rect.y));
  x1 = glaypaint__snap(unit_px(o->rect.x) + unit_px(o->rect.width));
  y1 = glaypaint__snap(unit_px(o->rect.y) + unit_px(o->rect.height));
  border.x = x0;
  border.y = y0;
  border.w = dmax(0, x1 - x0);
  border.h = dmax(0, y1 - y0);
  if ((r = style_radii(c, style, border, unit_px(o->rect.width), unit_px(o->rect.height), &base)) != GLAYPAINT_OK) {
    return r;
  }
  if (focus) {
    return draw_focus_ring(c, o, style, &border, &base, offset, rgba);
  }
  /* The outline's outer edge is the border edge grown by the offset and the width, its corners grown with it (CSS UI 4). */
  outline = base;
  outline.r.x = border.x - offset - width;
  outline.r.y = border.y - offset - width;
  outline.r.w = border.w + 2 * (offset + width);
  outline.r.h = border.h + 2 * (offset + width);
  /* A large negative offset leaves the outside at twice the width, in each dimension on its own. */
  if (outline.r.w < 2 * width) {
    outline.r.x = glaypaint__snap(border.x + border.w / 2 - width);
    outline.r.w = 2 * width;
  }
  if (outline.r.h < 2 * width) {
    outline.r.y = glaypaint__snap(border.y + border.h / 2 - width);
    outline.r.h = 2 * width;
  }
  for (int k = 0; k < 4; k++) {
    radii_moved(&base, k, offset + width, offset + width, &outline.c[k].rx, &outline.c[k].ry);
    sides[k].style = bs;
    sides[k].w = width;
    memcpy(sides[k].rgba, rgba, sizeof rgba);
  }
  return draw_border(c, c->map[o->node], &outline, sides);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The canvas and what is not drawn                                                                                   */
/* ---------------------------------------------------------------------------------------------------------------- */

/** The box of the document's body in the root's box `in`: its child, or in a root that is a table, in the anonymous parts round it, or in one with
    fragment boxes, the first in what those show. */
static const GLAY_Box * body_box(const GLAY_StyledTree * t, const GLAY_Box * root) {
  const GLAY_Box * content = glay_box_fragment_content(root);
  const GLAY_Box * k = glay_box_first_child(content ? content : root);
  if (!t->kind || !t->html_name) {
    return NULL;
  }
  while (k) {
    const GLAY_Node node = glay_box_node(k);
    const bool through = glay_box_anonymous(k) || (node == glay_box_node(root) && glay_box_pseudo(k) == GLAY_PSEUDO_NONE);
    const char * name;
    if (!through && node && glay_box_pseudo(k) == GLAY_PSEUDO_NONE && t->kind(t->user, node) == GLAY_NODE_ELEMENT &&
        (name = t->html_name(t->user, node)) && strcmp(name, "body") == 0) {
      return k;
    }
    if (through && glay_box_first_child(k)) {
      k = glay_box_first_child(k);
      continue;
    }
    while (k && k != root && !glay_box_next_sibling(k)) {
      k = glay_box_parent(k);
    }
    k = !k || k == root ? NULL : glay_box_next_sibling(k);
  }
  return NULL;
}

/** Whether any containment is asked of the element of `style`: on the root or on body it keeps body's background off the canvas
    (CSS Containment 2, "Containment": propagation from body is disabled when the html or the body element has any). */
static bool contained(const Ctx * c, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Property_Id id = gmark_css_registry_find_property(c->painter->registry, "contain", 7);
  return id && !glaypaint__is_keyword(gmark_css_computed_root(style, id), "none");
}

static GLAYPAINT_Result canvas_color(Ctx * c, const GLAY_PaintItem * it, double rgba[4], bool * have) {
  const GMARK_CSS_Computed_Style * style = it->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL;
  GLAYPAINT_Result r;
  bool ok = false;
  *have = false;
  c->root_box = it->box;
  if (!style) {
    return GLAYPAINT_OK;
  }
  if ((r = take_forced(c, it->box, style, c->painter->props.background_color, gmark_css_computed_root(style, c->painter->props.background_color), rgba, &ok)) != GLAYPAINT_OK) {
    return r;
  }
  c->root_propagates = true; /* the root's background is the canvas's, whatever it is */
  /* The root's own layers are the canvas's, with a color or without. */
  if (!glaypaint__is_keyword(gmark_css_computed_root(style, c->painter->props.background_image), "none")) {
    c->canvas_style = style;
  }
  if (ok && rgba[3] > 0) {
    *have = true;
    return GLAYPAINT_OK;
  }
  /* A root with no background at all (a transparent color and no image) hands the canvas to its body (CSS Backgrounds 3,
     2.11.2), an HTML document only. */
  if (!c->canvas_style && c->painter->tree && !contained(c, style)) {
    const GLAY_Box * k = body_box(c->painter->tree, it->box);
    const GMARK_CSS_Computed_Style * ks = k ? (const GMARK_CSS_Computed_Style *)glay_box_style(k) : NULL;
    if (ks && !contained(c, ks)) {
      c->body = k;
      if (!glaypaint__is_keyword(gmark_css_computed_root(ks, c->painter->props.background_image), "none")) {
        c->canvas_style = ks;
      }
      if ((r = take_forced(c, k, ks, c->painter->props.background_color, gmark_css_computed_root(ks, c->painter->props.background_color), rgba, &ok)) != GLAYPAINT_OK) {
        return r;
      }
      {
        /* The canvas takes the root's `forced-color-adjust`, not body's (Color Adjust 1: it propagates to the viewport from the root
           alone): a body that opted out of an adjusted root does not color the canvas. */
        GMARK_CSS_Forced_Color root_forced;
        double canvas[4];
        memset(&root_forced, 0, sizeof root_forced);
        if (ok && gmark_css_computed_forced_colors(style) &&
            gmark_css_computed_forced_color(style, NULL, c->painter->props.background_color, &root_forced) == GMARK_CSS_OK && root_forced.forced &&
            glaypaint__system_color(c->painter, style, "Canvas", glaypaint__dark(style), canvas)) {
          double raw[4] = {canvas[0] * 255.0, canvas[1] * 255.0, canvas[2] * 255.0, rgba[3]};
          glaypaint__quantize_color(raw, rgba);
        }
      }
      *have = ok && rgba[3] > 0;
    }
  }
  return GLAYPAINT_OK;
}

/**
 * The canvas's color: the root's (or the body's, which it hands the canvas to), and where there is none the canvas is the system color
 * `Canvas` of the root's used color scheme (Color Adjust 1, 2.3: "the canvas background... the UA's default is Canvas"), which is white
 * in the light scheme.
 */
/**
 * Whether a backdrop filter of the page reads the default canvas. Both browsers filter the white of their window there, which the
 * painter otherwise leaves to the sink; a page that also blends keeps it left out, since neither browser blends with it.
 */
static GLAYPAINT_Result backdrop_reads_canvas(const Ctx * c, bool * out) {
  const GMARK_CSS_Property_Id backdrop = gmark_css_registry_find_property(c->painter->registry, "backdrop-filter", 15);
  const GMARK_CSS_Property_Id blend = gmark_css_registry_find_property(c->painter->registry, "mix-blend-mode", 14);
  bool reads = false;
  for (size_t i = 0, n = glay_paint_list_count(c->plist); i < n; i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(c->plist, i);
    const GMARK_CSS_Computed_Style * style = it->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL;
    bool initial = true;
    if (!style) {
      continue;
    }
    if (blend && gmark_css_computed_is_initial_status(style, blend, &initial) == GMARK_CSS_OK && !initial &&
        !glaypaint__is_keyword(gmark_css_computed_root(style, blend), "normal")) {
      *out = false;
      return GLAYPAINT_OK;
    }
    initial = true;
    if (backdrop && gmark_css_computed_is_initial_status(style, backdrop, &initial) == GMARK_CSS_OK && !initial &&
        !glaypaint__is_keyword(gmark_css_computed_root(style, backdrop), "none")) {
      reads = true;
    }
    if (!reads && it->kind == GLAY_PAINT_CONTENT && !glay_box_pseudo(it->box) && glay_box_node(it->box)) {
      const GLAYPAINT_Result r = glaypaint__svg_backdrops(c->painter, glay_box_node(it->box), &reads);
      if (r != GLAYPAINT_OK) {
        return r;
      }
    }
  }
  *out = reads;
  return GLAYPAINT_OK;
}

static GLAYPAINT_Result canvas_source(Ctx * c, const GLAY_PaintItem * it, double rgba[4], bool * have, bool * fallback) {
  GLAYPAINT_Result r = canvas_color(c, it, rgba, have);
  *fallback = false;
  const GMARK_CSS_Computed_Style * style = it->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL;
  if (r == GLAYPAINT_OK && style && economy_drops(c, style)) {
    /* A print without background graphics leaves the page's background out: the canvas is the paper's. */
    *have = false;
    c->canvas_style = NULL;
  }
  if (r != GLAYPAINT_OK || *have || !style) {
    return r;
  }
  /* A frame's document lies on what is behind the frame: where its canvas is to be opaque the frame is filled first (svgdoc.c). */
  if (!c->painter->framed && glaypaint__system_color(c->painter, style, "Canvas", glaypaint__dark(style), rgba)) {
    double raw[4] = {rgba[0] * 255.0, rgba[1] * 255.0, rgba[2] * 255.0, rgba[3]};
    glaypaint__quantize_color(raw, rgba);
    /* A white canvas is the page the scene is composited on: it is left to the sink, so that a blend with nothing behind it stays so. */
    bool reads = false;
    if (rgba[0] == 1 && rgba[1] == 1 && rgba[2] == 1 && rgba[3] == 1 && (r = backdrop_reads_canvas(c, &reads)) != GLAYPAINT_OK) {
      return r;
    }
    *have = rgba[3] > 0 && (!(rgba[0] == 1 && rgba[1] == 1 && rgba[2] == 1 && rgba[3] == 1) || reads);
    *fallback = *have;
  }
  return GLAYPAINT_OK;
}

/** A rectangle of the list, its edges on device pixels. */
static Rect rect_device(const GLAY_PhysicalRect * rect) {
  return snapped(unit_px(rect->x), unit_px(rect->y), unit_px(rect->width), unit_px(rect->height));
}

static GLAYPAINT_Result draw_canvas(Ctx * c, const GLAY_PaintItem * it);

/** The canvas of a page, all at once: what the root element's style does to its group does nothing to the page's background, which it is. */
static GLAYPAINT_Result draw_page_canvas(Ctx * c, const GLAY_PaintItem * it) {
  const size_t own = c->page_at == SIZE_MAX ? 0 : c->page_at;
  GLAYPAINT_Result r = draw_canvas(c, it);
  for (size_t i = 0, n = glay_paint_list_count(c->plist); r == GLAYPAINT_OK && c->canvas_style && i < n; i++) {
    const GLAY_PaintItem * at = glay_paint_list_item(c->plist, i);
    if (at->kind == GLAY_PAINT_DECORATIONS && at->box == c->root_box && at->page == own) {
      c->canvas_only = true;
      r = draw_decorations(c, at);
      c->canvas_only = false;
      break;
    }
  }
  c->canvas_style = NULL;
  return r == GLAYPAINT_OK && c->canvas_group ? canvas_group_end(c) : r;
}

/** A page box: `rect` is its border box, `outer` that on device pixels with its corners, and `sides` and `bw` its borders. */
static GLAYPAINT_Result page_box(Ctx * c, const GLAY_Box * box, const GLAY_PhysicalRect * rect, RRect * outer, Side sides[4], double bw[4]) {
  const GLAYPAINT_Props * P = &c->painter->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  const double zoom = glaypaint__used_zoom(style);
  GLAYPAINT_Result r;
  for (int k = 0; k < 4; k++) {
    bool ok = false;
    memset(&sides[k], 0, sizeof sides[k]);
    sides[k].style = read_border_style(gmark_css_computed_root(style, P->border_style[k]));
    if (!glaypaint__read_length(gmark_css_computed_root(style, P->border_width[k]), zoom, 0, &bw[k])) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if (!style_has_width(sides[k].style)) {
      bw[k] = 0;
    }
    if (bw[k] > 0 &&
        (r = take_forced(c, box, style, P->border_color[k], gmark_css_computed_root(style, P->border_color[k]), sides[k].rgba, &ok)) != GLAYPAINT_OK) {
      return r;
    }
    if (!ok) {
      sides[k].style = BS_NONE;
    }
    sides[k].w = bw[k];
  }
  return style_radii(c, style, rect_device(rect), unit_px(rect->width), unit_px(rect->height), outer);
}

/**
 * The background of a page (CSS Paged Media 3, "Page Backgrounds and Painting Order"): its color and its layers cover "the entire page
 * box, including its margins (regardless of `background-clip`)". A layer lies in the page box's padding area, or in the area that
 * `background-origin` names, and one with `background-attachment: fixed` "relative to the page box including its margins".
 */
static GLAYPAINT_Result draw_page_background(Ctx * c, const GLAY_PaintItem * it) {
  const GLAYPAINT_Props * P = &c->painter->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const bool images = !glaypaint__is_keyword(gmark_css_computed_root(style, P->background_image), "none");
  const bool blended = images && glaypaint__bbm_active(c->painter, style);
  const Rect page = rect_device(&it->rect); /* its bleed area */
  GLAYPAINT_Result r;
  double rgba[4];
  bool ok;
  if (!is_visible(c, style) || economy_drops(c, style)) {
    return GLAYPAINT_OK;
  }
  if ((r = take_forced(c, it->box, style, P->background_color, gmark_css_computed_root(style, P->background_color), rgba, &ok)) != GLAYPAINT_OK ||
      (r = activate(c, 0)) != GLAYPAINT_OK) {
    return r;
  }
  if (blended) {
    GLAYPAINT_GroupEffect plain;
    memset(&plain, 0, sizeof plain);
    plain.opacity = 1.0;
    if ((r = count_item(c)) != GLAYPAINT_OK || (r = glaypaint__group_push(c->list, &plain)) != GLAYPAINT_OK) {
      return r;
    }
  }
  if (ok && rgba[3] > 0) {
    GSHGEOM_Path * path = NULL;
    if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
      return r;
    }
    if (gshgeom_path_add_rect(path, page.x, page.y, page.w, page.h, 0, 0) != GSHGEOM_OK) {
      gshgeom_path_destroy(path);
      return GLAYPAINT_ERR_INTERNAL;
    }
    if ((r = fill_path(c, path, GSHGEOM_FILL_NONZERO, rgba, aff_identity())) != GLAYPAINT_OK) {
      return r;
    }
  }
  if (images) {
    GLAYPAINT_Surface surface;
    GLAYPAINT_BoxGeometry geometry;
    GLAY_PaintItem own = *it;
    RRect outer;
    Side sides[4];
    double bw[4];
    /* The border box is with the item of the borders, which every page has. */
    for (size_t i = 0, n = glay_paint_list_count(c->plist); i < n; i++) {
      const GLAY_PaintItem * at = glay_paint_list_item(c->plist, i);
      if (at->kind == GLAY_PAINT_PAGE_BORDERS) {
        own.rect = at->rect;
        break;
      }
    }
    if ((r = page_box(c, it->box, &own.rect, &outer, sides, bw)) != GLAYPAINT_OK) {
      return r;
    }
    surface_make(c, aff_identity(), &surface);
    geometry_make(c, &own, style, &outer, bw, glaypaint__used_zoom(style), &geometry);
    geometry.canvas = true;
    geometry.canvas_area.r.x = page.x;
    geometry.canvas_area.r.y = page.y;
    geometry.canvas_area.r.w = page.w;
    geometry.canvas_area.r.h = page.h;
    if ((r = glaypaint__draw_layers(&surface, &geometry)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return blended ? glaypaint__group_pop(c->list) : GLAYPAINT_OK;
}

/**
 * The borders of a page and its outline, which lies under the document's contents as they do. CSS Paged Media 3 leaves properties that are
 * not in CSS 2 undefined on a page: of those Chromium, the one browser that draws the box of a page, has its corners round, and draws no
 * `box-shadow` and no `border-image`.
 */
static GLAYPAINT_Result draw_page_borders(Ctx * c, const GLAY_PaintItem * it) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  GLAYPAINT_Result r;
  Outline outline;
  RRect outer;
  Side sides[4];
  double bw[4];
  if (!is_visible(c, style)) {
    return GLAYPAINT_OK;
  }
  if ((r = page_box(c, it->box, &it->rect, &outer, sides, bw)) != GLAYPAINT_OK || (r = activate(c, 0)) != GLAYPAINT_OK ||
      (r = draw_border(c, aff_identity(), &outer, sides)) != GLAYPAINT_OK ||
      glaypaint__is_keyword(gmark_css_computed_root(style, c->painter->props.outline_style), "none")) {
    return r;
  }
  memset(&outline, 0, sizeof outline);
  outline.box = it->box;
  outline.rect = it->rect;
  outline.style = style;
  return draw_outline(c, &outline);
}

static GLAYPAINT_Result draw_canvas(Ctx * c, const GLAY_PaintItem * it) {
  double rgba[4];
  bool have, fallback;
  if (c->painter->embedded) {
    /* The content of a foreignObject has no canvas: its root's background is its box's, and nothing of the viewport is painted. */
    c->root_box = it->box;
    return GLAYPAINT_OK;
  }
  GLAYPAINT_Result r = canvas_source(c, it, rgba, &have, &fallback);
  GSHGEOM_Path * path = NULL;
  if (r != GLAYPAINT_OK) {
    return r;
  }
  if (fallback) {
    /* The user agent's own canvas is behind the page's groups: a blend of the page does not take it in. */
    if ((r = activate(c, 0)) != GLAYPAINT_OK || (r = path_new(c, &path)) != GLAYPAINT_OK) {
      return r;
    }
    if ((r = path_add_rrect(path, &c->canvas)) != GLAYPAINT_OK) {
      gshgeom_path_destroy(path);
      return r;
    }
    if ((r = fill_path(c, path, GSHGEOM_FILL_NONZERO, rgba, aff_identity())) != GLAYPAINT_OK) {
      return r;
    }
    path = NULL;
    have = false;
  }
  else if (have && rgba[3] < 1 && !c->painter->framed && it->box) {
    /* A root color that lets through lies on the dark scheme's `Canvas`, as on the white of the sink in the light one. */
    const GMARK_CSS_Computed_Style * root = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
    double under[4];
    if (root && glaypaint__dark(root) && glaypaint__system_color(c->painter, root, "Canvas", true, under)) {
      double raw[4] = {under[0] * 255.0, under[1] * 255.0, under[2] * 255.0, under[3]};
      glaypaint__quantize_color(raw, under);
      if ((r = activate(c, 0)) != GLAYPAINT_OK || (r = path_new(c, &path)) != GLAYPAINT_OK) {
        return r;
      }
      if ((r = path_add_rrect(path, &c->canvas)) != GLAYPAINT_OK) {
        gshgeom_path_destroy(path);
        return r;
      }
      if ((r = fill_path(c, path, GSHGEOM_FILL_NONZERO, under, aff_identity())) != GLAYPAINT_OK) {
        return r;
      }
      path = NULL;
    }
  }
  /* `background-blend-mode` on the canvas: the color and the layers blend with each other and with nothing else. */
  if (c->canvas_style && glaypaint__bbm_active(c->painter, c->canvas_style)) {
    GLAYPAINT_GroupEffect plain;
    memset(&plain, 0, sizeof plain);
    plain.opacity = 1.0;
    if ((r = activate(c, 0)) != GLAYPAINT_OK || (r = count_item(c)) != GLAYPAINT_OK || (r = glaypaint__group_push(c->list, &plain)) != GLAYPAINT_OK) {
      return r;
    }
    c->canvas_group = true;
    c->canvas_depth = c->group_count;
  }
  if (!have) {
    return GLAYPAINT_OK;
  }
  if ((r = activate(c, 0)) != GLAYPAINT_OK || (r = path_new(c, &path)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = path_add_rrect(path, &c->canvas)) != GLAYPAINT_OK) {
    gshgeom_path_destroy(path);
    return r;
  }
  return fill_path(c, path, GSHGEOM_FILL_NONZERO, rgba, aff_identity()); /* the canvas is the whole viewport, the gutters under, or a page's border box */
}

static GLAYPAINT_Result highlight_wash(Ctx * c, const GLAYPAINT_Surface * surface, const GLAYPAINT_BoxGeometry * geometry, GLAY_Node node, Aff map);

/**
 * Cuts what a replaced element shows to its `border-shape`, where its `overflow` is another than `visible`: the inner shape clips it (CSS Borders 4,
 * "Interaction with Overflow and Clipping"), as it does the boxes inside a box (`clip_node_push`). `*clips` clips and, with `*grouped`, one group are the caller's to pop.
 */
static GLAYPAINT_Result shape_begin(Ctx * c, const GMARK_CSS_Computed_Style * style, const GLAYPAINT_Surface * surface, const GLAYPAINT_BoxGeometry * geometry,
    unsigned * clips, bool * grouped) {
  const GSHSCENE_Resource * mask = NULL;
  GLAYPAINT_GroupEffect e;
  GLAYPAINT_Result r;
  *clips = 0;
  *grouped = false;
  if (!glaypaint__border_shape_active(c->painter, style) || (glaypaint__is_keyword(gmark_css_computed_root(style, c->painter->props.overflow_x), "visible") &&
          glaypaint__is_keyword(gmark_css_computed_root(style, c->painter->props.overflow_y), "visible"))) {
    return GLAYPAINT_OK;
  }
  if ((r = glaypaint__border_shape_overflow(surface, geometry, clips, &mask)) != GLAYPAINT_OK || !mask) {
    return r;
  }
  memset(&e, 0, sizeof e);
  e.opacity = 1.0;
  e.blend = GSHSCENE_COMPOSITE_SRC_OVER;
  r = glaypaint__group_push_full(c->list, &e, NULL, mask);
  gshscene_resource_release(mask);
  *grouped = r == GLAYPAINT_OK;
  return r;
}

/** A replaced element's content: its picture in the content box, by `object-fit` and `object-position`. */
static GLAYPAINT_Result draw_content(Ctx * c, const GLAY_PaintItem * it) {
  const GLAY_Box * box = it->box;
  const GMARK_CSS_Computed_Style * style = box ? (const GMARK_CSS_Computed_Style *)glay_box_style(box) : NULL;
  const GLAYPAINT_Props * P = &c->painter->props;
  GLAYPAINT_Surface surface;
  GLAYPAINT_BoxGeometry geometry;
  GLAYPAINT_Result r;
  GLAY_Node node = NULL;
  Aff map;
  Rect border;
  RRect outer;
  double zoom, bw[4];
  unsigned clips;
  bool grouped;
  if (!box || !style || glay_box_force_hidden(box)) {
    return GLAYPAINT_OK;
  }
  if (glay_context_box_element(c->context, box, &node) != GLAY_OK || !node) {
    return refuse(c, "replaced-content", "host");
  }
  if (!is_visible(c, style)) {
    /* An inline `svg` paints a child that says `visibility: visible` though the element itself is hidden. */
    surface_make(c, c->map[it->node], &surface);
    if (!glaypaint__nested_replaced(&surface, node)) {
      return GLAYPAINT_OK;
    }
  }
  zoom = glaypaint__used_zoom(style);
  map = c->map[it->node];
  if ((r = activate(c, it->node)) != GLAYPAINT_OK) {
    return r;
  }
  border.x = glaypaint__snap(unit_px(it->rect.x));
  border.y = glaypaint__snap(unit_px(it->rect.y));
  border.w = dmax(0, glaypaint__snap(unit_px(it->rect.x) + unit_px(it->rect.width)) - border.x);
  border.h = dmax(0, glaypaint__snap(unit_px(it->rect.y) + unit_px(it->rect.height)) - border.y);
  if ((r = style_radii(c, style, border, unit_px(it->rect.width), unit_px(it->rect.height), &outer)) != GLAYPAINT_OK) {
    return r;
  }
  for (int k = 0; k < 4; k++) {
    if (!glaypaint__read_length(gmark_css_computed_root(style, P->border_width[k]), zoom, 0, &bw[k])) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if (!style_has_width(read_border_style(gmark_css_computed_root(style, P->border_style[k])))) {
      bw[k] = 0;
    }
  }
  surface_make(c, map, &surface);
  geometry_make(c, it, style, &outer, bw, zoom, &geometry);
  if ((r = shape_begin(c, style, &surface, &geometry, &clips, &grouped)) != GLAYPAINT_OK) {
    return r;
  }
  r = glaypaint__draw_replaced(&surface, &geometry, node, (int)glay_box_pseudo(box), glay_box_content_image(box),
      (const GMARK_CSS_Computed_Style *)glay_box_content_style(box));
  if (r == GLAYPAINT_OK && clips) {
    r = glaypaint__clip_pop(&surface);
  }
  if (r == GLAYPAINT_OK && grouped) {
    r = glaypaint__group_pop(c->list);
  }
  if (r != GLAYPAINT_OK || glay_box_pseudo(box) != 0) {
    return r;
  }
  return highlight_wash(c, &surface, &geometry, node, map);
}

/** The highlight overlay of a selected replaced element: a wash over its content box, above its picture. */
static GLAYPAINT_Result highlight_wash(Ctx * c, const GLAYPAINT_Surface * surface, const GLAYPAINT_BoxGeometry * geometry, GLAY_Node node, Aff map) {
  enum { WASHES = 8 };
  double color[WASHES][4];
  GLAYPAINT_RoundRect content;
  size_t n = 0;
  GLAYPAINT_Result r = glaypaint__hl_wash(c->text, node, color, WASHES, &n);
  if (r != GLAYPAINT_OK || !n) {
    return r;
  }
  glaypaint__box_edge(surface, geometry, 2, &content);
  for (size_t i = 0; i < n && r == GLAYPAINT_OK; i++) {
    GSHGEOM_Path * path = NULL;
    if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
      return r;
    }
    if (glaypaint__path_add_round_rect(path, &content) != GSHGEOM_OK) {
      gshgeom_path_destroy(path);
      return GLAYPAINT_ERR_INTERNAL;
    }
    r = fill_path(c, path, GSHGEOM_FILL_NONZERO, color[i], map);
  }
  return r;
}


/** One gap being drawn: where across the container its rule lies (device px, logical), and how. */
typedef struct GapRule {
  Ctx * c;
  Aff map;
  double x, y, w, h;       ///< The container's border box, unsnapped device px.
  bool column;             ///< The rule runs along the block axis.
  bool inline_horizontal, inline_reversed, block_reversed;
  double low, high;        ///< Its two long edges, from the border box's start edge in the other axis.
  BorderStyle style;
  double rgba[4];
} GapRule;

static GLAYPAINT_Result gap_stretch(void * ctx, double start, double end) {
  const GapRule * g = (const GapRule *)ctx;
  const bool horizontal = g->column != g->inline_horizontal;
  const double iw = g->inline_horizontal ? g->w : g->h, bw = g->inline_horizontal ? g->h : g->w;
  double in[2] = {g->column ? g->low : start, g->column ? g->high : end}, bl[2] = {g->column ? start : g->low, g->column ? end : g->high};
  double t;
  Rect r;
  if (g->inline_reversed) {
    t = iw - in[0];
    in[0] = iw - in[1];
    in[1] = t;
  }
  if (g->block_reversed) {
    t = bw - bl[0];
    bl[0] = bw - bl[1];
    bl[1] = t;
  }
  {
    const double * px = g->inline_horizontal ? in : bl, * py = g->inline_horizontal ? bl : in;
    r.x = glaypaint__snap(g->x + px[0]);
    r.y = glaypaint__snap(g->y + py[0]);
    r.w = glaypaint__snap(g->x + px[1]) - r.x;
    r.h = glaypaint__snap(g->y + py[1]) - r.y;
  }
  return draw_rule(g->c, g->map, r, horizontal, g->style, g->rgba);
}

/** The rules in a container's gaps (CSS Gap Decorations 1). */
static GLAYPAINT_Result draw_gaps(Ctx * c, const GLAY_PaintItem * it) {
  const GLAY_FragmentGaps * gaps = it->fragment ? glay_fragment_gaps(it->fragment) : NULL;
  const GMARK_CSS_Computed_Style * style = item_style(c, it);
  const GLAYPAINT_Props * P = &c->painter->props;
  const GLAYPAINT_Allocator * a = &c->painter->allocator;
  GLAYPAINT_RuleList width[2], styles[2], color[2];
  double * widths[2] = {NULL, NULL};
  GLAYPAINT_RuleInput in;
  GapRule rule;
  GLAYPAINT_Result r;
  if (!gaps || !style || glay_box_force_hidden(it->box) || !is_visible(c, style)) {
    return GLAYPAINT_OK;
  }
  memset(width, 0, sizeof width);
  memset(styles, 0, sizeof styles);
  memset(color, 0, sizeof color);
  memset(&in, 0, sizeof in);
  memset(&rule, 0, sizeof rule);
  if ((r = activate(c, it->node)) != GLAYPAINT_OK) {
    return r;
  }
  in.gaps = gaps;
  in.zoom = glaypaint__used_zoom(style);
  for (int x = 0; x < 2; x++) {
    const GMARK_CSS_Value * brk = gmark_css_computed_root(style, P->rule_break[x]), * items = gmark_css_computed_root(style, P->rule_items[x]);
    in.spec[x].brk = glaypaint__is_keyword(brk, "none")           ? GLAYPAINT_BREAK_NONE
                     : glaypaint__is_keyword(brk, "intersection") ? GLAYPAINT_BREAK_INTERSECTION
                                                                  : GLAYPAINT_BREAK_NORMAL;
    in.spec[x].items = glaypaint__is_keyword(items, "all")       ? GLAYPAINT_ITEMS_ALL
                       : glaypaint__is_keyword(items, "around")  ? GLAYPAINT_ITEMS_AROUND
                       : glaypaint__is_keyword(items, "between") ? GLAYPAINT_ITEMS_BETWEEN
                                                                 : GLAYPAINT_ITEMS_NORMAL;
    for (int k = 0; k < 4; k++) {
      in.spec[x].inset[k / 2][k % 2] = gmark_css_computed_root(style, P->rule_inset[x][k / 2][k % 2]);
    }
    if ((r = glaypaint__rule_list_read(a, gmark_css_computed_root(style, P->rule_width[x]), &width[x])) != GLAYPAINT_OK ||
        (r = glaypaint__rule_list_read(a, gmark_css_computed_root(style, P->rule_style[x]), &styles[x])) != GLAYPAINT_OK ||
        (r = glaypaint__rule_list_read(a, gmark_css_computed_root(style, P->rule_color[x]), &color[x])) != GLAYPAINT_OK) {
      goto done;
    }
    if (!(widths[x] = a->calloc_fn(a->ctx, gaps->count[x] + 1, sizeof *widths[x]))) {
      r = GLAYPAINT_ERR_OOM;
      goto done;
    }
    for (size_t i = 0; i < gaps->count[x]; i++) {
      const BorderStyle s = read_border_style(glaypaint__rule_value(&styles[x], gaps, (GLAY_GapAxis)x, i));
      if (s != BS_NONE && s != BS_HIDDEN &&
          !glaypaint__read_length(glaypaint__rule_value(&width[x], gaps, (GLAY_GapAxis)x, i), in.zoom, 0, &widths[x][i])) {
        r = GLAYPAINT_ERR_INTERNAL;
        goto done;
      }
    }
    in.spec[x].width = widths[x];
  }
  {
    const GMARK_CSS_Flow * flow = glay_fragment_flow(it->fragment);
    const GMARK_CSS_Side is = gmark_css_flow_inline_side(flow, false), bs = gmark_css_flow_block_side(flow, false);
    rule.c = c;
    rule.map = c->map[it->node];
    rule.x = unit_px(it->rect.x);
    rule.y = unit_px(it->rect.y);
    rule.w = unit_px(it->rect.width);
    rule.h = unit_px(it->rect.height);
    rule.inline_horizontal = is == GMARK_CSS_SIDE_LEFT || is == GMARK_CSS_SIDE_RIGHT;
    rule.inline_reversed = is == GMARK_CSS_SIDE_RIGHT || is == GMARK_CSS_SIDE_BOTTOM;
    rule.block_reversed = bs == GMARK_CSS_SIDE_RIGHT || bs == GMARK_CSS_SIDE_BOTTOM;
  }
  /* The axis drawn last is on top. */
  const int first = glaypaint__is_keyword(gmark_css_computed_root(style, P->rule_overlap), "column-over-row") ? GLAY_GAP_ROW : GLAY_GAP_COLUMN;
  for (int n = 0; n < 2; n++) {
    const int x = n ? 1 - first : first;
    for (size_t i = 0; i < gaps->count[x]; i++) {
      const GLAY_LogicalRect * at = &gaps->gaps[x][i].rect;
      const double from = unit_px(x == GLAY_GAP_COLUMN ? at->offset.inline_offset : at->offset.block_offset);
      const double middle = from + unit_px(x == GLAY_GAP_COLUMN ? at->size.inline_size : at->size.block_size) / 2;
      bool ok;
      if (widths[x][i] <= 0) {
        continue;
      }
      if ((r = take_forced(c, it->box, style, P->rule_color[x], glaypaint__rule_value(&color[x], gaps, (GLAY_GapAxis)x, i), rule.rgba, &ok)) != GLAYPAINT_OK) {
        goto done;
      }
      if (!ok || rule.rgba[3] <= 0) {
        continue;
      }
      rule.column = x == GLAY_GAP_COLUMN;
      rule.low = middle - widths[x][i] / 2;
      rule.high = middle + widths[x][i] / 2;
      rule.style = read_border_style(glaypaint__rule_value(&styles[x], gaps, (GLAY_GapAxis)x, i));
      if ((r = glaypaint__rule_stretches(&in, (GLAY_GapAxis)x, i, c->painter->limits.max_items, &c->rule_work, gap_stretch, &rule)) != GLAYPAINT_OK) {
        goto done;
      }
    }
  }
done:
  for (int x = 0; x < 2; x++) {
    glaypaint__rule_list_free(a, &width[x]);
    glaypaint__rule_list_free(a, &styles[x]);
    glaypaint__rule_list_free(a, &color[x]);
    a->free_fn(a->ctx, widths[x]);
  }
  return r;
}

/** Whether the box is a document's own (an `svg`, an `iframe`): the `fill` and the `stroke` of such an element are not of a text the painter draws, and those of an `svg` are read by what lowers it. */
static bool holds_document(Ctx * c, const GLAY_Box * box) {
  GLAYPAINT_Surface surface;
  const GLAY_Node node = glay_box_node(box);
  if (!node || glay_box_anonymous(box) || glay_box_pseudo(box) != GLAY_PSEUDO_NONE) {
    return false;
  }
  memset(&surface, 0, sizeof surface);
  surface.painter = c->painter;
  return glaypaint__nested_replaced(&surface, node);
}

/** Report what `style` sets that the painter does not draw yet: every row of the table whose value is not the initial one. */
static GLAYPAINT_Result sweep(Ctx * c, const GMARK_CSS_Computed_Style * style) {
  size_t mask, h;
  if (!style) {
    return GLAYPAINT_OK;
  }
  if (c->checked_count * 2 >= c->checked_cap) {
    size_t ncap = c->checked_cap ? c->checked_cap * 2 : 64;
    const void ** t = c->painter->allocator.calloc_fn(c->painter->allocator.ctx, ncap, sizeof *t);
    if (!t) {
      return GLAYPAINT_ERR_OOM;
    }
    for (size_t i = 0; i < c->checked_cap; i++) {
      if (c->checked[i]) {
        size_t m = ncap - 1, k = (size_t)(((uintptr_t)c->checked[i] >> 4) * 11400714819323198485ull) & m;
        while (t[k]) {
          k = (k + 1) & m;
        }
        t[k] = c->checked[i];
      }
    }
    c->painter->allocator.free_fn(c->painter->allocator.ctx, c->checked);
    c->checked = t;
    c->checked_cap = ncap;
  }
  mask = c->checked_cap - 1;
  h = (size_t)(((uintptr_t)style >> 4) * 11400714819323198485ull) & mask;
  while (c->checked[h]) {
    if (c->checked[h] == style) {
      return GLAYPAINT_OK;
    }
    h = (h + 1) & mask;
  }
  c->checked[h] = style;
  c->checked_count++;
  for (size_t i = 0; i < c->painter->refused_count; i++) {
    const GLAYPAINT_RefusedRow * row = &c->painter->refused[i];
    bool initial = true;
    GLAYPAINT_Result r;
    /* What only text shows is judged where the text is: a text item is refused whole (owner 5.3.1). */
    if (strcmp(row->owner, "5.3.1") == 0) {
      continue;
    }
    if (gmark_css_computed_is_initial_status(style, row->id, &initial) != GMARK_CSS_OK || initial) {
      continue;
    }
    if ((r = refuse(c, row->property, row->owner)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The walk                                                                                                           */
/* ---------------------------------------------------------------------------------------------------------------- */

static GLAYPAINT_Result frame_push(Ctx * c) {
  if (!(c->frames = grow(c, c->frames, &c->frame_cap, c->frame_count + 1, sizeof *c->frames))) {
    return GLAYPAINT_ERR_OOM;
  }
  if (c->frame_count + 1 > c->painter->limits.max_depth) {
    return GLAYPAINT_ERR_LIMIT;
  }
  if (!(c->fflags = grow(c, c->fflags, &c->fflag_cap, c->frame_count + 1, sizeof *c->fflags))) {
    return GLAYPAINT_ERR_OOM;
  }
  c->fflags[c->frame_count] = 0;
  c->frames[c->frame_count++] = c->outline_count;
  return GLAYPAINT_OK;
}

/* The scene's clip stack and its groups nest: every clip the chain has open is closed before a group begins or ends, and the chain
   pushes them again, inside the group, for the next item that needs them. A clip then applies to each item it was meant for, and
   never to a group's result as one (which a fixed box inside an opacity group would suffer: its chain does not hold its
   ancestors' clips). */
static GLAYPAINT_Result clips_close(Ctx * c) {
  GLAYPAINT_Result r;
  while (c->open_count > c->clip_floor) {
    if ((r = node_clip_pop(c)) != GLAYPAINT_OK) {
      return r;
    }
    c->open_count--;
  }
  return GLAYPAINT_OK;
}

/**
 * Whether what `node` draws is under the overflow clip of a `border-shape` of one shape, which is a masked group. A group
 * that blends is pushed outside it and sees the page; a backdrop filter is read outside it too, with the mask on its own group
 * (backdrop_clips_push).
 */
static bool under_masked_overflow(const Ctx * c, size_t node) {
  if (node >= c->node_count) {
    return false;
  }
  for (size_t b = c->is_clip[node] ? node : c->clip_parent[node]; b; b = c->clip_parent[b]) {
    const GLAY_PaintNode * n = glay_paint_list_node(c->plist, b);
    const GLAY_Box * box = n ? glay_fragment_box(n->fragment) : NULL;
    const GMARK_CSS_Computed_Style * style = box ? (const GMARK_CSS_Computed_Style *)glay_box_style(box) : NULL;
    if (style && box != c->root_box && glaypaint__border_shape_masks(c->painter, style)) {
      return true;
    }
  }
  return false;
}

/**
 * One mask that is `*mask` and `other` together, the product of their alphas: a picture of an opaque rectangle under `*mask`, in a
 * group under `other`, both in device space. Both references are consumed, and `*mask` is the answer.
 */
static GLAYPAINT_Result mask_both(Ctx * c, const GLAYPAINT_Surface * s, const Rect * bounds, const GSHSCENE_Resource ** mask,
    const GSHSCENE_Resource * other) {
  static const double white[4] = {1, 1, 1, 1};
  GSHSCENE_List * list = NULL, * outer = c->list;
  GSHGEOM_Path * path = NULL;
  const GSHSCENE_Resource * first = *mask;
  RRect rr;
  GLAYPAINT_GroupEffect e;
  GLAYPAINT_Result r;
  *mask = NULL;
  memset(&rr, 0, sizeof rr);
  rr.r = *bounds;
  memset(&e, 0, sizeof e);
  e.opacity = 1.0;
  e.blend = GSHSCENE_COMPOSITE_SRC_OVER;
  if (gshscene_list_create(NULL, NULL, c->store, &list) != GSHSCENE_OK) {
    r = GLAYPAINT_ERR_OOM;
  }
  else if ((r = glaypaint__group_push_full(list, &e, NULL, other)) == GLAYPAINT_OK &&
      (r = glaypaint__group_push_full(list, &e, NULL, first)) == GLAYPAINT_OK && (r = path_new(c, &path)) == GLAYPAINT_OK) {
    if ((r = path_add_rrect(path, &rr)) != GLAYPAINT_OK) {
      gshgeom_path_destroy(path);
    }
    else {
      c->list = list;
      r = fill_path(c, path, GSHGEOM_FILL_NONZERO, white, aff_identity());
      c->list = outer;
    }
    if (r == GLAYPAINT_OK && (r = glaypaint__group_pop(list)) == GLAYPAINT_OK) {
      r = glaypaint__group_pop(list);
    }
  }
  if (r == GLAYPAINT_OK) {
    r = glaypaint__alpha_mask(s, list, mask);
  }
  else {
    gshscene_list_destroy(list);
  }
  gshscene_resource_release(first);
  gshscene_resource_release(other);
  return r;
}

/**
 * The clips of a backdrop filter under a masked overflow clip. Inside the masked group the scene reads no backdrop (the group is not
 * the page), so the filter is drawn at the page's level, with what the group has drawn so far already composited, and the clip's
 * mask goes on the backdrop's own group: `*mask`. The other clips are pushed as ever, `ids[0 .. *pushed)`. A group takes one mask,
 * so the masks of several such clips are composed into one (mask_both) over `bounds`, the device rectangle of the box.
 */
static GLAYPAINT_Result backdrop_clips_push(Ctx * c, size_t node, const GLAYPAINT_Surface * surface, const Rect * bounds,
    size_t * ids, size_t * pushed, const GSHSCENE_Resource ** mask) {
  size_t pending = 0;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  for (size_t b = c->is_clip[node] ? node : c->clip_parent[node]; b; b = c->clip_parent[b]) {
    c->pending[pending++] = b;
  }
  while (r == GLAYPAINT_OK && pending) {
    const size_t n = c->pending[--pending];
    const GSHSCENE_Resource * taken = NULL;
    c->take_mask = &taken;
    r = clip_node_push(c, n);
    c->take_mask = NULL;
    if (!taken) {
      if (r == GLAYPAINT_OK) {
        ids[(*pushed)++] = n;
      }
    }
    else if (*mask) {
      r = mask_both(c, surface, bounds, mask, taken);
    }
    else {
      *mask = taken;
    }
  }
  return r;
}

/** The alpha mask of the rounded rectangle `rr` through `map`: the clip of a result whose source the clip must not cut. */
static GLAYPAINT_Result round_rect_mask(Ctx * c, const GLAYPAINT_Surface * s, const RRect * rr, Aff map, const GSHSCENE_Resource ** out) {
  static const double white[4] = {1, 1, 1, 1};
  GSHSCENE_List * list = NULL, * outer = c->list;
  GSHGEOM_Path * path = NULL;
  GLAYPAINT_Result r;
  if (gshscene_list_create(NULL, NULL, c->store, &list) != GSHSCENE_OK) {
    return GLAYPAINT_ERR_OOM;
  }
  if ((r = path_new(c, &path)) == GLAYPAINT_OK) {
    if ((r = path_add_rrect(path, rr)) != GLAYPAINT_OK) {
      gshgeom_path_destroy(path);
    }
    else {
      c->list = list;
      r = fill_path(c, path, GSHGEOM_FILL_NONZERO, white, map);
      c->list = outer;
    }
  }
  if (r != GLAYPAINT_OK) {
    gshscene_list_destroy(list);
    return r;
  }
  return glaypaint__alpha_mask(s, list, out);
}

/**
 * An empty backdrop group in a picture, instanced through `place`: the filter's space is the picture's. The mask is in device space,
 * so it is placed into the picture's through the inverse.
 */
static GLAYPAINT_Result backdrop_in_box(Ctx * c, const GSHSCENE_Resource * filter, const GSHSCENE_Resource * mask, double opacity, Aff place) {
  GSHSCENE_List * list = NULL;
  const GSHSCENE_Resource * pic = NULL;
  GSHSCENE_Group g;
  GSHGEOM_Map m = aff_to_map(place);
  Aff back;
  GSHSCENE_Result s;
  if (!aff_inverse(place, &back)) {
    return GLAYPAINT_OK; /* a box of no area in the plane filters nothing */
  }
  memset(&g, 0, sizeof g);
  g.opacity = opacity;
  g.composite = (uint32_t)GSHSCENE_COMPOSITE_SRC_OVER;
  g.isolation = GSHSCENE_ISOLATION_ISOLATED;
  g.filter = filter;
  g.filter_mode = GSHSCENE_FILTER_MODE_BACKDROP;
  g.soft_mask = mask;
  if (mask) {
    g.soft_mask_map = aff_to_map(back);
  }
  if (gshscene_list_create(NULL, NULL, c->store, &list) != GSHSCENE_OK) {
    return GLAYPAINT_ERR_OOM;
  }
  s = gshscene_list_group_push(list, &g, 0, 0.0);
  if (s == GSHSCENE_OK) {
    s = gshscene_list_group_pop(list);
  }
  if (s == GSHSCENE_OK) {
    s = gshscene_list_close(list);
  }
  if (s == GSHSCENE_OK) {
    s = gshscene_store_intern_picture(c->store, list, &pic);
  }
  if (s == GSHSCENE_OK) {
    s = gshscene_list_instance(c->list, pic, &m, 0, 0.0);
  }
  gshscene_resource_release(pic);
  gshscene_list_destroy(list);
  return s == GSHSCENE_OK ? GLAYPAINT_OK : s == GSHSCENE_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : s == GSHSCENE_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INTERNAL;
}

/** `*mask` and `other`, which it takes over, both; either may be NULL. */
static GLAYPAINT_Result mask_with(Ctx * c, const GSHSCENE_Resource ** mask, const GSHSCENE_Resource * other) {
  static const Rect all = {-1e6, -1e6, 2e6, 2e6};
  GLAYPAINT_Surface surface;
  if (!*mask || !other) {
    *mask = *mask ? *mask : other;
    return GLAYPAINT_OK;
  }
  surface_make(c, aff_identity(), &surface);
  return mask_both(c, &surface, &all, mask, other);
}

/**
 * `backdrop-filter`: what is behind the element, inside its border edge, is processed by the filter before the element is drawn.
 * The scene's backdrop group takes the picture the page has painted so far in the group it is in, which is why this is drawn
 * before the element's own group begins, and under the clips of its ancestors only. The element's opacity weighs the filtered
 * backdrop against the plain one (Filter Effects 2: "any opacity applied to element B will be applied to the filtered backdrop").
 */
static GLAYPAINT_Result backdrop_draw(Ctx * c, const GLAY_PaintItem * it, const Slice * slice, const GMARK_CSS_Computed_Style * style,
    double opacity) {
  GLAYPAINT_Surface surface;
  GLAYPAINT_BoxGeometry geometry;
  GLAYPAINT_RoundRect edge;
  const GSHSCENE_Resource * res = NULL;
  Rect border;
  RRect outer;
  double zoom = glaypaint__used_zoom(style), x0, y0, x1, y1;
  Aff map = c->map[it->node];
  const double none[4] = {0, 0, 0, 0};
  const GSHSCENE_Resource * mask = NULL;
  size_t * ids = NULL, pushed = 0, node;
  bool masked, turned, own = false;
  Aff place = aff_identity();
  Rect bounds;
  GLAYPAINT_Result r, q;
  x0 = glaypaint__snap(unit_px(it->rect.x));
  y0 = glaypaint__snap(unit_px(it->rect.y));
  x1 = glaypaint__snap(unit_px(it->rect.x) + unit_px(it->rect.width));
  y1 = glaypaint__snap(unit_px(it->rect.y) + unit_px(it->rect.height));
  border.x = x0;
  border.y = y0;
  border.w = dmax(0, x1 - x0);
  border.h = dmax(0, y1 - y0);
  /* The clips of the ancestors: the item's node, unless it is the box's own overflow clip, which clips only what is inside. */
  node = it->node;
  if (c->is_clip[node]) {
    const GLAY_PaintNode * n = glay_paint_list_node(c->plist, node);
    if (n && glay_fragment_box(n->fragment) == it->box) {
      node = c->clip_parent[node];
    }
  }
  masked = !c->mask_lock && under_masked_overflow(c, node);
  if ((r = slice ? style_radii(c, style, slice->whole, slice->width, slice->height, &outer)
                 : style_radii(c, style, border, unit_px(it->rect.width), unit_px(it->rect.height), &outer)) != GLAYPAINT_OK ||
      (!masked && (r = activate(c, node)) != GLAYPAINT_OK)) {
    return r;
  }
  surface_make(c, map, &surface);
  geometry_make(c, it, style, &outer, none, zoom, &geometry);
  edge = geometry.border;
  if (slice) {
    /* What is filtered is what is behind this fragment; the corners that cut it are the undivided box's. */
    geometry.border.r.x = border.x;
    geometry.border.r.y = border.y;
    geometry.border.r.w = border.w;
    geometry.border.r.h = border.h;
  }
  {
    GLAYPAINT_FilterChain chain;
    if ((r = glaypaint__filter_read(&surface, style, zoom, true, &geometry.border.r, &chain)) != GLAYPAINT_OK) {
      return r;
    }
    for (size_t k = 0; k < chain.count; k++) {
      own = own || chain.step[k].skew;
    }
    /* A skewed box, and a `url()` that needs the box's own space, are filtered there (Filter Effects 2); a box only turned is
       filtered along the page's axes, mirrored at its bounds, as Chromium does (`backdrop-filter-blur-turned`): the backdrop group is drawn in a picture whose space is the box's in CSS pixels, instanced through the box's map, and the sink takes
       the map's turn and slant out before it filters. */
    turned = !((map.b == 0 && map.c == 0) || (map.a == 0 && map.d == 0));
    {
      double kx, ky;
      own = chain.count && !chain.hides && (own || (turned && !glaypaint__map_scales(&surface.map, &kx, &ky)));
    }
    if (own) {
      GLAYPAINT_Surface local = surface;
      const double unit = zoom;
      if (!(unit > 0)) {
        glaypaint__filter_chain_release(&chain);
        return GLAYPAINT_OK;
      }
      place = aff_compose(map, aff_translate(geometry.border.r.x, geometry.border.r.y));
      place.a *= unit;
      place.b *= unit;
      place.c *= unit;
      place.d *= unit;
      /* The surface of that space: the box's border corner at its origin, a CSS pixel to the unit. */
      local.map.a = local.map.d = 1 / unit;
      local.map.b = local.map.c = 0;
      local.map.e = -geometry.border.r.x / unit;
      local.map.f = -geometry.border.r.y / unit;
      glaypaint__filter_chain_release(&chain);
      if ((r = glaypaint__filter_read(&local, style, zoom, true, &geometry.border.r, &chain)) != GLAYPAINT_OK) {
        return r;
      }
    }
    if (chain.count && !chain.hides) {
      res = chain.step[0].filter;
      chain.count = 0; /* the reference is `res`'s now */
    }
    glaypaint__filter_chain_release(&chain);
    if (!res) {
      return GLAYPAINT_OK;
    }
  }
  {
    double x0m = 1e30, y0m = 1e30, x1m = -1e30, y1m = -1e30;
    for (int k = 0; k < 4; k++) {
      const double px = border.x + (k & 1 ? border.w : 0), py = border.y + (k & 2 ? border.h : 0);
      const double qx = map.a * px + map.c * py + map.e, qy = map.b * px + map.d * py + map.f;
      x0m = dmin(x0m, qx);
      y0m = dmin(y0m, qy);
      x1m = dmax(x1m, qx);
      y1m = dmax(y1m, qy);
    }
    bounds.x = x0m - 2;
    bounds.y = y0m - 2;
    bounds.w = x1m - x0m + 4;
    bounds.h = y1m - y0m + 4;
  }
  if (masked) {
    if (!(ids = c->painter->allocator.malloc_fn(c->painter->allocator.ctx, (c->node_count * 2 + 1) * sizeof *ids))) {
      gshscene_resource_release(res);
      return GLAYPAINT_ERR_OOM;
    }
    r = backdrop_clips_push(c, node, &surface, &bounds, ids, &pushed, &mask);
  }
  /* A clip cuts the backdrop before the filter reads it, which an upright box's mirrored edge never notices. A turned box's edge is
     not one a clip can have there, so its own outline is a mask on the result instead. */
  if (r == GLAYPAINT_OK && turned) {
    const GSHSCENE_Resource * outline = NULL;
    if ((r = round_rect_mask(c, &surface, &outer, map, &outline)) == GLAYPAINT_OK) {
      r = mask_with(c, &mask, outline);
    }
    if (r == GLAYPAINT_OK && slice) {
      RRect piece;
      memset(&piece, 0, sizeof piece);
      piece.r = border;
      if ((r = round_rect_mask(c, &surface, &piece, map, &outline)) == GLAYPAINT_OK) {
        r = mask_with(c, &mask, outline);
      }
    }
  }
  if (r == GLAYPAINT_OK && (r = count_item(c)) == GLAYPAINT_OK && (turned || !slice || (r = slice_clip(c, slice, map)) == GLAYPAINT_OK) &&
      (turned || (r = glaypaint__clip_round_rect(&surface, surface.map, &edge)) == GLAYPAINT_OK)) {
    if (own) {
      r = backdrop_in_box(c, res, mask, opacity, place);
    }
    else {
      r = glaypaint__filter_group_push(c->list, res, mask, true, opacity, (unsigned)GSHSCENE_COMPOSITE_SRC_OVER);
      if (r == GLAYPAINT_OK) {
        r = glaypaint__group_pop(c->list);
      }
    }
    for (int k = 0; !turned && k < (slice ? 2 : 1); k++) {
      q = glaypaint__clip_pop(&surface);
      r = r != GLAYPAINT_OK ? r : q;
    }
  }
  while (pushed) {
    q = node_pop(c, ids[--pushed]);
    r = r != GLAYPAINT_OK ? r : q;
  }
  c->painter->allocator.free_fn(c->painter->allocator.ctx, ids);
  gshscene_resource_release(mask);
  gshscene_resource_release(res);
  return r;
}

enum { FRAME_CLIP_PATH = 1, FRAME_CLIP = 2 };

/** The border box of `it` in device pixels, rounded to whole pixels by its edges. */
static Rect device_border_box(const GLAY_PaintItem * it) {
  Rect b;
  double x0 = glaypaint__snap(unit_px(it->rect.x)), y0 = glaypaint__snap(unit_px(it->rect.y));
  double x1 = glaypaint__snap(unit_px(it->rect.x) + unit_px(it->rect.width));
  double y1 = glaypaint__snap(unit_px(it->rect.y) + unit_px(it->rect.height));
  b.x = x0;
  b.y = y0;
  b.w = dmax(0, x1 - x0);
  b.h = dmax(0, y1 - y0);
  return b;
}

/**
 * What a filter's units are of: the border box of the fragment whose group `it` begins, or for an inline box broken over lines the smallest
 * rectangle holding every piece's border box (Filter Effects 1, `filterUnits`: fractions "of the bounding box on the referencing
 * element").
 */
static Rect device_bounding_box(Ctx * c, const GLAY_PaintItem * it) {
  Rect b = device_border_box(it);
  const Piece * pieces = it->box ? piece_find(c, it->box, it->copy, false) : NULL;
  double x1, y1;
  if (!pieces || pieces->count < 2 || !is_inline(c->painter, it->box)) {
    return b;
  }
  x1 = b.x + b.w;
  y1 = b.y + b.h;
  for (size_t i = 0; i < glay_paint_list_count(c->plist); i++) {
    const GLAY_PaintItem * k = glay_paint_list_item(c->plist, i);
    if (k->kind == GLAY_PAINT_DECORATIONS && k->copy == it->copy && same_box(c, k->box, it->box)) {
      const Rect p = device_border_box(k);
      x1 = dmax(x1, p.x + p.w);
      y1 = dmax(y1, p.y + p.h);
      b.x = dmin(b.x, p.x);
      b.y = dmin(b.y, p.y);
    }
  }
  b.w = x1 - b.x;
  b.h = y1 - b.y;
  return b;
}

/** How many stacking contexts inside one another a filter's reference box follows the spread of the filters of. */
enum { GLAYPAINT_FILTER_NEST = 8 };

/** What `style` draws past a box's border box on each side (left, top, right, bottom): outer `box-shadow`s or `text-shadow`s, and for a box its
    outline and its border image. */
static GLAYPAINT_Result ink_outsets(Ctx * c, const GMARK_CSS_Computed_Style * style, bool text, double out[4]) {
  const GLAYPAINT_Props * P = &c->painter->props;
  GLAYPAINT_Shadow * shadows = NULL;
  size_t count = 0;
  const double zoom = glaypaint__used_zoom(style);
  GLAYPAINT_Result r = glaypaint__shadows_read(c->painter, style, zoom, text, c->report, NULL, NULL, &shadows, &count);
  out[0] = out[1] = out[2] = out[3] = 0;
  if (r != GLAYPAINT_OK) {
    return r;
  }
  for (size_t i = 0; i < count; i++) {
    const double all = shadows[i].spread + 1.5 * shadows[i].blur;
    if (!shadows[i].inset) {
      out[0] = dmax(out[0], all - shadows[i].dx);
      out[1] = dmax(out[1], all - shadows[i].dy);
      out[2] = dmax(out[2], all + shadows[i].dx);
      out[3] = dmax(out[3], all + shadows[i].dy);
    }
  }
  glaypaint__shadows_free(c->painter, shadows);
  if (!text) {
    double width = 0, offset = 0, reach = 0, border = 0, side = 0;
    const GMARK_CSS_Value * os = gmark_css_computed_root(style, P->outline_style);
    if (!glaypaint__is_keyword(os, "none") && !glaypaint__is_keyword(os, "hidden") &&
        glaypaint__read_length(gmark_css_computed_root(style, P->outline_width), zoom, 0, &width) &&
        read_outline_offset(style, P, zoom, width, &offset)) {
      reach = dmax(0, width + offset);
    }
    for (int k = 0; k < 4; k++) {
      if (glaypaint__read_length(gmark_css_computed_root(style, P->border_width[k]), zoom, 0, &side)) {
        border = dmax(border, side);
      }
    }
    if ((r = glaypaint__border_image_reach(c->painter, style, zoom, border, &side)) != GLAYPAINT_OK) {
      return r;
    }
    reach = dmax(reach, side);
    for (int k = 0; k < 4; k++) {
      out[k] = dmax(out[k], reach);
    }
  }
  return GLAYPAINT_OK;
}

/** The rectangle of `from`'s content, mapped into the space of `to` (the smallest along its axes). */
static void box_map(Aff into, const double at[4], double out[4]) {
  for (int k = 0; k < 4; k++) {
    const double x = at[k % 2 ? 2 : 0], y = at[k < 2 ? 1 : 3];
    const double tx = into.a * x + into.c * y + into.e, ty = into.b * x + into.d * y + into.f;
    out[0] = k ? dmin(out[0], tx) : tx;
    out[1] = k ? dmin(out[1], ty) : ty;
    out[2] = k ? dmax(out[2], tx) : tx;
    out[3] = k ? dmax(out[3], ty) : ty;
  }
}

/**
 * What the units of a `url()` filter of an HTML box are of. Filter Effects 1 says the border box; both pinned browsers take in all that the box's group
 * draws: the border boxes of what is in it, shown or transparent, their outlines, shadows and filters' spread, and text that overflows its line, each cut by
 * the `overflow` clips it is under. What is `visibility: hidden` is left out (Chromium). `index` is the context's first item.
 */
static GLAYPAINT_Result filter_reference_box(Ctx * c, const GLAY_PaintItem * first, size_t index, Rect * box) {
  Aff back;
  double all[4] = {box->x, box->y, box->x + box->w, box->y + box->h};
  double spread[GLAYPAINT_FILTER_NEST][4];
  size_t depth = 0, filters = 0;
  if (!aff_inverse(c->map[first->node], &back)) {
    return GLAYPAINT_OK;
  }
  for (size_t i = index; i < glay_paint_list_count(c->plist); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(c->plist, i);
    const GMARK_CSS_Computed_Style * style = it->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL;
    const bool text = it->kind == GLAY_PAINT_TEXT || it->kind == GLAY_PAINT_ANNOTATION;
    double at[4] = {0, 0, 0, 0}, out[4] = {0, 0, 0, 0}, in[4];
    GLAYPAINT_Result r;
    if (it->kind == GLAY_PAINT_CONTEXT_BEGIN) {
      depth++;
      /* What a context in this one filters spreads; the first item is the filtered box itself, whose own filter is what is being asked about. */
      if (style && i != index && filters < GLAYPAINT_FILTER_NEST) {
        GLAYPAINT_Surface surface;
        surface_make(c, c->map[it->node], &surface);
        if ((r = glaypaint__filter_outsets(&surface, style, glaypaint__used_zoom(style), spread[filters])) != GLAYPAINT_OK) {
          return r;
        }
      }
      else if (filters < GLAYPAINT_FILTER_NEST) {
        memset(spread[filters], 0, sizeof spread[filters]);
      }
      filters++;
    }
    else if (it->kind == GLAY_PAINT_CONTEXT_END) {
      filters--;
      if (--depth == 0) {
        break;
      }
      continue;
    }
    if (!style || it->node >= c->node_count || it->kind == GLAY_PAINT_CANVAS || it->kind == GLAY_PAINT_CONTAINER_END || it->kind == GLAY_PAINT_OUTLINES ||
        it->kind == GLAY_PAINT_GAPS || it->kind == GLAY_PAINT_TABLE_BORDERS ||
        glaypaint__is_keyword(gmark_css_computed_root(style, c->painter->props.visibility), "hidden")) {
      continue;
    }
    if ((r = ink_outsets(c, style, text, out)) != GLAYPAINT_OK) {
      return r;
    }
    const Rect border = device_border_box(it);
    in[0] = border.x;
    in[1] = border.y;
    in[2] = border.x + border.w;
    in[3] = border.y + border.h;
    if (text && it->fragment) {
      /* (a line's rectangle is the line box: text that runs past it is in its overflow) */
      const GLAY_LogicalRect ink = glay_fragment_overflow(it->fragment);
      GLAY_PhysicalRect over;
      bool clamped = false;
      if (glay_logical_to_physical(glay_fragment_flow(it->fragment), it->rect.width, it->rect.height, &ink, &over, &clamped) == GLAY_OK && over.width.raw > 0 &&
          over.height.raw > 0) {
        in[0] = dmin(in[0], border.x + unit_px(over.x));
        in[1] = dmin(in[1], border.y + unit_px(over.y));
        in[2] = dmax(in[2], border.x + unit_px(over.x) + unit_px(over.width));
        in[3] = dmax(in[3], border.y + unit_px(over.y) + unit_px(over.height));
      }
    }
    in[0] -= out[0];
    in[1] -= out[1];
    in[2] += out[2];
    in[3] += out[3];
    for (size_t k = 1; k < filters && k < GLAYPAINT_FILTER_NEST; k++) {
      in[0] -= spread[k][0];
      in[1] -= spread[k][1];
      in[2] += spread[k][2];
      in[3] += spread[k][3];
    }
    box_map(aff_compose(back, c->map[it->node]), in, at);
    /* The overflow clips between the item and the filtered box, the box's own among them. */
    for (size_t n = it->node; n != first->node && n != 0;) {
      const GLAY_PaintNode * node = glay_paint_list_node(c->plist, n);
      if (node->kind == GLAY_PAINT_NODE_CLIP || node->kind == GLAY_PAINT_NODE_CLIP_RECT || node->kind == GLAY_PAINT_NODE_SCROLL) {
        const double x = unit_px(node->rect.x), y = unit_px(node->rect.y);
        const double rect[4] = {x, y, x + unit_px(node->rect.width), y + unit_px(node->rect.height)};
        double cut[4];
        box_map(aff_compose(back, c->map[node->kind == GLAY_PAINT_NODE_CLIP_RECT ? node->space : node->parent]), rect, cut);
        if (node->kind != GLAY_PAINT_NODE_CLIP || node->clip_x) {
          at[0] = dmax(at[0], cut[0]);
          at[2] = dmin(at[2], cut[2]);
        }
        if (node->kind != GLAY_PAINT_NODE_CLIP || node->clip_y) {
          at[1] = dmax(at[1], cut[1]);
          at[3] = dmin(at[3], cut[3]);
        }
      }
      n = node->parent;
    }
    if (at[2] > at[0] && at[3] > at[1]) {
      all[0] = dmin(all[0], at[0]);
      all[1] = dmin(all[1], at[1]);
      all[2] = dmax(all[2], at[2]);
      all[3] = dmax(all[3], at[3]);
    }
  }
  box->x = all[0];
  box->y = all[1];
  box->w = all[2] - all[0];
  box->h = all[3] - all[1];
  return GLAYPAINT_OK;
}

/** The surface and the geometry of the box `it` begins, for the files that draw what its `clip-path` and `mask` ask for. */
static GLAYPAINT_Result box_surface(Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, GLAYPAINT_Surface * surface,
    GLAYPAINT_BoxGeometry * geometry) {
  const GLAYPAINT_Props * P = &c->painter->props;
  Rect border;
  RRect outer;
  double bw[4], zoom = glaypaint__used_zoom(style);
  GLAYPAINT_Result r;
  border = device_border_box(it);
  if (c->slice.fragment && c->slice.fragment == it->fragment) {
    r = style_radii(c, style, c->slice.whole, c->slice.width, c->slice.height, &outer);
  }
  else {
    r = style_radii(c, style, border, unit_px(it->rect.width), unit_px(it->rect.height), &outer);
  }
  if (r != GLAYPAINT_OK) {
    return r;
  }
  for (int s = 0; s < 4; s++) {
    const GMARK_CSS_Value * bs = gmark_css_computed_root(style, P->border_style[s]);
    bw[s] = 0;
    if (style_has_width(read_border_style(bs)) && !glaypaint__read_length(gmark_css_computed_root(style, P->border_width[s]), zoom, 0, &bw[s])) {
      return GLAYPAINT_ERR_INTERNAL;
    }
  }
  surface_make(c, c->map[it->node], surface);
  geometry_make(c, it, style, &outer, bw, zoom, geometry);
  return GLAYPAINT_OK;
}

/**
 * What the fragment whose group `it` begins was cut from, by a fragmentainer's end or, of an inline box, by a line's: the undivided box
 * (CSS Fragmentation 3, 5.4). False where it was not, or where the box is cloned. A block that broke an inline box is a fragment
 * with a group too, and that one is not a stretch of the box.
 */
static bool slice_group(Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, Slice * out) {
  const Rect border = device_border_box(it);
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  const GMARK_CSS_Side start = gmark_css_flow_inline_side(&flow, false), end = gmark_css_flow_inline_side(&flow, true);
  const bool across = start == GMARK_CSS_SIDE_LEFT || start == GMARK_CSS_SIDE_RIGHT;
  const GLAY_Fragment * ends[2] = {NULL, NULL};
  double before = 0, total = 0;
  size_t seen = 0, count = 0;
  bool forward = true;
  const Piece * pieces = it->box ? piece_find(c, it->box, it->copy, false) : NULL;
  if (slice_effects(c, it, style, out)) {
    return true;
  }
  if (box_cloned(c, style) || !is_inline(c->painter, it->box) || !it->fragment || !same_box(c, it->box, glay_fragment_box(it->fragment))) {
    return false;
  }
  if (!it->copy && c->page_at != SIZE_MAX) {
    /* Its other pieces may be on other pages: those of all pages are the box. */
    GLAY_Pseudo pseudo;
    const void * of = glaypaint__piece_key(c->painter, it->box, &pseudo);
    glaypaint__pages_pieces(c->painter->pages, it->page, of, pseudo, &seen, &count, &before, &total, ends);
  }
  const bool pages = count > 0;
  /* A stretch of a line: the box is as long as all of them, one after the other. */
  for (size_t i = pieces ? pieces->first : 0; i; i = c->places[i - 1].next) {
    const GLAY_PaintItem * k = glay_paint_list_item(c->plist, i - 1);
    GLAY_FragmentIndexEntry at;
    if (k->fragment && glay_fragment_index_find(c->index, k->fragment, &at) && at.past) {
      continue;
    }
    const double extent = glaypaint__piece_extent(k, style, NULL);
    if (k->fragment == it->fragment) {
      seen = c->places[i - 1].seen; /* (those of all pages before it) */
      before = c->places[i - 1].before;
    }
    if (!pages) {
      total += extent;
      count++;
      ends[0] = ends[0] ? ends[0] : k->fragment;
      ends[1] = k->fragment;
    }
  }
  if (count < 2) {
    return false;
  }
  (void)glaypaint__piece_extent(it, style, &forward);
  memset(out, 0, sizeof *out);
  out->fragment = it->fragment;
  out->piece = out->whole = border;
  out->cut[start] = seen > 0;
  out->cut[end] = seen + 1 < count;
  out->end[start] = ends[0];
  out->end[end] = ends[1];
  if (across) {
    out->whole.w = total;
    out->whole.x = forward ? border.x - before : border.x + border.w + before - total;
  }
  else {
    out->whole.h = total;
    out->whole.y = forward ? border.y - before : border.y + border.h + before - total;
  }
  out->width = across ? total : unit_px(it->rect.width);
  out->height = across ? unit_px(it->rect.height) : total;
  return true;
}

/** box_surface() for the clip or the mask of the group that `it` begins: under `slice` the undivided box is what they are of. */
static GLAYPAINT_Result effect_surface(Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, GLAYPAINT_Surface * surface,
    GLAYPAINT_BoxGeometry * geometry) {
  Slice slice;
  GLAYPAINT_Result r;
  if (slice_group(c, it, style, &slice)) {
    c->slice = slice;
  }
  r = box_surface(c, it, style, surface, geometry);
  memset(&c->slice, 0, sizeof c->slice);
  return r;
}

/**
 * `clip-path` and `clip` of the box that has just begun: a scene clip around the whole of what it draws (its own group's result
 * included), so that the group's filter is applied first, then the clip, then the mask and the opacity (CSS Masking 1, "Order of
 * Operations"). The chain's own clips are closed first, as before a group, so that the two nest. The `clip` of a box that is no
 * stacking context is a node of the chain of all that is under it, some of which is drawn after the box. An inline box in pieces has a group for
 * each of them.
 */
static GLAYPAINT_Result clip_frame_begin(Ctx * c, const GLAY_PaintItem * it) {
  const GMARK_CSS_Computed_Style * style = it->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL;
  static const bool kinds[2] = {false, true};
  if (!style || it->first_line || it->node >= c->node_count || outside(c, it->box)) {
    return GLAYPAINT_OK; /* (what clips the box is round its own group, which a first line's is in) */
  }
  if (c->painter->embedded_root && it->box == c->painter->embedded_root) {
    return GLAYPAINT_OK; /* (that of a `foreignObject` is the drawing's that holds it, in whose units it is) */
  }
  for (int k = 0; k < 2; k++) {
    GLAYPAINT_Surface surface;
    GLAYPAINT_BoxGeometry geometry;
    GLAYPAINT_Result r;
    unsigned pushed = 0;
    if ((kinds[k] && it->kind != GLAY_PAINT_CONTEXT_BEGIN) || !glaypaint__clip_path_active(c->painter, style, kinds[k])) {
      continue;
    }
    if ((r = clips_close(c)) != GLAYPAINT_OK || (r = effect_surface(c, it, style, &surface, &geometry)) != GLAYPAINT_OK ||
        (r = count_item(c)) != GLAYPAINT_OK || (r = glaypaint__clip_path_push(&surface, &geometry, kinds[k], &pushed)) != GLAYPAINT_OK) {
      return r;
    }
    if (pushed && !k && ++c->clip_paths > c->painter->limits.max_mask_depth) {
      r = GLAYPAINT_ERR_LIMIT;
    }
    if (pushed) {
      /* `clip-path` can be several clips: how many past the first is kept above the two flags. */
      c->fflags[c->frame_count - 1] |= k ? FRAME_CLIP : (unsigned char)(FRAME_CLIP_PATH | ((pushed - 1) << 2));
    }
    if (r != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

/** The clips of the box that ends are popped, innermost first. */
static GLAYPAINT_Result clip_frame_end(Ctx * c, unsigned flags) {
  GLAYPAINT_Result r;
  for (unsigned bit = FRAME_CLIP; bit; bit = bit == FRAME_CLIP ? FRAME_CLIP_PATH : 0) {
    if (flags & bit) {
      unsigned n = bit == FRAME_CLIP_PATH ? 1 + (flags >> 2) : 1;
      c->clip_paths -= bit == FRAME_CLIP_PATH;
      for (unsigned i = 0; i < n; i++) {
        if ((r = clips_close(c)) != GLAYPAINT_OK || (r = clip_pop(c)) != GLAYPAINT_OK) {
          return r;
        }
      }
    }
  }
  return GLAYPAINT_OK;
}

/** Draw into `list` from here on: the walker's surfaces, the text, and the plane that is open. */
static void list_set(Ctx * c, GSHSCENE_List * list) {
  c->list = list;
  if (c->planes) {
    c->planes[c->cur].list = list;
  }
  glaypaint__text_set_list(c->text, list);
}

/** The extent of the plane's ink takes in the rectangle `at` (x0, y0, x1, y1). */
static void plane_join(Plane * p, const double at[4]) {
  for (int k = 0; k < 4; k++) {
    if (at[k] - at[k] != 0.0) {
      return; /* (an infinity: nothing is drawn there) */
    }
  }
  for (int k = 0; k < 2; k++) {
    p->bb[k] = p->have_bb ? dmin(p->bb[k], at[k]) : at[k];
    p->bb[2 + k] = p->have_bb ? dmax(p->bb[2 + k], at[2 + k]) : at[2 + k];
  }
  p->have_bb = true;
}

static void plane_enter(Ctx * c, size_t id);

/**
 * The backdrop filter of a box that is drawn in a plane of its own outside any 3D rendering context (turned under a perspective): what is behind it is
 * what the plane above has, and the plane's own list holds nothing to filter. The filter is drawn there, within the quadrilateral that the box's
 * border box is seen as, before the plane is placed. Chromium does so; Firefox filters nothing. The corners are not rounded.
 */
static GLAYPAINT_Result backdrop_under_plane(Ctx * c, const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, double opacity) {
  const size_t own = c->cur, node = c->planes[own].node;
  const size_t bnode = c->bpar[node], at = bnode == SIZE_MAX ? 0 : bnode;
  const double x0 = unit_px(it->rect.x), y0 = unit_px(it->rect.y), x1 = x0 + unit_px(it->rect.width), y1 = y0 + unit_px(it->rect.height);
  double up[16], rel[16], h[9], quad[4][2], bb[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY};
  GLAYPAINT_Surface surface;
  GLAYPAINT_FilterChain chain;
  const GSHSCENE_Resource * res = NULL, * mask = NULL;
  GSHSCENE_List * outline = NULL, * outer;
  GSHGEOM_Path * path = NULL;
  static const double white[4] = {1, 1, 1, 1};
  size_t host = 0;
  GLAYPAINT_Result r;
  if (bnode == SIZE_MAX) {
    memcpy(up, c->raw4[node], sizeof up);
  }
  else {
    aff_to_m4(&c->map[bnode], rel);
    glaypaint__matrix_multiply(up, rel, c->raw4[node]);
  }
  if (glaypaint__is_keyword(gmark_css_computed_root(style, c->painter->props.backface_visibility), "hidden") && glaypaint__matrix_back_faces(c->raw4[node])) {
    return GLAYPAINT_OK;
  }
  glaypaint__homography(up, h);
  for (int k = 0; k < 4; k++) {
    const double x = k == 1 || k == 2 ? x1 : x0, y = k > 1 ? y1 : y0;
    const double w = h[6] * x + h[7] * y + h[8];
    if (!(w > 1e-4)) {
      return GLAYPAINT_OK; /* (a corner behind the viewer) */
    }
    quad[k][0] = (h[0] * x + h[1] * y + h[2]) / w;
    quad[k][1] = (h[3] * x + h[4] * y + h[5]) / w;
    bb[0] = dmin(bb[0], quad[k][0]);
    bb[1] = dmin(bb[1], quad[k][1]);
    bb[2] = dmax(bb[2], quad[k][0]);
    bb[3] = dmax(bb[3], quad[k][1]);
  }
  double area = 0;
  for (int k = 0; k < 4; k++) {
    area += quad[k][0] * quad[(k + 1) % 4][1] - quad[(k + 1) % 4][0] * quad[k][1];
  }
  if (!(fabs(area) > 1e-6)) {
    return GLAYPAINT_OK; /* (edge-on: nothing is seen through it) */
  }
  if ((r = plane_for(c, at, NULL, &host)) != GLAYPAINT_OK) {
    return r;
  }
  plane_enter(c, host);
  r = activate(c, at);
  if (r == GLAYPAINT_OK) {
    const GLAYPAINT_Rect box = {bb[0], bb[1], bb[2] - bb[0], bb[3] - bb[1]};
    surface_make(c, c->map[at], &surface);
    r = glaypaint__filter_read(&surface, style, glaypaint__used_zoom(style), true, &box, &chain);
    if (r == GLAYPAINT_OK) {
      if (chain.count && !chain.hides) {
        res = chain.step[0].filter;
        chain.count = 0; /* the reference is `res`'s now */
      }
      glaypaint__filter_chain_release(&chain);
    }
  }
  if (r == GLAYPAINT_OK && res) {
    /* The quadrilateral as a mask, for the clip of a backdrop filter must not cut what the filter reads. */
    if (gshscene_list_create(NULL, NULL, c->store, &outline) != GSHSCENE_OK) {
      r = GLAYPAINT_ERR_OOM;
    }
    else if ((r = path_new(c, &path)) == GLAYPAINT_OK) {
      GSHGEOM_Result g = GSHGEOM_OK;
      for (int k = 0; k < 4 && g == GSHGEOM_OK; k++) {
        const GSHGEOM_Point q = {quad[k][0], quad[k][1], 0};
        g = k == 0 ? gshgeom_path_move_to(path, q) : gshgeom_path_line_to(path, q);
      }
      if ((r = from_geom(g == GSHGEOM_OK ? gshgeom_path_close(path) : g)) != GLAYPAINT_OK) {
        gshgeom_path_destroy(path);
      }
      else {
        outer = c->list;
        c->list = outline;
        r = fill_path(c, path, GSHGEOM_FILL_NONZERO, white, aff_identity());
        c->list = outer;
      }
    }
    if (r == GLAYPAINT_OK) {
      r = glaypaint__alpha_mask(&surface, outline, &mask);
    }
    else {
      gshscene_list_destroy(outline);
    }
    if (r == GLAYPAINT_OK && (r = count_item(c)) == GLAYPAINT_OK &&
        (r = glaypaint__filter_group_push(c->list, res, mask, true /* of the backdrop */, opacity, (unsigned)GSHSCENE_COMPOSITE_SRC_OVER)) == GLAYPAINT_OK) {
      r = glaypaint__group_pop(c->list);
      if (r == GLAYPAINT_OK && host) {
        plane_join(&c->planes[host], bb);
      }
    }
  }
  gshscene_resource_release(mask);
  gshscene_resource_release(res);
  plane_enter(c, own);
  return r;
}

/** A stacking context begins: a scene group when the plan says so (group.c), else only a place in the stack of contexts. */
static GLAYPAINT_Result group_begin(Ctx * c, const GLAY_PaintItem * it, size_t index) {
  GLAYPAINT_GroupEffect e;
  GLAYPAINT_Result r;
  const GSHSCENE_Resource * mask = NULL;
  const GMARK_CSS_Computed_Style * style = item_style(c, it);
  bool grouped = index < c->plan.count && c->plan.grouped[index], capture = false;
  GLAYPAINT_FilterChain chain;
  Group * g;
  memset(&chain, 0, sizeof chain);
  if (!(c->groups = grow(c, c->groups, &c->group_cap, c->group_count + 1, sizeof *c->groups))) {
    return GLAYPAINT_ERR_OOM;
  }
  g = &c->groups[c->group_count++];
  memset(g, 0, sizeof *g);
  g->floor = c->clip_floor;
  g->reach = c->group_count > 1 ? g[-1].reach : 0;
  if (!grouped || outside(c, it->box)) {
    return GLAYPAINT_OK;
  }
  if (c->painter->embedded_root && it->box == c->painter->embedded_root) {
    /* The effects of a `foreignObject` are the drawing's that holds it; that what is in it blends with nothing outside is kept here. */
    static const GLAYPAINT_GroupEffect alone = {.opacity = 1.0, .blend = GSHSCENE_COMPOSITE_SRC_OVER};
    if ((r = clips_close(c)) != GLAYPAINT_OK || (r = count_item(c)) != GLAYPAINT_OK || (r = glaypaint__group_push(c->list, &alone)) != GLAYPAINT_OK) {
      return r;
    }
    g->pops = 1;
    return GLAYPAINT_OK;
  }
  if ((r = glaypaint__item_effect(c->painter, it, &e)) != GLAYPAINT_OK || (r = clips_close(c)) != GLAYPAINT_OK) {
    return r;
  }
  if (e.backdrop) {
    /* Each fragment has the backdrop of its own place (CSS Fragmentation 3, 5.5: "graphical effects ... are applied per fragment"). */
    Slice slice;
    const bool sliced = slice_group(c, it, style, &slice);
    const bool apart = c->planes && c->cur && c->planes[c->cur].node && c->planes[c->cur].face == it->box && !it->rendering_context && !c->mask_lock;
    const Aff * m = &c->map[it->node];
    /* A box seen edge-on shows nothing of what is behind it, and its filter is not asked for. */
    const bool edge_on = !apart && fabs(m->a * m->d - m->b * m->c) < 1e-9;
    if (!edge_on && (r = apart ? backdrop_under_plane(c, it, style, e.opacity) : backdrop_draw(c, it, sliced ? &slice : NULL, style, e.opacity)) != GLAYPAINT_OK) {
      return r;
    }
  }
  if (e.filtered) {
    GLAYPAINT_Surface surface;
    Rect border = device_bounding_box(c, it), ink = border;
    /* (The root's is left: what is far off the page would take its region past any number.) */
    const bool refers = style && glaypaint__filter_refers(c->painter, style) && !is_inline(c->painter, it->box) && c->frame_count > 1;
    if (refers && (r = filter_reference_box(c, it, index, &ink)) != GLAYPAINT_OK) {
      gshscene_resource_release(mask);
      return r;
    }
    GLAYPAINT_Rect box = {border.x, border.y, border.w, border.h};
    const GLAYPAINT_Rect reach = {ink.x, ink.y, ink.w, ink.h};
    surface_make(c, c->map[it->node], &surface);
    surface.ink = refers ? &reach : NULL;
    if ((r = glaypaint__filter_read(&surface, style, glaypaint__used_zoom(style), false, &box, &chain)) != GLAYPAINT_OK) {
      gshscene_resource_release(mask);
      return r;
    }
  }
  if (e.filtered && c->planes) {
    Plane * p = &c->planes[c->cur];
    double reach = 0, region[4];
    bool regioned = false;
    if (!glaypaint__filter_chain_reach(&chain, &reach, region, &regioned)) {
      p->unbounded = true;
    }
    if (regioned) {
      plane_join(p, region);
    }
    g->reach += reach;
    p->reach = dmax(p->reach, g->reach);
  }
  for (size_t k = 0; k < chain.count; k++) {
    capture = capture || chain.step[k].skew;
  }
  capture = capture || chain.hides;
  if (e.masked) {
    GLAYPAINT_Surface surface;
    GLAYPAINT_BoxGeometry geometry;
    if ((r = effect_surface(c, it, style, &surface, &geometry)) != GLAYPAINT_OK || (r = glaypaint__mask_build(&surface, &geometry, &mask)) != GLAYPAINT_OK) {
      glaypaint__filter_chain_release(&chain);
      return r;
    }
  }
  r = clips_close(c);
  /* The ancestors' clips cut what a filter makes, not what it reads (Filter Effects 1, "FilterProperty"): they are opened
     around the group and held there. The box's own overflow clip is inside it. */
  if (r == GLAYPAINT_OK && chain.count && !capture && !c->mask_lock) {
    size_t node = it->node;
    const GLAY_PaintNode * n = c->is_clip[node] ? glay_paint_list_node(c->plist, node) : NULL;
    if (n && glay_fragment_box(n->fragment) == it->box) {
      node = c->clip_parent[node];
    }
    if (!under_masked_overflow(c, node) && (r = activate(c, node)) == GLAYPAINT_OK) {
      c->clip_floor = c->open_count;
    }
  }
  if (r == GLAYPAINT_OK && (r = count_item(c)) == GLAYPAINT_OK) {
    /* One step that needs no picture is the context's own group; more, or a picture, are groups inside it, the first step innermost. */
    const bool folded = !capture && chain.count == 1;
    r = glaypaint__group_push_full(c->list, &e, folded ? chain.step[0].filter : NULL, mask);
    if (r == GLAYPAINT_OK) {
      g->pops = 1;
      if (c->planes) {
        c->planes[c->cur].groups++;
      }
    }
    for (size_t k = chain.count; r == GLAYPAINT_OK && !folded && !capture && k-- > 0;) {
      if ((r = count_item(c)) == GLAYPAINT_OK &&
          (r = glaypaint__filter_group_push(c->list, chain.step[k].filter, NULL, false, 1.0, (unsigned)GSHSCENE_COMPOSITE_SRC_OVER)) == GLAYPAINT_OK) {
        g->pops++;
      }
    }
  }
  gshscene_resource_release(mask);
  if (r == GLAYPAINT_OK && capture) {
    GSHSCENE_List * content = NULL;
    g->chain = c->painter->allocator.malloc_fn(c->painter->allocator.ctx, sizeof *g->chain);
    if (!g->chain || gshscene_list_create(NULL, NULL, c->store, &content) != GSHSCENE_OK) {
      c->painter->allocator.free_fn(c->painter->allocator.ctx, g->chain);
      g->chain = NULL;
      r = GLAYPAINT_ERR_OOM;
    }
    else {
      *g->chain = chain;
      g->outer = c->list;
      list_set(c, content);
      return GLAYPAINT_OK;
    }
  }
  glaypaint__filter_chain_release(&chain);
  return r;
}

/** The content captured for the filters of `g` goes through them, one step inside the next, into the list it was begun in. */
static GLAYPAINT_Result group_capture_end(Ctx * c, Group * g) {
  GSHSCENE_List * content = c->list;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  list_set(c, g->outer);
  const size_t from = c->painter->tag ? gshscene_list_count(g->outer) : 0;
  if (g->chain->hides) {
    gshscene_list_destroy(content);
  }
  else {
    GLAYPAINT_Surface surface;
    for (size_t k = 0; r == GLAYPAINT_OK && k < g->chain->count; k++) {
      GSHSCENE_List * next = NULL;
      surface_make(c, c->map[0], &surface);
      if (k + 1 < g->chain->count) {
        if (gshscene_list_create(NULL, NULL, c->store, &next) != GSHSCENE_OK) {
          gshscene_list_destroy(content);
          r = GLAYPAINT_ERR_OOM;
          break;
        }
        surface.list = next;
      }
      r = glaypaint__filtered_instance(&surface, content, &g->chain->step[k]);
      if (r != GLAYPAINT_OK) {
        gshscene_list_destroy(next);
      }
      content = next;
    }
    if (!g->chain->count) {
      gshscene_list_destroy(content);
    }
  }
  if (r == GLAYPAINT_OK && c->painter->tag) {
    r = tag_from(g->outer, from, c->tag);
  }
  return r;
}

/** Release what an open context holds; `list_set` has put the outer list back, or the painting failed. */
static void group_drop(Ctx * c, Group * g) {
  if (g->chain) {
    glaypaint__filter_chain_release(g->chain);
    c->painter->allocator.free_fn(c->painter->allocator.ctx, g->chain);
    g->chain = NULL;
  }
}

/** An isolated group of the canvas's color and layers ends. */
static GLAYPAINT_Result canvas_group_end(Ctx * c) {
  GLAYPAINT_Result r;
  if (!c->canvas_group) {
    return GLAYPAINT_OK;
  }
  c->canvas_group = false;
  if ((r = clips_close(c)) != GLAYPAINT_OK) {
    return r;
  }
  return glaypaint__group_pop(c->list);
}

/** A stacking context ends. */
static GLAYPAINT_Result group_end(Ctx * c) {
  GLAYPAINT_Result r;
  Group * g;
  if (!c->group_count) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (c->canvas_group && c->group_count == c->canvas_depth && (r = canvas_group_end(c)) != GLAYPAINT_OK) {
    return r;
  }
  g = &c->groups[--c->group_count];
  if (!g->pops) {
    return GLAYPAINT_OK;
  }
  if (c->planes) {
    c->planes[c->cur].groups--;
  }
  r = clips_close(c);
  c->clip_floor = g->floor;
  if (r == GLAYPAINT_OK && g->chain) {
    r = group_capture_end(c, g);
  }
  if (r != GLAYPAINT_OK) {
    if (g->chain && c->list != g->outer) {
      gshscene_list_destroy(c->list); /* the content that was not captured */
      list_set(c, g->outer);
    }
    group_drop(c, g);
    return r;
  }
  group_drop(c, g);
  for (unsigned k = 0; r == GLAYPAINT_OK && k < g->pops; k++) {
    r = glaypaint__group_pop(c->list);
  }
  return r;
}

/* What the text lowering asks of the walker. */
static GLAYPAINT_Result text_surface(void * user, size_t node, GLAYPAINT_Surface * out) {
  Ctx * c = user;
  surface_make(c, c->map[node], out);
  return GLAYPAINT_OK;
}

/** The fragments of a box as the paint list has them, joined: what `content-box`, `padding-box` and `border-box` name for text. */
static bool text_box_rects(void * user, const GLAY_Box * box, const void * line, size_t copy, GLAYPAINT_BoxRects * out) {
  Ctx * c = user;
  const size_t n = glay_paint_list_count(c->plist);
  const GMARK_CSS_Computed_Style * own = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  const Piece * pieces = piece_round(c, box, copy);
  GMARK_CSS_Flow flow = own ? gmark_css_computed_flow(own) : (GMARK_CSS_Flow){0};
  const GMARK_CSS_Side start = own ? gmark_css_flow_inline_side(&flow, false) : GMARK_CSS_SIDE_LEFT;
  const bool across = start == GMARK_CSS_SIDE_LEFT || start == GMARK_CSS_SIDE_RIGHT; /* lines are rows */
  double before = pieces ? pieces->start : 0, mid = 0;
  size_t page = SIZE_MAX, seen = 0;
  memset(out, 0, sizeof *out);
  if (line) {
    /* `clone`: the fragment on this line, which is the one whose rows the line's text stands in. */
    for (size_t i = 0; i < n; i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(c->plist, i);
      if (it->kind == GLAY_PAINT_TEXT && (const void *)it->fragment == line && it->copy == copy) {
        mid = across ? (unit_px(it->rect.y) + unit_px(it->rect.height) / 2)
                     : (unit_px(it->rect.x) + unit_px(it->rect.width) / 2);
        break;
      }
    }
  }
  for (size_t i = 0; i < n; i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(c->plist, i);
    const GMARK_CSS_Computed_Style * style;
    double r[4];
    if (it->kind != GLAY_PAINT_DECORATIONS || it->box != box || (pieces && it->copy != pieces->copy)) {
      continue;
    }
    r[0] = glaypaint__snap(unit_px(it->rect.x));
    r[1] = glaypaint__snap(unit_px(it->rect.y));
    r[2] = glaypaint__snap(unit_px(it->rect.x) + unit_px(it->rect.width));
    r[3] = glaypaint__snap(unit_px(it->rect.y) + unit_px(it->rect.height));
    double extent = 0;
    bool forward = true;
    if (pieces && it->page != page) {
      page = it->page;
      piece_page(c, pieces, page, &seen, &before);
    }
    if (line && own) {
      extent = glaypaint__piece_extent(it, own, &forward);
      if (r[across ? 1 : 0] > mid || r[across ? 3 : 2] < mid) {
        before += extent;
        continue;
      }
      if (!out->count && pieces) {
        const int k = across ? 0 : 1;
        memcpy(out->whole, r, sizeof r);
        out->whole[k] = forward ? r[k] - before : r[k + 2] + before - pieces->total;
        out->whole[k + 2] = out->whole[k] + pieces->total;
      }
      before += extent;
    }
    if (!out->count) {
      memcpy(out->rect, r, sizeof r);
      out->node = it->node;
      style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
      if (style) {
        static const char * const widths[4] = {"border-top-width", "border-right-width", "border-bottom-width", "border-left-width"};
        static const char * const styles[4] = {"border-top-style", "border-right-style", "border-bottom-style", "border-left-style"};
        for (int k = 0; k < 4; k++) {
          const GMARK_CSS_Property_Id w = gmark_css_registry_find_property(c->painter->registry, widths[k], strlen(widths[k]));
          const GMARK_CSS_Property_Id st = gmark_css_registry_find_property(c->painter->registry, styles[k], strlen(styles[k]));
          double px = 0;
          const GMARK_CSS_Value * sv = gmark_css_computed_root(style, st);
          if (!glaypaint__is_keyword(sv, "none") && !glaypaint__is_keyword(sv, "hidden") &&
              glaypaint__read_length(gmark_css_computed_root(style, w), glaypaint__used_zoom(style), 0, &px)) {
            out->border[k] = px >= 1 ? (double)(long)px : px > 0 ? 1 : 0;
          }
        }
      }
      GLAY_Unit units[4];
      if (it->fragment && glay_fragment_padding(it->fragment, units)) {
        for (int k = 0; k < 4; k++) {
          out->padding[k] = glaypaint__snap(unit_px(units[k]));
        }
      }
    }
    else {
      out->rect[0] = r[0] < out->rect[0] ? r[0] : out->rect[0];
      out->rect[1] = r[1] < out->rect[1] ? r[1] : out->rect[1];
      out->rect[2] = r[2] > out->rect[2] ? r[2] : out->rect[2];
      out->rect[3] = r[3] > out->rect[3] ? r[3] : out->rect[3];
    }
    out->count++;
  }
  return out->count > 0;
}

/** Run the text of `box` through the text lowering with nothing drawn (`fill-box` and `stroke-box`). */
static GLAYPAINT_Result text_measure(void * user, const GLAY_Box * box, const void * line, size_t copy, bool stroke, bool sliced) {
  Ctx * c = user;
  const Piece * pieces = piece_round(c, box, copy);
  const size_t n = glay_paint_list_count(c->plist);
  GLAYPAINT_Result r = GLAYPAINT_OK;
  glaypaint__text_measure_begin(c->text, box, line, stroke);
  for (size_t i = 0; i < n && r == GLAYPAINT_OK; i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(c->plist, i);
    if (it->kind == GLAY_PAINT_TEXT && it->box && glaypaint__text_in_mask(c->text, it->box)) {
      const Piece * of = piece_round(c, box, it->copy);
      if (pieces && of && of != pieces) {
        continue; /* the same box in another copy of a repeated header */
      }
      if (sliced) {
        /* Where this line's fragment begins in the unbroken box: what the line covers is kept in that box's coordinates. */
        GLAYPAINT_BoxRects piece;
        if (!text_box_rects(c, box, it->fragment, it->copy, &piece)) {
          continue;
        }
        glaypaint__text_measure_shift(c->text, -piece.whole[0], -piece.whole[1]);
      }
      r = glaypaint__text_item(c->text, it);
    }
  }
  glaypaint__text_measure_end(c->text);
  return r;
}

static GLAYPAINT_Result text_activate(void * user, size_t node) {
  GLAYPAINT_Result r = glaypaint__text_settle(((Ctx *)user)->text);
  return r != GLAYPAINT_OK ? r : activate((Ctx *)user, node);
}

static void text_node_map(void * user, size_t node, double m[6]) {
  const Aff * a = &((Ctx *)user)->map[node];
  m[0] = a->a;
  m[1] = a->b;
  m[2] = a->c;
  m[3] = a->d;
  m[4] = a->e;
  m[5] = a->f;
}

static GLAYPAINT_Result text_count(void * user) {
  return count_item((Ctx *)user);
}

static GLAYPAINT_Result text_refuse(void * user, const char * property, const char * owner) {
  return refuse((Ctx *)user, property, owner);
}

/**
 * The geometry of the text of `c->mask_box` and its in-flow and floated descendants, in opaque black, drawn in the clip state the
 * scene list is in (CSS Backgrounds 4, `background-clip`: "the geometry of the text including any decorations and emphasis marks").
 * The paint list is scanned whole: a descendant's text may come before the box's own background (a negative z-index context of the
 * ancestor) or after (a later context). The clips an item is inside that are not open are pushed for it and popped after.
 */
static GLAYPAINT_Result text_mask(void * user) {
  Ctx * c = user;
  size_t n = glay_paint_list_count(c->plist);
  GLAYPAINT_Result r = GLAYPAINT_OK;
  if (!c->mask_box) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  glaypaint__text_mask_begin(c->text, c->mask_box);
  c->mask_lock = true;
  for (size_t i = 0; i < n && r == GLAYPAINT_OK; i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(c->plist, i);
    size_t pushed = 0, b;
    if ((it->kind != GLAY_PAINT_TEXT && it->kind != GLAY_PAINT_ANNOTATION && it->kind != GLAY_PAINT_DECORATIONS) || !it->box || !glaypaint__text_in_mask(c->text, it->box)) {
      continue;
    }
    {
      /* What is in another plane is drawn through the maps of that one. */
      size_t id;
      if (plane_for(c, it->node, it, &id) != GLAYPAINT_OK || id != c->cur) {
        continue;
      }
    }
    /* The clips of the item's chain that are not open, outermost first. */
    b = it->node < c->node_count && c->is_clip[it->node] ? it->node : c->clip_parent[it->node];
    for (size_t k = 0; b != 0 && r == GLAYPAINT_OK; k++) {
      bool is_open = false;
      for (size_t o = 0; o < c->open_count && !is_open; o++) {
        is_open = c->open[o] == b;
      }
      if (is_open) {
        break;
      }
      c->pending[k] = b;
      pushed = k + 1;
      b = c->clip_parent[b];
    }
    for (size_t k = pushed, done = 0; k-- > 0 && r == GLAYPAINT_OK; done++) {
      r = clip_node_push(c, c->pending[k]);
      if (r != GLAYPAINT_OK) {
        pushed = done; /* the ones pushed are popped below */
      }
    }
    if (r == GLAYPAINT_OK) {
      r = it->kind == GLAY_PAINT_TEXT         ? glaypaint__text_item(c->text, it)
          : it->kind == GLAY_PAINT_ANNOTATION ? glaypaint__text_annotation(c->text, it)
                                              : glaypaint__text_letter(c->text, it);
    }
    for (size_t k = pushed; k-- > 0;) {
      GLAYPAINT_Result q = node_pop(c, c->pending[k]);
      r = r != GLAYPAINT_OK ? r : q;
    }
  }
  c->mask_lock = false;
  glaypaint__text_mask_end(c->text);
  return r;
}

/** A line's run, drawn with what goes with it (text.c). */
static GLAYPAINT_Result text_line(Ctx * c, const GLAY_PaintItem * it) {
  return glaypaint__text_item(c->text, it);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Planes and 3D rendering contexts                                                                                   */
/* ---------------------------------------------------------------------------------------------------------------- */

/* What is drawn in a plane goes into a list of its own, which becomes a picture when the plane is complete: at the end of the box that
   owns it (the root of its 3D rendering context, or the box itself when it is in none). The planes of one context are then put in
   depth order, cut where they cross (plane.c) and drawn into the list of the plane the context is in, each piece through the
   homography the plane's matrix gives it (CSS Transforms 2, "3D Rendering Contexts"; the scene's projective item). The nesting of
   planes follows the chain: a context whose root is flat in an element that is itself a plane is drawn into that plane's picture. */

static const GLAY_Box * node_box(const Ctx * c, size_t node) {
  const GLAY_PaintNode * n = node < c->node_count ? glay_paint_list_node(c->plist, node) : NULL;
  return n && n->fragment ? glay_fragment_box(n->fragment) : NULL;
}

/** Make a plane: its list, and room for the clips open in it. */
static GLAYPAINT_Result plane_new(Ctx * c, size_t node, size_t anchor, const GLAY_Box * owner, const GLAY_Box * face, size_t * id) {
  Plane * p;
  const GLAYPAINT_Allocator * a = &c->painter->allocator;
  if (!(p = grow(c, c->planes, &c->plane_cap, c->plane_count + 1, sizeof *c->planes))) {
    return GLAYPAINT_ERR_OOM;
  }
  c->planes = p;
  p = &c->planes[c->plane_count];
  memset(p, 0, sizeof *p);
  p->node = node;
  p->anchor = anchor;
  p->owner = owner;
  p->face = face;
  if (gshscene_list_create(NULL, NULL, c->store, &p->list) != GSHSCENE_OK) {
    return GLAYPAINT_ERR_OOM;
  }
  if (!(p->open = a->calloc_fn(a->ctx, c->max_clip_depth + 2, sizeof *p->open))) {
    gshscene_list_destroy(p->list);
    p->list = NULL;
    return GLAYPAINT_ERR_OOM;
  }
  if (node) {
    c->node_plane[node] = c->plane_count;
  }
  *id = c->plane_count++;
  return GLAYPAINT_OK;
}

/**
 * What is drawn in the plane `*id` after another plane of its context was begun comes after that one in painting order, which
 * coplanar planes are drawn in: it goes in a further plane, at the same place. An end belongs where its beginning is.
 */
static GLAYPAINT_Result plane_after(Ctx * c, const GLAY_PaintItem * it, size_t * id) {
  const Plane * p = &c->planes[*id];
  bool later = false;
  if (p->groups || (it && (it->kind == GLAY_PAINT_CONTEXT_END || it->kind == GLAY_PAINT_CONTAINER_END))) {
    return GLAYPAINT_OK;
  }
  for (size_t i = *id + 1; i < c->plane_count && !later; i++) {
    later = !c->planes[i].done && c->planes[i].owner == p->owner;
  }
  return later ? plane_new(c, p->node, p->anchor, p->owner, p->face, id) : GLAYPAINT_OK;
}

/**
 * The plane something drawn through chain node `node` is in, made when there is none yet; 0 for the device's. `it` is the item that
 * asks (NULL: a lookup of the host of a plane, which exists). A context whose root has no transform node is drawn in a plane of its own
 * (a Virtual): so is what its flat members hold.
 */
static GLAYPAINT_Result plane_for(Ctx * c, size_t node, const GLAY_PaintItem * it, size_t * id) {
  size_t pn = node < c->node_count ? c->plane_of[node] : 0;
  GLAYPAINT_Result r;
  *id = 0;
  if (c->virtual_count) {
    Virtual * v = &c->virtuals[c->virtual_count - 1];
    if (pn == c->plane_of[v->anchor]) {
      if (!v->plane && (r = plane_new(c, 0, v->anchor, v->box, v->box, &v->plane)) != GLAYPAINT_OK) {
        return r;
      }
      r = plane_after(c, it, &v->plane);
      *id = v->plane;
      return r;
    }
  }
  if (pn) {
    if (!c->node_plane[pn]) {
      const GLAY_Box * box = node_box(c, pn);
      const GLAY_Box * rc = it && it->box == box ? it->rendering_context : NULL;
      if ((r = plane_new(c, pn, 0, rc ? rc : box, box, &c->node_plane[pn])) != GLAYPAINT_OK) {
        c->node_plane[pn] = 0;
        return r;
      }
    }
    if ((r = plane_after(c, it, &c->node_plane[pn])) != GLAYPAINT_OK) {
      return r;
    }
    *id = c->node_plane[pn];
  }
  return GLAYPAINT_OK;
}

/** Draw into the plane `id` from now on (0: the device's), with the clips that are open in its list. */
static void plane_enter(Ctx * c, size_t id) {
  Plane * o, * n;
  if (id == c->cur) {
    return;
  }
  o = &c->planes[c->cur];
  n = &c->planes[id];
  o->open = c->open;
  o->open_count = c->open_count;
  o->floor = c->clip_floor;
  c->open = n->open;
  c->open_count = n->open_count;
  c->clip_floor = n->floor;
  c->list = n->list;
  c->cur = id;
  glaypaint__text_set_list(c->text, c->list);
}

/** How far a box's ink reaches past its border box, in its own pixels. A plane's picture covers the ink of what is drawn in it and no more. */
static GLAYPAINT_Result ink_reach(Ctx * c, const GMARK_CSS_Computed_Style * style, bool text, double * reach) {
  const GLAYPAINT_Props * P = &c->painter->props;
  GLAYPAINT_Shadow * shadows = NULL;
  size_t count = 0;
  double zoom = glaypaint__used_zoom(style);
  GLAYPAINT_Result r;
  *reach = 0;
  if (text) {
    r = glaypaint__shadows_read(c->painter, style, zoom, true, c->report, NULL, NULL, &shadows, &count);
  }
  else {
    r = glaypaint__shadows_read(c->painter, style, zoom, false, c->report, NULL, NULL, &shadows, &count);
  }
  if (r != GLAYPAINT_OK) {
    return r;
  }
  for (size_t i = 0; i < count; i++) {
    double reach_i = shadows[i].inset ? 0 : dmax(fabs(shadows[i].dx), fabs(shadows[i].dy)) + shadows[i].spread + 1.5 * shadows[i].blur;
    *reach = dmax(*reach, reach_i);
  }
  glaypaint__shadows_free(c->painter, shadows);
  if (!text) {
    double width = 0, offset = 0;
    const GMARK_CSS_Value * os = gmark_css_computed_root(style, P->outline_style);
    if (!glaypaint__is_keyword(os, "none") && !glaypaint__is_keyword(os, "hidden") &&
        glaypaint__read_length(gmark_css_computed_root(style, P->outline_width), zoom, 0, &width) &&
        read_outline_offset(style, P, zoom, width, &offset)) {
      *reach = dmax(*reach, width + dmax(offset, 0) + (glaypaint__is_keyword(os, "auto") ? 8 * zoom : 0));
    }
    {
      double border = 0, bw = 0, out = 0;
      for (int k = 0; k < 4; k++) {
        if (glaypaint__read_length(gmark_css_computed_root(style, P->border_width[k]), zoom, 0, &bw)) {
          border = dmax(border, bw);
        }
      }
      if ((r = glaypaint__border_image_reach(c->painter, style, zoom, border, &out)) != GLAYPAINT_OK) {
        return r;
      }
      *reach = dmax(*reach, out);
    }
  }
  return GLAYPAINT_OK;
}

/** What the item `it`, which is drawn in the current plane, adds to the extent of the plane's ink. */
static GLAYPAINT_Result plane_extent(Ctx * c, const GLAY_PaintItem * it) {
  Plane * p = &c->planes[c->cur];
  const GMARK_CSS_Computed_Style * style = it->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL;
  double x0 = unit_px(it->rect.x), y0 = unit_px(it->rect.y);
  double x1 = x0 + unit_px(it->rect.width), y1 = y0 + unit_px(it->rect.height);
  double reach = 0, at[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY};
  Aff map;
  GLAYPAINT_Result r;
  if (!p || it->kind == GLAY_PAINT_CONTEXT_END || it->kind == GLAY_PAINT_CONTAINER_END || it->kind == GLAY_PAINT_OUTLINES || it->node >= c->node_count) {
    return GLAYPAINT_OK;
  }
  if (it->kind == GLAY_PAINT_GAPS) {
    p->unbounded = true; /* an inset may be any length, and a track may lie outside the container */
    return GLAYPAINT_OK;
  }
  if (it->kind == GLAY_PAINT_TABLE_PART || it->kind == GLAY_PAINT_TABLE_BORDERS) {
    /* A cell that a row's background is shown in need not lie in the row, nor a table's borders in its box. */
    const GLAY_FragmentTable * t = item_table(it);
    const bool borders = it->kind == GLAY_PAINT_TABLE_BORDERS;
    const size_t n = !t ? 0 : borders ? t->border_count : t->cell_count;
    for (size_t i = 0; i < n; i++) {
      GLAY_PhysicalRect in;
      bool clamped = false;
      if (glay_logical_to_physical(glay_fragment_flow(it->fragment), it->rect.width, it->rect.height, borders ? &t->borders[i].rect : &t->cells[i], &in,
              &clamped) != GLAY_OK) {
        return GLAYPAINT_ERR_INTERNAL;
      }
      const double x = unit_px(it->rect.x) + unit_px(in.x), y = unit_px(it->rect.y) + unit_px(in.y);
      if (borders) {
        reach = dmax(reach, unit_px(t->borders[i].start_lap) + unit_px(t->borders[i].end_lap));
      }
      x0 = dmin(x0, x);
      y0 = dmin(y0, y);
      x1 = dmax(x1, x + unit_px(in.width));
      y1 = dmax(y1, y + unit_px(in.height));
    }
  }
  if (style && it->kind != GLAY_PAINT_CANVAS) {
    const bool text = it->kind == GLAY_PAINT_TEXT || it->kind == GLAY_PAINT_ANNOTATION;
    double out = 0;
    if ((r = ink_reach(c, style, text, &out)) != GLAYPAINT_OK) {
      return r;
    }
    reach += out + (text ? 0.3 * (y1 - y0) : 0);
  }
  map = c->map[it->node];
  for (int k = 0; k < 4; k++) {
    const double x = k % 2 ? x1 + reach : x0 - reach, y = k < 2 ? y0 - reach : y1 + reach;
    const double tx = map.a * x + map.c * y + map.e, ty = map.b * x + map.d * y + map.f;
    at[0] = dmin(at[0], tx);
    at[1] = dmin(at[1], ty);
    at[2] = dmax(at[2], tx);
    at[3] = dmax(at[3], ty);
  }
  for (int k = 0; k < 4; k++) {
    at[k] += (k < 2 ? -1 : 1) * (2 + (c->group_count ? c->groups[c->group_count - 1].reach : 0));
  }
  plane_join(p, at);
  return GLAYPAINT_OK;
}

/** The chain of node `node` as one matrix to device pixels, as it flattens: what the device sees of the points of the node's content. */
static GLAYPAINT_Result chain_abs4(Ctx * c, size_t node, double out[16]) {
  const GLAYPAINT_Allocator * a = &c->painter->allocator;
  size_t depth = 0;
  size_t * path;
  for (size_t i = node; i != 0; i = glay_paint_list_node(c->plist, i)->parent) {
    depth++;
  }
  if (!(path = a->calloc_fn(a->ctx, depth + 1, sizeof *path))) {
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = node, k = depth; i != 0; i = glay_paint_list_node(c->plist, i)->parent) {
    path[--k] = i;
  }
  aff_to_m4(&c->map[0], out);
  for (size_t k = 0; k < depth; k++) {
    const GLAY_PaintNode * n = glay_paint_list_node(c->plist, path[k]);
    double t[16];
    switch (n->kind) {
      case GLAY_PAINT_NODE_TRANSFORM:
        glaypaint__matrix_device(t, n->matrix.m, n->flattens);
        glaypaint__matrix_multiply(out, out, t);
        break;
      case GLAY_PAINT_NODE_SCROLL:
      case GLAY_PAINT_NODE_STICKY:
      case GLAY_PAINT_NODE_ANCHOR:
        glaypaint__matrix_translate(t, c->shift_x[path[k]], c->shift_y[path[k]]);
        glaypaint__matrix_multiply(out, out, t);
        break;
      default:
        break;
    }
  }
  a->free_fn(a->ctx, path);
  return GLAYPAINT_OK;
}

/** A plane that is complete, with where it goes. */
typedef struct Placed {
  size_t id;
  size_t bnode;                 ///< The node whose content the plane's flattening point is in: SIZE_MAX for the device.
  double ms[16];                ///< The plane's matrix into the space its context is seen in (before the perspective's division).
  double up[16];                ///< The same into the plane above.
  double k;                     ///< The scale of the picture: one unit of it is 1 / k units of the plane.
  int32_t window[4];
  const GSHSCENE_Resource * picture;
  GLAYPAINT_Poly region;        ///< What of the plane can be seen, in its own coordinates.
  bool deep;                    ///< One picture cannot hold it at a scale to look at: it is drawn in bands of depth (deep_draw()), and `k` is 1.
  double device[9];             ///< The plane's homography to the device.
  bool laps;                    ///< What is drawn in it is not translucent, so that two pieces of it may lie over each other where they meet.
  double reach, ink[4];         ///< What a filter in the plane reaches, and the extent of the plane's ink (x0, y0, x1, y1).
} Placed;

/** The box `at` of what is drawn of a plane grows by what its filters read round it, as far as there is ink. */
static void window_reach(const Placed * pl, double at[4]) {
  for (int k = 0; k < 2; k++) {
    at[k] = dmin(at[k], dmax(at[k] - pl->reach, pl->ink[k]));
    at[2 + k] = dmax(at[2 + k], dmin(at[2 + k] + pl->reach, pl->ink[2 + k]));
  }
}

/** The picture `inner` under the scale `k`. */
static GLAYPAINT_Result picture_scaled(Ctx * c, const GSHSCENE_Resource * inner, double k, const GSHSCENE_Resource ** out) {
  GSHSCENE_List * wrap = NULL;
  GSHGEOM_Map map = aff_to_map((Aff){k, 0, 0, k, 0, 0});
  GSHSCENE_Result s = gshscene_list_create(NULL, NULL, c->store, &wrap);
  *out = NULL;
  if (s == GSHSCENE_OK) {
    s = gshscene_list_instance(wrap, inner, &map, 0, 0.0);
    if (s == GSHSCENE_OK) {
      s = gshscene_list_close(wrap);
    }
    if (s == GSHSCENE_OK) {
      s = gshscene_store_intern_picture(c->store, wrap, out);
    }
    gshscene_list_destroy(wrap);
  }
  return from_scene(s);
}

/** The picture of the plane `p` at the scale `k`: its list, closed, or an instance of that under the scale. */
static GLAYPAINT_Result plane_picture(Ctx * c, Plane * p, double k, const GSHSCENE_Resource ** out) {
  const GSHSCENE_Resource * inner = NULL;
  GLAYPAINT_Result r;
  GSHSCENE_Result s = gshscene_list_close(p->list);
  *out = NULL;
  if (s == GSHSCENE_OK) {
    s = gshscene_store_intern_picture(c->store, p->list, &inner);
  }
  gshscene_list_destroy(p->list);
  p->list = NULL;
  if (s != GSHSCENE_OK) {
    return from_scene(s);
  }
  if (k == 1) {
    *out = inner;
    return GLAYPAINT_OK;
  }
  r = picture_scaled(c, inner, k, out);
  gshscene_resource_release(inner);
  return r;
}

/** Whether anything is drawn in the plane's list: in one of nothing but clips and groups, which a box with no paint of its own makes, or of groups of no opacity, there is not. */
static bool plane_paints(const Plane * p) {
  size_t n = gshscene_list_count(p->list), unseen = 0; /* the groups open from the first of no opacity on */
  for (size_t i = 0; i < n; i++) {
    const GSHSCENE_Item * item;
    if (gshscene_list_item(p->list, i, &item) != GSHSCENE_OK) {
      continue;
    }
    if (item->kind == GSHSCENE_ITEM_GROUP_PUSH) {
      unseen += unseen || item->group.opacity == 0;
    }
    else if (item->kind == GSHSCENE_ITEM_GROUP_POP) {
      unseen -= unseen != 0;
    }
    else if (!unseen && item->kind != GSHSCENE_ITEM_CLIP_PUSH && item->kind != GSHSCENE_ITEM_CLIP_POP) {
      return true;
    }
  }
  return false;
}

/** Whether a color that lets what is behind it through, or a group that does, is in the plane's list. (Of a picture and a gradient it is not asked.) */
static bool plane_translucent(const Plane * p) {
  size_t n = gshscene_list_count(p->list);
  for (size_t i = 0; i < n; i++) {
    const GSHSCENE_Item * item;
    if (gshscene_list_item(p->list, i, &item) != GSHSCENE_OK) {
      continue;
    }
    if (item->kind == GSHSCENE_ITEM_GROUP_PUSH ? item->group.opacity > 0 && item->group.opacity < 1
                                                : (item->kind == GSHSCENE_ITEM_FILL || item->kind == GSHSCENE_ITEM_STROKE) &&
                item->paint.kind == GSHSCENE_PAINT_SOLID && item->paint.rgba[3] > 0 && item->paint.rgba[3] < 1) {
      return true;
    }
  }
  return false;
}

/**
 * The plane `p` as it is placed: its matrices, the part of it that can be seen (its ink, in front of the viewer and on the screen) and
 * the scale and window of its picture. `*placed` is false for a plane that nothing of it is seen: it has no ink, its back is turned
 * to the viewer, or it is off the screen.
 */
static GLAYPAINT_Result plane_place(Ctx * c, size_t id, Placed * pl, bool * placed) {
  Plane * p = &c->planes[id];
  size_t node = p->node ? p->node : p->anchor;
  double rel[16], abs4[16], vis[16], h[9];
  GLAYPAINT_Poly * g = &pl->region;
  double x0, y0, x1, y1, vw, vh, k, bx0, by0, bx1, by1;
  GLAYPAINT_Result r;
  const GMARK_CSS_Computed_Style * face = p->face ? (const GMARK_CSS_Computed_Style *)glay_box_style(p->face) : NULL;
  *placed = false;
  memset(pl, 0, sizeof *pl);
  pl->id = id;
  pl->bnode = c->bpar[node];
  if (p->node) {
    memcpy(pl->ms, c->raw4[node], sizeof pl->ms);
  }
  else {
    Aff inv;
    double t[16];
    if (!aff_inverse(c->map[node], &inv)) {
      return GLAYPAINT_OK;
    }
    aff_to_m4(&inv, t);
    glaypaint__matrix_multiply(pl->ms, c->raw4[node], t);
  }
  if (pl->bnode == SIZE_MAX) {
    memcpy(pl->up, pl->ms, sizeof pl->up);
  }
  else {
    aff_to_m4(&c->map[pl->bnode], rel);
    glaypaint__matrix_multiply(pl->up, rel, pl->ms);
  }
  /* The back of the plane toward the viewer, and the plane is hidden when its back is. */
  if (face && glaypaint__is_keyword(gmark_css_computed_root(face, c->painter->props.backface_visibility), "hidden") &&
      glaypaint__matrix_back_faces(pl->ms)) {
    return GLAYPAINT_OK;
  }
  /* A plane in whose list nothing was drawn (a context's root with no paint of its own) has nothing to place. */
  if (!p->list || !plane_paints(p) || (!p->have_bb && !p->unbounded)) {
    return GLAYPAINT_OK;
  }
  /* The device's own view of the plane, to know what is on the screen. */
  if ((r = chain_abs4(c, node, abs4)) != GLAYPAINT_OK) {
    return r;
  }
  if (!p->node) {
    Aff inv;
    double t[16];
    if (!aff_inverse(c->map[node], &inv)) {
      return GLAYPAINT_OK;
    }
    aff_to_m4(&inv, t);
    glaypaint__matrix_multiply(vis, abs4, t);
    memcpy(abs4, vis, sizeof abs4);
  }
  x0 = p->unbounded || !p->have_bb ? -1.0e6 : p->bb[0];
  y0 = p->unbounded || !p->have_bb ? -1.0e6 : p->bb[1];
  x1 = p->unbounded || !p->have_bb ? 1.0e6 : p->bb[2];
  y1 = p->unbounded || !p->have_bb ? 1.0e6 : p->bb[3];
  if (!(x1 > x0 && y1 > y0)) {
    return GLAYPAINT_OK;
  }
  g->n = 4;
  g->v[0][0] = x0; g->v[0][1] = y0;
  g->v[1][0] = x1; g->v[1][1] = y0;
  g->v[2][0] = x1; g->v[2][1] = y1;
  g->v[3][0] = x0; g->v[3][1] = y1;
  vw = glaypaint__snap(c->view_w);
  vh = glaypaint__snap(c->view_h);
  /* In front of the viewer in the plane above, and where the viewport is: each a half plane of the plane's own coordinates. */
  {
    const double margin = 4;
    const double * w = &abs4[3];
    bool ok = glaypaint__poly_clip(g, pl->up[3], pl->up[7], pl->up[15] - 1e-4) && glaypaint__poly_clip(g, w[0], w[4], w[12] - 1e-4);
    for (int axis = 0; axis < 2 && ok; axis++) {
      const double * v = &abs4[axis];
      double lo = -margin, hi = (axis ? vh : vw) + margin;
      ok = glaypaint__poly_clip(g, v[0] - lo * w[0], v[4] - lo * w[4], v[12] - lo * w[12]) &&
          glaypaint__poly_clip(g, hi * w[0] - v[0], hi * w[4] - v[4], hi * w[12] - v[12]);
    }
    if (!ok || g->n < 3 || !(glaypaint__poly_area(g) > 1e-6)) {
      return GLAYPAINT_OK;
    }
  }
  /* The scale of the picture: as large as the screen draws the plane where it draws it largest, a whole multiple of 1/64, and no more
     than the render holds (the scene draws a picture whose window is no larger than the render's extent). */
  glaypaint__homography(abs4, h);
  memcpy(pl->device, h, sizeof h);
  pl->laps = !plane_translucent(p);
  k = 0;
  bx0 = by0 = INFINITY;
  bx1 = by1 = -INFINITY;
  for (size_t i = 0; i < g->n; i++) {
    k = dmax(k, glaypaint__homography_stretch(h, g->v[i][0], g->v[i][1]));
    bx0 = dmin(bx0, g->v[i][0]);
    by0 = dmin(by0, g->v[i][1]);
    bx1 = dmax(bx1, g->v[i][0]);
    by1 = dmax(by1, g->v[i][1]);
  }
  pl->reach = p->reach;
  pl->ink[0] = x0;
  pl->ink[1] = y0;
  pl->ink[2] = x1;
  pl->ink[3] = y1;
  {
    double at[4] = {bx0, by0, bx1, by1};
    window_reach(pl, at);
    bx0 = at[0];
    by0 = at[1];
    bx1 = at[2];
    by1 = at[3];
  }
  const bool past_one_picture = k > 8; /* (the most one picture is scaled by) */
  k = !(k > 0) ? 1 : dmin(dmax(k, 2.0), 8);
  k = floor(k * 64 + 0.5) / 64;
  {
    double fit = dmin((vw - 2) / (bx1 - bx0), (vh - 2) / (by1 - by0));
    double near = INFINITY, far = 0;
    for (size_t i = 0; i < g->n; i++) {
      const double depth = h[6] * g->v[i][0] + h[7] * g->v[i][1] + h[8];
      near = dmin(near, depth);
      far = dmax(far, depth);
    }
    if ((fit < dmin(k, 1) || past_one_picture) && near > 0 && far > 2 * near) {
      /* It goes away from the viewer, to the horizon perhaps, or comes near the eye: no one scale is right for the near of it and the far. */
      pl->deep = true;
      pl->k = 1;
      *placed = true;
      return GLAYPAINT_OK;
    }
    if (fit < k) {
      k = dmax(floor(fit * 64) / 64, 1.0 / 64);
    }
    if (k * (bx1 - bx0) > vw - 2 || k * (by1 - by0) > vh - 2) {
      /* Smaller than a sixty-fourth, which the plane's extent would need: the part of it nearest the middle of what is seen is drawn. */
      double cx = (bx0 + bx1) / 2, cy = (by0 + by1) / 2, hx = (vw - 2) / k / 2, hy = (vh - 2) / k / 2;
      if (!glaypaint__poly_clip(g, 1, 0, -(cx - hx)) || !glaypaint__poly_clip(g, -1, 0, cx + hx) || !glaypaint__poly_clip(g, 0, 1, -(cy - hy)) ||
          !glaypaint__poly_clip(g, 0, -1, cy + hy) || g->n < 3) {
        return GLAYPAINT_OK;
      }
      bx0 = cx - hx;
      bx1 = cx + hx;
      by0 = cy - hy;
      by1 = cy + hy;
    }
  }
  pl->k = k;
  pl->window[0] = (int32_t)floor(k * bx0);
  pl->window[1] = (int32_t)floor(k * by0);
  pl->window[2] = (int32_t)ceil(k * bx1);
  pl->window[3] = (int32_t)ceil(k * by1);
  if (pl->window[2] <= pl->window[0]) {
    pl->window[2] = pl->window[0] + 1;
  }
  if (pl->window[3] <= pl->window[1]) {
    pl->window[3] = pl->window[1] + 1;
  }
  *placed = true;
  return GLAYPAINT_OK;
}

/**
 * Draw the piece `piece` of the plane `q`, which goes far away from the viewer, in bands: each is twice as deep at its far edge as at its near one,
 * so that a picture at one scale holds what is seen of it. They are drawn from the far one on, and each goes a pixel under the next, for the
 * edge between two that only meet would let what is behind the plane through. (The reciprocal of the depth is affine on the screen.)
 */
static GLAYPAINT_Result deep_draw(Ctx * c, const Placed * q, const GLAYPAINT_Poly * piece) {
  const double * h = q->device;
  const double vw = glaypaint__snap(c->view_w), vh = glaypaint__snap(c->view_h);
  const double det = h[0] * (h[4] * h[8] - h[5] * h[7]) - h[1] * (h[3] * h[8] - h[5] * h[6]) + h[2] * (h[3] * h[7] - h[4] * h[6]);
  double near = INFINITY, far = 0, slope, hom[9];
  int bands = 1;
  if (det == 0) {
    return GLAYPAINT_OK; /* (edge-on) */
  }
  slope = !q->laps ? 0 : gmath_hypot(h[3] * h[7] - h[4] * h[6], h[1] * h[6] - h[0] * h[7]) / fabs(det);
  glaypaint__homography(q->up, hom);
  for (size_t i = 0; i < piece->n; i++) {
    const double depth = h[6] * piece->v[i][0] + h[7] * piece->v[i][1] + h[8];
    near = dmin(near, depth);
    far = dmax(far, depth);
  }
  if (!(near > 0)) {
    return GLAYPAINT_OK;
  }
  while (bands < 64 && gmath_ldexp(near, bands) < far) {
    bands++;
  }
  for (int b = bands - 1; b >= 0; b--) {
    GLAYPAINT_Poly g = *piece;
    const GSHSCENE_Resource * picture = NULL;
    const double from = b ? 1 / (1 / gmath_ldexp(near, b) + slope) : 0, to = gmath_ldexp(near, b + 1);
    double k = 0, at[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY}, scaled[9], poly[2 * GLAYPAINT_POLY_MAX];
    int32_t window[4] = {0, 0, 0, 0};
    GSHSCENE_Result s;
    GLAYPAINT_Result r;
    if ((b && !glaypaint__poly_clip(&g, h[6], h[7], h[8] - from)) || (b < bands - 1 && !glaypaint__poly_clip(&g, -h[6], -h[7], to - h[8])) || g.n < 3) {
      continue;
    }
    for (size_t i = 0; i < g.n; i++) {
      k = dmax(k, glaypaint__homography_stretch(h, g.v[i][0], g.v[i][1]));
      for (int axis = 0; axis < 2; axis++) {
        at[axis] = dmin(at[axis], g.v[i][axis]);
        at[2 + axis] = dmax(at[2 + axis], g.v[i][axis]);
      }
    }
    if (!(k > 0) || !(at[2] > at[0]) || !(at[3] > at[1])) {
      continue;
    }
    window_reach(q, at);
    k = dmin(dmin(2 * k, 8), dmin((vw - 2) / (at[2] - at[0]), (vh - 2) / (at[3] - at[1])));
    for (int side = 0; side < 4; side++) {
      const double edge = k * at[side];
      if (!(fabs(edge) < 16777216.0)) {
        window[0] = window[2] = 0;
        break;
      }
      window[side] = (int32_t)(side < 2 ? floor(edge) : ceil(edge));
    }
    if (window[2] <= window[0] || window[3] <= window[1]) {
      continue; /* past the numbers of a window */
    }
    for (int row = 0; row < 3; row++) {
      scaled[3 * row] = hom[3 * row] / k;
      scaled[3 * row + 1] = hom[3 * row + 1] / k;
      scaled[3 * row + 2] = hom[3 * row + 2];
    }
    for (size_t v = 0; v < g.n; v++) {
      poly[2 * v] = dmin(dmax(g.v[v][0] * k, window[0]), window[2]);
      poly[2 * v + 1] = dmin(dmax(g.v[v][1] * k, window[1]), window[3]);
    }
    if ((r = count_item(c)) != GLAYPAINT_OK || (r = picture_scaled(c, q->picture, k, &picture)) != GLAYPAINT_OK) {
      return r;
    }
    s = gshscene_list_projective(c->list, picture, window, scaled, poly, g.n, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_AREA, 0, 0.0);
    gshscene_resource_release(picture);
    if (s != GSHSCENE_OK && s != GSHSCENE_ERR_INVALID) { /* (a sliver, as in flush_planes()) */
      return from_scene(s);
    }
  }
  return GLAYPAINT_OK;
}

/**
 * The piece `i` of the `n` that are drawn, with a pixel more on each side where a piece of the same plane that is drawn after it goes on: what is behind the
 * plane would show through the smooth edges of two that only meet.
 */
static void piece_lapped(const Placed * q, const GLAYPAINT_Sorted * out, size_t n, size_t i, GLAYPAINT_Poly * g) {
  const GLAYPAINT_Poly * p = &out[i].poly;
  GLAYPAINT_Poly wide = q->region;
  double mx = 0, my = 0;
  bool met = false;
  *g = *p;
  for (size_t v = 0; v < p->n; v++) {
    mx += p->v[v][0] / (double)p->n;
    my += p->v[v][1] / (double)p->n;
  }
  for (size_t e = 0; q->laps && e < p->n; e++) {
    const double * a = p->v[e], * b = p->v[(e + 1) % p->n];
    const double length = gmath_hypot(b[0] - a[0], b[1] - a[1]);
    double nx, ny, c0, out_by = 0;
    if (!(length > 1e-9)) {
      continue;
    }
    nx = -(b[1] - a[1]) / length;
    ny = (b[0] - a[0]) / length;
    c0 = -(nx * a[0] + ny * a[1]);
    if (nx * mx + ny * my + c0 < 0) {
      nx = -nx;
      ny = -ny;
      c0 = -c0;
    }
    for (size_t j = i + 1; j < n && out_by == 0; j++) {
      const GLAYPAINT_Poly * o = &out[j].poly;
      for (size_t v = 0; out[j].plane == out[i].plane && v < o->n; v++) {
        const double * s = o->v[v], * t = o->v[(v + 1) % o->n];
        const double ds = nx * s[0] + ny * s[1] + c0, dt = nx * t[0] + ny * t[1] + c0;
        const double us = ((s[0] - a[0]) * (b[0] - a[0]) + (s[1] - a[1]) * (b[1] - a[1])) / length;
        const double ut = ((t[0] - a[0]) * (b[0] - a[0]) + (t[1] - a[1]) * (b[1] - a[1])) / length;
        const double shared = dmin(length, dmax(us, ut)) - dmax(0, dmin(us, ut));
        if (fabs(ds) < 1e-6 * (1 + fabs(c0)) && fabs(dt) < 1e-6 * (1 + fabs(c0)) && shared > 1e-6) {
          const double k = glaypaint__homography_stretch(q->device, (a[0] + b[0]) / 2, (a[1] + b[1]) / 2);
          out_by = k > 0 ? 1 / k : 0;
          break;
        }
      }
    }
    met = met || out_by > 0;
    if (!glaypaint__poly_clip(&wide, nx, ny, c0 + out_by)) {
      return;
    }
  }
  if (met && wide.n >= 3) {
    *g = wide;
  }
}

/** Every plane whose owner is the box `owner` is complete: sort the planes of the context, and draw them into the plane above. */
static GLAYPAINT_Result flush_planes(Ctx * c, const GLAY_Box * owner) {
  const GLAYPAINT_Allocator * al = &c->painter->allocator;
  size_t n = 0, kept = 0, out_n = 0, host = 0, first_bnode = SIZE_MAX;
  size_t * sel = NULL;
  Placed * pl = NULL;
  double (*ms)[16] = NULL;
  GLAYPAINT_Poly * polys = NULL;
  GLAYPAINT_Sorted * out = NULL;
  bool limited = false;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  for (size_t i = 1; i < c->plane_count; i++) {
    n += !c->planes[i].done && c->planes[i].owner == owner;
  }
  if (!n) {
    return GLAYPAINT_OK;
  }
  sel = al->calloc_fn(al->ctx, n, sizeof *sel);
  pl = al->calloc_fn(al->ctx, n, sizeof *pl);
  ms = al->calloc_fn(al->ctx, n, sizeof *ms);
  polys = al->calloc_fn(al->ctx, n, sizeof *polys);
  if (!sel || !pl || !ms || !polys) {
    r = GLAYPAINT_ERR_OOM;
    goto done;
  }
  n = 0;
  for (size_t i = 1; i < c->plane_count; i++) {
    if (!c->planes[i].done && c->planes[i].owner == owner) {
      sel[n++] = i;
    }
  }
  /* Close every plane: the clips open in its list end with it. */
  for (size_t k = 0; k < n; k++) {
    plane_enter(c, sel[k]);
    if ((r = clips_close(c)) != GLAYPAINT_OK) {
      goto done;
    }
    c->planes[sel[k]].done = true;
  }
  for (size_t k = 0; k < n; k++) {
    Placed one;
    bool placed;
    if ((r = plane_place(c, sel[k], &one, &placed)) != GLAYPAINT_OK) {
      goto done;
    }
    if (!placed) {
      continue;
    }
    pl[kept] = one;
    memcpy(ms[kept], one.ms, sizeof ms[kept]);
    polys[kept] = one.region;
    if (!kept) {
      first_bnode = one.bnode;
    }
    kept++;
  }
  /* The pictures: after the placing, for a plane that is not seen has no use for one. */
  for (size_t k = 0; k < kept && r == GLAYPAINT_OK; k++) {
    r = plane_picture(c, &c->planes[pl[k].id], pl[k].k, &pl[k].picture);
  }
  if (r == GLAYPAINT_OK && kept) {
    r = glaypaint__planes_sort(al, kept, (const double (*)[16])ms, polys, (size_t)c->painter->limits.max_planes, &out, &out_n, &limited);
  }
  if (r == GLAYPAINT_OK && limited) {
    glaypaint_report_note(c->report, GLAYPAINT_DIAGNOSTIC_LIMIT, 0, "a 3D rendering context has more planes than a context may draw: the last that would be cut are drawn whole");
  }
  if (r == GLAYPAINT_OK && out_n) {
    /* Into the plane the context is in, under the clips of the chain above it. */
    if ((r = plane_for(c, first_bnode == SIZE_MAX ? 0 : first_bnode, NULL, &host)) == GLAYPAINT_OK) {
      plane_enter(c, host);
      r = activate(c, first_bnode == SIZE_MAX ? 0 : first_bnode);
    }
    for (size_t i = 0; i < out_n && r == GLAYPAINT_OK; i++) {
      const Placed * q = &pl[out[i].plane];
      GSHSCENE_Result s;
      double hom[9], poly[2 * GLAYPAINT_POLY_MAX];
      GLAYPAINT_Poly lapped;
      glaypaint__homography(q->up, hom);
      for (int row = 0; row < 3; row++) {
        hom[3 * row] /= q->k;
        hom[3 * row + 1] /= q->k;
      }
      if ((r = count_item(c)) != GLAYPAINT_OK) {
        break;
      }
      if (host) {
        /* The plane the context is in holds what the context draws, which may go past the ink of its own (and is in front of its viewer). */
        const double reach = 2 + (c->group_count ? c->groups[c->group_count - 1].reach : 0);
        double at[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY}, up[9];
        glaypaint__homography(q->up, up);
        for (size_t v = 0; v < out[i].poly.n; v++) {
          const double x = out[i].poly.v[v][0], y = out[i].poly.v[v][1], w = up[6] * x + up[7] * y + up[8];
          const double px = (up[0] * x + up[1] * y + up[2]) / w, py = (up[3] * x + up[4] * y + up[5]) / w;
          at[0] = dmin(at[0], px - reach);
          at[1] = dmin(at[1], py - reach);
          at[2] = dmax(at[2], px + reach);
          at[3] = dmax(at[3], py + reach);
        }
        plane_join(&c->planes[host], at);
      }
      piece_lapped(q, out, out_n, i, &lapped);
      if (q->deep) {
        r = deep_draw(c, q, &lapped);
        continue;
      }
      {
        /* A whole plane that no perspective bends is drawn as what a 2D transform would make of it, not from a sampled picture. */
        const double reach = dmax(fabs((double)q->window[0]) + fabs((double)q->window[2]), fabs((double)q->window[1]) + fabs((double)q->window[3]));
        size_t pieces = 0;
        for (size_t v = 0; v < out_n; v++) {
          pieces += out[v].plane == out[i].plane;
        }
        if (pieces == 1 && fabs(glaypaint__poly_area(&out[i].poly) - glaypaint__poly_area(&q->region)) < 1e-9 * glaypaint__poly_area(&q->region) &&
            hom[8] > 0 && (fabs(hom[6]) + fabs(hom[7])) * reach < 1e-9 * hom[8]) {
          const GSHGEOM_Map map = aff_to_map((Aff){hom[0] / hom[8], hom[3] / hom[8], hom[1] / hom[8], hom[4] / hom[8], hom[2] / hom[8], hom[5] / hom[8]});
          s = gshscene_list_instance(c->list, q->picture, &map, 0, 0.0);
          r = s == GSHSCENE_ERR_INVALID ? GLAYPAINT_OK : from_scene(s); /* (Edge-on, as below.) */
          continue;
        }
      }
      for (size_t v = 0; v < lapped.n; v++) {
        poly[2 * v] = dmin(dmax(lapped.v[v][0] * q->k, q->window[0]), q->window[2]);
        poly[2 * v + 1] = dmin(dmax(lapped.v[v][1] * q->k, q->window[1]), q->window[3]);
      }
      s = gshscene_list_projective(c->list, q->picture, q->window, hom, poly, lapped.n, GSHSCENE_IMAGE_FILTER_LINEAR,
          GSHSCENE_IMAGE_FILTER_AREA, 0, 0.0);
      /* The window and the filters are sound, so the scene refuses only a degenerate piece: a plane so near edge-on that
         its map has no determinant, or a sliver whose area or turning is lost in rounding. Neither covers a pixel. */
      r = s == GSHSCENE_ERR_INVALID ? GLAYPAINT_OK : from_scene(s);
    }
  }
done:
  for (size_t k = 0; k < kept; k++) {
    gshscene_resource_release(pl[k].picture);
  }
  /* The list being drawn into is never one of those destroyed here. */
  if (c->planes[c->cur].done) {
    plane_enter(c, 0);
  }
  /* A plane that was complete but not seen still holds its list. */
  for (size_t k = 0; k < n && sel; k++) {
    Plane * p = &c->planes[sel[k]];
    if (sel[k] && p->list) { /* 0 where the selection was not reached: plane 0 is the caller's */
      gshscene_list_destroy(p->list);
      p->list = NULL;
    }
  }
  al->free_fn(al->ctx, sel);
  al->free_fn(al->ctx, pl);
  al->free_fn(al->ctx, ms);
  al->free_fn(al->ctx, polys);
  al->free_fn(al->ctx, out);
  return r;
}

/* Whether a box with no transform of its own, in a 3D rendering context, is turned over with the context: its accumulated
   matrix is that of the transforms from its chain up to the context's root (CSS Transforms 2, "backface-visibility"). */
static bool turned_with_its_context(const Ctx * c, const GLAY_PaintItem * it) {
  double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  for (size_t i = it->node; i != 0;) {
    const GLAY_PaintNode * n = glay_paint_list_node(c->plist, i);
    if (n->kind == GLAY_PAINT_NODE_TRANSFORM) {
      glaypaint__matrix_multiply(m, n->matrix.m, m);
      if (n->fragment && glay_fragment_box(n->fragment) == it->rendering_context) {
        break;
      }
    }
    i = n->parent;
  }
  return glaypaint__matrix_back_faces(m);
}

/* Whether the box that begins with `it` has a transformation of its own that cannot be inverted: it and its content are not
   displayed (CSS Transforms 1, "The Transform Rendering Model"). scale3d() flattening one axis is one. */
static bool singular_transform(const Ctx * c, const GLAY_PaintItem * it) {
  const GLAY_PaintNode * n = glay_paint_list_node(c->plist, it->node);
  double det = 0;
  if (!n || n->kind != GLAY_PAINT_NODE_TRANSFORM || !n->fragment || glay_fragment_box(n->fragment) != it->box) {
    return false;
  }
  for (int i = 0; i < 4; i++) {
    double sub[9];
    int k = 0;
    for (int col = 1; col < 4; col++) {
      for (int row = 0; row < 4; row++) {
        if (row != i) {
          sub[k++] = n->matrix.m[4 * col + row];
        }
      }
    }
    det += (i % 2 ? -1.0 : 1.0) * n->matrix.m[i] *
        (sub[0] * (sub[4] * sub[8] - sub[7] * sub[5]) - sub[3] * (sub[1] * sub[8] - sub[7] * sub[2]) +
            sub[6] * (sub[1] * sub[5] - sub[4] * sub[2]));
  }
  return det > -1e-12 && det < 1e-12;
}

/**
 * Whether the stacking context or container that begins with `it` is hidden by `backface-visibility: hidden` (CSS Transforms 2,
 * "backface-visibility-property"): its own transformation turns its back to the viewer. A box is judged by its own matrix, relative to
 * the plane its parent flattens it into (the text: "relative to the parent of the element that establishes the 3D rendering
 * context"), so a flat parent that is turned over does not hide a child whose own matrix does not. A box in a rendering context
 * (its node does not flatten) is judged with the planes of its context when they are placed (plane_place).
 */
static bool back_hidden(const Ctx * c, const GLAY_PaintItem * it) {
  const GMARK_CSS_Computed_Style * style = it->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL;
  const GLAY_PaintNode * n;
  if (!style || !glaypaint__is_keyword(gmark_css_computed_root(style, c->painter->props.backface_visibility), "hidden")) {
    return false;
  }
  n = glay_paint_list_node(c->plist, it->node);
  if (it->rendering_context && it->rendering_context != it->box &&
      !(n && n->kind == GLAY_PAINT_NODE_TRANSFORM && n->fragment && glay_fragment_box(n->fragment) == it->box)) {
    return turned_with_its_context(c, it);
  }
  if (!n || n->kind != GLAY_PAINT_NODE_TRANSFORM || !n->flattens || !n->fragment || glay_fragment_box(n->fragment) != it->box) {
    return false;
  }
  /* The root of a rendering context is a plane of it, with members that are planes of their own: it is judged with the planes of its
     context when they are placed (plane_place), and what is in them is not hidden by its back. */
  if (it->rendering_context == it->box) {
    return false;
  }
  return glaypaint__matrix_back_faces(n->matrix.m);
}

/** The part a step of the paint order draws, for the caller's tags. */
static GLAYPAINT_TagPart walk_part(int kind) {
  switch (kind) {
    case GLAY_PAINT_TEXT:
    case GLAY_PAINT_ANNOTATION:
    case GLAY_PAINT_MODE:
    case GLAY_PAINT_CONTENT: return GLAYPAINT_TAG_CONTENT;
    case GLAY_PAINT_CONTEXT_BEGIN:
    case GLAY_PAINT_CONTEXT_END:
    case GLAY_PAINT_CONTAINER_BEGIN:
    case GLAY_PAINT_CONTAINER_END: return GLAYPAINT_TAG_GROUP;
    case GLAY_PAINT_CANVAS:
    case GLAY_PAINT_PAGE_BACKGROUND:
    case GLAY_PAINT_PAGE_BORDERS:
    case GLAY_PAINT_PAGE_MARKS: return GLAYPAINT_TAG_PAGE;
    default: return GLAYPAINT_TAG_DECORATION;
  }
}

static GLAYPAINT_Result walk(Ctx * c) {
  size_t n = glay_paint_list_count(c->plist);
  size_t hidden = 0; /* how deep inside a box whose back is toward the viewer the walk is: its whole subtree is skipped */
  GLAYPAINT_Result r;
  for (size_t i = 0; i < n; i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(c->plist, i);
    GLAY_LineText line;
    if (it->kind == GLAY_PAINT_TEXT && glay_fragment_line_text(it->fragment, &line) && line.first_line &&
        (r = first_line_under(c, it->fragment)) != GLAYPAINT_OK) {
      return r;
    }
  }
  for (size_t i = 0; i < n; i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(c->plist, i);
    c->at = i;
    GSHSCENE_List * list = c->list;
    size_t from = c->painter->tag ? gshscene_list_count(list) : 0;
    if ((r = glaypaint__text_settle_before(c->text, it)) != GLAYPAINT_OK) {
      return r;
    }
    uint32_t tag = 0;
    if (c->painter->tag) {
      if ((r = tag_from(list, from, c->tag)) != GLAYPAINT_OK) {
        return r;
      }
      tag = it->kind == GLAY_PAINT_OUTLINES || it->kind == GLAY_PAINT_PAGE_MARKS
          ? 0
          : tag_of(c, it->box, walk_part(it->kind), it->copy != 0 || it->again);
      /* Text of another element is not joined to what comes now. */
      if (tag != c->tag && (r = tag_settle(c)) != GLAYPAINT_OK) {
        return r;
      }
    }
    if (hidden) {
      if (it->kind == GLAY_PAINT_CONTEXT_BEGIN || it->kind == GLAY_PAINT_CONTAINER_BEGIN) {
        hidden++;
      }
      else if (it->kind == GLAY_PAINT_CONTEXT_END || it->kind == GLAY_PAINT_CONTAINER_END) {
        hidden--;
      }
      continue;
    }
    if ((it->kind == GLAY_PAINT_CONTEXT_BEGIN || it->kind == GLAY_PAINT_CONTAINER_BEGIN) && (back_hidden(c, it) || singular_transform(c, it))) {
      hidden = 1;
      continue;
    }
    if (it->kind == GLAY_PAINT_CONTEXT_BEGIN && !it->first_line && it->box && it->rendering_context == it->box && it->node < c->node_count &&
        !c->root_node[it->node]) {
      /* The root of a rendering context with no transform node of its own: what its content holds is drawn in a plane that is its own. */
      if (!(c->virtuals = grow(c, c->virtuals, &c->virtual_cap, c->virtual_count + 1, sizeof *c->virtuals))) {
        return GLAYPAINT_ERR_OOM;
      }
      c->virtuals[c->virtual_count].anchor = it->node;
      c->virtuals[c->virtual_count].plane = 0;
      c->virtuals[c->virtual_count].box = it->box;
      c->virtual_count++;
    }
    {
      size_t id;
      if ((r = plane_for(c, it->node, it, &id)) != GLAYPAINT_OK) {
        return r;
      }
      /* Entering a plane draws the text that waits, which is the items before this one's. */
      list = c->list;
      from = c->painter->tag ? gshscene_list_count(list) : 0;
      plane_enter(c, id);
      if (c->painter->tag && (r = tag_from(list, from, c->tag)) != GLAYPAINT_OK) {
        return r;
      }
      c->tag = tag;
      if ((it->kind == GLAY_PAINT_DECORATIONS || it->kind == GLAY_PAINT_GAPS || it->kind == GLAY_PAINT_CONTENT || it->kind == GLAY_PAINT_TEXT ||
           it->kind == GLAY_PAINT_ANNOTATION || it->kind == GLAY_PAINT_TABLE_PART || it->kind == GLAY_PAINT_TABLE_BORDERS || it->kind == GLAY_PAINT_FRAME_BORDERS ||
           it->kind == GLAY_PAINT_TABLE_OUTLINE || it->kind == GLAY_PAINT_FIRST_LINE) &&
          (r = plane_extent(c, it)) != GLAYPAINT_OK) {
        return r;
      }
    }
    if (it->box && !holds_document(c, it->box) && (r = sweep(c, (const GMARK_CSS_Computed_Style *)glay_box_style(it->box))) != GLAYPAINT_OK) {
      return r;
    }
    {
      GLAYPAINT_Element * e = c->painter->element;
      if (e && !e->found && it->box == e->box && it->node < c->node_count) {
        const Rect b = device_border_box(it);
        const Aff m = c->map[it->node];
        e->found = true;
        e->x = b.x;
        e->y = b.y;
        e->w = b.w;
        e->h = b.h;
        e->map[0] = m.a;
        e->map[1] = m.b;
        e->map[2] = m.c;
        e->map[3] = m.d;
        e->map[4] = m.e;
        e->map[5] = m.f;
      }
    }
    list = c->list;
    from = c->painter->tag ? gshscene_list_count(list) : 0;
    switch (it->kind) {
      case GLAY_PAINT_CONTEXT_BEGIN:
        if ((r = frame_push(c)) == GLAYPAINT_OK && (r = clip_frame_begin(c, it)) == GLAYPAINT_OK) {
          r = group_begin(c, it, i);
        }
        break;
      case GLAY_PAINT_CONTAINER_BEGIN:
        if ((r = frame_push(c)) == GLAYPAINT_OK) {
          r = clip_frame_begin(c, it);
        }
        break;
      case GLAY_PAINT_CONTEXT_END:
      case GLAY_PAINT_CONTAINER_END:
        if (!c->frame_count) {
          return GLAYPAINT_ERR_INTERNAL;
        }
        c->outline_count = c->frames[--c->frame_count];
        r = it->kind == GLAY_PAINT_CONTEXT_END ? group_end(c) : GLAYPAINT_OK;
        if (r == GLAYPAINT_OK) {
          r = clip_frame_end(c, c->fflags[c->frame_count]);
        }
        if (r == GLAYPAINT_OK && it->kind == GLAY_PAINT_CONTEXT_END && !it->first_line) {
          if (c->virtual_count && c->virtuals[c->virtual_count - 1].box == it->box) {
            c->virtual_count--;
          }
          if (c->painter->tag && r == GLAYPAINT_OK) {
            r = tag_from(c->list, c->list == list ? from : gshscene_list_count(c->list), c->tag);
          }
          if (r == GLAYPAINT_OK) {
            list = c->list;
            r = flush_planes(c, it->box); /* the instances of planes are no element's */
            from = c->painter->tag ? gshscene_list_count(list) : 0;
          }
        }
        break;
      case GLAY_PAINT_CANVAS:
        if (c->page) {
          /* Its border box with its corners; a viewport's canvas is all of it, the gutters too. */
          const GMARK_CSS_Computed_Style * page = (const GMARK_CSS_Computed_Style *)glay_box_style(glay_fragment_box(glay_layout_result_fragment(c->result)));
          if ((r = style_radii(c, page, rect_device(&it->rect), unit_px(it->rect.width), unit_px(it->rect.height), &c->canvas)) != GLAYPAINT_OK) {
            return r;
          }
        }
        r = c->painter->element ? GLAYPAINT_OK : c->page ? draw_page_canvas(c, it) : draw_canvas(c, it);
        break;
      case GLAY_PAINT_PAGE_BACKGROUND:
        r = c->painter->element ? GLAYPAINT_OK : draw_page_background(c, it);
        break;
      case GLAY_PAINT_PAGE_BORDERS:
        r = c->painter->element ? GLAYPAINT_OK : draw_page_borders(c, it);
        break;
      case GLAY_PAINT_DECORATIONS:
        r = outside(c, it->box) ? GLAYPAINT_OK : draw_decorations(c, it);
        break;
      case GLAY_PAINT_GAPS:
        r = outside(c, it->box) ? GLAYPAINT_OK : draw_gaps(c, it);
        break;
      case GLAY_PAINT_CONTENT:
        r = outside(c, it->box) ? GLAYPAINT_OK : draw_content(c, it);
        break;
      case GLAY_PAINT_TEXT:
        r = unseen(c, it->box) ? GLAYPAINT_OK : text_line(c, it);
        break;
      case GLAY_PAINT_ANNOTATION:
        r = unseen(c, it->box) ? GLAYPAINT_OK : glaypaint__text_annotation(c->text, it);
        break;
      case GLAY_PAINT_MODE:
        r = unseen(c, it->box) ? GLAYPAINT_OK : glaypaint__text_math(c->text, it);
        break;
      case GLAY_PAINT_OUTLINES: {
        size_t from = c->frame_count ? c->frames[c->frame_count - 1] : 0;
        r = GLAYPAINT_OK;
        size_t here = c->cur;
        for (size_t k = from; k < c->outline_count && r == GLAYPAINT_OK; k++) {
          /* An outline is drawn in the plane of its box, with the maps of that plane. */
          size_t id;
          if ((r = plane_for(c, c->outlines[k].node, NULL, &id)) == GLAYPAINT_OK) {
            plane_enter(c, id);
            GSHSCENE_List * into = c->list;
            const size_t before = c->painter->tag ? gshscene_list_count(into) : 0;
            r = draw_outline(c, &c->outlines[k]);
            if (r == GLAYPAINT_OK && c->painter->tag) {
              r = tag_from(into, before, tag_of(c, c->outlines[k].box, GLAYPAINT_TAG_DECORATION, false));
            }
          }
        }
        plane_enter(c, here);
        c->outline_count = from;
        break;
      }
      case GLAY_PAINT_TABLE_PART:
        r = unseen(c, it->box) ? GLAYPAINT_OK : draw_part(c, it);
        break;
      case GLAY_PAINT_TABLE_BORDERS:
        r = unseen(c, it->box) ? GLAYPAINT_OK : draw_table_borders(c, it);
        break;
      case GLAY_PAINT_TABLE_OUTLINE:
        r = outside(c, it->box) || glay_box_force_hidden(it->box) ? GLAYPAINT_OK : outline_keep(c, it, item_style(c, it), NULL, 0);
        break;
      case GLAY_PAINT_FRAME_BORDERS:
        r = unseen(c, it->box) ? GLAYPAINT_OK : draw_frame_borders(c, it);
        break;
      case GLAY_PAINT_FIRST_LINE:
        r = unseen(c, it->box) ? GLAYPAINT_OK : draw_first_line(c, it);
        break;
      case GLAY_PAINT_PAGE_MARKS:
        r = GLAYPAINT_OK; /* drawn after the walk, outside the page's clip: draw_page() */
        break;
      default:
        r = GLAYPAINT_ERR_INTERNAL;
        break;
    }
    /* What the item drew. A filtered context's end leaves no list to look at: group_capture_end() has tagged what it drew. */
    if (r == GLAYPAINT_OK && c->painter->tag && !(it->kind == GLAY_PAINT_CONTEXT_END && c->list != list)) {
      r = tag_from(list, from, c->tag);
    }
    if (r != GLAYPAINT_OK) {
      return r;
    }
  }
  if ((r = tag_settle(c)) != GLAYPAINT_OK) {
    return r;
  }
  /* A plane whose owner's end the list did not have (a list that ends inside it) is drawn here, and the device's plane is the last. */
  for (size_t i = 1; i < c->plane_count; i++) {
    if (!c->planes[i].done && (r = flush_planes(c, c->planes[i].owner)) != GLAYPAINT_OK) {
      return r;
    }
  }
  plane_enter(c, 0);
  /* The chain's clips are closed with the list. */
  while (c->open_count) {
    if ((r = node_clip_pop(c)) != GLAYPAINT_OK) {
      return r;
    }
    c->open_count--;
  }
  if (c->painter->element) {
    return GLAYPAINT_OK;
  }
  const size_t from = c->painter->tag ? gshscene_list_count(c->list) : 0;
  if ((r = draw_viewport_scrollbars(c)) != GLAYPAINT_OK || !c->painter->tag) {
    return r;
  }
  return tag_from(c->list, from, tag_of(c, NULL, GLAYPAINT_TAG_PAGE, false));
}

static GLAYPAINT_Result mark_line(GSHGEOM_Path * path, double x0, double y0, double x1, double y1) {
  return x1 > x0 && y1 > y0 && gshgeom_path_add_rect(path, x0, y0, x1 - x0, y1 - y0, 0, 0) != GSHGEOM_OK ? GLAYPAINT_ERR_OOM : GLAYPAINT_OK;
}

/**
 * The marks of a page, outside its box and its bleed area (CSS Paged Media 3, `marks`). Crop marks are "effectively extensions of the page
 * box's four edges ... without placing any ink near or within the page box itself", each line outside the edge it extends. Registration
 * marks are "cross-shaped marks outside each edge", here in its middle. What does not fit on the sheet is left out.
 */
static GLAYPAINT_Result draw_page_marks(Ctx * c, const GLAY_PageSheet * sheet) {
  const double scale = c->ratio, line = dmax(1, glaypaint__snap(scale / 3)), gap = glaypaint__snap(4 * scale), length = glaypaint__snap(24 * scale);
  const double w = glaypaint__snap(c->view_w), h = glaypaint__snap(c->view_h), black[4] = {0, 0, 0, 1};
  const double edge[4] = {0, w, h, 0}; /* of the page box */
  GSHGEOM_Path * path = NULL;
  GLAYPAINT_Result r = path_new(c, &path);
  for (int k = 0; r == GLAYPAINT_OK && k < 4; k++) {
    const bool low = k == GMARK_CSS_SIDE_TOP || k == GMARK_CSS_SIDE_LEFT, across = k == GMARK_CSS_SIDE_LEFT || k == GMARK_CSS_SIDE_RIGHT;
    const double from = dmax(0, unit_px(sheet->bleed[k])) + gap, room = unit_px(sheet->room[k]);
    const double size = room - from < length ? glaypaint__snap(room - from - 0.5) : length;
    /* Its range outward from the side, and the ranges along the side of the two crop lines and of the cross. */
    const double a = low ? edge[k] - from - size : edge[k] + from, b = a + size, along = across ? h : w, middle = glaypaint__snap(along / 2);
    if (!(size > 0)) {
      continue;
    }
    for (int m = 0; r == GLAYPAINT_OK && sheet->crop && m < 2; m++) {
      const double at = m ? along : -line;
      r = across ? mark_line(path, a, at, b, at + line) : mark_line(path, at, a, at + line, b);
    }
    if (r == GLAYPAINT_OK && sheet->cross) {
      const double half = glaypaint__snap(size / 2), mid = a + half;
      /* Out from the side, and along it in two parts, so that nothing is covered twice. */
      r = across ? mark_line(path, a, middle, b, middle + line) : mark_line(path, middle, a, middle + line, b);
      if (r == GLAYPAINT_OK) {
        r = across ? mark_line(path, mid, middle - half, mid + line, middle) : mark_line(path, middle - half, mid, middle, mid + line);
      }
      if (r == GLAYPAINT_OK) {
        r = across ? mark_line(path, mid, middle + line, mid + line, middle + line + half) : mark_line(path, middle + line, mid, middle + line + half, mid + line);
      }
    }
  }
  if (r != GLAYPAINT_OK) {
    gshgeom_path_destroy(path);
    return r;
  }
  return fill_path(c, path, GSHGEOM_FILL_NONZERO, black, aff_identity());
}

/** A page: "bleed ... the extent beyond the page box at which the page rendering is clipped" (CSS Paged Media 3), and its marks. */
static GLAYPAINT_Result draw_page(Ctx * c) {
  const GLAY_PageSheet * sheet = &glay_layout_result_outputs(c->result)->page_sheet;
  const GLAY_PaintItem * last = glay_paint_list_count(c->plist) ? glay_paint_list_item(c->plist, glay_paint_list_count(c->plist) - 1) : NULL;
  const GLAY_PaintItem * first = glay_paint_list_count(c->plist) ? glay_paint_list_item(c->plist, 0) : NULL;
  GLAYPAINT_Result r;
  bool cut = false;
  for (int k = 0; k < 4; k++) {
    cut = cut || glay_unit_cmp(sheet->bleed[k], sheet->room[k]) != 0;
  }
  if (!cut || c->painter->element || !first || first->kind != GLAY_PAINT_PAGE_BACKGROUND) {
    return walk(c); /* it ends where the sheet does */
  }
  GSHGEOM_Path * path = NULL;
  const Rect area = rect_device(&first->rect);
  if ((r = path_new(c, &path)) != GLAYPAINT_OK) {
    return r;
  }
  if (area.w > 0 && area.h > 0 && gshgeom_path_add_rect(path, area.x, area.y, area.w, area.h, 0, 0) != GSHGEOM_OK) {
    gshgeom_path_destroy(path);
    return GLAYPAINT_ERR_OOM;
  }
  if ((r = clip_push_path(c, path, aff_identity())) != GLAYPAINT_OK || (r = walk(c)) != GLAYPAINT_OK || (r = clip_pop(c)) != GLAYPAINT_OK) {
    return r;
  }
  if (last->kind != GLAY_PAINT_PAGE_MARKS) {
    return GLAYPAINT_OK;
  }
  const size_t from = c->painter->tag ? gshscene_list_count(c->list) : 0;
  if ((r = draw_page_marks(c, sheet)) != GLAYPAINT_OK || !c->painter->tag) {
    return r;
  }
  return tag_from(c->list, from, tag_of(c, NULL, GLAYPAINT_TAG_PAGE, false));
}

GLAYPAINT_Result glaypaint__lower(GLAYPAINT_Painter * painter, GLAY_Context * context, const GLAY_LayoutResult * result,
    const GLAY_Environment * environment, GSHSCENE_Store * store, GSHSCENE_List * list, GLAYPAINT_Report * report, GLAYPAINT_Error * error) {
  Ctx c;
  GLAYPAINT_Result r;
  GLAY_PaintList * plist = NULL;
  GLAY_Error gerror;
  memset(&c, 0, sizeof c);
  memset(&gerror, 0, sizeof gerror);
  painter->context = context;
  painter->result = result;
  painter->environment = environment;
  c.painter = painter;
  c.context = context;
  c.result = result;
  c.env = environment;
  c.ratio = glay_layout_result_device_pixel_ratio(result);
  c.view_w = viewport_px(environment->viewport_width, c.ratio);
  c.view_h = viewport_px(environment->viewport_height, c.ratio);
  {
    const GLAY_Fragment * all = glay_layout_result_fragment(result);
    if (all && glay_fragment_box(all) && glay_box_pseudo(glay_fragment_box(all)) == GLAY_PSEUDO_PAGE) {
      const GLAY_LogicalSize page = glay_fragment_size(all); /* its logical sides are its physical ones */
      c.page = true;
      c.view_w = unit_px(page.inline_size);
      c.view_h = unit_px(page.block_size);
    }
  }
  c.store = store;
  c.list = list;
  c.report = report;
  c.canvas.r.w = glaypaint__snap(c.view_w);
  c.canvas.r.h = glaypaint__snap(c.view_h);
  {
    const size_t page = glaypaint__pages_find(painter->pages, result);
    GLAY_Result g = page != SIZE_MAX ? glaypaint__pages_list(painter->pages, page, context, &plist, &gerror) : glay_context_paint_list(context, result, &plist, &gerror);
    if (g == GLAY_ERR_INVALID && glaypaint__pages_recorded(painter->pages)) {
      /* A page that is needed was not given. */
      if (error) {
        error->result = GLAYPAINT_ERR_INVALID;
        error->field = "pages";
        snprintf(error->message, sizeof error->message, "layout's paint list: %s", gerror.message);
      }
      return GLAYPAINT_ERR_INVALID;
    }
    if (g != GLAY_OK) {
      if (error) {
        error->result = g == GLAY_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : g == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INTERNAL;
        error->field = NULL;
        snprintf(error->message, sizeof error->message, "layout's paint list: %s", gerror.message);
      }
      return g == GLAY_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : g == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INTERNAL;
    }
  }
  c.plist = plist;
  {
    /* The image properties are looked up once per painter: here, where running out of memory is an answer, and not first by a
       later question that could only say "none". */
    const char * missing = NULL;
    r = glaypaint__image_props((GLAYPAINT_Painter *)painter, &missing) || missing ? GLAYPAINT_OK : GLAYPAINT_ERR_OOM;
  }
  c.page_at = glaypaint__pages_find(painter->pages, result);
  if (c.page_at != SIZE_MAX && glaypaint__pages_recorded(painter->pages)) {
    const GLAY_Result g = r == GLAYPAINT_OK ? glaypaint__pages_index_make(painter->pages, &c.own_index, &gerror) : GLAY_OK;
    r = g == GLAY_OK ? r : g == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INVALID;
    if (r == GLAYPAINT_ERR_INVALID && error) {
      error->result = r;
      error->field = "pages";
      snprintf(error->message, sizeof error->message, "layout's index of the divided boxes: %s", gerror.message);
    }
    c.index = c.own_index;
  }
  else if (c.page_at != SIZE_MAX) {
    c.index = glaypaint__pages_index(painter->pages);
  }
  else if (r == GLAYPAINT_OK) {
    r = glay_fragment_index_create(&painter->allocator, result, &c.own_index, NULL) == GLAY_OK ? r : GLAYPAINT_ERR_OOM;
    c.index = c.own_index;
  }
  r = r == GLAYPAINT_OK ? chain_make(&c) : r;
  if (r == GLAYPAINT_OK) {
    r = pieces_make(&c);
  }
  if (r == GLAYPAINT_OK) {
    c.plane_cap = 16;
    c.planes = painter->allocator.calloc_fn(painter->allocator.ctx, c.plane_cap, sizeof *c.planes);
    if (!c.planes) {
      r = GLAYPAINT_ERR_OOM;
    }
    else {
      c.plane_count = 1;
      c.planes[0].list = list;
      c.planes[0].open = c.open;
    }
  }
  if (r == GLAYPAINT_OK) {
    c.effects = glaypaint__effects_new(painter, store);
    if (!c.effects) {
      r = GLAYPAINT_ERR_OOM;
    }
    else {
      r = glaypaint__group_plan(painter, context, plist, &c.plan);
    }
  }
  if (r == GLAYPAINT_OK) {
    GLAYPAINT_TextHost host;
    memset(&host, 0, sizeof host);
    host.painter = painter;
    host.context = context;
    host.store = store;
    host.list = list;
    host.ratio = c.ratio;
    host.user = &c;
    host.activate = &text_activate;
    host.node_map = &text_node_map;
    host.count_item = &text_count;
    host.refuse = &text_refuse;
    host.surface = &text_surface;
    host.box_rects = &text_box_rects;
    host.measure = &text_measure;
    host.viewport_w = c.view_w;
    host.viewport_h = c.view_h;
    r = glaypaint__text_begin(&host, &c.text);
  }
  if (r == GLAYPAINT_OK) {
    r = draw_page(&c);
  }
  {
    const GLAYPAINT_Allocator * a = &painter->allocator;
    /* A capture left open by a failure is unwound first: the list it draws into may be a plane's, which is destroyed below. */
    while (c.group_count) {
      Group * g = &c.groups[--c.group_count];
      if (g->chain) {
        gshscene_list_destroy(c.list);
        list_set(&c, g->outer);
        group_drop(&c, g);
      }
    }
    a->free_fn(a->ctx, c.map);
    a->free_fn(a->ctx, c.plane_of);
    a->free_fn(a->ctx, c.node_plane);
    a->free_fn(a->ctx, c.bpar);
    a->free_fn(a->ctx, c.raw4);
    a->free_fn(a->ctx, c.root_node);
    for (size_t i = 1; i < c.plane_count; i++) {
      if (c.planes[i].list) {
        gshscene_list_destroy(c.planes[i].list);
      }
      a->free_fn(a->ctx, c.planes[i].open);
    }
    a->free_fn(a->ctx, c.planes ? c.planes[0].open : c.open); /* plane 0 holds the root's, so before the planes go */
    a->free_fn(a->ctx, c.planes);
    a->free_fn(a->ctx, c.virtuals);
    a->free_fn(a->ctx, c.clip_parent);
    a->free_fn(a->ctx, c.clip_depth);
    a->free_fn(a->ctx, c.is_clip);
    a->free_fn(a->ctx, c.clip_group);
    a->free_fn(a->ctx, c.clip_twice);
    glay_fragment_index_destroy(c.own_index);
    a->free_fn(a->ctx, c.pending);
    a->free_fn(a->ctx, c.shift_x);
    a->free_fn(a->ctx, c.shift_y);
    a->free_fn(a->ctx, c.outlines);
    a->free_fn(a->ctx, (void *)c.first_line);
    a->free_fn(a->ctx, c.frames);
    a->free_fn(a->ctx, c.fflags);
    a->free_fn(a->ctx, c.pieces);
    a->free_fn(a->ctx, c.places);
    glaypaint__partial_free(painter, &c.partial_data);
    a->free_fn(a->ctx, c.checked);
    a->free_fn(a->ctx, c.groups);
    glaypaint__effects_free(c.effects);
    glaypaint__group_plan_free(painter, &c.plan);
  }
  glaypaint__text_end(c.text);
  glay_paint_list_destroy(plist);
  if (r != GLAYPAINT_OK && error) {
    error->result = r;
    error->field = NULL;
    snprintf(error->message, sizeof error->message, "%s", r == GLAYPAINT_ERR_LIMIT ? "a limit of the painter was met" :
        r == GLAYPAINT_ERR_OOM ? "out of memory" : "the lowering failed");
  }
  (void)aff_is_identity;
  return r;
}
