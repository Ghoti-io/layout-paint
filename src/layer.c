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
 * Background layers: the images and gradients of `background-image` and the area, size, position and repeat they are
 * drawn with (CSS Backgrounds 3, 2.1 to 2.10), last layer first, each under the clip of its own `background-clip`.
 */

#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/math/basic.h>

#include "svgdoc.h"
#include "group.h"
#include "paintimg.h"
#include "clipmath.h"

#include <stdint.h>
#include <string.h>

enum { REPEAT_REPEAT, REPEAT_SPACE, REPEAT_ROUND, REPEAT_NONE };
enum { AREA_BORDER, AREA_PADDING, AREA_CONTENT, AREA_TEXT, AREA_BORDER_AREA, AREA_BORDER_AREA_TEXT, AREA_NOCLIP };
enum { ATTACH_SCROLL, ATTACH_LOCAL, ATTACH_FIXED };
enum { TILES_MAX = 1u << 16 };

static double dmax(double a, double b) {
  return a > b ? a : b;
}

static double dmin(double a, double b) {
  return a < b ? a : b;
}

static double floor_d(double v) {
  if (!(v > -4.0e15 && v < 4.0e15)) {
    return v;
  }
  return gmath_floor(v);
}

/** Item `i` (modulo the list) of a comma list, or the value itself when it is not one. */
static const GMARK_CSS_Value * layer_at(const GMARK_CSS_Value * v, size_t i, size_t * count) {
  if (v && v->kind == GMARK_CSS_VAL_LIST && v->separator == GMARK_CSS_SEP_COMMA && v->child_count > 0) {
    if (count) {
      *count = v->child_count;
    }
    return &v->children[i % v->child_count];
  }
  if (count) {
    *count = 1;
  }
  return v;
}

static int read_repeat(const GMARK_CSS_Value * v) {
  if (glaypaint__is_keyword(v, "space")) return REPEAT_SPACE;
  if (glaypaint__is_keyword(v, "round")) return REPEAT_ROUND;
  if (glaypaint__is_keyword(v, "no-repeat")) return REPEAT_NONE;
  return REPEAT_REPEAT;
}

static int read_area(const GMARK_CSS_Value * v) {
  if (glaypaint__is_keyword(v, "padding-box")) return AREA_PADDING;
  /* The geometry boxes of `mask-clip` and `mask-origin` (CSS Masking 1, "Reference Boxes"): a CSS box has no SVG viewport, so
     fill-box is its content box and stroke-box and view-box are its border box; `no-clip` is only for the painting area. */
  if (glaypaint__is_keyword(v, "content-box") || glaypaint__is_keyword(v, "fill-box")) return AREA_CONTENT;
  if (glaypaint__is_keyword(v, "no-clip")) return AREA_NOCLIP;
  if (glaypaint__is_keyword(v, "text")) return AREA_TEXT;
  if (glaypaint__is_keyword(v, "border-area")) return AREA_BORDER_AREA;
  /* `border-area text`, in either order (CSS Backgrounds 4, `background-clip`). */
  if (v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 2 &&
      ((glaypaint__is_keyword(&v->children[0], "border-area") && glaypaint__is_keyword(&v->children[1], "text")) ||
          (glaypaint__is_keyword(&v->children[0], "text") && glaypaint__is_keyword(&v->children[1], "border-area")))) {
    return AREA_BORDER_AREA_TEXT;
  }
  return AREA_BORDER;
}

static GLAYPAINT_RoundRect inset(const GLAYPAINT_RoundRect * o, const double ins[4]) {
  GLAYPAINT_RoundRect i = *o;
  double w = o->r.w - ins[GLAYPAINT_LEFT] - ins[GLAYPAINT_RIGHT], h = o->r.h - ins[GLAYPAINT_TOP] - ins[GLAYPAINT_BOTTOM];
  i.r.x += ins[GLAYPAINT_LEFT];
  i.r.y += ins[GLAYPAINT_TOP];
  i.r.w = w > 0 ? w : 0;
  i.r.h = h > 0 ? h : 0;
  if (o->shaped) {
    return i; /* a shaped box keeps the radii of the box it was cut from; its corners follow from how far in the edge lies */
  }
#define SHRINK(corner, field, amount) i.c[corner].field = o->c[corner].field - (amount) > 0 ? o->c[corner].field - (amount) : 0
  SHRINK(GLAYPAINT_TL, rx, ins[GLAYPAINT_LEFT]);
  SHRINK(GLAYPAINT_TL, ry, ins[GLAYPAINT_TOP]);
  SHRINK(GLAYPAINT_TR, rx, ins[GLAYPAINT_RIGHT]);
  SHRINK(GLAYPAINT_TR, ry, ins[GLAYPAINT_TOP]);
  SHRINK(GLAYPAINT_BR, rx, ins[GLAYPAINT_RIGHT]);
  SHRINK(GLAYPAINT_BR, ry, ins[GLAYPAINT_BOTTOM]);
  SHRINK(GLAYPAINT_BL, rx, ins[GLAYPAINT_LEFT]);
  SHRINK(GLAYPAINT_BL, ry, ins[GLAYPAINT_BOTTOM]);
#undef SHRINK
  return i;
}

/**
 * The area `which` names, from the border box: the piece's own (`whole` false: what is painted) or, for a box cut by a line
 * break under `slice`, the unbroken box's (`whole`: what the positioning area is made from).
 */
static void area_of(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, int which, bool whole, GLAYPAINT_RoundRect * out) {
  const double * bw = whole && g->sliced ? g->bw_full : g->bw;
  GLAYPAINT_RoundRect base = g->border;
  double ins[4] = {0, 0, 0, 0};
  if (whole && g->sliced) {
    base.r = g->whole;
  }
  if (which == AREA_BORDER || which == AREA_TEXT) {
    *out = base;
    return;
  }
  if (which == AREA_NOCLIP) {
    /* No painting limit: a square rectangle about the border box, as far out as the viewport is wide and high on each side, which
       is as far as anything the box shows can lie. */
    double ex = s->viewport_w > 1 ? s->viewport_w : 1, ey = s->viewport_h > 1 ? s->viewport_h : 1;
    memset(out, 0, sizeof *out);
    out->r.x = base.r.x - ex;
    out->r.y = base.r.y - ey;
    out->r.w = base.r.w + 2 * ex;
    out->r.h = base.r.h + 2 * ey;
    return;
  }
  for (int k = 0; k < 4; k++) {
    ins[k] = bw[k] + (which == AREA_CONTENT ? g->pad[k] : 0);
  }
  *out = inset(&base, ins);
}

/** The border (0), padding (1) or content (2) edge of the box, rounded as it is, or (3) the unlimited painting area of `mask-clip: no-clip` (clippath.c, mask.c). */
void glaypaint__box_edge(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, int which, GLAYPAINT_RoundRect * out) {
  area_of(s, g, which == 0 ? AREA_BORDER : which == 1 ? AREA_PADDING : which == 2 ? AREA_CONTENT : AREA_NOCLIP, false, out);
}

/**
 * The areas of a `local` layer on a scroll container (CSS Backgrounds 3, `background-attachment`: "the background painting
 * area and background positioning area are relative to the scrollable area of the element rather than to the border framing
 * them"). The pinned browsers agree on what that means (tools/pixels/cases/background-attachment-local-*): the layer is
 * positioned in the scrolling area, whose padding box is the area itself and whose content box is the area less the padding;
 * a `border-box` origin is that area grown by the borders; it is clipped to the scrollport, so none of it shows under the border or a scrollbar even with `background-clip: border-box`,
 * and `content-box` cuts it again at the content's own edge, which moves with the scroll offset. On return `*visible` is the
 * scrollport (rounded by the padding edge's radii where no scrollbar lies at a corner), `*clip` the area `background-clip` names
 * (in the box's space, as scrolled) and `*origin` the positioning area (in the content's space, unscrolled).
 */
