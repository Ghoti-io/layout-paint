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
 * The pages of a printed document, which a painter paints one at a time.
 *
 * Each page is a layout of its own, but a box that pages divide is drawn as one box that was cut (CSS Fragmentation 3, 5.4): its far
 * border, its corners and the size of its images are found on other pages. So the caller names all the pages, and what is kept of
 * them is the index of the divided boxes over them all, and of each inline box how much of it is on the pages before.
 *
 * Or the caller lays the pages twice, and holds only those of the moment: the first time each is recorded and let go, the second time
 * each is given, compared with its record, painted with those it needs beside it, and taken back. What is kept then is layout's
 * ledger (GLAY_PageLedger), the same counts, and copies of the first and last fragments of the boxes.
 */

#include "internal.h"

#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/fragment_index.h>
#include <ghoti.io/layout/paint.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/** Lets a copy of a fragment go. */
static void drop(const GLAY_Fragment * fragment) {
  GLAY_Fragment * own;
  memcpy(&own, &fragment, sizeof own);
  glay_fragment_unref(own);
}

/** The pieces of a box on one page, or, with the page #ALL, on every page. */
typedef struct Entry {
  const void * of; ///< Of glaypaint__piece_key(), with `pseudo`; NULL for a free slot.
  GLAY_Pseudo pseudo;
  size_t page;
  size_t count; ///< The pieces before the first one on the page; for #ALL, all of them.
  size_t here;  ///< The pieces on the page.
  double extent; ///< The inline extents of those, in device pixels.
  const GLAY_Fragment * first, * last; ///< For #ALL: of its first piece and of its last.
  size_t first_line, last_line; ///< How many groups of first lines those are in: the first line's may be painted after the lines below it.
} Entry;

#define ALL SIZE_MAX

struct GLAYPAINT_Pages {
  GLAYPAINT_Allocator allocator;
  GLAY_FragmentIndex * index;   ///< Over all pages; NULL for a record, of which each painting makes its own.
  GLAY_PageLedger * ledger;     ///< Of a record; NULL where the pages were named together.
  GLAY_LayoutResult ** results; ///< Held. Of a record, NULL for a page that is not given.
  size_t count, result_cap;
  bool begun, open; ///< Of a record: the document's flow has begun, and goes on past the last page.
  bool closed;      ///< A page has been given: none is recorded any more.
  Entry * entries; ///< A hash table by box and page; half empty at the least.
  size_t entry_count, entry_cap;
};

static Entry * entry_at(Entry * entries, size_t cap, const void * of, GLAY_Pseudo pseudo, size_t page) {
  size_t h = (size_t)(((uint64_t)((uintptr_t)of >> 4) + ((uint64_t)pseudo << 40) + (uint64_t)page * UINT64_C(0x9e3779b97f4a7c15)) * UINT64_C(0xff51afd7ed558ccd) >> 20) & (cap - 1);
  while (entries[h].of && (entries[h].of != of || entries[h].pseudo != pseudo || entries[h].page != page)) {
    h = (h + 1) & (cap - 1);
  }
  return &entries[h];
}

/** The entry of a box on `page`, made where there is none; NULL without memory. No other entry's address outlives it. */
static Entry * entry_make(GLAYPAINT_Pages * p, const void * of, GLAY_Pseudo pseudo, size_t page) {
  const GLAYPAINT_Allocator * a = &p->allocator;
  Entry * e;
  if (p->entry_count >= p->entry_cap / 2) {
    const size_t cap = p->entry_cap ? p->entry_cap * 2 : 64;
    Entry * grown = cap > p->entry_cap ? (Entry *)a->calloc_fn(a->ctx, cap, sizeof *grown) : NULL;
    if (!grown) {
      return NULL;
    }
    for (size_t i = 0; i < p->entry_cap; i++) {
      if (p->entries[i].of) {
        *entry_at(grown, cap, p->entries[i].of, p->entries[i].pseudo, p->entries[i].page) = p->entries[i];
      }
    }
    a->free_fn(a->ctx, p->entries);
    p->entries = grown;
    p->entry_cap = cap;
  }
  e = entry_at(p->entries, p->entry_cap, of, pseudo, page);
  if (!e->of) {
    e->of = of;
    e->pseudo = pseudo;
    e->page = page;
    p->entry_count++;
  }
  return e;
}

