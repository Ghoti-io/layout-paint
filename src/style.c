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
 * The properties the painter reads and the readers of computed values: keywords, colors and lengths.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "internal.h"

#include <ghoti.io/layout/length.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The properties the painter does not draw yet, from the drawn-state table (tools/ledger/paint-state.tsv). */
static const struct {
  const char * property;
  const char * owner;
} g_refused[] = {
#include "refused.inc"
};

size_t glaypaint__refused_table_count(void) {
  return sizeof g_refused / sizeof g_refused[0];
}

bool glaypaint__refused_table_at(size_t index, const char ** property, const char ** owner) {
  if (index >= glaypaint__refused_table_count()) {
    return false;
  }
  *property = g_refused[index].property;
  *owner = g_refused[index].owner;
  return true;
}

static GLAYPAINT_Result missing(GLAYPAINT_Error * error, const char * name) {
  if (error) {
    error->result = GLAYPAINT_ERR_INVALID;
    error->field = "registry";
    snprintf(error->message, sizeof error->message, "the registry has no property %s, which the painter reads", name);
  }
  return GLAYPAINT_ERR_INVALID;
}

#define FIND(field, name)                                                                                            \
  do {                                                                                                               \
    if (!((field) = gmark_css_registry_find_property(painter->registry, (name), strlen(name)))) {                    \
      return missing(error, (name));                                                                                 \
    }                                                                                                                \
  } while (0)

GLAYPAINT_Result glaypaint__props_init(GLAYPAINT_Painter * painter, GLAYPAINT_Error * error) {
  static const char * const color[4] = {"border-top-color", "border-right-color", "border-bottom-color", "border-left-color"};
  static const char * const style[4] = {"border-top-style", "border-right-style", "border-bottom-style", "border-left-style"};
  static const char * const width[4] = {"border-top-width", "border-right-width", "border-bottom-width", "border-left-width"};
  static const char * const padding[4] = {"padding-top", "padding-right", "padding-bottom", "padding-left"};
  static const char * const radius[4] = {"border-top-left-radius", "border-top-right-radius", "border-bottom-right-radius",
      "border-bottom-left-radius"};
  GLAYPAINT_Props * p = &painter->props;
  memset(p, 0, sizeof *p);
  for (int i = 0; i < 4; i++) {
    FIND(p->border_color[i], color[i]);
    FIND(p->border_style[i], style[i]);
    FIND(p->border_width[i], width[i]);
    FIND(p->padding[i], padding[i]);
    FIND(p->radius[i], radius[i]);
  }
  {
    static const char * const clip[4] = {"border-top-clip", "border-right-clip", "border-bottom-clip", "border-left-clip"};
    static const char * const shape[4] = {"corner-top-left-shape", "corner-top-right-shape", "corner-bottom-right-shape",
        "corner-bottom-left-shape"};
    for (int i = 0; i < 4; i++) {
      FIND(p->border_clip[i], clip[i]);
      FIND(p->corner_shape[i], shape[i]);
    }
    FIND(p->border_limit, "border-limit");
  }
  FIND(p->background_color, "background-color");
  FIND(p->background_clip, "background-clip");
  FIND(p->background_image, "background-image");
  FIND(p->outline_color, "outline-color");
  FIND(p->outline_style, "outline-style");
  FIND(p->outline_width, "outline-width");
  FIND(p->outline_offset, "outline-offset");
  FIND(p->visibility, "visibility");
  FIND(p->color, "color");
  FIND(p->box_sizing, "box-sizing");
  FIND(p->overflow_x, "overflow-x");
  FIND(p->overflow_y, "overflow-y");
  FIND(p->backface_visibility, "backface-visibility");
  FIND(p->perspective, "perspective");
  FIND(p->print_color_adjust, "print-color-adjust");
  FIND(p->appearance, "appearance");
  FIND(p->accent_color, "accent-color");
  FIND(p->text_shadow, "text-shadow");

  painter->refused = painter->allocator.calloc_fn(painter->allocator.ctx, glaypaint__refused_table_count() + 1, sizeof *painter->refused);
  if (!painter->refused) {
    if (error) {
      error->result = GLAYPAINT_ERR_OOM;
      error->field = NULL;
      snprintf(error->message, sizeof error->message, "out of memory");
    }
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; i < glaypaint__refused_table_count(); i++) {
    GMARK_CSS_Property_Id id = gmark_css_registry_find_property(painter->registry, g_refused[i].property, strlen(g_refused[i].property));
    if (!id) {
      return missing(error, g_refused[i].property);
    }
    painter->refused[i].property = g_refused[i].property;
    painter->refused[i].owner = g_refused[i].owner;
    painter->refused[i].id = id;
  }
  painter->refused_count = glaypaint__refused_table_count();
  return GLAYPAINT_OK;
}