static void local_areas(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, int clip_kind, int origin_kind,
    GLAYPAINT_RoundRect * visible, GLAYPAINT_RoundRect * clip, GLAYPAINT_RoundRect * origin) {
  GLAYPAINT_RoundRect padding, content;
  double pad[4];
  area_of(s, g, AREA_PADDING, false, &padding);
  area_of(s, g, AREA_CONTENT, false, &content);
  /* The used padding on each side, from the two boxes. */
  pad[GLAYPAINT_TOP] = content.r.y - padding.r.y;
  pad[GLAYPAINT_LEFT] = content.r.x - padding.r.x;
  pad[GLAYPAINT_BOTTOM] = (padding.r.y + padding.r.h) - (content.r.y + content.r.h);
  pad[GLAYPAINT_RIGHT] = (padding.r.x + padding.r.w) - (content.r.x + content.r.w);
  *visible = padding;
  visible->r.x = g->scrollport[0];
  visible->r.y = g->scrollport[1];
  visible->r.w = g->scrollport[2];
  visible->r.h = g->scrollport[3];
  {
    /* A scrollbar at a corner squares it: the track is a rectangle. */
    bool left = g->scrollport[0] > padding.r.x, top = g->scrollport[1] > padding.r.y,
         right = g->scrollport[0] + g->scrollport[2] < padding.r.x + padding.r.w,
         bottom = g->scrollport[1] + g->scrollport[3] < padding.r.y + padding.r.h;
    bool square[4] = {left || top, right || top, right || bottom, left || bottom};
    for (int k = 0; k < 4; k++) {
      if (square[k]) {
        visible->c[k].rx = visible->c[k].ry = 0;
      }
    }
  }
  /* The positioning area. */
  memset(origin, 0, sizeof *origin);
  origin->r.x = g->scroll_area[0];
  origin->r.y = g->scroll_area[1];
  origin->r.w = g->scroll_area[2];
  origin->r.h = g->scroll_area[3];
  if (origin_kind == AREA_BORDER) {
    /* The border box of the scrolled content: the scrolling area grown by the borders, as both browsers place it. */
    origin->r.x -= g->bw[GLAYPAINT_LEFT];
    origin->r.y -= g->bw[GLAYPAINT_TOP];
    origin->r.w += g->bw[GLAYPAINT_LEFT] + g->bw[GLAYPAINT_RIGHT];
    origin->r.h += g->bw[GLAYPAINT_TOP] + g->bw[GLAYPAINT_BOTTOM];
  }
  if (origin_kind == AREA_CONTENT) {
    origin->r.x += pad[GLAYPAINT_LEFT];
    origin->r.y += pad[GLAYPAINT_TOP];
    origin->r.w -= pad[GLAYPAINT_LEFT] + pad[GLAYPAINT_RIGHT];
    origin->r.h -= pad[GLAYPAINT_TOP] + pad[GLAYPAINT_BOTTOM];
  }
  /* The painting area: the scrollport for the border box and the padding box, which a scroll container's content cannot leave. */
  if (clip_kind == AREA_CONTENT) {
    *clip = content;
    clip->r.x = g->scroll_area[0] + pad[GLAYPAINT_LEFT] + g->scroll_dx;
    clip->r.y = g->scroll_area[1] + pad[GLAYPAINT_TOP] + g->scroll_dy;
    clip->r.w = g->scroll_area[2] - pad[GLAYPAINT_LEFT] - pad[GLAYPAINT_RIGHT];
    clip->r.h = g->scroll_area[3] - pad[GLAYPAINT_TOP] - pad[GLAYPAINT_BOTTOM];
  }
  else {
    *clip = *visible;
  }
  /* Padding wider than the scrolling area (the scrollbars take their room from it) leaves an area of no size, not one that is turned round. */
  origin->r.w = origin->r.w > 0 ? origin->r.w : 0;
  origin->r.h = origin->r.h > 0 ? origin->r.h : 0;
  clip->r.w = clip->r.w > 0 ? clip->r.w : 0;
  clip->r.h = clip->r.h > 0 ? clip->r.h : 0;
}

/* ---- size -------------------------------------------------------------------------------------------------------- */

typedef struct Size {
  double w, h;
  bool w_auto, h_auto;
} Size;

/** The largest side of a tile, device px (2^23): the raster sink fills a shape whose points are within 2^24 px, which those of a
    tile and its offset then are. */
static const double SIZE_LIMIT = 8388608.0;

/** The longest side of a tile the scene clips to as it is, device px: a longer one is cut to the pixels it can show in. */
static const double TILE_LONG = 1048576.0;

/** The part of a tile's side [*a, *a + *w) that [lo, hi] can show, on whole pixels, when the side is a long one. */
static void cut_long(double * a, double * w, double lo, double hi) {
  double b = *a + *w;
  if (*w <= TILE_LONG) {
    return;
  }
  lo = floor_d(lo) - 1;
  hi = floor_d(hi) + 2;
  *a = *a > lo ? *a : lo;
  b = b < hi ? b : hi;
  *w = b - *a;
}

/** The part of a tile's side [*a, *a + *w) within [lo, hi]. */
static void cut_to(double * a, double * w, double lo, double hi) {
  double b = *a + *w;
  *a = *a > lo ? *a : lo;
  b = b < hi ? b : hi;
  *w = b - *a;
}

/** Whether the map takes whole pixels to whole pixels, unturned. */
static bool on_pixels(GLAYPAINT_Aff m) {
  return m.a == 1 && m.d == 1 && m.b == 0 && m.c == 0 && floor_d(m.e) == m.e && floor_d(m.f) == m.f;
}

/** The scrollport `port` with its edges at the device pixels they round to, where `map` moves it by a part of one; false where it does not.
    A scroll container that is moved clips what scrolls in it at whole pixels (PROBES.md, section 40). */
bool glaypaint__whole_port(GLAYPAINT_Aff map, const double port[4], double out[4]) {
  if (on_pixels(map) || !(map.a == 1 && map.d == 1 && map.b == 0 && map.c == 0)) {
    return false;
  }
  out[0] = glaypaint__snap(port[0] + map.e) - map.e;
  out[1] = glaypaint__snap(port[1] + map.f) - map.f;
  out[2] = glaypaint__snap(port[0] + port[2] + map.e) - map.e - out[0];
  out[3] = glaypaint__snap(port[1] + port[3] + map.f) - map.f - out[1];
  return true;
}

/**
 * Whether what is drawn in the area is clipped to it, and not only cut to it. Where the map puts the area's edges between pixels, a clip
 * and a fill that both end there cover the pixel twice over, and a quarter of a pixel is a sixteenth: an area with square corners is then
 * not clipped to.
 */
static bool needs_clip(GLAYPAINT_Aff m, const GLAYPAINT_RoundRect * rr) {
  for (int i = 0; i < 4; i++) {
    if (rr->c[i].rx > 0 && rr->c[i].ry > 0) {
      return true;
    }
  }
  return rr->shaped || on_pixels(m);
}

/** The tile size of CSS Backgrounds 3, 2.9 and the default sizing algorithm of CSS Images 3, 5.3. */
static bool resolve_size(const GLAYPAINT_BoxGeometry * g, const GLAYPAINT_Picture * pic,
    const GLAYPAINT_Tok * toks, size_t n, double aw, double ah, Size * out) {
  bool contain = false, cover = false, w_auto = true, h_auto = true;
  double ew = 0, eh = 0, w, h;
  size_t count = 0;
  for (size_t i = 0; i < n && count < 2; i++) {
    const GLAYPAINT_Tok * t = &toks[i];
    if (!t->v) {
      continue;
    }
    if (glaypaint__tok_is(t, "contain")) {
      contain = true;
    }
    else if (glaypaint__tok_is(t, "cover")) {
      cover = true;
    }
    else if (glaypaint__tok_is(t, "auto")) {
      count++;
    }
    else {
      double px;
      if (!glaypaint__read_length(t->v, g->zoom, count == 0 ? aw : ah, &px) || px < 0) {
        return false;
      }
      if (count == 0) {
        ew = px;
        w_auto = false;
      }
      else {
        eh = px;
        h_auto = false;
      }
      count++;
    }
  }
  if (contain || cover) {
    if (!pic->has_ratio || !(pic->ratio > 0)) {
      w = aw;
      h = ah;
    }
    else {
      /* The box is proportionally wider than the image when aw / ah is above the ratio: contain then fits the height and
         cover the width; a taller box is the other way round. */
      bool fit_height = (aw > ah * pic->ratio) == contain;
      if (fit_height) {
        h = ah;
        w = ah * pic->ratio;
      }
      else {
        w = aw;
        h = aw / pic->ratio;
      }
    }
    out->w = w;
    out->h = h;
    out->w_auto = out->h_auto = false;
    return true;
  }
  if (!w_auto && !h_auto) {
    w = ew;
    h = eh;
  }
  else if (!w_auto) {
    w = ew;
    h = pic->has_ratio && pic->ratio > 0 ? ew / pic->ratio : (pic->has_h ? pic->h : ah);
  }
  else if (!h_auto) {
    h = eh;
    w = pic->has_ratio && pic->ratio > 0 ? eh * pic->ratio : (pic->has_w ? pic->w : aw);
  }
  else if (pic->has_w && pic->has_h) {
    w = pic->w;
    h = pic->h;
  }
  else if (pic->has_w) {
    w = pic->w;
    h = pic->has_ratio && pic->ratio > 0 ? w / pic->ratio : ah;
  }
  else if (pic->has_h) {
    h = pic->h;
    w = pic->has_ratio && pic->ratio > 0 ? h * pic->ratio : aw;
  }
  else if (pic->has_ratio && pic->ratio > 0) {
    /* No natural size, a ratio: as `contain`. */
    if (aw > ah * pic->ratio) {
      h = ah;
      w = ah * pic->ratio;
    }
    else {
      w = aw;
      h = aw / pic->ratio;
    }
  }
  else {
    w = aw;
    h = ah;
  }
  out->w = w;
  out->h = h;
  out->w_auto = w_auto;
  out->h_auto = h_auto;
  return true;
}

/**
 * The area `which` names as laid out, along one axis, for the box whose edges on device pixels are those of `border`. False when the
 * box drawn is not that one (a slice, a cell, the canvas), whose rounded area is then all there is.
 */
static bool exact_axis(const GLAYPAINT_BoxGeometry * g, int which, bool vertical, double * start, double * length) {
  const int near = vertical ? GLAYPAINT_TOP : GLAYPAINT_LEFT, far = vertical ? GLAYPAINT_BOTTOM : GLAYPAINT_RIGHT;
  const double a = vertical ? g->unsnapped.y : g->unsnapped.x, w = vertical ? g->unsnapped.h : g->unsnapped.w;
  const double b0 = vertical ? g->border.r.y : g->border.r.x, bw = vertical ? g->border.r.h : g->border.r.w;
  if (g->sliced || g->part || g->canvas || g->cut_to_piece || !(w > 0) || glaypaint__snap(a) != b0 || glaypaint__snap(a + w) != b0 + bw) {
    return false;
  }
  *start = a;
  *length = w;
  if (which == AREA_PADDING || which == AREA_CONTENT) {
    *start += g->bw[near];
    *length -= g->bw[near] + g->bw[far];
  }
  if (which == AREA_CONTENT) {
    *start += g->pad_exact[near];
    *length -= g->pad_exact[near] + g->pad_exact[far];
  }
  return *length > 0;
}

