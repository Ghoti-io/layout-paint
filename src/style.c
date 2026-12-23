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
#include <ghoti.io/math/basic.h>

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

bool glaypaint__later_item(GLAY_PaintKind kind, const char ** feature, const char ** owner) {
  static const struct {
    GLAY_PaintKind kind;
    const char * feature;
    const char * owner;
  } later[] = {
      {GLAY_PAINT_PAGE_MARKS, "marks", "7.PT4"},
      {GLAY_PAINT_PAGE_BACKGROUND, "the background of a page", "7.PT4"},
      {GLAY_PAINT_PAGE_BORDERS, "the borders of a page", "7.PT4"},
  };
  for (size_t i = 0; i < sizeof later / sizeof later[0]; i++) {
    if (later[i].kind == kind) {
      *feature = later[i].feature;
      *owner = later[i].owner;
      return true;
    }
  }
  return false;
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
  FIND(p->display, "display");
  FIND(p->background_clip, "background-clip");
  FIND(p->empty_cells, "empty-cells");
  FIND(p->background_image, "background-image");
  FIND(p->box_shadow_offset, "box-shadow-offset");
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
  FIND(p->rule_overlap, "rule-overlap");
  {
    static const char * const rule[2][9] = {
        {"column-rule-width", "column-rule-style", "column-rule-color", "column-rule-break", "column-rule-visibility-items",
            "column-rule-inset-cap-start", "column-rule-inset-cap-end", "column-rule-inset-junction-start", "column-rule-inset-junction-end"},
        {"row-rule-width", "row-rule-style", "row-rule-color", "row-rule-break", "row-rule-visibility-items", "row-rule-inset-cap-start",
            "row-rule-inset-cap-end", "row-rule-inset-junction-start", "row-rule-inset-junction-end"}};
    for (int i = 0; i < 2; i++) {
      FIND(p->rule_width[i], rule[i][0]);
      FIND(p->rule_style[i], rule[i][1]);
      FIND(p->rule_color[i], rule[i][2]);
      FIND(p->rule_break[i], rule[i][3]);
      FIND(p->rule_items[i], rule[i][4]);
      for (int k = 0; k < 4; k++) {
        FIND(p->rule_inset[i][k / 2][k % 2], rule[i][5 + k]);
      }
    }
  }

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

bool glaypaint__inline_flow(const GMARK_CSS_Value * display) {
  /* `inline`, or a list of its parts: `inline flow list-item`. */
  const size_t n = display && display->kind == GMARK_CSS_VAL_LIST ? display->child_count : 0;
  bool outside = n == 0 && glaypaint__is_keyword(display, "inline");
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * part = &display->children[i];
    if (glaypaint__is_keyword(part, "inline")) {
      outside = true;
    }
    else if (!glaypaint__is_keyword(part, "flow") && !glaypaint__is_keyword(part, "list-item")) {
      return false;
    }
  }
  return outside;
}

void glaypaint__quantize_color(const double raw[4], double rgba[4]) {
  /* A browser holds a color in bytes and composites its premultiplied bytes: the alpha is rounded to a byte and each
     channel's product with it to a byte, which is what the sink is given back as a straight color. A color outside sRGB (only a
     wide target keeps one) has no byte to be held in and is left as it is. */
  double a8 = gmath_trunc(raw[3] * 255.0 + 0.5);
  if (a8 <= 0) {
    rgba[0] = rgba[1] = rgba[2] = rgba[3] = 0;
    return;
  }
  rgba[3] = a8 / 255.0;
  for (int k = 0; k < 3; k++) {
    if (raw[k] < -0.5 || raw[k] > 255.5) {
      rgba[k] = raw[k] / 255.0;
      continue;
    }
    {
      double c8 = gmath_trunc(raw[k] + 0.5);
      double premult8 = gmath_trunc(c8 * a8 / 255.0 + 0.5);
      rgba[k] = premult8 / a8;
    }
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

GLAYPAINT_ColorKind glaypaint__read_color(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Value * v, double rgba[4]) {
  GMARK_CSS_Color_Value value;
  GLAYPAINT_ColorKind kind;
  const GMARK_CSS_Value * one = single(v);
  if (one && one->kind == GMARK_CSS_VAL_COLOR && one->color && one->color->kind != GMARK_CSS_COLOR_KEYWORD) {
    /* The forms that are sRGB as written keep their bytes (no conversion's rounding). */
    double raw[4];
    if (gmark_css_color_srgb(one->color, raw) && raw[0] >= 0 && raw[0] <= 255 && raw[1] >= 0 && raw[1] <= 255 && raw[2] >= 0 && raw[2] <= 255) {
      glaypaint__quantize_color(raw, rgba);
      return GLAYPAINT_COLOR_OK;
    }
  }
  kind = glaypaint__color_value(painter, style, v, &value);
  if (kind != GLAYPAINT_COLOR_OK) {
    return kind;
  }
  return glaypaint__color_finish(&value, glaypaint__gamut(painter), rgba) ? GLAYPAINT_COLOR_OK : GLAYPAINT_COLOR_UNRESOLVED;
}

bool glaypaint__read_length(const GMARK_CSS_Value * v, double zoom, double basis, double * out) {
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
    *out = v->number * zoom;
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
    if (!glay_unit_from_px(basis, &b, &clamped) ||
        glay_length_resolve(v, &b, zoom, &got, &kind, &clamped, NULL) != GLAY_OK || kind != GLAY_LENGTH_RESOLVED) {
      return false;
    }
    *out = glay_unit_to_px(got);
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
  f = gmath_trunc(v);
  return f > v ? f - 1.0 : f;
}