/** What the page box of `result` holds of the document: the part of the initial containing block there. NULL for one that is no page. */
static const GLAY_Fragment * page_content(const GLAY_LayoutResult * result, bool * page) {
  const GLAY_Fragment * all = glay_layout_result_fragment(result);
  *page = all && glay_fragment_box(all) && glay_box_pseudo(glay_fragment_box(all)) == GLAY_PSEUDO_PAGE;
  /* (On a blank page the first child may be a margin box.) */
  const GLAY_Fragment * first = *page && glay_fragment_child_count(all) ? glay_fragment_child(all, 0) : NULL;
  return first && glay_fragment_box(first) && glay_box_pseudo(glay_fragment_box(first)) == GLAY_PSEUDO_NONE ? first : NULL;
}

bool glaypaint__is_page(const GLAY_LayoutResult * result) {
  bool page;
  (void)page_content(result, &page);
  return page;
}

bool glaypaint__page_alone(const GLAY_LayoutResult * result) {
  bool page;
  const GLAY_Fragment * f = page_content(result, &page);
  return !f || (glay_fragment_part(f) != GLAY_FRAGMENT_CONTINUED && !glay_fragment_break_token(f));
}

/** `*end`, the first or the last fragment of a box: of a record, which outlives the page, a copy that is its own. */
static bool set_end(const GLAYPAINT_Pages * p, const GLAY_Fragment ** end, const GLAY_Fragment * fragment) {
  if (!p->ledger) {
    *end = fragment;
    return true;
  }
  GLAY_Fragment * copy = glay_fragment_edge_copy(fragment);
  if (fragment && !copy) {
    return false;
  }
  drop(*end);
  *end = copy;
  return true;
}

/** Count the pieces of the boxes on page `at` of `p`, whose layout is `result`. */
static GLAYPAINT_Result count_pieces(const GLAYPAINT_Painter * painter, GLAYPAINT_Pages * p, GLAY_Context * context,
    const GLAY_LayoutResult * result, size_t at) {
  GLAY_PaintList * list = NULL;
  const GLAY_Result g = glay_context_paint_list(context, result, &list, NULL);
  GLAYPAINT_Result r = g == GLAY_OK ? GLAYPAINT_OK : g == GLAY_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : g == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INTERNAL;
  for (size_t i = 0, line = 0, n = r == GLAYPAINT_OK ? glay_paint_list_count(list) : 0; i < n; i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, i);
    const GMARK_CSS_Computed_Style * style = it->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL;
    const Entry * known;
    const void * of;
    GLAY_Pseudo pseudo;
    Entry * e;
    size_t before;
    double extent;
    line += it->first_line && it->kind == GLAY_PAINT_CONTEXT_BEGIN;
    line -= it->first_line && it->kind == GLAY_PAINT_CONTEXT_END;
    if (it->kind != GLAY_PAINT_DECORATIONS || !style || it->copy) { /* (a copy is on one page) */
      continue;
    }
    of = glaypaint__piece_key(painter, it->box, &pseudo);
    /* What is on the pages before is what was counted when the box is first met on this one. */
    known = p->entry_cap ? entry_at(p->entries, p->entry_cap, of, pseudo, ALL) : NULL;
    before = known && known->of ? known->count : 0;
    extent = known && known->of ? known->extent : 0;
    if (!p->entry_cap || !entry_at(p->entries, p->entry_cap, of, pseudo, at)->of) {
      if (!(e = entry_make(p, of, pseudo, at))) {
        r = GLAYPAINT_ERR_OOM;
        break;
      }
      e->count = before;
      e->extent = extent;
    }
    if (it->again) {
      /* One that is shown over again was counted on the page before, and those of a page are the last that were. */
      e = entry_at(p->entries, p->entry_cap, of, pseudo, at);
      e->count -= e->count > 0;
      e->extent -= glaypaint__piece_extent(it, style, NULL);
      continue;
    }
    entry_at(p->entries, p->entry_cap, of, pseudo, at)->here++;
    if (!(e = entry_make(p, of, pseudo, ALL))) {
      r = GLAYPAINT_ERR_OOM;
      break;
    }
    if (!e->first || line > e->first_line) {
      if (!set_end(p, &e->first, it->fragment)) {
        r = GLAYPAINT_ERR_OOM;
        break;
      }
      e->first_line = line;
    }
    if (!e->last || line <= e->last_line) {
      if (!set_end(p, &e->last, it->fragment)) {
        r = GLAYPAINT_ERR_OOM;
        break;
      }
      e->last_line = line;
    }
    e->count++;
    e->extent += glaypaint__piece_extent(it, style, NULL);
  }
  glay_paint_list_destroy(list);
  return r;
}