static const GMARK_CSS_Value * single(const GMARK_CSS_Value * v) {
  return v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1 ? &v->children[0] : v;
}

double glaypaint__read_corner_shape(const GMARK_CSS_Value * v) {
  /* The computed value is `superellipse(K)` (the keywords are already that). Infinity is a 1e308 of either sign. */
  const GMARK_CSS_Value * a;
  if (v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1) {
    v = &v->children[0];
  }
  if (!v || v->kind != GMARK_CSS_VAL_FUNCTION || v->child_count != 1) {
    return 1;
  }
  a = &v->children[0];
  if (a->kind == GMARK_CSS_VAL_NUMBER || a->kind == GMARK_CSS_VAL_INTEGER) {
    return a->number > 1e300 ? 1e308 : a->number < -1e300 ? -1e308 : a->number;
  }
  if (a->kind == GMARK_CSS_VAL_ZERO) {
    return 0;
  }
  if (a->kind == GMARK_CSS_VAL_KEYWORD && a->text.data && a->text.length >= 8) {
    return a->text.data[0] == '-' ? -1e308 : 1e308;
  }
  return 1;
}

bool glaypaint__is_keyword(const GMARK_CSS_Value * v, const char * word) {
  size_t n = strlen(word);
  v = single(v);
  if (!v || v->kind != GMARK_CSS_VAL_KEYWORD || !v->text.data || v->text.length != n) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    char c = v->text.data[i];
    if (c >= 'A' && c <= 'Z') {
      c = (char)(c - 'A' + 'a');
    }
    if (c != word[i]) {
      return false;
    }
  }
  return true;
}

void glaypaint__quantize_color(const double raw[4], double rgba[4]) {
  /* A browser holds a color in bytes and composites its premultiplied bytes: the alpha is rounded to a byte and each
     channel's product with it to a byte, which is what the sink is given back as a straight color. */
  double a8 = (double)(int64_t)(raw[3] * 255.0 + 0.5);
  if (a8 <= 0) {
    rgba[0] = rgba[1] = rgba[2] = rgba[3] = 0;
    return;
  }
  rgba[3] = a8 / 255.0;
  for (int k = 0; k < 3; k++) {
    double c8 = (double)(int64_t)(raw[k] + 0.5);
    double premult8 = (double)(int64_t)(c8 * a8 / 255.0 + 0.5);
    rgba[k] = premult8 / a8;
  }
}

bool glaypaint__is_currentcolor(const GMARK_CSS_Value * v) {
  v = single(v);
  if (!v) {
    return false;
  }
  if (v->kind == GMARK_CSS_VAL_KEYWORD) {
    return glaypaint__is_keyword(v, "currentcolor");
  }
  return v->kind == GMARK_CSS_VAL_COLOR && v->color && v->color->kind == GMARK_CSS_COLOR_KEYWORD &&
      v->color->keyword == GMARK_CSS_COLOR_KW_CURRENTCOLOR;
}