/* ---- tiles ------------------------------------------------------------------------------------------------------- */

typedef struct Span {
  double a, b; ///< The tile, snapped: from `a` to `b`.
  double x;    ///< Where the tile starts before snapping.
} Span;

/**
 * The tiles of one axis. `area0` and `alen` are the positioning area, `t` the tile length, `p` where the first tile
 * starts (the position), `least` the least length of an image that is not repeated, `end` where the area ends as laid out
 * when it is known (else `area0 + alen`), `c0` and `c1` the painting area. Writes at most TILES_MAX spans; false when there would be more.
 */
static bool axis_tiles(int mode, double area0, double alen, double t, double p, double least, double end, double c0, double c1, Span * out, size_t * count) {
  size_t n = 0;
  if (mode == REPEAT_SPACE) {
    double fit = floor_d(alen / t + 1e-9);
    if (fit >= 2) {
      double gap = (alen - fit * t) / (fit - 1);
      /* The first and last images touch the positioning area's edges; the pattern goes on over the rest of what is painted
         (the border, under `background-clip: border-box`), as `repeat`'s does. */
      double step = t + gap, k0 = floor_d((c0 - area0) / step);
      if (fit > (double)TILES_MAX) {
        return false;
      }
      for (double k = k0; area0 + k * step < c1; k += 1.0) {
        double x = area0 + k * step;
        if (x + t <= c0) {
          continue;
        }
        if (n == TILES_MAX) {
          return false;
        }
        out[n].a = glaypaint__snap(x);
        out[n].b = glaypaint__snap(x + t);
        out[n].x = x;
        n++;
      }
      *count = n;
      return true;
    }
    mode = REPEAT_NONE; /* fewer than two fit: one image, at the position */
  }
  if (mode == REPEAT_NONE) {
    /* One image: its start and its size are rounded each by itself, so that its size does not change with its place, and a raster
       is a pixel at the least (what Chromium does; the text gives neither). An SVG image of less than half a pixel is not seen,
       in either browser. */
    double size = glaypaint__snap(t);
    out[0].a = glaypaint__snap(p);
    out[0].b = out[0].a + (size < least ? least : size);
    /* One that ends in the area ends where the area's edge was rounded to, and is not cut there. */
    if (p + t <= end + 1e-6 && out[0].b > area0 + alen && area0 + alen - out[0].a >= 1) {
      out[0].b = area0 + alen;
    }
    out[0].x = p;
    *count = 1;
    return true;
  }
  {
    double k0 = floor_d((c0 - p) / t);
    for (double k = k0; p + k * t < c1; k += 1.0) {
      if (n == TILES_MAX) {
        return false;
      }
      out[n].a = glaypaint__snap(p + k * t);
      out[n].b = glaypaint__snap(p + (k + 1.0) * t);
      out[n].x = p + k * t;
      n++;
    }
  }
  *count = n;
  return true;
}

/** Whether the tiles of an axis are one pattern without gaps. */
static bool continuous(int mode) {
  return mode == REPEAT_REPEAT || mode == REPEAT_NONE || mode == REPEAT_ROUND;
}

/** Whether a repeated axis has tiles that begin or end inside a pixel. */
static bool between_pixels(int mode, double t, double p) {
  return mode != REPEAT_NONE && (floor_d(t) != t || floor_d(p) != p);
}

/* ---- one layer --------------------------------------------------------------------------------------------------- */

