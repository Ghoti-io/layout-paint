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
 * The used color scheme and the colors the user agent supplies (CSS Color Adjust 1, 2.3 and "Forced Colors Mode"): the scheme of an
 * element as markup computes it, the system colors of the platform, and the used value of a color property in forced colors mode.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "internal.h"

#include <ghoti.io/markup/css/css_forced_colors.h>

#include <string.h>

bool glaypaint__dark(const GMARK_CSS_Computed_Style * style) {
  GMARK_CSS_Used_Color_Scheme used;
  return style && gmark_css_computed_used_color_scheme(style, &used) == GMARK_CSS_OK && used.scheme == GMARK_CSS_SCHEME_DARK;
}

bool glaypaint__system_color(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, const char * name, bool dark, double rgba[4]) {
  const int scheme = dark ? (int)GMARK_CSS_SCHEME_DARK : (int)GMARK_CSS_SCHEME_LIGHT;
  const GLAYPAINT_Platform * platform = painter ? painter->platform : NULL;
  if (platform && platform->size >= offsetof(GLAYPAINT_Platform, system_color) + sizeof platform->system_color && platform->system_color &&
      platform->system_color(platform->user, name, strlen(name), scheme, rgba)) {
    return true;
  }
  /* In forced colors mode the palette is the one the style was computed in: a theme's, not the library's default. */
  if (style && gmark_css_computed_forced_colors(style)) {
    return gmark_css_computed_system_color(style, name, strlen(name), rgba);
  }
  {
    GMARK_CSS_Environment env = gmark_css_environment_default();
    env.system_color_palette = true;
    return gmark_css_forced_system_color(&env, dark ? GMARK_CSS_SCHEME_DARK : GMARK_CSS_SCHEME_LIGHT, name, strlen(name), rgba);
  }
}

GLAYPAINT_ColorKind glaypaint__read_forced(const GLAYPAINT_Painter * painter, GLAY_Node element, const GMARK_CSS_Computed_Style * style,
    GMARK_CSS_Property_Id property, const GMARK_CSS_Value * v, double rgba[4]) {
  if (style && gmark_css_computed_forced_colors(style)) {
    const GMARK_CSS_Computed_Style * ua = NULL;
    GMARK_CSS_Forced_Color forced;
    const GLAYPAINT_Platform * platform = painter->platform;
    if (element && platform && platform->size >= offsetof(GLAYPAINT_Platform, ua_style) + sizeof platform->ua_style && platform->ua_style &&
        platform->ua_style(platform->user, element, &ua) != GLAYPAINT_OK) {
      return GLAYPAINT_COLOR_ERROR;
    }
    memset(&forced, 0, sizeof forced);
    if (gmark_css_computed_forced_color(style, ua, property, &forced) == GMARK_CSS_OK && forced.forced) {
      double raw[4] = {forced.rgba[0] * 255.0, forced.rgba[1] * 255.0, forced.rgba[2] * 255.0, forced.rgba[3]};
      glaypaint__quantize_color(raw, rgba);
      return GLAYPAINT_COLOR_OK;
    }
  }
  return glaypaint__read_color(painter, style, v, rgba);
}
