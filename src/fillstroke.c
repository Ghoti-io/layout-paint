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
 * The fill and stroke of a run of HTML text. CSS Fill and Stroke 3 gives the properties; no pinned browser applies them to
 * HTML text, so the pixel cases are analytic (tools/pixels/reference.py). `-webkit-text-stroke` is what both browsers draw.
 *
 * The readings of places the drafts leave open are in documentation/design.md, "Fill and stroke of text".
 */

#include <math.h>
#include <ghoti.io/layout-paint/macros.h>

#include "fillstroke.h"
#include "group.h"

#include <ghoti.io/shape-geometry/curve.h>
#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-scene/glyph.h>
#include <ghoti.io/shape-scene/stroke.h>

#include <string.h>

/** Where the width of a layer is kept in a computed list: the value at `i`, a single value being every one. */
static const GMARK_CSS_Value * item_at(const GMARK_CSS_Value * v, size_t i, size_t * count) {
  if (v && v->kind == GMARK_CSS_VAL_LIST && v->separator == GMARK_CSS_SEP_COMMA && v->child_count) {
    if (count) {
      *count = v->child_count;
    }
    return &v->children[i % v->child_count];
  }
  if (count) {
    *count = v ? 1 : 0;
  }
  return v;
}

static size_t count_of(const GMARK_CSS_Value * v) {
  size_t n = 0;
  (void)item_at(v, 0, &n);
  return n;
}

static const GMARK_CSS_Value * value_of(const GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id) {
  (void)t;
  return gmark_css_computed_root(style, id);
}

static bool is_initial(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id) {
  bool initial = true;
  return gmark_css_computed_is_initial_status(style, id, &initial) == GMARK_CSS_OK && initial;
}

/** A color of `property`; a color the painter cannot give numbers to is refused and transparent. */
static GLAYPAINT_Result color_of(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property,
    const GMARK_CSS_Value * v, double rgba[4]) {
  GLAYPAINT_ColorKind k = glaypaint__read_forced(t->h.painter, NULL, style, property, v, rgba);
  if (k == GLAYPAINT_COLOR_OK) {
    return GLAYPAINT_OK;
  }
  rgba[0] = rgba[1] = rgba[2] = rgba[3] = 0;
  return k == GLAYPAINT_COLOR_UNRESOLVED ? t->h.refuse(t->h.user, "color-space", "5.7.1") : GLAYPAINT_ERR_INTERNAL;
}

/** The percentage basis of `stroke-width` and the dashes: "the geometric mean of the viewport width and height", in CSS px. */
static double viewport_basis(const GLAYPAINT_Text * t) {
  return glaypaint__sqrt(t->h.viewport_w * t->h.viewport_h);
}

/** A `<length-percentage>` or `<line-width>` in device px; false where it cannot be read. */
static bool length_of(const GLAYPAINT_Text * t, const GMARK_CSS_Value * v, double zoom, double * out) {
  if (!v) {
    return false;
  }
  if (v->kind == GMARK_CSS_VAL_PERCENTAGE && !(v->flags & GMARK_CSS_VFLAG_MATH)) {
    *out = v->number / 100.0 * viewport_basis(t) * t->h.dpr;
    return true;
  }
  if (v->kind == GMARK_CSS_VAL_NUMBER && !(v->flags & GMARK_CSS_VFLAG_MATH)) {
    *out = v->number * zoom * t->h.dpr;
    return true;
  }
  /* A calculation's percentage is of the same basis, which is in CSS px as the lengths in it are before zoom. */
  return glaypaint__read_length(v, zoom, t->h.dpr, viewport_basis(t) * t->h.dpr, out);
}

static bool has_word(const GMARK_CSS_Value * v, const char * word) {
  if (!v) {
    return false;
  }
  if (v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      if (has_word(&v->children[i], word)) {
        return true;
      }
    }
    return false;
  }
  return glaypaint__is_keyword(v, word);
}

/** `paint-order`: whether the stroke is named before the fill (what is not named follows in the normal order, fill first). */
static bool stroke_before_fill(const GMARK_CSS_Value * v) {
  if (!v) {
    return false;
  }
  if (v->kind != GMARK_CSS_VAL_LIST) {
    return glaypaint__is_keyword(v, "stroke");
  }
  for (size_t i = 0; i < v->child_count; i++) {
    if (glaypaint__is_keyword(&v->children[i], "fill")) {
      return false;
    }
    if (glaypaint__is_keyword(&v->children[i], "stroke")) {
      return true;
    }
  }
  return false;
}

static const GMARK_CSS_Value * stroke_image_at(const GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, const GLAYPAINT_TextPaint * p,
    size_t layer) {
  size_t lead = p->layers - p->images;
  if (layer < lead) {
    return NULL;
  }
  const GMARK_CSS_Value * v = item_at(value_of(t, style, t->p.stroke_image), layer - lead, NULL);
  return v && !glaypaint__is_keyword(v, "none") ? v : NULL;
}

/** The color of stroke layer `layer`: the lists are aligned from the end, the front of the shorter one transparent. */
static GLAYPAINT_Result stroke_color_at(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, const GLAYPAINT_TextPaint * p, size_t layer,
    double rgba[4]) {
  size_t lead = p->layers - p->colors;
  rgba[0] = rgba[1] = rgba[2] = rgba[3] = 0;
  if (layer < lead) {
    return GLAYPAINT_OK;
  }
  return color_of(t, style, t->p.stroke_color, item_at(value_of(t, style, t->p.stroke_color), layer - lead, NULL), rgba);
}

static double stroke_width_at(const GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, size_t layer) {
  double w = 0;
  if (!length_of(t, item_at(value_of(t, style, t->p.stroke_width), layer, NULL), gmark_css_computed_effective_zoom(style), &w) || !(w > 0)) {
    return 0;
  }
  return w;
}

