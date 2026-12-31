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
 * A libFuzzer target over the whole stack: the input is an HTML page, styled, laid out, painted under small limits and rendered at a
 * small viewport. It aborts when the painter answers with anything but success, a limit, a refusal or out of memory, or when two
 * paintings of one layout differ. A page an earlier stage refuses ends the run.
 *
 * The fonts are those of GLAYPAINT_FUZZ_FONTS_DIR (third_party/fonts), named by tools/fonts/FONTS; run from the library's root.
 */

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE /* mkdtemp() */
#endif

#include "../../tools/pixels/page.h"

#include <stdint.h>

static const char * g_dir;

static void fuzz_setup(void) {
  if (!g_dir) {
    g_dir = getenv("GLAYPAINT_FUZZ_FONTS_DIR");
    g_dir = g_dir ? g_dir : "third_party/fonts";
    load_fonts("tools/fonts/FONTS", g_dir);
    g_die_quiet = true;
  }
}

int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size) {
  static Page pg;
  static GSHSCENE_Store * store;
  static GLAYPAINT_Painter * painter;
  static GSHSCENE_List * list, * again;
  static GIMG_Raster * raster;
  char * html;
  fuzz_setup();
  if (size > 1u << 16) {
    return 0;
  }
  html = xrealloc(NULL, size + 1);
  memcpy(html, data, size);
  html[size] = '\0';
  store = NULL;
  painter = NULL;
  list = again = NULL;
  raster = NULL;
  g_die_armed = true;
  if (!setjmp(g_die)) {
    GLAYPAINT_Options base = glaypaint_options_default();
    GLAYPAINT_Report * report = NULL;
    GLAYPAINT_Result r;
    base.limits.max_depth = 512;
    base.limits.max_items = 1u << 14;
    base.limits.max_groups = 256;
    base.limits.max_filter_depth = 8;
    base.limits.max_mask_depth = 8;
    base.limits.max_picture_bytes = 1u << 22;
    base.limits.max_image_bytes = 1u << 22;
    base.limits.max_glyph_runs = 1u << 12;
    base.limits.max_planes = 64;
    page_open(&pg, html, size, "tools/pixels/cases/fuzz.html", 64, 64, 1.0, "chromium", true);
    if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK || !(painter = page_painter(&pg, &base, g_dir, NULL))) {
      abort();
    }
    r = glaypaint_paint(painter, pg.context, pg.result, &pg.env, store, &list, &report, NULL);
    glaypaint_report_destroy(report);
    if (r != GLAYPAINT_OK && r != GLAYPAINT_ERR_LIMIT && r != GLAYPAINT_ERR_UNSUPPORTED && r != GLAYPAINT_ERR_OOM) {
      fprintf(stderr, "fuzz: the painter answered %d\n", (int)r);
      abort();
    }
    if (r == GLAYPAINT_OK) {
      if (glaypaint_paint(painter, pg.context, pg.result, &pg.env, store, &again, NULL, NULL) != GLAYPAINT_OK ||
          !gshscene_list_equal(list, again)) {
        fprintf(stderr, "fuzz: a second painting differs\n");
        abort();
      }
      (void)page_raster(&pg, list, &raster);
    }
  }
  g_die_armed = false;
  page_raster_release();
  gimg_raster_destroy(raster);
  gshscene_list_destroy(list);
  gshscene_list_destroy(again);
  glaypaint_painter_destroy(painter);
  gshscene_store_destroy(store);
  page_close(&pg);
  return 0;
}
