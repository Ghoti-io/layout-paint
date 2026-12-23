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
 * `filter()`, the image function (Filter Effects 1, "Filter CSS <image> values"): "The function takes the <image> parameter and applies
 * the filter rules, returning a processing image. Filter- and filter effect regions are sized according to the concrete object size of
 * the input <image>." So the image is drawn at the size it is used at, filtered in the pixels of the box, whose lengths the functions'
 * are, and cut to its own rectangle ("the dimension and origin of the original image must be preserved"). A blur takes the edge of the
 * image as going on ("the edgeMode attribute ... is set to duplicate").
 */

#include "filterimage.h"

#include "effects.h"
#include "filter.h"

#include <string.h>

typedef struct GLAYPAINT_FilterImage {
  GLAYPAINT_Picture image;     ///< The first argument.
  const GMARK_CSS_Value * fn;  ///< The function; the style it is of outlives the picture.
  double zoom;
} GLAYPAINT_FilterImage;

static GLAYPAINT_Result from_scene(GSHSCENE_Result r) {
  return r == GSHSCENE_OK ? GLAYPAINT_OK : r == GSHSCENE_ERR_OOM ? GLAYPAINT_ERR_OOM : r == GSHSCENE_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_INTERNAL;
}

void glaypaint__filterimage_release(const GLAYPAINT_Surface * s, GLAYPAINT_Picture * pic) {
  if (pic->filtered) {
    glaypaint__picture_release(s, &pic->filtered->image);
    s->painter->allocator.free_fn(s->painter->allocator.ctx, pic->filtered);
    pic->filtered = NULL;
  }
}

const GLAYPAINT_Picture * glaypaint__picture_source(const GLAYPAINT_Picture * pic) {
  while (pic->kind == GLAYPAINT_PIC_FILTER && pic->filtered) {
    pic = &pic->filtered->image;
  }
  return pic;
}

GLAYPAINT_Result glaypaint__filterimage_resolve(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom,
    const GMARK_CSS_Value * fn, GLAYPAINT_Picture * out) {
  GLAYPAINT_Tok * toks = NULL;
  size_t n = 0;
  GLAYPAINT_FilterImage * x;
  GLAYPAINT_Result r;
  memset(out, 0, sizeof *out);
  if ((r = glaypaint__toks_make(s->painter, fn, &toks, &n)) != GLAYPAINT_OK || n < 3) {
    glaypaint__toks_free(s->painter, toks);
    return r;
  }
  if (!(x = s->painter->allocator.calloc_fn(s->painter->allocator.ctx, 1, sizeof *x))) {
    glaypaint__toks_free(s->painter, toks);
    return GLAYPAINT_ERR_OOM;
  }
  x->fn = fn;
  x->zoom = zoom;
  r = glaypaint__picture_resolve(s, style, zoom, toks[0].v, &x->image);
  glaypaint__toks_free(s->painter, toks);
  out->filtered = x;
  if (r != GLAYPAINT_OK || x->image.kind == GLAYPAINT_PIC_NONE) {
    glaypaint__filterimage_release(s, out);
    return r;
  }
  out->kind = GLAYPAINT_PIC_FILTER;
  out->style = style;
  out->has_w = x->image.has_w;
  out->has_h = x->image.has_h;
  out->has_ratio = x->image.has_ratio;
  out->w = x->image.w;
  out->h = x->image.h;
  out->ratio = x->image.ratio;
  return GLAYPAINT_OK;
}

/** Close `*list`, which is consumed, and intern it as a picture. */
static GLAYPAINT_Result picture_of(const GLAYPAINT_Surface * s, GSHSCENE_List ** list, const GSHSCENE_Resource ** out) {
  GSHSCENE_Result sr = gshscene_list_close(*list);
  if (sr == GSHSCENE_OK) {
    sr = gshscene_store_intern_picture(s->store, *list, out);
  }
  gshscene_list_destroy(*list);
  *list = NULL;
  return from_scene(sr);
}

static bool is_function(const GMARK_CSS_Value * f, const char * name) {
  return f->text.data && f->text.length == strlen(name) && memcmp(f->text.data, name, f->text.length) == 0;
}

/** Whether every function of the `toks` changes a color by itself, whatever is around it. */
static bool colors_only(const GLAYPAINT_Tok * toks, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (glaypaint__is_url(toks[i].v) || is_function(toks[i].v, "blur") || is_function(toks[i].v, "drop-shadow")) {
      return false;
    }
  }
  return true;
}

