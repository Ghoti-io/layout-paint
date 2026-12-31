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
 * The caller's tags (GLAYPAINT_Options::tag) on real pages: what a sink's walk of the list reads on each item, a repeated table
 * header and a running header told apart, the tags kept where the finished list is rewritten, and a painting with no tags as it
 * was.
 *
 *   tagcheck FONTS FONTS_DIR
 *
 * Run from the library's root. Exit 0: every check passed; 1: one did not.
 */

#ifndef _WIN32
#define _DEFAULT_SOURCE
#endif

#include "page.h"

static int g_failed;
#define CHECK(ok, ...) \
  do { \
    if (!(ok)) { \
      fprintf(stderr, "tagcheck: "); \
      fprintf(stderr, __VA_ARGS__); \
      fprintf(stderr, "\n"); \
      g_failed = 1; \
    } \
  } while (0)

/* A tag says what was asked: the element's number (its id is `nNUMBER`), the part, and the two flags. */
#define TAG(number, part) (((uint32_t)(number) << 8) | ((uint32_t)(part) << 4))
#define REPEATED 2u
#define PSEUDO 1u

static uint32_t tag_by_id(void * user, const GLAYPAINT_TagRequest * q) {
  GMARK_Tree_Attribute id;
  uint32_t number = 0;
  (void)user;
  if (q->element && gmark_tree_node_kind(q->element) == GMARK_TREE_KIND_ELEMENT &&
      gmark_tree_element_get_attribute(q->element, NULL, "id", &id) && id.value_length > 1 && id.value[0] == 'n') {
    for (size_t i = 1; i < id.value_length; i++) {
      number = number * 10 + (uint32_t)(id.value[i] - '0');
    }
  }
  return TAG(number, q->part) | (q->repeated ? REPEATED : 0) | (q->pseudo ? PSEUDO : 0);
}

static uint32_t tag_nothing(void * user, const GLAYPAINT_TagRequest * q) {
  (void)user;
  (void)q;
  return 0;
}

/* Text names its node, whose parent here is the element: 1 for the run that begins `one`, 2 for any other. */
static uint32_t tag_by_text(void * user, const GLAYPAINT_TagRequest * q) {
  size_t n = 0;
  (void)user;
  if (!q->text) {
    return 0;
  }
  CHECK(gmark_tree_node_kind(q->text) == GMARK_TREE_KIND_TEXT && gmark_tree_node_parent(q->text) == q->element,
      "a text node that is no child of the element");
  const char * data = gmark_tree_node_data(q->text, &n);
  return n >= 3 && memcmp(data, "one", 3) == 0 ? 1 : 2;
}

typedef struct Unit {
  int kind;
  uint32_t tag;
} Unit;

typedef struct Walked {
  Unit at[4096];
  size_t n;
  uint64_t hash;
} Walked;

static void walk_list(const GSHSCENE_List * list, Walked * out) {
  const size_t bytes = gshscene_expansion_bytes(list);
  void * memory = xrealloc(NULL, bytes ? bytes : 1);
  GSHSCENE_Expansion walk;
  const GSHSCENE_Item * item = NULL;
  const size_t * chain = NULL;
  size_t depth = 0;
  out->n = 0;
  if (gshscene_expansion_init(&walk, list, memory, bytes) != GSHSCENE_OK) {
    die("the walk of a list", NULL);
  }
  while (gshscene_expansion_next(&walk, &item, &chain, &depth)) {
    if (item->kind != GSHSCENE_ITEM_CLIP_POP && item->kind != GSHSCENE_ITEM_GROUP_POP && out->n < 4096) {
      out->at[out->n].kind = (int)item->kind;
      out->at[out->n++].tag = item->tag;
    }
  }
  free(memory);
}

static bool has(const Walked * w, GSHSCENE_Item_Kind kind, uint32_t tag) {
  for (size_t i = 0; i < w->n; i++) {
    if (w->at[i].kind == (int)kind && w->at[i].tag == tag) {
      return true;
    }
  }
  return false;
}

static void show(const char * what, const Walked * w) {
  fprintf(stderr, "%s:", what);
  for (size_t i = 0; i < w->n; i++) {
    fprintf(stderr, " %d:%u.%u.%u", w->at[i].kind, w->at[i].tag >> 8, (w->at[i].tag >> 4) & 15, w->at[i].tag & 15);
  }
  fprintf(stderr, "\n");
}

static GLAYPAINT_Painter * painter_with(Page * page, const char * fonts_dir, uint32_t (*tag)(void *, const GLAYPAINT_TagRequest *)) {
  GLAYPAINT_Options base = glaypaint_options_default();
  base.tag = tag;
  GLAYPAINT_Painter * painter = page_painter(page, &base, fonts_dir, NULL);
  if (!painter) {
    die("the painter", "it cannot be made");
  }
  return painter;
}

