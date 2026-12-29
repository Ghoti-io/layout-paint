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
 * An `svg` element of the page with what it references elsewhere in the page: vector reads one tree. See svgdoc.h.
 */

#include "svgdoc.h"

#include <ghoti.io/markup/tree.h>

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define SVG_NAMESPACE "http://www.w3.org/2000/svg"

enum { MOST_ROOTS = 256, ID_MAX = 512 };

/** The subtrees a document is made of: the `svg` that is drawn first, and then what is referenced from outside of those before it. */
typedef struct Roots {
  const GLAYPAINT_Painter * painter;
  const GMARK_Tree_Node * items[MOST_ROOTS];
  size_t count;
  GLAYPAINT_Result status;
} Roots;

static bool is_svg_element(const GMARK_Tree_Node * n) {
  const char * ns = n && gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT ? gmark_tree_element_namespace(n) : NULL;
  return ns && strcmp(ns, SVG_NAMESPACE) == 0;
}

/** The element of the page with an id, or NULL. */
static const GMARK_Tree_Node * element_of(const GLAYPAINT_Painter * painter, const char * id, size_t length) {
  const GLAYPAINT_Content * content = painter->content;
  if (!content || content->size < offsetof(GLAYPAINT_Content, element) + sizeof content->element || !content->element) {
    return NULL;
  }
  return content->element(content->user, id, length);
}

static bool inside(const GMARK_Tree_Node * n, const Roots * roots) {
  for (; n; n = gmark_tree_node_parent(n)) {
    for (size_t i = 0; i < roots->count; i++) {
      if (roots->items[i] == n) {
        return true;
      }
    }
  }
  return false;
}

static GLAYPAINT_Result displayed(const GLAYPAINT_Painter * painter, const GMARK_Tree_Node * element, bool * shown) {
  const GLAY_StyledTree * tree = painter->tree;
  GMARK_CSS_Computed_Style * style = NULL;
  const GMARK_CSS_Value * v;
  GMARK_CSS_Property_Id id;
  GLAY_Error error;
  uint64_t version;
  memset(&error, 0, sizeof error);
  *shown = true;
  if (!tree || !tree->style) {
    return GLAYPAINT_OK;
  }
  const GLAY_Result styled = tree->style(tree->user, (GLAY_Node)element, GLAY_PSEUDO_NONE, &style, &version, &error);
  if (styled == GLAY_ERR_OOM || styled == GLAY_ERR_LIMIT) {
    /* The same element may answer when it is asked again, and be drawn although nothing displays it. */
    return styled == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_LIMIT;
  }
  if (styled != GLAY_OK || !style) {
    return GLAYPAINT_OK; /* asked again, and reported, when the element is drawn */
  }
  id = gmark_css_registry_find_property(painter->registry, "display", 7);
  v = id ? gmark_css_computed_root(style, id) : NULL;
  *shown = !glaypaint__is_keyword(v, "none");
  gmark_css_computed_free(style);
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__svg_off(const GLAYPAINT_Painter * painter, const GMARK_Tree_Node * element, bool * off) {
  static const char * const names[] = {"clipPath", "mask", "filter", "linearGradient", "radialGradient", "pattern", "marker"};
  const char * name = gmark_tree_element_local_name(element);
  size_t kind = 0;
  *off = false;
  while (kind < sizeof names / sizeof *names && strcmp(name, names[kind]) != 0) {
    kind++;
  }
  if (kind == sizeof names / sizeof *names) {
    return GLAYPAINT_OK;
  }
  for (const GMARK_Tree_Node * n = kind == 6 ? gmark_tree_node_parent(element) : element; n; n = gmark_tree_node_parent(n)) {
    if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
      continue;
    }
    if (is_svg_element(n) && (strcmp(gmark_tree_element_local_name(n), "symbol") == 0 || (kind > 2 && strcmp(gmark_tree_element_local_name(n), "g") == 0))) {
      continue;
    }
    bool shown;
    const GLAYPAINT_Result r = displayed(painter, n, &shown);
    if (r != GLAYPAINT_OK || !shown) {
      *off = !shown;
      return r;
    }
  }
  return GLAYPAINT_OK;
}

/** Follow the reference `url`: one that starts with `#` names an element of the page, by the fragment as it is written or decoded (HTML, "Scrolling to a fragment"). */
static void follow(Roots * roots, const char * url, size_t length) {
  const GMARK_Tree_Node * target;
  char id[ID_MAX];
  while (length && (unsigned char)*url <= ' ') {
    url++;
    length--;
  }
  while (length && (unsigned char)url[length - 1] <= ' ') {
    length--;
  }
  if (length < 2 || *url != '#') {
    return;
  }
  target = element_of(roots->painter, url + 1, length - 1);
  if (!target && glaypaint__decode_fragment(url + 1, length - 1, id, sizeof id, &length)) {
    target = element_of(roots->painter, id, length);
  }
  if (!is_svg_element(target) || inside(target, roots)) {
    return;
  }
  bool off;
  const GLAYPAINT_Result r = glaypaint__svg_off(roots->painter, target, &off);
  if (r != GLAYPAINT_OK) {
    roots->status = r;
    return;
  }
  if (off) {
    return;
  }
  if (roots->count == MOST_ROOTS) {
    roots->status = GLAYPAINT_ERR_LIMIT;
    return;
  }
  roots->items[roots->count++] = target;
}

