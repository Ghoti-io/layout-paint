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
 * Color glyphs: the palette `font-palette` and `@font-palette-values` choose (CSS Fonts 4, 9), and a glyph's `COLR` description
 * drawn in it, with the text color where the font says foreground (index 0xFFFF).
 *
 * The scene holds one palette and one foreground for a whole list (shape-scene N10 and N14), and a page has as many of both as it
 * has elements, so a color glyph is recorded by `font` into a list of its own and then written into the paint list with every
 * palette and foreground paint, and every such stop of a gradient, resolved to the color it names. What `font` records is not
 * changed: the items, their order, their maps and every other property are copied, the maps composed with the run's.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "number.h"
#include "svgdoc.h"
#include "text_internal.h"

#include <ghoti.io/font/bitmap.h>
#include <ghoti.io/font/color.h>
#include <ghoti.io/font/glyph.h>
#include <ghoti.io/font/svg.h>
#include <ghoti.io/layout-paint/painter.h>
#include <ghoti.io/font/scene_color.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/shape-scene/filter.h>
#include <ghoti.io/shape-scene/paint.h>
#include <ghoti.io/shape-scene/resource.h>
#include <ghoti.io/image/ops.h>
#include <ghoti.io/image/raster.h>
#include <ghoti.io/math/decimal.h>
#include <ghoti.io/shape-scene/image.h>

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "paintimg.h"
#include "shadow.h"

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

/* ---------------------------------------------------------------------------------------------------------------- */
/* The palette                                                                                                        */
/* ---------------------------------------------------------------------------------------------------------------- */

/** The first palette the font marks with `flag`, else 0 ("this value behaves as normal"). */
static size_t first_marked(const GFNT_Face * face, size_t count, uint32_t flag) {
  for (size_t i = 0; i < count; i++) {
    GFNT_PaletteInfo info;
    if (gfnt_face_palette_info(face, i, &info, NULL) == GFNT_OK && (info.flags & flag)) {
      return i;
    }
  }
  return 0;
}

/** The palette of the font a `base-palette` or `font-palette` keyword names. */
static size_t palette_index(const GFNT_Face * face, size_t count, int base, uint32_t index) {
  switch (base) {
    case GLAYPAINT_PALETTE_BASE_LIGHT: return first_marked(face, count, GFNT_PALETTE_USABLE_ON_LIGHT);
    case GLAYPAINT_PALETTE_BASE_DARK: return first_marked(face, count, GFNT_PALETTE_USABLE_ON_DARK);
    case GLAYPAINT_PALETTE_BASE_INDEX: return index < count ? index : 0;
    default: return 0;
  }
}

void glaypaint__text_palette_free(GLAYPAINT_Text * t, TextPalette * p) {
  const GLAYPAINT_Allocator * a = &t->h.painter->allocator;
  if (p->rgba) {
    a->free_fn(a->ctx, p->rgba);
  }
  memset(p, 0, sizeof *p);
}

/* How deep `palette-mix()` may nest; a deeper one is not resolved. */
enum { PALETTE_MIX_DEPTH = 16 };

typedef struct PaletteFont {
  GLAYPAINT_Text * t;
  const GFNT_Face * face;
  const GMARK_CSS_Computed_Style * style;
  size_t palettes, entries;
} PaletteFont;

static GLAYPAINT_Result palette_values(const PaletteFont * f, const GMARK_CSS_Value * v, int depth, GMARK_CSS_Color_Value * out, bool * ok);

/* One palette named by a keyword or a `@font-palette-values` identifier (v NULL: `normal`), as unmapped colors. */
static GLAYPAINT_Result named_palette(const PaletteFont * f, const GMARK_CSS_Value * v, GMARK_CSS_Color_Value * out, bool * ok) {
  GLAYPAINT_Text * t = f->t;
  const GMARK_CSS_Computed_Style * style = f->style;
  GLAYPAINT_PaletteValues rule;
  int base = GLAYPAINT_PALETTE_BASE_NORMAL;
  uint32_t base_index = 0;
  bool have_rule = false;
  size_t chosen;
  GLAYPAINT_Result r;
  memset(&rule, 0, sizeof rule);
  if (v && v->kind == GMARK_CSS_VAL_KEYWORD) {
    if (glaypaint__is_keyword(v, "light")) {
      base = GLAYPAINT_PALETTE_BASE_LIGHT;
    }
    else if (glaypaint__is_keyword(v, "dark")) {
      base = GLAYPAINT_PALETTE_BASE_DARK;
    }
  }
  else if (v && v->kind == GMARK_CSS_VAL_DASHED_IDENT) {
    const GLAYPAINT_Content * c = t->h.painter->content;
    bool found = false;
    if (c && c->size >= offsetof(GLAYPAINT_Content, palette_values) + sizeof c->palette_values && c->palette_values) {
      r = c->palette_values(c->user, f->face, v->text.data, v->text.length, gmark_css_computed_declaration_context(style, t->p.font_palette),
          &rule, &found);
      if (r != GLAYPAINT_OK) {
        return r;
      }
    }
    if (found) {
      have_rule = true;
      base = rule.base;
      base_index = rule.base_index;
    }
  }
  /* CSS Fonts 4, `font-palette: normal`: "If the color-scheme property is set to a value other than normal, user-agents should select the
     first light or dark palette as appropriate". Neither pinned browser does (csswg-drafts issue 7783, open): it is the font's default one. */
  chosen = palette_index(f->face, f->palettes, base, base_index);
  for (size_t e = 0; e < f->entries; e++) {
    GFNT_Color c;
    if (gfnt_face_palette_color(f->face, chosen, e, &c, NULL) != GFNT_OK) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    memset(&out[e], 0, sizeof out[e]);
    out[e].space = GMARK_CSS_SPACE_SRGB;
    out[e].c[0] = c.red / 255.0;
    out[e].c[1] = c.green / 255.0;
    out[e].c[2] = c.blue / 255.0;
    out[e].alpha = c.alpha / 255.0;
  }
  if (have_rule) {
    /* "If the keys of multiple distinct key/value pairs identify the same color index, the last key is used": in order, later wins. */
    for (size_t i = 0; i < rule.override_count; i++) {
      const GLAYPAINT_PaletteOverride * o = &rule.overrides[i];
      GMARK_CSS_Color_Value value;
      bool resolved = false;
      if (o->index >= f->entries) {
        continue; /* "A key that is outside the range of indices of the initial palette is ignored." */
      }
      memset(&value, 0, sizeof value);
      if (o->srgb) {
        value.space = GMARK_CSS_SPACE_SRGB;
        memcpy(value.c, o->rgba, sizeof value.c);
        value.alpha = o->rgba[3];
        resolved = true;
      }
      else if (o->color && gmark_css_color_value_of(o->color, NULL, &value, &resolved) != GMARK_CSS_OK) {
        return GLAYPAINT_ERR_INTERNAL;
      }
      if (!resolved) {
        *ok = false;
        return t->h.refuse(t->h.user, "override-colors", "5.7.1");
      }
      out[o->index] = value;
    }
  }
  return GLAYPAINT_OK;
}