static void paint(GLAYPAINT_Painter * painter, Page * page, const GLAY_LayoutResult * result, GSHSCENE_Store * store, Walked * out) {
  GSHSCENE_List * list = NULL;
  GLAYPAINT_Report * report = NULL;
  GLAYPAINT_Error error;
  memset(&error, 0, sizeof error);
  if (glaypaint_paint(painter, page->context, result, &page->env, store, &list, &report, &error) != GLAYPAINT_OK) {
    die("the painter", error.message);
  }
  CHECK(glaypaint_report_refusal_count(report) == 0, "the painter refused part of a page: %s", glaypaint_report_refusal(report, 0)->property);
  walk_list(list, out);
  out->hash = gshscene_list_hash(list);
  glaypaint_report_destroy(report);
  gshscene_list_destroy(list);
}

static const char SCREEN[] =
    "<!doctype html><style>body { margin: 0; font: 20px/20px Ahem } ul { margin: 0 } p { margin: 0 }</style>"
    "<div id=n1 style='background: red; border: 2px solid blue'>one <span id=n2 style='background: green'>two</span></div>"
    "<p id=n3 style='opacity: .5; outline: 1px solid black'>faded</p>"
    "<div id=n4 style='overflow: hidden; width: 50px; height: 20px; border-radius: 5px'>"
    "<div id=n5 style='background: black; width: 100px; height: 40px'></div></div>"
    "<ul><li id=n6>item</li></ul>"
    "<svg width=0 height=0><filter id=f><feGaussianBlur stdDeviation=1 /></filter></svg>"
    "<div id=n7 style='filter: url(#f) opacity(.9); transform: skewX(10deg); background: olive; width: 40px; height: 20px'></div>"
    "<svg id=n8 width=20 height=20><rect width=10 height=10 fill=teal /></svg>"
    /* Past what the list's numbers hold: the finished list is written again without it. */
    "<div id=n9 style='position: absolute; left: 99999999999px; width: 10px; height: 10px; background: red'></div>";

static const char PRINTED[] =
    "<!doctype html><html id=n10><style>@page { font: 20px/20px Ahem; @top-center { content: 'head' } }"
    "body { margin: 0; font: 20px/20px Ahem } table { border-collapse: collapse } td, th { padding: 0 }</style>"
    "<table><thead><tr><th id=n11>H</th></tr></thead><tbody id=n12></tbody></table>";

static void check_screen(const char * fonts_dir) {
  static Walked tagged, none, plain;
  Page page;
  GSHSCENE_Store * store = NULL;
  char * html = xrealloc(NULL, sizeof SCREEN);
  memcpy(html, SCREEN, sizeof SCREEN);
  page_open(&page, html, sizeof SCREEN - 1, "tagcheck.html", 300, 300, 1.0, "none", false);
  if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK) {
    die("the scene store", NULL);
  }
  GLAYPAINT_Painter * painter = painter_with(&page, fonts_dir, NULL);
  paint(painter, &page, page.result, store, &plain);
  glaypaint_painter_destroy(painter);
  painter = painter_with(&page, fonts_dir, &tag_nothing);
  paint(painter, &page, page.result, store, &none);
  glaypaint_painter_destroy(painter);
  painter = painter_with(&page, fonts_dir, &tag_by_id);
  paint(painter, &page, page.result, store, &tagged);

  CHECK(plain.hash == none.hash && plain.n == none.n, "a callback that tags nothing changes the list");
  for (size_t i = 0; i < plain.n; i++) {
    CHECK(plain.at[i].tag == 0, "item %zu has a tag nobody gave", i);
  }
  CHECK(has(&tagged, GSHSCENE_ITEM_FILL, TAG(1, GLAYPAINT_TAG_DECORATION)), "a block's background");
  CHECK(has(&tagged, GSHSCENE_ITEM_FILL, TAG(1, GLAYPAINT_TAG_CONTENT)), "a block's text");
  CHECK(has(&tagged, GSHSCENE_ITEM_FILL, TAG(2, GLAYPAINT_TAG_DECORATION)), "an inline box's background");
  CHECK(has(&tagged, GSHSCENE_ITEM_GROUP_PUSH, TAG(3, GLAYPAINT_TAG_GROUP)), "a context's group");
  CHECK(has(&tagged, GSHSCENE_ITEM_FILL, TAG(3, GLAYPAINT_TAG_CONTENT)), "text in a group");
  CHECK(has(&tagged, GSHSCENE_ITEM_FILL, TAG(3, GLAYPAINT_TAG_DECORATION)), "an outline");
  CHECK(has(&tagged, GSHSCENE_ITEM_CLIP_PUSH, TAG(4, GLAYPAINT_TAG_GROUP)), "an overflow clip");
  CHECK(has(&tagged, GSHSCENE_ITEM_FILL, TAG(5, GLAYPAINT_TAG_DECORATION)), "what is inside a clip");
  CHECK(has(&tagged, GSHSCENE_ITEM_FILL, TAG(6, GLAYPAINT_TAG_CONTENT) | PSEUDO), "a list marker");
  CHECK(has(&tagged, GSHSCENE_ITEM_FILL, TAG(6, GLAYPAINT_TAG_CONTENT)), "a list item's text");
  /* A filter in the space of a transformed box works on a picture of its content, which is captured and instanced. */
  CHECK(has(&tagged, GSHSCENE_ITEM_INSTANCE, TAG(7, GLAYPAINT_TAG_GROUP)), "a filtered context's instance");
  CHECK(has(&tagged, GSHSCENE_ITEM_FILL, TAG(7, GLAYPAINT_TAG_DECORATION)), "what a filtered context holds");
  bool drawing = false;
  for (size_t i = 0; i < tagged.n; i++) {
    drawing = drawing || tagged.at[i].tag >> 8 == 8;
  }
  CHECK(drawing, "an inline SVG");
  if (g_failed) {
    show("screen", &tagged);
  }
  glaypaint_painter_destroy(painter);
  painter = painter_with(&page, fonts_dir, &tag_by_text);
  paint(painter, &page, page.result, store, &tagged);
  CHECK(has(&tagged, GSHSCENE_ITEM_FILL, 1) && has(&tagged, GSHSCENE_ITEM_FILL, 2), "runs of text are not told apart by their nodes");
  glaypaint_painter_destroy(painter);
  gshscene_store_destroy(store);
  page_close(&page);
}

