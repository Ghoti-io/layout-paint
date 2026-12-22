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
 * What a line draws that no paint item of its own stands for (CSS Text Decoration 4, 3: emphasis marks; CSS Ruby 1:
 * annotation text; CSS Overflow 4: `text-overflow` marks and the block ellipsis; CSS Text 4: the hyphen; CSS Generated
 * Content 3: leaders). Layout-inline has set every one of them as glyph runs on the line, or as a line of its own, so each is
 * drawn as text in the style of what it belongs to, at the place layout gave it: the painter adds nothing but the color. Emphasis marks
 * are drawn with the text they mark and an annotation as the item layout lists it as; the rest once, with the first item of the line.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "text_internal.h"

#include <string.h>

/** Whether a computed `display` makes an inline box (one text runs through) and not a block container. */
static bool inline_display(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, t->p.display);
  static const char * const words[] = {"inline", "contents", "ruby", "ruby-base", "ruby-text", "ruby-base-container", "ruby-text-container"};
  if (!v) {
    return false;
  }
  if (v->kind == GMARK_CSS_VAL_LIST && v->child_count) {
    /* `inline` or `inline flow`: an inline box; `inline flow-root` is an atomic inline, a block container of its own. */
    if (v->child_count > 2 || !glaypaint__is_keyword(&v->children[0], "inline")) {
      return false;
    }
    return v->child_count == 1 || glaypaint__is_keyword(&v->children[1], "flow");
  }
  for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
    if (glaypaint__is_keyword(v, words[i])) {
      return true;
    }
  }
  return false;
}

/** The style of the block container a line of `box`'s text is in: the nearest ancestor that is not an inline box. */
static const GMARK_CSS_Computed_Style * block_style(GLAYPAINT_Text * t, const GLAY_Box * box) {
  const GMARK_CSS_Computed_Style * last = NULL;
  for (const GLAY_Box * b = box; b; b = glay_box_parent(b)) {
    const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
    if (!s) {
      continue;
    }
    last = s;
    if (!inline_display(t, s)) {
      return s;
    }
  }
  return last;
}

/** One run of a line, or of a track or a mark, drawn in `style`'s font settings and the straight color `rgba`, `(x, y)` added to its glyphs. */
static GLAYPAINT_Result draw_run(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, const GLAYINLINE_LineRun * run, double x,
    double y, size_t node, const double rgba[4], bool snap_origin, bool shadows) {
  TextGlyphs g;
  TextSynth synth;
  if (!run->glyph_count || !run->face || run->object) {
    return GLAYPAINT_OK;
  }
  memset(&g, 0, sizeof g);
  g.face = run->face;
  g.variation = run->variation;
  g.glyphs = run->glyphs;
  g.count = run->glyph_count;
  g.size = run->size;
  g.small_caps_scale = run->small_caps_scale;
  g.position_scale = run->position_scale;
  g.combine_scale = run->combine_scale;
  g.quarter_turns = run->orientation == GLAYINLINE_ORIENT_RUN_CW ? 1u : run->orientation == GLAYINLINE_ORIENT_RUN_CCW ? 3u : 0u;
  g.snap_baseline = run->orientation == GLAYINLINE_ORIENT_RUN_HORIZONTAL;
  g.x = x;
  g.y = y;
  if (snap_origin) {
    /* A mark that stands apart from the text's run is painted by the pinned browsers from a whole device pixel. */
    const double at = x + run->glyphs[0].x;
    g.x = glaypaint__snap(at * t->h.dpr) / t->h.dpr - run->glyphs[0].x;
  }
  g.node = node;
  g.paint_style = style;
  g.box = t->line_box;
  g.line = t->line_fragment;
  g.hint = glaypaint__text_hint(t, style);
  glaypaint__text_synthesis(t, style, run->face, &synth);
  if (!shadows) {
    return glaypaint__text_draw_glyphs(t, &g, &synth, rgba);
  }
  /* What is drawn for a line that is not a run of its text (ruby text, a hyphen, an ellipsis) casts the shadows too. */
  {
    GLAYPAINT_Result r = glaypaint__text_shadows(t, NULL, NULL, style, &g, &synth, false, false);
    if (r == GLAYPAINT_OK) {
      r = glaypaint__text_draw_glyphs(t, &g, &synth, rgba);
    }
    return r != GLAYPAINT_OK ? r : glaypaint__text_shadows(t, NULL, NULL, style, &g, &synth, false, true);
  }
}

