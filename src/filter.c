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
 * The filter functions as scene filter primitives. See filter.h and documentation/design.md, section 16.
 */

#include "filter.h"
#include "shield.h"

#include "effects.h"
#include "shadow.h"

#include <stdint.h>
#include <string.h>
#include <strings.h>

enum { WORDS = 20 + 6 }; /* the values a primitive owns: a color matrix's twenty, or up to three tables of two */

static GLAYPAINT_Result from_scene(GSHSCENE_Result r) {
  switch (r) {
    case GSHSCENE_OK: return GLAYPAINT_OK;
    case GSHSCENE_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    case GSHSCENE_ERR_OOM: return GLAYPAINT_ERR_OOM;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

static const GMARK_CSS_Value * root_of(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, bool backdrop) {
  const char * name = backdrop ? "backdrop-filter" : "filter";
  GMARK_CSS_Property_Id id = gmark_css_registry_find_property(painter->registry, name, strlen(name));
  return id && style ? gmark_css_computed_root(style, id) : NULL;
}

bool glaypaint__filter_active(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, bool backdrop) {
  const GMARK_CSS_Value * v = root_of(painter, style, backdrop);
  return v && !(v->kind == GMARK_CSS_VAL_KEYWORD) && !(v->kind == GMARK_CSS_VAL_LIST && v->child_count == 0);
}

static double clamp(double v, double lo, double hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

/** The largest blur deviation in device pixels: Skia's, so Chromium's. */
#define GLAYPAINT_BLUR_MAX 532.0

/** The number a function's argument is: a number, or a percentage (which the computed value has already made a number), else `fallback`. */
static double amount_of(const GMARK_CSS_Value * f, double fallback) {
  const GMARK_CSS_Value * a = f->child_count ? &f->children[0] : NULL;
  if (!a) {
    return fallback;
  }
  if (a->kind == GMARK_CSS_VAL_PERCENTAGE) {
    return a->number / 100.0;
  }
  if (a->kind == GMARK_CSS_VAL_NUMBER || a->kind == GMARK_CSS_VAL_INTEGER || a->kind == GMARK_CSS_VAL_DIMENSION) {
    return a->number;
  }
  return fallback; /* zero is a number that the parser spells with no unit */
}

static double degrees_of(const GMARK_CSS_Value * f) {
  const GMARK_CSS_Value * a = f->child_count ? &f->children[0] : NULL;
  if (!a || a->kind != GMARK_CSS_VAL_DIMENSION) {
    return 0;
  }
  switch (a->unit) {
    case GMARK_CSS_UNIT_GRAD: return a->number * 0.9;
    case GMARK_CSS_UNIT_RAD: return a->number * 57.29577951308232;
    case GMARK_CSS_UNIT_TURN: return a->number * 360.0;
    default: return a->number;
  }
}

static bool is(const GMARK_CSS_Value * f, const char * name) {
  size_t n = strlen(name);
  return f->text.data && f->text.length == n && memcmp(f->text.data, name, n) == 0;
}

/** The lengths of `drop-shadow()`: the color (when given), the two offsets and the deviation (zero when left out). */
static GLAYPAINT_Result drop_shadow_args(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Value * f, double zoom,
    double rgba[4], double * dx, double * dy, double * sigma, bool * reads_current, bool * ok) {
  const GMARK_CSS_Value * color = NULL, * offs = NULL, * blur = NULL; /* `offs`: the two offsets, and the deviation after them where `blur` is NULL */
  static const GMARK_CSS_Value current = {.kind = GMARK_CSS_VAL_KEYWORD, .text = {.data = "currentcolor", .length = 12}};
  GLAYPAINT_Result r = GLAYPAINT_OK;
  GLAYPAINT_ColorKind k;
  *dx = *dy = *sigma = 0;
  *ok = true;
  /* The computed shape is one list: the color and then the lengths, the offsets in a list of their own with the deviation next to it. */
  if (f->child_count) {
    const GMARK_CSS_Value * a = &f->children[0];
    if (a->kind == GMARK_CSS_VAL_LIST) {
      for (size_t i = 0; i < a->child_count; i++) {
        const GMARK_CSS_Value * e = &a->children[i];
        if (e->kind == GMARK_CSS_VAL_COLOR) {
          color = e;
        }
        else if (e->kind == GMARK_CSS_VAL_LIST) {
          if (e->child_count == 2 && e->children[0].kind == GMARK_CSS_VAL_LIST) {
            offs = &e->children[0];
            blur = &e->children[1];
          }
          else {
            offs = e;
          }
        }
        else if (e->kind != GMARK_CSS_VAL_KEYWORD) {
          blur = e;
        }
        else {
          color = e;
        }
      }
    }
  }
  /* No color is `currentcolor` (Filter Effects 1, `drop-shadow()`). */
  *reads_current = !color || (color->kind == GMARK_CSS_VAL_KEYWORD && color->text.length == 12 && strncasecmp(color->text.data, "currentcolor", 12) == 0) ||
      (color->kind == GMARK_CSS_VAL_COLOR && color->color && color->color->kind == GMARK_CSS_COLOR_KEYWORD && color->color->keyword == GMARK_CSS_COLOR_KW_CURRENTCOLOR);
  if (offs && offs->child_count == 3 && !blur) {
    blur = &offs->children[2]; /* the lengths as they are written: `<length>{2,3}` */
  }
  if (!offs || offs->child_count < 2 || offs->child_count > (blur ? 3 : 2) || !glaypaint__read_length(&offs->children[0], zoom, 0, dx) ||
      !glaypaint__read_length(&offs->children[1], zoom, 0, dy) || (blur && !glaypaint__read_length(blur, zoom, 0, sigma))) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (*sigma < 0) {
    *sigma = 0;
  }
  k = glaypaint__read_color(s->painter, style, color ? color : &current, rgba);
  if (k == GLAYPAINT_COLOR_UNRESOLVED) {
    *ok = false;
    r = glaypaint_report_refuse(s->report, "filter", "5.7.1");
  }
  else if (k == GLAYPAINT_COLOR_ERROR) {
    r = GLAYPAINT_ERR_INTERNAL;
  }
  return r;
}

void glaypaint__filter_chain_release(GLAYPAINT_FilterChain * chain) {
  for (size_t i = 0; i < chain->count; i++) {
    gshscene_resource_release(chain->step[i].filter);
  }
  chain->count = 0;
}

/** The run of functions gathered so far, interned as one filter and appended to the chain. */
static GLAYPAINT_Result flush(const GLAYPAINT_Surface * s, const GSHSCENE_Filter_Primitive * prim, size_t * used, bool skew,
    const GLAYPAINT_Rect * region, GLAYPAINT_FilterChain * chain) {
  GSHSCENE_Filter filter;
  GLAYPAINT_FilterStep * step;
  GLAYPAINT_Result r;
  if (!*used) {
    return GLAYPAINT_OK;
  }
  if (chain->count == GLAYPAINT_FILTER_STEPS) {
    return GLAYPAINT_ERR_LIMIT; /* GLAYPAINT_FILTER_STEPS, a limit of AL-12 */
  }
  memset(&filter, 0, sizeof filter);
  filter.region_mode = GSHSCENE_FILTER_REGION_AUTO;
  if (region) {
    filter.region_mode = GSHSCENE_FILTER_REGION_EXPLICIT;
    filter.region[0] = region->x;
    filter.region[1] = region->y;
    filter.region[2] = region->w;
    filter.region[3] = region->h;
  }
  filter.color_space = GSHSCENE_FILTER_SPACE_SRGB;
  filter.primitive_count = *used;
  filter.primitives = prim;
  step = &chain->step[chain->count];
  if ((r = from_scene(gshscene_store_intern_filter(s->store, &filter, &step->filter))) != GLAYPAINT_OK) {
    return r;
  }
  chain->count++;
  /* A filter of CSS functions may read the pixels of any document (shield.h). */
  if (s->painter->shield && (r = glaypaint__shield_function(&s->painter->allocator, s->painter->shield, step->filter)) != GLAYPAINT_OK) {
    return r;
  }
  step->skew = skew;
  step->map = s->map;
  *used = 0;
  return GLAYPAINT_OK;
}

static double dmax(double a, double b) {
  return a > b ? a : b;
}

static double dmin(double a, double b) {
  return a < b ? a : b;
}

bool glaypaint__filter_chain_reach(const GLAYPAINT_FilterChain * chain, double * reach, double region[4], bool * have_region) {
  *reach = 0;
  *have_region = false;
  for (size_t i = 0; i < chain->count; i++) {
    GSHSCENE_Filter f;
    if (chain->step[i].skew || gshscene_resource_filter(chain->step[i].filter, &f) != GSHSCENE_OK) {
      return false;
    }
    for (size_t k = 0; k < f.primitive_count; k++) {
      const GSHSCENE_Filter_Primitive * p = &f.primitives[k];
      const double * box = p->subregion_mask == 0xF ? p->subregion : f.region_mode == GSHSCENE_FILTER_REGION_EXPLICIT ? f.region : NULL;
      const double by = dmax(fabs(p->dx), fabs(p->dy)), spread = dmax(p->sx, p->sy);
      if (box) {
        region[0] = *have_region ? dmin(region[0], box[0]) : box[0];
        region[1] = *have_region ? dmin(region[1], box[1]) : box[1];
        region[2] = *have_region ? dmax(region[2], box[0] + box[2]) : box[0] + box[2];
        region[3] = *have_region ? dmax(region[3], box[1] + box[3]) : box[1] + box[3];
        *have_region = true;
        continue;
      }
      switch (p->kind) {
      case GSHSCENE_FILTER_OFFSET:
        *reach += by;
        break;
      case GSHSCENE_FILTER_GAUSSIAN_BLUR:
        *reach += 3 * spread + 2;
        break;
      case GSHSCENE_FILTER_DROP_SHADOW:
        *reach += by + 3 * spread + 2;
        break;
      case GSHSCENE_FILTER_MORPHOLOGY:
        *reach += spread + 1;
        break;
      case GSHSCENE_FILTER_MERGE:
      case GSHSCENE_FILTER_BLEND:
      case GSHSCENE_FILTER_COMPOSITE:
      case GSHSCENE_FILTER_COLOR_MATRIX:
      case GSHSCENE_FILTER_COMPONENT_TRANSFER:
        break;
      default:
        return false;
      }
    }
  }
  return true;
}

/** Close `list`, which is consumed, and intern it as a picture. */
static GLAYPAINT_Result picture_of(const GLAYPAINT_Surface * s, GSHSCENE_List * list, const GSHSCENE_Resource ** out) {
  GSHSCENE_Result sr = gshscene_list_close(list);
  *out = NULL;
  if (sr == GSHSCENE_OK) {
    sr = gshscene_store_intern_picture(s->store, list, out);
  }
  gshscene_list_destroy(list);
  return from_scene(sr);
}

/** `picture` through `map`, into `list`. */
static GLAYPAINT_Result instance(const GLAYPAINT_Surface * s, GSHSCENE_List * list, const GSHSCENE_Resource * picture, GLAYPAINT_Aff map) {
  GSHGEOM_Map m = glaypaint__aff_map(map);
  GLAYPAINT_Result r = s->count(s->ctx);
  return r != GLAYPAINT_OK ? r : from_scene(gshscene_list_instance(list, picture, &m, 0, 0.0));
}

/** A group filtered by `filter` holding `picture` through `map`, in `list`. */
static GLAYPAINT_Result filtered(const GLAYPAINT_Surface * s, GSHSCENE_List * list, const GSHSCENE_Resource * filter,
    const GSHSCENE_Resource * picture, GLAYPAINT_Aff map) {
  GLAYPAINT_Result r = s->count(s->ctx), q;
  if (r != GLAYPAINT_OK || (r = glaypaint__filter_group_push(list, filter, NULL, false, 1.0, (unsigned)GSHSCENE_COMPOSITE_SRC_OVER)) != GLAYPAINT_OK) {
    return r;
  }
  r = instance(s, list, picture, map);
  q = from_scene(gshscene_list_group_pop(list));
  return r != GLAYPAINT_OK ? r : q;
}

GLAYPAINT_Result glaypaint__filtered_instance(const GLAYPAINT_Surface * s, GSHSCENE_List * content, const GLAYPAINT_FilterStep * step) {
  const GSHSCENE_Resource * pic = NULL, * own = NULL;
  GSHSCENE_List * local = NULL;
  const GLAYPAINT_Aff * m = &step->map;
  GLAYPAINT_Aff inverse;
  double det = m->a * m->d - m->b * m->c;
  GLAYPAINT_Result r = picture_of(s, content, &pic);
  if (r != GLAYPAINT_OK) {
    return r;
  }
  if (!step->skew) {
    r = filtered(s, s->list, step->filter, pic, glaypaint__aff_identity());
  }
  else if (det != 0) {
    inverse.a = m->d / det;
    inverse.b = -m->b / det;
    inverse.c = -m->c / det;
    inverse.d = m->a / det;
    inverse.e = -(inverse.a * m->e + inverse.c * m->f);
    inverse.f = -(inverse.b * m->e + inverse.d * m->f);
    if (gshscene_list_create(NULL, NULL, s->store, &local) != GSHSCENE_OK) {
      r = GLAYPAINT_ERR_OOM;
    }
    else if ((r = filtered(s, local, step->filter, pic, inverse)) != GLAYPAINT_OK) {
      gshscene_list_destroy(local);
    }
    else if ((r = picture_of(s, local, &own)) == GLAYPAINT_OK) {
      r = instance(s, s->list, own, *m);
    }
  }
  gshscene_resource_release(own);
  gshscene_resource_release(pic);
  return r;
}

/**
 * The one picture of the joined filter: the only one there is, or a new one holding the slots of every step's picture in order, which
 * the steps' `feImage` primitives are renumbered into. `*owned` is what the caller releases.
 */
static GLAYPAINT_Result join_pictures(const GLAYPAINT_Surface * s, const GSHSCENE_Filter * step, size_t count,
    const GSHSCENE_Resource ** out, const GSHSCENE_Resource ** owned) {
  GSHSCENE_List * list = NULL;
  size_t pictures = 0;
  GSHSCENE_Result sr = GSHSCENE_OK;
  *out = *owned = NULL;
  for (size_t k = 0; k < count; k++) {
    if (step[k].picture) {
      *out = step[k].picture;
      pictures++;
    }
  }
  if (pictures < 2) {
    return GLAYPAINT_OK;
  }
  *out = NULL;
  if ((sr = gshscene_list_create(NULL, NULL, s->store, &list)) != GSHSCENE_OK) {
    return from_scene(sr);
  }
  for (size_t k = 0; sr == GSHSCENE_OK && k < count; k++) {
    const GSHSCENE_List * slots = step[k].picture ? gshscene_resource_picture(step[k].picture) : NULL;
    for (size_t i = 0; sr == GSHSCENE_OK && slots && i < gshscene_list_count(slots); i++) {
      const GSHSCENE_Item * it = NULL;
      if ((sr = gshscene_list_item(slots, i, &it)) == GSHSCENE_OK) {
        sr = gshscene_list_instance(list, it->resource, &it->map, it->layer, it->depth);
      }
    }
  }
  if (sr == GSHSCENE_OK) {
    sr = gshscene_list_close(list);
  }
  if (sr == GSHSCENE_OK) {
    sr = gshscene_store_intern_picture(s->store, list, owned);
  }
  gshscene_list_destroy(list);
  *out = *owned;
  return from_scene(sr);
}

/**
 * A backdrop's filters as one: a group of the scene reads the backdrop once, so the steps of a list that holds `url()`
 * references are joined into one graph, each step's source being the step before it (Filter Effects 1, "filter": "the output
 * of each function is the input of the next"). The result is composited over the backdrop (Filter Effects 2, "Filtering and
 * Clipping", its last step), and the scene puts it in the backdrop's place: the backdrop is under it in the graph.
 */
static GLAYPAINT_Result merge(const GLAYPAINT_Surface * s, GLAYPAINT_FilterChain * chain) {
  GSHSCENE_Filter step[GLAYPAINT_FILTER_STEPS], joined;
  const GCU_Allocator * al = &s->painter->allocator;
  const GSHSCENE_Resource * out = NULL;
  GSHSCENE_Filter_Primitive * prim = NULL;
  GSHSCENE_Filter_Input * inputs = NULL;
  size_t n = 0, ni = 0, used = 0, at = 0;
  uint32_t slot_base = 0;
  const GSHSCENE_Resource * owned = NULL;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  memset(&joined, 0, sizeof joined);
  for (size_t k = 0; k < chain->count; k++) {
    if (gshscene_resource_filter(chain->step[k].filter, &step[k]) != GSHSCENE_OK) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    n += step[k].primitive_count + 1; /* and one that takes the step's source alpha */
    for (size_t i = 0; i < step[k].primitive_count; i++) {
      ni += step[k].primitives[i].input_count;
    }
  }
  n++;
  ni += 2;
  if (n > GSHSCENE_FILTER_MAX_PRIMITIVES) {
    return GLAYPAINT_ERR_LIMIT;
  }
  if ((r = join_pictures(s, step, chain->count, &joined.picture, &owned)) != GLAYPAINT_OK) {
    return r;
  }
  prim = al->calloc_fn(al->ctx, n, sizeof *prim);
  inputs = al->calloc_fn(al->ctx, ni + chain->count, sizeof *inputs);
  if (!prim || !inputs) {
    r = GLAYPAINT_ERR_OOM;
  }
  for (size_t k = 0; r == GLAYPAINT_OK && k < chain->count; k++) {
    const GSHSCENE_Filter * f = &step[k];
    size_t before = used, alpha = 0, base;
    bool wants_alpha = false;
    static const double ALPHA_ONLY[20] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0};
    for (size_t i = 0; before && i < f->primitive_count; i++) {
      for (size_t j = 0; j < f->primitives[i].input_count; j++) {
        wants_alpha = wants_alpha || f->primitives[i].inputs[j].kind == GSHSCENE_FILTER_INPUT_SOURCE_ALPHA;
      }
    }
    if (wants_alpha) {
      alpha = used;
      prim[used].kind = GSHSCENE_FILTER_COLOR_MATRIX;
      prim[used].mode = GSHSCENE_FILTER_MATRIX_MATRIX;
      prim[used].color_space = GSHSCENE_FILTER_SPACE_SRGB;
      prim[used].value_count = 20;
      prim[used].values = ALPHA_ONLY;
      prim[used].input_count = 1;
      prim[used].inputs = &inputs[at];
      inputs[at].kind = GSHSCENE_FILTER_INPUT_RESULT;
      inputs[at++].index = (uint32_t)(before - 1);
      used++;
    }
    base = used;
    for (size_t i = 0; i < f->primitive_count; i++) {
      GSHSCENE_Filter_Primitive * p = &prim[used];
      *p = f->primitives[i];
      if (p->kind == GSHSCENE_FILTER_IMAGE && p->use_picture) {
        p->slot += slot_base;
      }
      if (p->color_space == GSHSCENE_FILTER_SPACE_INHERIT) {
        p->color_space = f->color_space;
      }
      if (f->region_mode == GSHSCENE_FILTER_REGION_EXPLICIT && !p->subregion_mask) {
        p->subregion_mask = 0xF;
        memcpy(p->subregion, f->region, sizeof p->subregion);
      }
      p->inputs = p->input_count ? &inputs[at] : NULL;
      for (size_t j = 0; j < p->input_count; j++) {
        GSHSCENE_Filter_Input in = f->primitives[i].inputs[j];
        if (in.kind == GSHSCENE_FILTER_INPUT_RESULT) {
          in.index += (uint32_t)base;
        }
        else if (before && (in.kind == GSHSCENE_FILTER_INPUT_SOURCE_GRAPHIC || (in.kind == GSHSCENE_FILTER_INPUT_PREVIOUS && !i))) {
          in.kind = GSHSCENE_FILTER_INPUT_RESULT;
          in.index = (uint32_t)(before - 1);
        }
        else if (before && in.kind == GSHSCENE_FILTER_INPUT_SOURCE_ALPHA) {
          in.kind = GSHSCENE_FILTER_INPUT_RESULT;
          in.index = (uint32_t)alpha;
        }
        inputs[at++] = in;
      }
      used++;
    }
    if (f->picture) {
      slot_base += (uint32_t)gshscene_list_count(gshscene_resource_picture(f->picture));
    }
  }
  if (r == GLAYPAINT_OK) {
    prim[used].kind = GSHSCENE_FILTER_MERGE;
    prim[used].color_space = GSHSCENE_FILTER_SPACE_SRGB;
    prim[used].input_count = 2;
    prim[used].inputs = &inputs[at];
    inputs[at++].kind = GSHSCENE_FILTER_INPUT_SOURCE_GRAPHIC;
    inputs[at].kind = GSHSCENE_FILTER_INPUT_RESULT;
    inputs[at++].index = (uint32_t)(used - 1);
    used++;
    joined.region_mode = GSHSCENE_FILTER_REGION_AUTO;
    joined.color_space = GSHSCENE_FILTER_SPACE_SRGB;
    joined.primitive_count = used;
    joined.primitives = prim;
    r = from_scene(gshscene_store_intern_filter(s->store, &joined, &out));
  }
  al->free_fn(al->ctx, prim);
  al->free_fn(al->ctx, inputs);
  gshscene_resource_release(owned);
  if (r == GLAYPAINT_OK) {
    glaypaint__filter_chain_release(chain);
    chain->step[0].filter = out;
    chain->step[0].skew = false;
    chain->step[0].map = s->map;
    chain->count = 1;
  }
  return r;
}

/** The functions of a filter list: a value (one function, or a list of them), or the tokens of the image function `filter()`. */
typedef struct {
  const GMARK_CSS_Value * value;
  const GLAYPAINT_Tok * toks;
  size_t count;
} functions;

bool glaypaint__filter_refers(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = root_of(painter, style, false);
  const size_t n = !v ? 0 : v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  for (size_t i = 0; i < n; i++) {
    if (glaypaint__is_url(v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v)) {
      return true;
    }
  }
  return false;
}

GLAYPAINT_Result glaypaint__filter_outsets(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom, double out[4]) {
  const GMARK_CSS_Value * v = root_of(s->painter, style, false);
  const size_t n = !v ? 0 : v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  out[0] = out[1] = out[2] = out[3] = 0;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * f = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    double rgba[4], dx = 0, dy = 0, sd = 0;
    bool current, ok = false;
    if (f->kind != GMARK_CSS_VAL_FUNCTION) {
      continue;
    }
    if (is(f, "blur")) {
      ok = !f->child_count || glaypaint__read_length(&f->children[0], zoom, 0, &sd);
    }
    else if (is(f, "drop-shadow")) {
      const GLAYPAINT_Result r = drop_shadow_args(s, style, f, zoom, rgba, &dx, &dy, &sd, &current, &ok);
      if (r != GLAYPAINT_OK) {
        return r;
      }
    }
    if (ok) {
      /* A Gaussian reaches three deviations; a shadow adds what its offset puts past the picture it is of. */
      const double reach = 3 * sd;
      const double grow[4] = {reach - dx, reach - dy, reach + dx, reach + dy};
      for (int k = 0; k < 4; k++) {
        out[k] += grow[k] > 0 ? grow[k] : 0;
      }
    }
  }
  return GLAYPAINT_OK;
}

/** Read `fns` into `chain`: the `filter` of an element, its `backdrop-filter`, or with `region` an image's (glaypaint__filter_read_image()). */
static GLAYPAINT_Result read_functions(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom, bool backdrop,
    functions fns, const GLAYPAINT_Rect * box, const GLAYPAINT_Rect * region, GLAYPAINT_FilterChain * chain) {
  const char * prop = backdrop ? "backdrop-filter" : "filter";
  const GLAYPAINT_Allocator * al = &s->painter->allocator;
  static const GSHSCENE_Filter_Input previous = {GSHSCENE_FILTER_INPUT_PREVIOUS, 0};
  GSHSCENE_Filter_Primitive * prim = NULL;
  double * words = NULL;
  const size_t n = fns.count;
  size_t used = 0;
  double kx = 1, ky = 1;
  bool uneven, spatial = false;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  uneven = !glaypaint__map_scales(&s->map, &kx, &ky);
  if (uneven && backdrop) {
    /* A box scaled unevenly and not turned (a turned one is read again in the box's own space): the functions are filtered along the
       page's axes, by the spread the map gives each of them, which is exact there. */
    kx = glaypaint__sqrt(s->map.a * s->map.a + s->map.c * s->map.c);
    ky = glaypaint__sqrt(s->map.b * s->map.b + s->map.d * s->map.d);
    uneven = false;
  }
  else if (uneven) {
    kx = ky = 1; /* a spatial step is then in the box's own space */
  }
  prim = al->calloc_fn(al->ctx, n ? n : 1, sizeof *prim);
  words = al->calloc_fn(al->ctx, n ? n : 1, WORDS * sizeof *words);
  if (!prim || !words) {
    r = GLAYPAINT_ERR_OOM;
    goto done;
  }
  /* Filter Effects 1 taints a step that reads `currentcolor`, and what follows it in the list takes a tainted source. */
  bool tainted = false;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * f = fns.toks ? fns.toks[i].v : fns.value->kind == GMARK_CSS_VAL_LIST ? &fns.value->children[i] : fns.value;
    GSHSCENE_Filter_Primitive * p;
    double * w;
    double a;
    if (glaypaint__is_url(f)) {
      GVEC_Effect effect;
      GLAYPAINT_Aff local;
      if ((r = flush(s, prim, &used, uneven && spatial, region, chain)) != GLAYPAINT_OK) {
        goto done;
      }
      spatial = false;
      /* The source of a filter is tainted (Filter Effects 1, "Tainted Filter Primitives"), so that a displacement map read from it passes
         its input through. Chromium does so of a backdrop, which other documents' pixels may be in; of an element's own picture neither
         browser does, and it is not marked. */
      if ((r = glaypaint__effect(s, style, box, zoom, f, GVEC_EFFECT_FILTER, 0, prop, tainted || backdrop, &effect, &local)) != GLAYPAINT_OK) {
        goto done;
      }
      if (effect.state == GVEC_EFFECT_NONE) {
        /* A reference to no `filter` element: the whole chain is ignored (Filter Effects 1, "filter"). */
        glaypaint__filter_chain_release(chain);
        chain->hides = false;
        gvec_effect_release(&effect);
        goto done;
      }
      if (effect.state == GVEC_EFFECT_HIDES) {
        chain->hides = true;
      }
      else if (effect.state == GVEC_EFFECT_APPLY && effect.filter) {
        if (chain->count == GLAYPAINT_FILTER_STEPS) {
          r = GLAYPAINT_ERR_LIMIT;
          gvec_effect_release(&effect);
          goto done;
        }
        else {
          GLAYPAINT_FilterStep * step = &chain->step[chain->count++];
          step->filter = effect.filter;
          step->skew = effect.own_space;
          step->map = local;
          effect.filter = NULL;
          tainted = effect.tainted;
        }
      }
      gvec_effect_release(&effect);
      if (r != GLAYPAINT_OK) {
        goto done;
      }
      continue;
    }
    p = &prim[used];
    w = &words[used * WORDS];
    memset(p, 0, sizeof *p);
    p->color_space = GSHSCENE_FILTER_SPACE_INHERIT;
    p->input_count = 1;
    p->inputs = &previous;
    if (f->kind != GMARK_CSS_VAL_FUNCTION) {
      r = GLAYPAINT_ERR_INTERNAL;
      goto done;
    }
    if (is(f, "blur")) {
      double sd = 0;
      if (f->child_count && !glaypaint__read_length(&f->children[0], zoom, 0, &sd)) {
        r = GLAYPAINT_ERR_INTERNAL;
        goto done;
      }
      if (!(sd > 0)) {
        continue; /* a blur of nothing is the identity */
      }
      p->kind = GSHSCENE_FILTER_GAUSSIAN_BLUR;
      /* A very large blur is held at the largest deviation Chromium's blurs take (Filter Effects 1 lets a user agent approximate). */
      p->sx = sd * kx < GLAYPAINT_BLUR_MAX ? sd * kx : GLAYPAINT_BLUR_MAX;
      p->sy = sd * ky < GLAYPAINT_BLUR_MAX ? sd * ky : GLAYPAINT_BLUR_MAX;
      p->edge_mode = region ? GSHSCENE_FILTER_EDGE_DUPLICATE : GSHSCENE_FILTER_EDGE_NONE;
      spatial = true;
      if (backdrop) {
        /* A backdrop's blur takes the edge of the clipped, transformed border box as its edge, mirrored (Filter Effects 2, "Filtering and
           Clipping"). A box turned off the axes is read from a space of its own (backdrop_draw), where its
           border box is a rectangle to mirror at. */
        const GLAYPAINT_Aff * m = &s->map;
        double x0, y0, x1, y1;
        { double xs[4], ys[4]; x0 = y0 = 1e30; x1 = y1 = -1e30;
          for (int i = 0; i < 4; i++) { double px = box->x + (i & 1 ? box->w : 0), py = box->y + (i & 2 ? box->h : 0);
            xs[i] = m->a*px + m->c*py + m->e; ys[i] = m->b*px + m->d*py + m->f;
            x0 = xs[i] < x0 ? xs[i] : x0; x1 = xs[i] > x1 ? xs[i] : x1; y0 = ys[i] < y0 ? ys[i] : y0; y1 = ys[i] > y1 ? ys[i] : y1; } }
        p->edge_mode = GSHSCENE_FILTER_EDGE_MIRROR;
        p->subregion_mask = 0xF;
        p->subregion[0] = x0 < x1 ? x0 : x1;
        p->subregion[1] = y0 < y1 ? y0 : y1;
        p->subregion[2] = x0 < x1 ? x1 - x0 : x0 - x1;
        p->subregion[3] = y0 < y1 ? y1 - y0 : y0 - y1;
      }
    }
    else if (is(f, "drop-shadow")) {
      double rgba[4], dx, dy, sd;
      bool ok, current;
      if ((r = drop_shadow_args(s, style, f, zoom, rgba, &dx, &dy, &sd, &current, &ok)) != GLAYPAINT_OK) {
        goto done;
      }
      if (!ok) {
        continue;
      }
      tainted = tainted || current;
      p->kind = GSHSCENE_FILTER_DROP_SHADOW;
      p->sx = sd * kx;
      p->sy = sd * ky;
      /* The offset is in the box's space: the map's linear part turns it into the group's. */
      p->dx = uneven ? dx : s->map.a * dx + s->map.c * dy;
      p->dy = uneven ? dy : s->map.b * dx + s->map.d * dy;
      spatial = true;
      memcpy(p->color.rgba, rgba, sizeof p->color.rgba);
      glaypaint__label_paint(s->painter, p->color.rgba, &p->color.space);
      p->opacity = 1.0;
    }
    else if (is(f, "grayscale") || is(f, "sepia")) {
      double q;
      bool gray = is(f, "grayscale");
      a = clamp(amount_of(f, 1.0), 0, 1);
      q = 1.0 - a;
      p->kind = GSHSCENE_FILTER_COLOR_MATRIX;
      p->mode = GSHSCENE_FILTER_MATRIX_MATRIX;
      if (gray) {
        const double m[20] = {0.2126 + 0.7874 * q, 0.7152 - 0.7152 * q, 0.0722 - 0.0722 * q, 0, 0,
                              0.2126 - 0.2126 * q, 0.7152 + 0.2848 * q, 0.0722 - 0.0722 * q, 0, 0,
                              0.2126 - 0.2126 * q, 0.7152 - 0.7152 * q, 0.0722 + 0.9278 * q, 0, 0,
                              0, 0, 0, 1, 0};
        memcpy(w, m, sizeof m);
      }
      else {
        const double m[20] = {0.393 + 0.607 * q, 0.769 - 0.769 * q, 0.189 - 0.189 * q, 0, 0,
                              0.349 - 0.349 * q, 0.686 + 0.314 * q, 0.168 - 0.168 * q, 0, 0,
                              0.272 - 0.272 * q, 0.534 - 0.534 * q, 0.131 + 0.869 * q, 0, 0,
                              0, 0, 0, 1, 0};
        memcpy(w, m, sizeof m);
      }
      p->value_count = 20;
      p->values = w;
    }
    else if (is(f, "saturate")) {
      p->kind = GSHSCENE_FILTER_COLOR_MATRIX;
      p->mode = GSHSCENE_FILTER_MATRIX_SATURATE;
      w[0] = amount_of(f, 1.0) < 0 ? 0 : amount_of(f, 1.0);
      p->value_count = 1;
      p->values = w;
    }
    else if (is(f, "hue-rotate")) {
      p->kind = GSHSCENE_FILTER_COLOR_MATRIX;
      p->mode = GSHSCENE_FILTER_MATRIX_HUE_ROTATE;
      w[0] = degrees_of(f);
      p->value_count = 1;
      p->values = w;
    }
    else if (is(f, "invert")) {
      a = clamp(amount_of(f, 1.0), 0, 1);
      w[0] = a;
      w[1] = 1.0 - a;
      p->kind = GSHSCENE_FILTER_COMPONENT_TRANSFER;
      for (int c = 0; c < 3; c++) {
        p->transfer[c].type = GSHSCENE_FILTER_TRANSFER_TABLE;
        p->transfer[c].count = 2;
        p->transfer[c].table = w;
      }
    }
    else if (is(f, "opacity")) {
      a = clamp(amount_of(f, 1.0), 0, 1);
      w[0] = 0;
      w[1] = a;
      p->kind = GSHSCENE_FILTER_COMPONENT_TRANSFER;
      p->transfer[3].type = GSHSCENE_FILTER_TRANSFER_TABLE;
      p->transfer[3].count = 2;
      p->transfer[3].table = w;
    }
    else if (is(f, "brightness") || is(f, "contrast")) {
      bool bright = is(f, "brightness");
      a = amount_of(f, 1.0);
      if (a < 0) {
        a = 0;
      }
      p->kind = GSHSCENE_FILTER_COMPONENT_TRANSFER;
      for (int c = 0; c < 3; c++) {
        p->transfer[c].type = GSHSCENE_FILTER_TRANSFER_LINEAR;
        p->transfer[c].slope = a;
        p->transfer[c].intercept = bright ? 0.0 : 0.5 - 0.5 * a;
      }
    }
    else {
      r = glaypaint_report_refuse(s->report, prop, "5.9.2"); /* a function the registry grammar knows and this painter does not */
      goto done;
    }
    used++;
  }
  r = flush(s, prim, &used, uneven && spatial, region, chain);
  if (r == GLAYPAINT_OK && backdrop) {
    bool skew = false;
    for (size_t k = 0; k < chain->count; k++) {
      skew = skew || chain->step[k].skew;
    }
    /* A step in the box's own space is read again by the caller, from a surface in that space. */
    if (!skew && chain->count) {
      r = merge(s, chain);
    }
  }
done:
  al->free_fn(al->ctx, prim);
  al->free_fn(al->ctx, words);
  if (r != GLAYPAINT_OK) {
    glaypaint__filter_chain_release(chain);
  }
  return r;
}