GLAYPAINT_ColorKind glaypaint__read_color(const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Value * v, double rgba[4]) {
  const GMARK_CSS_Color * c;
  double raw[4];
  v = single(v);
  if (!v) {
    return GLAYPAINT_COLOR_ERROR;
  }
  if (v->kind == GMARK_CSS_VAL_KEYWORD) {
    if (glaypaint__is_keyword(v, "currentcolor")) {
      const GMARK_CSS_Value_Set * set = NULL;
      const GMARK_CSS_Value * used;
      if (gmark_css_computed_used_color(style, &set) != GMARK_CSS_OK || !set) {
        return GLAYPAINT_COLOR_ERROR;
      }
      used = single(gmark_css_value_set_root(set));
      /* The used `color` is a color, never the keyword: a keyword here would loop. */
      if (!used || used->kind != GMARK_CSS_VAL_COLOR || !used->color || used->color->keyword == GMARK_CSS_COLOR_KW_CURRENTCOLOR) {
        return GLAYPAINT_COLOR_ERROR;
      }
      return glaypaint__read_color(style, used, rgba);
    }
    if (glaypaint__is_keyword(v, "transparent")) {
      rgba[0] = rgba[1] = rgba[2] = rgba[3] = 0;
      return GLAYPAINT_COLOR_OK;
    }
    return GLAYPAINT_COLOR_NOT_SRGB;
  }
  if (v->kind != GMARK_CSS_VAL_COLOR || !v->color) {
    return GLAYPAINT_COLOR_ERROR;
  }
  c = v->color;
  if (c->kind == GMARK_CSS_COLOR_KEYWORD) {
    if (c->keyword == GMARK_CSS_COLOR_KW_CURRENTCOLOR) {
      GMARK_CSS_Value k;
      memset(&k, 0, sizeof k);
      k.kind = GMARK_CSS_VAL_KEYWORD;
      k.text.data = "currentcolor";
      k.text.length = 12;
      return glaypaint__read_color(style, &k, rgba);
    }
    if (c->keyword == GMARK_CSS_COLOR_KW_TRANSPARENT) {
      rgba[0] = rgba[1] = rgba[2] = rgba[3] = 0;
      return GLAYPAINT_COLOR_OK;
    }
    if (c->keyword == GMARK_CSS_COLOR_KW_SYSTEM || c->keyword == GMARK_CSS_COLOR_KW_DEPRECATED) {
      return GLAYPAINT_COLOR_NOT_SRGB;
    }
  }
  if (!gmark_css_color_srgb(c, raw)) {
    return GLAYPAINT_COLOR_NOT_SRGB;
  }
  glaypaint__quantize_color(raw, rgba);
  return GLAYPAINT_COLOR_OK;
}

bool glaypaint__read_length(const GMARK_CSS_Value * v, double zoom, double dpr, double basis, double * out) {
  double px;
  v = single(v);
  if (!v) {
    return false;
  }
  if (v->kind == GMARK_CSS_VAL_ZERO) {
    *out = 0;
    return true;
  }
  if (v->kind == GMARK_CSS_VAL_DIMENSION && v->unit == GMARK_CSS_UNIT_PX) {
    *out = v->number * zoom * dpr;
    return true;
  }
  if (v->kind == GMARK_CSS_VAL_PERCENTAGE) {
    if (!gmark_css_percentage_resolve(v, basis, &px)) {
      return false;
    }
    *out = px;
    return true;
  }
  /* A calculation: layout's reader works in its own units, so the basis goes in as CSS px and the answer is truncated to 1/64. */
  {
    GLAY_Unit b, got;
    GLAY_LengthKind kind;
    bool clamped = false;
    if (!glay_unit_from_px(basis / dpr, &b, &clamped) ||
        glay_length_resolve(v, &b, zoom, &got, &kind, &clamped, NULL) != GLAY_OK || kind != GLAY_LENGTH_RESOLVED) {
      return false;
    }
    *out = glay_unit_to_px(got) * dpr;
    return true;
  }
}

double glaypaint__snap(double v) {
  /* No libm (check-libm): floor by truncation. The magnitudes here are device pixels, far inside int64. */
  double f;
  v += 0.5;
  if (!(v > -4.0e15 && v < 4.0e15)) {
    return v;
  }
  f = (double)(int64_t)v;
  return f > v ? f - 1.0 : f;
}
