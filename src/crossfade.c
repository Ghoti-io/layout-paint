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
 * `cross-fade()` (CSS Images 4, "cross-fade() Painting" and "cross-fade() Sizing"): the images and colors of the arguments are
 * mixed by their weights, which are normalized as the text says (the omitted share what the others leave, a sum over 100% is
 * scaled to 100%, a sum under it leaves the rest transparent). The mix is a weighted average of premultiplied colors, which is the
 * scene's group added to its backdrop: each argument is drawn in a group whose opacity is its weight, composited with `plus`, and
 * the groups are held in one isolated group so that the sum is of the arguments only.
 */

#include "crossfade.h"

#include "group.h"

#include <stdint.h>
#include <string.h>

typedef struct GLAYPAINT_CrossFade {
  size_t count;
  GLAYPAINT_Picture * kids; ///< The resolved arguments, in order.
  double * weight;          ///< Each argument's share, 0 to 1, after normalizing.
} GLAYPAINT_CrossFade;

static void * alloc(const GLAYPAINT_Surface * s, size_t n, size_t size) {
  return s->painter->allocator.calloc_fn(s->painter->allocator.ctx, n ? n : 1, size);
}

static void release(const GLAYPAINT_Surface * s, void * p) {
  if (p) {
    s->painter->allocator.free_fn(s->painter->allocator.ctx, p);
  }
}

static void free_cross(const GLAYPAINT_Surface * s, GLAYPAINT_CrossFade * x) {
  if (!x) {
    return;
  }
  for (size_t i = 0; i < x->count; i++) {
    glaypaint__picture_release(s, &x->kids[i]);
  }
  release(s, x->kids);
  release(s, x->weight);
  release(s, x);
}

void glaypaint__crossfade_release(const GLAYPAINT_Surface * s, GLAYPAINT_Picture * pic) {
  free_cross(s, pic->cross);
  pic->cross = NULL;
}

/** Whether `v` is a color rather than an image: a color value, or a keyword (a named color, currentcolor). */
static bool is_color(const GMARK_CSS_Value * v) {
  return v->kind == GMARK_CSS_VAL_COLOR || v->kind == GMARK_CSS_VAL_KEYWORD;
}

