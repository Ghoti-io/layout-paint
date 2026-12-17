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
 * Masks (CSS Masking 1, "Mask Layers", "Mask Processing" and "Mask Borders"). Every layer is drawn as a background layer is, into
 * a picture of its own; a layer in luminance mode is turned to alpha form by a soft mask of itself over white; the layers are
 * composited bottom to top into one picture with the operator each names, and the picture is the soft mask of the box's group.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "effects.h"
#include "group.h"
#include "mask.h"

#include <ghoti.io/shape-scene/shape-scene.h>

#include <string.h>

static GLAYPAINT_Result from_scene(GSHSCENE_Result r) {
  switch (r) {
    case GSHSCENE_OK: return GLAYPAINT_OK;
    case GSHSCENE_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    case GSHSCENE_ERR_OOM: return GLAYPAINT_ERR_OOM;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

static const GMARK_CSS_Value * value_of(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, const char * name) {
  GMARK_CSS_Property_Id id = gmark_css_registry_find_property(painter->registry, name, strlen(name));
  return id ? gmark_css_computed_root(style, id) : NULL;
}

/** Item `i` (modulo the list) of a comma list, or the value itself. */
static const GMARK_CSS_Value * item(const GMARK_CSS_Value * v, size_t i) {
  if (v && v->kind == GMARK_CSS_VAL_LIST && v->separator == GMARK_CSS_SEP_COMMA && v->child_count > 0) {
    return &v->children[i % v->child_count];
  }
  return v;
}

bool glaypaint__mask_active(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * img = value_of(painter, style, "mask-image"), * border = value_of(painter, style, "mask-border-source");
  if (!style) {
    return false;
  }
  if (border && !glaypaint__is_keyword(border, "none")) {
    return true;
  }
  if (!img) {
    return false;
  }
  if (img->kind == GMARK_CSS_VAL_LIST && img->separator == GMARK_CSS_SEP_COMMA) {
    for (size_t i = 0; i < img->child_count; i++) {
      if (!glaypaint__is_keyword(&img->children[i], "none")) {
        return true;
      }
    }
    return false;
  }
  return !glaypaint__is_keyword(img, "none");
}

/** A reference to an element of the document (`url(#id)`): a mask or clip path element, which the painter does not take. */
static bool is_fragment_url(const GMARK_CSS_Value * v) {
  return v && v->kind == GMARK_CSS_VAL_URL && v->text.data && v->text.length > 0 && v->text.data[0] == '#';
}

/**
 * Whether the image `v` is a mask layer: anything but `none`. An image that cannot be shown still counts, and masks as a transparent
 * black one (both pinned browsers hide the box). `mask-image: url(#id)` names a `mask` element. `mask-border-source: url(#id)` names
 * no image and masks nothing.
 */
static GLAYPAINT_Result counts(const GLAYPAINT_Surface * s, const GMARK_CSS_Value * v, const char * property, bool * has) {
  *has = v && !glaypaint__is_keyword(v, "none");
  if (*has && is_fragment_url(v) && strcmp(property, "mask-border-source") == 0) {
    *has = false; /* an element is no border image: nothing is masked by it, as both pinned browsers have it */
  }
  (void)s;
  return GLAYPAINT_OK;
}

static GLAYPAINT_Result mask_of(const GLAYPAINT_Surface * s, GSHSCENE_List * list, bool luminance, const GSHSCENE_Resource ** out);

GLAYPAINT_Result glaypaint__alpha_mask(const GLAYPAINT_Surface * s, GSHSCENE_List * list, const GSHSCENE_Resource ** out) {
  return mask_of(s, list, false, out);
}

/** A closed picture of `list` (which is destroyed) as an alpha or luminance mask resource. */
static GLAYPAINT_Result mask_of(const GLAYPAINT_Surface * s, GSHSCENE_List * list, bool luminance, const GSHSCENE_Resource ** out) {
  const GSHSCENE_Resource * pic = NULL;
  GSHSCENE_Mask m;
  GSHSCENE_Result sr = gshscene_list_close(list);
  if (sr == GSHSCENE_OK) {
    sr = gshscene_store_intern_picture(s->store, list, &pic);
  }
  gshscene_list_destroy(list);
  if (sr != GSHSCENE_OK) {
    return from_scene(sr);
  }
  memset(&m, 0, sizeof m);
  m.picture = pic;
  m.mode = luminance ? GSHSCENE_MASK_LUMINANCE : GSHSCENE_MASK_ALPHA;
  m.coefficients = GSHSCENE_MASK_COEFF_W3C;
  m.acts_on = GSHSCENE_MASK_ACTS_ON_OPACITY;
  sr = gshscene_store_intern_mask(s->store, &m, out);
  gshscene_resource_release(pic);
  return from_scene(sr);
}

typedef enum Source { SRC_LAYER, SRC_BORDER } Source;

typedef struct Part {
  Source source;
  size_t index;
  const GLAYPAINT_LayerIds * layer;
  const GLAYPAINT_BorderImageIds * border;
} Part;

static GLAYPAINT_Result draw_part(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const Part * p) {
  bool drawn = false;
  if (p->source == SRC_LAYER) {
    return glaypaint__draw_layer(s, g, p->layer, p->index);
  }
  return glaypaint__draw_border_image_of(s, g, p->border, &drawn);
}

/**
 * One part of the mask in alpha form, drawn into `s->list`: an alpha part as it is; a luminance part as a white fill weighed by a
 * soft mask of the part (its luminance over a black backdrop, which is the luminance times the alpha that CSS defines).
 */
static GLAYPAINT_Result draw_alpha_form(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const Part * p, bool luminance) {
  GSHSCENE_List * sub = NULL;
  GLAYPAINT_Surface inner = *s;
  const GSHSCENE_Resource * mask = NULL;
  GLAYPAINT_GroupEffect e;
  GLAYPAINT_Result r, q;
  GLAYPAINT_RoundRect area;
  static const double white[4] = {1, 1, 1, 1};
  if (!luminance) {
    return draw_part(s, g, p);
  }
  if (!glaypaint__box_edge(s, g, 3, &area)) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (gshscene_list_create(NULL, NULL, s->store, &sub) != GSHSCENE_OK) {
    return GLAYPAINT_ERR_OOM;
  }
  inner.list = sub;
  if ((r = draw_part(&inner, g, p)) != GLAYPAINT_OK) {
    gshscene_list_destroy(sub);
    return r;
  }
  if ((r = mask_of(s, sub, true, &mask)) != GLAYPAINT_OK) {
    return r;
  }
  memset(&e, 0, sizeof e);
  e.opacity = 1.0;
  e.blend = GSHSCENE_COMPOSITE_SRC_OVER;
  if ((r = s->count(s->ctx)) == GLAYPAINT_OK && (r = glaypaint__group_push_full(s->list, &e, NULL, mask)) == GLAYPAINT_OK) {
    r = glaypaint__fill_rect(s, s->map, area.r, white);
    q = glaypaint__group_pop(s->list);
    r = r != GLAYPAINT_OK ? r : q;
  }
  gshscene_resource_release(mask);
  return r;
}

static GSHSCENE_Composite operator_of(const GMARK_CSS_Value * v) {
  if (glaypaint__is_keyword(v, "subtract")) return GSHSCENE_COMPOSITE_SRC_OUT;
  if (glaypaint__is_keyword(v, "intersect")) return GSHSCENE_COMPOSITE_SRC_IN;
  if (glaypaint__is_keyword(v, "exclude")) return GSHSCENE_COMPOSITE_XOR;
  return GSHSCENE_COMPOSITE_SRC_OVER;
}

/** One part, composited onto what is below it in `s->list` with `op`. */
/**
 * A layer that is a `mask` element of an `svg` element of the page: the coverage vector makes of it, as white through a soft mask. A
 * reference that names no `mask` element is a layer of transparent black (CSS Masking 1, "mask-image"), which draws nothing.
 */
static GLAYPAINT_Result draw_element_layer(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GMARK_CSS_Value * v, uint32_t mode) {
  static const double white[4] = {1, 1, 1, 1};
  const GLAYPAINT_Rect * box = g->sliced ? &g->whole : &g->border.r;
  GVEC_Effect effect;
  GLAYPAINT_Aff local;
  GLAYPAINT_GroupEffect e;
  GLAYPAINT_Result r = glaypaint__effect(s, box, g->zoom, v, GVEC_EFFECT_MASK, mode, "mask-image", false, &effect, &local), q;
  if (r != GLAYPAINT_OK) {
    return r;
  }
  if (effect.state == GVEC_EFFECT_APPLY && effect.mask) {
    GLAYPAINT_Rect all = {-1e6, -1e6, 2e6, 2e6};
    memset(&e, 0, sizeof e);
    e.opacity = 1.0;
    e.blend = GSHSCENE_COMPOSITE_SRC_OVER;
    if ((r = s->count(s->ctx)) == GLAYPAINT_OK && (r = glaypaint__group_push_full(s->list, &e, NULL, effect.mask)) == GLAYPAINT_OK) {
      r = glaypaint__fill_rect(s, glaypaint__aff_identity(), all, white);
      q = glaypaint__group_pop(s->list);
      r = r != GLAYPAINT_OK ? r : q;
    }
  }
  gvec_effect_release(&effect);
  return r;
}

static GLAYPAINT_Result composite_part(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const Part * p, GSHSCENE_Composite op, bool luminance,
    const GMARK_CSS_Value * element, uint32_t mode) {
  GLAYPAINT_GroupEffect e;
  GLAYPAINT_Result r, q;
  memset(&e, 0, sizeof e);
  e.opacity = 1.0;
  e.blend = op;
  if ((r = s->count(s->ctx)) != GLAYPAINT_OK || (r = glaypaint__group_push_full(s->list, &e, NULL, NULL)) != GLAYPAINT_OK) {
    return r;
  }
  r = element ? draw_element_layer(s, g, element, mode) : draw_alpha_form(s, g, p, luminance);
  q = glaypaint__group_pop(s->list);
  return r != GLAYPAINT_OK ? r : q;
}

GLAYPAINT_Result glaypaint__mask_build(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GSHSCENE_Resource ** out) {
  const char * missing = NULL;
  const GLAYPAINT_ImageProps * P = glaypaint__image_props(s->painter, &missing);
  GLAYPAINT_LayerIds ids;
  GLAYPAINT_BorderImageIds bids;
  const GMARK_CSS_Value * images, * modes, * composites, * border_src, * border_mode;
  size_t count;
  bool layers_any = false, border_any = false, first = true;
  GSHSCENE_List * list = NULL;
  GLAYPAINT_Surface inner = *s;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  *out = NULL;
  if (!P) {
    return GLAYPAINT_ERR_INVALID;
  }
  memset(&ids, 0, sizeof ids);
  ids.image = P->mask_image;
  ids.repeat = P->mask_repeat;
  ids.size = P->mask_size;
  ids.position = P->mask_position;
  ids.origin = P->mask_origin;
  ids.clip = P->mask_clip;
  ids.mask = true;
  memset(&bids, 0, sizeof bids);
  bids.source = P->mask_border_source;
  bids.slice = P->mask_border_slice;
  bids.width = P->mask_border_width;
  bids.outset = P->mask_border_outset;
  bids.repeat = P->mask_border_repeat;
  bids.mask = true;
  images = gmark_css_computed_root(g->style, P->mask_image);
  modes = gmark_css_computed_root(g->style, P->mask_mode);
  composites = gmark_css_computed_root(g->style, P->mask_composite);
  border_src = gmark_css_computed_root(g->style, P->mask_border_source);
  border_mode = gmark_css_computed_root(g->style, P->mask_border_mode);
  count = glaypaint__layer_count(g->style, P->mask_image);
  for (size_t i = 0; i < count && r == GLAYPAINT_OK; i++) {
    bool has;
    r = counts(s, item(images, i), "mask-image", &has);
    layers_any = layers_any || has;
  }
  if (r == GLAYPAINT_OK) {
    r = counts(s, border_src, "mask-border-source", &border_any);
  }
  if (r != GLAYPAINT_OK || !(layers_any || border_any)) {
    return r;
  }
  if (gshscene_list_create(NULL, NULL, s->store, &list) != GSHSCENE_OK) {
    return GLAYPAINT_ERR_OOM;
  }
  inner.list = list;
  if (layers_any) {
    for (size_t i = count; i-- > 0 && r == GLAYPAINT_OK;) {
      Part p;
      p.source = SRC_LAYER;
      p.index = i;
      p.layer = &ids;
      p.border = NULL;
      /* The bottom layer is composited onto nothing: its operator is of no consequence. */
      r = composite_part(&inner, g, &p, i + 1 == count ? GSHSCENE_COMPOSITE_SRC_OVER : operator_of(item(composites, i)),
          glaypaint__is_keyword(item(modes, i), "luminance"), glaypaint__is_mask_reference(s->painter, item(images, i)) ? item(images, i) : NULL,
          glaypaint__is_keyword(item(modes, i), "luminance") ? (uint32_t)GSHSCENE_MASK_LUMINANCE :
              glaypaint__is_keyword(item(modes, i), "alpha") ? (uint32_t)GSHSCENE_MASK_ALPHA : 0);
    }
    first = false;
  }
  if (r == GLAYPAINT_OK && border_any) {
    Part p;
    p.source = SRC_BORDER;
    p.index = 0;
    p.layer = NULL;
    p.border = &bids;
    /* The box is masked by the layers and by the border image one after the other: the product of the two. */
    r = composite_part(&inner, g, &p, first ? GSHSCENE_COMPOSITE_SRC_OVER : GSHSCENE_COMPOSITE_SRC_IN, glaypaint__is_keyword(border_mode, "luminance"), NULL, 0);
  }
  if (r != GLAYPAINT_OK) {
    gshscene_list_destroy(list);
    return r;
  }
  return mask_of(s, list, false, out);
}