static GLAYPAINT_Result read_join(GLAYPAINT_Text * t, const GMARK_CSS_Value * v, GSHSCENE_Stroke_Style * s) {
  /* [ crop | arcs | miter ] || [ bevel | round | fallback ]: an omitted first part is `crop`, an omitted second `fallback`. */
  const bool arcs = has_word(v, "arcs"), miter = has_word(v, "miter"), bevel = has_word(v, "bevel"), round = has_word(v, "round");
  if (!arcs && !miter) {
    s->join = round ? GSHSCENE_STROKE_JOIN_ROUND : GSHSCENE_STROKE_JOIN_BEVEL;
  }
  else if (round) {
    if (s->miter_limit > 1.0) {
      /* A corner cut at the limit and then rounded: the scene has no such join. */
      return t->h.refuse(t->h.user, "stroke-linejoin", "5.12.1");
    }
    s->join = GSHSCENE_STROKE_JOIN_ROUND;
  }
  else if (arcs) {
    s->join = GSHSCENE_STROKE_JOIN_ARCS;
    if (!bevel) {
      /* `arcs fallback` falls back to a bevel past the limit; the scene's arcs join is clipped there. */
      return t->h.refuse(t->h.user, "stroke-linejoin", "5.12.1");
    }
  }
  else {
    s->join = bevel ? GSHSCENE_STROKE_JOIN_MITER_CLIP : GSHSCENE_STROKE_JOIN_MITER;
  }
  return GLAYPAINT_OK;
}