/** The `url()`s in an attribute: a presentation attribute, a `style`, or the `values` of an animation. */
static void follow_text(Roots * roots, const char * text, size_t length) {
  size_t at = 0;
  while (at + 4 < length) {
    size_t from, to;
    if (memcmp(text + at, "url(", 4) != 0) {
      at++;
      continue;
    }
    from = at + 4;
    from += from < length && (text[from] == '"' || text[from] == '\'') ? 1 : 0;
    for (to = from; to < length && text[to] != ')' && text[to] != '"' && text[to] != '\'';) {
      to++;
    }
    follow(roots, text + from, to - from);
    at = to;
  }
}

static void follow_value(Roots * roots, const GMARK_CSS_Value * v, int depth) {
  if (v && v->kind == GMARK_CSS_VAL_URL && v->text.data) {
    follow(roots, v->text.data, v->text.length);
  }
  for (size_t i = 0; v && depth < 8 && i < v->child_count; i++) {
    follow_value(roots, &v->children[i], depth + 1);
  }
}

/** The `url()`s the page's sheets give an element. */
static void follow_style(Roots * roots, const GMARK_Tree_Node * element) {
  static const char * const names[] = {"fill", "stroke", "clip-path", "mask-image", "filter", "marker-start", "marker-mid", "marker-end"};
  const GLAY_StyledTree * tree = roots->painter->tree;
  GMARK_CSS_Computed_Style * style = NULL;
  GLAY_Error error;
  uint64_t version;
  memset(&error, 0, sizeof error);
  if (!tree || !tree->style) {
    return;
  }
  const GLAY_Result styled = tree->style(tree->user, (GLAY_Node)element, GLAY_PSEUDO_NONE, &style, &version, &error);
  if (styled != GLAY_OK || !style) {
    /* What this element refers to would be left out of the drawing without a word. */
    if (styled == GLAY_ERR_OOM || styled == GLAY_ERR_LIMIT) {
      roots->status = styled == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_LIMIT;
    }
    return;
  }
  for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
    const GMARK_CSS_Property_Id id = gmark_css_registry_find_property(roots->painter->registry, names[i], strlen(names[i]));
    if (id) {
      follow_value(roots, gmark_css_computed_root(style, id), 0);
    }
  }
  gmark_css_computed_free(style);
}

static void reach(Roots * roots) {
  for (size_t at = 0; at < roots->count && roots->status == GLAYPAINT_OK; at++) {
    const GMARK_Tree_Node * root = roots->items[at];
    for (const GMARK_Tree_Node * n = root; n; n = gmark_tree_node_next_in_order(root, n, false)) {
      if (!is_svg_element(n)) {
        continue;
      }
      for (size_t i = 0; i < gmark_tree_element_attribute_count(n); i++) {
        GMARK_Tree_Attribute a;
        if (gmark_tree_element_attribute_at(n, i, &a) != GMARK_TREE_OK) {
          continue;
        }
        if (strcmp(a.local, "href") == 0) {
          follow(roots, a.value, a.value_length);
        }
        else {
          follow_text(roots, a.value, a.value_length);
        }
      }
      follow_style(roots, n);
    }
  }
}

static size_t depth_of(const GMARK_Tree_Node * n) {
  size_t depth = 0;
  while ((n = gmark_tree_node_parent(n)) != NULL) {
    depth++;
  }
  return depth;
}

/** Whether `a` comes before `b` in tree order. */
static bool before(const GMARK_Tree_Node * a, const GMARK_Tree_Node * b) {
  size_t da = depth_of(a), db = depth_of(b);
  const bool shallower = da < db;
  for (; da > db; da--) {
    a = gmark_tree_node_parent(a);
  }
  for (; db > da; db--) {
    b = gmark_tree_node_parent(b);
  }
  if (a == b) {
    return shallower; /* one holds the other */
  }
  while (gmark_tree_node_parent(a) != gmark_tree_node_parent(b)) {
    a = gmark_tree_node_parent(a);
    b = gmark_tree_node_parent(b);
  }
  while (a && a != b) {
    a = gmark_tree_node_next_sibling(a);
  }
  return a != NULL;
}

static int by_copy(const void * a, const void * b) {
  const uintptr_t x = (uintptr_t)((const GLAYPAINT_SvgCopy *)a)->copy, y = (uintptr_t)((const GLAYPAINT_SvgCopy *)b)->copy;
  return x < y ? -1 : x > y;
}