GLAYPAINT_Result glaypaint__filterimage_draw(const GLAYPAINT_Surface * s, GLAYPAINT_Aff fill_map, GLAYPAINT_Picture * pic, double size_w,
    double size_h, GLAYPAINT_Aff to_local, GLAYPAINT_Rect clip, const GLAYPAINT_Rect * window) {
  GLAYPAINT_FilterImage * x = pic->filtered;
  /* The image is painted and filtered in the space of the box, and the result is put through the box's map: the lengths of the functions are
     not scaled with the image, and are turned with the box. A piece of a border image is one of the image at the scale of the piece. */
  GLAYPAINT_Surface one = *s;
  GLAYPAINT_FilterChain chain;
  GLAYPAINT_RoundRect edge;
  GLAYPAINT_Tok * toks = NULL;
  const GSHSCENE_Resource * picture = NULL;
  const GLAYPAINT_Rect part = window ? *window : (GLAYPAINT_Rect){0, 0, size_w, size_h};
  GLAYPAINT_Rect whole = clip; /* the cell of a pattern is what cuts its tile */
  bool alone = false;
  size_t n = 0;
  GLAYPAINT_Result r, q;
  if (!x || !(size_w > 0 && size_h > 0)) {
    return GLAYPAINT_OK;
  }
  if (!(to_local.a > 0 && to_local.d > 0 && to_local.b == 0 && to_local.c == 0)) {
    return GLAYPAINT_ERR_INTERNAL; /* a scale and a translation, as for a gradient */
  }
  memset(&edge, 0, sizeof edge);
  if (!pic->in_cell) {
    const double x0 = clip.x, y0 = clip.y, x1 = clip.x + clip.w, y1 = clip.y + clip.h;
    const double px0 = to_local.e + to_local.a * part.x, py0 = to_local.f + to_local.d * part.y;
    const double px1 = px0 + to_local.a * part.w, py1 = py0 + to_local.d * part.h;
    whole.x = to_local.e;
    whole.y = to_local.f;
    whole.w = to_local.a * size_w;
    whole.h = to_local.d * size_h;
    if (window) {
      edge.r = clip; /* the pixels of the piece, as its caller has them */
    }
    else {
      edge.r.x = px0 > x0 ? px0 : x0;
      edge.r.y = py0 > y0 ? py0 : y0;
      edge.r.w = (px1 < x1 ? px1 : x1) - edge.r.x;
      edge.r.h = (py1 < y1 ? py1 : y1) - edge.r.y;
    }
    if (!(edge.r.w > 0 && edge.r.h > 0)) {
      return GLAYPAINT_OK;
    }
  }
  one.map = glaypaint__aff_identity();
  one.list = NULL;
  memset(&chain, 0, sizeof chain);
  if ((r = glaypaint__toks_make(s->painter, x->fn, &toks, &n)) == GLAYPAINT_OK) {
    r = glaypaint__filter_read_image(&one, pic->style, x->zoom, toks + 2, n - 2, &whole, &chain);
    alone = colors_only(toks + 2, n - 2);
  }
  glaypaint__toks_free(s->painter, toks);
  if (r != GLAYPAINT_OK || chain.hides) {
    glaypaint__filter_chain_release(&chain);
    return r;
  }
  if ((r = from_scene(gshscene_list_create(NULL, NULL, s->store, &one.list))) == GLAYPAINT_OK) {
    x->image.in_cell = pic->in_cell;
    r = glaypaint__picture_draw(&one, one.map, &x->image, size_w, size_h, to_local, whole, alone ? window : NULL); /* a piece is not blended with what is next to it */
    x->image.in_cell = false;
  }
  for (size_t k = 0; r == GLAYPAINT_OK && k < chain.count; k++) {
    GSHSCENE_List * content = one.list;
    one.list = NULL;
    if ((r = from_scene(gshscene_list_create(NULL, NULL, s->store, &one.list))) != GLAYPAINT_OK) {
      gshscene_list_destroy(content);
      break;
    }
    r = glaypaint__filtered_instance(&one, content, &chain.step[k]);
  }
  glaypaint__filter_chain_release(&chain);
  if (r == GLAYPAINT_OK) {
    r = picture_of(s, &one.list, &picture);
  }
  if (one.list) {
    gshscene_list_destroy(one.list);
  }
  if (r == GLAYPAINT_OK && (pic->in_cell || (r = glaypaint__clip_round_rect(s, fill_map, &edge)) == GLAYPAINT_OK)) {
    GSHGEOM_Map m = glaypaint__aff_map(fill_map);
    if ((r = s->count(s->ctx)) == GLAYPAINT_OK) {
      r = from_scene(gshscene_list_instance(s->list, picture, &m, 0, 0.0));
    }
    q = pic->in_cell ? GLAYPAINT_OK : glaypaint__clip_pop(s);
    r = r != GLAYPAINT_OK ? r : q;
  }
  gshscene_resource_release(picture);
  return r;
}