/*
 * `palette-mix()` (CSS Fonts 4, "font-palette"): for each index the colors of the palettes interpolated by the rules of `color-mix()`
 * (CSS Color 5: Oklab when no space is named, percentages normalized, an alpha multiplier when they add to less than 100%).
 */
static GLAYPAINT_Result mixed_palette(const PaletteFont * f, const GMARK_CSS_Value * fn, int depth, GMARK_CSS_Color_Value * out, bool * ok) {
  GLAYPAINT_Painter * painter = f->t->h.painter;
  const GLAYPAINT_Allocator * a = &painter->allocator;
  GLAYPAINT_Tok * toks = NULL;
  GLAYPAINT_MixSpace space;
  const GMARK_CSS_Value ** items = NULL;
  double * percent = NULL, sum = 0, weight = 0, multiplier = 1;
  GMARK_CSS_Color_Value * one = NULL;
  size_t n = 0, at = 0, count = 0, omitted = 0;
  GLAYPAINT_Result r = glaypaint__toks_make(painter, fn, &toks, &n);
  if (r != GLAYPAINT_OK) {
    return r;
  }
  memset(&space, 0, sizeof space);
  space.space = GMARK_CSS_SPACE_OKLAB;
  items = a->calloc_fn(a->ctx, n + 1, sizeof *items);
  percent = a->calloc_fn(a->ctx, n + 1, sizeof *percent);
  one = a->calloc_fn(a->ctx, f->entries ? f->entries : 1, sizeof *one);
  if (!items || !percent || !one) {
    r = GLAYPAINT_ERR_OOM;
    goto done;
  }
  if (n && glaypaint__tok_is(&toks[0], "in")) {
    if (!glaypaint__read_mix_space(toks, n, &at, &space)) {
      goto unresolved;
    }
    if (at < n && toks[at].comma) {
      at++;
    }
  }
  while (at < n) {
    const GMARK_CSS_Value * palette = NULL;
    double p = -1;
    for (; at < n && !toks[at].comma; at++) {
      if (toks[at].v && toks[at].v->kind == GMARK_CSS_VAL_PERCENTAGE) {
        p = toks[at].v->number;
      }
      else {
        palette = toks[at].v;
      }
    }
    at++;
    if (!palette) {
      goto unresolved;
    }
    items[count] = palette;
    percent[count++] = p;
    if (p < 0) {
      omitted++;
    }
    else {
      sum += p;
    }
  }
  /* Percentage normalization (CSS Color 5). */
  if (omitted) {
    const double rest = sum < 100 ? (100 - sum) / (double)omitted : 0;
    for (size_t i = 0; i < count; i++) {
      if (percent[i] < 0) {
        percent[i] = rest;
        sum += rest;
      }
    }
  }
  if (!count || !(sum > 0)) {
    goto unresolved;
  }
  if (sum < 100 - 1e-9) {
    multiplier = sum / 100;
  }
  for (size_t i = 0; i < count && *ok; i++) {
    if ((r = palette_values(f, items[i], depth + 1, one, ok)) != GLAYPAINT_OK || !*ok) {
      goto done;
    }
    weight += percent[i];
    for (size_t e = 0; e < f->entries; e++) {
      if (i == 0) {
        out[e] = one[e];
      }
      else if (weight > 0 && gmark_css_color_value_mix(&out[e], &one[e], percent[i] / weight, space.space, space.hue, &out[e]) != GMARK_CSS_OK) {
        r = GLAYPAINT_ERR_INTERNAL;
        goto done;
      }
    }
  }
  for (size_t e = 0; e < f->entries && count; e++) {
    if (count == 1 && gmark_css_color_value_mix(&out[e], &out[e], 0, space.space, space.hue, &out[e]) != GMARK_CSS_OK) {
      r = GLAYPAINT_ERR_INTERNAL;
      goto done;
    }
    out[e].alpha *= multiplier;
  }
  goto done;
unresolved:
  *ok = false;
  r = f->t->h.refuse(f->t->h.user, "font-palette", "5.7.1");
done:
  a->free_fn(a->ctx, items);
  a->free_fn(a->ctx, percent);
  a->free_fn(a->ctx, one);
  glaypaint__toks_free(painter, toks);
  return r;
}