/** Whether an element inherits from where it stands and not from what refers to it. */
static bool inherits_in_place(const GMARK_Tree_Node * n) {
  static const char * const names[] = {"clipPath", "mask", "filter", "linearGradient", "radialGradient", "pattern", "marker"};
  for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
    if (strcmp(gmark_tree_element_local_name(n), names[i]) == 0) {
      return true;
    }
  }
  return false;
}

/** Record which element of `original`'s subtree each element of its clone `copy` is, for the page's cascade. */
static GLAYPAINT_Result map_copies(const GLAYPAINT_Painter * painter, GLAYPAINT_SvgHost * host, const GMARK_Tree_Node * original,
    const GMARK_Tree_Node * copy, bool detached) {
  const GLAYPAINT_Allocator * al = &painter->allocator;
  const GMARK_Tree_Node * o = original, * c = copy;
  for (; o && c; o = gmark_tree_node_next_in_order(original, o, false), c = gmark_tree_node_next_in_order(copy, c, false)) {
    if (host->copy_count == host->copy_capacity) {
      size_t cap = host->copy_capacity ? host->copy_capacity * 2 : 32;
      GLAYPAINT_SvgCopy * grown = al->realloc_fn(al->ctx, host->copies, cap * sizeof *grown);
      if (!grown) {
        return GLAYPAINT_ERR_OOM;
      }
      host->copies = grown;
      host->copy_capacity = cap;
    }
    host->copies[host->copy_count].copy = c;
    host->copies[host->copy_count].inherits = detached && o == original && inherits_in_place(o);
    host->copies[host->copy_count++].original = o;
  }
  return GLAYPAINT_OK;
}

/** Add a `defs` to `top`, before or after what is in it, with copies of the roots that come before or after the first in the page. */
static GLAYPAINT_Result add_defs(GLAYPAINT_SvgHost * host, const Roots * roots, bool leading, GMARK_Tree_Document * doc, GMARK_Tree_Node * top) {
  const GMARK_Tree_Node * order[MOST_ROOTS];
  GMARK_Tree_Node * defs = NULL, * copy = NULL;
  GMARK_Tree_Node * first = gmark_tree_node_first_child(top);
  GLAYPAINT_Result r;
  size_t n = 0;
  for (size_t i = 1; i < roots->count; i++) {
    if (before(roots->items[i], roots->items[0]) == leading) {
      size_t at = n++;
      for (; at > 0 && before(roots->items[i], order[at - 1]); at--) {
        order[at] = order[at - 1];
      }
      order[at] = roots->items[i];
    }
  }
  if (!n) {
    return GLAYPAINT_OK;
  }
  if (gmark_tree_create_element(doc, SVG_NAMESPACE, NULL, "defs", &defs) != GMARK_TREE_OK ||
      (leading && first ? gmark_tree_insert_before(top, defs, first) : gmark_tree_append_child(top, defs)) != GMARK_TREE_OK) {
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; i < n; i++) {
    if (gmark_tree_clone(doc, order[i], true, &copy) != GMARK_TREE_OK || gmark_tree_append_child(defs, copy) != GMARK_TREE_OK) {
      return GLAYPAINT_ERR_OOM;
    }
    if ((r = map_copies(roots->painter, host, order[i], copy, true)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__svg_join(const GLAYPAINT_Painter * painter, GLAYPAINT_SvgHost * host, const GMARK_Tree_Node * svg,
    GMARK_Tree_Document ** out) {
  Roots roots;
  GMARK_Tree_Document * doc = NULL;
  GMARK_Tree_Node * top = NULL;
  GLAYPAINT_Result r;
  *out = NULL;
  roots.painter = painter;
  roots.items[0] = svg;
  roots.count = 1;
  roots.status = GLAYPAINT_OK;
  reach(&roots);
  if (roots.status != GLAYPAINT_OK || roots.count == 1) {
    return roots.status;
  }
  if (gmark_tree_document_new(NULL, &doc) != GMARK_TREE_OK || gmark_tree_clone(doc, svg, true, &top) != GMARK_TREE_OK ||
      gmark_tree_append_child(gmark_tree_document_root(doc), top) != GMARK_TREE_OK) {
    gmark_tree_document_free(doc);
    return GLAYPAINT_ERR_OOM;
  }
  r = map_copies(painter, host, svg, top, false);
  r = r == GLAYPAINT_OK ? add_defs(host, &roots, true, doc, top) : r;
  r = r == GLAYPAINT_OK ? add_defs(host, &roots, false, doc, top) : r;
  if (r != GLAYPAINT_OK) {
    gmark_tree_document_free(doc);
    return r;
  }
  qsort(host->copies, host->copy_count, sizeof *host->copies, by_copy);
  *out = doc;
  return GLAYPAINT_OK;
}
