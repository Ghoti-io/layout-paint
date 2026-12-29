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
 * Groups: the effect of a style, the plan of which stacking contexts are scene groups, and the blend of a background layer. See
 * group.h and documentation/design.md, section 15.
 */

#include "group.h"
#include <ghoti.io/math/basic.h>
#include "mask.h"

#include "clippath.h"
#include "filter.h"
#include "svgdoc.h"

#include <stdint.h>
#include <string.h>

/* The properties read here are looked up when they are used: a lookup is a hash of a short name, and the painter keeps no state for
   groups, so nothing is released with it. */
static GMARK_CSS_Property_Id find(const GLAYPAINT_Painter * painter, const char * name) {
  return gmark_css_registry_find_property(painter->registry, name, strlen(name));
}

/* The blend modes in the order of the scene's operators 13 to 27, `normal` first; `plus-lighter` last. */
static const struct {
  const char * name;
  GSHSCENE_Composite op;
} g_modes[] = {
    {"normal", GSHSCENE_COMPOSITE_SRC_OVER},
    {"multiply", GSHSCENE_COMPOSITE_MULTIPLY},
    {"screen", GSHSCENE_COMPOSITE_SCREEN},
    {"overlay", GSHSCENE_COMPOSITE_OVERLAY},
    {"darken", GSHSCENE_COMPOSITE_DARKEN},
    {"lighten", GSHSCENE_COMPOSITE_LIGHTEN},
    {"color-dodge", GSHSCENE_COMPOSITE_COLOR_DODGE},
    {"color-burn", GSHSCENE_COMPOSITE_COLOR_BURN},
    {"hard-light", GSHSCENE_COMPOSITE_HARD_LIGHT},
    {"soft-light", GSHSCENE_COMPOSITE_SOFT_LIGHT},
    {"difference", GSHSCENE_COMPOSITE_DIFFERENCE},
    {"exclusion", GSHSCENE_COMPOSITE_EXCLUSION},
    {"hue", GSHSCENE_COMPOSITE_HUE},
    {"saturation", GSHSCENE_COMPOSITE_SATURATION},
    {"color", GSHSCENE_COMPOSITE_COLOR},
    {"luminosity", GSHSCENE_COMPOSITE_LUMINOSITY},
    {"plus-lighter", GSHSCENE_COMPOSITE_PLUS},
};

bool glaypaint__blend_mode_from_name(const char * name, size_t length, GSHSCENE_Composite * out) {
  for (size_t i = 0; i < sizeof g_modes / sizeof *g_modes; i++) {
    const char * m = g_modes[i].name;
    size_t k = 0;
    while (k < length && m[k]) {
      char ch = name[k];
      if (ch >= 'A' && ch <= 'Z') {
        ch = (char)(ch - 'A' + 'a');
      }
      if (ch != m[k]) {
        break;
      }
      k++;
    }
    if (k == length && !m[k]) {
      *out = g_modes[i].op;
      return true;
    }
  }
  return false;
}

/* The operator a keyword value names; source-over for anything else (the initial value is `normal`, and a word the grammar lets
   through that this table lacks has nothing to show). */
static GSHSCENE_Composite mode_of(const GMARK_CSS_Value * v) {
  GSHSCENE_Composite op;
  if (v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1) {
    v = &v->children[0];
  }
  if (v && v->kind == GMARK_CSS_VAL_KEYWORD && v->text.data && glaypaint__blend_mode_from_name(v->text.data, v->text.length, &op)) {
    return op;
  }
  return GSHSCENE_COMPOSITE_SRC_OVER;
}