static GLAYPAINT_Result palette_values(const PaletteFont * f, const GMARK_CSS_Value * v, int depth, GMARK_CSS_Color_Value * out, bool * ok) {
  if (v && v->kind == GMARK_CSS_VAL_FUNCTION) {
    if (depth >= PALETTE_MIX_DEPTH) {
      *ok = false;
      return f->t->h.refuse(f->t->h.user, "font-palette", "5.7.1");
    }
    return mixed_palette(f, v, depth, out, ok);
  }
  return named_palette(f, v, out, ok);
}

GLAYPAINT_Result glaypaint__text_palette(GLAYPAINT_Text * t, const GFNT_Face * face, const GMARK_CSS_Computed_Style * style,
    TextPalette * out) {
  const GLAYPAINT_Allocator * a = &t->h.painter->allocator;
  const GMARK_CSS_Value * v = style ? glaypaint__text_value(style, t->p.font_palette) : NULL;
  PaletteFont f = {t, face, style, 0, 0};
  GMARK_CSS_Color_Value * values;
  bool ok = true;
  GLAYPAINT_Result r;
  memset(out, 0, sizeof *out);
  if (gfnt_face_palette_count(face, &f.palettes, NULL) != GFNT_OK || !f.palettes ||
      gfnt_face_palette_entry_count(face, &f.entries, NULL) != GFNT_OK) {
    /* No CPAL: every palette paint is missing, and the foreground is the text color. */
    return GLAYPAINT_OK;
  }
  values = a->calloc_fn(a->ctx, f.entries ? f.entries : 1, sizeof *values);
  out->rgba = a->calloc_fn(a->ctx, f.entries ? f.entries : 1, sizeof *out->rgba);
  if (!values || !out->rgba) {
    a->free_fn(a->ctx, values);
    glaypaint__text_palette_free(t, out);
    return GLAYPAINT_ERR_OOM;
  }
  out->count = f.entries;
  r = palette_values(&f, v, 0, values, &ok);
  if (r == GLAYPAINT_OK && !ok) {
    /* Refused, and said so: the font's first palette stands in. */
    ok = true;
    r = named_palette(&f, NULL, values, &ok);
  }
  for (size_t e = 0; r == GLAYPAINT_OK && e < f.entries; e++) {
    if (gmark_css_color_value_convert(&values[e], GMARK_CSS_SPACE_SRGB, glaypaint__gamut(t->h.painter), out->rgba[e]) != GMARK_CSS_OK) {
      r = GLAYPAINT_ERR_INTERNAL;
    }
  }
  a->free_fn(a->ctx, values);
  if (r != GLAYPAINT_OK) {
    glaypaint__text_palette_free(t, out);
  }
  return r;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Resolving the paints of a recorded glyph                                                                           */
/* ---------------------------------------------------------------------------------------------------------------- */

/** Palette and text colors are sRGB: a stop of a gradient that interpolates in another space names its own (G3). */
static void set_srgb(GSHSCENE_Paint * p) {
  p->space.primaries = GCOL_PRIMARIES_SRGB;
  p->space.transfer = GCOL_TRANSFER_SRGB;
  p->space.gamma = 0.0;
  glaypaint__extended_to_linear(p->rgba, &p->space);
}

/**
 * The solid color a foreground or palette paint names, with its alpha multiplier applied. False for a palette entry the palette does not
 * have: the glyph's layer is not drawn then (the scene refuses such a fill and never draws it in another color).
 */
static bool resolve_paint(const TextPalette * pal, const double fg[4], const double * tint, const GSHSCENE_Paint * in, GSHSCENE_Paint * out) {
  *out = *in;
  if (in->kind == GSHSCENE_PAINT_FOREGROUND) {
    out->kind = GSHSCENE_PAINT_SOLID;
    out->rgba[0] = fg[0];
    out->rgba[1] = fg[1];
    out->rgba[2] = fg[2];
    out->rgba[3] = fg[3] * in->rgba[3];
    set_srgb(out);
  }
  else if (in->kind == GSHSCENE_PAINT_PALETTE) {
    if (in->entry >= pal->count) {
      return false;
    }
    out->kind = GSHSCENE_PAINT_SOLID;
    out->entry = 0;
    for (int k = 0; k < 3; k++) {
      out->rgba[k] = pal->rgba[in->entry][k];
    }
    out->rgba[3] = pal->rgba[in->entry][3] * in->rgba[3];
    set_srgb(out);
  }
  if (tint && out->kind == GSHSCENE_PAINT_SOLID) {
    /* A shadow or a mask is the glyph's silhouette: its color is the tint's, its alpha the layer's. */
    out->rgba[0] = tint[0];
    out->rgba[1] = tint[1];
    out->rgba[2] = tint[2];
    set_srgb(out);
  }
  return true;
}

/** The gradient `in` with every foreground and palette stop resolved, interned in the store. */
static GLAYPAINT_Result resolve_gradient(GLAYPAINT_Text * t, const TextPalette * pal, const double fg[4], const double * tint, const GSHSCENE_Resource * in,
    const GSHSCENE_Resource ** out, bool * missing) {
  GSHSCENE_Gradient g;
  GSHSCENE_Gradient_Stop * stops;
  const GLAYPAINT_Allocator * a = &t->h.painter->allocator;
  GSHSCENE_Result s;
  *missing = false;
  if ((s = gshscene_resource_gradient(in, &g)) != GSHSCENE_OK) {
    return from_scene(s);
  }
  if (!(stops = a->calloc_fn(a->ctx, g.stop_count ? g.stop_count : 1, sizeof *stops))) {
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; i < g.stop_count; i++) {
    stops[i].offset = g.stops[i].offset;
    if (!resolve_paint(pal, fg, tint, &g.stops[i].color, &stops[i].color)) {
      /* A stop of a missing entry is a transparent one: the line is drawn from the stops it has (the glyph's font is wrong, not ours). */
      memset(&stops[i].color, 0, sizeof stops[i].color);
      *missing = true;
    }
  }
  g.stops = stops;
  s = gshscene_store_intern_gradient(t->h.store, &g, out);
  a->free_fn(a->ctx, stops);
  return from_scene(s);
}

/** The paint `in` as the paint list takes it: palette and foreground resolved, a gradient re-interned. `*drop` is set when it cannot be drawn. */
static GLAYPAINT_Result paint_of(GLAYPAINT_Text * t, const TextPalette * pal, const double fg[4], const double * tint, const GSHSCENE_Paint * in,
    GSHSCENE_Paint * out, const GSHSCENE_Resource ** made, bool * drop) {
  bool missing = false;
  GLAYPAINT_Result r;
  *made = NULL;
  *drop = false;
  if (in->kind == GSHSCENE_PAINT_GRADIENT) {
    *out = *in;
    if ((r = resolve_gradient(t, pal, fg, tint, in->resource, made, &missing)) != GLAYPAINT_OK) {
      return r;
    }
    out->resource = *made;
    return GLAYPAINT_OK;
  }
  *drop = !resolve_paint(pal, fg, tint, in, out);
  return GLAYPAINT_OK;
}

static GSHSCENE_Result copy_item(GLAYPAINT_Text * t, GSHSCENE_List * dst, const GSHSCENE_Item * it, const GSHGEOM_Map * outer,
    const TextPalette * pal, const double fg[4], const double * tint) {
  GSHGEOM_Map map;
  GSHSCENE_Paint paint;
  const GSHSCENE_Resource * made = NULL;
  bool drop = false;
  GSHSCENE_Result s = GSHSCENE_OK;
  if (it->kind == GSHSCENE_ITEM_FILL || it->kind == GSHSCENE_ITEM_STROKE || it->kind == GSHSCENE_ITEM_CLIP_PUSH ||
      it->kind == GSHSCENE_ITEM_INSTANCE || it->kind == GSHSCENE_ITEM_PLACEHOLDER) {
    if (gshgeom_map_compose(outer, &it->map, &map) != GSHGEOM_OK) {
      return GSHSCENE_ERR_LIMIT;
    }
  }
  if (it->kind == GSHSCENE_ITEM_FILL || it->kind == GSHSCENE_ITEM_STROKE) {
    GLAYPAINT_Result r = paint_of(t, pal, fg, tint, &it->paint, &paint, &made, &drop);
    if (r != GLAYPAINT_OK) {
      return r == GLAYPAINT_ERR_OOM ? GSHSCENE_ERR_OOM : GSHSCENE_ERR_LIMIT;
    }
    if (drop) {
      return GSHSCENE_OK;
    }
  }
  switch (it->kind) {
    case GSHSCENE_ITEM_FILL:
      s = gshscene_list_fill_antialias(dst, it->resource, &map, it->fill_rule, &paint, (GSHSCENE_Antialias)it->antialias, it->layer, it->depth);
      break;
    case GSHSCENE_ITEM_STROKE:
      s = gshscene_list_stroke_antialias(dst, it->resource, it->style, &map, &paint, (GSHSCENE_Antialias)it->antialias, it->layer, it->depth);
      break;
    case GSHSCENE_ITEM_CLIP_PUSH: s = gshscene_list_clip_push(dst, it->resource, &map, it->fill_rule, it->layer, it->depth); break;
    case GSHSCENE_ITEM_CLIP_POP: s = gshscene_list_clip_pop(dst); break;
    case GSHSCENE_ITEM_GROUP_PUSH: s = gshscene_list_group_push(dst, &it->group, it->layer, it->depth); break;
    case GSHSCENE_ITEM_GROUP_POP: s = gshscene_list_group_pop(dst); break;
    case GSHSCENE_ITEM_INSTANCE: s = gshscene_list_instance(dst, it->resource, &map, it->layer, it->depth); break;
    case GSHSCENE_ITEM_PLACEHOLDER:
      s = gshscene_list_placeholder(dst, it->placeholder.source, it->placeholder.code, it->placeholder.approximated,
          it->placeholder.has_box ? it->placeholder.box : NULL, &map, it->layer, it->depth);
      break;
    default: s = GSHSCENE_ERR_UNSUPPORTED; break;
  }
  if (s == GSHSCENE_OK && it->tag) {
    s = gshscene_list_set_tag(dst, gshscene_list_count(dst) - 1, it->tag);
  }
  if (made) {
    gshscene_resource_release(made);
  }
  return s;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* One glyph                                                                                                          */
/* ---------------------------------------------------------------------------------------------------------------- */

/** Fixed-point fraction bits of the em size the lowering is given: a size to 1/4096 of a device pixel, up to 524,288 px. */
#define SIZE_BITS 12u

GLAYPAINT_Result glaypaint__text_color_glyph(GLAYPAINT_Text * t, const TextFace * face, uint32_t hint, uint32_t glyph, double size,
    size_t node, const GSHGEOM_Map * map, const TextPalette * pal, const double fg[4], const double * tint, bool * drawn) {
  GSHSCENE_List * scratch = NULL;
  GFNT_ColorRun run;
  GFNT_ColorLowering low;
  GFNT_Result f;
  GSHSCENE_Result s;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  size_t n;
  bool grouped = false;
  double scaled = size * (double)(1u << SIZE_BITS);
  *drawn = false;
  if (!(scaled >= 1.0) || scaled > 2147483647.0) {
    return GLAYPAINT_OK;
  }
  memset(&run, 0, sizeof run);
  run.size = (int32_t)(scaled + 0.5);
  run.bits = SIZE_BITS;
  run.hint_mode = hint;
  run.space = GFNT_COLOR_SPACE_ENCODED;
  /* A refused glyph records nothing; what is drawn instead is decided below, by the reason. */
  run.refusal_policy = GFNT_COLOR_ON_REFUSAL_NONE;
  if ((s = gshscene_list_create(NULL, NULL, t->h.store, &scratch)) != GSHSCENE_OK) {
    return from_scene(s);
  }
  memset(&low, 0, sizeof low);
  f = gfnt_scene_record_color_glyph(face->resource, t->h.store, scratch, glyph, &run, &low, NULL);
  if (f == GFNT_ERR_UNSUPPORTED && low.refusal != 0) {
    gshscene_list_destroy(scratch);
    /* A paint graph that names itself (or is deeper than the walk) is drawn as nothing, as both browsers draw it; any other refusal
     * (a paint no glyph bounds, a layer glyph with no record) is the glyph's plain outline in the text color. */
    *drawn = low.refusal == GFNT_COLOR_REFUSED_WALK_LIMIT;
    return GLAYPAINT_OK;
  }
  if (f != GFNT_OK) {
    gshscene_list_destroy(scratch);
    return from_font(f);
  }
  if (low.source == GFNT_COLOR_SOURCE_NONE && low.outcome == GFNT_COLOR_OUTCOME_LOWERED) {
    gshscene_list_destroy(scratch);
    return GLAYPAINT_OK;
  }
  if ((r = t->h.activate(t->h.user, node)) != GLAYPAINT_OK) {
    gshscene_list_destroy(scratch);
    return r;
  }
  n = gshscene_list_count(scratch);
  if (tint && tint[3] < 1.0) {
    /* The silhouette takes the alpha once, not once per layer. */
    GSHSCENE_Group grp;
    memset(&grp, 0, sizeof grp);
    grp.opacity = tint[3];
    if ((r = t->h.count_item(t->h.user)) != GLAYPAINT_OK ||
        (r = from_scene(gshscene_list_group_push(t->h.list, &grp, 0, 0.0))) != GLAYPAINT_OK) {
      gshscene_list_destroy(scratch);
      return r;
    }
    grouped = true;
  }
  for (size_t i = 0; i < n && r == GLAYPAINT_OK; i++) {
    const GSHSCENE_Item * it = NULL;
    if (gshscene_list_item(scratch, i, &it) != GSHSCENE_OK) {
      r = GLAYPAINT_ERR_INTERNAL;
      break;
    }
    if ((r = t->h.count_item(t->h.user)) != GLAYPAINT_OK) {
      break;
    }
    r = from_scene(copy_item(t, t->h.list, it, map, pal, fg, tint));
  }
  if (grouped) {
    GLAYPAINT_Result q = from_scene(gshscene_list_group_pop(t->h.list));
    r = r != GLAYPAINT_OK ? r : q;
  }
  gshscene_list_destroy(scratch);
  *drawn = r == GLAYPAINT_OK;
  return r;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Pictures and SVG documents as glyphs                                                                               */
/* ---------------------------------------------------------------------------------------------------------------- */

bool glaypaint__text_bitmap_face(const GFNT_Face * face) {
  return gfnt_face_has_table(face, GFNT_TAG('C', 'B', 'L', 'C')) || gfnt_face_has_table(face, GFNT_TAG('s', 'b', 'i', 'x'));
}

/** The strike that draws `glyph` at `size` px to the em: the smallest at least that large, else the largest (as Skia chooses). */
static bool strike_of(const GFNT_Face * face, uint32_t glyph, double size, GFNT_GlyphImage * out, size_t * index) {
  size_t count = 0;
  double best = 0;
  bool found = false;
  if (gfnt_face_strike_count(face, &count, NULL) != GFNT_OK) {
    return false;
  }
  for (size_t i = 0; i < count; i++) {
    GFNT_GlyphImage image;
    double ppem;
    if (gfnt_face_glyph_image(face, glyph, i, &image, NULL) != GFNT_OK || !image.strike.ppem_y) {
      continue;
    }
    ppem = image.strike.ppem_y;
    if (!found || (best < size ? ppem > best : ppem >= size && ppem < best)) {
      *out = image;
      *index = i;
      best = ppem;
      found = true;
    }
  }
  return found;
}

static double unit01(double v) {
  return v > 0 ? (v < 1 ? v : 1) : 0;
}

/** `bitmap` (8 bit) as a straight-alpha raster; with `tint`, its silhouette in that color. */
static GIMG_Raster * strike_raster(const GFNT_ColorBitmap * bitmap, const double * tint) {
  GIMG_Raster * raster = NULL;
  uint8_t * out;
  if (gimg_raster_create(bitmap->width, bitmap->height, &GIMG_PIXEL_RGBA8, GIMG_RASTER_OWNED, NULL, (size_t)bitmap->width * 4, &raster) != GIMG_OK) {
    return NULL;
  }
  out = (uint8_t *)gimg_raster_pixels(raster);
  for (uint32_t y = 0; y < bitmap->height; y++) {
    const uint8_t * in = bitmap->rgba + y * bitmap->stride;
    for (uint32_t x = 0; x < bitmap->width; x++, in += 4, out += 4) {
      unsigned a = in[3];
      for (int k = 0; k < 3; k++) {
        unsigned c = in[k];
        if (tint) {
          c = (unsigned)(unit01(tint[k]) * 255.0 + 0.5);
        }
        else if (bitmap->premultiplied && a) {
          c = c >= a ? 255u : (c * 255u + a / 2) / a;
        }
        out[k] = (uint8_t)c;
      }
      out[3] = tint ? (uint8_t)(a * unit01(tint[3]) + 0.5) : (uint8_t)a;
    }
  }
  return raster;
}

GLAYPAINT_Result glaypaint__text_bitmap_glyph(GLAYPAINT_Text * t, const TextFace * face, uint32_t glyph, double size, size_t node,
    const GSHGEOM_Map * map, const double * tint, bool * drawn, bool * outline) {
  GFNT_GlyphImage image = {0}; /* filled by strike_of; GCC 14 does not see that */
  GFNT_ColorBitmap bitmap;
  GIMG_Raster * raster = NULL;
  GSHSCENE_Image_Params params;
  GSHSCENE_Image_Paint ip;
  GSHSCENE_Paint paint;
  GSHGEOM_Path * path = NULL;
  const GSHSCENE_Resource * pixels = NULL, * shape = NULL, * picture = NULL;
  GSHSCENE_Result s;
  GFNT_Result f;
  GLAYPAINT_Result r;
  size_t strike = 0;
  double scale, x, y, w, h;
  *drawn = false;
  *outline = true;
  if (!(size > 0) || !strike_of(face->face, glyph, size, &image, &strike)) {
    return GLAYPAINT_OK;
  }
  memset(&bitmap, 0, sizeof bitmap);
  f = gfnt_face_glyph_color_bitmap(face->face, glyph, strike, &bitmap, NULL);
  if (f == GFNT_ERR_OOM) {
    return GLAYPAINT_ERR_OOM;
  }
  if (f != GFNT_OK) {
    return GLAYPAINT_OK; /* a picture that does not decode: the outline stands for it */
  }
  if (gfnt_color_bitmap_to_8bit(&bitmap) != GFNT_OK || !bitmap.width || !bitmap.height) {
    gfnt_color_bitmap_free(&bitmap);
    return GLAYPAINT_OK;
  }
  scale = size / image.strike.ppem_y;
  x = bitmap.bearing_x * scale;
  /* The picture's top stands on a whole device pixel above the baseline, as Chromium places it. */
  y = -floor(bitmap.bearing_y * scale + 0.5);
  w = bitmap.width * scale;
  h = bitmap.height * scale;
  raster = strike_raster(&bitmap, tint);
  gfnt_color_bitmap_free(&bitmap);
  if (!raster) {
    return GLAYPAINT_ERR_OOM;
  }
  memset(&params, 0, sizeof params);
  s = gshscene_store_intern_image(t->h.store, raster, &params, &pixels);
  gimg_raster_destroy(raster);
  if (s != GSHSCENE_OK) {
    return from_scene(s);
  }
  gshscene_image_paint_init(&ip);
  ip.image = pixels;
  {
    const double lin[4] = {scale, 0, 0, scale}, at[2] = {x, y};
    if (gshgeom_map_from_matrix(2, lin, at, &ip.map) != GSHGEOM_OK) {
      gshscene_resource_release(pixels);
      return GLAYPAINT_ERR_INTERNAL;
    }
  }
  ip.extend_x = ip.extend_y = GSHSCENE_IMAGE_EXTEND_PAD;
  ip.magnify = GSHSCENE_IMAGE_FILTER_LINEAR;
  ip.minify = GSHSCENE_IMAGE_FILTER_LINEAR;
  s = gshscene_store_intern_image_paint(t->h.store, &ip, &picture);
  if (s == GSHSCENE_OK) {
    if (gshgeom_path_create(NULL, NULL, 2, &path) != GSHGEOM_OK || gshgeom_path_add_rect(path, x, y, w, h, 0, 0) != GSHGEOM_OK) {
      s = GSHSCENE_ERR_OOM;
    }
    else {
      s = gshscene_store_intern_path(t->h.store, path, &shape);
    }
    gshgeom_path_destroy(path);
  }
  r = from_scene(s);
  if (r == GLAYPAINT_OK && (r = t->h.activate(t->h.user, node)) == GLAYPAINT_OK && (r = t->h.count_item(t->h.user)) == GLAYPAINT_OK) {
    memset(&paint, 0, sizeof paint);
    paint.kind = GSHSCENE_PAINT_IMAGE;
    paint.rgba[3] = 1.0;
    paint.resource = picture;
    r = from_scene(gshscene_list_fill(t->h.list, shape, map, GSHGEOM_FILL_NONZERO, &paint, 0, 0.0));
  }
  if (shape) {
    gshscene_resource_release(shape);
  }
  if (picture) {
    gshscene_resource_release(picture);
  }
  gshscene_resource_release(pixels);
  *drawn = r == GLAYPAINT_OK;
  *outline = !*drawn || image.draw_outlines;
  return r;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Glyphs of the `SVG ` table                                                                                         */
/* ---------------------------------------------------------------------------------------------------------------- */

typedef struct Buffer {
  char * p;
  size_t n, cap;
  bool failed;
} Buffer;

static void * text_alloc(GLAYPAINT_Text * t, size_t n) {
  return t->h.painter->allocator.malloc_fn(t->h.painter->allocator.ctx, n);
}

static void text_free(GLAYPAINT_Text * t, void * p) {
  t->h.painter->allocator.free_fn(t->h.painter->allocator.ctx, p);
}

static void put(GLAYPAINT_Text * t, Buffer * b, const char * text, size_t length) {
  if (b->failed) {
    return;
  }
  if (b->n + length > b->cap) {
    size_t cap = b->cap ? b->cap : 1024;
    char * grown;
    while (cap < b->n + length) {
      cap *= 2;
    }
    if (!(grown = text_alloc(t, cap))) {
      b->failed = true;
      return;
    }
    if (b->n) {
      memcpy(grown, b->p, b->n);
    }
    text_free(t, b->p);
    b->p = grown;
    b->cap = cap;
  }
  memcpy(b->p + b->n, text, length);
  b->n += length;
}

__attribute__((format(printf, 3, 4))) static void putf(GLAYPAINT_Text * t, Buffer * b, const char * format, ...) {
  char line[256];
  va_list args;
  int n;
  va_start(args, format);
  n = vsnprintf(line, sizeof line, format, args);
  va_end(args);
  if (n > 0 && (size_t)n < sizeof line) {
    put(t, b, line, (size_t)n);
  }
}

/** The first `needle` at or after `from` in the `length` bytes of `text`, or `length`. */
static size_t find(const char * text, size_t length, size_t from, const char * needle) {
  size_t n = strlen(needle);
  for (size_t i = from; n && i + n <= length; i++) {
    if (!memcmp(text + i, needle, n)) {
      return i;
    }
  }
  return length;
}

/** The root element's start tag: `*start` at its `<`, `*end` after its `>`. */
static bool root_tag(const char * text, size_t length, size_t * start, size_t * end) {
  size_t i = 0;
  while (i < length) {
    char quote = 0;
    if (text[i] != '<') {
      i++;
      continue;
    }
    if (i + 3 < length && !memcmp(text + i, "<!--", 4)) {
      i = find(text, length, i + 4, "-->") + 3;
      continue;
    }
    if (i + 1 < length && (text[i + 1] == '?' || text[i + 1] == '!')) {
      i = find(text, length, i + 2, ">") + 1;
      continue;
    }
    *start = i;
    for (i++; i < length; i++) {
      if (quote) {
        quote = text[i] == quote ? 0 : quote;
      }
      else if (text[i] == '"' || text[i] == '\'') {
        quote = text[i];
      }
      else if (text[i] == '>') {
        *end = i + 1;
        return true;
      }
    }
  }
  return false;
}

/** The value of attribute `name` in the tag `tag`, copied into `out` (empty when the tag has none that fits). */
static void tag_attribute(const char * tag, size_t length, const char * name, char * out, size_t size) {
  size_t n = strlen(name);
  out[0] = 0;
  for (size_t i = find(tag, length, 0, name); i < length; i = find(tag, length, i + 1, name)) {
    size_t j = i + n;
    char quote;
    size_t end;
    if (!i || !strchr(" \t\r\n", tag[i - 1])) {
      continue;
    }
    while (j < length && strchr(" \t\r\n", tag[j])) {
      j++;
    }
    if (j >= length || tag[j] != '=') {
      continue;
    }
    for (j++; j < length && strchr(" \t\r\n", tag[j]); j++) {
    }
    if (j >= length || (tag[j] != '"' && tag[j] != '\'')) {
      return;
    }
    quote = tag[j++];
    for (end = j; end < length && tag[end] != quote; end++) {
    }
    if (end - j < size) {
      memcpy(out, tag + j, end - j);
      out[end - j] = 0;
    }
    return;
  }
}

static unsigned byte_of(double v) {
  return (unsigned)(unit01(v) * 255.0 + 0.5);
}

/** `picture` under `map` as a silhouette in `tint`, as a shadow and the mask of `background-clip: text` take a color glyph. */
static GLAYPAINT_Result tinted(GLAYPAINT_Text * t, const GSHSCENE_Resource * picture, const GSHGEOM_Map * map, const double * tint) {
  GSHSCENE_Filter filter;
  GSHSCENE_Filter_Primitive p;
  static const GSHSCENE_Filter_Input source = {GSHSCENE_FILTER_INPUT_SOURCE_GRAPHIC, 0};
  const GSHSCENE_Resource * res = NULL;
  double values[20] = {0};
  GLAYPAINT_Result r;
  values[4] = unit01(tint[0]);
  values[9] = unit01(tint[1]);
  values[14] = unit01(tint[2]);
  values[18] = unit01(tint[3]);
  memset(&p, 0, sizeof p);
  p.kind = GSHSCENE_FILTER_COLOR_MATRIX;
  p.mode = GSHSCENE_FILTER_MATRIX_MATRIX;
  p.value_count = 20;
  p.values = values;
  p.input_count = 1;
  p.inputs = &source;
  memset(&filter, 0, sizeof filter);
  filter.region_mode = GSHSCENE_FILTER_REGION_AUTO;
  filter.color_space = GSHSCENE_FILTER_SPACE_SRGB;
  filter.primitive_count = 1;
  filter.primitives = &p;
  if ((r = from_scene(gshscene_store_intern_filter(t->h.store, &filter, &res))) != GLAYPAINT_OK) {
    return r;
  }
  r = glaypaint__filter_group_push(t->h.list, res, NULL, false, 1.0, (unsigned)GSHSCENE_COMPOSITE_SRC_OVER);
  if (r == GLAYPAINT_OK) {
    GSHSCENE_Result sr = gshscene_list_instance(t->h.list, picture, map, 0, 0.0), q = gshscene_list_group_pop(t->h.list);
    r = from_scene(sr != GSHSCENE_OK ? sr : q);
  }
  gshscene_resource_release(res);
  return r;
}

/**
 * The document that draws glyph `glyph` alone (OpenType, "SVG", "Glyph identifiers"): the font's document as definitions, and a
 * `use` of its element `glyphID`, in a viewport of three ems with the glyph origin one em in and two down, a font unit to a unit.
 * The text color is `currentColor`, the palette's entries are the variables `--colorN`, and the initial fill is black.
 */
static void glyph_document(GLAYPAINT_Text * t, Buffer * b, const char * text, size_t length, uint32_t glyph, double upem,
    const double rgba[4], const TextPalette * pal) {
  size_t start = 0, end = 0;
  char id[32], mine[32], box[128], n[3][NUMBER_TEXT];
  if (!root_tag(text, length, &start, &end)) {
    return;
  }
  putf(t, b, "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" viewBox=\"%s %s %s %s\"",
      glaypaint__format_number(n[0], -upem, 9), glaypaint__format_number(n[1], -2 * upem, 9), glaypaint__format_number(n[2], 3 * upem, 9), n[2]);
  putf(t, b, " color=\"rgb(%u,%u,%u)\" style=\"", byte_of(rgba[0]), byte_of(rgba[1]), byte_of(rgba[2]));
  for (size_t i = 0; pal && i < pal->count; i++) {
    const double * c = pal->rgba[i];
    putf(t, b, "--color%u:rgba(%u,%u,%u,%s);", (unsigned)i, byte_of(c[0]), byte_of(c[1]), byte_of(c[2]), glaypaint__format_number(n[0], unit01(c[3]), 6));
  }
  putf(t, b, "\"><defs>");
  tag_attribute(text + start, end - start, "id", id, sizeof id);
  snprintf(mine, sizeof mine, "glyph%u", (unsigned)glyph);
  put(t, b, text + start, 4); /* "<svg" */
  if (!strcmp(id, mine) && find(text + start, end - start, 0, "overflow") == end - start) {
    putf(t, b, " overflow=\"visible\"");
  }
  put(t, b, text + start + 4, length - start - 4);
  putf(t, b, "</defs>");
  tag_attribute(text + start, end - start, "viewBox", box, sizeof box);
  {
    double v[4];
    const char * at = box;
    int got = 0;
    for (; got < 4; got++) {
      size_t used = 0;
      while (*at == ' ' || *at == ',' || (*at >= '\t' && *at <= '\r')) {
        at++;
      }
      if (gmath_decimal_parse(at, strlen(at), &v[got], &used, NULL) != GMATH_OK) {
        break;
      }
      at += used;
    }
    if (got == 4 && v[2] > 0 && v[3] > 0 && strcmp(id, mine)) {
      const double scale = upem / (v[2] > v[3] ? v[2] : v[3]);
      putf(t, b, "<g transform=\"scale(%s) translate(%s %s)\"><use xlink:href=\"#%s\"/></g></svg>", glaypaint__format_number(n[0], scale, 9),
          glaypaint__format_number(n[1], -v[0], 9), glaypaint__format_number(n[2], -v[1], 9), mine);
      return;
    }
  }
  putf(t, b, "<use xlink:href=\"#%s\" width=\"%s\" height=\"%s\"/></svg>", mine, glaypaint__format_number(n[0], upem, 9), n[0]);
}

GLAYPAINT_Result glaypaint__text_svg_glyph(GLAYPAINT_Text * t, const TextFace * face, const GMARK_CSS_Computed_Style * style, uint32_t glyph,
    double size, size_t node, const GSHGEOM_Map * map, const TextPalette * pal, const double rgba[4], const double * tint, bool * drawn) {
  GFNT_SvgDocument doc;
  GFNT_Blob * blob = NULL;
  GLAYPAINT_Surface surface;
  const GSHSCENE_Resource * picture = NULL;
  Buffer b = {NULL, 0, 0, false};
  const char * text;
  size_t length;
  uint16_t upem = 0;
  bool found = false;
  GLAYPAINT_Result r;
  *drawn = false;
  if (!(size > 0) || gfnt_face_glyph_svg(face->face, glyph, &doc, &found, NULL) != GFNT_OK || !found ||
      gfnt_face_units_per_em(face->face, &upem, NULL) != GFNT_OK || !upem) {
    return GLAYPAINT_OK;
  }
  text = (const char *)doc.data;
  length = doc.length;
  if (doc.compressed) {
    GFNT_Result f = gfnt_svg_document_inflate(face->face, &doc, NULL, &blob, NULL);
    if (f != GFNT_OK) {
      return f == GFNT_ERR_OOM || f == GFNT_ERR_LIMIT ? from_font(f) : GLAYPAINT_OK; /* a document that does not inflate: the outline */
    }
    text = (const char *)gfnt_blob_data(blob);
    length = gfnt_blob_size(blob);
  }
  if ((r = t->h.surface(t->h.user, node, &surface)) == GLAYPAINT_OK) {
    glyph_document(t, &b, text, length, glyph, upem, rgba, pal);
    if (b.failed) {
      r = GLAYPAINT_ERR_OOM;
    }
    else if (b.n) {
      r = glaypaint__svg_image(&surface, style, b.p, b.n, NULL, NULL, 3 * size, 3 * size, &picture);
    }
  }
  text_free(t, b.p);
  gfnt_blob_destroy(blob);
  if (r == GLAYPAINT_OK && picture && (r = t->h.count_item(t->h.user)) == GLAYPAINT_OK) {
    r = tint ? tinted(t, picture, map, tint) : from_scene(gshscene_list_instance(t->h.list, picture, map, 0, 0.0));
    *drawn = r == GLAYPAINT_OK;
  }
  gshscene_resource_release(picture);
  return r;
}
