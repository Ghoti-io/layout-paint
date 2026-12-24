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
 * Highlight pseudo-elements (CSS Pseudo-Elements 4, "Highlight Pseudo-elements" and "Painting the Highlight"): where the caller's
 * highlights cover a run's glyphs, each layer's background is drawn over the covered cells in the order the draft gives, and the
 * topmost layer redraws the covered text and its decorations in its own color. The ranges are the caller's (text nodes and bytes of
 * their data, GLAYPAINT_Highlights), layout maps them to the bytes of the line (glay_text_range()) and gives each layer's style
 * (glay_context_highlight_style()); nothing here reads a highlight from any other place.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "text_internal.h"

#include <ghoti.io/markup/css/css_forced_colors.h>

#include <stdlib.h>
#include <string.h>

typedef struct HlLayer {
  int rank;                          ///< 0 `::highlight()`, 1 grammar, 2 spelling, 3 target text, 4 search text, 5 selection.
  int priority;                      ///< `::highlight()` priority.
  size_t order;                      ///< The set's index in the caller's array.
  GMARK_CSS_Computed_Style * style;  ///< Owned: freed with the plan.
  bool * cov;                        ///< Per glyph of the run.
  double bg[4];                      ///< The background color; `has_bg` when it paints.
  bool has_bg;
  double color[4];                   ///< The text color it redraws the covered text in: its `color`, `currentcolor` being the layer below's.
  bool color_explicit;               ///< Its `color` is not `currentcolor`.
  bool paints_own;                   ///< It sets a fill or stroke of its own for the text.
} HlLayer;

struct HlPlan {
  HlLayer * layers;
  size_t count, cap;
  int * top;       ///< Per glyph: the topmost layer covering it, or -1.
  double (*color)[4]; ///< Per glyph: the color its text is drawn in: the topmost covering layer's `color` that is not `currentcolor`, else the original's.
  size_t glyphs;
};

static void * hcalloc(GLAYPAINT_Text * t, size_t n, size_t size) {
  const GLAYPAINT_Allocator * a = &t->h.painter->allocator;
  return a->calloc_fn(a->ctx, n, size);
}

static void hfree(GLAYPAINT_Text * t, void * p) {
  const GLAYPAINT_Allocator * a = &t->h.painter->allocator;
  a->free_fn(a->ctx, p);
}

void glaypaint__hl_free(GLAYPAINT_Text * t, HlPlan * plan) {
  if (!plan) {
    return;
  }
  for (size_t i = 0; i < plan->count; i++) {
    gmark_css_computed_free(plan->layers[i].style);
    hfree(t, plan->layers[i].cov);
  }
  hfree(t, plan->layers);
  hfree(t, plan->top);
  hfree(t, plan->color);
  hfree(t, plan);
}

static int rank_of(int kind) {
  switch (kind) {
  case GLAY_HIGHLIGHT_SPELLING_ERROR: return 2;
  case GLAY_HIGHLIGHT_GRAMMAR_ERROR: return 1;
  case GLAY_HIGHLIGHT_TARGET_TEXT: return 3;
  case GLAY_HIGHLIGHT_SEARCH_TEXT: return 4;
  case GLAY_HIGHLIGHT_SELECTION: return 5;
  default: return 0;
  }
}

static int cmp_layer(const void * a, const void * b) {
  const HlLayer * x = (const HlLayer *)a, * y = (const HlLayer *)b;
  if (x->rank != y->rank) {
    return x->rank < y->rank ? -1 : 1;
  }
  if (x->priority != y->priority) {
    return x->priority < y->priority ? -1 : 1;
  }
  return x->order < y->order ? -1 : x->order > y->order ? 1 : 0;
}

/** The color a layer's own property gives, `currentcolor` being `current`. */
static GLAYPAINT_Result layer_color(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const double current[4],
    double rgba[4], bool * ok) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, id);
  GLAYPAINT_ColorKind k;
  *ok = false;
  if (glaypaint__is_currentcolor(v) && !gmark_css_computed_forced_colors(style)) {
    memcpy(rgba, current, 4 * sizeof *rgba);
    *ok = true;
    return GLAYPAINT_OK;
  }
  k = glaypaint__read_forced(t->h.painter, NULL, style, id, v, rgba);
  if (k == GLAYPAINT_COLOR_OK) {
    *ok = true;
    return GLAYPAINT_OK;
  }
  return k == GLAYPAINT_COLOR_UNRESOLVED ? t->h.refuse(t->h.user, "color-space", "5.7.1") : GLAYPAINT_ERR_INTERNAL;
}