/** Whether `f` changes each pixel by itself, so that filtering two layers and putting one on the other is filtering what they make together. */
static bool is_color_function(const GMARK_CSS_Value * f) {
  static const char * const names[] = {"grayscale", "sepia", "saturate", "hue-rotate", "invert", "opacity", "brightness", "contrast"};
  for (size_t i = 0; f->kind == GMARK_CSS_VAL_FUNCTION && i < sizeof names / sizeof *names; i++) {
    if (is(f, names[i])) {
      return true;
    }
  }
  return false;
}

/**
 * The backdrop filter of a box that has a `filter` too, which is applied to the filtered backdrop as well as to the box (Filter Effects 2; Chromium does,
 * Firefox does not). The backdrop is a group of its own under the box's, so the `filter` follows the backdrop's functions there, which is the same as
 * filtering the two together for a function of a pixel by itself. A blur, a shadow or a `url()` is not, and is refused by name.
 */
static GLAYPAINT_Result read_backdrop(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom, functions behind,
    const GLAYPAINT_Rect * box, GLAYPAINT_FilterChain * chain) {
  const GLAYPAINT_Allocator * al = &s->painter->allocator;
  const GMARK_CSS_Value * own = root_of(s->painter, style, false);
  const size_t n = own->kind == GMARK_CSS_VAL_LIST ? own->child_count : 1;
  GLAYPAINT_Tok * toks = al->calloc_fn(al->ctx, behind.count + n, sizeof *toks);
  size_t count = 0;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  if (!toks) {
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; i < behind.count; i++) {
    toks[count++].v = behind.value->kind == GMARK_CSS_VAL_LIST ? &behind.value->children[i] : behind.value;
  }
  for (size_t i = 0; r == GLAYPAINT_OK && i < n; i++) {
    const GMARK_CSS_Value * f = own->kind == GMARK_CSS_VAL_LIST ? &own->children[i] : own;
    if (is_color_function(f)) {
      toks[count++].v = f;
    }
    else {
      r = glaypaint_report_refuse(s->report, "a blur, a shadow or a url() filter on a box with backdrop-filter", "5.9.2");
    }
  }
  if (r == GLAYPAINT_OK) {
    const functions both = {NULL, toks, count};
    r = read_functions(s, style, zoom, true, both, box, NULL, chain);
  }
  al->free_fn(al->ctx, toks);
  return r;
}

GLAYPAINT_Result glaypaint__filter_read(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom, bool backdrop,
    const GLAYPAINT_Rect * box, GLAYPAINT_FilterChain * chain) {
  functions fns = {root_of(s->painter, style, backdrop), NULL, 0};
  memset(chain, 0, sizeof *chain);
  if (!glaypaint__filter_active(s->painter, style, backdrop)) {
    return GLAYPAINT_OK;
  }
  fns.count = fns.value->kind == GMARK_CSS_VAL_LIST ? fns.value->child_count : 1;
  if (backdrop && glaypaint__filter_active(s->painter, style, false)) {
    return read_backdrop(s, style, zoom, fns, box, chain);
  }
  return read_functions(s, style, zoom, backdrop, fns, box, NULL, chain);
}

GLAYPAINT_Result glaypaint__filter_read_image(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom,
    const GLAYPAINT_Tok * toks, size_t n, const GLAYPAINT_Rect * region, GLAYPAINT_FilterChain * chain) {
  const functions fns = {NULL, toks, n};
  memset(chain, 0, sizeof *chain);
  return read_functions(s, style, zoom, false, fns, region, region, chain);
}