void glaypaint__pages_free(GLAYPAINT_Pages * pages) {
  if (pages) {
    const GLAYPAINT_Allocator a = pages->allocator;
    glay_fragment_index_destroy(pages->index);
    for (size_t i = 0; pages->ledger && i < pages->entry_cap; i++) {
      drop(pages->entries[i].first);
      drop(pages->entries[i].last);
    }
    glay_page_ledger_destroy(pages->ledger);
    for (size_t i = 0; pages->results && i < pages->count; i++) {
      glay_layout_result_unref(pages->results[i]);
    }
    a.free_fn(a.ctx, pages->results);
    a.free_fn(a.ctx, pages->entries);
    a.free_fn(a.ctx, pages);
  }
}

size_t glaypaint__pages_find(const GLAYPAINT_Pages * pages, const GLAY_LayoutResult * result) {
  for (size_t i = 0; pages && result && i < pages->count; i++) {
    if (pages->results[i] == result) {
      return i;
    }
  }
  return SIZE_MAX;
}

bool glaypaint__pages_recorded(const GLAYPAINT_Pages * pages) {
  return pages && pages->ledger;
}

const GLAY_FragmentIndex * glaypaint__pages_index(const GLAYPAINT_Pages * pages) {
  return pages->index;
}

GLAY_Result glaypaint__pages_index_make(const GLAYPAINT_Pages * pages, GLAY_FragmentIndex ** out, GLAY_Error * error) {
  return glay_fragment_index_create_recorded(&pages->allocator, pages->ledger, (const GLAY_LayoutResult * const *)pages->results, out, error);
}

void glaypaint__pages_pieces(const GLAYPAINT_Pages * pages, size_t page, const void * of, GLAY_Pseudo pseudo, size_t * seen, size_t * count,
    double * before, double * total, const GLAY_Fragment * ends[2]) {
  const Entry * here = pages->entry_cap ? entry_at(pages->entries, pages->entry_cap, of, pseudo, page) : NULL;
  const Entry * all = pages->entry_cap ? entry_at(pages->entries, pages->entry_cap, of, pseudo, ALL) : NULL;
  if (here && here->of && all->of) {
    *seen = here->count;
    *before = here->extent;
    *count = all->count;
    *total = all->extent;
    if (ends) {
      ends[0] = all->first;
      ends[1] = all->last;
    }
  }
}

GLAY_Result glaypaint__pages_list(const GLAYPAINT_Pages * pages, size_t page, const GLAY_Context * context, GLAY_PaintList ** out, GLAY_Error * error) {
  if (pages->ledger) {
    return glay_context_paint_list_recorded(context, pages->ledger, (const GLAY_LayoutResult * const *)pages->results, page, out, error);
  }
  return glay_context_paint_list_page(context, (const GLAY_LayoutResult * const *)pages->results, pages->count, page, out, error);
}

static GLAYPAINT_Result fail(GLAYPAINT_Error * error, GLAYPAINT_Result result, const char * field, const char * message) {
  if (error) {
    error->result = result;
    error->field = field;
    snprintf(error->message, sizeof error->message, "%s", message);
  }
  return result;
}