GLAYPAINT_Result glaypaint__crossfade_resolve(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom,
    const GMARK_CSS_Value * fn, GLAYPAINT_Picture * out) {
  GLAYPAINT_Tok * toks = NULL;
  size_t n = 0, args = 1;
  GLAYPAINT_CrossFade * x = NULL;
  double * given = NULL, * w = NULL;
  bool * has = NULL;
  double leftover = 0;
  GLAYPAINT_Result r;
  bool bad = false;
  memset(out, 0, sizeof *out);
  if ((r = glaypaint__toks_make(s->painter, fn, &toks, &n)) != GLAYPAINT_OK) {
    return r;
  }
  if (n == 0) {
    glaypaint__toks_free(s->painter, toks);
    return GLAYPAINT_OK;
  }
  for (size_t i = 0; i < n; i++) {
    args += toks[i].comma ? 1 : 0;
  }
  x = alloc(s, 1, sizeof *x);
  given = alloc(s, args, sizeof *given);
  w = alloc(s, args, sizeof *w);
  has = alloc(s, args, sizeof *has);
  if (x) {
    x->kids = alloc(s, args, sizeof *x->kids);
    x->weight = alloc(s, args, sizeof *x->weight);
  }
  if (!x || !x->kids || !x->weight || !given || !w || !has) {
    r = GLAYPAINT_ERR_OOM;
    goto done;
  }
  /* Each argument is an image or a color and, before or after it, a percentage. */
  for (size_t i = 0, k = 0; i <= n && r == GLAYPAINT_OK; i++) {
    if (i < n && !toks[i].comma) {
      continue;
    }
    {
      size_t from = k, to = i, imgs = 0;
      const GMARK_CSS_Value * image = NULL;
      for (size_t j = from; j < to; j++) {
        const GMARK_CSS_Value * v = toks[j].v;
        if (v->kind == GMARK_CSS_VAL_PERCENTAGE) {
          if (has[x->count] || v->number < 0 || v->number > 100) {
            bad = true;
          }
          has[x->count] = true;
          given[x->count] = v->number;
        }
        else {
          image = v;
          imgs++;
        }
      }
      if (imgs != 1) {
        bad = true; /* an argument is one image or color, with at most one percentage */
      }
      if (!bad) {
        GLAYPAINT_Picture * kid = &x->kids[x->count];
        if (is_color(image)) {
          GLAYPAINT_ColorKind ck = glaypaint__read_color(s->painter, style, image, kid->rgba);
          if (ck == GLAYPAINT_COLOR_OK) {
            kid->kind = GLAYPAINT_PIC_COLOR;
          }
          else if (ck == GLAYPAINT_COLOR_UNRESOLVED) {
            r = glaypaint_report_refuse(s->report, "color-space", "5.7.1");
          }
          else {
            bad = true;
          }
        }
        else {
          r = glaypaint__picture_resolve(s, style, zoom, image, kid);
        }
        x->count++;
      }
      k = i + 1;
    }
    if (bad) {
      break;
    }
  }
  if (r != GLAYPAINT_OK || bad || x->count == 0) {
    goto done;
  }
  glaypaint__crossfade_weights(given, has, x->count, w, &leftover);
  memcpy(x->weight, w, x->count * sizeof *w);
  /* The natural size: the weighted average of the dimensions of the arguments that are images with some (CSS Images 4,
     "cross-fade() Sizing"), over the share of those. A color has none, nor has a gradient. */
  {
    double sum = 0, sw = 0, sh = 0;
    for (size_t i = 0; i < x->count; i++) {
      const GLAYPAINT_Picture * p = &x->kids[i];
      double pw = p->w, ph = p->h;
      if (p->kind != GLAYPAINT_PIC_RASTER || w[i] <= 0) {
        continue;
      }
      if (p->has_w && !p->has_h && p->has_ratio && p->ratio > 0) {
        ph = pw / p->ratio;
      }
      else if (p->has_h && !p->has_w && p->has_ratio && p->ratio > 0) {
        pw = ph * p->ratio;
      }
      else if (!(p->has_w && p->has_h)) {
        continue;
      }
      sum += w[i];
      sw += w[i] * pw;
      sh += w[i] * ph;
    }
    out->kind = GLAYPAINT_PIC_CROSSFADE;
    out->cross = x;
    x = NULL;
    if (sum > 0) {
      out->has_w = out->has_h = true;
      out->w = sw / sum;
      out->h = sh / sum;
      if (out->h > 0) {
        out->has_ratio = true;
        out->ratio = out->w / out->h;
      }
    }
  }
done:
  glaypaint__toks_free(s->painter, toks);
  free_cross(s, x);
  release(s, given);
  release(s, w);
  release(s, has);
  if (r != GLAYPAINT_OK && out->cross) {
    glaypaint__crossfade_release(s, out);
    memset(out, 0, sizeof *out);
  }
  return r;
}

GLAYPAINT_Result glaypaint__crossfade_draw(const GLAYPAINT_Surface * s, GLAYPAINT_Aff fill_map, GLAYPAINT_Picture * pic, double size_w,
    double size_h, GLAYPAINT_Aff to_local, GLAYPAINT_Rect clip, const GLAYPAINT_Rect * window) {
  GLAYPAINT_CrossFade * x = pic->cross;
  GLAYPAINT_GroupEffect whole;
  GLAYPAINT_Result r;
  if (!x) {
    return GLAYPAINT_OK;
  }
  memset(&whole, 0, sizeof whole);
  whole.opacity = 1.0;
  whole.blend = GSHSCENE_COMPOSITE_SRC_OVER;
  if ((r = s->count(s->ctx)) != GLAYPAINT_OK || (r = glaypaint__group_push(s->list, &whole)) != GLAYPAINT_OK) {
    return r;
  }
  for (size_t i = 0; i < x->count && r == GLAYPAINT_OK; i++) {
    GLAYPAINT_GroupEffect part;
    GLAYPAINT_Result p;
    if (!(x->weight[i] > 0)) {
      continue;
    }
    memset(&part, 0, sizeof part);
    part.opacity = x->weight[i];
    part.blend = GSHSCENE_COMPOSITE_PLUS;
    if ((r = s->count(s->ctx)) != GLAYPAINT_OK || (r = glaypaint__group_push(s->list, &part)) != GLAYPAINT_OK) {
      break;
    }
    r = glaypaint__picture_draw(s, fill_map, &x->kids[i], size_w, size_h, to_local, clip, window);
    p = glaypaint__group_pop(s->list);
    if (r == GLAYPAINT_OK) {
      r = p;
    }
  }
  {
    GLAYPAINT_Result p = glaypaint__group_pop(s->list);
    return r != GLAYPAINT_OK ? r : p;
  }
}
