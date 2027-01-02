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
 * The text of a line: its glyph runs, in the color the style gives, through the chain the paint list names. A run is
 * drawn where layout set it, moved by what `position: relative` moved it by, with its baseline rounded to a device pixel
 * and its pen position not (tools/pixels/PROBES.md, section 2). A face that lacks the weight or the slant asked for is
 * drawn emboldened or slanted (font's gfnt_fontmatch_synthesis()): the bold is a stroke along each outline, the slant a
 * shear of each glyph about its origin, and neither changes an advance.
 *
 * The decorations, the marks and the rest of what a line draws are in decor.c and marks.c; this file is the run and the
 * primitives they draw with.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "scale.h"
#include "text_internal.h"
#include "runtext.h"
#include "shadow.h"

#include "filter.h"
#include "group.h"
#include "fillstroke.h"

#include <ghoti.io/font/svg.h>
#include <ghoti.io/font/color.h>
#include <ghoti.io/font/match.h>
#include <ghoti.io/font/shape.h>
#include <ghoti.io/font/metrics.h>
#include <ghoti.io/font/variation.h>
#include <ghoti.io/math/elementary.h>
#include <ghoti.io/shape-scene/glyph_provider.h>
#include <ghoti.io/shape-scene/stroke.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------------------------------------------------------- */
/* Small helpers                                                                                                      */
/* ---------------------------------------------------------------------------------------------------------------- */

static GLAYPAINT_Result from_scene(GSHSCENE_Result r) {
  switch (r) {
    case GSHSCENE_OK: return GLAYPAINT_OK;
    case GSHSCENE_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    case GSHSCENE_ERR_OOM: return GLAYPAINT_ERR_OOM;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

static GLAYPAINT_Result from_font(GFNT_Result r) {
  switch (r) {
    case GFNT_OK: return GLAYPAINT_OK;
    case GFNT_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    case GFNT_ERR_OOM: return GLAYPAINT_ERR_OOM;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

static TAff taff_compose(TAff o, TAff i) {
  TAff m;
  m.a = o.a * i.a + o.c * i.b;
  m.b = o.b * i.a + o.d * i.b;
  m.c = o.a * i.c + o.c * i.d;
  m.d = o.b * i.c + o.d * i.d;
  m.e = o.a * i.e + o.c * i.f + o.e;
  m.f = o.b * i.e + o.d * i.f + o.f;
  return m;
}

static GSHGEOM_Map taff_map(TAff m) {
  GSHGEOM_Map map;
  const double lin[4] = {m.a, m.c, m.b, m.d};
  const double t[2] = {m.e, m.f};
  if (gshgeom_map_from_matrix(2, lin, t, &map) != GSHGEOM_OK) {
    gshgeom_map_identity(2, &map);
  }
  return map;
}

static void * mem_calloc(GLAYPAINT_Text * t, size_t n, size_t size) {
  const GLAYPAINT_Allocator * a = &t->h.painter->allocator;
  return a->calloc_fn(a->ctx, n, size);
}

static void * mem_realloc(GLAYPAINT_Text * t, void * p, size_t size) {
  const GLAYPAINT_Allocator * a = &t->h.painter->allocator;
  return a->realloc_fn(a->ctx, p, size);
}

static void mem_free(GLAYPAINT_Text * t, void * p) {
  const GLAYPAINT_Allocator * a = &t->h.painter->allocator;
  a->free_fn(a->ctx, p);
}

const GMARK_CSS_Value * glaypaint__text_value(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property) {
  return gmark_css_computed_root(style, property);
}

bool glaypaint__text_visible(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, t->h.painter->props.visibility);
  return !glaypaint__is_keyword(v, "hidden") && !glaypaint__is_keyword(v, "collapse");
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Begin and end                                                                                                      */
/* ---------------------------------------------------------------------------------------------------------------- */

static bool find(GLAYPAINT_Text * t, GMARK_CSS_Property_Id * out, const char * name) {
  *out = gmark_css_registry_find_property(t->h.painter->registry, name, strlen(name));
  return *out != 0;
}

GLAYPAINT_Result glaypaint__text_begin(const GLAYPAINT_TextHost * host, GLAYPAINT_Text ** out) {
  GLAYPAINT_Text * t = host->painter->allocator.calloc_fn(host->painter->allocator.ctx, 1, sizeof *t);
  TextProps * p;
  if (!t) {
    return GLAYPAINT_ERR_OOM;
  }
  t->h = *host;
  p = &t->p;
  {
    static const char * const side[4] = {"top", "right", "bottom", "left"};
    for (int k = 0; k < 4; k++) {
      char padding[32], width[32], style[32];
      snprintf(padding, sizeof padding, "padding-%s", side[k]);
      snprintf(width, sizeof width, "border-%s-width", side[k]);
      snprintf(style, sizeof style, "border-%s-style", side[k]);
      if (!find(t, &p->padding[k], padding) || !find(t, &p->border_width[k], width) || !find(t, &p->border_style[k], style)) {
        host->painter->allocator.free_fn(host->painter->allocator.ctx, t);
        return GLAYPAINT_ERR_INTERNAL;
      }
    }
  }
  if (!find(t, &p->direction, "direction") || !find(t, &p->fill_color, "-webkit-text-fill-color") || !find(t, &p->font_weight, "font-weight") ||
      !find(t, &p->font_style, "font-style") || !find(t, &p->font_size, "font-size") ||
      !find(t, &p->font_synthesis_weight, "font-synthesis-weight") ||
      !find(t, &p->font_synthesis_style, "font-synthesis-style") || !find(t, &p->decoration_line, "text-decoration-line") ||
      !find(t, &p->decoration_style, "text-decoration-style") || !find(t, &p->decoration_color, "text-decoration-color") ||
      !find(t, &p->decoration_thickness, "text-decoration-thickness") || !find(t, &p->underline_offset, "text-underline-offset") ||
      !find(t, &p->underline_position, "text-underline-position") || !find(t, &p->decoration_skip_ink, "text-decoration-skip-ink") ||
      !find(t, &p->decoration_skip_spaces, "text-decoration-skip-spaces") ||
      !find(t, &p->decoration_skip_box, "text-decoration-skip-box") || !find(t, &p->decoration_skip_self, "text-decoration-skip-self") ||
      !find(t, &p->decoration_inset, "text-decoration-inset") || !find(t, &p->emphasis_style, "text-emphasis-style") ||
      !find(t, &p->emphasis_color, "text-emphasis-color") || !find(t, &p->emphasis_position, "text-emphasis-position") ||
      !find(t, &p->emphasis_skip, "text-emphasis-skip") || !find(t, &p->text_overflow, "text-overflow") || !find(t, &p->white_space_collapse, "white-space-collapse") ||
      !find(t, &p->font_palette, "font-palette") || !find(t, &p->text_rendering, "text-rendering") ||
      !find(t, &p->writing_mode, "writing-mode") || !find(t, &p->display, "display") || !find(t, &p->break_decoration, "box-decoration-break") ||
      !find(t, &p->position, "position") || !find(t, &p->text_color, "color") || !find(t, &p->fill_color_std, "fill-color") ||
      !find(t, &p->fill_image, "fill-image") || !find(t, &p->fill_opacity, "fill-opacity") || !find(t, &p->fill_origin, "fill-origin") ||
      !find(t, &p->fill_position, "fill-position") || !find(t, &p->fill_size, "fill-size") || !find(t, &p->fill_repeat, "fill-repeat") ||
      !find(t, &p->fill_break, "fill-break") || !find(t, &p->stroke_color, "stroke-color") || !find(t, &p->stroke_image, "stroke-image") ||
      !find(t, &p->stroke_opacity, "stroke-opacity") || !find(t, &p->stroke_origin, "stroke-origin") ||
      !find(t, &p->stroke_position, "stroke-position") || !find(t, &p->stroke_size, "stroke-size") ||
      !find(t, &p->stroke_repeat, "stroke-repeat") || !find(t, &p->stroke_break, "stroke-break") || !find(t, &p->stroke_width, "stroke-width") ||
      !find(t, &p->stroke_align, "stroke-align") || !find(t, &p->stroke_linecap, "stroke-linecap") ||
      !find(t, &p->stroke_linejoin, "stroke-linejoin") || !find(t, &p->stroke_miterlimit, "stroke-miterlimit") ||
      !find(t, &p->stroke_dasharray, "stroke-dasharray") || !find(t, &p->stroke_dashoffset, "stroke-dashoffset") ||
      !find(t, &p->stroke_dash_corner, "stroke-dash-corner") || !find(t, &p->stroke_dash_justify, "stroke-dash-justify") ||
      !find(t, &p->paint_order, "paint-order") || !find(t, &p->text_stroke_width, "-webkit-text-stroke-width") ||
      !find(t, &p->text_stroke_color, "-webkit-text-stroke-color")) {
    mem_free(t, t);
    return GLAYPAINT_ERR_INTERNAL;
  }
  *out = t;
  return GLAYPAINT_OK;
}

void glaypaint__text_set_list(GLAYPAINT_Text * text, GSHSCENE_List * list) {
  if (text) {
    text->h.list = list;
  }
}

void glaypaint__text_end(GLAYPAINT_Text * t) {
  if (!t) {
    return;
  }
  for (size_t i = 0; i < t->face_count; i++) {
    bool first = true;
    gshscene_resource_release(t->faces[i].resource);
    /* A face at another variation shares the scene font of the same face (glaypaint__text_face): it is destroyed once. */
    for (size_t j = 0; j < i; j++) {
      first = first && t->faces[j].font != t->faces[i].font;
    }
    if (first) {
      gfnt_scene_font_destroy(t->faces[i].font);
    }
  }
  mem_free(t, t->faces);
  mem_free(t, t->taken);
  mem_free(t, t->waiting.glyphs);
  mem_free(t, t->waiting.pieces);
  mem_free(t, t);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Faces                                                                                                              */
/* ---------------------------------------------------------------------------------------------------------------- */

GLAYPAINT_Result glaypaint__text_face(GLAYPAINT_Text * t, const GFNT_Face * face, const GFNT_Variation * variation, TextFace ** out) {
  TextFace * f;
  GFNT_SceneFont * font = NULL;
  const GSHSCENE_Resource * res = NULL;
  GFNT_Result g;
  for (size_t i = 0; i < t->face_count; i++) {
    if (t->faces[i].face == face && t->faces[i].variation == variation) {
      *out = &t->faces[i];
      return GLAYPAINT_OK;
    }
  }
  if (t->face_count == t->face_cap) {
    size_t cap = t->face_cap ? t->face_cap * 2 : 8;
    TextFace * grown = mem_realloc(t, t->faces, cap * sizeof *grown);
    if (!grown) {
      return GLAYPAINT_ERR_OOM;
    }
    t->faces = grown;
    t->face_cap = cap;
  }
  /* A face at another variation shares the scene font of the same face. */
  for (size_t i = 0; i < t->face_count && !font; i++) {
    if (t->faces[i].face == face) {
      font = t->faces[i].font;
    }
  }
  if (!font) {
    if ((g = gfnt_scene_font_create(face, &font, NULL)) != GFNT_OK) {
      return from_font(g);
    }
  }
  if ((g = gfnt_scene_intern_face(font, t->h.store, variation, &res, NULL)) != GFNT_OK) {
    bool shared = false;
    for (size_t i = 0; i < t->face_count; i++) {
      shared = shared || t->faces[i].font == font;
    }
    if (!shared) {
      gfnt_scene_font_destroy(font);
    }
    return from_font(g);
  }
  f = &t->faces[t->face_count++];
  f->face = face;
  f->variation = variation;
  f->font = font;
  f->resource = res;
  *out = f;
  return GLAYPAINT_OK;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Drawing: paths and glyph runs                                                                                      */
/* ---------------------------------------------------------------------------------------------------------------- */

static TAff chain_of(GLAYPAINT_Text * t, size_t node) {
  double m[6];
  TAff a;
  t->h.node_map(t->h.user, node, m);
  a.a = m[0];
  a.b = m[1];
  a.c = m[2];
  a.d = m[3];
  a.e = m[4];
  a.f = m[5];
  if (t->shadow_on) {
    /* A text shadow's offset is in the run's own space, so it turns with the chain: the translation comes first. */
    TAff shift = {1, 0, 0, 1, t->shadow_dx, t->shadow_dy};
    a = taff_compose(a, shift);
  }
  return a;
}

GLAYPAINT_Result glaypaint__text_path_new(GLAYPAINT_Text * t, GSHGEOM_Path ** out) {
  GSHGEOM_Result g = gshgeom_path_create(NULL, NULL, 2, out);
  (void)t;
  return g == GSHGEOM_OK ? GLAYPAINT_OK : g == GSHGEOM_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INTERNAL;
}

/** What every shape of a `background-clip: text` mask is drawn in. */
/**
 * Where a line begins on one axis, in px: the run's item is at the line's place plus `run`, rounded up to a layout unit
 * (layout's paint list). The line's place is a whole number of units, so taking the rounded run from the item gives it
 * back exactly, and the glyphs of a run keep the fraction of a unit they had inside the line: a box in the middle of a
 * line does not move the text after it.
 */
static double line_start(GLAY_Unit item, double run) {
  GLAY_Unit at;
  bool clamped = false;
  return glay_unit_from_measure(run, &at, &clamped) ? glay_unit_to_px(item) - glay_unit_to_px(at) : glay_unit_to_px(item) - run;
}

static const double mask_rgba[4] = {0.0, 0.0, 0.0, 1.0};

static void paint_of(const GLAYPAINT_Painter * painter, const double rgba[4], GSHSCENE_Paint * paint) {
  memset(paint, 0, sizeof *paint);
  paint->kind = GSHSCENE_PAINT_SOLID;
  memcpy(paint->rgba, rgba, sizeof paint->rgba);
  glaypaint__label_paint(painter, paint->rgba, &paint->space);
}

/** The stroke style of a text shadow's spread: rounded corners (CSS Text Decoration 4, "text-shadow"). */
static void round_style(GSHSCENE_Stroke_Style * style, double width) {
  gshscene_stroke_style_init(style);
  style->width = width;
  style->join = GSHSCENE_STROKE_JOIN_ROUND;
}

GLAYPAINT_Result glaypaint__text_fill_path(GLAYPAINT_Text * t, size_t node, GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule,
    const double rgba[4], double offset_x, double offset_y) {
  const GSHSCENE_Resource * res = NULL;
  GSHSCENE_Paint paint;
  GSHGEOM_Map map;
  GSHSCENE_Result s;
  GLAYPAINT_Result r;
  TAff m = chain_of(t, node);
  TAff shift = {1, 0, 0, 1, offset_x, offset_y};
  m = taff_compose(m, shift);
  map = taff_map(m);
  paint_of(t->h.painter, t->mask_on ? mask_rgba : t->shadow_on ? t->shadow_rgba : rgba, &paint);
  s = gshscene_store_intern_path(t->h.store, path, &res);
  gshgeom_path_destroy(path);
  if (s != GSHSCENE_OK) {
    return from_scene(s);
  }
  if ((r = t->h.activate(t->h.user, node)) != GLAYPAINT_OK || (r = t->h.count_item(t->h.user)) != GLAYPAINT_OK) {
    gshscene_resource_release(res);
    return r;
  }
  if (!(t->shadow_on && t->shadow_ring)) {
    s = gshscene_list_fill(t->h.list, res, &map, rule, &paint, 0, 0.0);
  }
  if (s == GSHSCENE_OK && t->shadow_on && (t->shadow_spread > 0 || (t->shadow_ring && t->shadow_erode > 0))) {
    GSHSCENE_Stroke_Style style;
    const GSHSCENE_Resource * sres = NULL;
    round_style(&style, 2 * (t->shadow_ring ? t->shadow_erode : t->shadow_spread));
    if ((s = gshscene_store_intern_stroke_style(t->h.store, &style, &sres)) == GSHSCENE_OK) {
      if ((r = t->h.count_item(t->h.user)) != GLAYPAINT_OK) {
        gshscene_resource_release(sres);
        gshscene_resource_release(res);
        return r;
      }
      s = gshscene_list_stroke(t->h.list, res, sres, &map, &paint, 0, 0.0);
      gshscene_resource_release(sres);
    }
  }
  gshscene_resource_release(res);
  return from_scene(s);
}


GLAYPAINT_Result glaypaint__text_stroke_path(GLAYPAINT_Text * t, size_t node, GSHGEOM_Path * path, double width, const double rgba[4],
    const double clip[4]) {
  const GSHSCENE_Resource * res = NULL;
  const GSHSCENE_Resource * sres = NULL;
  GSHSCENE_Stroke_Style style;
  GSHSCENE_Paint paint;
  GSHGEOM_Map map = taff_map(chain_of(t, node));
  GSHSCENE_Result s;
  GLAYPAINT_Result r;
  paint_of(t->h.painter, t->mask_on ? mask_rgba : t->shadow_on ? t->shadow_rgba : rgba, &paint);
  s = gshscene_store_intern_path(t->h.store, path, &res);
  gshgeom_path_destroy(path);
  if (s != GSHSCENE_OK) {
    return from_scene(s);
  }
  gshscene_stroke_style_init(&style);
  style.width = width;
  if (t->shadow_on) {
    /* A line that is stroked is grown or shrunk by its width; what an inner shadow's second pass takes away is already gone. */
    style.width = width + 2 * t->shadow_spread - 2 * t->shadow_erode;
    if (t->shadow_ring || !(style.width > 0)) {
      gshscene_resource_release(res);
      return GLAYPAINT_OK;
    }
  }
  if ((s = gshscene_store_intern_stroke_style(t->h.store, &style, &sres)) != GSHSCENE_OK) {
    gshscene_resource_release(res);
    return from_scene(s);
  }
  if ((r = t->h.activate(t->h.user, node)) != GLAYPAINT_OK || (r = t->h.count_item(t->h.user)) != GLAYPAINT_OK) {
    gshscene_resource_release(sres);
    gshscene_resource_release(res);
    return r;
  }
  if (clip) {
    GSHGEOM_Path * rect = NULL;
    const GSHSCENE_Resource * cres = NULL;
    if (gshgeom_path_create(NULL, NULL, 2, &rect) != GSHGEOM_OK) {
      s = GSHSCENE_ERR_OOM;
    }
    else {
      if (gshgeom_path_add_rect(rect, clip[0], clip[1], clip[2] - clip[0], clip[3] - clip[1], 0, 0) != GSHGEOM_OK) {
        s = GSHSCENE_ERR_INVALID;
      }
      else {
        s = gshscene_store_intern_path(t->h.store, rect, &cres);
      }
      gshgeom_path_destroy(rect);
    }
    if (s == GSHSCENE_OK) {
      s = gshscene_list_clip_push(t->h.list, cres, &map, GSHGEOM_FILL_NONZERO, 0, 0.0);
      gshscene_resource_release(cres);
    }
    if (s == GSHSCENE_OK) {
      s = gshscene_list_stroke(t->h.list, res, sres, &map, &paint, 0, 0.0);
      if (s == GSHSCENE_OK) {
        s = gshscene_list_clip_pop(t->h.list);
      }
    }
  }
  else {
    s = gshscene_list_stroke(t->h.list, res, sres, &map, &paint, 0, 0.0);
  }
  gshscene_resource_release(sres);
  gshscene_resource_release(res);
  return from_scene(s);
}

/** Whether glyph `i` is not drawn: `text-overflow` hides it, or it is the glyph of a tab or a line's end in a face with no space. */
static bool left_out(const TextGlyphs * g, size_t i) {
  return (g->skip && g->skip[i]) || g->glyphs[i].glyph == GFNT_GLYPH_NONE;
}

/** A glyph's scale in both directions: the run's synthetic small capitals and its sub- and superscripts. A composition's is across only (combine_scale). */
double glaypaint__text_glyph_scale(const TextGlyphs * g, const GLAYINLINE_PlacedGlyph * p) {
  double s = 1.0;
  if ((p->synthetic & GFNT_SYNTHETIC_SMALL_CAP) && g->small_caps_scale > 0) {
    s *= g->small_caps_scale;
  }
  if ((p->synthetic & GFNT_SYNTHETIC_POSITION) && g->position_scale > 0) {
    s *= g->position_scale;
  }
  return s;
}

/** The device-pixel snap of the baseline: the nearest whole pixel, a half going up. */
static double snap(double v) {
  return glaypaint__snap(v);
}

/** A group of the list in which what follows is dilated (or, with `erode`, eroded) by `radius` device pixels. */
static GLAYPAINT_Result morph_push(GLAYPAINT_Text * t, double radius, bool erode) {
  static const GSHSCENE_Filter_Input previous = {GSHSCENE_FILTER_INPUT_PREVIOUS, 0};
  GSHSCENE_Filter_Primitive p;
  GSHSCENE_Filter f;
  const GSHSCENE_Resource * res = NULL;
  GLAYPAINT_Result r;
  memset(&p, 0, sizeof p);
  p.kind = GSHSCENE_FILTER_MORPHOLOGY;
  p.mode = erode ? GSHSCENE_FILTER_MORPHOLOGY_ERODE : GSHSCENE_FILTER_MORPHOLOGY_DILATE;
  p.sx = p.sy = radius;
  p.input_count = 1;
  p.inputs = &previous;
  memset(&f, 0, sizeof f);
  f.region_mode = GSHSCENE_FILTER_REGION_AUTO;
  f.color_space = GSHSCENE_FILTER_SPACE_SRGB;
  f.primitive_count = 1;
  f.primitives = &p;
  if ((r = from_scene(gshscene_store_intern_filter(t->h.store, &f, &res))) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = t->h.count_item(t->h.user)) == GLAYPAINT_OK) {
    r = glaypaint__filter_group_push(t->h.list, res, NULL, false, 1.0, (unsigned)GSHSCENE_COMPOSITE_SRC_OVER);
  }
  gshscene_resource_release(res);
  return r;
}

static GLAYPAINT_Result morph_pop(GLAYPAINT_Text * t, GLAYPAINT_Result r) {
  const GLAYPAINT_Result q = from_scene(gshscene_list_group_pop(t->h.list));
  return r != GLAYPAINT_OK ? r : q;
}

static GLAYPAINT_Result emit_run(GLAYPAINT_Text * t, const TextFace * face, double size, const GSHSCENE_Glyph * glyphs, const TextPiece * pieces,
    size_t count, TAff map, TAff local, TAff chain, const TextSynth * synth, const double rgba[4], const TextGlyphs * g, const GLAYPAINT_TextPaint * paints);

/** A text shadow's silhouette of a painted run grown or shrunk as a whole; the second pass of an inner shadow adds nothing. */
static GLAYPAINT_Result morphed_run(GLAYPAINT_Text * t, const TextFace * face, double size, const GSHSCENE_Glyph * glyphs, const TextPiece * pieces,
    size_t count, TAff map, TAff local, TAff chain, const TextSynth * synth, const double rgba[4], const TextGlyphs * g, const GLAYPAINT_TextPaint * paints) {
  const double spread = t->shadow_spread, erode = t->shadow_erode;
  GLAYPAINT_Result r;
  if (t->shadow_ring) {
    return GLAYPAINT_OK;
  }
  if ((r = morph_push(t, spread > 0 ? spread : erode, erode > 0)) != GLAYPAINT_OK) {
    return r;
  }
  t->shadow_spread = t->shadow_erode = 0;
  r = emit_run(t, face, size, glyphs, pieces, count, map, local, chain, synth, rgba, g, paints);
  t->shadow_spread = spread;
  t->shadow_erode = erode;
  return morph_pop(t, r);
}

/** Fill `count` glyphs in one solid color, and stroke their outlines by `embolden` where that is not 0 (a synthetic bold). */
static GLAYPAINT_Result fill_glyphs(GLAYPAINT_Text * t, const GSHSCENE_Resource * face, double size, uint32_t hint, const GSHSCENE_Glyph * glyphs,
    const TextPiece * pieces, size_t count, TAff map, const double rgba[4], double embolden) {
  GSHSCENE_Glyph_Run run;
  const GSHSCENE_Resource * res = NULL;
  GSHSCENE_Paint paint;
  GSHGEOM_Map m = taff_map(map);
  GSHSCENE_Result s;
  GLAYPAINT_Result r;
  memset(&run, 0, sizeof run);
  run.source = GSHSCENE_GLYPHS_FROM_FONT;
  run.face = face;
  run.size = size;
  run.hint_mode = hint;
  run.glyph_count = count;
  run.glyphs = glyphs;
  if ((s = gshscene_store_intern_glyph_run(t->h.store, &run, &res)) != GSHSCENE_OK) {
    return from_scene(s);
  }
  paint_of(t->h.painter, rgba, &paint);
  const GSHSCENE_List * const list = t->h.list;
  const size_t from = gshscene_list_count(list);
  if ((r = t->h.count_item(t->h.user)) == GLAYPAINT_OK) {
    r = from_scene(gshscene_list_fill(t->h.list, res, &m, GSHGEOM_FILL_NONZERO, &paint, 0, 0.0));
  }
  if (r == GLAYPAINT_OK && embolden > 0) {
    GSHSCENE_Stroke_Style style;
    const GSHSCENE_Resource * sres = NULL;
    gshscene_stroke_style_init(&style);
    style.width = embolden;
    if ((s = gshscene_store_intern_stroke_style(t->h.store, &style, &sres)) != GSHSCENE_OK) {
      r = from_scene(s);
    }
    else {
      if ((r = t->h.count_item(t->h.user)) == GLAYPAINT_OK) {
        r = from_scene(gshscene_list_stroke(t->h.list, res, sres, &m, &paint, 0, 0.0));
      }
      gshscene_resource_release(sres);
    }
  }
  if (r == GLAYPAINT_OK) {
    r = glaypaint__runtext_label(t, list, from, res, pieces, count, false);
  }
  gshscene_resource_release(res);
  return r;
}

GLAYPAINT_Result glaypaint__text_settle(GLAYPAINT_Text * t) {
  size_t count;
  if (!t || !t->waiting.count) {
    return GLAYPAINT_OK;
  }
  count = t->waiting.count;
  t->waiting.count = 0; /* counting the item settles, and there is nothing then */
  return fill_glyphs(t, t->waiting.face, t->waiting.size, t->waiting.hint, t->waiting.glyphs, t->waiting.pieces, count, t->waiting.map, t->waiting.rgba, t->waiting.embolden);
}

GLAYPAINT_Result glaypaint__text_settle_before(GLAYPAINT_Text * t, const GLAY_PaintItem * item) {
  if (item->kind == GLAY_PAINT_DECORATIONS || (item->kind == GLAY_PAINT_TEXT && t && item->fragment == t->waiting.line)) {
    return t ? glaypaint__text_settle_at(t, item->node) : GLAYPAINT_OK;
  }
  return glaypaint__text_settle(t);
}

GLAYPAINT_Result glaypaint__text_settle_at(GLAYPAINT_Text * t, size_t node) {
  return t && t->waiting.count && t->waiting.node != node ? glaypaint__text_settle(t) : GLAYPAINT_OK;
}

/** Add glyphs to the fill that waits where they are of the same face, size, color and place, else draw that one and let these wait. */
static GLAYPAINT_Result wait_run(GLAYPAINT_Text * t, const TextFace * face, double size, const GSHSCENE_Glyph * glyphs, const TextPiece * pieces, size_t count,
    TAff map, const double rgba[4], double embolden, const TextGlyphs * g) {
  TextWaiting * w = &t->waiting;
  const double det = map.a * map.d - map.b * map.c;
  double dx = 0, dy = 0;
  GLAYPAINT_Result r;
  if (w->count && w->face == face->resource && w->size == size && w->hint == g->hint && w->node == g->node && w->line == g->line && w->embolden == embolden &&
      !memcmp(w->rgba, rgba, sizeof w->rgba) && w->map.a == map.a && w->map.b == map.b && w->map.c == map.c && w->map.d == map.d && det != 0) {
    const double ex = map.e - w->map.e, ey = map.f - w->map.f;
    dx = (map.d * ex - map.c * ey) / det;
    dy = (map.a * ey - map.b * ex) / det;
  }
  else {
    if ((r = glaypaint__text_settle(t)) != GLAYPAINT_OK || (r = t->h.activate(t->h.user, g->node)) != GLAYPAINT_OK) {
      return r;
    }
    w->face = face->resource;
    w->size = size;
    w->hint = g->hint;
    w->node = g->node;
    w->line = g->line;
    w->map = map;
    w->embolden = embolden;
    memcpy(w->rgba, rgba, sizeof w->rgba);
  }
  if (count > w->cap - w->count) {
    size_t cap = w->cap ? w->cap : 32;
    GSHSCENE_Glyph * more;
    while (cap - w->count < count) {
      if (cap > SIZE_MAX / 2 / sizeof *more) {
        return GLAYPAINT_ERR_LIMIT;
      }
      cap *= 2;
    }
    if (!(more = mem_realloc(t, w->glyphs, cap * sizeof *more))) {
      return GLAYPAINT_ERR_OOM;
    }
    w->glyphs = more;
    TextPiece * extra = mem_realloc(t, w->pieces, cap * sizeof *extra);
    if (!extra) {
      return GLAYPAINT_ERR_OOM;
    }
    w->pieces = extra;
    w->cap = cap;
  }
  for (size_t i = 0; i < count; i++) {
    w->glyphs[w->count] = glyphs[i];
    w->pieces[w->count] = pieces[i];
    w->glyphs[w->count].x += dx;
    w->glyphs[w->count].y += dy;
    w->count++;
  }
  return GLAYPAINT_OK;
}

static GLAYPAINT_Result emit_run(GLAYPAINT_Text * t, const TextFace * face, double size, const GSHSCENE_Glyph * glyphs, const TextPiece * pieces,
    size_t count, TAff map, TAff local, TAff chain, const TextSynth * synth, const double rgba[4], const TextGlyphs * g, const GLAYPAINT_TextPaint * paints) {
  GSHSCENE_Glyph_Run run;
  const GSHSCENE_Resource * res = NULL;
  GSHSCENE_Paint paint;
  GSHGEOM_Map m = taff_map(map);
  GSHSCENE_Result s;
  GLAYPAINT_Result r;
  bool bold = synth && synth->bold;
  bool group = false;
  const uint32_t hint = g->hint;
  const size_t node = g->node;
  double embolden = 0, width;
  bool filled;
  if (!(size > 0) || !(size - size == 0.0)) {
    return GLAYPAINT_OK; /* text of no size (`font-size: 0`, an initial letter of it) has no ink */
  }
  if (bold) {
    double size16 = size * 65536.0;
    embolden = (double)gfnt_fontsynthesis_embolden(size16 > 2147483647.0 ? 2147483647 : (GFNT_F16Dot16)size16) / 65536.0;
  }
  /* A translucent bold draws its fill and stroke in a group of its own, so it does not wait. */
  if (t->join_on && !(bold && rgba[3] < 1.0) && !t->shadow_on && !t->measure_on && !paints->active) {
    return wait_run(t, face, size, glyphs, pieces, count, map, rgba, embolden > 0 ? embolden : 0, g);
  }
  memset(&run, 0, sizeof run);
  run.source = GSHSCENE_GLYPHS_FROM_FONT;
  run.face = face->resource;
  run.size = size;
  run.hint_mode = hint;
  run.glyph_count = count;
  run.glyphs = glyphs;
  if ((s = gshscene_store_intern_glyph_run(t->h.store, &run, &res)) != GSHSCENE_OK) {
    return from_scene(s);
  }
  /* Measuring draws nothing, so it leaves the clips as they are. */
  if (!t->measure_on && (r = t->h.activate(t->h.user, node)) != GLAYPAINT_OK) {
    gshscene_resource_release(res);
    return r;
  }
  if (t->shadow_on && (t->shadow_spread > 0 || t->shadow_erode > 0) && paints->active && paints->stroke.dash_count) {
    /* A dashed stroke's silhouette cannot be grown by widening it (its dash ends would not grow): it is dilated or eroded whole. */
    gshscene_resource_release(res);
    return morphed_run(t, face, size, glyphs, pieces, count, map, local, chain, synth, rgba, g, paints);
  }
  const GSHSCENE_List * const list = t->h.list;
  const size_t from = !t->measure_on ? gshscene_list_count(list) : 0;
  if (t->measure_on || paints->active) {
    GLAYPAINT_PaintedRun painted = {res, map, local, chain, embolden > 0 ? embolden : 0, synth && synth->oblique, g};
    r = t->measure_on ? glaypaint__textpaint_measure(t, paints, &painted) : glaypaint__textpaint_draw(t, paints, &painted, rgba);
    if (r == GLAYPAINT_OK && !t->measure_on) {
      r = glaypaint__runtext_label(t, list, from, res, pieces, count, t->shadow_on);
    }
    gshscene_resource_release(res);
    return r;
  }
  /* A translucent bold is the union of the fill and the stroke, not their overlap twice: drawn opaque in a group that takes the alpha. */
  if (bold && rgba[3] < 1.0) {
    GSHSCENE_Group grp;
    memset(&grp, 0, sizeof grp);
    grp.opacity = rgba[3];
    if ((r = t->h.count_item(t->h.user)) != GLAYPAINT_OK) {
      gshscene_resource_release(res);
      return r;
    }
    if ((s = gshscene_list_group_push(t->h.list, &grp, 0, 0.0)) != GSHSCENE_OK) {
      gshscene_resource_release(res);
      return from_scene(s);
    }
    group = true;
  }
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_SOLID;
  paint.rgba[0] = rgba[0];
  paint.rgba[1] = rgba[1];
  paint.rgba[2] = rgba[2];
  paint.rgba[3] = group ? 1.0 : rgba[3];
  glaypaint__label_paint(t->h.painter, paint.rgba, &paint.space);
  if ((r = t->h.count_item(t->h.user)) != GLAYPAINT_OK) {
    gshscene_resource_release(res);
    return r;
  }
  /* What the outline is stroked by: the synthetic bold's width, and a text shadow's spread or erosion (one is zero). */
  width = bold ? embolden : 0;
  filled = true;
  if (t->shadow_on) {
    if (t->shadow_ring) {
      filled = false;
      width = 2 * t->shadow_erode - width;
    }
    else {
      width += 2 * t->shadow_spread - 2 * t->shadow_erode;
    }
  }
  s = filled ? gshscene_list_fill(t->h.list, res, &m, GSHGEOM_FILL_NONZERO, &paint, 0, 0.0) : GSHSCENE_OK;
  if (s == GSHSCENE_OK && width > 0) {
    /* Skia's fake bold: the outline is stroked by the width font gives for the size, centered on it, and filled. */
    GSHSCENE_Stroke_Style style;
    const GSHSCENE_Resource * sres = NULL;
    if (t->shadow_on && (t->shadow_spread > 0 || t->shadow_ring)) {
      round_style(&style, width);
    }
    else {
      gshscene_stroke_style_init(&style);
      style.width = width;
    }
    {
      s = gshscene_store_intern_stroke_style(t->h.store, &style, &sres);
      if (s == GSHSCENE_OK) {
        if ((r = t->h.count_item(t->h.user)) != GLAYPAINT_OK) {
          gshscene_resource_release(sres);
          gshscene_resource_release(res);
          return r;
        }
        s = gshscene_list_stroke(t->h.list, res, sres, &m, &paint, 0, 0.0);
        gshscene_resource_release(sres);
      }
    }
  }
  if (group && s == GSHSCENE_OK) {
    s = gshscene_list_group_pop(t->h.list);
  }
  r = from_scene(s);
  if (r == GLAYPAINT_OK) {
    r = glaypaint__runtext_label(t, list, from, res, pieces, count, t->shadow_on);
  }
  gshscene_resource_release(res);
  return r;
}

/**
 * Whether the face has a table of outlines, of whatever kind. In a face of pictures alone a glyph without a picture - the missing glyph,
 * a joiner - is blank. A face whose outlines font does not read is not that: its glyph is asked for, and refused by the scene.
 */
static bool has_outline_table(const GFNT_Face * face) {
  return gfnt_face_has_table(face, GFNT_TAG('g', 'l', 'y', 'f')) || gfnt_face_has_table(face, GFNT_TAG('C', 'F', 'F', ' ')) ||
      gfnt_face_has_table(face, GFNT_TAG('C', 'F', 'F', '2'));
}

/**
 * The glyphs of a run of a face with a `COLR` table, one at a time: a glyph the table describes is drawn in color (colorglyph.c), any other as
 * its outline in the text color. `map` is the run's, glyph `k` stands at `glyphs[k]` in it. A shadow or the mask of `background-clip: text` is
 * the silhouette of the colors, in the color of the shadow or in black.
 */
static GLAYPAINT_Result color_run(GLAYPAINT_Text * t, const TextFace * face, const TextGlyphs * g, double scale, const GSHSCENE_Glyph * glyphs,
    size_t count, TAff map, TAff local, TAff chain, const TextSynth * synth, const double rgba[4], const TextPalette * pal, const GLAYPAINT_TextPaint * paints,
    const TextPiece * pieces) {
  const double * tint = t->mask_on || t->shadow_on ? rgba : NULL;
  double size = g->size * scale;
  for (size_t k = 0; k < count; k++) {
    TAff at = map, shift = {1, 0, 0, 1, glyphs[k].x, glyphs[k].y};
    GSHGEOM_Map gm;
    GSHSCENE_Glyph one = glyphs[k];
    bool drawn = false, outline = false;
    GLAYPAINT_Result r;
    at = taff_compose(map, shift);
    gm = taff_map(at);
    if (gfnt_face_has_color_layers(face->face) &&
        (r = glaypaint__text_color_glyph(t, face, g->hint, glyphs[k].id, size, g->node, &gm, pal, rgba, tint, &drawn)) != GLAYPAINT_OK) {
      return r;
    }
    if (!drawn && gfnt_face_has_svg(face->face)) {
      const TAff box = {1, 0, 0, 1, -size, -2 * size};
      const GSHGEOM_Map bm = taff_map(taff_compose(at, box));
      if ((r = glaypaint__text_svg_glyph(t, face, g->style, glyphs[k].id, size, g->node, &bm, pal, rgba, tint, &drawn)) != GLAYPAINT_OK) {
        return r;
      }
    }
    if (!drawn && glaypaint__text_bitmap_face(face->face) &&
        (r = glaypaint__text_bitmap_glyph(t, face, glyphs[k].id, size, g->node, &gm, tint, &drawn, &outline)) != GLAYPAINT_OK) {
      return r;
    }
    if (!drawn && !has_outline_table(face->face)) {
      continue;
    }
    if (!drawn || outline) {
      one.x = 0;
      one.y = 0;
      /* A glyph without a color description is its outline, in the text color, as a face of no color tables draws it. */
      if ((r = emit_run(t, face, size, &one, &pieces[k], 1, at, taff_compose(local, shift), chain, synth, rgba, g, paints)) != GLAYPAINT_OK) {
        return r;
      }
    }
  }
  return GLAYPAINT_OK;
}

static GLAYPAINT_Result draw_glyphs(GLAYPAINT_Text * t, const TextGlyphs * g, const TextSynth * synth, const double rgba[4],
    const GLAYPAINT_TextPaint * paints) {
  TextFace * face = NULL;
  GLAYPAINT_Result r;
  GSHSCENE_Glyph * out = NULL;
  TextPiece * pieces = NULL, * kept; /* per glyph of `g`, and per glyph of `out` */
  size_t at = 0;
  TAff chain;
  TextPalette pal;
  bool has_color = false;
  /* Rq: the quarter turn a sideways run's glyphs are drawn at, about each glyph's origin; its inverse takes page offsets to glyph space. */
  double qa = 1, qb = 0, qc = 0, qd = 1; /* Rq */
  double ia = 1, ib = 0, ic = 0, id = 1; /* Rq inverse */
  double tn = synth && synth->oblique ? synth->tan_angle : 0.0;
  TAff local;
  if (t->mask_on) {
    rgba = mask_rgba;
  }
  if (!g->count) {
    return GLAYPAINT_OK;
  }
  if (rgba[3] <= 0 && !paints->active && !t->measure_on) {
    return GLAYPAINT_OK;
  }
  memset(&pal, 0, sizeof pal);
  if (g->quarter_turns == 1) {
    qa = 0; qb = 1; qc = -1; qd = 0;
    ia = 0; ib = -1; ic = 1; id = 0;
  }
  else if (g->quarter_turns == 3) {
    qa = 0; qb = -1; qc = 1; qd = 0;
    ia = 0; ib = 1; ic = -1; id = 0;
  }
  if ((r = glaypaint__text_face(t, g->face, g->variation, &face)) != GLAYPAINT_OK) {
    return r;
  }
  out = mem_calloc(t, g->count, sizeof *out);
  pieces = mem_calloc(t, g->count, 2 * sizeof *pieces);
  if (!out || !pieces || (r = glaypaint__runtext_pieces(t, g, pieces)) != GLAYPAINT_OK) {
    r = out && pieces ? r : GLAYPAINT_ERR_OOM;
    mem_free(t, pieces);
    mem_free(t, out);
    return r;
  }
  kept = pieces + g->count;
  chain = chain_of(t, g->node);
  if (gfnt_face_has_color_layers(g->face)) {
    /* The palette is the style's, chosen once for the run; `rgba` is the text color the font's foreground paint takes. */
    if ((r = glaypaint__text_palette(t, g->face, g->style, &pal)) != GLAYPAINT_OK) {
      mem_free(t, pieces);
      mem_free(t, out);
      return r;
    }
    has_color = true;
  }
  has_color = has_color || gfnt_face_has_svg(g->face) || glaypaint__text_bitmap_face(g->face);
  while (at < g->count) {
    size_t first, n = 0, end;
    double scale, dx0, dy0, snap_dy = 0.0;
    TAff placed, turn, shear, narrow, m;
    double cs;
    /* The next glyph that is drawn, and the glyphs after it of the same scale. */
    while (at < g->count && left_out(g, at)) {
      at++;
    }
    if (at >= g->count) {
      break;
    }
    first = at;
    scale = glaypaint__text_glyph_scale(g, &g->glyphs[first]);
    end = first;
    while (end < g->count) {
      if (left_out(g, end)) {
        end++;
        continue;
      }
      if (glaypaint__text_glyph_scale(g, &g->glyphs[end]) != scale) {
        break;
      }
      end++;
    }
    dx0 = (g->glyphs[first].x + g->x);
    dy0 = (g->glyphs[first].y + g->y);
    if (g->snap_baseline) {
      /* The run's baseline (its pen's y) to a whole device pixel; the glyphs keep their offsets from it. */
      double base = (g->glyphs[first].pen_y + g->y);
      /* Under a chain that only moves the text (no turn, scale or flip) the baseline is rounded where it lands on the device,
         as both pinned browsers do (PROBES.md, section 15): a box moved by half a pixel has its text a whole pixel lower. */
      double moved = chain.a == 1 && chain.b == 0 && chain.c == 0 && chain.d == 1 ? chain.f : 0.0;
      snap_dy = snap(base + moved) - (base + moved);
    }
    /* A composition that does not fit its em is narrowed across the column, each glyph about its own origin (CSS Writing Modes 4, 9.1.3). */
    cs = g->combine_scale > 0 ? g->combine_scale : 1.0;
    for (size_t i = first; i < end; i++) {
      double px, py, lx, ly;
      if (left_out(g, i)) {
        continue;
      }
      px = (g->glyphs[i].x + g->x) - dx0;
      py = (g->glyphs[i].y + g->y) - dy0;
      lx = ia * px + ic * py;
      ly = ib * px + id * py;
      kept[n] = pieces[i];
      out[n].id = g->glyphs[i].glyph;
      out[n].x = (lx + tn * ly) / cs;
      out[n].y = ly;
      n++;
    }
    placed.a = 1; placed.b = 0; placed.c = 0; placed.d = 1;
    placed.e = dx0;
    placed.f = dy0 + snap_dy;
    turn.a = qa; turn.b = qb; turn.c = qc; turn.d = qd; turn.e = 0; turn.f = 0;
    shear.a = 1; shear.b = 0; shear.c = -tn; shear.d = 1; shear.e = 0; shear.f = 0;
    narrow.a = cs; narrow.b = 0; narrow.c = 0; narrow.d = 1; narrow.e = 0; narrow.f = 0;
    local = taff_compose(placed, taff_compose(turn, taff_compose(narrow, shear)));
    m = taff_compose(chain, local);
    /* Where the text is only moved and scaled, a glyph's origin goes where both pinned browsers rasterize it (PROBES.md, "Glyph
       positions"): across the device to the nearest quarter of a pixel, a half going up, for a glyph that stands upright, and to a
       whole pixel where it is turned on its side; down the device, in vertical text, to a whole pixel. */
    if (!t->h.painter->exact_glyph_positions && chain.b == 0 && chain.c == 0 && chain.a > 0 && chain.d != 0) {
      const double det = m.a * m.d - m.b * m.c, grid = g->quarter_turns ? 1 : 4;
      for (size_t i = 0; det != 0 && i < n; i++) {
        const double at_x = m.a * out[i].x + m.c * out[i].y + m.e, at_y = m.b * out[i].x + m.d * out[i].y + m.f;
        const double move_x = snap(at_x * grid) / grid - at_x, move_y = g->snap_baseline ? 0 : snap(at_y) - at_y;
        out[i].x += (m.d * move_x - m.c * move_y) / det;
        out[i].y += (m.a * move_y - m.b * move_x) / det;
      }
    }
    if (n && has_color) {
      /* The colors of a color glyph are the font's: a stroke or a fill image of the text is not laid over them, as Firefox has it and
         as Chromium has it for bitmap glyphs. */
      /* A color glyph's silhouette is grown or shrunk whole (a square's corners, not a disk's): the inner shadow's second pass, which
         takes out the ring of an outline, is then not wanted. */
      if (t->shadow_on && (t->shadow_spread > 0 || t->shadow_erode > 0 || t->shadow_ring)) {
        const double spread = t->shadow_spread, erode = t->shadow_erode;
        r = GLAYPAINT_OK;
        if (!t->shadow_ring && (r = morph_push(t, spread > 0 ? spread : erode, erode > 0)) == GLAYPAINT_OK) {
          t->shadow_spread = t->shadow_erode = 0;
          r = color_run(t, face, g, scale, out, n, m, local, chain, synth, rgba, &pal, paints, kept);
          t->shadow_spread = spread;
          t->shadow_erode = erode;
          r = morph_pop(t, r);
        }
      }
      else {
        r = color_run(t, face, g, scale, out, n, m, local, chain, synth, rgba, &pal, paints, kept);
      }
      if (r != GLAYPAINT_OK) {
        glaypaint__text_palette_free(t, &pal);
        mem_free(t, pieces);
        mem_free(t, out);
        return r;
      }
    }
    else if (n) {
      r = emit_run(t, face, g->size * scale, out, kept, n, m, local, chain, synth, rgba, g, paints);
      if (r != GLAYPAINT_OK) {
        mem_free(t, pieces);
        mem_free(t, out);
        return r;
      }
    }
    at = end;
  }
  glaypaint__text_palette_free(t, &pal);
  mem_free(t, pieces);
  mem_free(t, out);
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__text_draw_glyphs(GLAYPAINT_Text * t, const TextGlyphs * g, const TextSynth * synth, const double rgba[4]) {
  GLAYPAINT_TextPaint paints;
  GLAYPAINT_Result r;
  if (!g->count) {
    return GLAYPAINT_OK;
  }
  TextGlyphs drawn = *g;
  if (t->mask_on && g->paint_style) {
    double own[4];
    bool ok = false;
    if ((r = glaypaint__text_fill(t, g->paint_style, own, &ok)) != GLAYPAINT_OK) {
      return r;
    }
    drawn.silent = drawn.silent || (ok && own[3] > 0);
  }
  r = glaypaint__textpaint_read(t, g->paint_style, &paints);
  if (r == GLAYPAINT_OK) {
    r = draw_glyphs(t, &drawn, synth, rgba, &paints);
  }
  glaypaint__textpaint_free(t, &paints);
  return r;
}

void glaypaint__text_measure_begin(GLAYPAINT_Text * t, const GLAY_Box * root, const void * line, bool stroke) {
  glaypaint__text_mask_begin(t, root);
  t->measure_on = true;
  t->measure_stroke = stroke;
  t->measure_line = line;
  t->measure_shift[0] = t->measure_shift[1] = 0;
}

void glaypaint__text_measure_shift(GLAYPAINT_Text * t, double x, double y) {
  t->measure_shift[0] = x;
  t->measure_shift[1] = y;
}

void glaypaint__text_measure_end(GLAYPAINT_Text * t) {
  t->measure_on = false;
  glaypaint__text_mask_end(t);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* What a style asks of a face: bold and slant                                                                        */
/* ---------------------------------------------------------------------------------------------------------------- */

/** The weight and slant `style` asks for, as font's query has them. */
static void query_of(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, GFNT_FontQuery * q) {
  const GMARK_CSS_Value * w = gmark_css_computed_root(style, t->p.font_weight);
  const GMARK_CSS_Value * st = gmark_css_computed_root(style, t->p.font_style);
  gfnt_fontquery_init(q);
  if (w && (w->kind == GMARK_CSS_VAL_NUMBER || w->kind == GMARK_CSS_VAL_INTEGER)) {
    q->weight = (GFNT_F16Dot16)(w->number * 65536.0 + 0.5);
  }
  if (st) {
    const GMARK_CSS_Value * s0 = st->kind == GMARK_CSS_VAL_LIST && st->child_count ? &st->children[0] : st;
    if (glaypaint__is_keyword(s0, "italic")) {
      q->slant = GFNT_SLANT_ITALIC;
      q->italic_not_oblique = glaypaint__is_keyword(gmark_css_computed_root(style, t->p.font_synthesis_style), "oblique-only");
    }
    else if (glaypaint__is_keyword(s0, "oblique")) {
      q->slant = GFNT_SLANT_OBLIQUE;
      if (st->kind == GMARK_CSS_VAL_LIST && st->child_count > 1 && st->children[1].kind == GMARK_CSS_VAL_DIMENSION) {
        double deg = 0;
        if (gmark_css_unit_to_canonical(st->children[1].unit, st->children[1].number, &deg)) {
          q->oblique_angle = (GFNT_F16Dot16)(deg * 65536.0 + (deg < 0 ? -0.5 : 0.5));
          q->oblique_angle_set = true;
        }
      }
    }
  }
}

void glaypaint__text_synthesis(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, const GFNT_Face * face, TextSynth * out) {
  GFNT_FontQuery q;
  GFNT_FontMatch m;
  GFNT_FontSynthesis s;
  bool allow_weight = !glaypaint__is_keyword(gmark_css_computed_root(style, t->p.font_synthesis_weight), "none");
  bool allow_style = !glaypaint__is_keyword(gmark_css_computed_root(style, t->p.font_synthesis_style), "none");
  memset(out, 0, sizeof *out);
  query_of(t, style, &q);
  memset(&m, 0, sizeof m);
  gfnt_face_match(face, &q, &m);
  gfnt_fontmatch_synthesis(&q, &m, allow_weight, allow_style, &s);
  out->bold = s.bold;
  if (s.oblique) {
    double degrees = (double)s.oblique_angle / 65536.0;
    out->oblique = true;
    out->tan_angle = gmath_tan(degrees * 3.14159265358979323846 / 180.0);
  }
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The items of a line                                                                                                */
/* ---------------------------------------------------------------------------------------------------------------- */

/** The count kept for `fragment` and `box` in the copy being drawn, from 0. It stays where it is until the next one is asked for. */
static GLAYPAINT_Result taken_of(GLAYPAINT_Text * t, const void * fragment, const void * box, size_t ** count) {
  size_t mask, h;
  if (t->taken_count * 2 >= t->taken_cap) {
    size_t ncap = t->taken_cap ? t->taken_cap * 2 : 64;
    TextTaken * n = mem_calloc(t, ncap, sizeof *n);
    if (!n) {
      return GLAYPAINT_ERR_OOM;
    }
    for (size_t i = 0; i < t->taken_cap; i++) {
      if (t->taken[i].fragment) {
        size_t k = (size_t)((((uintptr_t)t->taken[i].fragment >> 4) ^ ((uintptr_t)t->taken[i].box >> 5) ^ t->taken[i].copy) * 11400714819323198485ull) & (ncap - 1);
        while (n[k].fragment) {
          k = (k + 1) & (ncap - 1);
        }
        n[k] = t->taken[i];
      }
    }
    mem_free(t, t->taken);
    t->taken = n;
    t->taken_cap = ncap;
  }
  mask = t->taken_cap - 1;
  h = (size_t)((((uintptr_t)fragment >> 4) ^ ((uintptr_t)box >> 5) ^ t->copy) * 11400714819323198485ull) & mask;
  while (t->taken[h].fragment) {
    if (t->taken[h].fragment == fragment && t->taken[h].box == box && t->taken[h].copy == t->copy) {
      *count = &t->taken[h].count;
      return GLAYPAINT_OK;
    }
    h = (h + 1) & mask;
  }
  t->taken[h].fragment = fragment;
  t->taken[h].box = box;
  t->taken[h].copy = t->copy;
  t->taken_count++;
  *count = &t->taken[h].count;
  return GLAYPAINT_OK;
}

/** The hinting a run asks of the scene: the automatic light hinter, which is what both pinned browsers apply (a case, text-lato, is
    where they do), and none under `text-rendering: geometricPrecision`, which asks for unhinted outlines, nor for the
    text of a formula, whose tokens layout has made as tall as their unhinted ink. */
uint32_t glaypaint__text_hint(GLAYPAINT_Text * t, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style) {
  return glay_box_math_text(box) || glaypaint__is_keyword(gmark_css_computed_root(style, t->p.text_rendering), "geometricprecision") ? GSHSCENE_HINT_NONE
                                                                                                         : GSHSCENE_HINT_AUTO;
}

/** The text color of a run: `-webkit-text-fill-color`, whose initial value is `currentcolor`. */
GLAYPAINT_Result glaypaint__text_fill(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, double rgba[4], bool * ok) {
  GLAYPAINT_ColorKind k;
  if (t->mask_on) {
    /* "The text color has no effect on the painting of the background." */
    memcpy(rgba, mask_rgba, sizeof mask_rgba);
    *ok = true;
    return GLAYPAINT_OK;
  }
  {
    /* `-webkit-text-fill-color` is what browsers draw; where it says `currentcolor` (its initial value), `fill-color` is the fill. */
    const GMARK_CSS_Value * v = gmark_css_computed_root(style, t->p.fill_color);
    if (glaypaint__is_currentcolor(v)) {
      v = gmark_css_computed_root(style, t->p.fill_color_std);
    }
    k = glaypaint__read_color(t->h.painter, style, v, rgba);
  }
  *ok = false;
  if (k == GLAYPAINT_COLOR_OK) {
    *ok = true;
    return GLAYPAINT_OK;
  }
  if (k == GLAYPAINT_COLOR_UNRESOLVED) {
    return t->h.refuse(t->h.user, "color-space", "5.7.1");
  }
  return GLAYPAINT_ERR_INTERNAL;
}

/**
 * The text shadows of a run (CSS Text Decoration 4, "Text Shadows"): each is the run, with its decorations, in the shadow's color,
 * moved by its offset and blurred, and drawn under the run's own; the first of the list is the topmost. A blur of radius B is a
 * Gaussian of standard deviation B / 2.
 */
GLAYPAINT_Result glaypaint__text_clip_push(GLAYPAINT_Text * t, size_t node, const double * rects, size_t count) {
  GSHGEOM_Path * path = NULL;
  const GSHSCENE_Resource * res = NULL;
  GSHGEOM_Map map = taff_map(chain_of(t, node));
  GSHSCENE_Result s;
  GLAYPAINT_Result r;
  if ((r = glaypaint__text_path_new(t, &path)) != GLAYPAINT_OK) {
    return r;
  }
  for (size_t i = 0; i < count; i++) {
    if (gshgeom_path_add_rect(path, rects[i * 4], rects[i * 4 + 1], rects[i * 4 + 2] - rects[i * 4], rects[i * 4 + 3] - rects[i * 4 + 1], 0, 0) !=
        GSHGEOM_OK) {
      gshgeom_path_destroy(path);
      return GLAYPAINT_ERR_INTERNAL;
    }
  }
  s = gshscene_store_intern_path(t->h.store, path, &res);
  gshgeom_path_destroy(path);
  if (s != GSHSCENE_OK) {
    return from_scene(s);
  }
  if ((r = t->h.activate(t->h.user, node)) != GLAYPAINT_OK || (r = t->h.count_item(t->h.user)) != GLAYPAINT_OK) {
    gshscene_resource_release(res);
    return r;
  }
  s = gshscene_list_clip_push(t->h.list, res, &map, GSHGEOM_FILL_NONZERO, 0, 0.0);
  gshscene_resource_release(res);
  return from_scene(s);
}

GLAYPAINT_Result glaypaint__text_clip_pop(GLAYPAINT_Text * t) {
  return from_scene(gshscene_list_clip_pop(t->h.list));
}

/** The text's shapes and its decorations', in `rgba`, as they stand under the shadow that is on. */
static GLAYPAINT_Result shadow_shapes(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g,
    const TextSynth * synth, bool decorations, const double rgba[4]) {
  GLAYPAINT_Result r = decorations ? glaypaint__decor_draw(t, item, run, g, false) : GLAYPAINT_OK;
  if (r == GLAYPAINT_OK) {
    r = glaypaint__text_draw_glyphs(t, g, synth, rgba);
  }
  if (r == GLAYPAINT_OK && decorations) {
    r = glaypaint__marks_emphasis(t, item, run, g);
  }
  if (r == GLAYPAINT_OK && decorations) {
    r = glaypaint__decor_draw(t, item, run, g, true);
  }
  return r;
}

/** A scene group of `composite`, masked by `mask`, begun in the text's list. */
static GLAYPAINT_Result shadow_group(GLAYPAINT_Text * t, double opacity, GSHSCENE_Composite composite, const GSHSCENE_Resource * mask) {
  GLAYPAINT_GroupEffect e;
  GLAYPAINT_Result r = t->h.count_item(t->h.user);
  memset(&e, 0, sizeof e);
  e.opacity = opacity;
  e.blend = composite;
  return r != GLAYPAINT_OK ? r : glaypaint__group_push_full(t->h.list, &e, NULL, mask);
}

static GLAYPAINT_Result shadow_group_end(GLAYPAINT_Text * t, GLAYPAINT_Result r) {
  GLAYPAINT_Result q = glaypaint__group_pop(t->h.list);
  return r != GLAYPAINT_OK ? r : q;
}

/** A blur being drawn: a filtered group of the list, or, where the chain would blur unevenly, a list of its own. */
typedef struct ShadowBlur {
  const GSHSCENE_Resource * filter;
  bool skew, grouped;
  GSHSCENE_List * outer;
  GLAYPAINT_Aff map;
} ShadowBlur;

static GLAYPAINT_Result shadow_blur_begin(GLAYPAINT_Text * t, size_t node, double sigma, ShadowBlur * b) {
  TAff m = chain_of(t, node);
  double kx = 1, ky = 1;
  GLAYPAINT_Result r;
  memset(b, 0, sizeof *b);
  if (!(sigma > 0)) {
    return GLAYPAINT_OK;
  }
  b->map = (GLAYPAINT_Aff){m.a, m.b, m.c, m.d, m.e, m.f};
  if (!glaypaint__map_scales(&b->map, &kx, &ky)) {
    b->skew = true;
    kx = ky = 1;
  }
  if ((r = glaypaint__blur_filter(t->h.store, sigma * kx, sigma * ky, &b->filter)) != GLAYPAINT_OK) {
    return r;
  }
  if (b->skew) {
    GSHSCENE_List * content = NULL;
    if ((r = glaypaint__text_settle(t)) != GLAYPAINT_OK) {
      return r;
    }
    if (gshscene_list_create(NULL, NULL, t->h.store, &content) != GSHSCENE_OK) {
      return GLAYPAINT_ERR_OOM;
    }
    b->outer = t->h.list;
    t->h.list = content;
    return GLAYPAINT_OK;
  }
  if ((r = t->h.count_item(t->h.user)) == GLAYPAINT_OK &&
      (r = glaypaint__filter_group_push(t->h.list, b->filter, NULL, false, 1.0, (unsigned)GSHSCENE_COMPOSITE_SRC_OVER)) == GLAYPAINT_OK) {
    b->grouped = true;
  }
  return r;
}

static GLAYPAINT_Result shadow_blur_end(GLAYPAINT_Text * t, ShadowBlur * b, GLAYPAINT_Result r) {
  if (b->outer) {
    GSHSCENE_List * content = t->h.list;
    t->h.list = b->outer;
    if (r == GLAYPAINT_OK) {
      GLAYPAINT_Surface surface;
      GLAYPAINT_FilterStep step = {b->filter, true, b->map};
      memset(&surface, 0, sizeof surface);
      surface.painter = t->h.painter;
      surface.store = t->h.store;
      surface.list = t->h.list;
      surface.count = t->h.count_item;
      surface.ctx = t->h.user;
      r = glaypaint__filtered_instance(&surface, content, &step);
    }
    else {
      gshscene_list_destroy(content);
    }
  }
  else if (b->grouped) {
    r = shadow_group_end(t, r);
  }
  gshscene_resource_release(b->filter);
  return r;
}

/** An outer shadow: the shapes moved, grown and blurred. */
static GLAYPAINT_Result shadow_outer(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g,
    const TextSynth * synth, bool decorations, const GLAYPAINT_Shadow * sh) {
  ShadowBlur blur;
  GLAYPAINT_Result r;
  double rgba[4];
  /* Grown shapes overlap the ones they are grown from: drawn opaque in a group that takes the alpha. */
  const bool alpha = sh->spread > 0 && sh->rgba[3] < 1.0;
  memcpy(rgba, sh->rgba, sizeof rgba);
  if (alpha) {
    rgba[3] = 1.0;
    if ((r = shadow_group(t, sh->rgba[3], GSHSCENE_COMPOSITE_SRC_OVER, NULL)) != GLAYPAINT_OK) {
      return r;
    }
  }
  t->shadow_on = true;
  t->shadow_dx = sh->dx;
  t->shadow_dy = sh->dy;
  t->shadow_spread = sh->spread;
  memcpy(t->shadow_rgba, rgba, sizeof t->shadow_rgba);
  r = shadow_blur_begin(t, g->node, sh->blur / 2, &blur);
  if (r == GLAYPAINT_OK) {
    r = shadow_shapes(t, item, run, g, synth, decorations, rgba);
  }
  r = shadow_blur_end(t, &blur, r);
  t->shadow_on = false;
  t->shadow_spread = 0;
  return alpha ? shadow_group_end(t, r) : r;
}

/** A mask of the silhouette of the text and its decorations. */
static GLAYPAINT_Result silhouette(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g,
    const TextSynth * synth, bool decorations, const GSHSCENE_Resource ** out) {
  static const double black[4] = {0, 0, 0, 1};
  GSHSCENE_List * outer = t->h.list, * content = NULL;
  const GSHSCENE_Resource * pic = NULL;
  GSHSCENE_Mask m;
  GSHSCENE_Result sr;
  GLAYPAINT_Result r;
  if ((r = glaypaint__text_settle(t)) != GLAYPAINT_OK) {
    return r;
  }
  if (gshscene_list_create(NULL, NULL, t->h.store, &content) != GSHSCENE_OK) {
    return GLAYPAINT_ERR_OOM;
  }
  t->h.list = content;
  t->shadow_on = true;
  t->shadow_dx = t->shadow_dy = 0;
  memcpy(t->shadow_rgba, black, sizeof t->shadow_rgba);
  r = shadow_shapes(t, item, run, g, synth, decorations, black);
  t->shadow_on = false;
  t->h.list = outer;
  if (r != GLAYPAINT_OK) {
    gshscene_list_destroy(content);
    return r;
  }
  if ((sr = gshscene_list_close(content)) == GSHSCENE_OK) {
    sr = gshscene_store_intern_picture(t->h.store, content, &pic);
  }
  gshscene_list_destroy(content);
  if (sr != GSHSCENE_OK) {
    return from_scene(sr);
  }
  memset(&m, 0, sizeof m);
  m.picture = pic;
  m.mode = GSHSCENE_MASK_ALPHA;
  m.coefficients = GSHSCENE_MASK_COEFF_W3C;
  m.acts_on = GSHSCENE_MASK_ACTS_ON_OPACITY;
  sr = gshscene_store_intern_mask(t->h.store, &m, out);
  gshscene_resource_release(pic);
  return from_scene(sr);
}

/**
 * An inner shadow (CSS Text Decoration 4, "text-shadow"): the canvas around the text, moved and shrunk towards the text's inside by the
 * spread, blurred, and seen inside the text only.
 */
static GLAYPAINT_Result shadow_inner(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g,
    const TextSynth * synth, bool decorations, const GLAYPAINT_Shadow * sh) {
  static const double black[4] = {0, 0, 0, 1};
  const GSHSCENE_Resource * mask = NULL;
  GSHGEOM_Path * path = NULL;
  ShadowBlur blur;
  GLAYPAINT_Result r;
  /* A rectangle in the run's own space that holds the glyphs, the lines that decorate them and what the shadow reaches from them. */
  double pad = 2 * g->size + sh->blur * 2 + sh->spread + (sh->dx < 0 ? -sh->dx : sh->dx) + (sh->dy < 0 ? -sh->dy : sh->dy);
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  if (!g->count) {
    return GLAYPAINT_OK;
  }
  for (size_t i = 0; i < g->count; i++) {
    double x = (g->glyphs[i].x + g->x), y = (g->glyphs[i].y + g->y);
    x0 = !i || x < x0 ? x : x0;
    y0 = !i || y < y0 ? y : y0;
    x1 = !i || x > x1 ? x : x1;
    y1 = !i || y > y1 ? y : y1;
  }
  if ((r = t->h.activate(t->h.user, g->node)) != GLAYPAINT_OK || (r = silhouette(t, item, run, g, synth, decorations, &mask)) != GLAYPAINT_OK) {
    return r;
  }
  r = shadow_group(t, 1.0, GSHSCENE_COMPOSITE_SRC_OVER, mask);
  gshscene_resource_release(mask);
  if (r != GLAYPAINT_OK) {
    return r;
  }
  r = shadow_blur_begin(t, g->node, sh->blur / 2, &blur);
  if (r == GLAYPAINT_OK && (r = glaypaint__text_path_new(t, &path)) == GLAYPAINT_OK) {
    if (gshgeom_path_add_rect(path, x0 - pad, y0 - pad, x1 - x0 + 2 * pad, y1 - y0 + 2 * pad, 0, 0) != GSHGEOM_OK) {
      gshgeom_path_destroy(path);
      r = GLAYPAINT_ERR_INTERNAL;
    }
    else {
      r = glaypaint__text_fill_path(t, g->node, path, GSHGEOM_FILL_NONZERO, sh->rgba, 0, 0);
    }
  }
  /* The hole: the shapes, moved and shrunk, taken out. */
  if (r == GLAYPAINT_OK && (r = shadow_group(t, 1.0, GSHSCENE_COMPOSITE_DEST_OUT, NULL)) == GLAYPAINT_OK) {
    t->shadow_on = true;
    t->shadow_dx = sh->dx;
    t->shadow_dy = sh->dy;
    t->shadow_erode = sh->spread;
    memcpy(t->shadow_rgba, black, sizeof t->shadow_rgba);
    r = shadow_shapes(t, item, run, g, synth, decorations, black);
    if (r == GLAYPAINT_OK && sh->spread > 0 && (r = shadow_group(t, 1.0, GSHSCENE_COMPOSITE_DEST_OUT, NULL)) == GLAYPAINT_OK) {
      t->shadow_ring = true;
      r = shadow_shapes(t, item, run, g, synth, decorations, black);
      t->shadow_ring = false;
      r = shadow_group_end(t, r);
    }
    t->shadow_on = false;
    t->shadow_erode = 0;
    r = shadow_group_end(t, r);
  }
  r = shadow_blur_end(t, &blur, r);
  return shadow_group_end(t, r);
}

GLAYPAINT_Result glaypaint__text_shadows(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const GMARK_CSS_Computed_Style * style,
    const TextGlyphs * g, const TextSynth * synth, bool decorations, bool inset) {
  GLAYPAINT_Shadow * list = NULL;
  size_t n = 0;
  GLAYPAINT_Result r;
  if (t->mask_on || t->measure_on || t->shadow_on) {
    return GLAYPAINT_OK; /* a shadow is not the geometry of the text */
  }
  if ((r = glaypaint__shadows_read(t->h.painter, style, glaypaint__used_zoom(style), true, NULL, t->h.refuse, t->h.user,
           &list, &n)) != GLAYPAINT_OK || !n) {
    return r;
  }
  for (size_t i = n; i-- > 0 && r == GLAYPAINT_OK;) {
    if (list[i].inset != inset) {
      continue;
    }
    if ((r = t->h.activate(t->h.user, g->node)) != GLAYPAINT_OK) {
      break;
    }
    r = inset ? shadow_inner(t, item, run, g, synth, decorations, &list[i]) : shadow_outer(t, item, run, g, synth, decorations, &list[i]);
  }
  glaypaint__shadows_free(t->h.painter, list);
  return r;
}

bool glaypaint__text_in_mask(GLAYPAINT_Text * t, const GLAY_Box * box) {
  if (!t->mask_on) {
    return true;
  }
  /* The element and its in-flow and floated descendants (CSS Backgrounds 4, `background-clip`): a box that is positioned absolutely or
     fixed, and what is inside it, is out of flow. */
  for (const GLAY_Box * b = box; b; b = glay_box_parent(b)) {
    const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
    if (b == t->mask_root) {
      return true;
    }
    /* A text node's box and an anonymous box take their parent's style whole, `position` included: only an element's own counts. */
    if (s && !glay_box_anonymous(b) && !glay_box_text_source(b, NULL, NULL)) {
      const GMARK_CSS_Value * p = gmark_css_computed_root(s, t->p.position);
      if (glaypaint__is_keyword(p, "absolute") || glaypaint__is_keyword(p, "fixed")) {
        return false;
      }
    }
  }
  return false;
}

void glaypaint__text_mask_begin(GLAYPAINT_Text * t, const GLAY_Box * root) {
  t->walk_taken = t->taken;
  t->walk_taken_cap = t->taken_cap;
  t->walk_taken_count = t->taken_count;
  t->walk_copy = t->copy;
  t->taken = NULL;
  t->taken_cap = 0;
  t->taken_count = 0;
  t->mask_on = true;
  t->mask_root = root;
}

void glaypaint__text_mask_end(GLAYPAINT_Text * t) {
  mem_free(t, t->taken);
  t->taken = t->walk_taken;
  t->taken_cap = t->walk_taken_cap;
  t->taken_count = t->walk_taken_count;
  t->copy = t->walk_copy;
  t->walk_taken = NULL;
  t->mask_on = false;
  t->mask_root = NULL;
}

GLAYPAINT_Result glaypaint__text_skip(GLAYPAINT_Text * t, const GLAY_Fragment * line, size_t index, size_t count, bool ** skip) {
  GLAY_TextOverflow ov;
  *skip = NULL;
  if (!glay_text_overflow(line, &ov)) {
    return GLAYPAINT_OK;
  }
  for (size_t i = 0; i < ov.hidden_count; i++) {
    const GLAYINLINE_HiddenCluster * h = &ov.hidden[i];
    if (h->run != index) {
      continue;
    }
    if (!*skip && !(*skip = mem_calloc(t, count, sizeof **skip))) {
      return GLAYPAINT_ERR_OOM;
    }
    for (size_t k = h->first_glyph; k < h->first_glyph + h->glyph_count && k < count; k++) {
      (*skip)[k] = true;
    }
  }
  return GLAYPAINT_OK;
}

/* A list marker's shape (GLAY_TextRun::symbol), on whole px as the browsers put it; a circle is the ring between the ellipses half a px inside
   and outside its square. */
static GLAYPAINT_Result draw_symbol(GLAYPAINT_Text * t, size_t node, const GLAY_TextRun * run, double x, double y, const double rgba[4]) {
  const double side = run->symbol_size, r = side / 2.0;
  const double left = floor(x + run->symbol_x + 0.5), top = floor(y + run->symbol_y + 0.5);
  const double half = run->zoom / 2.0;
  if (!(side > 0.0)) {
    return GLAYPAINT_OK; /* (a font too small for the square: there is nothing to fill, and no shape of no size) */
  }
  GSHGEOM_Path * path = NULL;
  GSHGEOM_Result g = gshgeom_path_create(NULL, NULL, 2, &path);
  if (g == GSHGEOM_OK && run->symbol == GLAY_MARKER_SYMBOL_SQUARE) {
    g = gshgeom_path_add_rect(path, left, top, side, side, 0, 0);
  }
  else if (g == GSHGEOM_OK && run->symbol == GLAY_MARKER_SYMBOL_DISC) {
    g = gshgeom_path_add_ellipse(path, left + r, top + r, r, r, 0, 0);
  }
  else if (g == GSHGEOM_OK) {
    g = gshgeom_path_add_ellipse(path, left + r, top + r, r + half, r + half, 0, 0);
    if (g == GSHGEOM_OK && r > half) {
      g = gshgeom_path_add_ellipse(path, left + r, top + r, r - half, r - half, 0, 0);
    }
  }
  if (g != GSHGEOM_OK) {
    gshgeom_path_destroy(path);
    return g == GSHGEOM_ERR_OOM ? GLAYPAINT_ERR_OOM : g == GSHGEOM_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_INTERNAL;
  }
  return glaypaint__text_fill_path(t, node, path, GSHGEOM_FILL_EVEN_ODD, rgba, 0.0, 0.0);
}

/**
 * `length`, short of the soft hyphen the line ends at where its hyphen is drawn: that run carries the character, and the invisible
 * glyph of the source's carries none, so that the text has one soft hyphen and not two.
 */
static size_t before_shown_hyphen(const GLAY_LineText * line, size_t length) {
  const size_t end = line->line->end;
  if (end < 2 || end > line->length || length < end - 1 || memcmp(line->text + end - 2, "\xC2\xAD", 2)) {
    return length;
  }
  for (size_t i = 0; i < line->line->run_count; i++) {
    if (line->line->runs[i].hyphen) {
      return end - 2;
    }
  }
  return length;
}

/** The marks that stand after the run just drawn, if any are still to draw. */
static GLAYPAINT_Result marks_after(GLAYPAINT_Text * t) {
  const GLAY_PaintItem * item = t->after_item;
  if (!item) {
    return GLAYPAINT_OK;
  }
  t->after_item = NULL;
  return glaypaint__marks_line(t, item, t->after_line, t->after_x, t->after_y, t->after_run);
}

/** One run of the text of `item`'s fragment, a line or an initial letter, whose top left corner is at `(x, y)` on the page: the fragment's own, or of the
    annotation that `t->annotation` says. */
static GLAYPAINT_Result draw_text_run(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_LineText * line, const GLAY_TextRun * run, double x,
    double y) {
  GLAYPAINT_Result r;
  const GMARK_CSS_Computed_Style * style;
  double rgba[4];
  bool ok;
  bool * skip = NULL;
  TextSynth synth;
  TextGlyphs g;
  style = (const GMARK_CSS_Computed_Style *)run->style;
  if (!style || run->hidden || run->kind == GLAY_TEXT_RUN_ATOMIC || run->kind == GLAY_TEXT_RUN_OTHER || run->kind == GLAY_TEXT_RUN_LEADER) {
    /* A leader's copies were drawn with the line's marks, above. */
    return GLAYPAINT_OK;
  }
  if (!glaypaint__text_visible(t, style)) {
    return GLAYPAINT_OK;
  }
  if (run->kind != GLAY_TEXT_RUN_TEXT && run->kind != GLAY_TEXT_RUN_MARKER) {
    return t->h.refuse(t->h.user, "text", "5.3.1");
  }
  if ((r = glaypaint__text_fill(t, style, rgba, &ok)) != GLAYPAINT_OK || !ok) {
    return r;
  }
  if (run->symbol != GLAY_MARKER_SYMBOL_NONE) {
    return t->measure_on ? GLAYPAINT_OK : draw_symbol(t, item->node, run, x, y, rgba);
  }
  memset(&g, 0, sizeof g);
  g.face = run->run->face;
  g.variation = run->run->variation;
  g.glyphs = run->run->glyphs;
  g.count = run->run->glyph_count;
  if (t->annotation) {
    g.chars = t->annotation->bytes;
    g.chars_base = run->span_start;
    g.chars_length = run->run->end > run->span_start ? run->run->end - run->span_start : 0;
  }
  else {
    g.chars = line->text;
    g.chars_total = line->length;
    g.chars_length = run->run->end < line->length ? run->run->end : line->length;
    g.chars_length = before_shown_hyphen(line, g.chars_length);
  }
  g.size = run->run->size;
  g.small_caps_scale = run->run->small_caps_scale;
  g.position_scale = run->run->position_scale;
  g.combine_scale = run->run->combine_scale;
  g.quarter_turns = run->quarter_turns;
  g.snap_baseline = !run->vertical && run->quarter_turns == 0;
  /* The glyphs are in the paragraph's coordinates: the fragment's place less the run's own is where they begin. */
  g.x = x - run->origin_x + run->dx;
  g.y = y - run->origin_y + run->dy;
  g.node = item->node;
  g.style = style;
  g.paint_style = style;
  g.box = item->box;
  g.line = item->fragment;
  g.hint = glaypaint__text_hint(t, item->box, style);
  glaypaint__text_synthesis(t, style, run->run->face, &synth);
  if (line->text_overflow && !t->annotation && (r = glaypaint__text_skip(t, item->fragment, run->index, run->run->glyph_count, &skip)) != GLAYPAINT_OK) {
    return r;
  }
  g.skip = skip;
  if (t->measure_on) {
    r = !t->measure_line || t->measure_line == item->fragment ? glaypaint__text_draw_glyphs(t, &g, &synth, rgba) : GLAYPAINT_OK;
    mem_free(t, skip);
    return r;
  }
  r = glaypaint__text_backplate(t, item, run, &g, style);
  if (r == GLAYPAINT_OK) {
    r = glaypaint__text_shadows(t, item, run, style, &g, &synth, true, false);
  }
  if (r == GLAYPAINT_OK) {
    /* (A highlight is of bytes of the document's text, which layout does not tell an annotation's of.) */
    HlPlan * hl = NULL;
    r = t->mask_on || t->annotation ? GLAYPAINT_OK : glaypaint__hl_plan(t, item, run, rgba, &hl);
    if (r == GLAYPAINT_OK && hl) {
      r = glaypaint__hl_draw(t, item, run, &g, &synth, rgba, hl);
    }
    else if (r == GLAYPAINT_OK) {
      r = glaypaint__decor_draw(t, item, run, &g, false);
      if (r == GLAYPAINT_OK) {
        t->join_on = !t->mask_on && !t->annotation;
        r = glaypaint__text_draw_glyphs(t, &g, &synth, rgba);
        t->join_on = false;
      }
      /* Under the run's line-through, and before its emphasis marks, which stand for no characters. */
      if (r == GLAYPAINT_OK && !t->annotation) {
        r = marks_after(t);
      }
      if (r == GLAYPAINT_OK) {
        r = glaypaint__marks_emphasis(t, item, run, &g);
      }
      if (r == GLAYPAINT_OK) {
        r = glaypaint__decor_draw(t, item, run, &g, true);
      }
    }
    glaypaint__hl_free(t, hl);
    if (r == GLAYPAINT_OK) {
      r = glaypaint__text_shadows(t, item, run, style, &g, &synth, true, true);
    }
  }
  mem_free(t, skip);
  return r;
}

/** Run `index` of the text of the line's annotation `annotation`, the fragment's top left corner at `(x, y)`, or where its item is at `rect`. */
static GLAYPAINT_Result draw_annotation_run(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_LineText * line, size_t annotation, size_t index,
    const GLAY_PhysicalRect * rect, double x, double y) {
  const GLAY_TextAnnotationRun * const outer = t->annotation;
  const size_t outer_index = t->annotation_index;
  GLAY_TextAnnotationRun a;
  GLAYPAINT_Result r;
  if (!glay_text_annotation_run(item->fragment, annotation, index, &a)) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (!a.text.run->glyph_count || a.text.run->object || !a.text.style) {
    return GLAYPAINT_OK;
  }
  if (rect) {
    x = line_start(rect->x, a.text.x);
    y = line_start(rect->y, a.text.y);
  }
  if (a.text.kind == GLAY_TEXT_RUN_HYPHEN) {
    /* It stands for no text of a box, and is drawn in the style of the text it follows. */
    return glaypaint__marks_letter(t, (const GMARK_CSS_Computed_Style *)a.text.style, a.text.run, x - a.text.origin_x + a.text.dx, y - a.text.origin_y + a.text.dy,
        item->node);
  }
  t->annotation = &a;
  t->annotation_index = annotation;
  r = draw_text_run(t, item, line, &a.text, x, y);
  t->annotation = outer;
  t->annotation_index = outer_index;
  return r;
}

GLAYPAINT_Result glaypaint__text_annotation(GLAYPAINT_Text * t, const GLAY_PaintItem * item) {
  GLAY_LineText line;
  t->copy = item->copy;
  if (!item->fragment || !glay_fragment_line_text(item->fragment, &line)) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (line.suppressed || line.phantom || (t->mask_on && !glaypaint__text_in_mask(t, item->box))) {
    return GLAYPAINT_OK;
  }
  t->line_box = item->box;
  t->line_fragment = item->fragment;
  return draw_annotation_run(t, item, &line, item->annotation, item->index, &item->rect, 0, 0);
}

GLAYPAINT_Result glaypaint__text_letter(GLAYPAINT_Text * t, const GLAY_PaintItem * item) {
  GLAY_LineText line;
  const double x = glay_unit_to_px(item->rect.x), y = glay_unit_to_px(item->rect.y);
  t->copy = item->copy;
  if (!item->fragment || !item->box || !glay_text_letter(item->fragment, NULL, NULL, NULL) || !glay_fragment_line_text(item->fragment, &line) ||
      (t->mask_on && !glaypaint__text_in_mask(t, item->box))) {
    return GLAYPAINT_OK;
  }
  t->line_box = item->box;
  t->line_fragment = item->fragment;
  for (size_t i = 0; i < line.run_count; i++) {
    GLAY_TextRun run;
    GLAYPAINT_Result r;
    if (!glay_text_run(item->fragment, i, &run)) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if (!run.run->glyph_count) {
      continue;
    }
    if (run.kind == GLAY_TEXT_RUN_HYPHEN || run.kind == GLAY_TEXT_RUN_TRUNCATION) {
      /* The hyphen of a letter broken into lines is no text of a box: it is drawn in the letter's style, on the first line that one's. */
      const void * style = line.first_line ? glay_box_first_line_style(item->box) : NULL;
      t->mark_text = line.text;
      t->mark_length = line.length;
      t->mark_silent = run.kind == GLAY_TEXT_RUN_TRUNCATION;
      r = glaypaint__marks_letter(t, (const GMARK_CSS_Computed_Style *)(style ? style : glay_box_style(item->box)), run.run, x - run.origin_x,
          y - run.origin_y, item->node);
      t->mark_silent = false;
    }
    else {
      r = draw_text_run(t, item, &line, &run, x, y);
    }
    if (r != GLAYPAINT_OK) {
      return r;
    }
  }
  /* The ruby on it, which the paint list has as items of its own only on a line of the block's. */
  for (size_t i = 0; i < line.annotation_count && !t->measure_on; i++) {
    for (size_t j = 0, n = glay_text_annotation_run_count(item->fragment, i); j < n; j++) {
      GLAYPAINT_Result r = draw_annotation_run(t, item, &line, i, j, NULL, x, y);
      if (r != GLAYPAINT_OK) {
        return r;
      }
    }
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__text_item(GLAYPAINT_Text * t, const GLAY_PaintItem * item) {
  GLAY_LineText line;
  GLAY_TextRun run;
  GLAYPAINT_Result r;
  size_t *taken, want = 0, seen = 0, copy = 0;
  bool found = false;
  t->copy = item->copy;
  if (!item->fragment || !glay_fragment_line_text(item->fragment, &line)) {
    return t->h.refuse(t->h.user, "text", "5.3.1");
  }
  if (line.suppressed || line.phantom) {
    return GLAYPAINT_OK;
  }
  if (t->mask_on && !glaypaint__text_in_mask(t, item->box)) {
    return GLAYPAINT_OK;
  }
  /* How many items of the box in this fragment came before says which of its runs with glyphs this one is. */
  if ((r = taken_of(t, item->fragment, item->box, &taken)) != GLAYPAINT_OK) {
    return r;
  }
  want = (*taken)++;
  for (size_t i = 0; i < line.run_count; i++) {
    if (!glay_text_run(item->fragment, i, &run)) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if (run.box == item->box && run.run->glyph_count && !run.run->ellipsis && !run.run->hyphen && seen++ == want) {
      found = true;
      break;
    }
  }
  if (!found && seen) {
    /* More items than runs: the fragment is in the tree more than once, as an operator is that a formula repeats on its next line. */
    copy = want / seen;
    want %= seen;
    seen = 0;
    for (size_t i = 0; i < line.run_count && !found; i++) {
      if (!glay_text_run(item->fragment, i, &run)) {
        return GLAYPAINT_ERR_INTERNAL;
      }
      found = run.box == item->box && run.run->glyph_count && !run.run->ellipsis && !run.run->hyphen && seen++ == want;
    }
  }
  if (!found) {
    /* An item of a block, not of a text: it stands for the marks of a line that has no text, at the line's rectangle. */
    if (want || !line.run_count || t->measure_on || !glay_text_run(item->fragment, 0, &run) ||
        (r = taken_of(t, item->fragment, (const void *)t, &taken)) != GLAYPAINT_OK || (*taken)++) {
      return r;
    }
    t->line_box = item->box;
    t->line_fragment = item->fragment;
    return glaypaint__marks_line(t, item, &line, line_start(item->rect.x, 0) - run.origin_x, line_start(item->rect.y, 0) - run.origin_y, SIZE_MAX);
  }
  /* What stands for no text of a box is drawn once for each copy of the line: what precedes the line's text with the first of its
     items, and what follows a run of it after that run. */
  {
    bool first;
    const double tx = line_start(item->rect.x, run.x) - run.origin_x, ty = line_start(item->rect.y, run.y) - run.origin_y;
    if ((r = taken_of(t, item->fragment, (const void *)t, &taken)) != GLAYPAINT_OK) {
      return r;
    }
    first = *taken <= copy;
    if (first) {
      *taken = copy + 1;
    }
    t->line_box = item->box;
    t->line_fragment = item->fragment;
    if (first && !t->measure_on && (r = glaypaint__marks_line(t, item, &line, tx, ty, SIZE_MAX)) != GLAYPAINT_OK) {
      return r;
    }
    if (!t->measure_on && !t->mask_on) {
      t->after_item = item;
      t->after_line = &line;
      t->after_x = tx;
      t->after_y = ty;
      t->after_run = run.index;
    }
  }
  r = draw_text_run(t, item, &line, &run, line_start(item->rect.x, run.x), line_start(item->rect.y, run.y));
  if (r == GLAYPAINT_OK) {
    r = marks_after(t);
  }
  t->after_item = NULL;
  return r;
}