GLAYPAINT_Result glaypaint_painter_set_pages(GLAYPAINT_Painter * painter, GLAY_Context * context, const GLAY_LayoutResult * const * pages,
    size_t count, GLAYPAINT_Error * error) {
  GLAYPAINT_Pages * made;
  const GLAYPAINT_Allocator * a;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  bool begun = false, open = false;
  if (!painter) {
    return fail(error, GLAYPAINT_ERR_INVALID, "painter", "no painter");
  }
  if (!count) {
    glaypaint__pages_free(painter->pages);
    painter->pages = NULL;
    return GLAYPAINT_OK;
  }
  if (!context) {
    return fail(error, GLAYPAINT_ERR_INVALID, "context", "no layout context");
  }
  for (size_t i = 0; i < count; i++) {
    bool page = false;
    const GLAY_Fragment * f = pages && pages[i] ? page_content(pages[i], &page) : NULL;
    if (!page) {
      return fail(error, GLAYPAINT_ERR_INVALID, "pages", "not the layout of a page");
    }
    if (f) {
      const bool goes_on = glay_fragment_part(f) == GLAY_FRAGMENT_CONTINUED;
      if (goes_on != begun) {
        return fail(error, GLAYPAINT_ERR_INVALID, "pages", "the pages do not begin with the document's first");
      }
      begun = true;
      open = glay_fragment_break_token(f) != NULL;
    }
  }
  if (open) {
    return fail(error, GLAYPAINT_ERR_INVALID, "pages", "the pages do not end with the document's last");
  }
  a = &painter->allocator;
  if (count > SIZE_MAX / sizeof *made->results || !(made = (GLAYPAINT_Pages *)a->calloc_fn(a->ctx, 1, sizeof *made))) {
    return fail(error, GLAYPAINT_ERR_OOM, NULL, "out of memory");
  }
  made->allocator = *a;
  if (!(made->results = (GLAY_LayoutResult **)a->calloc_fn(a->ctx, count, sizeof *made->results)) ||
      glay_fragment_index_create_pages(a, pages, count, &made->index, NULL) != GLAY_OK) {
    r = GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; r == GLAYPAINT_OK && i < count; i++) {
    GLAY_LayoutResult * held;
    memcpy(&held, &pages[i], sizeof held); /* a reference is no change of the layout */
    made->results[made->count++] = glay_layout_result_ref(held);
  }
  for (size_t i = 0; r == GLAYPAINT_OK && i < count; i++) {
    r = count_pieces(painter, made, context, pages[i], i);
  }
  if (r != GLAYPAINT_OK) {
    glaypaint__pages_free(made);
    return fail(error, r, NULL, r == GLAYPAINT_ERR_OOM ? "out of memory" : r == GLAYPAINT_ERR_LIMIT ? "layout's paint list is past a limit" : "a page has no paint list");
  }
  glaypaint__pages_free(painter->pages);
  painter->pages = made;
  return GLAYPAINT_OK;
}

/* ---- a record, and the pages given against it ---- */

static GLAYPAINT_Result of_layout(GLAY_Result r) {
  return r == GLAY_OK ? GLAYPAINT_OK : r == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : r == GLAY_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_INVALID;
}

