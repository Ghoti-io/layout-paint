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
 * The alpha of an image in `shape-outside`, which layout asks for while it lays the page out: any image CSS can name, drawn by
 * the painter itself as the background of a page of its size. What the harness holds of the page being laid out is
 * file-scope, so the other page is drawn in a child process, which writes the bytes to a pipe.
 */

#ifndef GLAYPAINT_PIXELS_RENDER_ALPHA_H
#define GLAYPAINT_PIXELS_RENDER_ALPHA_H

#include <ghoti.io/markup/css/css_serialize.h>

#include <sys/wait.h>
#include <unistd.h>

/* The alphas drawn, by what they are of: a page is laid out more than once. */
typedef struct RaDrawn {
  char * css;
  uint32_t width, height;
  uint8_t * alpha;
  struct RaDrawn * next;
} RaDrawn;

static RaDrawn * g_ra;

/* In the child: draw the page and write its alpha to `to`. */
static _Noreturn void ra_draw(const char * css, uint32_t width, uint32_t height, int to) {
  static const char form[] = "<!DOCTYPE html><style>html,body{margin:0;background:none}div{width:%upx;height:%upx;background-size:100%% 100%%;image-rendering:pixelated;image-animation:stopped;"
                             "background-repeat:no-repeat;background-image:%s}</style><div></div>";
  size_t size = strlen(css) + sizeof form + 40;
  char * html = xrealloc(NULL, size);
  Page page;
  GSHSCENE_Store * store = NULL;
  GSHSCENE_List * list = NULL;
  GLAYPAINT_Report * report = NULL;
  GLAYPAINT_Painter * painter;
  GLAYPAINT_Error error;
  GIMG_Raster * raster = NULL;
  g_die_armed = false;
  g_top_count = 0;
  g_ri_count = 0;
  g_list_count = 0;
  snprintf(html, size, form, width, height, css);
  /* As if it were the case, so that its images are found where the case's are. */
  page_open(&page, html, strlen(html), g_case_path, (int)width, (int)height, 1, "none", true);
  memset(&error, 0, sizeof error);
  if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK || !(painter = page_painter(&page, NULL, g_fonts_dir, NULL)) ||
      glaypaint_paint(painter, page.context, page.result, &page.env, store, &list, &report, &error) != GLAYPAINT_OK ||
      glaypaint_report_refusal_count(report) > 0 || page_raster(&page, list, &raster) != 0) {
    _exit(1);
  }
  for (uint32_t y = 0; y < height; y++) {
    const uint8_t * row = (const uint8_t *)gimg_raster_pixels_const(raster) + (size_t)y * gimg_raster_stride_bytes(raster);
    uint8_t line[4096];
    for (uint32_t x = 0; x < width;) {
      size_t n = 0;
      while (n < sizeof line && x < width) {
        line[n++] = row[(size_t)x++ * 4 + 3];
      }
      if (write(to, line, n) != (ssize_t)n) {
        _exit(1);
      }
    }
  }
  _exit(0);
}

/** The declaration of the link parameters `element` passes the image, whose values are computed: the page the image is drawn by has other styles. */
static char * ra_link(const GLAY_MarkupTree * adapter, const GMARK_Tree_Node * element, GLAY_Pseudo pseudo) {
  const GLAY_StyledTree * tree = glay_markup_tree_interface(adapter);
  GMARK_CSS_Computed_Style * style = NULL;
  GMARK_CSS_Link_Parameters list;
  GLAY_Error error;
  uint64_t version;
  char * out = NULL;
  size_t n = 0;
  memset(&error, 0, sizeof error);
  if (tree->style(tree->user, (GLAY_Node)element, pseudo, &style, &version, &error) != GLAY_OK || !style) {
    return NULL;
  }
  gmark_css_link_parameters_init(&list, NULL);
  if (gmark_css_link_parameters_add_element(&list, style) != GMARK_CSS_OK) {
    die("the link parameters of an image", NULL);
  }
  for (size_t i = 0; i < list.count; i++) {
    const size_t room = list.items[i].name.length + list.items[i].value.length + 32;
    out = xrealloc(out, n + room);
    n += (size_t)snprintf(out + n, room, "%s param(%s: %s)", i ? "," : ";link-parameters:", list.items[i].name.data, list.items[i].value.data);
  }
  gmark_css_link_parameters_clear(&list);
  gmark_css_computed_free(style);
  return out;
}

/** layout's `image_alpha`. */
static GLAY_Result ra_image_alpha(void * user, const GMARK_Tree_Node * element, GLAY_Pseudo pseudo, const GMARK_CSS_Value * image,
    uint32_t width, uint32_t height, const uint8_t ** alpha, size_t * stride, bool * valid, GLAY_Error * error) {
  char * text = NULL, * css;
  size_t length = 0, need = (size_t)width * height, have = 0;
  const char * url;
  double resolution;
  int ends[2], status = 0;
  RaDrawn * d;
  pid_t child;
  char * link;
  if ((ri_value_url(image, &url, &length) || ri_image_set(image, &url, &length, &resolution)) && !ri_find_value(image, url, length)) {
    *valid = false;
    return GLAY_OK;
  }
  if (gmark_css_serialize_value_buffer(image, NULL, &text, &length) != GMARK_CSS_OK) {
    return GLAY_ERR_OOM;
  }
  link = ra_link(*(GLAY_MarkupTree **)user, element, pseudo);
  css = xrealloc(NULL, length + (link ? strlen(link) : 0) + 1);
  memcpy(css, text, length);
  strcpy(css + length, link ? link : "");
  length = strlen(css);
  free(link);
  gmark_css_serialize_buffer_free(NULL, text);
  for (d = g_ra; d && (strcmp(d->css, css) != 0 || d->width != width || d->height != height);) {
    d = d->next;
  }
  if (!d) {
    d = xrealloc(NULL, sizeof *d);
    d->css = xrealloc(NULL, length + 1);
    memcpy(d->css, css, length + 1);
    d->width = width;
    d->height = height;
    d->alpha = xrealloc(NULL, need);
    fflush(NULL);
    if (pipe(ends) != 0 || (child = fork()) < 0) {
      die("the alpha of an image", strerror(errno));
    }
    if (child == 0) {
      close(ends[0]);
      ra_draw(css, width, height, ends[1]);
    }
    close(ends[1]);
    for (ssize_t n; have < need && (n = read(ends[0], d->alpha + have, need - have)) > 0;) {
      have += (size_t)n;
    }
    close(ends[0]);
    if (waitpid(child, &status, 0) != child || status != 0 || have != need) {
      free(d->alpha);
      free(d->css);
      free(d);
      free(css);
      memset(error, 0, sizeof *error);
      error->message = "the harness could not draw the image of a shape-outside";
      error->field = "image_alpha";
      return GLAY_ERR_UNSUPPORTED;
    }
    d->next = g_ra;
    g_ra = d;
  }
  free(css);
  *alpha = d->alpha;
  *stride = width;
  return GLAY_OK;
}

static void ra_free(void) {
  while (g_ra) {
    RaDrawn * d = g_ra;
    g_ra = d->next;
    free(d->alpha);
    free(d->css);
    free(d);
  }
}

#endif