/**
 * In forced colors mode the highlights that have paired default colors (CSS Pseudo-Elements 4, "Default UA Styles": the selection
 * and the target text) take that pair, whatever the author wrote: Color Adjust 1 forces a color to what an empty author style sheet
 * gives, and an empty one gives the pair (both pinned browsers draw the selection so). `forced-color-adjust: none` keeps the author's.
 */
static void forced_pair(GLAYPAINT_Text * t, HlLayer * layer) {
  const char * fg = layer->rank == 5 ? "HighlightText" : layer->rank == 3 ? "MarkText" : NULL;
  double text[4], back[4];
  if (!fg || !gmark_css_computed_forced_colors(layer->style)) {
    return;
  }
  if (!glaypaint__system_color(t->h.painter, layer->style, fg, glaypaint__dark(layer->style), text) ||
      !glaypaint__system_color(t->h.painter, layer->style, layer->rank == 5 ? "Highlight" : "Mark", glaypaint__dark(layer->style), back)) {
    return;
  }
  for (int k = 0; k < 3; k++) {
    text[k] *= 255.0;
    back[k] *= 255.0;
  }
  glaypaint__quantize_color(text, layer->color);
  glaypaint__quantize_color(back, layer->bg);
  layer->color_explicit = true;
  layer->has_bg = layer->bg[3] > 0;
}

/** The computed style of `set`'s highlight pseudo-element on `element`; `*style` NULL when it cannot be had. */
static GLAYPAINT_Result layer_style(GLAYPAINT_Text * t, GLAY_Node element, const GLAYPAINT_HighlightSet * set, GMARK_CSS_Computed_Style ** style) {
  GLAY_Error err;
  uint64_t version = 0;
  GLAY_Result gr;
  memset(&err, 0, sizeof err);
  *style = NULL;
  gr = glay_context_highlight_style(t->h.context, element, (GLAY_Highlight)set->kind, set->name, set->name_length, style, &version, &err);
  if (gr == GLAY_OK) {
    return GLAYPAINT_OK;
  }
  *style = NULL;
  /* The tree cannot style a highlight (no `highlight_style`), or the call was refused: the highlight is not drawn, and said so. */
  return gr == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : t->h.refuse(t->h.user, "highlight-style", "5.6.1");
}

