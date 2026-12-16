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

#include "shadow.h"

#include <stdint.h>
#include <string.h>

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
    double rgba[4], double * dx, double * dy, double * sigma, bool * ok) {
  const GMARK_CSS_Value * color = NULL, * offs = NULL, * blur = NULL;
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
  if (!offs || offs->child_count != 2 || !glaypaint__read_length(&offs->children[0], zoom, s->dpr, 0, dx) ||
      !glaypaint__read_length(&offs->children[1], zoom, s->dpr, 0, dy) || (blur && !glaypaint__read_length(blur, zoom, s->dpr, 0, sigma))) {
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

GLAYPAINT_Result glaypaint__filter_read(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom, bool backdrop,
    const GSHSCENE_Resource ** out) {
  const GMARK_CSS_Value * list = root_of(s->painter, style, backdrop);
  const char * prop = backdrop ? "backdrop-filter" : "filter";
  const GLAYPAINT_Allocator * al = &s->painter->allocator;
  static const GSHSCENE_Filter_Input previous = {GSHSCENE_FILTER_INPUT_PREVIOUS, 0};
  GSHSCENE_Filter_Primitive * prim = NULL;
  double * words = NULL;
  GSHSCENE_Filter filter;
  size_t n, used = 0;
  double kx = 1, ky = 1;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  *out = NULL;
  if (!glaypaint__filter_active(s->painter, style, backdrop)) {
    return GLAYPAINT_OK;
  }
  if (!glaypaint__map_scales(&s->map, &kx, &ky)) {
    return glaypaint_report_refuse(s->report, prop, "5.9.1");
  }
  n = list->kind == GMARK_CSS_VAL_LIST ? list->child_count : 1;
  prim = al->calloc_fn(al->ctx, n ? n : 1, sizeof *prim);
  words = al->calloc_fn(al->ctx, n ? n : 1, WORDS * sizeof *words);
  if (!prim || !words) {
    r = GLAYPAINT_ERR_OOM;
    goto done;
  }
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * f = list->kind == GMARK_CSS_VAL_LIST ? &list->children[i] : list;
    GSHSCENE_Filter_Primitive * p = &prim[used];
    double * w = &words[used * WORDS];
    double a;
    p->color_space = GSHSCENE_FILTER_SPACE_INHERIT;
    p->input_count = 1;
    p->inputs = &previous;
    if (f->kind == GMARK_CSS_VAL_URL) {
      /* A reference to an element of the document (`filter: url(#id)`) is a filter that markup's SVG describes: not drawn on a box yet. */
      r = glaypaint_report_refuse(s->report, prop, "5.9.1");
      goto done;
    }
    if (f->kind != GMARK_CSS_VAL_FUNCTION) {
      r = GLAYPAINT_ERR_INTERNAL;
      goto done;
    }
    if (is(f, "blur")) {
      double sd = 0;
      if (f->child_count && !glaypaint__read_length(&f->children[0], zoom, s->dpr, 0, &sd)) {
        r = GLAYPAINT_ERR_INTERNAL;
        goto done;
      }
      if (!(sd > 0)) {
        continue; /* a blur of nothing is the identity */
      }
      if (backdrop) {
        /* A backdrop's blur takes the edge of the border box as its edge, mirrored (Filter Effects 2, "Filtering and Clipping"); the
           scene's blur has no mirrored edge, and it would draw what lies outside the box into it. */
        r = glaypaint_report_refuse(s->report, prop, "5.9.1");
        goto done;
      }
      p->kind = GSHSCENE_FILTER_GAUSSIAN_BLUR;
      p->sx = sd * kx;
      p->sy = sd * ky;
      p->edge_mode = GSHSCENE_FILTER_EDGE_NONE;
    }
    else if (is(f, "drop-shadow")) {
      double rgba[4], dx, dy, sd;
      bool ok;
      if ((r = drop_shadow_args(s, style, f, zoom, rgba, &dx, &dy, &sd, &ok)) != GLAYPAINT_OK) {
        goto done;
      }
      if (!ok) {
        continue;
      }
      p->kind = GSHSCENE_FILTER_DROP_SHADOW;
      p->sx = sd * kx;
      p->sy = sd * ky;
      /* The offset is in the box's space: the map's linear part turns it into the group's. */
      p->dx = s->map.a * dx + s->map.c * dy;
      p->dy = s->map.b * dx + s->map.d * dy;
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
      r = glaypaint_report_refuse(s->report, prop, "5.9.1"); /* a function the registry grammar knows and this painter does not */
      goto done;
    }
    used++;
  }
  if (!used) {
    goto done;
  }
  memset(&filter, 0, sizeof filter);
  filter.region_mode = GSHSCENE_FILTER_REGION_AUTO;
  filter.color_space = GSHSCENE_FILTER_SPACE_SRGB;
  filter.primitive_count = used;
  filter.primitives = prim;
  r = from_scene(gshscene_store_intern_filter(s->store, &filter, out));
done:
  al->free_fn(al->ctx, prim);
  al->free_fn(al->ctx, words);
  return r;
}