/** The color of a property of `style` that is a color (`text-emphasis-color`), `currentcolor` the style's. */
static GLAYPAINT_Result style_color(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property, double rgba[4],
    bool * ok) {
  GLAYPAINT_ColorKind k = glaypaint__read_forced(t->h.painter, NULL, style, property, gmark_css_computed_root(style, property), rgba);
  *ok = false;
  if (k == GLAYPAINT_COLOR_OK) {
    *ok = true;
    return GLAYPAINT_OK;
  }
  if (k == GLAYPAINT_COLOR_UNRESOLVED) {
    return t->h.refuse(t->h.user, "color-space", "5.7.1");
  }
  return GLAYPAINT_ERR_INTERNAL;
}

/** The runs of an annotation track and of its nested tracks, drawn in the style the track is of. */
static GLAYPAINT_Result draw_track(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, const GLAYINLINE_LineAnnotation * a, bool emphasis,
    double x, double y, size_t node) {
  double rgba[4];
  bool ok;
  GLAYPAINT_Result r;
  if (!style || !glaypaint__text_visible(t, style)) {
    return GLAYPAINT_OK;
  }
  if (a->run_count) {
    if (t->shadow_on) {
      /* The shadow of the marks, with the text's they are on. */
      memcpy(rgba, t->shadow_rgba, sizeof rgba);
      ok = true;
      r = GLAYPAINT_OK;
    }
    else {
      r = emphasis ? style_color(t, style, t->p.emphasis_color, rgba, &ok) : glaypaint__text_fill(t, style, rgba, &ok);
    }
    if (r != GLAYPAINT_OK || !ok) {
      return r;
    }
    for (size_t i = 0; i < a->run_count; i++) {
      if ((r = draw_run(t, style, &a->runs[i], x, y, node, rgba, false, !emphasis)) != GLAYPAINT_OK) {
        return r;
      }
    }
  }
  for (size_t i = 0; i < a->child_count; i++) {
    if ((r = draw_track(t, style, &a->children[i], emphasis, x, y, node)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

/** One `text-overflow` mark: its line of its own, begun at `pos` along the block's line, on the line's baseline. */
static GLAYPAINT_Result draw_overflow_mark(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, const GLAY_TextOverflowMark * m,
    const GLAY_TextRun * base, double tx, double ty, size_t node) {
  double rgba[4];
  bool ok;
  GLAYPAINT_Result r;
  if (!m->marked || !m->line || !m->line->run_count || !style) {
    return GLAYPAINT_OK;
  }
  if ((r = glaypaint__text_fill(t, style, rgba, &ok)) != GLAYPAINT_OK || !ok) {
    return r;
  }
  for (size_t i = 0; i < m->line->run_count; i++) {
    const GLAYINLINE_LineRun * run = &m->line->runs[i];
    double dx, dy;
    if (!run->glyph_count) {
      continue;
    }
    if (base->vertical) {
      /* The mark's column: along it from `pos`, across it on the line's baseline. */
      dx = base->run->glyphs[0].pen_x - run->glyphs[0].pen_x;
      dy = m->pos;
    }
    else {
      dx = m->pos;
      dy = base->run->glyphs[0].pen_y - run->glyphs[0].pen_y;
    }
    if ((r = draw_run(t, style, run, tx + dx, ty + dy, node, rgba, true, true)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__marks_letter(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, const GLAYINLINE_Line * line, double x, double y,
    size_t node) {
  double rgba[4];
  bool ok;
  GLAYPAINT_Result r;
  if (!style || !line || !glaypaint__text_visible(t, style)) {
    return GLAYPAINT_OK;
  }
  if ((r = glaypaint__text_fill(t, style, rgba, &ok)) != GLAYPAINT_OK || !ok) {
    return r;
  }
  for (size_t i = 0; i < line->run_count; i++) {
    if ((r = draw_run(t, style, &line->runs[i], x, y, node, rgba, false, true)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__marks_annotation(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextAnnotation * a, double tx, double ty) {
  return draw_track(t, (const GMARK_CSS_Computed_Style *)a->style, a->annotation, false, tx + a->dx, ty + a->dy, item->node);
}

/** Whether a run's glyphs of the cluster that begins at `byte` are left out (`text-overflow`). */
static bool cluster_skipped(const TextGlyphs * g, size_t byte) {
  for (size_t i = 0; g->skip && i < g->count; i++) {
    if (g->skip[i] && g->glyphs[i].cluster == byte) {
      return true;
    }
  }
  return false;
}

GLAYPAINT_Result glaypaint__marks_emphasis(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g) {
  GLAY_LineText line;
  if (!glay_fragment_line_text(item->fragment, &line)) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  for (size_t i = 0; i < line.annotation_count; i++) {
    const GLAYINLINE_LineAnnotation * la = &line.line->annotations[i];
    GLAY_TextAnnotation a;
    GLAYPAINT_Result r;
    if (la->kind != GLAYINLINE_ANNOTATION_EMPHASIS || la->base_start < run->run->start || la->base_start >= run->run->end ||
        cluster_skipped(g, la->base_start)) {
      continue;
    }
    if (!glay_text_annotation(item->fragment, i, &a)) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    /* The marks are in the paragraph's coordinates, as the run's glyphs are, and move with it. */
    if ((r = draw_track(t, (const GMARK_CSS_Computed_Style *)a.style, a.annotation, true, g->x, g->y, item->node)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__marks_line(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_LineText * line, double tx, double ty) {
  GLAYPAINT_Result r;
  GLAY_TextRun base;
  const GMARK_CSS_Computed_Style * block = NULL;
  const GMARK_CSS_Computed_Style * previous = NULL;
  bool have_base = false;
  /* A run with glyphs of the line's own text gives the baseline the marks stand on. */
  for (size_t i = 0; i < line->run_count && !have_base; i++) {
    GLAY_TextRun run;
    if (!glay_text_run(item->fragment, i, &run)) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if (run.box && run.run->glyph_count && run.kind == GLAY_TEXT_RUN_TEXT) {
      base = run;
      have_base = true;
    }
  }
  block = item->box ? block_style(t, item->box) : NULL;
  /* The runs that stand for no text of a box, and a leader's copies. */
  for (size_t i = 0; i < line->run_count; i++) {
    GLAY_TextRun run;
    const GMARK_CSS_Computed_Style * style;
    double rgba[4];
    bool ok;
    if (!glay_text_run(item->fragment, i, &run)) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if (run.style && run.kind == GLAY_TEXT_RUN_TEXT) {
      previous = (const GMARK_CSS_Computed_Style *)run.style;
    }
    if (t->mask_on && run.box && !glaypaint__text_in_mask(t, run.box)) {
      continue;
    }
    if (run.kind == GLAY_TEXT_RUN_LEADER && have_base) {
      /* The copies of a leader's string stand along the line from `leader_pos`, one advance apart. */
      const GLAYINLINE_Line * ll = NULL;
      const char * ltext = NULL;
      size_t llen = 0;
      GLAY_TextOverflowMark copy;
      style = run.style ? (const GMARK_CSS_Computed_Style *)run.style : block;
      if (!style || !run.run->leader_count || !glaypaint__text_visible(t, style) || !glay_text_leader(item->fragment, i, &ll, &ltext, &llen) || !ll ||
          !ll->run_count || !(ll->extent > 0.0)) {
        continue;
      }
      memset(&copy, 0, sizeof copy);
      copy.marked = true;
      copy.line = ll;
      for (size_t k = 0; k < run.run->leader_count; k++) {
        copy.pos = run.run->leader_pos + (double)k * ll->extent;
        if ((r = draw_overflow_mark(t, style, &copy, &base, tx, ty, item->node)) != GLAYPAINT_OK) {
          return r;
        }
      }
      continue;
    }
    if (run.kind != GLAY_TEXT_RUN_HYPHEN && run.kind != GLAY_TEXT_RUN_TRUNCATION && run.kind != GLAY_TEXT_RUN_BLOCK_ELLIPSIS) {
      continue;
    }
    /* A hyphen is in the style of the text it ends; the others in the block's. */
    style = run.kind == GLAY_TEXT_RUN_HYPHEN ? (previous ? previous : block) : block;
    if (!style || !glaypaint__text_visible(t, style)) {
      continue;
    }
    if ((r = glaypaint__text_fill(t, style, rgba, &ok)) != GLAYPAINT_OK || !ok) {
      return r;
    }
    if ((r = draw_run(t, style, run.run, tx, ty, item->node, rgba, true, true)) != GLAYPAINT_OK) {
      return r;
    }
  }
  /* The marks of `text-overflow`. */
  if (line->text_overflow && have_base) {
    GLAY_TextOverflow ov;
    if (glay_text_overflow(item->fragment, &ov)) {
      if ((r = draw_overflow_mark(t, block, &ov.low, &base, tx, ty, item->node)) != GLAYPAINT_OK ||
          (r = draw_overflow_mark(t, block, &ov.high, &base, tx, ty, item->node)) != GLAYPAINT_OK) {
        return r;
      }
    }
  }
  return GLAYPAINT_OK;
}
