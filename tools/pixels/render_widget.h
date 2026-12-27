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
 * What the renderer answers the painter's platform and widget callbacks with: the user agent's own style of an element (a second CSS
 * document over the same tree with the user agent sheets alone), and a test widget painter that draws a button as a filled rectangle.
 * Included by render.c after the document is made; nothing here is shared with any other file.
 */

static GMARK_CSSOM_Document * g_ua_doc;
static GMARK_CSS_Computed_Style * g_ua_last;

static GLAYPAINT_Result rw_ua_style(void * user, GLAY_Node element, const GMARK_CSS_Computed_Style ** out) {
  (void)user;
  gmark_css_computed_free(g_ua_last);
  g_ua_last = NULL;
  *out = NULL;
  if (!g_ua_doc || !element) {
    return GLAYPAINT_OK;
  }
  if (gmark_cssom_document_computed_style(g_ua_doc, element, NULL, 0, &g_ua_last) != GMARK_CSS_OK) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  *out = g_ua_last;
  return GLAYPAINT_OK;
}

/* The corpus's one custom color space, `--swap`: red, green, blue read back as blue, green, red. */
static bool rw_color_profile(void * user, const char * name, size_t length, const double * parts, size_t count, double rgb[3]) {
  (void)user;
  if (length != 6 || memcmp(name, "--swap", 6) != 0 || count != 3) {
    return false;
  }
  rgb[0] = parts[2];
  rgb[1] = parts[1];
  rgb[2] = parts[0];
  return true;
}

static GLAYPAINT_Platform g_platform = {sizeof(GLAYPAINT_Platform), NULL, NULL, &rw_ua_style, &rw_color_profile};

static GLAYPAINT_Result rw_paint(void * user, const GLAYPAINT_WidgetRequest * request, GSHSCENE_Store * store, const GSHSCENE_Resource ** picture) {
  GSHSCENE_List * list = NULL;
  GSHGEOM_Path * path = NULL;
  const GSHSCENE_Resource * shape = NULL;
  GSHSCENE_Paint paint;
  GSHGEOM_Map map;
  /* The accent of the platform: the `AccentColor` of the default palette, a flat gray under forced colors. */
  double rgba[4] = {0.0, 117.0 / 255.0, 1.0, 1.0};
  GSHSCENE_Result s = GSHSCENE_OK;
  (void)user;
  *picture = NULL;
  if (g_fm_on) {
    return fm_paint(request, store, picture);
  }
  if (request->appearance_length != 6 || memcmp(request->appearance, "button", 6) != 0) {
    return GLAYPAINT_OK;
  }
  if (!request->accent_auto) {
    memcpy(rgba, request->accent, sizeof rgba);
  }
  else if (request->forced_colors) {
    rgba[0] = rgba[1] = rgba[2] = 0.5;
  }
  else if (request->color_scheme) {
    rgba[0] = 0.0;
    rgba[1] = 0.0;
    rgba[2] = 0.5;
  }
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_SOLID;
  memcpy(paint.rgba, rgba, sizeof paint.rgba);
  if (gshgeom_map_identity(2, &map) != GSHGEOM_OK || gshgeom_path_create(NULL, NULL, 2, &path) != GSHGEOM_OK ||
      gshgeom_path_add_rect(path, 0, 0, request->width, request->height, 0, 0) != GSHGEOM_OK || gshscene_list_create(NULL, NULL, store, &list) != GSHSCENE_OK) {
    gshgeom_path_destroy(path);
    return GLAYPAINT_ERR_INTERNAL;
  }
  s = gshscene_store_intern_path(store, path, &shape);
  gshgeom_path_destroy(path);
  if (s == GSHSCENE_OK) {
    s = gshscene_list_fill(list, shape, &map, GSHGEOM_FILL_NONZERO, &paint, 0, 0.0);
    gshscene_resource_release(shape);
  }
  if (s == GSHSCENE_OK) {
    s = gshscene_list_close(list);
  }
  if (s == GSHSCENE_OK) {
    s = gshscene_store_intern_picture(store, list, picture);
  }
  gshscene_list_destroy(list);
  return s == GSHSCENE_OK ? GLAYPAINT_OK : GLAYPAINT_ERR_INTERNAL;
}

static GLAYPAINT_Widgets g_widgets = {sizeof(GLAYPAINT_Widgets), NULL, &rw_paint};