static GLAYPAINT_Result draw_one(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GLAYPAINT_LayerIds * P, size_t index) {
  const GMARK_CSS_Computed_Style * style = g->style;
  const GMARK_CSS_Value * imgv = layer_at(gmark_css_computed_root(style, P->image), index, NULL);
  GLAYPAINT_Picture pic;
  GLAYPAINT_Result r;
  GLAYPAINT_RoundRect clip_area, origin_area;
  GLAYPAINT_Tok * size_toks = NULL, * px_toks = NULL, * py_toks = NULL, * pos = NULL;
  size_t size_n = 0, px_n = 0, py_n = 0, pos_n = 0, at = 0;
  int rep_x, rep_y, clip_kind, origin_kind, attach;
  bool reaching = false; // painted past the border box: a border shape's border
  Size size;
  GLAYPAINT_Axis posn[2];
  double tw, th, aw, ah, basis[2], ox, oy, exact_at[2] = {0, 0}, exact_len[2] = {0, 0};
  bool laid[2] = {false, false};
  GLAYPAINT_Aff fill_map;
  bool clipped = false, clipped_twice = false, local;
  GLAYPAINT_RoundRect visible;
  GLAYPAINT_Rect shown = {0, 0, 0, 0}; /* what the scrollport shows of a `local` layer */
  bool port_moved = false;
  Span * xs = NULL, * ys = NULL;
  size_t xn = 0, yn = 0;
  GLAYPAINT_Painter * pa = s->painter;

  memset(&visible, 0, sizeof visible);
  if ((r = glaypaint__picture_resolve(s, style, g->zoom, imgv, &pic)) != GLAYPAINT_OK) {
    return r;
  }
  if (pic.kind == GLAYPAINT_PIC_NONE) {
    return GLAYPAINT_OK;
  }
  {
    /* `background-repeat` holds the pair a declaration of the shorthand gave; -x and -y hold what a longhand gave. */
    const GMARK_CSS_Value * pair = layer_at(gmark_css_computed_root(style, P->repeat), index, NULL);
    const GMARK_CSS_Value * px = pair && pair->kind == GMARK_CSS_VAL_LIST && pair->child_count > 0 ? &pair->children[0] : pair;
    const GMARK_CSS_Value * py = pair && pair->kind == GMARK_CSS_VAL_LIST && pair->child_count > 1 ? &pair->children[1] : px;
    if (P->repeat_x && !gmark_css_computed_is_initial(style, P->repeat_x)) {
      px = layer_at(gmark_css_computed_root(style, P->repeat_x), index, NULL);
    }
    if (P->repeat_y && !gmark_css_computed_is_initial(style, P->repeat_y)) {
      py = layer_at(gmark_css_computed_root(style, P->repeat_y), index, NULL);
    }
    rep_x = read_repeat(px);
    rep_y = read_repeat(py);
  }
  clip_kind = read_area(layer_at(gmark_css_computed_root(style, P->clip), index, NULL));
  origin_kind = read_area(layer_at(gmark_css_computed_root(style, P->origin), index, NULL));
  if (origin_kind == AREA_NOCLIP) {
    origin_kind = AREA_BORDER; /* not a value of `mask-origin`; it cannot reach here */
  }
  {
    const GMARK_CSS_Value * a = P->attachment ? layer_at(gmark_css_computed_root(style, P->attachment), index, NULL) : NULL;
    attach = glaypaint__is_keyword(a, "fixed") ? ATTACH_FIXED : glaypaint__is_keyword(a, "local") ? ATTACH_LOCAL : ATTACH_SCROLL;
    /* CSS Transforms 1, "transform-rendering": for an element a transform affects, `fixed` is treated as `scroll`, unless the
       background went to the canvas, which no transform affects. */
    if (attach == ATTACH_FIXED && g->transformed && !g->canvas) {
      attach = ATTACH_SCROLL;
    }
  }
  if (clip_kind == AREA_BORDER_AREA || clip_kind == AREA_BORDER_AREA_TEXT) {
    clip_kind = AREA_BORDER; /* painted over the border box; draw_layer_masked cuts it to the border */
    reaching = g->shape_reaches;
  }
  if (g->inside_borders && clip_kind == AREA_BORDER) {
    clip_kind = AREA_PADDING;
  }
  local = attach == ATTACH_LOCAL && g->scroll_container;
  if (local && !g->local_ok) {
    r = GLAYPAINT_ERR_INTERNAL; /* a scroll container's fragment has its scrolling area */
    goto done;
  }
  area_of(s, g, clip_kind, false, &clip_area);
  area_of(s, g, origin_kind, true, &origin_area);
  if (reaching) {
    /* A border shape's border is painted wherever the shape goes; the positioning area stays. */
    const double x0 = dmin(clip_area.r.x, g->shape_reach.x), y0 = dmin(clip_area.r.y, g->shape_reach.y);
    const double x1 = dmax(clip_area.r.x + clip_area.r.w, g->shape_reach.x + g->shape_reach.w);
    const double y1 = dmax(clip_area.r.y + clip_area.r.h, g->shape_reach.y + g->shape_reach.h);
    memset(&clip_area, 0, sizeof clip_area);
    clip_area.r.x = x0;
    clip_area.r.y = y0;
    clip_area.r.w = x1 - x0;
    clip_area.r.h = y1 - y0;
  }
  if (local) {
    local_areas(s, g, clip_kind, origin_kind, &visible, &clip_area, &origin_area);
    double port[4];
    port_moved = glaypaint__whole_port(s->map, g->scrollport, port);
    if (port_moved) {
      /* What scrolls is cut at whole pixels, and covers its own edges, where it has one there, as far as it reaches. */
      const double x0 = dmax(port[0], g->scroll_area[0] + g->scroll_dx), y0 = dmax(port[1], g->scroll_area[1] + g->scroll_dy);
      shown.w = dmax(0, dmin(port[0] + port[2], g->scroll_area[0] + g->scroll_area[2] + g->scroll_dx) - x0);
      shown.h = dmax(0, dmin(port[1] + port[3], g->scroll_area[1] + g->scroll_area[3] + g->scroll_dy) - y0);
      shown.x = x0;
      shown.y = y0;
      if (clip_kind != AREA_CONTENT) {
        clip_area.r = shown;
      }
    }
    else {
      shown = visible.r;
    }
  }
  if (clip_kind == AREA_BORDER && !local) {
    clip_area = inset(&clip_area, g->hidden);
  }
  if (g->part) {
    clip_area = g->cell;
  }
  if (g->canvas) {
    clip_area = g->canvas_area; /* the painting area of the canvas is all of it */
  }

  /* The positioning area: the viewport for `fixed`, else the origin area. */
  fill_map = s->map;
  if (local) {
    /* The layer lies in the scrolling area, which moves with the offset: the tiles are in the content's space. */
    fill_map = glaypaint__aff_compose(s->map, glaypaint__aff_translate(g->scroll_dx, g->scroll_dy));
  }
  if (attach == ATTACH_FIXED) {
    fill_map = s->root_map;
    origin_area.r.x = 0;
    origin_area.r.y = 0;
    origin_area.r.w = s->viewport_w;
    origin_area.r.h = s->viewport_h;
  }
  aw = origin_area.r.w;
  ah = origin_area.r.h;

  if ((r = glaypaint__toks_make(pa, layer_at(gmark_css_computed_root(style, P->size), index, NULL), &size_toks, &size_n)) != GLAYPAINT_OK) {
    goto done;
  }
  if (!resolve_size(g, &pic, size_toks, size_n, aw, ah, &size)) {
    r = glaypaint_report_refuse(s->report, "background-size", "5.4.2");
    goto done;
  }
  tw = size.w;
  th = size.h;
  /* An image is sized and placed in the box as laid out, and only what comes of it is rounded, once; the repeats of one begin from
     the box's rounded edge. One as long as the box covers the pixels the box does. */
  if (!local && attach != ATTACH_FIXED) {
    laid[0] = (rep_x == REPEAT_NONE || rep_x == REPEAT_REPEAT) && exact_axis(g, origin_kind, false, &exact_at[0], &exact_len[0]);
    laid[1] = (rep_y == REPEAT_NONE || rep_y == REPEAT_REPEAT) && exact_axis(g, origin_kind, true, &exact_at[1], &exact_len[1]);
    if (laid[0] || laid[1]) {
      const double lw = laid[0] ? exact_len[0] : aw, lh = laid[1] ? exact_len[1] : ah;
      Size exact;
      if (!resolve_size(g, &pic, size_toks, size_n, lw, lh, &exact)) {
        r = GLAYPAINT_ERR_INTERNAL; /* what gave a size above gives one here */
        goto done;
      }
      laid[0] = laid[0] && exact.w != lw;
      laid[1] = laid[1] && exact.h != lh;
      tw = laid[0] ? exact.w : tw;
      th = laid[1] ? exact.h : th;
    }
  }
  /* `round`: the tile is scaled to a whole number of repeats; the other dimension follows when it was `auto` (step three). */
  if (rep_x == REPEAT_ROUND && tw > 0) {
    double k = floor_d(aw / tw + 0.5), nw;
    nw = aw / (k < 1 ? 1 : k);
    if (rep_y != REPEAT_ROUND && size.h_auto) {
      th = th * nw / tw;
    }
    tw = nw;
  }
  if (rep_y == REPEAT_ROUND && th > 0) {
    double k = floor_d(ah / th + 0.5), nh;
    nh = ah / (k < 1 ? 1 : k);
    if (rep_x != REPEAT_ROUND && size.w_auto) {
      tw = tw * nh / th;
    }
    th = nh;
  }
  /* `cover` of a picture of an extreme ratio is any length: past the range supported a size is the closest supported (CSS Values 4,
     "Numeric Data Types"). */
  tw = tw > SIZE_LIMIT ? SIZE_LIMIT : tw;
  th = th > SIZE_LIMIT ? SIZE_LIMIT : th;
  /* A positioning area of no width or no height still has a picture that a size of its own or `background-size` makes a tile of. */
  if (!(tw > 0 && th > 0)) {
    goto done;
  }

  /* The position: the pair of `background-position`, with an axis a longhand set replaced. */
  basis[0] = (laid[0] ? exact_len[0] : aw) - tw;
  basis[1] = (laid[1] ? exact_len[1] : ah) - th;
  {
    bool xi = !P->position_x || gmark_css_computed_is_initial(style, P->position_x), yi = !P->position_y || gmark_css_computed_is_initial(style, P->position_y);
    if ((r = glaypaint__toks_make(pa, layer_at(gmark_css_computed_root(style, P->position), index, NULL), &pos, &pos_n)) != GLAYPAINT_OK) {
      goto done;
    }
    posn[0].pct = posn[0].len = posn[1].pct = posn[1].len = 0;
    if ((xi || yi) && pos_n > 0) {
      if (!glaypaint__read_position(pos, pos_n, &at, g->zoom, basis, posn) || at != pos_n) {
        r = glaypaint_report_refuse(s->report, "background-position", "5.4.2");
        goto done;
      }
    }
    if (!xi || !yi) {
      if (!xi) {
        if ((r = glaypaint__toks_make(pa, layer_at(gmark_css_computed_root(style, P->position_x), index, NULL), &px_toks, &px_n)) != GLAYPAINT_OK ||
            !glaypaint__read_axis(px_toks, px_n, false, g->zoom, basis[0], &posn[0])) {
          r = r != GLAYPAINT_OK ? r : glaypaint_report_refuse(s->report, "background-position-x", "5.4.2");
          goto done;
        }
      }
      if (!yi) {
        if ((r = glaypaint__toks_make(pa, layer_at(gmark_css_computed_root(style, P->position_y), index, NULL), &py_toks, &py_n)) != GLAYPAINT_OK ||
            !glaypaint__read_axis(py_toks, py_n, true, g->zoom, basis[1], &posn[1])) {
          r = r != GLAYPAINT_OK ? r : glaypaint_report_refuse(s->report, "background-position-y", "5.4.2");
          goto done;
        }
      }
    }
  }
  ox = (laid[0] && rep_x == REPEAT_NONE ? exact_at[0] : origin_area.r.x) + posn[0].pct * basis[0] + posn[0].len;
  oy = (laid[1] && rep_y == REPEAT_NONE ? exact_at[1] : origin_area.r.y) + posn[1].pct * basis[1] + posn[1].len;

  {
    /* `fixed` draws through the viewport's chain; its tiles lie in the viewport's space, the clip in the box's. The clip
       box in the tiles' space is only needed to leave out the tiles that cannot show. */
    double c0x = clip_area.r.x, c1x = c0x + clip_area.r.w, c0y = clip_area.r.y, c1y = c0y + clip_area.r.h;
    if (local) {
      /* The visible part of the box, in the content's space. */
      double vx0 = shown.x, vx1 = vx0 + shown.w, vy0 = shown.y, vy1 = vy0 + shown.h;
      c0x = c0x > vx0 ? c0x : vx0;
      c1x = c1x < vx1 ? c1x : vx1;
      c0y = c0y > vy0 ? c0y : vy0;
      c1y = c1y < vy1 ? c1y : vy1;
      c0x -= g->scroll_dx;
      c1x -= g->scroll_dx;
      c0y -= g->scroll_dy;
      c1y -= g->scroll_dy;
    }
    if (g->cut_to_piece && attach != ATTACH_FIXED && clip_kind != AREA_NOCLIP) {
      c0x = c0x > g->piece.x ? c0x : g->piece.x;
      c1x = c1x < g->piece.x + g->piece.w ? c1x : g->piece.x + g->piece.w;
      c0y = c0y > g->piece.y ? c0y : g->piece.y;
      c1y = c1y < g->piece.y + g->piece.h ? c1y : g->piece.y + g->piece.h;
      if (!(c1x > c0x && c1y > c0y)) {
        goto done; /* the area painted is in other fragments */
      }
    }
    if (attach == ATTACH_FIXED) {
      /* The tiles cover the viewport only as far as the repeat takes them: the viewport rectangle is the area. */
      c0x = origin_area.r.x;
      c1x = c0x + origin_area.r.w;
      c0y = origin_area.r.y;
      c1y = c0y + origin_area.r.h;
      if (rep_x == REPEAT_REPEAT || rep_x == REPEAT_ROUND) {
        c0x = -1.0e6 > c0x ? c0x : c0x;
      }
    }
    xs = pa->allocator.calloc_fn(pa->allocator.ctx, TILES_MAX, sizeof *xs);
    ys = pa->allocator.calloc_fn(pa->allocator.ctx, TILES_MAX, sizeof *ys);
    if (!xs || !ys) {
      r = GLAYPAINT_ERR_OOM;
      goto done;
    }
    /* The repeats of an SVG image are a pixel each at the least, with the whole image in it. Several in a pixel would sum to the same,
       but a wide area would have more of them than TILES_MAX, and stay empty. */
    const bool vector = pic.kind == GLAYPAINT_PIC_SVG;
    const double least = vector ? 0.0 : 1.0;
    if (vector && rep_x == REPEAT_REPEAT && tw < 1.0) {
      tw = 1.0;
      ox = glaypaint__snap(ox);
    }
    if (vector && rep_y == REPEAT_REPEAT && th < 1.0) {
      th = 1.0;
      oy = glaypaint__snap(oy);
    }
    if (!axis_tiles(rep_x, origin_area.r.x, aw, tw, ox, least, laid[0] ? exact_at[0] + exact_len[0] : origin_area.r.x + aw, c0x, c1x, xs, &xn) ||
        !axis_tiles(rep_y, origin_area.r.y, ah, th, oy, least, laid[1] ? exact_at[1] + exact_len[1] : origin_area.r.y + ah, c0y, c1y, ys, &yn)) {
      glaypaint_report_note(s->report, GLAYPAINT_DIAGNOSTIC_LIMIT, 0, "a background has more tiles than a layer may draw");
      r = GLAYPAINT_OK;
      goto done;
    }
    /* One texel repeated both ways is one color: drawn once over the run of tiles, whose edges are whole pixels that abut,
       where a tile each would pass the painter's limit on items. */
    if (pic.kind == GLAYPAINT_PIC_RASTER && pic.iw == 1 && pic.ih == 1 && rep_x == REPEAT_REPEAT && rep_y == REPEAT_REPEAT &&
        xn > 0 && yn > 0) {
      xs[0].b = xs[xn - 1].b;
      ys[0].b = ys[yn - 1].b;
      xn = yn = 1;
    }
    /* Under a map that leaves the tiles' edges between pixels, a tile each would show a seam where two of them cover a part of the
       same pixel: a raster is then drawn as one pattern. */
    if (pic.kind == GLAYPAINT_PIC_RASTER && !on_pixels(fill_map) && xn > 0 && yn > 0 && continuous(rep_x) && continuous(rep_y)) {
      pic.repeat_x = xn > 1;
      pic.repeat_y = yn > 1;
      xs[0].b = xs[xn - 1].b;
      ys[0].b = ys[yn - 1].b;
      yn = xn = 1;
    }
    const bool one = xn == 1 && yn == 1 && !pic.repeat_x && !pic.repeat_y;
    /* Any other picture that is repeated is drawn so by a pattern paint, and a gradient in an area with round corners; a color has no
       tiles to tell apart. So is one SVG image all over such an area, whose edge its outline then covers once; in a square area one is
       drawn as if it were not repeated. One gradient never needs a pattern, which would mix the colors of its two ends in a pixel at its edge. So is an SVG image under any map where its tiles are not whole pixels: drawn at its own size into the
       pixels a tile rounds to, it would leave some of them covered in part. */
    if (pic.kind != GLAYPAINT_PIC_RASTER && pic.kind != GLAYPAINT_PIC_COLOR && xn > 0 && yn > 0 &&
        !(one && !on_pixels(fill_map) && (pic.kind == GLAYPAINT_PIC_GRADIENT || (vector && (local || !needs_clip(s->map, &clip_area))))) &&
        (!on_pixels(fill_map) || (vector && (between_pixels(rep_x, tw, ox) || between_pixels(rep_y, th, oy)))) &&
        continuous(rep_x) && continuous(rep_y) &&
        (rep_x != REPEAT_NONE || rep_y != REPEAT_NONE || (pic.kind == GLAYPAINT_PIC_GRADIENT && needs_clip(s->map, &clip_area)) ||
            (vector && xs[0].a <= c0x && xs[0].b >= c1x && ys[0].a <= c0y && ys[0].b >= c1y && !on_pixels(s->map) && needs_clip(s->map, &clip_area)))) {
      pic.pattern = true;
      xs[0].b = xs[xn - 1].b;
      ys[0].b = ys[yn - 1].b;
      xn = yn = 1; /* one fill of all of them */
    }
    /* The painting area is the clip's box; the clip is pushed through the box's chain. What scrolls shows only through the scrollport, and
       a layer clipped to the content box is cut again at the content's own edge. A square area between pixels is what the tiles are cut to,
       which covers its edges once. */
    if (attach == ATTACH_FIXED || needs_clip(s->map, &clip_area) || (local && needs_clip(s->map, &visible))) {
      /* One picture all over an area with round corners is filled into its outline, which covers a moved edge once. Tiles in one are
         clipped, and their edge is covered twice, as in Chromium (PROBES.md, section 40). */
      if (attach != ATTACH_FIXED && !on_pixels(s->map) && one && xs[0].a <= c0x && xs[0].b >= c1x && ys[0].a <= c0y && ys[0].b >= c1y &&
          (pic.pattern || pic.kind == GLAYPAINT_PIC_RASTER || pic.kind == GLAYPAINT_PIC_GRADIENT) && !(local && (port_moved || clip_kind == AREA_CONTENT))) {
        if (local) {
          /* The scrollport, in the content's space. */
          clip_area = visible;
          clip_area.r.x -= g->scroll_dx;
          clip_area.r.y -= g->scroll_dy;
          for (int k = 0; k < 4; k++) {
            clip_area.ax[k] -= g->scroll_dx;
            clip_area.ay[k] -= g->scroll_dy;
          }
        }
        pic.outline = &clip_area;
        pic.lone = one;
      }
      else {
        if ((r = glaypaint__clip_round_rect(s, s->map, local ? &visible : &clip_area)) != GLAYPAINT_OK) {
          goto done;
        }
        clipped = true;
        if (local && clip_kind == AREA_CONTENT) {
          if ((r = glaypaint__clip_round_rect(s, s->map, &clip_area)) != GLAYPAINT_OK) {
            goto done;
          }
          clipped_twice = true;
        }
      }
    }
    for (size_t j = 0; j < yn; j++) {
      for (size_t i = 0; i < xn; i++) {
        GLAYPAINT_Rect tile;
        tile.x = xs[i].a;
        tile.y = ys[j].a;
        tile.w = xs[i].b - xs[i].a;
        tile.h = ys[j].b - ys[j].a;
        if (!(tile.w > 0 && tile.h > 0)) {
          continue;
        }
        if (attach != ATTACH_FIXED && (tile.x >= c1x || tile.x + tile.w <= c0x || tile.y >= c1y || tile.y + tile.h <= c0y)) {
          continue;
        }
        /* The pattern of a repeated picture is continuous: the browsers sample it at the length and the place of the tile as they
           are, where the tile covers the whole pixels its edges round to. A `round` tile is a fractional length by construction, and
           the other axis follows it when that was `auto`. */
        {
          bool rounded = rep_x == REPEAT_ROUND || rep_y == REPEAT_ROUND;
          bool exact_x = rounded || rep_x == REPEAT_REPEAT, exact_y = rounded || rep_y == REPEAT_REPEAT;
          /* Drawn as one pattern, the tile is still a tile's length: `tile` is what it covers. */
          double pw = exact_x ? tw : tile.w, ph = exact_y ? th : tile.h;
          double px0 = exact_x ? xs[i].x : tile.x, py0 = exact_y ? ys[j].x : tile.y;
          /* An SVG image is laid out in the tile as it is, not as it was rounded, and the picture of it is stretched to the pixels: at
             the rounded size its `viewBox` would be fitted again, and leave a strip at two sides empty. */
          if (pic.kind == GLAYPAINT_PIC_SVG && !pic.pattern) {
            pic.view_w = tw;
            pic.view_h = th;
          }
          cut_long(&tile.x, &tile.w, c0x, c1x);
          cut_long(&tile.y, &tile.h, c0y, c1y);
          if (!clipped || port_moved) {
            cut_to(&tile.x, &tile.w, c0x, c1x);
            cut_to(&tile.y, &tile.h, c0y, c1y);
          }
          r = glaypaint__picture_draw(s, fill_map, &pic, pw, ph, glaypaint__aff_translate(px0, py0), tile, NULL);
        }
        if (r != GLAYPAINT_OK) {
          goto done;
        }
      }
    }
  }
done:
  if (clipped_twice) {
    GLAYPAINT_Result q = glaypaint__clip_pop(s);
    r = r == GLAYPAINT_OK ? q : r;
  }
  if (clipped) {
    GLAYPAINT_Result q = glaypaint__clip_pop(s);
    r = r == GLAYPAINT_OK ? q : r;
  }
  pa->allocator.free_fn(pa->allocator.ctx, xs);
  pa->allocator.free_fn(pa->allocator.ctx, ys);
  if (pos) glaypaint__toks_free(pa, pos);
  if (size_toks) glaypaint__toks_free(pa, size_toks);
  if (px_toks) glaypaint__toks_free(pa, px_toks);
  if (py_toks) glaypaint__toks_free(pa, py_toks);
  glaypaint__picture_release(s, &pic);
  return r;
}

