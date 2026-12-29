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
 * are drawn with the text they mark and an annotation as the item layout lists it as; the rest once for the line. A sink reads the
 * characters in the order of the list, so what follows some text of the line (a hyphen, an ellipsis, a leader's copies) is drawn
 * after the run of that text, and what precedes all of it with the line's first item. A mark's outer shadows are always drawn with
 * the first item, under the whole line.
 */

#include <ghoti.io/layout-paint/macros.h>

#include "text_internal.h"

#include <stdint.h>
#include <string.h>

/** Whether a computed `display` makes an inline box (one text runs through) and not a block container. */
static bool inline_display(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, t->p.display);
  static const char * const words[] = {"contents", "ruby", "ruby-base", "ruby-text", "ruby-base-container", "ruby-text-container"};
  if (!v) {
    return false;
  }
  if (glaypaint__inline_flow(v)) {
    return true; /* `inline flow-root` is an atomic inline, a block container of its own */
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

/* What of a mark draw_run() draws. */
enum {
  MARK_UNDER = 1,    ///< Its outer shadows.
  MARK_GLYPHS = 2,   ///< Its glyphs.
  MARK_SHADOWED = 4, ///< With the glyphs, the inset shadows over them.
  MARK_WHOLE = MARK_UNDER | MARK_GLYPHS | MARK_SHADOWED
};

/**
 * The run of the line's own text that ends nearest before `at`, or at it, for what begins there to be drawn after; SIZE_MAX for
 * none. Every such run has an item of its own.
 */
static size_t run_before(const GLAY_PaintItem * item, const GLAY_LineText * line, size_t at) {
  size_t found = SIZE_MAX, end = 0;
  for (size_t i = 0; i < line->run_count; i++) {
    GLAY_TextRun run;
    if (glay_text_run(item->fragment, i, &run) && (run.kind == GLAY_TEXT_RUN_TEXT || run.kind == GLAY_TEXT_RUN_MARKER) && run.box &&
        run.run->glyph_count && !run.run->ellipsis && !run.run->hyphen && run.run->end <= at && (found == SIZE_MAX || run.run->end >= end)) {
      found = i;
      end = run.run->end;
    }
  }
  return found;
}

/** What of a mark that follows run `anchor` (SIZE_MAX for none) is drawn now: with the line's first item, or after run `after`. */
static unsigned parts_now(size_t anchor, size_t after) {
  if (after == SIZE_MAX) {
    return anchor == SIZE_MAX ? MARK_WHOLE : MARK_UNDER;
  }
  return anchor == after ? MARK_GLYPHS | MARK_SHADOWED : 0;
}

/** One run of a line, or of a track or a mark, drawn in `style`'s font settings and the straight color `rgba`, `(x, y)` added to its glyphs. */
static GLAYPAINT_Result draw_run(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, const GLAYINLINE_LineRun * run, double x,
    double y, size_t node, const double rgba[4], unsigned parts, const bool * skip) {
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
  g.chars = t->mark_text;
  g.chars_length = run->end < t->mark_length ? run->end : t->mark_length;
  g.silent = t->mark_silent;
  g.hyphen = run->hyphen && !g.silent;
  g.size = run->size;
  g.small_caps_scale = run->small_caps_scale;
  g.position_scale = run->position_scale;
  g.combine_scale = run->combine_scale;
  g.quarter_turns = run->orientation == GLAYINLINE_ORIENT_RUN_CW ? 1u : run->orientation == GLAYINLINE_ORIENT_RUN_CCW ? 3u : 0u;
  g.snap_baseline = run->orientation == GLAYINLINE_ORIENT_RUN_HORIZONTAL;
  g.x = x;
  g.y = y;
  g.node = node;
  g.skip = skip;
  g.paint_style = style;
  g.box = t->line_box;
  g.line = t->line_fragment;
  g.hint = glaypaint__text_hint(t, t->line_box, style);
  glaypaint__text_synthesis(t, style, run->face, &synth);
  /* What is drawn for a line that is not a run of its text (ruby text, a hyphen, an ellipsis) casts the shadows too. */
  GLAYPAINT_Result r = GLAYPAINT_OK;
  if (parts & MARK_UNDER) {
    r = glaypaint__text_shadows(t, NULL, NULL, style, &g, &synth, false, false);
  }
  if (r == GLAYPAINT_OK && (parts & MARK_GLYPHS)) {
    r = glaypaint__text_draw_glyphs(t, &g, &synth, rgba);
    if (r == GLAYPAINT_OK && (parts & MARK_SHADOWED)) {
      r = glaypaint__text_shadows(t, NULL, NULL, style, &g, &synth, false, true);
    }
  }
  return r;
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

/** The marks of an emphasis track, drawn in the style of the text they are on. */
static GLAYPAINT_Result draw_marks(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, const GLAYINLINE_LineAnnotation * a, double x, double y,
    size_t node) {
  double rgba[4];
  bool ok = true;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  if (!style || !a->run_count || !glaypaint__text_visible(t, style)) {
    return GLAYPAINT_OK;
  }
  if (t->shadow_on) {
    /* The shadow of the marks, with the text's they are on. */
    memcpy(rgba, t->shadow_rgba, sizeof rgba);
  }
  else {
    r = style_color(t, style, t->p.emphasis_color, rgba, &ok);
  }
  for (size_t i = 0; i < a->run_count && r == GLAYPAINT_OK && ok; i++) {
    t->mark_silent = true; /* an emphasis mark is no character of the text */
    r = draw_run(t, style, &a->runs[i], x, y, node, rgba, MARK_GLYPHS, NULL);
    t->mark_silent = false;
  }
  return r;
}

/**
 * One `text-overflow` mark, or a copy of a leader's string: its line of its own, begun at `pos` along the block's line and moved by `across`
 * over it, from its own baseline to the one it stands on.
 */
static GLAYPAINT_Result draw_overflow_mark(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, const GLAY_TextOverflowMark * m,
    bool vertical, double across, double tx, double ty, size_t node, unsigned parts, bool leader) {
  double rgba[4];
  bool ok;
  GLAYPAINT_Result r;
  if (!parts || !m->marked || !m->line || !m->line->run_count || !style) {
    return GLAYPAINT_OK;
  }
  if ((r = glaypaint__text_fill(t, style, rgba, &ok)) != GLAYPAINT_OK || !ok) {
    return r;
  }
  for (size_t i = 0; i < m->line->run_count; i++) {
    const GLAYINLINE_LineRun * run = &m->line->runs[i];
    const double dx = vertical ? across : m->pos, dy = vertical ? m->pos : across;
    if (!run->glyph_count) {
      continue;
    }
    t->mark_text = m->text;
    t->mark_length = m->length;
    /* A `text-overflow` mark stands for no characters, as a copy of a page has none of it (Chromium and Firefox); a leader's copies are
       generated content and carry theirs. */
    const bool silent = t->mark_silent;
    t->mark_silent = silent || !leader;
    r = draw_run(t, style, run, tx + dx, ty + dy, node, rgba, parts, NULL);
    t->mark_silent = silent;
    if (r != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__marks_letter(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, const GLAYINLINE_LineRun * run, double x, double y,
    size_t node) {
  double rgba[4];
  bool ok;
  GLAYPAINT_Result r;
  if (!style || !glaypaint__text_visible(t, style)) {
    return GLAYPAINT_OK;
  }
  if ((r = glaypaint__text_fill(t, style, rgba, &ok)) != GLAYPAINT_OK || !ok) {
    return r;
  }
  return draw_run(t, style, run, x, y, node, rgba, MARK_WHOLE, NULL);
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
  if (t->annotation) {
    /* The marks on an annotation's text are its track's own, over that text's bytes. */
    const GLAYINLINE_LineAnnotation * track = t->annotation->track;
    for (size_t i = 0; i < track->child_count; i++) {
      const GLAYINLINE_LineAnnotation * la = &track->children[i];
      GLAYPAINT_Result r;
      if (la->kind == GLAYINLINE_ANNOTATION_EMPHASIS && la->base_start >= run->run->start && la->base_start < run->run->end &&
          (r = draw_marks(t, (const GMARK_CSS_Computed_Style *)run->style, la, g->x, g->y, item->node)) != GLAYPAINT_OK) {
        return r;
      }
    }
    return GLAYPAINT_OK;
  }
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
    if ((r = draw_marks(t, (const GMARK_CSS_Computed_Style *)a.style, a.annotation, g->x, g->y, item->node)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__marks_line(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_LineText * line, double tx, double ty, size_t after) {
  GLAYPAINT_Result r;
  /* A mask is the shapes alone, whose order says nothing. */
  const bool ordered = !t->mask_on;
  bool vertical = false;
  const GMARK_CSS_Computed_Style * block = NULL;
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
    vertical = run.vertical;
    if (t->mask_on && run.box && !glaypaint__text_in_mask(t, run.box)) {
      continue;
    }
    if (run.kind == GLAY_TEXT_RUN_LEADER) {
      /* The copies of a leader's string stand along the line from `leader_pos`, one advance apart. */
      const GLAYINLINE_Line * ll = NULL;
      const char * ltext = NULL;
      size_t llen = 0;
      double across;
      GLAY_TextOverflowMark copy;
      style = run.style ? (const GMARK_CSS_Computed_Style *)run.style : block;
      if (!style || !run.run->leader_count || !glaypaint__text_visible(t, style) || !glay_text_leader(item->fragment, i, &ll, &ltext, &llen) || !ll ||
          !run.run->glyph_count || !ll->run_count || !(ll->extent > 0.0)) {
        continue;
      }
      const unsigned leader = parts_now(ordered ? run_before(item, line, run.run->start) : SIZE_MAX, after);
      if (!leader) {
        continue;
      }
      memset(&copy, 0, sizeof copy);
      copy.marked = true;
      /* On the baseline of the box it is in, which its run stands on. */
      across = (vertical ? run.run->glyphs[0].pen_x : run.run->glyphs[0].pen_y) - ll->baseline;
      copy.line = ll;
      copy.text = ltext;
      copy.length = llen;
      for (size_t k = 0; k < run.run->leader_count; k++) {
        copy.pos = run.run->leader_pos + (double)k * ll->extent;
        if ((r = draw_overflow_mark(t, style, &copy, vertical, across, tx, ty, item->node, leader, true)) != GLAYPAINT_OK) {
          return r;
        }
      }
      continue;
    }
    if (run.kind != GLAY_TEXT_RUN_HYPHEN && run.kind != GLAY_TEXT_RUN_TRUNCATION && run.kind != GLAY_TEXT_RUN_BLOCK_ELLIPSIS) {
      continue;
    }
    const unsigned parts = parts_now(ordered ? run_before(item, line, SIZE_MAX) : SIZE_MAX, after);
    if (!parts) {
      continue;
    }
    /* A hyphen is in the style of the text its hyphenation point is in; the others in the block's. */
    style = run.kind == GLAY_TEXT_RUN_HYPHEN && run.style ? (const GMARK_CSS_Computed_Style *)run.style : block;
    if (!style || !glaypaint__text_visible(t, style)) {
      continue;
    }
    if ((r = glaypaint__text_fill(t, style, rgba, &ok)) != GLAYPAINT_OK || !ok) {
      return r;
    }
    /* What `text-overflow` hides of it, as of the content's text. */
    bool * skip = NULL;
    if (line->text_overflow && (r = glaypaint__text_skip(t, item->fragment, run.index, run.run->glyph_count, &skip)) != GLAYPAINT_OK) {
      return r;
    }
    /* The block ellipsis is filled with the text of its line that is of its face, size and color, so that the two have no
       seam where they meet at a fraction of a pixel. */
    t->join_on = run.kind == GLAY_TEXT_RUN_BLOCK_ELLIPSIS && !t->mask_on;
    t->mark_text = line->text;
    t->mark_length = line->length;
    /* A hyphen stands for a soft hyphen; an ellipsis for nothing. */
    t->mark_silent = run.kind != GLAY_TEXT_RUN_HYPHEN;
    r = run.hidden ? GLAYPAINT_OK : draw_run(t, style, run.run, tx, ty, item->node, rgba, parts, skip);
    t->join_on = false;
    t->mark_silent = false;
    t->h.painter->allocator.free_fn(t->h.painter->allocator.ctx, skip);
    if (r != GLAYPAINT_OK) {
      return r;
    }
  }
  /* The marks of `text-overflow`, "styled and baseline-aligned according to the block": hidden where the block is, whatever its text
     says, and on the line's baseline, wherever its text stands. */
  if (line->text_overflow && (!block || glaypaint__text_visible(t, block))) {
    GLAY_TextOverflow ov;
    if (glay_text_overflow(item->fragment, &ov)) {
      const double low = ov.low.line ? line->line->baseline - ov.low.line->baseline : 0, high = ov.high.line ? line->line->baseline - ov.high.line->baseline : 0;
      /* The mark at the line's end follows its text: the low one where the block reads right to left. */
      const bool rtl = block && glaypaint__is_keyword(gmark_css_computed_root(block, t->p.direction), "rtl");
      const unsigned end = parts_now(ordered ? run_before(item, line, SIZE_MAX) : SIZE_MAX, after);
      const unsigned start = parts_now(SIZE_MAX, after);
      if ((r = draw_overflow_mark(t, block, &ov.low, vertical, low, tx, ty, item->node, rtl ? end : start, false)) != GLAYPAINT_OK ||
          (r = draw_overflow_mark(t, block, &ov.high, vertical, high, tx, ty, item->node, rtl ? start : end, false)) != GLAYPAINT_OK) {
        return r;
      }
    }
  }
  return GLAYPAINT_OK;
}