GLAYPAINT_Result glaypaint__hl_plan(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const double base[4], HlPlan ** out) {
  const GLAYPAINT_Highlights * hs = t->h.painter->highlights;
  const GLAYINLINE_LineRun * lr = run->run;
  GLAY_Node element = NULL;
  HlPlan * plan = NULL;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  *out = NULL;
  if (!hs || hs->size < offsetof(GLAYPAINT_Highlights, set_count) + sizeof hs->set_count || !hs->set_count || !run->box || !lr->glyph_count ||
      run->kind != GLAY_TEXT_RUN_TEXT || glay_context_box_element(t->h.context, run->box, &element) != GLAY_OK || !element) {
    return GLAYPAINT_OK;
  }
  plan = hcalloc(t, 1, sizeof *plan);
  if (!plan) {
    return GLAYPAINT_ERR_OOM;
  }
  plan->glyphs = lr->glyph_count;
  plan->layers = hcalloc(t, hs->set_count, sizeof *plan->layers);
  plan->top = hcalloc(t, lr->glyph_count, sizeof *plan->top);
  plan->color = hcalloc(t, lr->glyph_count, sizeof *plan->color);
  if (!plan->layers || !plan->top || !plan->color) {
    glaypaint__hl_free(t, plan);
    return GLAYPAINT_ERR_OOM;
  }
  plan->cap = hs->set_count;
  for (size_t si = 0; si < hs->set_count && r == GLAYPAINT_OK; si++) {
    const GLAYPAINT_HighlightSet * set = &hs->sets[si];
    HlLayer * layer = &plan->layers[plan->count];
    bool any = false;
    layer->cov = hcalloc(t, lr->glyph_count, sizeof *layer->cov);
    if (!layer->cov) {
      r = GLAYPAINT_ERR_OOM;
      break;
    }
    for (size_t ri = 0; ri < set->range_count; ri++) {
      const GLAYPAINT_HighlightRange * range = &set->ranges[ri];
      size_t bs = 0, be = 0;
      if (range->end <= range->start || !glay_text_range(item->fragment, range->node, range->start, range->end, &bs, &be)) {
        continue;
      }
      for (size_t gi = 0; gi < lr->glyph_count; gi++) {
        if (lr->glyphs[gi].cluster >= bs && lr->glyphs[gi].cluster < be) {
          layer->cov[gi] = true;
          any = true;
        }
      }
    }
    if (!any) {
      hfree(t, layer->cov);
      layer->cov = NULL;
      continue;
    }
    if ((r = layer_style(t, element, set, &layer->style)) != GLAYPAINT_OK || !layer->style) {
      hfree(t, layer->cov);
      layer->cov = NULL;
      continue;
    }
    layer->rank = rank_of(set->kind);
    layer->priority = set->kind == GLAY_HIGHLIGHT_CUSTOM ? set->priority : 0;
    layer->order = si;
    plan->count++;
  }
  if (r != GLAYPAINT_OK || !plan->count) {
    glaypaint__hl_free(t, plan);
    return r;
  }
  if (plan->count > 1) {
    qsort(plan->layers, plan->count, sizeof *plan->layers, cmp_layer);
  }
  {
    const GMARK_CSS_Property_Id color_id = t->h.painter->props.color, bg_id = t->h.painter->props.background_color;
    for (size_t i = 0; i < plan->count && r == GLAYPAINT_OK; i++) {
      HlLayer * layer = &plan->layers[i];
      bool ok;
      const double * below = i ? plan->layers[i - 1].color : base;
      layer->color_explicit = !glaypaint__is_currentcolor(gmark_css_computed_root(layer->style, color_id)) || gmark_css_computed_forced_colors(layer->style);
      {
        /* A highlight may set the fill and stroke of its text (CSS Pseudo-Elements 4, "Applicable Properties"): the text it redraws
           then takes its paints from the highlight's style. The `-webkit-` text properties are not among them, and neither pinned
           browser applies them. */
        const GMARK_CSS_Property_Id own[] = {t->p.fill_color_std, t->p.stroke_color, t->p.stroke_width};
        for (size_t k = 0; k < sizeof own / sizeof own[0]; k++) {
          bool initial = true;
          if (gmark_css_computed_is_initial_status(layer->style, own[k], &initial) == GMARK_CSS_OK && !initial) {
            layer->paints_own = true;
          }
        }
      }
      if ((r = layer_color(t, layer->style, color_id, below, layer->color, &ok)) != GLAYPAINT_OK) {
        break;
      }
      if ((r = layer_color(t, layer->style, bg_id, layer->color, layer->bg, &ok)) != GLAYPAINT_OK) {
        break;
      }
      layer->has_bg = layer->bg[3] > 0;
      forced_pair(t, layer);
    }
  }
  if (r != GLAYPAINT_OK) {
    glaypaint__hl_free(t, plan);
    return r;
  }
  for (size_t gi = 0; gi < plan->glyphs; gi++) {
    plan->top[gi] = -1;
    memcpy(plan->color[gi], base, 4 * sizeof(double));
    for (size_t i = 0; i < plan->count; i++) {
      if (plan->layers[i].cov[gi]) {
        plan->top[gi] = (int)i;
      }
    }
    /* "currentColor" of a highlight's color is the color of the next active layer below at that glyph, else the original's. */
    for (int i = plan->top[gi]; i >= 0; i--) {
      if (plan->layers[i].cov[gi] && plan->layers[i].color_explicit) {
        memcpy(plan->color[gi], plan->layers[i].color, 4 * sizeof(double));
        break;
      }
    }
  }
  *out = plan;
  return GLAYPAINT_OK;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Drawing                                                                                                            */
/* ---------------------------------------------------------------------------------------------------------------- */

typedef enum Which { W_COVERED, W_UNCOVERED, W_OWNED } Which;

/**
 * The cells the glyphs `which` selects stand in, in maximal stretches of neighbors in the run, as rectangles in device pixels
 * (x0, y0, x1, y1): the glyph cells along the line, the item's extent across it (grown by `grow` device pixels each way, for a clip that
 * must not cut a decoration). Returns how many; `rects` holds room for one per glyph.
 */
static size_t cells(const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g, const HlPlan * plan,
    size_t layer, Which which, bool snap, double grow, double * rects) {
  const GLAYINLINE_PlacedGlyph * p = run->run->glyphs;
  const bool vertical = run->vertical || run->quarter_turns;
  const double ay = glay_unit_to_px(item->rect.y), ax = glay_unit_to_px(item->rect.x);
  const double aw = glay_unit_to_px(item->rect.width), ah = glay_unit_to_px(item->rect.height);
  double cx0 = ax, cx1 = ax + aw;
  size_t n = 0;
  bool open = false;
  double lo = 0, hi = 0;
  if (vertical && run->run->glyph_count) {
    glaypaint__column_extent(run, g, &cx0, &cx1);
  }
  for (size_t i = 0; i <= run->run->glyph_count; i++) {
    bool in = false;
    double a = 0, z = 0;
    if (i < run->run->glyph_count) {
      const bool hidden = g->skip && g->skip[i];
      const bool cov = plan->layers[layer].cov[i];
      in = !hidden && (which == W_COVERED ? cov : which == W_UNCOVERED ? plan->top[i] < 0 : plan->top[i] == (int)layer);
      if (in) {
        const double pen = vertical ? p[i].pen_y + g->y : p[i].pen_x + g->x;
        a = pen;
        z = (pen + (run->quarter_turns == 3 ? -p[i].advance : p[i].advance));
        if (z < a) {
          const double s = a;
          a = z;
          z = s;
        }
      }
    }
    if (in && open) {
      lo = a < lo ? a : lo;
      hi = z > hi ? z : hi;
    }
    else if (in) {
      open = true;
      lo = a;
      hi = z;
    }
    if (open && !in) {
      double * r = &rects[n * 4];
      const double s0 = snap ? glaypaint__snap(lo) : lo, s1 = snap ? glaypaint__snap(hi) : hi;
      if (vertical) {
        r[0] = (snap ? glaypaint__snap(cx0) : cx0) - grow;
        r[2] = (snap ? glaypaint__snap(cx1) : cx1) + grow;
        r[1] = s0;
        r[3] = s1;
      }
      else {
        r[0] = s0;
        r[2] = s1;
        r[1] = (snap ? glaypaint__snap(ay) : ay) - grow;
        r[3] = (snap ? glaypaint__snap(ay + ah) : ay + ah) + grow;
      }
      n++;
      open = false;
    }
  }
  return n;
}

GLAYPAINT_Result glaypaint__hl_wash(GLAYPAINT_Text * t, GLAY_Node element, double (*out)[4], size_t cap, size_t * count) {
  const GLAYPAINT_Highlights * hs = t->h.painter->highlights;
  const GLAYPAINT_Props * P = &t->h.painter->props;
  HlLayer * layers;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  size_t n = 0;
  *count = 0;
  if (!hs || hs->size < offsetof(GLAYPAINT_Highlights, set_count) + sizeof hs->set_count || !hs->set_count) {
    return GLAYPAINT_OK;
  }
  if (!(layers = hcalloc(t, hs->set_count, sizeof *layers))) {
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t si = 0; si < hs->set_count && r == GLAYPAINT_OK; si++) {
    const GLAYPAINT_HighlightSet * set = &hs->sets[si];
    HlLayer * layer = &layers[n];
    bool covered = false;
    for (size_t ri = 0; ri < set->range_count; ri++) {
      covered = covered || (set->ranges[ri].node == (const void *)element && set->ranges[ri].end > set->ranges[ri].start);
    }
    if (!covered) {
      continue;
    }
    if ((r = layer_style(t, element, set, &layer->style)) != GLAYPAINT_OK || !layer->style) {
      continue;
    }
    layer->rank = rank_of(set->kind);
    layer->priority = set->kind == GLAY_HIGHLIGHT_CUSTOM ? set->priority : 0;
    layer->order = si;
    n++;
  }
  if (n > 1) {
    qsort(layers, n, sizeof *layers, cmp_layer);
  }
  for (size_t i = 0; i < n && r == GLAYPAINT_OK && *count < cap; i++) {
    HlLayer * layer = &layers[i];
    const double none[4] = {0, 0, 0, 0};
    bool ok;
    /* The wash is the highlight's background color, or its color where that is transparent (CSS Pseudo-Elements 4, "Replaced
       Elements"); a `color` that was not specified, the originating element's, is neither. */
    layer->color_explicit = !glaypaint__is_currentcolor(gmark_css_computed_root(layer->style, P->color)) || gmark_css_computed_forced_colors(layer->style);
    if ((r = layer_color(t, layer->style, P->color, none, layer->color, &ok)) != GLAYPAINT_OK ||
        (r = layer_color(t, layer->style, P->background_color, layer->color, layer->bg, &ok)) != GLAYPAINT_OK) {
      break;
    }
    forced_pair(t, layer);
    if (!(layer->bg[3] > 0)) {
      if (!layer->color_explicit) {
        continue;
      }
      memcpy(layer->bg, layer->color, sizeof layer->bg);
    }
    if (layer->bg[3] > 0) {
      memcpy(out[*count], layer->bg, sizeof layer->bg);
      /* "a semi-transparent wash": the user agent may adjust the alpha. Half, as Firefox. */
      out[*count][3] = layer->bg[3] < 128.0 / 255.0 ? layer->bg[3] : 128.0 / 255.0;
      (*count)++;
    }
  }
  for (size_t i = 0; i < n; i++) {
    gmark_css_computed_free(layers[i].style);
  }
  hfree(t, layers);
  return r;
}

static GLAYPAINT_Result fill_rects(GLAYPAINT_Text * t, size_t node, const double * rects, size_t count, const double rgba[4]) {
  for (size_t i = 0; i < count; i++) {
    GSHGEOM_Path * path = NULL;
    GLAYPAINT_Result r;
    if (rects[i * 4 + 2] <= rects[i * 4] || rects[i * 4 + 3] <= rects[i * 4 + 1]) {
      continue;
    }
    if ((r = glaypaint__text_path_new(t, &path)) != GLAYPAINT_OK) {
      return r;
    }
    if (gshgeom_path_add_rect(path, rects[i * 4], rects[i * 4 + 1], rects[i * 4 + 2] - rects[i * 4], rects[i * 4 + 3] - rects[i * 4 + 1], 0, 0) !=
        GSHGEOM_OK) {
      gshgeom_path_destroy(path);
      return GLAYPAINT_ERR_INTERNAL;
    }
    if ((r = glaypaint__text_fill_path(t, node, path, GSHGEOM_FILL_NONZERO, rgba, 0, 0)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

/** The run with `style` as its one decorating style, so that a highlight's own decoration is drawn alone. */
static void own_decoration(const GLAY_TextRun * run, const GMARK_CSS_Computed_Style * style, GLAY_TextRun * copy, GLAY_TextDecoration * td) {
  *copy = *run;
  if (run->decoration_count) {
    *td = run->decorations[0];
  }
  else {
    memset(td, 0, sizeof *td);
    td->box = run->box;
    td->style = run->style;
  }
  (void)style;
  copy->decoration_count = 1;
  copy->decorations = td;
}

/** One decoration pass (`through` or not) of `run`, clipped to `count` rectangles. */
static GLAYPAINT_Result clipped_decor(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g, bool through,
    const GMARK_CSS_Computed_Style * over, const double * recolor, const double * rects, size_t count) {
  GLAYPAINT_Result r, q;
  if (!count) {
    return GLAYPAINT_OK;
  }
  if ((r = glaypaint__text_clip_push(t, g->node, rects, count)) != GLAYPAINT_OK) {
    return r;
  }
  r = glaypaint__decor_draw_ex(t, item, run, g, through, over, recolor);
  q = glaypaint__text_clip_pop(t);
  return r != GLAYPAINT_OK ? r : q;
}

GLAYPAINT_Result glaypaint__hl_draw(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g,
    const TextSynth * synth, const double base[4], HlPlan * plan) {
  const size_t n = run->run->glyph_count;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  double * rects = hcalloc(t, n + 1, 4 * sizeof *rects);
  bool * skip = hcalloc(t, n + 1, sizeof *skip);
  const double grow = glaypaint__decor_reach(t, item, run, NULL);
  TextGlyphs gl = *g;
  size_t count;
  if (!rects || !skip) {
    hfree(t, rects);
    hfree(t, skip);
    return GLAYPAINT_ERR_OOM;
  }
  /* The backgrounds, lowest layer first: each is drawn over the one below. */
  for (size_t li = 0; li < plan->count && r == GLAYPAINT_OK; li++) {
    const HlLayer * layer = &plan->layers[li];
    if (layer->has_bg) {
      count = cells(item, run, g, plan, li, W_COVERED, true, 0, rects);
      r = fill_rects(t, g->node, rects, count, layer->bg);
    }
  }
  /* What the layers leave of the original: its decorations under, then its text, on the glyphs no layer covers. */
  if (r == GLAYPAINT_OK) {
    for (size_t i = 0; i < n; i++) {
      skip[i] = (g->skip && g->skip[i]) || plan->top[i] >= 0;
    }
    gl.skip = skip;
    count = cells(item, run, g, plan, 0, W_UNCOVERED, false, grow, rects);
    r = clipped_decor(t, item, run, g, false, NULL, NULL, rects, count);
    if (r == GLAYPAINT_OK) {
      r = glaypaint__text_draw_glyphs(t, &gl, synth, base);
    }
  }
  /* Then each layer, lowest first, over what is below: its text-shadow (over its own background), the decorations of the originals it
     redraws (in its own color where that is not `currentcolor`) and those it introduces, and its text. The covered text is redrawn in the
     color of the topmost layer of its own, glyph by glyph, since `currentcolor` is the layer below's there. */
  for (size_t li = 0; li < plan->count && r == GLAYPAINT_OK; li++) {
    const HlLayer * layer = &plan->layers[li];
    GLAY_TextRun own;
    GLAY_TextDecoration td;
    for (size_t i = 0; i < n; i++) {
      skip[i] = (g->skip && g->skip[i]) || !layer->cov[i];
    }
    gl.skip = skip;
    r = glaypaint__text_shadows(t, item, run, layer->style, &gl, synth, false, false);
    if (r != GLAYPAINT_OK) {
      break;
    }
    count = cells(item, run, g, plan, li, W_OWNED, false, grow, rects);
    r = clipped_decor(t, item, run, g, false, NULL, layer->color_explicit ? layer->color : NULL, rects, count);
    if (r == GLAYPAINT_OK) {
      own_decoration(run, layer->style, &own, &td);
      count = cells(item, run, g, plan, li, W_COVERED, false, glaypaint__decor_reach(t, item, &own, layer->style), rects);
      r = clipped_decor(t, item, &own, g, false, layer->style, NULL, rects, count);
    }
    /* The glyphs this layer is the top of, by the color they take. */
    for (size_t first = 0; first < n && r == GLAYPAINT_OK; first++) {
      const double * c = plan->color[first];
      bool any = false;
      if (plan->top[first] != (int)li || (g->skip && g->skip[first]) || plan->color[first][3] < 0) {
        continue;
      }
      for (size_t i = 0; i < n; i++) {
        const bool mine = plan->top[i] == (int)li && !(g->skip && g->skip[i]) && plan->color[i][3] >= 0 && memcmp(plan->color[i], c, 4 * sizeof(double)) == 0;
        skip[i] = !mine;
        any = any || mine;
      }
      if (any) {
        double cc[4];
        TextGlyphs own_paints;
        memcpy(cc, c, sizeof cc);
        gl.skip = skip;
        own_paints = gl;
        if (layer->paints_own) {
          own_paints.paint_style = layer->style;
          own_paints.box = NULL;
          bool initial = true, ok = true;
          if (gmark_css_computed_is_initial_status(layer->style, t->p.fill_color_std, &initial) == GMARK_CSS_OK && !initial &&
              ((r = glaypaint__text_fill(t, layer->style, cc, &ok)) != GLAYPAINT_OK || !ok)) {
            break;
          }
        }
        r = glaypaint__text_draw_glyphs(t, &own_paints, synth, cc);
        for (size_t i = 0; i < n; i++) {
          if (!skip[i]) {
            plan->color[i][3] = -1; /* done: not drawn twice */
          }
        }
      }
    }
  }
  /* The emphasis marks, over the text; then the line-throughs, over both, in the same order. */
  if (r == GLAYPAINT_OK) {
    r = glaypaint__marks_emphasis(t, item, run, g);
  }
  if (r == GLAYPAINT_OK) {
    count = cells(item, run, g, plan, 0, W_UNCOVERED, false, grow, rects);
    r = clipped_decor(t, item, run, g, true, NULL, NULL, rects, count);
  }
  for (size_t li = 0; li < plan->count && r == GLAYPAINT_OK; li++) {
    const HlLayer * layer = &plan->layers[li];
    GLAY_TextRun own;
    GLAY_TextDecoration td;
    count = cells(item, run, g, plan, li, W_OWNED, false, grow, rects);
    r = clipped_decor(t, item, run, g, true, NULL, layer->color_explicit ? layer->color : NULL, rects, count);
    if (r == GLAYPAINT_OK) {
      own_decoration(run, layer->style, &own, &td);
      count = cells(item, run, g, plan, li, W_COVERED, false, glaypaint__decor_reach(t, item, &own, layer->style), rects);
      r = clipped_decor(t, item, &own, g, true, layer->style, NULL, rects, count);
    }
  }
  /* A layer's inner shadows are over its text and decorations (CSS Text Decoration 4, "text-shadow"). */
  for (size_t li = 0; li < plan->count && r == GLAYPAINT_OK; li++) {
    const HlLayer * layer = &plan->layers[li];
    for (size_t i = 0; i < n; i++) {
      skip[i] = (g->skip && g->skip[i]) || !layer->cov[i];
    }
    gl.skip = skip;
    r = glaypaint__text_shadows(t, item, run, layer->style, &gl, synth, false, true);
  }
  hfree(t, rects);
  hfree(t, skip);
  return r;
}

GLAYPAINT_Result glaypaint__text_backplate(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g,
    const GMARK_CSS_Computed_Style * style) {
  GMARK_CSS_Forced_Color plate;
  const GLAYINLINE_LineRun * lr = run->run;
  double rgba[4], raw[4], rect[4];
  const GLAYINLINE_PlacedGlyph * p = lr->glyphs;
  double lo = 0, hi = 0;
  if (!t->h.painter->forced_backplate || t->mask_on || !lr->glyph_count || !gmark_css_computed_forced_colors(style)) {
    return GLAYPAINT_OK;
  }
  memset(&plate, 0, sizeof plate);
  if (gmark_css_computed_forced_backplate(style, NULL, &plate) != GMARK_CSS_OK || !plate.forced) {
    return GLAYPAINT_OK;
  }
  for (size_t i = 0; i < lr->glyph_count; i++) {
    const double pen = run->vertical || run->quarter_turns ? p[i].pen_y + g->y : p[i].pen_x + g->x;
    const double a = pen, z = (pen + (run->quarter_turns == 3 ? -p[i].advance : p[i].advance));
    lo = i == 0 || a < lo ? a : lo;
    lo = z < lo ? z : lo;
    hi = i == 0 || z > hi ? z : hi;
    hi = a > hi ? a : hi;
  }
  {
    /* (An initial letter's item is the letter's, not its annotation's.) */
    const double ay = t->annotation ? g->y + p[0].pen_y - lr->ascent : glay_unit_to_px(item->rect.y);
    const double ah = t->annotation ? lr->ascent + lr->descent : glay_unit_to_px(item->rect.height);
    if (run->vertical || run->quarter_turns) {
      double cx0, cx1;
      glaypaint__column_extent(run, g, &cx0, &cx1);
      rect[0] = glaypaint__snap(cx0);
      rect[2] = glaypaint__snap(cx1);
      rect[1] = glaypaint__snap(lo);
      rect[3] = glaypaint__snap(hi);
    }
    else {
      rect[0] = glaypaint__snap(lo);
      rect[2] = glaypaint__snap(hi);
      rect[1] = glaypaint__snap(ay);
      rect[3] = glaypaint__snap(ay + ah);
    }
  }
  raw[0] = plate.rgba[0] * 255.0;
  raw[1] = plate.rgba[1] * 255.0;
  raw[2] = plate.rgba[2] * 255.0;
  raw[3] = plate.rgba[3];
  glaypaint__quantize_color(raw, rgba);
  return fill_rects(t, g->node, rect, 1, rgba);
}
