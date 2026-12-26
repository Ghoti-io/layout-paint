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
 * Random edits of one real page: after each, the layout that keeps what the edit does not reach is compared with a
 * fresh one of the same document.
 *
 *   editcheck FONTS FONTS_DIR PAGE SEED STEPS
 *
 * Run from the library's root, one process to a page. Exit 0: every layout was equal, or the page is one layout refuses
 * (said on standard output); 1: one differed, or the edited document failed to lay out one way and not the other.
 */

#ifndef _WIN32
#define _DEFAULT_SOURCE
#endif

#define PAGE_RESTYLES
#include "page.h"

#include <stdarg.h>
#include <stdint.h>

static uint64_t g_seed;

static size_t roll(size_t n) {
  g_seed = g_seed * 6364136223846793005u + 1442695040888963407u;
  return n ? (size_t)(g_seed >> 33) % n : 0;
}

/* ---- what a layout made ---- */

typedef struct Text {
  char * s;
  size_t n, cap;
} Text;

static void say(Text * t, const char * format, ...) __attribute__((format(printf, 2, 3)));
static void say(Text * t, const char * format, ...) {
  va_list ap;
  for (;;) {
    va_start(ap, format);
    int w = vsnprintf(t->s ? t->s + t->n : NULL, t->s ? t->cap - t->n : 0, format, ap);
    va_end(ap);
    if (t->s && (size_t)w < t->cap - t->n) {
      t->n += (size_t)w;
      return;
    }
    t->cap = t->cap * 2 + (size_t)w + 1024;
    t->s = xrealloc(t->s, t->cap);
  }
}

static void say_box(Text * t, const GLAY_Box * b) {
  const GMARK_Tree_Node * n = b ? glay_box_node(b) : NULL;
  if (!b) {
    say(t, "none");
    return;
  }
  say(t, "%p/%d/%d", (const void *)n, (int)glay_box_pseudo(b), (int)glay_box_anonymous(b));
  if (n && gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT) {
    say(t, "<%s>", gmark_tree_element_local_name(n));
  }
}

#define RAW(u) ((long long)glay_unit_to_raw(u))