static void check_printed(const char * fonts_dir) {
  static Walked first, second;
  static GLAY_Page pages[16];
  static const GLAY_LayoutResult * results[16];
  Page page;
  GSHSCENE_Store * store = NULL;
  GLAYPAINT_Error error;
  const size_t size = sizeof PRINTED + 4096;
  char * html = xrealloc(NULL, size); /* page_close() frees it */
  size_t length = (size_t)snprintf(html, size, "%s", PRINTED);
  char * rows = strstr(html, "</tbody>");
  length = (size_t)(rows - html);
  for (int i = 0; i < 12; i++) {
    length += (size_t)snprintf(html + length, size - length, "<tr><td>x</td></tr>");
  }
  length += (size_t)snprintf(html + length, size - length, "</tbody></table>");
  g_print = true;
  page_open(&page, html, length, "tagcheck.html", 200, 200, 1.0, "none", false);
  uint32_t count = 0;
  int passes = 0;
  bool more;
  do {
    GLAY_PageInput in;
    memset(&in, 0, sizeof in);
    in.size = sizeof in;
    in.number = count + 1;
    in.width = page.vw;
    in.height = page.vh;
    in.after = count ? pages[count - 1].next : NULL;
    memset(&pages[count], 0, sizeof pages[count]);
    pages[count].size = sizeof pages[count];
    if (count == 15 || glay_context_layout_page(page.context, &in, &page.env, &pages[count], &page.error) != GLAY_OK) {
      die("the pages do not lay out", page.error.message);
    }
    results[count] = pages[count].result;
    more = pages[count++].next != NULL;
    if (!more && !glay_context_pages_settled(page.context) && ++passes < 8) {
      while (count) {
        glay_page_release(&pages[--count]);
      }
      more = true;
    }
  } while (more);
  CHECK(count >= 2, "the table is on one page");
  if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK) {
    die("the scene store", NULL);
  }
  GLAYPAINT_Painter * painter = painter_with(&page, fonts_dir, &tag_by_id);
  memset(&error, 0, sizeof error);
  if (glaypaint_painter_set_pages(painter, page.context, results, count, &error) != GLAYPAINT_OK) {
    die("the painter", error.message);
  }
  if (count >= 2) {
    paint(painter, &page, pages[0].result, store, &first);
    paint(painter, &page, pages[1].result, store, &second);
    const uint32_t header = TAG(11, GLAYPAINT_TAG_CONTENT);
    CHECK(has(&first, GSHSCENE_ITEM_FILL, header) && !has(&first, GSHSCENE_ITEM_FILL, header | REPEATED), "a header where it is first");
    CHECK(has(&second, GSHSCENE_ITEM_FILL, header | REPEATED) && !has(&second, GSHSCENE_ITEM_FILL, header), "a header repeated");
    bool running = false;
    for (size_t i = 0; i < second.n; i++) {
      running = running || (second.at[i].kind == GSHSCENE_ITEM_FILL && (second.at[i].tag & PSEUDO) &&
                               ((second.at[i].tag >> 4) & 15) == GLAYPAINT_TAG_CONTENT);
    }
    CHECK(running, "a page margin box is not told apart from the document's text");
    if (g_failed) {
      show("page 1", &first);
      show("page 2", &second);
    }
  }
  glaypaint_painter_destroy(painter);
  gshscene_store_destroy(store);
  for (uint32_t i = 0; i < count; i++) {
    glay_page_release(&pages[i]);
  }
  page_close(&page);
  g_print = false;
}

int main(int argc, char ** argv) {
  if (argc != 3) {
    fprintf(stderr, "usage: tagcheck FONTS FONTS_DIR\n");
    return 2;
  }
  load_fonts(argv[1], argv[2]);
  check_screen(argv[2]);
  check_printed(argv[2]);
  unload_fonts();
  printf("tagcheck: %s\n", g_failed ? "FAILED" : "ok");
  return g_failed;
}
