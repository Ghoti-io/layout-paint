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
 * Colors for painting (CSS Color 4 and 5): any computed form of a color as straight sRGB numbers, gamut mapped to the target's gamut
 * (CSS Color 4, "CSS Gamut Mapping", by markup's implementation of it), and the space the scene is told those numbers are in.
 *
 * Every color the painter records is in sRGB coordinates. With the sRGB target a mapped color lies in 0 to 1 and the paint names no
 * space (the target's). With a wider target (GLAYPAINT_Options::target_space) a color outside sRGB keeps coordinates below 0 or
 * above 1, so the paint names sRGB, and the sink converts to the target. Such a color is given to the scene in linear sRGB: the
 * extended sRGB curve is mirrored about zero (CSS Color 4), which a sink need not do with a negative encoded channel, and linear
 * values need no curve at all.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "internal.h"
#include "paintimg.h"

#include <ghoti.io/markup/css/css_forced_colors.h>
#include <ghoti.io/math/elementary.h>

#include <stdint.h>
#include <string.h>

GMARK_CSS_Gamut glaypaint__gamut(const GLAYPAINT_Painter * painter) {
  switch (painter ? painter->target_space : GLAYPAINT_TARGET_SRGB) {
    case GLAYPAINT_TARGET_DISPLAY_P3: return GMARK_CSS_GAMUT_DISPLAY_P3;
    case GLAYPAINT_TARGET_REC2020: return GMARK_CSS_GAMUT_REC2020;
    default: return GMARK_CSS_GAMUT_SRGB;
  }
}

void glaypaint__label_space(const GLAYPAINT_Painter * painter, GSHSCENE_Color_Space * space) {
  if (painter && painter->target_space != GLAYPAINT_TARGET_SRGB && space->primaries == 0 && space->transfer == 0) {
    space->primaries = GCOL_PRIMARIES_SRGB;
    space->transfer = GCOL_TRANSFER_SRGB;
    space->gamma = 0.0;
  }
}

static double to_linear(double v) {
  const double a = v < 0 ? -v : v, linear = a <= 0.04045 ? a / 12.92 : gmath_pow((a + 0.055) / 1.055, 2.4);
  return v < 0 ? -linear : linear;
}

double glaypaint__luminance(const double rgb[3]) {
  return 0.2126 * to_linear(rgb[0]) + 0.7152 * to_linear(rgb[1]) + 0.0722 * to_linear(rgb[2]);
}

void glaypaint__extended_to_linear(double rgba[4], GSHSCENE_Color_Space * space) {
  if (space->primaries != GCOL_PRIMARIES_SRGB || space->transfer != GCOL_TRANSFER_SRGB ||
      (rgba[0] >= 0 && rgba[0] <= 1 && rgba[1] >= 0 && rgba[1] <= 1 && rgba[2] >= 0 && rgba[2] <= 1)) {
    return;
  }
  for (int k = 0; k < 3; k++) {
    rgba[k] = to_linear(rgba[k]);
  }
  space->transfer = GCOL_TRANSFER_LINEAR;
}

void glaypaint__label_paint(const GLAYPAINT_Painter * painter, double rgba[4], GSHSCENE_Color_Space * space) {
  glaypaint__label_space(painter, space);
  glaypaint__extended_to_linear(rgba, space);
}

static const GMARK_CSS_Value * only(const GMARK_CSS_Value * v) {
  return v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1 ? &v->children[0] : v;
}

/** A `device-cmyk()` component as a number in 0 to 1 (`none` is 0); false when it is not one yet. */
static bool cmyk_part(const GMARK_CSS_Color_Component * p, double * out) {
  if (p->kind == GMARK_CSS_COMP_NONE) {
    *out = 0.0;
  }
  else if (p->kind == GMARK_CSS_COMP_NUMBER || p->kind == GMARK_CSS_COMP_PERCENT) {
    *out = p->kind == GMARK_CSS_COMP_PERCENT ? p->value / 100.0 : p->value;
  }
  else {
    return false;
  }
  *out = *out < 0.0 ? 0.0 : *out > 1.0 ? 1.0 : *out;
  return true;
}

/**
 * `device-cmyk()` with no `@color-profile` for it (CSS Color 5, "device-cmyk"): the naive conversion to sRGB.
 */
static bool cmyk_value(const GMARK_CSS_Color * color, GMARK_CSS_Color_Value * out) {
  double c[4], alpha = 1.0;
  if (color->component_count != 4) {
    return false;
  }
  for (size_t i = 0; i < 4; i++) {
    if (!cmyk_part(&color->components[i], &c[i])) {
      return false;
    }
  }
  if (color->alpha_written && !cmyk_part(&color->alpha, &alpha)) {
    return false;
  }
  memset(out, 0, sizeof *out);
  out->space = GMARK_CSS_SPACE_SRGB;
  for (int i = 0; i < 3; i++) {
    const double ink = c[i] * (1.0 - c[3]) + c[3];
    out->c[i] = 1.0 - (ink < 1.0 ? ink : 1.0);
  }
  out->alpha = alpha;
  return true;
}

/** `color(--space ...)` through the platform's profile; an unknown space, or none, is an invalid color: transparent black. */
static GLAYPAINT_ColorKind custom_value(const GLAYPAINT_Painter * painter, const GMARK_CSS_Color * color, GMARK_CSS_Color_Value * out) {
  enum { MOST = 16 };
  const GLAYPAINT_Platform * platform = painter ? painter->platform : NULL;
  double parts[MOST], rgb[3] = {0, 0, 0};
  if (color->component_count > MOST || color->has_unresolved) {
    return GLAYPAINT_COLOR_UNRESOLVED;
  }
  for (size_t i = 0; i < color->component_count; i++) {
    const GMARK_CSS_Color_Component * c = &color->components[i];
    parts[i] = c->kind == GMARK_CSS_COMP_PERCENT ? c->value / 100.0 : c->kind == GMARK_CSS_COMP_NUMBER ? c->value : 0.0;
  }
  memset(out, 0, sizeof *out);
  out->space = GMARK_CSS_SPACE_SRGB;
  if (platform && platform->size >= offsetof(GLAYPAINT_Platform, color_profile) + sizeof platform->color_profile && platform->color_profile &&
      platform->color_profile(platform->user, color->name.data, color->name.length, parts, color->component_count, rgb)) {
    memcpy(out->c, rgb, sizeof rgb);
    out->alpha = !color->alpha_written ? 1.0
        : color->alpha.kind == GMARK_CSS_COMP_PERCENT ? color->alpha.value / 100.0
        : color->alpha.kind == GMARK_CSS_COMP_NUMBER ? color->alpha.value : 0.0;
  }
  return GLAYPAINT_COLOR_OK;
}

typedef struct Resolver {
  const GLAYPAINT_Painter * painter;
  const GMARK_CSS_Computed_Style * style;
} Resolver;

/*
 * A color inside a computed color that the CSS library cannot compute by itself (also in a mix or a relative color): a system color
 * from the palette of the environment the style was computed in, and `color()` in a custom space through the platform's profile.
 */
static bool resolve_inner(void * user, const GMARK_CSS_Color * color, GMARK_CSS_Color_Scheme scheme, double rgba[4]) {
  const Resolver * with = user;
  double c[4];
  (void)scheme; /* the style's own used scheme, which is the one asked for */
  if (color->kind == GMARK_CSS_COLOR_FUNCTION && color->space == GMARK_CSS_SPACE_CUSTOM) {
    GMARK_CSS_Color_Value value;
    if (custom_value(with->painter, color, &value) != GLAYPAINT_COLOR_OK) {
      return false;
    }
    memcpy(c, value.c, 3 * sizeof *c);
    c[3] = value.alpha;
  }
  else if (color->kind != GMARK_CSS_COLOR_KEYWORD || !gmark_css_computed_system_color(with->style, color->name.data, color->name.length, c)) {
    return false;
  }
  for (int k = 0; k < 3; k++) {
    rgba[k] = c[k] * 255.0;
  }
  rgba[3] = c[3];
  return true;
}

GLAYPAINT_ColorKind glaypaint__color_value(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Value * v, GMARK_CSS_Color_Value * out) {
  GMARK_CSS_Color_Paint_Options po = gmark_css_color_paint_options_default();
  const GMARK_CSS_Value_Set * set = NULL;
  const GMARK_CSS_Value * used = NULL;
  bool resolved = false;
  Resolver with = {painter, style};
  v = only(v);
  if (!v) {
    return GLAYPAINT_COLOR_ERROR;
  }
  if (gmark_css_computed_used_color(style, &set) == GMARK_CSS_OK && set) {
    used = only(gmark_css_value_set_root(set));
  }
  po.scheme = glaypaint__dark(style) ? GMARK_CSS_SCHEME_DARK : GMARK_CSS_SCHEME_LIGHT;
  po.resolve_color = resolve_inner;
  po.user = &with;
  if (used && used->kind == GMARK_CSS_VAL_COLOR && used->color && used->color->keyword != GMARK_CSS_COLOR_KW_CURRENTCOLOR) {
    po.current_color = used->color;
  }
  if (v->kind == GMARK_CSS_VAL_KEYWORD) {
    double c[4];
    if (glaypaint__is_keyword(v, "currentcolor")) {
      return po.current_color ? glaypaint__color_value(painter, style, used, out) : GLAYPAINT_COLOR_ERROR;
    }
    memset(out, 0, sizeof *out);
    out->space = GMARK_CSS_SPACE_SRGB;
    if (glaypaint__is_keyword(v, "transparent")) {
      return GLAYPAINT_COLOR_OK;
    }
    if (!v->text.data || !gmark_css_computed_system_color(style, v->text.data, v->text.length, c)) {
      return GLAYPAINT_COLOR_UNRESOLVED;
    }
    memcpy(out->c, c, sizeof out->c);
    out->alpha = c[3];
    return GLAYPAINT_COLOR_OK;
  }
  if (v->kind != GMARK_CSS_VAL_COLOR || !v->color) {
    return GLAYPAINT_COLOR_ERROR;
  }
  if (v->color->kind == GMARK_CSS_COLOR_DEVICE_CMYK) {
    return cmyk_value(v->color, out) ? GLAYPAINT_COLOR_OK : GLAYPAINT_COLOR_UNRESOLVED;
  }
  if (v->color->kind == GMARK_CSS_COLOR_FUNCTION && v->color->space == GMARK_CSS_SPACE_CUSTOM) {
    return custom_value(painter, v->color, out);
  }
  if (gmark_css_color_value_of(v->color, &po, out, &resolved) != GMARK_CSS_OK) {
    return GLAYPAINT_COLOR_ERROR;
  }
  return resolved ? GLAYPAINT_COLOR_OK : GLAYPAINT_COLOR_UNRESOLVED;
}

bool glaypaint__color_finish(const GMARK_CSS_Color_Value * value, GMARK_CSS_Gamut gamut, double rgba[4]) {
  double c[4], raw[4];
  if (gmark_css_color_value_convert(value, GMARK_CSS_SPACE_SRGB, gamut, c) != GMARK_CSS_OK) {
    return false;
  }
  for (int k = 0; k < 3; k++) {
    raw[k] = c[k] * 255.0;
  }
  raw[3] = c[3];
  glaypaint__quantize_color(raw, rgba);
  return true;
}

/** `in <space> [<hue> hue]`: the interpolation space and hue method, and the scene's name for the space where it has one. */
bool glaypaint__read_mix_space(const GLAYPAINT_Tok * toks, size_t n, size_t * at, GLAYPAINT_MixSpace * out) {
  static const struct {
    const char * name;
    GMARK_CSS_Color_Space space;
    GCOL_Primaries primaries; ///< 0 where the scene has no such space (the gradient is then sampled), and for sRGB, the target's.
    GCOL_Transfer transfer;
    double gamma;
    bool scene;
  } spaces[] = {
      {"srgb", GMARK_CSS_SPACE_SRGB, 0, 0, 0, true},
      {"srgb-linear", GMARK_CSS_SPACE_SRGB_LINEAR, GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_LINEAR, 0, true},
      {"display-p3", GMARK_CSS_SPACE_DISPLAY_P3, GCOL_PRIMARIES_DISPLAY_P3, GCOL_TRANSFER_SRGB, 0, true},
      {"a98-rgb", GMARK_CSS_SPACE_A98_RGB, GCOL_PRIMARIES_ADOBE_RGB, GCOL_TRANSFER_GAMMA, 563.0 / 256.0, true},
      {"rec2020", GMARK_CSS_SPACE_REC2020, GCOL_PRIMARIES_BT2020, GCOL_TRANSFER_SRGB, 0, true},
      {"display-p3-linear", GMARK_CSS_SPACE_DISPLAY_P3_LINEAR, 0, 0, 0, false},
      {"prophoto-rgb", GMARK_CSS_SPACE_PROPHOTO_RGB, 0, 0, 0, false},
      {"xyz", GMARK_CSS_SPACE_XYZ_D65, 0, 0, 0, false},
      {"xyz-d50", GMARK_CSS_SPACE_XYZ_D50, 0, 0, 0, false},
      {"xyz-d65", GMARK_CSS_SPACE_XYZ_D65, 0, 0, 0, false},
      {"lab", GMARK_CSS_SPACE_LAB, 0, 0, 0, false},
      {"lch", GMARK_CSS_SPACE_LCH, 0, 0, 0, false},
      {"oklab", GMARK_CSS_SPACE_OKLAB, 0, 0, 0, false},
      {"oklch", GMARK_CSS_SPACE_OKLCH, 0, 0, 0, false},
      {"hsl", GMARK_CSS_SPACE_HSL, 0, 0, 0, false},
      {"hwb", GMARK_CSS_SPACE_HWB, 0, 0, 0, false},
  };
  static const struct {
    const char * name;
    GMARK_CSS_Hue_Method method;
  } hues[] = {{"shorter", GMARK_CSS_HUE_SHORTER}, {"longer", GMARK_CSS_HUE_LONGER}, {"increasing", GMARK_CSS_HUE_INCREASING},
      {"decreasing", GMARK_CSS_HUE_DECREASING}};
  size_t i = 0;
  if (*at + 1 >= n) {
    return false;
  }
  while (i < sizeof spaces / sizeof spaces[0] && !glaypaint__tok_is(&toks[*at + 1], spaces[i].name)) {
    i++;
  }
  if (i == sizeof spaces / sizeof spaces[0]) {
    return false;
  }
  memset(out, 0, sizeof *out);
  out->scene.primaries = spaces[i].primaries;
  out->scene.transfer = spaces[i].transfer;
  out->scene.gamma = spaces[i].gamma;
  out->scene_has = spaces[i].scene;
  out->space = spaces[i].space;
  *at += 2;
  for (size_t h = 0; *at + 1 < n && h < sizeof hues / sizeof hues[0]; h++) {
    if (glaypaint__tok_is(&toks[*at], hues[h].name) && glaypaint__tok_is(&toks[*at + 1], "hue")) {
      out->hue = hues[h].method;
      *at += 2;
      break;
    }
  }
  return true;
}