GLAYPAINT_Result glaypaint__group_effect(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, GLAYPAINT_GroupEffect * out) {
  GMARK_CSS_Property_Id opacity = find(painter, "opacity"), blend = find(painter, "mix-blend-mode"), isolation = find(painter, "isolation");
  const GMARK_CSS_Value * v;
  memset(out, 0, sizeof *out);
  out->opacity = 1.0;
  out->blend = GSHSCENE_COMPOSITE_SRC_OVER;
  if (!opacity || !blend || !isolation) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (!style) {
    return GLAYPAINT_OK;
  }
  v = gmark_css_computed_root(style, opacity);
  if (v && (v->kind == GMARK_CSS_VAL_NUMBER || v->kind == GMARK_CSS_VAL_INTEGER || v->kind == GMARK_CSS_VAL_ZERO || v->kind == GMARK_CSS_VAL_PERCENTAGE)) {
    double a = v->kind == GMARK_CSS_VAL_PERCENTAGE ? v->number / 100.0 : v->number;
    if (a < 0) {
      a = 0;
    }
    if (a > 1) {
      a = 1;
    }
    /* Both pinned browsers hold an opacity as eight bits, to the nearest (PROBES.md, section 13). */
    out->opacity = gmath_trunc(a * 255.0 + 0.5) / 255.0;
  }
  out->blend = mode_of(gmark_css_computed_root(style, blend));
  out->blends = out->blend != GSHSCENE_COMPOSITE_SRC_OVER;
  out->isolate = glaypaint__is_keyword(gmark_css_computed_root(style, isolation), "isolate");
  out->filtered = glaypaint__filter_active(painter, style, false);
  out->backdrop = glaypaint__filter_active(painter, style, true);
  out->masked = glaypaint__mask_active(painter, style);
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__item_effect(const GLAYPAINT_Painter * painter, const GLAY_PaintItem * it, GLAYPAINT_GroupEffect * out) {
  const void * style = !it->box ? NULL : it->first_line ? glay_box_first_line_style(it->box) : glay_box_style(it->box);
  const GLAYPAINT_Result r = glaypaint__group_effect(painter, (const GMARK_CSS_Computed_Style *)style, out);
  if (r == GLAYPAINT_OK && it->first_line) {
    const double opacity = out->opacity;
    memset(out, 0, sizeof *out);
    out->opacity = opacity;
    out->blend = GSHSCENE_COMPOSITE_SRC_OVER;
  }
  return r;
}

bool glaypaint__group_effect_visible(const GLAYPAINT_GroupEffect * e) {
  return e->opacity < 1.0 || e->blends || e->filtered || e->backdrop || e->masked;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The plan                                                                                                          */
/* ---------------------------------------------------------------------------------------------------------------- */

enum {
  F_OWN = 1,   /* the context's own style asks for an effect */
  F_BLENDS = 2, /* its mix-blend-mode is not normal */
  F_CHILD = 4,  /* a context directly in it blends, or it is the backdrop root of one with a backdrop filter */
  F_ROOT = 8    /* it is a backdrop root with no effect of its own */
};

/* Whether a list value holds a word that is one of the `count` in `names` (ASCII case-insensitively). */
static bool names_one_of(const GMARK_CSS_Value * v, const char * const * names, size_t count) {
  const size_t n = !v ? 0 : v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * item = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    for (size_t k = 0; item->text.data && k < count; k++) {
      size_t at = 0;
      while (at < item->text.length && names[k][at]) {
        const char ch = item->text.data[at];
        if ((ch >= 'A' && ch <= 'Z' ? (char)(ch - 'A' + 'a') : ch) != names[k][at]) {
          break;
        }
        at++;
      }
      if (at == item->text.length && !names[k][at]) {
        return true;
      }
    }
  }
  return false;
}

bool glaypaint__will_transform(const GLAYPAINT_Painter * painter, const GLAY_Box * box) {
  static const char * const names[] = {"transform", "translate", "rotate", "scale", "perspective", "transform-style", "-webkit-transform"};
  const GMARK_CSS_Property_Id will = find(painter, "will-change");
  for (; will && box; box = glay_box_parent(box)) {
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
    if (style && names_one_of(gmark_css_computed_root(style, will), names, sizeof names / sizeof names[0])) {
      return true;
    }
  }
  return false;
}

/* Filter Effects 2, "Backdrop Root": beside the elements that are drawn as a group for an effect of their own, one with a clip path, and
   one whose `will-change` names a property that would make a root. */
static bool backdrop_root(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style) {
  static const char * const names[] = {"filter", "opacity", "mask", "mask-image", "mask-border", "mask-border-source", "clip-path", "backdrop-filter",
      "mix-blend-mode", "-webkit-filter", "-webkit-backdrop-filter", "-webkit-clip-path", "-webkit-mask", "-webkit-mask-image", "-webkit-mask-box-image",
      "-webkit-mask-box-image-source", "-webkit-opacity"};
  const GMARK_CSS_Property_Id will = find(painter, "will-change");
  return style && (glaypaint__clip_path_active(painter, style, false) ||
                      (will && names_one_of(gmark_css_computed_root(style, will), names, sizeof names / sizeof names[0])));
}

GLAYPAINT_Result glaypaint__group_plan(const GLAYPAINT_Painter * painter, const GLAY_Context * context, const GLAY_PaintList * list, GLAYPAINT_GroupPlan * out) {
  size_t n = glay_paint_list_count(list), depth = 0;
  unsigned char * flags;
  size_t * stack;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  memset(out, 0, sizeof *out);
  out->count = n;
  out->grouped = painter->allocator.calloc_fn(painter->allocator.ctx, n ? n : 1, 1);
  flags = painter->allocator.calloc_fn(painter->allocator.ctx, n ? n : 1, 1);
  stack = painter->allocator.calloc_fn(painter->allocator.ctx, n ? n : 1, sizeof *stack);
  if (!out->grouped || !flags || !stack) {
    r = GLAYPAINT_ERR_OOM;
    goto done;
  }
  /* First pass: each context's own effect, and which contexts have a child that reads them. */
  for (size_t i = 0; i < n; i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, i);
    if (it->kind == GLAY_PAINT_CONTEXT_BEGIN) {
      GLAYPAINT_GroupEffect e;
      if ((r = glaypaint__item_effect(painter, it, &e)) != GLAYPAINT_OK) {
        goto done;
      }
      flags[i] = (unsigned char)((glaypaint__group_effect_visible(&e) ? F_OWN : 0) | (e.blends ? F_BLENDS : 0));
      if (!(flags[i] & F_OWN) && backdrop_root(painter, it->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL)) {
        flags[i] |= F_ROOT;
      }
      /* What a backdrop filter reads begins at the nearest root around it, which is then a group. */
      for (size_t k = depth; e.backdrop && k-- > 0;) {
        if (flags[stack[k]] & (F_OWN | F_ROOT)) {
          flags[stack[k]] |= F_CHILD;
          break;
        }
      }
      if (e.blends && depth > 0) {
        flags[stack[depth - 1]] |= F_CHILD;
      }
      stack[depth++] = i;
    }
    else if (it->kind == GLAY_PAINT_CONTENT && depth > 0 && !(flags[stack[depth - 1]] & F_CHILD)) {
      GLAY_Node node = NULL;
      if (it->box && glay_box_pseudo(it->box) == 0 && glay_context_box_element(context, it->box, &node) == GLAY_OK && node) {
        bool blends;
        if ((r = glaypaint__svg_blends(painter, node, &blends)) != GLAYPAINT_OK) {
          goto done;
        }
        if (blends) {
          flags[stack[depth - 1]] |= F_CHILD;
        }
      }
    }
    else if (it->kind == GLAY_PAINT_CONTEXT_END && depth > 0) {
      depth--;
    }
  }
  /* Second pass: the groups. */
  depth = 0;
  for (size_t i = 0; i < n; i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, i);
    if (it->kind == GLAY_PAINT_CONTEXT_BEGIN) {
      bool root = depth == 0;
      bool group = (flags[i] & F_OWN) || ((!root || painter->embedded) && (flags[i] & F_CHILD));
      out->grouped[i] = group ? 1 : 0;
      depth++;
    }
    else if (it->kind == GLAY_PAINT_CONTEXT_END && depth > 0) {
      depth--;
    }
  }