/**
 * A layer whose `background-clip` is `text` (CSS Backgrounds 4): it is painted over the border box into a group of its own, and the
 * group is cut to the text: a second group, composited with the destination-in operator, holds the geometry of the text in opaque
 * black, so that what is left is the layer where there is text and nothing elsewhere.
 */
GLAYPAINT_Result glaypaint__text_clipped(const GLAYPAINT_Surface * s, GLAYPAINT_Result (*paint)(const GLAYPAINT_Surface *, void *), void * arg) {
  return glaypaint__area_clipped(s, s->clip_text, paint, arg);
}

GLAYPAINT_Result glaypaint__area_clipped(const GLAYPAINT_Surface * s, GLAYPAINT_Result (*mask)(void *),
    GLAYPAINT_Result (*paint)(const GLAYPAINT_Surface *, void *), void * arg) {
  GLAYPAINT_GroupEffect e;
  GLAYPAINT_Result r, q;
  memset(&e, 0, sizeof e);
  e.opacity = 1.0;
  e.blend = GSHSCENE_COMPOSITE_SRC_OVER;
  if (!mask) {
    return GLAYPAINT_ERR_INTERNAL; /* every surface that reaches a `text` or `border-area` clip is lent both (surface_make) */
  }
  if ((r = s->count(s->ctx)) != GLAYPAINT_OK || (r = glaypaint__group_push(s->list, &e)) != GLAYPAINT_OK) {
    return r;
  }
  r = paint(s, arg);
  if (r == GLAYPAINT_OK) {
    e.blend = GSHSCENE_COMPOSITE_DEST_IN;
    if ((r = s->count(s->ctx)) == GLAYPAINT_OK && (r = glaypaint__group_push(s->list, &e)) == GLAYPAINT_OK) {
      r = mask(s->ctx);
      q = glaypaint__group_pop(s->list);
      r = r != GLAYPAINT_OK ? r : q;
    }
  }
  q = glaypaint__group_pop(s->list);
  return r != GLAYPAINT_OK ? r : q;
}