GLAYPAINT_Result glaypaint_painter_record_page(GLAYPAINT_Painter * painter, GLAY_Context * context, const GLAY_LayoutResult * result,
    GLAYPAINT_Error * error) {
  if (!painter) {
    return fail(error, GLAYPAINT_ERR_INVALID, "painter", "no painter");
  }
  if (!context) {
    return fail(error, GLAYPAINT_ERR_INVALID, "context", "no layout context");
  }
  bool page = false;
  const GLAY_Fragment * f = result ? page_content(result, &page) : NULL;
  if (!page) {
    return fail(error, GLAYPAINT_ERR_INVALID, "result", "not the layout of a page");
  }
  GLAYPAINT_Pages * p = painter->pages;
  if (p && p->ledger && p->closed) {
    return fail(error, GLAYPAINT_ERR_INVALID, "result", "a page of the record has been given: forget it before another is made");
  }
  const bool fresh = !p || !p->ledger;
  const GLAYPAINT_Allocator * a = &painter->allocator;
  if (fresh) {
    if (!(p = (GLAYPAINT_Pages *)a->calloc_fn(a->ctx, 1, sizeof *p))) {
      return fail(error, GLAYPAINT_ERR_OOM, NULL, "out of memory");
    }
    p->allocator = *a;
    if (glay_page_ledger_create(a, &p->ledger, NULL) != GLAY_OK) {
      a->free_fn(a->ctx, p);
      return fail(error, GLAYPAINT_ERR_OOM, NULL, "out of memory");
    }
  }
  const bool goes_on = f && glay_fragment_part(f) == GLAY_FRAGMENT_CONTINUED;
  if (f && goes_on != p->begun) {
    if (fresh) {
      glaypaint__pages_free(p);
    }
    return fail(error, GLAYPAINT_ERR_INVALID, "result", "the pages do not begin with the document's first and follow each other");
  }
  GLAYPAINT_Result r = GLAYPAINT_OK;
  if (p->count == p->result_cap) {
    const size_t cap = p->result_cap ? p->result_cap * 2 : 16;
    GLAY_LayoutResult ** grown = cap > p->result_cap && cap <= SIZE_MAX / sizeof *grown ? (GLAY_LayoutResult **)a->calloc_fn(a->ctx, cap, sizeof *grown) : NULL;
    if (!grown) {
      r = GLAYPAINT_ERR_OOM;
    }
    else {
      a->free_fn(a->ctx, p->results);
      p->results = grown;
      p->result_cap = cap;
    }
  }
  if (r == GLAYPAINT_OK) {
    r = of_layout(glay_page_ledger_add(p->ledger, result, NULL));
  }
  if (r == GLAYPAINT_OK) {
    r = count_pieces(painter, p, context, result, p->count);
  }
  if (r != GLAYPAINT_OK) {
    /* A record that lacks part of a page is no record. */
    if (!fresh) {
      painter->pages = NULL;
    }
    glaypaint__pages_free(p);
    return fail(error, r, NULL, r == GLAYPAINT_ERR_OOM ? "out of memory" : r == GLAYPAINT_ERR_LIMIT ? "layout's paint list is past a limit" : "a page has no paint list");
  }
  p->count++;
  if (f) {
    p->begun = true;
    p->open = glay_fragment_break_token(f) != NULL;
  }
  if (fresh) {
    glaypaint__pages_free(painter->pages);
    painter->pages = p;
  }
  return GLAYPAINT_OK;
}

size_t glaypaint_painter_recorded_pages(const GLAYPAINT_Painter * painter) {
  return painter && painter->pages && painter->pages->ledger ? painter->pages->count : 0;
}

bool glaypaint_painter_page_needs(const GLAYPAINT_Painter * painter, size_t index, size_t other) {
  return painter && painter->pages && painter->pages->ledger && glay_page_ledger_needs(painter->pages->ledger, index, other);
}

/** Keep of the counts only those of boxes that are on more than one page: of the others, the page that is painted says all there is. */
static bool drop_single(GLAYPAINT_Pages * p) {
  const GLAYPAINT_Allocator * a = &p->allocator;
  size_t kept = 0, cap = 64;
  for (size_t i = 0; i < p->entry_cap; i++) {
    const Entry * e = &p->entries[i];
    if (e->of && e->page != ALL) {
      kept += entry_at(p->entries, p->entry_cap, e->of, e->pseudo, ALL)->count != e->here;
    }
  }
  while (cap < kept * 4) {
    cap *= 2;
  }
  Entry * small = (Entry *)a->calloc_fn(a->ctx, cap, sizeof *small);
  if (!small) {
    return false;
  }
  size_t made = 0;
  for (size_t i = 0; i < p->entry_cap; i++) {
    const Entry * e = &p->entries[i];
    if (!e->of || e->page == ALL) {
      continue;
    }
    Entry * all = entry_at(p->entries, p->entry_cap, e->of, e->pseudo, ALL);
    if (all->of && all->count != e->here) {
      Entry * to = entry_at(small, cap, e->of, e->pseudo, ALL);
      made += !to->of;
      *to = *all;
      *entry_at(small, cap, e->of, e->pseudo, e->page) = *e;
      made++;
    }
  }
  for (size_t i = 0; i < p->entry_cap; i++) {
    Entry * e = &p->entries[i];
    if (e->of && e->page == ALL && !entry_at(small, cap, e->of, e->pseudo, ALL)->of) {
      drop(e->first);
      drop(e->last);
    }
  }
  a->free_fn(a->ctx, p->entries);
  p->entries = small;
  p->entry_cap = cap;
  p->entry_count = made;
  return true;
}

