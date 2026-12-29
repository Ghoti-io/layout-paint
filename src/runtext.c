/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout Paint.
 *
 * Ghoti.io Layout Paint is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3 as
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

#include "runtext.h"


#include <stdlib.h>
#include <string.h>

static void * take(GLAYPAINT_Text * t, size_t n, size_t size) {
  return t->h.painter->allocator.calloc_fn(t->h.painter->allocator.ctx, n, size);
}

static void give(GLAYPAINT_Text * t, void * p) {
  t->h.painter->allocator.free_fn(t->h.painter->allocator.ctx, p);
}

static int by_offset(const void * a, const void * b) {
  const size_t x = *(const size_t *)a, y = *(const size_t *)b;
  return x < y ? -1 : x > y;
}

/** A character that white-space processing collapses (CSS Text 3, 4.1). */
static bool collapsible(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/** A character a segment break looks past: the soft hyphen, the joiners and marks of direction, the variation selectors. */
static bool passed_over(uint32_t cp) {
  return cp == 0x00AD || (cp >= 0x200C && cp <= 0x200F) || (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2060 && cp <= 0x2069) ||
      (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0xFEFF || (cp >= 0xE0100 && cp <= 0xE01EF);
}

/** The character of `text` (UTF-8) that ends at `at` (`back`) or begins there, past those passed_over(); 0 for none. */
static uint32_t beside(const char * text, size_t length, size_t at, bool back) {
  while (back ? at > 0 : at < length) {
    size_t from = at, next;
    uint32_t cp;
    while (back && from && ((unsigned char)text[--from] & 0xC0) == 0x80) {
    }
    cp = (unsigned char)text[from];
    if (cp >= 0x80) {
      cp &= cp >= 0xF0 ? 0x07u : cp >= 0xE0 ? 0x0Fu : 0x1Fu;
    }
    for (next = from + 1; next < length && ((unsigned char)text[next] & 0xC0) == 0x80; next++) {
      cp = cp << 6 | ((unsigned char)text[next] & 0x3Fu);
    }
    if (!passed_over(cp)) {
      return cp;
    }
    at = back ? from : next;
  }
  return 0;
}

/**
 * The characters of `p`, a cluster of white space where it collapses: the content as it is read and copied has one space of each
 * sequence, or one line break where breaks are preserved, and none before the first other character of the text (CSS Text 3, 4.1).
 */
static void collapse(const TextGlyphs * g, bool breaks, TextPiece * p) {
  const size_t at = p->offset - g->chars_base;
  const size_t length = g->chars_total ? g->chars_total : g->chars_length;
  size_t from = at, to = at + p->length;
  bool broken, removed = false;
  /* The whole sequence of white space the cluster is part of. */
  while (from && collapsible(g->chars[from - 1])) {
    from--;
  }
  while (to < length && collapsible(g->chars[to])) {
    to++;
  }
  broken = breaks && memchr(g->chars + from, '\n', to - from);
  if (!breaks && memchr(g->chars + from, '\n', to - from) && from && to < length) {
    /* CSS Text 3, 4.1.3: a segment break is removed, and leaves no space, between two characters of wide scripts that write none and
       beside a zero width space. The rule of a content language is not asked: browsers copy a space there. */
    const uint32_t before = beside(g->chars, length, from, true), after = beside(g->chars, length, to, false);
    removed = before && after && glayinline_segment_break_removed(before, after, GLAYINLINE_CONTENT_LANGUAGE_UNSPECIFIED);
  }
  if (breaks && memchr(p->bytes, '\n', p->length)) {
    /* The spaces about a preserved break are removed, and the break stays. */
    p->bytes = "\n";
  }
  else if (broken || removed || !from || from < at) {
    p->bytes = "";
    p->length = 0;
    return;
  }
  else {
    p->bytes = " ";
  }
  p->length = 1;
}

GLAYPAINT_Result glaypaint__runtext_pieces(GLAYPAINT_Text * t, const TextGlyphs * g, TextPiece * out) {
  size_t * starts = NULL;
  const GMARK_CSS_Value * space = g->paint_style ? gmark_css_computed_root(g->paint_style, t->p.white_space_collapse) : NULL;
  const bool breaks = space && glaypaint__is_keyword(space, "preserve-breaks");
  const bool collapses = breaks || !space || glaypaint__is_keyword(space, "collapse");
  const size_t end = g->chars_base + g->chars_length;
  if (g->hyphen) {
    /* A hyphen that layout added: a soft hyphen, whether the source had one there or not (ISO 32000-1, 14.8.2.2.3), and no change
       to the content (CSS Text 3, hyphenation). */
    for (size_t i = 0; i < g->count; i++) {
      out[i] = (TextPiece){"\xC2\xAD", 0, 2, !i};
    }
    return GLAYPAINT_OK;
  }
  if (g->silent || !g->chars) {
    for (size_t i = 0; i < g->count; i++) {
      /* No offset of its own, so that in a run joined with a line's text these glyphs go with the cluster before them. */
      out[i] = g->silent ? (TextPiece){"", SIZE_MAX, 0, false} : (TextPiece){NULL, 0, 0, true};
    }
    return GLAYPAINT_OK;
  }
  if (!(starts = take(t, g->count, sizeof *starts))) {
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; i < g->count; i++) {
    starts[i] = g->glyphs[i].cluster;
  }
  qsort(starts, g->count, sizeof *starts, by_offset);
  for (size_t i = 0; i < g->count; i++) {
    const size_t at = g->glyphs[i].cluster;
    size_t lo = 0, hi = g->count, next, from, to;
    while (lo < hi) { /* the first cluster after this one */
      const size_t mid = lo + (hi - lo) / 2;
      if (starts[mid] > at) {
        hi = mid;
      }
      else {
        lo = mid + 1;
      }
    }
    next = lo < g->count && starts[lo] < end ? starts[lo] : end;
    from = at < g->chars_base ? g->chars_base : at;
    to = next < from ? from : next;
    out[i].offset = at;
    out[i].length = from < end ? (uint32_t)(to - from) : 0;
    out[i].bytes = out[i].length ? g->chars + (from - g->chars_base) : "";
    out[i].owner = !i || g->glyphs[i - 1].cluster != at;
    if (collapses && out[i].length) {
      size_t k = 0;
      while (k < out[i].length && collapsible(out[i].bytes[k])) {
        k++;
      }
      if (k == out[i].length) {
        collapse(g, breaks, &out[i]);
      }
    }
  }
  give(t, starts);
  return GLAYPAINT_OK;
}

/** A glyph that carries its cluster's characters, and where they begin in the text built. */
typedef struct Owner {
  size_t offset;
  size_t glyph;
  uint32_t start;
} Owner;

static int by_cluster(const void * a, const void * b) {
  const Owner * x = a, * y = b;
  if (x->offset != y->offset) {
    return x->offset < y->offset ? -1 : 1;
  }
  return x->glyph < y->glyph ? -1 : x->glyph > y->glyph;
}

/** The text of `n` glyphs in logical order; `*out` stays NULL where a glyph's characters are not known. */
static GLAYPAINT_Result build(GLAYPAINT_Text * t, const TextPiece * pieces, size_t n, const GSHSCENE_Resource ** out) {
  Owner * owners = take(t, n, sizeof *owners);
  uint32_t * clusters = take(t, n, sizeof *clusters);
  char * text = NULL;
  size_t count = 0, total = 0, last = 0;
  GLAYPAINT_Result r = owners && clusters ? GLAYPAINT_OK : GLAYPAINT_ERR_OOM;
  bool known = true;
  for (size_t i = 0; r == GLAYPAINT_OK && i < n; i++) {
    known = known && pieces[i].bytes;
    if (pieces[i].owner) {
      owners[count].offset = pieces[i].offset;
      owners[count].glyph = i;
      count++;
      if (pieces[i].length > UINT32_MAX - total) {
        r = GLAYPAINT_ERR_LIMIT;
      }
      total += pieces[i].length;
    }
  }
  if (r == GLAYPAINT_OK && known && !(text = take(t, total + 1, 1))) {
    r = GLAYPAINT_ERR_OOM;
  }
  if (r == GLAYPAINT_OK && known) {
    size_t at = 0;
    qsort(owners, count, sizeof *owners, by_cluster);
    for (size_t k = 0; k < count; k++) {
      const TextPiece * p = &pieces[owners[k].glyph];
      if (p->length) {
        memcpy(text + at, p->bytes, p->length);
        last = at;
        at += p->length;
      }
      owners[k].start = (uint32_t)(at - p->length);
    }
    /* A cluster of no characters at the end has no offset of its own: it joins the one before. */
    for (size_t k = 0; k < count; k++) {
      if (total && owners[k].start >= total) {
        owners[k].start = (uint32_t)last;
      }
    }
    /* A glyph whose cluster another run of glyphs carries joins its neighbor's. */
    for (size_t i = 0; i < n; i++) {
      size_t lo = 0, hi = count;
      while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (owners[mid].offset < pieces[i].offset) {
          lo = mid + 1;
        }
        else {
          hi = mid;
        }
      }
      clusters[i] = lo < count && owners[lo].offset == pieces[i].offset ? owners[lo].start : i ? clusters[i - 1] : 0;
    }
    if (total) {
      /* Some glyph begins the text: the first owner of characters does. */
      const GSHSCENE_Run_Text desc = {text, total, clusters, n};
      const GSHSCENE_Result s = gshscene_store_intern_run_text(t->h.store, &desc, out);
      r = s == GSHSCENE_OK || s == GSHSCENE_ERR_INVALID ? GLAYPAINT_OK : s == GSHSCENE_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_OOM;
    }
    else {
      const GSHSCENE_Run_Text desc = {text, 0, memset(clusters, 0, n * sizeof *clusters), n};
      const GSHSCENE_Result s = gshscene_store_intern_run_text(t->h.store, &desc, out);
      r = s == GSHSCENE_OK ? GLAYPAINT_OK : s == GSHSCENE_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_OOM;
    }
  }
  give(t, text);
  give(t, clusters);
  give(t, owners);
  return r;
}

GLAYPAINT_Result glaypaint__runtext_label(GLAYPAINT_Text * t, const GSHSCENE_List * list, size_t from, const GSHSCENE_Resource * run,
    const TextPiece * pieces, size_t n, bool silent) {
  const GSHSCENE_Resource * text = NULL, * none = NULL;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  bool built = false;
  const size_t end = t->h.list ? gshscene_list_count(t->h.list) : 0;
  /* A draw that moved to another list is looked for from its start: items already given a text are passed over. */
  for (size_t i = t->h.list == list ? from : 0; r == GLAYPAINT_OK && i < end; i++) {
    const GSHSCENE_Item * item = NULL;
    const GSHSCENE_Resource * give_it;
    if (gshscene_list_item(t->h.list, i, &item) != GSHSCENE_OK || item->resource != run || item->text) {
      continue;
    }
    if (!built) {
      built = true;
      if (!silent && (r = build(t, pieces, n, &text)) != GLAYPAINT_OK) {
        break;
      }
      if (!silent && !text) {
        break; /* not known */
      }
    }
    if (text) {
      give_it = text;
    }
    else {
      uint32_t * zero = NULL;
      if (!none) {
        GSHSCENE_Result s;
        if (!(zero = take(t, n, sizeof *zero))) {
          r = GLAYPAINT_ERR_OOM;
          break;
        }
        const GSHSCENE_Run_Text desc = {"", 0, zero, n};
        s = gshscene_store_intern_run_text(t->h.store, &desc, &none);
        give(t, zero);
        if (s != GSHSCENE_OK) {
          r = s == GSHSCENE_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_OOM;
          break;
        }
      }
      give_it = none;
    }
    if (gshscene_list_set_text(t->h.list, i, give_it) != GSHSCENE_OK) {
      r = GLAYPAINT_ERR_INTERNAL;
      break;
    }
    if (text) { /* the characters are given once */
      gshscene_resource_release(text);
      text = NULL;
      silent = true;
    }
  }
  gshscene_resource_release(text);
  gshscene_resource_release(none);
  return r;
}