typedef struct OneLayer {
  const GLAYPAINT_BoxGeometry * g;
  const GLAYPAINT_LayerIds * ids;
  size_t index;
} OneLayer;

static GLAYPAINT_Result paint_one(const GLAYPAINT_Surface * s, void * arg) {
  const OneLayer * o = arg;
  return draw_one(s, o->g, o->ids, o->index);
}

static GLAYPAINT_Result draw_layer_masked(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GLAYPAINT_LayerIds * ids, size_t index) {
  OneLayer o = {g, ids, index};
  if (!ids->mask && !g->canvas) {
    int clip = read_area(layer_at(gmark_css_computed_root(g->style, ids->clip), index, NULL));
    if (clip == AREA_TEXT) {
      return glaypaint__text_clipped(s, paint_one, &o);
    }
    if (clip == AREA_BORDER_AREA) {
      return glaypaint__area_clipped(s, s->clip_border, paint_one, &o);
    }
    if (clip == AREA_BORDER_AREA_TEXT) {
      return glaypaint__area_clipped(s, s->clip_border_text, paint_one, &o);
    }
  }
  return draw_one(s, g, ids, index);
}

GLAYPAINT_Result glaypaint__draw_layer(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GLAYPAINT_LayerIds * ids, size_t index) {
  return draw_layer_masked(s, g, ids, index);
}

size_t glaypaint__layer_count(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id image) {
  size_t count = 0;
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, image);
  if (v) {
    (void)layer_at(v, 0, &count);
  }
  return count;
}