/** Whether page `at` shows of the divided boxes what was recorded of it: the same boxes, with the same pieces. */
static GLAYPAINT_Result same_pieces(const GLAYPAINT_Painter * painter, GLAYPAINT_Pages * p, GLAY_Context * context,
    const GLAY_LayoutResult * result, size_t at) {
  GLAYPAINT_Pages now;
  memset(&now, 0, sizeof now);
  now.allocator = p->allocator;
  GLAYPAINT_Result r = count_pieces(painter, &now, context, result, at);
  for (size_t i = 0; r == GLAYPAINT_OK && i < p->entry_cap; i++) {
    const Entry * e = &p->entries[i];
    if (e->of && e->page == at) {
      const Entry * found = now.entry_cap ? entry_at(now.entries, now.entry_cap, e->of, e->pseudo, at) : NULL;
      if (!found || !found->of || found->here != e->here) {
        r = GLAYPAINT_ERR_INVALID;
      }
    }
  }
  p->allocator.free_fn(p->allocator.ctx, now.entries);
  return r;
}

GLAYPAINT_Result glaypaint_painter_give_page(GLAYPAINT_Painter * painter, GLAY_Context * context, size_t index,
    const GLAY_LayoutResult * result, GLAYPAINT_Error * error) {
  GLAY_LayoutResult * held;
  if (!painter) {
    return fail(error, GLAYPAINT_ERR_INVALID, "painter", "no painter");
  }
  GLAYPAINT_Pages * p = painter->pages;
  if (!p || !p->ledger) {
    return fail(error, GLAYPAINT_ERR_INVALID, "painter", "no page has been recorded");
  }
  if (index >= p->count) {
    return fail(error, GLAYPAINT_ERR_INVALID, "index", "a page the record does not have");
  }
  if (!result) {
    glay_layout_result_unref(p->results[index]);
    p->results[index] = NULL;
    return GLAYPAINT_OK;
  }
  if (!context) {
    return fail(error, GLAYPAINT_ERR_INVALID, "context", "no layout context");
  }
  if (p->open) {
    return fail(error, GLAYPAINT_ERR_INVALID, "pages", "the pages do not end with the document's last");
  }
  if (!p->closed) {
    if (!drop_single(p)) {
      return fail(error, GLAYPAINT_ERR_OOM, NULL, "out of memory");
    }
    p->closed = true;
  }
  GLAYPAINT_Result r = of_layout(glay_page_ledger_check(p->ledger, index, result, NULL));
  if (r == GLAYPAINT_OK) {
    r = same_pieces(painter, p, context, result, index);
  }
  if (r != GLAYPAINT_OK) {
    char message[64];
    snprintf(message, sizeof message, "page %zu is not as the first pass laid it out", index + 1);
    return fail(error, r, r == GLAYPAINT_ERR_INVALID ? "result" : NULL,
        r == GLAYPAINT_ERR_INVALID ? message : r == GLAYPAINT_ERR_OOM ? "out of memory" : "the page could not be compared with its record");
  }
  memcpy(&held, &result, sizeof held); /* a reference is no change of the layout */
  glay_layout_result_ref(held);
  glay_layout_result_unref(p->results[index]);
  p->results[index] = held;
  return GLAYPAINT_OK;
}

size_t glaypaint__pages_missing(const GLAYPAINT_Pages * pages, size_t page) {
  for (size_t i = 0; i < pages->count; i++) {
    if (!pages->results[i] && glay_page_ledger_needs(pages->ledger, page, i)) {
      return i;
    }
  }
  return SIZE_MAX;
}