static GLAY_Result describe(GLAY_Context * context, const GLAY_LayoutResult * result, Text * out, GLAY_Error * error) {
  const GLAY_Fragment ** todo = NULL;
  size_t n = 0, cap = 0;
  GLAY_PaintList * list = NULL;
  GLAY_Result r;
  todo = xrealloc(todo, sizeof *todo * (cap = 64));
  todo[n++] = glay_layout_result_fragment(result);
  while (n) {
    const GLAY_Fragment * f = todo[--n];
    const GLAY_LogicalSize s = glay_fragment_size(f);
    const GLAY_LogicalRect v = glay_fragment_overflow(f);
    const size_t kids = glay_fragment_child_count(f);
    say(out, "fragment ");
    say_box(out, glay_fragment_box(f));
    say(out, " %lld %lld %lld %lld %lld %lld:", RAW(s.inline_size), RAW(s.block_size), RAW(v.offset.inline_offset),
        RAW(v.offset.block_offset), RAW(v.size.inline_size), RAW(v.size.block_size));
    for (size_t i = 0; i < kids; i++) {
      const GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
      say(out, " %lld,%lld", RAW(o.inline_offset), RAW(o.block_offset));
    }
    say(out, "\n");
    if (n + kids > cap) {
      todo = xrealloc(todo, sizeof *todo * (cap = (n + kids) * 2));
    }
    for (size_t i = kids; i-- > 0;) {
      todo[n++] = glay_fragment_child(f, i);
    }
  }
  free(todo);
  if ((r = glay_context_paint_list(context, result, &list, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < glay_paint_list_count(list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, i);
    say(out, "paint %d %d ", (int)it->kind, (int)it->phase);
    say_box(out, it->box);
    say(out, " %lld %lld %lld %lld\n", RAW(it->rect.x), RAW(it->rect.y), RAW(it->rect.width), RAW(it->rect.height));
  }
  glay_paint_list_destroy(list);
  return GLAY_OK;
}

/* ---- the edits ---- */

typedef struct Nodes {
  GMARK_Tree_Node ** at;
  size_t n, cap;
} Nodes;

static void nodes_put(Nodes * l, GMARK_Tree_Node * n) {
  if (l->n == l->cap) {
    l->at = xrealloc(l->at, sizeof *l->at * (l->cap = l->cap * 2 + 64));
  }
  l->at[l->n++] = n;
}

static bool is_element(const GMARK_Tree_Node * n) {
  return n && gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT;
}

/* The elements from the body down and the text in them, none in a `style`, a `script`, an `svg` or a `math`. */
static void gather(GMARK_Tree_Node * n, Nodes * elements, Nodes * texts) {
  if (gmark_tree_node_kind(n) == GMARK_TREE_KIND_TEXT) {
    nodes_put(texts, n);
    return;
  }
  if (!is_element(n)) {
    return;
  }
  const char * name = gmark_tree_element_local_name(n);
  if (!strcmp(name, "style") || !strcmp(name, "script") || !strcmp(name, "svg") || !strcmp(name, "math") ||
      !strcmp(name, "template") || !strcmp(name, "link")) {
    return;
  }
  nodes_put(elements, n);
  for (GMARK_Tree_Node * k = gmark_tree_node_first_child(n); k; k = gmark_tree_node_next_sibling(k)) {
    gather(k, elements, texts);
  }
}

static GMARK_Tree_Node * element_from(GMARK_Tree_Node * n, bool back) {
  while (n && !is_element(n)) {
    n = back ? gmark_tree_node_previous_sibling(n) : gmark_tree_node_next_sibling(n);
  }
  return n;
}

typedef struct Told {
  GLAY_Change * at;
  size_t n, cap;
} Told;

static void told(Told * t, GMARK_Tree_Node * node, uint32_t why) {
  if (t->n == t->cap) {
    t->at = xrealloc(t->at, sizeof *t->at * (t->cap = t->cap * 2 + 16));
  }
  t->at[t->n].node = node;
  t->at[t->n++].reasons = why;
}

static void restyled(void * user, GMARK_CSS_Element_Handle element) {
  told((Told *)user, (GMARK_Tree_Node *)element, GLAY_CHANGE_STYLE);
}

static const char * const STYLES[] = {"", "width:40px", "float:left;width:30px", "float:right", "position:absolute",
    "position:relative;left:3px", "display:inline-block", "display:inline", "display:block", "display:none",
    "display:list-item", "margin:5px 0", "padding:2px", "font-size:20px", "color:red"};
static const char * const TEXTS[] = {"X", "XX XXX X", " ", "", "a longer run of words that wraps in a narrow box", "one two"};
static const char * const KINDS[] = {"text", "new text", "copy", "removal", "style"};

/* One edit of the page, made and told. The name of its kind, or NULL where there is nothing to make it of. */
static const char * edit(Page * pg, GMARK_Tree_Node * body, Told * t) {
  Nodes elements = {0}, texts = {0};
  GMARK_CSS_Edit e = {0};
  const GMARK_CSS_Rule_Index * index = NULL;
  const size_t kind = roll(5);
  bool all = false, ok = false;
  gather(body, &elements, &texts);
  GMARK_Tree_Node * at = elements.n ? elements.at[roll(elements.n)] : NULL;
  if (kind == 0 && texts.n) {
    GMARK_Tree_Node * text = texts.at[roll(texts.n)];
    const char * s = TEXTS[roll(sizeof TEXTS / sizeof *TEXTS)];
    e.kind = GMARK_CSS_EDIT_TEXT;
    e.element = gmark_tree_node_parent(text);
    ok = gmark_tree_node_set_data(text, s, strlen(s)) == GMARK_TREE_OK;
    told(t, text, GLAY_CHANGE_TEXT);
  }
  else if ((kind == 1 || kind == 2) && at) {
    GMARK_Tree_Node * child = NULL, * before = NULL;
    size_t kids = 0;
    for (GMARK_Tree_Node * k = gmark_tree_node_first_child(at); k; k = gmark_tree_node_next_sibling(k)) {
      kids++;
    }
    before = gmark_tree_node_first_child(at);
    for (size_t i = roll(kids + 1); i && before; i--) {
      before = gmark_tree_node_next_sibling(before);
    }
    if (kind == 1) {
      const char * s = TEXTS[roll(sizeof TEXTS / sizeof *TEXTS)];
      ok = gmark_tree_create_text(pg->markup, s, strlen(s), &child) == GMARK_TREE_OK;
    }
    else if (elements.n > 1) {
      /* A copy of an element of the page that is small, and not of the body itself. */
      Nodes inside = {0}, words = {0};
      GMARK_Tree_Node * from = elements.at[1 + roll(elements.n - 1)];
      gather(from, &inside, &words);
      ok = inside.n + words.n <= 20 && gmark_tree_clone(pg->markup, from, true, &child) == GMARK_TREE_OK;
      free(inside.at);
      free(words.at);
    }
    ok = ok && gmark_tree_insert_before(at, child, before) == GMARK_TREE_OK;
    if (ok) {
      e.kind = GMARK_CSS_EDIT_CHILDREN;
      e.element = at;
      e.previous = element_from(gmark_tree_node_previous_sibling(child), true);
      e.next = element_from(gmark_tree_node_next_sibling(child), false);
      told(t, at, GLAY_CHANGE_CHILDREN);
    }
  }
  else if (kind == 3 && elements.n + texts.n > 1) {
    size_t which = roll(elements.n + texts.n - 1) + 1; /* (not the body) */
    GMARK_Tree_Node * gone = which < elements.n ? elements.at[which] : texts.at[which - elements.n];
    GMARK_Tree_Node * from = gmark_tree_node_parent(gone);
    e.previous = element_from(gmark_tree_node_previous_sibling(gone), true);
    e.next = element_from(gmark_tree_node_next_sibling(gone), false);
    ok = gmark_tree_remove(gone) == GMARK_TREE_OK;
    e.kind = GMARK_CSS_EDIT_CHILDREN;
    e.element = from;
    told(t, from, GLAY_CHANGE_CHILDREN);
  }
  else if (kind == 4 && at) {
    const char * s = STYLES[roll(sizeof STYLES / sizeof *STYLES)];
    e.kind = GMARK_CSS_EDIT_ATTRIBUTE;
    e.element = at;
    e.name.data = "style";
    e.name.length = 5;
    ok = gmark_tree_element_set_attribute(at, NULL, NULL, "style", s, strlen(s)) == GMARK_TREE_OK;
  }
  free(elements.at);
  free(texts.at);
  if (!ok) {
    return NULL;
  }
  if (gmark_cssom_markup_sync(pg->binding, NULL) != GMARK_CSS_OK || gmark_cssom_document_index(pg->doc, &index) != GMARK_CSS_OK ||
      gmark_css_rule_index_restyles(index, &pg->elements, &e, restyled, t, &all) != GMARK_CSS_OK) {
    die("the edit", KINDS[kind]);
  }
  if (all) {
    GMARK_Tree_Node * root = body;
    while (is_element(gmark_tree_node_parent(root))) {
      root = gmark_tree_node_parent(root);
    }
    told(t, root, GLAY_CHANGE_STYLE);
  }
  return KINDS[kind];
}

/* The body, or the frameset that stands in its place. */
static GMARK_Tree_Node * body_of(GMARK_Tree_Document * markup) {
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = next_in_document(n)) {
    if (is_element(n) && (!strcmp(gmark_tree_element_local_name(n), "body") || !strcmp(gmark_tree_element_local_name(n), "frameset"))) {
      return n;
    }
  }
  return NULL;
}

int main(int argc, char ** argv) {
  Page pg;
  size_t length = 0;
  if (argc != 6) {
    fprintf(stderr, "usage: editcheck FONTS FONTS_DIR PAGE SEED STEPS\n");
    return 2;
  }
  load_fonts(argv[1], argv[2]);
  /* Most cases name no font, having no text; the edits put some in. */
  g_default_family = "Ahem";
  g_seed = strtoull(argv[4], NULL, 10);
  for (const char * p = argv[3]; *p; p++) {
    roll(1);
    g_seed += (unsigned char)*p;
  }
  char * html = read_file(argv[3], &length);
  g_die_armed = true;
  g_die_quiet = true;
  if (setjmp(g_die)) {
    printf("skipped: %s: the page does not open\n", argv[3]);
    return 0;
  }
  page_open(&pg, html, length, argv[3], 400, 300, 1.0, "none", false);
  g_die_armed = false;
  g_die_quiet = false;
  GMARK_Tree_Node * body = body_of(pg.markup);
  if (!body) {
    printf("skipped: %s: no body\n", argv[3]);
    return 0;
  }
  size_t compared = 0;
  const GLAY_ContextStats first = glay_context_stats(pg.context);
  const int steps = atoi(argv[5]);
  for (int step = 0; step < steps; step++) {
    Told t = {0};
    Text got = {0}, want = {0};
    GLAY_Error error = {0}, fresh_error = {0};
    GLAY_Context * fresh = NULL;
    GLAY_LayoutResult * result = NULL;
    GLAY_ContextOptions co = pg.co;
    const char * kind = edit(&pg, body, &t);
    if (!kind) {
      free(t.at);
      continue;
    }
    const size_t refusals = g_layout_refusals;
    GLAY_Result r = glay_context_changed(pg.context, t.at, t.n, &error);
    free(t.at);
    glay_layout_result_unref(pg.result);
    pg.result = NULL;
    pg.env.version++;
    if (r == GLAY_OK) {
      r = glay_context_layout(pg.context, &pg.env, &pg.result, &error);
    }
    const size_t kept = g_layout_refusals;
    co.restyles_reported = false;
    co.check_restyles = false;
    if (glay_context_create(&co, &fresh, &fresh_error) != GLAY_OK) {
      die("a fresh context", fresh_error.message);
    }
    GLAY_Result f = glay_context_layout(fresh, &pg.env, &result, &fresh_error);
    if (r == GLAY_OK && f == GLAY_OK) {
      r = describe(pg.context, pg.result, &got, &error);
      f = describe(fresh, result, &want, &fresh_error);
    }
    if (r != f || (r == GLAY_OK && (got.n != want.n || memcmp(got.s, want.s, got.n)))) {
      size_t i = 0;
      while (r == GLAY_OK && f == GLAY_OK && i < got.n && i < want.n && got.s[i] == want.s[i]) {
        i++;
      }
      while (i && got.s && got.s[i - 1] != '\n') {
        i--;
      }
      printf("DIFFERS: %s seed %s step %d (%s): kept %d %s, fresh %d %s\n kept:  %.200s\n fresh: %.200s\n", argv[3], argv[4], step, kind,
          (int)r, r == GLAY_OK ? "" : error.message, (int)f, f == GLAY_OK ? "" : fresh_error.message,
          got.s && i < got.n ? got.s + i : "", want.s && i < want.n ? want.s + i : "");
      return 1;
    }
    glay_layout_result_unref(result);
    glay_context_destroy(fresh);
    free(got.s);
    free(want.s);
    if (r != GLAY_OK || kept != refusals) {
      /* A page layout refuses, or part of which it does. */
      printf("stopped: %s: %zu layouts in, %s\n", argv[3], compared, r != GLAY_OK ? error.message : g_refused);
      break;
    }
    compared++;
  }
  const GLAY_ContextStats last = glay_context_stats(pg.context);
  printf("equal: %s: %zu layouts, %llu contents generated alone, %llu whole trees\n", argv[3], compared,
      (unsigned long long)(last.list_builds - first.list_builds), (unsigned long long)(last.box_builds - first.box_builds));
  return 0;
}