static GLAYPAINT_Result read_geometry(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, GLAYPAINT_TextPaint * p) {
  GSHSCENE_Stroke_Style * s = &p->stroke;
  const double zoom = gmark_css_computed_effective_zoom(style);
  const GMARK_CSS_Value * v;
  GLAYPAINT_Result r;
  v = value_of(t, style, t->p.stroke_miterlimit);
  if (v && v->kind == GMARK_CSS_VAL_NUMBER) {
    s->miter_limit = v->number < 1.0 ? 1.0 : v->number > 65536.0 ? 65536.0 : v->number;
  }
  v = value_of(t, style, t->p.stroke_linecap);
  s->cap = glaypaint__is_keyword(v, "round") ? GSHSCENE_STROKE_CAP_ROUND : glaypaint__is_keyword(v, "square") ? GSHSCENE_STROKE_CAP_SQUARE : GSHSCENE_STROKE_CAP_BUTT;
  v = value_of(t, style, t->p.stroke_align);
  if (glaypaint__is_keyword(v, "inset")) {
    /* "The stroke-linejoin property must be ignored", "stroke-miterlimit has no effect": the inset edge is the outline's offset, sharp. */
    s->alignment = GSHSCENE_STROKE_ALIGN_INSIDE;
    s->join = GSHSCENE_STROKE_JOIN_MITER;
    s->miter_limit = 65536.0;
  }
  else {
    s->alignment = glaypaint__is_keyword(v, "outset") ? GSHSCENE_STROKE_ALIGN_OUTSIDE : GSHSCENE_STROKE_ALIGN_CENTER;
    if ((r = read_join(t, value_of(t, style, t->p.stroke_linejoin), s)) != GLAYPAINT_OK) {
      return r;
    }
  }
  v = value_of(t, style, t->p.stroke_dasharray);
  if (v && !glaypaint__is_keyword(v, "none")) {
    const size_t n = v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
    size_t at = 0;
    if (n > 4096) {
      return GLAYPAINT_ERR_LIMIT;
    }
    p->dashes = t->h.painter->allocator.calloc_fn(t->h.painter->allocator.ctx, n ? n : 1, sizeof *p->dashes);
    if (!p->dashes) {
      return GLAYPAINT_ERR_OOM;
    }
    for (size_t i = 0; i < n; i++) {
      double d = 0;
      if (length_of(t, v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v, zoom, &d)) {
        p->dashes[at++] = d > 0 ? d : 0; /* a calculation below 0 is clamped, as every length that may not be negative is */
      }
    }
    s->dash_count = at;
    s->dashes = p->dashes;
    if (at) {
      double offset = 0;
      if (length_of(t, value_of(t, style, t->p.stroke_dashoffset), zoom, &offset)) {
        s->dash_offset = offset;
      }
      /* Corner dashes and justification need the lengths of the glyphs' segments, which the scene's dashing does not give. */
      if (!glaypaint__is_keyword(value_of(t, style, t->p.stroke_dash_corner), "none")) {
        return t->h.refuse(t->h.user, "stroke-dash-corner", "5.12.1");
      }
      if (!glaypaint__is_keyword(value_of(t, style, t->p.stroke_dash_justify), "none")) {
        return t->h.refuse(t->h.user, "stroke-dash-justify", "5.12.1");
      }
    }
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__textpaint_read(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, GLAYPAINT_TextPaint * p) {
  const GMARK_CSS_Value * v;
  GLAYPAINT_Result r;
  double w = 0;
  memset(p, 0, sizeof *p);
  p->fill_opacity = p->stroke_opacity = 1.0;
  if (!style) {
    return GLAYPAINT_OK;
  }
  gshscene_stroke_style_init(&p->stroke);
  v = value_of(t, style, t->p.fill_image);
  p->fill_images = v && !is_initial(style, t->p.fill_image) && !(count_of(v) == 1 && glaypaint__is_keyword(item_at(v, 0, NULL), "none"));
  v = value_of(t, style, t->p.fill_opacity);
  if (v && v->kind == GMARK_CSS_VAL_NUMBER) {
    p->fill_opacity = v->number < 0 ? 0 : v->number > 1 ? 1 : v->number;
  }
  v = value_of(t, style, t->p.stroke_opacity);
  if (v && v->kind == GMARK_CSS_VAL_NUMBER) {
    p->stroke_opacity = v->number < 0 ? 0 : v->number > 1 ? 1 : v->number;
  }
  if (!is_initial(style, t->p.text_stroke_width) && length_of(t, value_of(t, style, t->p.text_stroke_width),
          gmark_css_computed_effective_zoom(style), &w) && w > 0) {
    p->legacy_width = w;
    p->layers = 1;
    if ((r = color_of(t, style, t->p.text_stroke_color, value_of(t, style, t->p.text_stroke_color), p->legacy_rgba)) != GLAYPAINT_OK) {
      return r;
    }
    p->stroke_visible = p->legacy_rgba[3] > 0;
  }
  else if (!is_initial(style, t->p.stroke_color) || !is_initial(style, t->p.stroke_image)) {
    p->images = count_of(value_of(t, style, t->p.stroke_image));
    p->colors = count_of(value_of(t, style, t->p.stroke_color));
    p->layers = p->images > p->colors ? p->images : p->colors;
    for (size_t i = 0; i < p->layers && !p->stroke_visible; i++) {
      double c[4];
      if (stroke_width_at(t, style, i) <= 0) {
        continue;
      }
      if ((r = stroke_color_at(t, style, p, i, c)) != GLAYPAINT_OK) {
        return r;
      }
      p->stroke_visible = c[3] > 0 || stroke_image_at(t, style, p, i);
    }
    p->stroke_visible = p->stroke_visible && p->stroke_opacity > 0;
    if (p->stroke_visible && (r = read_geometry(t, style, p)) != GLAYPAINT_OK) {
      return r;
    }
  }
  p->stroke_first = stroke_before_fill(value_of(t, style, t->p.paint_order));
  p->active = p->stroke_visible || p->fill_images || p->fill_opacity < 1.0;
  return GLAYPAINT_OK;
}

void glaypaint__textpaint_free(GLAYPAINT_Text * t, GLAYPAINT_TextPaint * p) {
  if (p->dashes) {
    t->h.painter->allocator.free_fn(t->h.painter->allocator.ctx, p->dashes);
  }
  p->dashes = NULL;
}

/* ---- the areas ------------------------------------------------------------------------------------------------- */

/** The bounds of a box under a map. */
static void map_bounds(TAff m, const double in[4], double out[4]) {
  out[0] = out[1] = 1e300;
  out[2] = out[3] = -1e300;
  for (int k = 0; k < 4; k++) {
    const double x = in[k & 1 ? 2 : 0], y = in[k & 2 ? 3 : 1];
    const double mx = m.a * x + m.c * y + m.e, my = m.b * x + m.d * y + m.f;
    out[0] = mx < out[0] ? mx : out[0];
    out[1] = my < out[1] ? my : out[1];
    out[2] = mx > out[2] ? mx : out[2];
    out[3] = my > out[3] ? my : out[3];
  }
}

/**
 * The map from the local device px of chain `from` to that of chain `to`: what is under `from` (scrolled or transformed) in the
 * coordinates of `to`. False where `to` is flattened to nothing, and nothing under it can be placed.
 */
static bool relative_map(const GLAYPAINT_Text * t, size_t from, size_t to, TAff * out) {
  double m[6], n[6];
  if (from == to) {
    *out = (TAff){1, 0, 0, 1, 0, 0};
    return true;
  }
  t->h.node_map(t->h.user, from, m);
  t->h.node_map(t->h.user, to, n);
  const double det = n[0] * n[3] - n[1] * n[2];
  if (!(fabs(det) > 1e-12)) {
    return false;
  }
  const double e = m[4] - n[4], f = m[5] - n[5];
  out->a = (n[3] * m[0] - n[2] * m[1]) / det;
  out->b = (n[0] * m[1] - n[1] * m[0]) / det;
  out->c = (n[3] * m[2] - n[2] * m[3]) / det;
  out->d = (n[0] * m[3] - n[1] * m[2]) / det;
  out->e = (n[3] * e - n[2] * f) / det;
  out->f = (n[0] * f - n[1] * e) / det;
  return true;
}

static void join_bounds(double into[4], const double b[4]) {
  into[0] = b[0] < into[0] ? b[0] : into[0];
  into[1] = b[1] < into[1] ? b[1] : into[1];
  into[2] = b[2] > into[2] ? b[2] : into[2];
  into[3] = b[3] > into[3] ? b[3] : into[3];
}

/** The widest stroke the run draws (device px), and the reach of its joins past the outline as a factor of that width. */
static double widest(const GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GMARK_CSS_Computed_Style * style, double * reach) {
  double w = p->legacy_width;
  const double miter = p->stroke.join == GSHSCENE_STROKE_JOIN_BEVEL || p->stroke.join == GSHSCENE_STROKE_JOIN_ROUND ? 1.0 : p->stroke.miter_limit;
  if (!w) {
    for (size_t i = 0; i < p->layers; i++) {
      const double x = stroke_width_at(t, style, i);
      w = x > w ? x : w;
    }
  }
  *reach = p->stroke.alignment == GSHSCENE_STROKE_ALIGN_INSIDE ? 0.0 : (p->stroke.alignment == GSHSCENE_STROKE_ALIGN_OUTSIDE ? 1.0 : 0.5) * (miter > 1.5 ? miter : 1.5);
  return w;
}

/**
 * What the run's outlines cover, in run space, grown by `grow` on every side (run space units). Empty (0) when the run has no outline.
 */
static GLAYPAINT_Result run_box(const GLAYPAINT_PaintedRun * run, double grow, double box[4], bool * some) {
  GSHGEOM_Path * path = NULL;
  *some = false;
  if (gshscene_glyph_run_centerline(run->run, NULL, NULL, &path, NULL) != GSHSCENE_OK) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  {
    GSHGEOM_Bounds b;
    if (gshgeom_path_bounds(path, &b) != GSHGEOM_OK) {
      gshgeom_path_destroy(path);
      return GLAYPAINT_ERR_INTERNAL;
    }
    if (!b.empty) {
      box[0] = b.min.x - grow;
      box[1] = b.min.y - grow;
      box[2] = b.max.x + grow;
      box[3] = b.max.y + grow;
      *some = true;
    }
  }
  gshgeom_path_destroy(path);
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__textpaint_measure(GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GLAYPAINT_PaintedRun * run) {
  double grow = run->bold / 2, box[4], page[4];
  bool some;
  GLAYPAINT_Result r;
  if (t->measure_stroke && p && p->stroke_visible) {
    /* The stroke's outset: half the width, the whole of it outside, none inside. A miter past a right angle reaches farther, which
       the box of glyphs' outlines, where the corners are, does not show. */
    double reach;
    const double w = widest(t, p, run->glyphs->paint_style, &reach);
    grow += p->stroke.alignment == GSHSCENE_STROKE_ALIGN_INSIDE ? 0 : p->stroke.alignment == GSHSCENE_STROKE_ALIGN_OUTSIDE ? w : w / 2;
  }
  if ((r = run_box(run, grow, box, &some)) != GLAYPAINT_OK || !some) {
    return r;
  }
  map_bounds(run->local, box, page);
  TAff to_owner;
  if (relative_map(t, run->glyphs->node, t->measured_node, &to_owner)) {
    const double in_run[4] = {page[0], page[1], page[2], page[3]};
    map_bounds(to_owner, in_run, page);
    page[0] += t->measure_shift[0];
    page[2] += t->measure_shift[0];
    page[1] += t->measure_shift[1];
    page[3] += t->measure_shift[1];
    join_bounds(t->measured, page);
  }
  return GLAYPAINT_OK;
}

/**
 * The positioning area of `fill-origin` or `stroke-origin` for the run's box: the nearest element that does not say `match-parent`
 * gives it, and with none it is the initial containing block. It is a rectangle in the device px of the chain `*node`, the one the
 * element is painted in: text scrolled or transformed below the element moves over an image that stays with the element, as it moves
 * over the element's background. False with a refusal where the painter cannot say.
 */
static GLAYPAINT_Result area_of(GLAYPAINT_Text * t, const GLAYPAINT_PaintedRun * run, bool stroke, double area[4], size_t * node,
    bool * ok) {
  const GMARK_CSS_Property_Id origin = stroke ? t->p.stroke_origin : t->p.fill_origin;
  const GMARK_CSS_Property_Id brk = stroke ? t->p.stroke_break : t->p.fill_break;
  const char * name = stroke ? "stroke-origin" : "fill-origin";
  const GLAY_Box * owner = NULL;
  const GMARK_CSS_Computed_Style * style = NULL;
  const GMARK_CSS_Value * v = NULL;
  *ok = false;
  if (!run->glyphs->box) {
    return t->h.refuse(t->h.user, stroke ? "stroke-image" : "fill-image", "5.12.1");
  }
  for (const GLAY_Box * b = run->glyphs->box; b; b = glay_box_parent(b)) {
    const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
    if (!s || glay_box_anonymous(b) || glay_box_text_source(b, NULL, NULL)) {
      continue;
    }
    v = gmark_css_computed_root(s, origin);
    if (!glaypaint__is_keyword(v, "match-parent")) {
      owner = b;
      style = s;
      break;
    }
  }
  if (!owner) {
    *node = 0;
    area[0] = area[1] = 0;
    area[2] = t->h.viewport_w * t->h.dpr;
    area[3] = t->h.viewport_h * t->h.dpr;
    *ok = true;
    return GLAYPAINT_OK;
  }
  const bool clone = glaypaint__is_keyword(gmark_css_computed_root(style, brk), "clone");
  const bool slice = glaypaint__is_keyword(gmark_css_computed_root(style, brk), "slice");
  const bool stroke_box = glaypaint__is_keyword(v, "stroke-box");
  if (stroke_box || glaypaint__is_keyword(v, "fill-box")) {
    GLAYPAINT_Result r;
    GLAYPAINT_BoxRects own = {0};
    /* `slice`: the text is taken as it would stand in one line, and the area moved to where this line's piece of it is. */
    if (!t->h.box_rects(t->h.user, owner, slice ? run->glyphs->line : NULL, &own)) {
      own.node = run->glyphs->node;
      own.whole[0] = own.whole[1] = 0;
    }
    *node = own.node;
    t->measured_node = *node;
    t->measured[0] = t->measured[1] = 1e300;
    t->measured[2] = t->measured[3] = -1e300;
    if ((r = t->h.measure(t->h.user, owner, clone ? run->glyphs->line : NULL, stroke_box, slice)) != GLAYPAINT_OK) {
      return r;
    }
    memcpy(area, t->measured, 4 * sizeof *area);
    *ok = area[2] >= area[0];
    if (slice) {
      area[0] += own.whole[0];
      area[2] += own.whole[0];
      area[1] += own.whole[1];
      area[3] += own.whole[1];
    }
    return GLAYPAINT_OK;
  }
  {
    GLAYPAINT_BoxRects rects;
    double inset[4] = {0, 0, 0, 0};
    const bool border = glaypaint__is_keyword(v, "border-box");
    if (!t->h.box_rects(t->h.user, owner, clone || slice ? run->glyphs->line : NULL, &rects)) {
      return t->h.refuse(t->h.user, name, "5.12.1");
    }
    if (slice) {
      memcpy(rects.rect, rects.whole, sizeof rects.rect);
    }
    if (!border) {
      for (int k = 0; k < 4; k++) {
        inset[k] = rects.border[k];
        if (glaypaint__is_keyword(v, "content-box")) {
          inset[k] += rects.padding[k];
        }
      }
    }
    area[0] = rects.rect[0] + inset[3];
    area[1] = rects.rect[1] + inset[0];
    area[2] = rects.rect[2] - inset[1];
    area[3] = rects.rect[3] - inset[2];
    *node = rects.node;
    *ok = true;
  }
  return GLAYPAINT_OK;
}

/* ---- drawing ----------------------------------------------------------------------------------------------------- */

static void solid(const GLAYPAINT_Text * t, const double rgba[4], double alpha, GSHSCENE_Paint * paint) {
  memset(paint, 0, sizeof *paint);
  paint->kind = GSHSCENE_PAINT_SOLID;
  memcpy(paint->rgba, rgba, sizeof paint->rgba);
  paint->rgba[3] *= alpha;
  glaypaint__label_paint(t->h.painter, paint->rgba, &paint->space);
}

static GLAYPAINT_Result scene(GSHSCENE_Result s) {
  return s == GSHSCENE_OK ? GLAYPAINT_OK : s == GSHSCENE_ERR_OOM ? GLAYPAINT_ERR_OOM : s == GSHSCENE_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT
                                                                                                           : GLAYPAINT_ERR_INTERNAL;
}

static GLAYPAINT_Result push(GLAYPAINT_Text * t, double opacity, uint32_t composite) {
  GLAYPAINT_GroupEffect e;
  GLAYPAINT_Result r;
  memset(&e, 0, sizeof e);
  e.opacity = opacity;
  e.blend = composite;
  if ((r = t->h.count_item(t->h.user)) != GLAYPAINT_OK) {
    return r;
  }
  return glaypaint__group_push(t->h.list, &e);
}

static GLAYPAINT_Result pop(GLAYPAINT_Text * t, GLAYPAINT_Result r) {
  GLAYPAINT_Result q = glaypaint__group_pop(t->h.list);
  return r != GLAYPAINT_OK ? r : q;
}

static GLAYPAINT_Result fill_shapes(GLAYPAINT_Text * t, const GLAYPAINT_PaintedRun * run, const GSHSCENE_Paint * paint, bool bold);

/** The outlines of the run with its shear and place applied: the run's centerline as the page has it before the chain. */
static GLAYPAINT_Result sheared_outlines(GLAYPAINT_Text * t, const GLAYPAINT_PaintedRun * run, const GSHSCENE_Resource ** out) {
  GSHGEOM_Path * src = NULL, * dst = NULL;
  GSHGEOM_Result g = GSHGEOM_OK;
  GSHSCENE_Result s;
  const TAff * m = &run->local;
  *out = NULL;
  if ((s = gshscene_glyph_run_centerline(run->run, NULL, NULL, &src, NULL)) != GSHSCENE_OK) {
    return scene(s);
  }
  if ((g = gshgeom_path_create(NULL, NULL, 2, &dst)) != GSHGEOM_OK) {
    gshgeom_path_destroy(src);
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; i < gshgeom_path_element_count(src) && g == GSHGEOM_OK; i++) {
    GSHGEOM_Element e;
    GSHGEOM_Point q[4];
    size_t n;
    if ((g = gshgeom_path_element(src, i, &e)) != GSHGEOM_OK) {
      break;
    }
    n = e.verb == GSHGEOM_VERB_CUBIC ? 4 : e.verb == GSHGEOM_VERB_QUADRATIC ? 3 : 2;
    for (size_t k = 0; k < n; k++) {
      q[k] = e.curve.p[k];
      q[k].x = m->a * e.curve.p[k].x + m->c * e.curve.p[k].y + m->e;
      q[k].y = m->b * e.curve.p[k].x + m->d * e.curve.p[k].y + m->f;
    }
    switch (e.verb) {
      case GSHGEOM_VERB_MOVE: g = gshgeom_path_move_to(dst, q[1]); break;
      case GSHGEOM_VERB_LINE: g = gshgeom_path_line_to(dst, q[1]); break;
      case GSHGEOM_VERB_QUADRATIC: g = gshgeom_path_quadratic_to(dst, q[1], q[2]); break;
      case GSHGEOM_VERB_CUBIC: g = gshgeom_path_cubic_to(dst, q[1], q[2], q[3]); break;
      case GSHGEOM_VERB_CLOSE: g = gshgeom_path_close(dst); break;
      default: g = GSHGEOM_ERR_UNSUPPORTED; break; /* a glyph outline has no other element */
    }
  }
  gshgeom_path_destroy(src);
  if (g != GSHGEOM_OK) {
    gshgeom_path_destroy(dst);
    return g == GSHGEOM_ERR_OOM ? GLAYPAINT_ERR_OOM : g == GSHGEOM_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_INTERNAL;
  }
  s = gshscene_store_intern_path(t->h.store, dst, out);
  gshgeom_path_destroy(dst);
  return scene(s);
}

/** A stroke of the outlines of the run, as the glyphs are, in `paint`. */
static GLAYPAINT_Result stroke_outline(GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GLAYPAINT_PaintedRun * run, double width,
    const GSHSCENE_Paint * paint) {
  GSHSCENE_Stroke_Style style = p->stroke;
  const GSHSCENE_Resource * sres = NULL, * outlines = NULL, * target = run->run;
  TAff on = run->map;
  GSHGEOM_Map m;
  GLAYPAINT_Result r;
  GSHSCENE_Result s;
  if (p->legacy_width) {
    gshscene_stroke_style_init(&style);
  }
  style.width = width;
  if (run->oblique && (run->chain.a != 1 || run->chain.b != 0 || run->chain.c != 0 || run->chain.d != 1)) {
    /* The shear is the glyphs', not the pen's: under a scale or a turn the sheared outlines are stroked through the chain alone. */
    if ((r = sheared_outlines(t, run, &outlines)) != GLAYPAINT_OK) {
      return r;
    }
    target = outlines;
    on = run->chain;
  }
  else if (run->oblique) {
    style.width_space = GSHSCENE_STROKE_WIDTH_DEVICE;
  }
  if ((s = gshscene_store_intern_stroke_style(t->h.store, &style, &sres)) != GSHSCENE_OK) {
    gshscene_resource_release(outlines);
    return scene(s);
  }
  m = glaypaint__aff_map((GLAYPAINT_Aff){on.a, on.b, on.c, on.d, on.e, on.f});
  if ((r = t->h.count_item(t->h.user)) == GLAYPAINT_OK) {
    r = scene(gshscene_list_stroke(t->h.list, target, sres, &m, paint, 0, 0.0));
  }
  gshscene_resource_release(outlines);
  gshscene_resource_release(sres);
  return r;
}

/** One side of the band of distances [lo, hi] from the outline that the stroke of an emboldened outline covers: the side outside
    the glyph (`inside` false) or within it, `a` < `b` being the distances from the outline on that side. */
static GLAYPAINT_Result band_side(GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GLAYPAINT_PaintedRun * run, double a, double b,
    bool inside, const GSHSCENE_Paint * paint) {
  GLAYPAINT_TextPaint centered = *p;
  GLAYPAINT_Result r = push(t, 1.0, GSHSCENE_COMPOSITE_SRC_OVER);
  if (r != GLAYPAINT_OK) {
    return r;
  }
  centered.stroke.alignment = GSHSCENE_STROKE_ALIGN_CENTER;
  p = &centered;
  r = stroke_outline(t, p, run, 2 * b, paint);
  if (r == GLAYPAINT_OK && a > 0 && (r = push(t, 1.0, GSHSCENE_COMPOSITE_DEST_OUT)) == GLAYPAINT_OK) {
    r = pop(t, stroke_outline(t, p, run, 2 * a, paint));
  }
  if (r == GLAYPAINT_OK && (r = push(t, 1.0, inside ? GSHSCENE_COMPOSITE_DEST_IN : GSHSCENE_COMPOSITE_DEST_OUT)) == GLAYPAINT_OK) {
    r = pop(t, fill_shapes(t, run, paint, false));
  }
  return pop(t, r);
}

/**
 * A stroke of the run in `paint`. A synthetic bold is the outline grown by half of `run->bold`, and its stroke follows the grown
 * outline: the points whose distance from the glyph's own outline lies in the stroke's band about that half width, taken as the
 * difference of two strokes of the glyph's own outline on each side of it, which needs no union of outlines.
 */
static GLAYPAINT_Result stroke_run(GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GLAYPAINT_PaintedRun * run, double width,
    const GSHSCENE_Paint * paint) {
  const double half = run->bold / 2;
  const uint32_t align = p->legacy_width ? (uint32_t)GSHSCENE_STROKE_ALIGN_CENTER : p->stroke.alignment;
  double lo, hi;
  GSHSCENE_Paint opaque;
  GLAYPAINT_Result r;
  if (!(run->bold > 0)) {
    return stroke_outline(t, p, run, width, paint);
  }
  lo = half + (align == GSHSCENE_STROKE_ALIGN_INSIDE ? -width : align == GSHSCENE_STROKE_ALIGN_OUTSIDE ? 0 : -width / 2);
  hi = lo + width;
  opaque = *paint;
  opaque.rgba[3] = 1.0;
  if ((r = push(t, paint->rgba[3], GSHSCENE_COMPOSITE_SRC_OVER)) != GLAYPAINT_OK) {
    return r;
  }
  if (hi > 0) {
    r = band_side(t, p, run, lo > 0 ? lo : 0, hi, false, &opaque);
  }
  if (r == GLAYPAINT_OK && lo < 0) {
    r = band_side(t, p, run, hi < 0 ? -hi : 0, -lo, true, &opaque);
  }
  return pop(t, r);
}

/** The fill of the run's shapes in `paint`, a synthetic bold's stroke with it where `bold`. */
static GLAYPAINT_Result fill_shapes(GLAYPAINT_Text * t, const GLAYPAINT_PaintedRun * run, const GSHSCENE_Paint * paint, bool bold) {
  const GSHGEOM_Map m = glaypaint__aff_map((GLAYPAINT_Aff){run->map.a, run->map.b, run->map.c, run->map.d, run->map.e, run->map.f});
  GLAYPAINT_Result r;
  if ((r = t->h.count_item(t->h.user)) != GLAYPAINT_OK) {
    return r;
  }
  r = scene(gshscene_list_fill(t->h.list, run->run, &m, GSHGEOM_FILL_NONZERO, paint, 0, 0.0));
  if (r == GLAYPAINT_OK && bold && run->bold > 0) {
    GSHSCENE_Stroke_Style style;
    const GSHSCENE_Resource * sres = NULL;
    gshscene_stroke_style_init(&style);
    style.width = run->bold;
    r = scene(gshscene_store_intern_stroke_style(t->h.store, &style, &sres));
    if (r == GLAYPAINT_OK && (r = t->h.count_item(t->h.user)) == GLAYPAINT_OK) {
      r = scene(gshscene_list_stroke(t->h.list, run->run, sres, &m, paint, 0, 0.0));
    }
    gshscene_resource_release(sres);
  }
  return r;
}

static GLAYPAINT_Result fill_run(GLAYPAINT_Text * t, const GLAYPAINT_PaintedRun * run, const GSHSCENE_Paint * paint) {
  return fill_shapes(t, run, paint, true);
}

/**
 * One layer of an image, cut to the run's shapes (`stroke` NULL) or to its stroke of width `width`: the layer is painted into a group
 * and a second group, composited destination-in, holds the shape in opaque black.
 */
static GLAYPAINT_Result image_layer(GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GLAYPAINT_PaintedRun * run, bool stroke,
    double width, double opacity, size_t index) {
  GLAYPAINT_Surface surface;
  GLAYPAINT_BoxGeometry g;
  GLAYPAINT_LayerIds ids;
  double area[4], ink[4], page[4], grow = run->bold / 2;
  bool ok, some;
  GLAYPAINT_Result r;
  size_t at;
  TAff placed;
  if ((r = area_of(t, run, stroke, area, &at, &ok)) != GLAYPAINT_OK || !ok) {
    return r;
  }
  if (stroke) {
    double reach;
    (void)widest(t, p, run->glyphs->paint_style, &reach);
    grow += width * reach + 1;
  }
  if ((r = run_box(run, grow, ink, &some)) != GLAYPAINT_OK || !some) {
    return r;
  }
  map_bounds(run->local, ink, page);
  if (!relative_map(t, run->glyphs->node, at, &placed)) {
    return GLAYPAINT_OK; /* The element is flattened, and its image with it. */
  }
  {
    const double in_run[4] = {page[0], page[1], page[2], page[3]};
    map_bounds(placed, in_run, page);
  }
  memset(&ids, 0, sizeof ids);
  ids.image = stroke ? t->p.stroke_image : t->p.fill_image;
  ids.repeat = stroke ? t->p.stroke_repeat : t->p.fill_repeat;
  ids.position = stroke ? t->p.stroke_position : t->p.fill_position;
  ids.size = stroke ? t->p.stroke_size : t->p.fill_size;
  memset(&g, 0, sizeof g);
  g.style = run->glyphs->paint_style;
  g.border.r.x = area[0];
  g.border.r.y = area[1];
  g.border.r.w = area[2] - area[0];
  g.border.r.h = area[3] - area[1];
  g.first = g.last = true;
  g.pad_used = true;
  g.canvas = true; /* "the fill painting area is infinite": what the run can show of it */
  g.canvas_rect.x = page[0] - 1;
  g.canvas_rect.y = page[1] - 1;
  g.canvas_rect.w = page[2] - page[0] + 2;
  g.canvas_rect.h = page[3] - page[1] + 2;
  g.zoom = gmark_css_computed_effective_zoom(run->glyphs->paint_style);
  if ((r = t->h.surface(t->h.user, at, &surface)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = push(t, opacity, GSHSCENE_COMPOSITE_SRC_OVER)) != GLAYPAINT_OK) {
    return r;
  }
  r = glaypaint__draw_layer(&surface, &g, &ids, index);
  if (r == GLAYPAINT_OK && (r = push(t, 1.0, GSHSCENE_COMPOSITE_DEST_IN)) == GLAYPAINT_OK) {
    GSHSCENE_Paint black;
    const double k[4] = {0, 0, 0, 1};
    solid(t, k, 1.0, &black);
    r = stroke ? stroke_run(t, p, run, width, &black) : fill_run(t, run, &black);
    r = pop(t, r);
  }
  return pop(t, r);
}

/** Whether the image at `v` loads: a layer with no image, or an invalid one, shows its color. */
static GLAYPAINT_Result image_valid(GLAYPAINT_Text * t, const GLAYPAINT_PaintedRun * run, const GMARK_CSS_Value * v, bool * valid) {
  GLAYPAINT_Surface surface;
  GLAYPAINT_Picture pic;
  GLAYPAINT_Result r;
  *valid = false;
  if (!v || glaypaint__is_keyword(v, "none")) {
    return GLAYPAINT_OK;
  }
  if ((r = t->h.surface(t->h.user, run->glyphs->node, &surface)) != GLAYPAINT_OK) {
    return r;
  }
  memset(&pic, 0, sizeof pic);
  r = glaypaint__picture_resolve(&surface, run->glyphs->paint_style, gmark_css_computed_effective_zoom(run->glyphs->paint_style), v, &pic);
  if (r == GLAYPAINT_OK) {
    *valid = pic.kind != GLAYPAINT_PIC_NONE;
  }
  glaypaint__picture_release(&surface, &pic);
  return r;
}

/** The fill: the color under the images (only where the last layer has none), the images with the first on top. */
static GLAYPAINT_Result draw_fill(GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GLAYPAINT_PaintedRun * run, const double rgba[4]) {
  GSHSCENE_Paint paint;
  const GMARK_CSS_Value * list = p->fill_images ? value_of(t, run->glyphs->paint_style, t->p.fill_image) : NULL;
  const size_t n = count_of(list);
  bool color = true, group;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  if (n && (r = image_valid(t, run, item_at(list, n - 1, NULL), &color)) != GLAYPAINT_OK) {
    return r;
  }
  if (n) {
    color = !color;
  }
  color = color && rgba[3] > 0;
  /* The opacity is of the whole fill: where it is made of more than one thing, they are composited first. */
  group = p->fill_opacity < 1.0 && (n + (color ? 1u : 0u) > 1 || run->bold > 0);
  if (p->fill_opacity <= 0) {
    return GLAYPAINT_OK;
  }
  if (group && (r = push(t, p->fill_opacity, GSHSCENE_COMPOSITE_SRC_OVER)) != GLAYPAINT_OK) {
    return r;
  }
  if (color) {
    solid(t, rgba, group ? 1.0 : p->fill_opacity, &paint);
    r = fill_run(t, run, &paint);
  }
  for (size_t i = n; i-- > 0 && r == GLAYPAINT_OK;) {
    bool valid;
    if ((r = image_valid(t, run, item_at(list, i, NULL), &valid)) == GLAYPAINT_OK && valid) {
      r = image_layer(t, p, run, false, 0, group ? 1.0 : p->fill_opacity, i);
    }
  }
  return group ? pop(t, r) : r;
}

/** The stroke: `-webkit-text-stroke`'s one, or the layers of `stroke-color` and `stroke-image`, the first on top. */
static GLAYPAINT_Result draw_stroke(GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GLAYPAINT_PaintedRun * run) {
  const GMARK_CSS_Computed_Style * style = run->glyphs->paint_style;
  GSHSCENE_Paint paint;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  if (!p->stroke_visible) {
    return GLAYPAINT_OK;
  }
  if (p->legacy_width) {
    solid(t, p->legacy_rgba, 1.0, &paint);
    return stroke_run(t, p, run, p->legacy_width, &paint);
  }
  if (p->stroke_opacity < 1.0 && p->layers > 1 && (r = push(t, p->stroke_opacity, GSHSCENE_COMPOSITE_SRC_OVER)) != GLAYPAINT_OK) {
    return r;
  }
  for (size_t i = p->layers; i-- > 0 && r == GLAYPAINT_OK;) {
    const double width = stroke_width_at(t, style, i), alpha = p->layers > 1 ? 1.0 : p->stroke_opacity;
    bool valid = false;
    double c[4];
    if (width <= 0) {
      continue;
    }
    if ((r = image_valid(t, run, stroke_image_at(t, style, p, i), &valid)) != GLAYPAINT_OK) {
      break;
    }
    if (valid) {
      r = image_layer(t, p, run, true, width, alpha, i - (p->layers - p->images));
    }
    else if ((r = stroke_color_at(t, style, p, i, c)) == GLAYPAINT_OK && c[3] > 0) {
      solid(t, c, alpha, &paint);
      r = stroke_run(t, p, run, width, &paint);
    }
  }
  return p->stroke_opacity < 1.0 && p->layers > 1 ? pop(t, r) : r;
}

/** A stroke of the run's outlines with round joins: what grows or shrinks a filled outline by half of `width`. */
static GLAYPAINT_Result round_stroke(GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GLAYPAINT_PaintedRun * run, double width,
    const GSHSCENE_Paint * paint) {
  GLAYPAINT_TextPaint round = *p;
  round.legacy_width = 0;
  gshscene_stroke_style_init(&round.stroke);
  round.stroke.join = GSHSCENE_STROKE_JOIN_ROUND;
  round.stroke.cap = GSHSCENE_STROKE_CAP_ROUND;
  return stroke_outline(t, &round, run, width, paint);
}

/**
 * The silhouette of stroked text with a shadow's spread or erosion (only one is set). The painted area is the glyphs and their
 * stroke, of half width h: grown by s, the glyphs grown by s and the stroke of half width h + s; shrunk by e, the glyphs and the
 * stroke of half width h - e where the stroke is wide enough, and else the glyphs less the part of them within e - h of their edge
 * (drawn in the two passes of an inner shadow, the second being the part to take out).
 */
static GLAYPAINT_Result grown_silhouette(GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GLAYPAINT_PaintedRun * run, double width,
    const GSHSCENE_Paint * paint) {
  const double half = width / 2;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  GLAYPAINT_TextPaint joined = *p;
  if (t->shadow_ring) {
    return t->shadow_erode > half ? round_stroke(t, p, run, 2 * (t->shadow_erode - half), paint) : GLAYPAINT_OK;
  }
  r = fill_run(t, run, paint);
  if (r == GLAYPAINT_OK && t->shadow_spread > 0) {
    r = round_stroke(t, p, run, 2 * t->shadow_spread, paint);
    joined.stroke.join = GSHSCENE_STROKE_JOIN_ROUND;
    joined.legacy_width = 0;
  }
  if (r == GLAYPAINT_OK && half + t->shadow_spread - t->shadow_erode > 0) {
    r = stroke_run(t, &joined, run, width + 2 * t->shadow_spread - 2 * t->shadow_erode, paint);
  }
  return r;
}

/** The shapes of the run alone, in one color: a text shadow or the mask of `background-clip: text`. */
static GLAYPAINT_Result silhouette(GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GLAYPAINT_PaintedRun * run, const double rgba[4]) {
  const bool both = p->stroke_visible && rgba[3] < 1.0;
  GSHSCENE_Paint paint;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  if (both && (r = push(t, rgba[3], GSHSCENE_COMPOSITE_SRC_OVER)) != GLAYPAINT_OK) {
    return r;
  }
  solid(t, rgba, 1.0, &paint);
  paint.rgba[3] = both ? 1.0 : rgba[3];
  if (t->shadow_on && p->stroke_visible && (t->shadow_spread > 0 || t->shadow_erode > 0 || t->shadow_ring)) {
    double width = p->legacy_width;
    for (size_t i = 0; !p->legacy_width && i < p->layers; i++) {
      const double w = stroke_width_at(t, run->glyphs->paint_style, i);
      width = w > width ? w : width;
    }
    r = grown_silhouette(t, p, run, width, &paint);
    return both ? pop(t, r) : r;
  }
  r = fill_run(t, run, &paint);
  if (r == GLAYPAINT_OK && p->stroke_visible) {
    if (p->legacy_width) {
      r = stroke_run(t, p, run, p->legacy_width, &paint);
    }
    else {
      for (size_t i = 0; i < p->layers && r == GLAYPAINT_OK; i++) {
        const double width = stroke_width_at(t, run->glyphs->paint_style, i);
        if (width > 0) {
          r = stroke_run(t, p, run, width, &paint);
        }
      }
    }
  }
  return both ? pop(t, r) : r;
}

GLAYPAINT_Result glaypaint__textpaint_draw(GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GLAYPAINT_PaintedRun * run,
    const double rgba[4]) {
  GLAYPAINT_Result r;
  if (t->mask_on || t->shadow_on) {
    return silhouette(t, p, run, rgba);
  }
  if (p->stroke_first) {
    r = draw_stroke(t, p, run);
    return r != GLAYPAINT_OK ? r : draw_fill(t, p, run, rgba);
  }
  r = draw_fill(t, p, run, rgba);
  return r != GLAYPAINT_OK ? r : draw_stroke(t, p, run);
}