done:
  painter->allocator.free_fn(painter->allocator.ctx, flags);
  painter->allocator.free_fn(painter->allocator.ctx, stack);
  if (r != GLAYPAINT_OK) {
    painter->allocator.free_fn(painter->allocator.ctx, out->grouped);
    memset(out, 0, sizeof *out);
  }
  return r;
}

void glaypaint__group_plan_free(const GLAYPAINT_Painter * painter, GLAYPAINT_GroupPlan * plan) {
  painter->allocator.free_fn(painter->allocator.ctx, plan->grouped);
  memset(plan, 0, sizeof *plan);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Pushing                                                                                                           */
/* ---------------------------------------------------------------------------------------------------------------- */

GLAYPAINT_Result glaypaint__group_push(GSHSCENE_List * list, const GLAYPAINT_GroupEffect * e) {
  return glaypaint__group_push_full(list, e, NULL, NULL);
}

GLAYPAINT_Result glaypaint__group_push_full(GSHSCENE_List * list, const GLAYPAINT_GroupEffect * e, const GSHSCENE_Resource * filter,
    const GSHSCENE_Resource * mask) {
  GSHSCENE_Group g;
  GSHSCENE_Result s;
  memset(&g, 0, sizeof g);
  g.opacity = e->opacity;
  g.composite = (uint32_t)e->blend;
  g.isolation = GSHSCENE_ISOLATION_ISOLATED;
  g.filter = filter;
  if (filter) {
    g.filter_mode = GSHSCENE_FILTER_MODE_OWN;
  }
  g.soft_mask = mask; /* the placement map stays zero-filled: the mask's space is the items' */
  s = gshscene_list_group_push(list, &g, 0, 0.0);
  if (s == GSHSCENE_OK) {
    return GLAYPAINT_OK;
  }
  return s == GSHSCENE_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : s == GSHSCENE_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INTERNAL;
}

GLAYPAINT_Result glaypaint__group_pop(GSHSCENE_List * list) {
  GSHSCENE_Result s = gshscene_list_group_pop(list);
  return s == GSHSCENE_OK ? GLAYPAINT_OK : s == GSHSCENE_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INTERNAL;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* background-blend-mode                                                                                             */
/* ---------------------------------------------------------------------------------------------------------------- */

bool glaypaint__bbm_active(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style) {
  GMARK_CSS_Property_Id id = find(painter, "background-blend-mode");
  const GMARK_CSS_Value * v = id ? gmark_css_computed_root(style, id) : NULL;
  if (!v) {
    return false;
  }
  if (v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      if (mode_of(&v->children[i]) != GSHSCENE_COMPOSITE_SRC_OVER) {
        return true;
      }
    }
    return false;
  }
  return mode_of(v) != GSHSCENE_COMPOSITE_SRC_OVER;
}

GSHSCENE_Composite glaypaint__bbm_layer(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, size_t index) {
  GMARK_CSS_Property_Id id = find(painter, "background-blend-mode");
  const GMARK_CSS_Value * v = id ? gmark_css_computed_root(style, id) : NULL;
  if (!v) {
    return GSHSCENE_COMPOSITE_SRC_OVER;
  }
  if (v->kind == GMARK_CSS_VAL_LIST && v->child_count > 0) {
    return mode_of(&v->children[index % v->child_count]);
  }
  return mode_of(v);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* cross-fade()                                                                                                      */
/* ---------------------------------------------------------------------------------------------------------------- */

void glaypaint__crossfade_weights(const double * given, const bool * has, size_t count, double * out, double * leftover) {
  double sum = 0, rest;
  size_t omitted = 0;
  for (size_t i = 0; i < count; i++) {
    if (has[i]) {
      sum += given[i];
    }
    else {
      omitted++;
    }
  }
  rest = 100.0 - sum;
  if (rest < 0) {
    rest = 0;
  }
  sum = 0;
  for (size_t i = 0; i < count; i++) {
    out[i] = has[i] ? given[i] : rest / (double)omitted;
    sum += out[i];
  }
  /* Percentages that sum to more than 100% are scaled so that they sum to exactly 100%; to less, the rest is transparent. */
  if (sum > 100.0) {
    for (size_t i = 0; i < count; i++) {
      out[i] = out[i] * 100.0 / sum;
    }
    sum = 100.0;
  }
  for (size_t i = 0; i < count; i++) {
    out[i] /= 100.0;
  }
  *leftover = (100.0 - sum) / 100.0;
}