GLAYPAINT_Result glaypaint__draw_layers(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g) {
  const char * missing = NULL;
  const GLAYPAINT_ImageProps * P = glaypaint__image_props(s->painter, &missing);
  GLAYPAINT_LayerIds ids;
  const GMARK_CSS_Value * bg;
  size_t count = 0;
  GLAYPAINT_Result r;
  if (!P) {
    return missing ? GLAYPAINT_ERR_INVALID : GLAYPAINT_ERR_OOM;
  }
  memset(&ids, 0, sizeof ids);
  ids.image = P->bg_image;
  ids.repeat = P->bg_repeat;
  ids.repeat_x = P->bg_repeat_x;
  ids.repeat_y = P->bg_repeat_y;
  ids.size = P->bg_size;
  ids.position = P->bg_position;
  ids.position_x = P->bg_position_x;
  ids.position_y = P->bg_position_y;
  ids.origin = P->bg_origin;
  ids.clip = P->bg_clip;
  ids.attachment = P->bg_attachment;
  bg = gmark_css_computed_root(g->style, P->bg_image);
  if (!bg) {
    return GLAYPAINT_OK;
  }
  (void)layer_at(bg, 0, &count);
  for (size_t i = count; i-- > 0;) {
    /* A layer with a blend mode is blended with the layers below it and the color, which the box's group holds (lower.c). */
    GSHSCENE_Composite mode = glaypaint__bbm_layer(s->painter, g->style, i);
    GLAYPAINT_GroupEffect e;
    if (mode != GSHSCENE_COMPOSITE_SRC_OVER) {
      memset(&e, 0, sizeof e);
      e.opacity = 1.0;
      e.blend = mode;
      if ((r = s->count(s->ctx)) != GLAYPAINT_OK || (r = glaypaint__group_push(s->list, &e)) != GLAYPAINT_OK) {
        return r;
      }
    }
    r = draw_layer_masked(s, g, &ids, i);
    if (mode != GSHSCENE_COMPOSITE_SRC_OVER) {
      GLAYPAINT_Result p = glaypaint__group_pop(s->list);
      r = r != GLAYPAINT_OK ? r : p;
    }
    if (r != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

/** `object-fit` values. */
enum { FIT_FILL, FIT_CONTAIN, FIT_COVER, FIT_NONE, FIT_SCALE_DOWN };

static int read_fit(const GMARK_CSS_Value * v) {
  static const char * const names[] = {"fill", "contain", "cover", "none", "scale-down"};
  for (int i = 0; i < 5; i++) {
    if (glaypaint__is_keyword(v, names[i])) {
      return i;
    }
  }
  return FIT_FILL;
}

/** The arguments of an `inset()`, up to a `round`: at most four, and 5 for more (an error markup does not make). */
static size_t view_box_args(const GMARK_CSS_Value * v, const GMARK_CSS_Value ** out, size_t n, bool * stop) {
  for (size_t i = 0; i < v->child_count && !*stop; i++) {
    const GMARK_CSS_Value * k = &v->children[i];
    if (k->kind == GMARK_CSS_VAL_LIST) {
      n = view_box_args(k, out, n, stop);
    }
    else if (glaypaint__is_keyword(k, "round")) {
      *stop = true;
    }
    else if (n < 4) {
      out[n++] = k;
    }
    else {
      n = 5;
    }
  }
  return n;
}

/**
 * `object-view-box` (CSS Images 5, 4): markup computes every `<basic-shape-rect>` to the equivalent `inset()`, whose lengths and
 * percentages are of the picture's natural width and height. `view` is the view box, in the picture's own device pixels, and the
 * result says whether there is one: it has no effect without a natural size, which `pic` has here. A view box with no area leaves
 * nothing to draw (`*empty`); layout takes its natural size as zero in the same case.
 */
static bool read_view_box(const GLAYPAINT_BoxGeometry * g, const GLAYPAINT_ImageProps * P, const GLAYPAINT_Picture * pic,
    double view[4]) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(g->style, P->object_view_box);
  const GMARK_CSS_Value * a[4];
  double e[4];
  bool stop = false;
  size_t n;
  while (v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1) {
    v = &v->children[0];
  }
  if (!v || v->kind != GMARK_CSS_VAL_FUNCTION || !v->text.data || v->text.length != 5 || memcmp(v->text.data, "inset", 5) != 0) {
    return false;
  }
  n = view_box_args(v, a, 0, &stop);
  if (n < 1 || n > 4) {
    return false;
  }
  {
    const GMARK_CSS_Value * t = a[0], * r = n > 1 ? a[1] : a[0], * b = n > 2 ? a[2] : a[0], * l = n > 3 ? a[3] : r;
    if (!glaypaint__read_length(t, g->zoom, pic->h, &e[0]) || !glaypaint__read_length(r, g->zoom, pic->w, &e[1]) ||
        !glaypaint__read_length(b, g->zoom, pic->h, &e[2]) || !glaypaint__read_length(l, g->zoom, pic->w, &e[3])) {
      return false;
    }
  }
  view[0] = e[3];
  view[1] = e[0];
  view[2] = pic->w - e[3] - e[1];
  view[3] = pic->h - e[0] - e[2];
  /* A view box of no area is as if there were none: CSS Images 5 leaves the case open, and both pinned browsers ignore it. */
  return view[2] > 0 && view[3] > 0;
}

/**
 * The concrete object size of an SVG document with one natural side or none (`width` alone, a `viewBox` alone), by CSS Images 3, 5.3:
 * a natural side with a ratio gives the other; a ratio alone is the default object size (the content box) contained by the ratio;
 * nothing at all is the default object size. The element's box was sized by layout from the same data, so the two agree.
 */
static void concrete_size(const GLAYPAINT_RoundRect * box, double * w, double * h, double * natural_ratio, bool has_ratio) {
  const bool ratio = has_ratio && *natural_ratio > 0;
  if (*w > 0 && *h > 0) {
    return;
  }
  if (*w > 0 && ratio) {
    *h = *w / *natural_ratio;
  }
  else if (*h > 0 && ratio) {
    *w = *h * *natural_ratio;
  }
  else if (ratio) {
    const bool by_height = box->r.w > box->r.h * *natural_ratio;
    *h = by_height ? box->r.h : box->r.w / *natural_ratio;
    *w = by_height ? box->r.h * *natural_ratio : box->r.w;
  }
  else {
    *w = *w > 0 ? *w : box->r.w;
    *h = *h > 0 ? *h : box->r.h;
    *natural_ratio = *w / *h;
  }
  if (!(*natural_ratio > 0)) {
    *natural_ratio = *w / *h;
  }
}

/** Where `object-fit` and `object-position` put an object of a natural size in the content box `box`, before its edges are snapped. */
static GLAYPAINT_Result place_object(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GLAYPAINT_ImageProps * P,
    const GLAYPAINT_RoundRect * box, double nat_w, double nat_h, double nat_ratio, double * ox, double * oy, double * ow, double * oh) {
  GLAYPAINT_Rect real = box->r;
  GLAYPAINT_Tok * toks = NULL;
  GLAYPAINT_Axis posn[2];
  GLAYPAINT_Result r;
  size_t n = 0, at = 0;
  double basis[2];
  int fit = read_fit(gmark_css_computed_root(g->style, P->object_fit));
  /* The object is sized and placed in the content box as laid out; only its own edges are then rounded, once. */
  if (g->unsnapped.w > 0 && g->unsnapped.h > 0) {
    const double * exact = g->pad_exact;
    real.x += g->unsnapped.x - g->border.r.x + exact[GLAYPAINT_LEFT] - g->pad[GLAYPAINT_LEFT];
    real.y += g->unsnapped.y - g->border.r.y + exact[GLAYPAINT_TOP] - g->pad[GLAYPAINT_TOP];
    real.w += g->unsnapped.w - g->border.r.w - (exact[GLAYPAINT_LEFT] + exact[GLAYPAINT_RIGHT] - g->pad[GLAYPAINT_LEFT] - g->pad[GLAYPAINT_RIGHT]);
    real.h += g->unsnapped.h - g->border.r.h - (exact[GLAYPAINT_TOP] + exact[GLAYPAINT_BOTTOM] - g->pad[GLAYPAINT_TOP] - g->pad[GLAYPAINT_BOTTOM]);
  }
  if (fit == FIT_SCALE_DOWN) {
    /* The smaller of `none` and `contain`. */
    fit = nat_w <= real.w && nat_h <= real.h ? FIT_NONE : FIT_CONTAIN;
  }
  switch (fit) {
    case FIT_NONE:
      *ow = nat_w;
      *oh = nat_h;
      break;
    case FIT_CONTAIN:
    case FIT_COVER: {
      bool by_height = (real.w > real.h * nat_ratio) == (fit == FIT_CONTAIN);
      if (by_height) {
        *oh = real.h;
        *ow = *oh * nat_ratio;
      }
      else {
        *ow = real.w;
        *oh = *ow / nat_ratio;
      }
      break;
    }
    default:
      *ow = real.w;
      *oh = real.h;
      break;
  }
  basis[0] = real.w - *ow;
  basis[1] = real.h - *oh;
  posn[0].pct = posn[1].pct = 0.5;
  posn[0].len = posn[1].len = 0;
  if (!gmark_css_computed_is_initial(g->style, P->object_position)) {
    if ((r = glaypaint__toks_make(s->painter, gmark_css_computed_root(g->style, P->object_position), &toks, &n)) != GLAYPAINT_OK) {
      return r;
    }
    if (!glaypaint__read_position(toks, n, &at, g->zoom, basis, posn)) {
      glaypaint__toks_free(s->painter, toks);
      return glaypaint_report_refuse(s->report, "object-position", "5.4.2");
    }
    glaypaint__toks_free(s->painter, toks);
  }
  *ox = real.x + basis[0] * posn[0].pct + posn[0].len;
  *oy = real.y + basis[1] * posn[1].pct + posn[1].len;
  return GLAYPAINT_OK;
}

/**
 * The SVG document of an `object` or `embed` in the content box `box`: `object-fit` and `object-position` give its viewport as they give
 * a picture its rectangle, the document's natural size being the object's, and the content box clips it.
 */
static GLAYPAINT_Result draw_embedded(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GLAYPAINT_ImageProps * P,
    GLAY_Node element, const GLAYPAINT_RoundRect * box) {
  GLAYPAINT_RoundRect object = *box;
  GLAYPAINT_Result r;
  double w = 0, h = 0, ratio = 0, ox, oy, ow, oh, x1, y1;
  bool found = false;
  if ((r = glaypaint__embedded_natural(s, g->style, element, box, g->zoom, &w, &h, &ratio, &found)) != GLAYPAINT_OK) {
    return r;
  }
  if (!found || !(box->r.w > 0 && box->r.h > 0)) {
    return glaypaint__draw_nested(s, g, element, box, box, g->zoom);
  }
  w *= g->zoom;
  h *= g->zoom;
  concrete_size(box, &w, &h, &ratio, ratio > 0);
  if (!(w > 0 && h > 0)) {
    return GLAYPAINT_OK;
  }
  if ((r = place_object(s, g, P, box, w, h, ratio > 0 ? ratio : w / h, &ox, &oy, &ow, &oh)) != GLAYPAINT_OK) {
    return r;
  }
  x1 = glaypaint__snap(ox + ow);
  y1 = glaypaint__snap(oy + oh);
  object.r.x = glaypaint__snap(ox);
  object.r.y = glaypaint__snap(oy);
  object.r.w = x1 - object.r.x;
  object.r.h = y1 - object.r.y;
  return glaypaint__draw_nested(s, g, element, &object, box, g->zoom);
}

/**
 * A replaced element's picture (CSS Images 3, 5.5): the concrete object size from `object-fit`, the object placed in the content
 * box by `object-position`, and everything outside the content box clipped.
 */
/** Whether the element asks for paint containment (CSS Containment 2): `contain` names `paint`, or a keyword that holds it. */
static bool paint_contained(const GMARK_CSS_Value * v) {
  if (v && v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      if (paint_contained(&v->children[i])) {
        return true;
      }
    }
    return false;
  }
  return v && (glaypaint__is_keyword(v, "paint") || glaypaint__is_keyword(v, "strict") || glaypaint__is_keyword(v, "content"));
}

GLAYPAINT_Result glaypaint__replaced_clip(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, GLAYPAINT_RoundRect * cut, bool * clips) {
  const GMARK_CSS_Registry * registry = s->painter->registry;
  static const char * const overflow[2] = {"overflow-x", "overflow-y"};
  static const char * const margins[4] = {"overflow-clip-margin-top", "overflow-clip-margin-right", "overflow-clip-margin-bottom", "overflow-clip-margin-left"};
  bool out[2];
  area_of(s, g, AREA_CONTENT, false, cut);
  *clips = true;
  for (int i = 0; i < 2; i++) {
    /* The user agent's style for a replaced element cuts it to its content box: only a declaration that says `visible` lets it out. */
    const GMARK_CSS_Property_Id id = gmark_css_registry_find_property(registry, overflow[i], strlen(overflow[i]));
    out[i] = id && gmark_css_computed_specified(g->style, id, NULL) && glaypaint__is_keyword(gmark_css_computed_root(g->style, id), "visible");
  }
  const GMARK_CSS_Property_Id contain = gmark_css_registry_find_property(registry, "contain", strlen("contain"));
  if (contain && paint_contained(gmark_css_computed_root(g->style, contain))) {
    /* Paint containment cuts at the overflow clip edge whatever `overflow` says (CSS Overflow 4, `overflow-clip-margin`). */
    double edge[4] = {0, 0, 0, 0};
    int box = AREA_PADDING;
    bool given = false;
    for (int side = 0; side < 4; side++) {
      const GMARK_CSS_Property_Id id = gmark_css_registry_find_property(registry, margins[side], strlen(margins[side]));
      const GMARK_CSS_Value * v = id ? gmark_css_computed_root(g->style, id) : NULL;
      const size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
      for (size_t k = 0; v && k < n; k++) {
        const GMARK_CSS_Value * word = v->kind == GMARK_CSS_VAL_LIST ? &v->children[k] : v;
        if (glaypaint__is_keyword(word, "content-box") || glaypaint__is_keyword(word, "border-box") || glaypaint__is_keyword(word, "padding-box")) {
          box = glaypaint__is_keyword(word, "content-box") ? AREA_CONTENT : glaypaint__is_keyword(word, "border-box") ? AREA_BORDER : AREA_PADDING;
          given = true;
        }
        else if (!glaypaint__read_length(word, g->zoom, 0, &edge[side])) {
          return GLAYPAINT_ERR_INTERNAL;
        }
      }
    }
    if (given || edge[0] != 0 || edge[1] != 0 || edge[2] != 0 || edge[3] != 0) {
      area_of(s, g, box, false, cut);
      const double width = cut->r.w, height = cut->r.h;
      for (int k = 0; k < 4; k++) {
        if (cut->c[k].rx > 0 && cut->c[k].ry > 0) {
          const double ox = edge[k == GLAYPAINT_TL || k == GLAYPAINT_BL ? GMARK_CSS_SIDE_LEFT : GMARK_CSS_SIDE_RIGHT];
          const double oy = edge[k == GLAYPAINT_TL || k == GLAYPAINT_TR ? GMARK_CSS_SIDE_TOP : GMARK_CSS_SIDE_BOTTOM];
          const double coverage = width > 0 && height > 0 ? 2 * (cut->c[k].rx / width < cut->c[k].ry / height ? cut->c[k].rx / width : cut->c[k].ry / height) : 0;
          cut->c[k].rx = glaypaint__adjusted_radius(coverage, cut->c[k].rx, ox);
          cut->c[k].ry = glaypaint__adjusted_radius(coverage, cut->c[k].ry, oy);
        }
      }
      cut->r.x -= edge[GMARK_CSS_SIDE_LEFT];
      cut->r.y -= edge[GMARK_CSS_SIDE_TOP];
      cut->r.w += edge[GMARK_CSS_SIDE_LEFT] + edge[GMARK_CSS_SIDE_RIGHT];
      cut->r.h += edge[GMARK_CSS_SIDE_TOP] + edge[GMARK_CSS_SIDE_BOTTOM];
    }
    return GLAYPAINT_OK;
  }
  if (out[0] || out[1]) {
    /* An axis let out is cut nowhere, and then the corners are square (CSS Overflow 3, 3.1). */
    const double far = 1 << 22;
    memset(cut->c, 0, sizeof cut->c);
    cut->shaped = false;
    if (out[0]) {
      cut->r.x = -far;
      cut->r.w = 2 * far;
    }
    if (out[1]) {
      cut->r.y = -far;
      cut->r.h = 2 * far;
    }
    *clips = !(out[0] && out[1]);
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__draw_replaced(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, GLAY_Node element, int pseudo,
    size_t content_image, const GMARK_CSS_Computed_Style * content_style) {
  const char * missing = NULL;
  const GLAYPAINT_ImageProps * P = glaypaint__image_props(s->painter, &missing);
  const GLAYPAINT_Content * content = s->painter->content;
  GLAYPAINT_ContentImage ci;
  GLAYPAINT_Picture pic;
  GLAYPAINT_RoundRect box;
  GLAYPAINT_Result r;
  bool found = false, clipped = false;
  double ow, oh, ox, oy, view[4] = {0, 0, 0, 0}, nat_w, nat_h, nat_ratio;
  bool vb_ok;
  const GMARK_CSS_Value * generated;
  if (!P) {
    return GLAYPAINT_ERR_INVALID;
  }
  if ((!content || !content->replaced || content->size < offsetof(GLAYPAINT_Content, replaced) + sizeof content->replaced) &&
      !glaypaint__nested_replaced(s, element)) {
    glaypaint_report_note(s->report, GLAYPAINT_DIAGNOSTIC_MISSING, 0, "a replaced element has no content table to ask");
    return GLAYPAINT_OK;
  }
  memset(&pic, 0, sizeof pic);
  if (pseudo == 0 && glaypaint__nested_replaced(s, element)) {
    area_of(s, g, AREA_CONTENT, false, &box);
    return draw_embedded(s, g, P, element, &box);
  }
  generated = glaypaint__generated_image(P, content_style, pseudo, content_image);
  if (generated) {
    /* The anonymous replaced box layout made for a marker image or for a generated image shows the image the style holds, which the
       content table is asked for as it is for any CSS image (`url()` through its `image` callback), and not for the box. */
    if ((r = glaypaint__picture_resolve(s, content_style, g->zoom, generated, &pic)) != GLAYPAINT_OK) {
      return r;
    }
  }
  else {
    memset(&ci, 0, sizeof ci);
    ci.size = sizeof ci;
    ci.animation = glaypaint__animation_of(s, g->style);
    if ((r = content->replaced(content->user, element, pseudo, &ci, &found)) != GLAYPAINT_OK) {
      return r;
    }
    if (!found) {
      glaypaint_report_note(s->report, GLAYPAINT_DIAGNOSTIC_MISSING, 0, "the content table has no picture for a replaced element");
      return GLAYPAINT_OK;
    }
    if ((r = glaypaint__picture_from_content(s, g->style, g->zoom, &ci, &pic)) != GLAYPAINT_OK) {
      return r;
    }
  }
  if (pic.kind == GLAYPAINT_PIC_NONE) {
    return GLAYPAINT_OK;
  }
  /* A view box has no effect on a picture that lacks a natural width or a natural height (CSS Images 5, 4). */
  const bool natural_sides = pic.w > 0 && pic.h > 0;
  area_of(s, g, AREA_CONTENT, false, &box);
  if (!(pic.w > 0 && pic.h > 0) && glaypaint__picture_source(&pic)->kind == GLAYPAINT_PIC_GRADIENT && box.r.w > 0 && box.r.h > 0) {
    /* A gradient has no natural size, so its concrete object size is the default object size, which layout set to the box (the marker
       image's 1em square): the picture is as large as the content box and has its ratio (CSS Images 3, 5.3). */
    pic.w = box.r.w;
    pic.h = box.r.h;
    pic.ratio = box.r.w / box.r.h;
  }
  if (!(box.r.w > 0 && box.r.h > 0)) {
    /* A cross-fade has the weighted natural size of its images, which layout asks the caller for: an empty box for one with a size is a caller
       whose `image` callback does not measure it, and nothing drawn would hide that. */
    r = generated && pic.kind == GLAYPAINT_PIC_CROSSFADE && (pic.has_w || pic.has_h)
        ? glaypaint_report_refuse(s->report, "content: cross-fade() without a size from layout's image callback", "5.4.2")
        : GLAYPAINT_OK;
    glaypaint__picture_release(s, &pic);
    return r;
  }
  if (pic.kind == GLAYPAINT_PIC_SVG) {
    concrete_size(&box, &pic.w, &pic.h, &pic.ratio, pic.has_ratio);
  }
  if (!(pic.w > 0 && pic.h > 0)) {
    glaypaint__picture_release(s, &pic);
    return GLAYPAINT_OK;
  }
  /* The view box replaces the picture's natural size and ratio for object-fit and object-position; the whole picture is then drawn
     scaled so that the view box fills the object rectangle (CSS Images 5, 4). */
  vb_ok = natural_sides && !gmark_css_computed_is_initial(g->style, P->object_view_box) && read_view_box(g, P, &pic, view);
  if (vb_ok) {
    nat_w = view[2];
    nat_h = view[3];
    nat_ratio = view[2] / view[3];
  }
  else {
    nat_w = pic.w;
    nat_h = pic.h;
    nat_ratio = pic.ratio;
  }
  if ((r = place_object(s, g, P, &box, nat_w, nat_h, nat_ratio, &ox, &oy, &ow, &oh)) != GLAYPAINT_OK) {
    glaypaint__picture_release(s, &pic);
    return r;
  }
  /* The object's edges are put on device pixels, as the boxes' are: it covers the pixels its edges round to. */
  {
    double x1 = glaypaint__snap(ox + ow), y1 = glaypaint__snap(oy + oh);
    /* An SVG image is drawn at the size the object has and then fitted to those pixels, so that its `preserveAspectRatio` leaves
       no strip at an edge that rounding alone made. */
    /* Under a view box the document keeps the viewport of its concrete object size and what is drawn is scaled: it is the picture that
       the view box is a part of, and lowering it at the scaled size would move what is placed in the viewport. */
    pic.view_w = vb_ok ? pic.w : ow;
    pic.view_h = vb_ok ? pic.h : oh;
    ox = glaypaint__snap(ox);
    oy = glaypaint__snap(oy);
    ow = x1 - ox;
    oh = y1 - oy;
  }
  if (!(ow > 0 && oh > 0)) {
    glaypaint__picture_release(s, &pic);
    return GLAYPAINT_OK;
  }
  /* What shows of it: by default the content box, as the `overflow: clip` of the user agent's style for replaced elements; what is drawn
     is cut to that below, too. */
  GLAYPAINT_RoundRect cut;
  bool clips = false;
  if ((r = glaypaint__replaced_clip(s, g, &cut, &clips)) != GLAYPAINT_OK) {
    glaypaint__picture_release(s, &pic);
    return r;
  }
  if (clips && needs_clip(s->map, &cut)) {
    if ((r = glaypaint__clip_round_rect(s, s->map, &cut)) != GLAYPAINT_OK) {
      glaypaint__picture_release(s, &pic);
      return r;
    }
    clipped = true;
  }
  {
    /* Only the picture itself is drawn: the part of the content box it covers. */
    GLAYPAINT_Rect region = cut.r;
    double x1 = region.x + region.w, y1 = region.y + region.h;
    if (ox > region.x) region.x = ox;
    if (oy > region.y) region.y = oy;
    if (ox + ow < x1) x1 = ox + ow;
    if (oy + oh < y1) y1 = oy + oh;
    region.w = x1 - region.x;
    region.h = y1 - region.y;
    if (vb_ok) {
      /* The picture keeps its place and size relative to the view box: scaled by how much the view box grew, and moved so that the view
         box's corner is at the object's. The view box does not clip it: what lies beyond the view box is seen up to the content box. */
      double sx = ow / view[2], sy = oh / view[3];
      double px0 = ox - view[0] * sx, py0 = oy - view[1] * sy, px1 = px0 + pic.w * sx, py1 = py0 + pic.h * sy;
      double rx0 = cut.r.x > px0 ? cut.r.x : px0, ry0 = cut.r.y > py0 ? cut.r.y : py0;
      double rx1 = cut.r.x + cut.r.w < px1 ? cut.r.x + cut.r.w : px1, ry1 = cut.r.y + cut.r.h < py1 ? cut.r.y + cut.r.h : py1;
      region.x = rx0;
      region.y = ry0;
      region.w = rx1 - rx0;
      region.h = ry1 - ry0;
      r = glaypaint__picture_draw(s, s->map, &pic, pic.w * sx, pic.h * sy, glaypaint__aff_translate(px0, py0), region, NULL);
    }
    else {
      r = glaypaint__picture_draw(s, s->map, &pic, ow, oh, glaypaint__aff_translate(ox, oy), region, NULL);
    }
  }
  if (clipped) {
    GLAYPAINT_Result r2 = glaypaint__clip_pop(s);
    if (r == GLAYPAINT_OK) {
      r = r2;
    }
  }
  glaypaint__picture_release(s, &pic);
  return r;
}
