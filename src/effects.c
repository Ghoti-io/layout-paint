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
 * The `url()` effects of boxes, lowered by vector. See effects.h.
 */

#include "effects.h"
#include "svgdoc.h"

#include <ghoti.io/markup/tree.h>

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define SVG_NAMESPACE "http://www.w3.org/2000/svg"
#define REFUSAL_OWNER "5.9.2"
#define ID_MAX 512

typedef struct Source {
  const GMARK_Tree_Node * svg; /* the outermost `svg` element the named elements are in */
  GVEC_Doc * doc;
  GVEC_Effects * session;
  GVEC_Diagnostics diagnostics;
  GLAYPAINT_SvgHost host; /* the session keeps its options, whose callbacks use this */
  GMARK_Tree_Document * joined; /* `svg` with the elements it references outside itself, where it does */
} Source;

struct GLAYPAINT_Effects {
  const GLAYPAINT_Painter * painter;
  GSHSCENE_Store * store;
  Source ** items; /* each its own allocation: the diagnostics' address is held by the session */
  size_t count, cap;
};

bool glaypaint__is_url(const GMARK_CSS_Value * v) {
  return v && v->kind == GMARK_CSS_VAL_URL && v->text.data && v->text.length > 0;
}

GLAYPAINT_Effects * glaypaint__effects_new(const GLAYPAINT_Painter * painter, GSHSCENE_Store * store) {
  GLAYPAINT_Effects * e = painter->allocator.calloc_fn(painter->allocator.ctx, 1, sizeof *e);
  if (e) {
    e->painter = painter;
    e->store = store;
  }
  return e;
}

static void source_free(const GLAYPAINT_Painter * painter, Source * s) {
  gvec_effects_free(s->session);
  gvec_doc_free(s->doc);
  gvec_diagnostics_destroy(&s->diagnostics);
  glaypaint__svg_host_clear(&s->host);
  if (s->joined) {
    gmark_tree_document_free(s->joined);
  }
  painter->allocator.free_fn(painter->allocator.ctx, s);
}

void glaypaint__effects_free(GLAYPAINT_Effects * e) {
  if (!e) {
    return;
  }
  for (size_t i = 0; i < e->count; i++) {
    source_free(e->painter, e->items[i]);
  }
  e->painter->allocator.free_fn(e->painter->allocator.ctx, e->items);
  e->painter->allocator.free_fn(e->painter->allocator.ctx, e);
}

static GLAYPAINT_Result from_vector(GVEC_Result r) {
  switch (r) {
    case GVEC_OK: return GLAYPAINT_OK;
    case GVEC_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    case GVEC_ERR_OOM: return GLAYPAINT_ERR_OOM;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

static const GMARK_Tree_Node * element_of(const GLAYPAINT_Painter * painter, const char * id, size_t length) {
  const GLAYPAINT_Content * content = painter->content;
  if (!content || content->size < offsetof(GLAYPAINT_Content, element) + sizeof content->element || !content->element) {
    return NULL;
  }
  return content->element(content->user, id, length);
}

/** The id a fragment names, its percent escapes decoded; false when it does not fit. */
static bool decode_id(const char * text, size_t length, char out[ID_MAX], size_t * out_length) {
  size_t n = 0;
  for (size_t i = 0; i < length; i++) {
    unsigned char c = (unsigned char)text[i];
    if (c == '%' && i + 2 < length) {
      int v = 0, ok = 1;
      for (int k = 1; k <= 2; k++) {
        char h = text[i + k];
        int d = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
        ok = ok && d >= 0;
        v = v * 16 + d;
      }
      if (ok) {
        c = (unsigned char)v;
        i += 2;
      }
    }
    if (n + 1 >= ID_MAX) {
      return false;
    }
    out[n++] = (char)c;
  }
  out[n] = '\0';
  *out_length = n;
  return true;
}

static bool is_svg_element(const GMARK_Tree_Node * n) {
  const char * ns;
  if (!n || gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return false;
  }
  ns = gmark_tree_element_namespace(n);
  return ns && strcmp(ns, SVG_NAMESPACE) == 0;
}

/** The next node of the subtree of `root` after `n`, in tree order. */
static const GMARK_Tree_Node * next_in(const GMARK_Tree_Node * root, const GMARK_Tree_Node * n) {
  const GMARK_Tree_Node * m = gmark_tree_node_first_child(n);
  if (m) {
    return m;
  }
  while (n != root) {
    if ((m = gmark_tree_node_next_sibling(n)) != NULL) {
      return m;
    }
    n = gmark_tree_node_parent(n);
  }
  return NULL;
}

/** The element `url`#`id` names in another document, through the caller. */
static const GMARK_Tree_Node * external_element(const GLAYPAINT_Painter * painter, const char * url, size_t url_length, const char * id,
    size_t length) {
  const GLAYPAINT_Content * content = painter->content;
  if (!content || content->size < offsetof(GLAYPAINT_Content, document_element) + sizeof content->document_element ||
      !content->document_element) {
    return NULL;
  }
  return content->document_element(content->user, url, url_length, id, length);
}

enum { MOST_ROOTS = 256 };

static bool inside(const GMARK_Tree_Node * n, const GMARK_Tree_Node * const * roots, size_t count) {
  for (; n; n = gmark_tree_node_parent(n)) {
    for (size_t i = 0; i < count; i++) {
      if (roots[i] == n) {
        return true;
      }
    }
  }
  return false;
}

/**
 * The elements of the page that the subtree of `svg` references outside itself, by `href` and `url()`, and those they reference:
 * `roots[0]` is `svg` and the rest follow. Only elements of SVG count. `GLAYPAINT_ERR_LIMIT` for more than the array holds.
 */
static GLAYPAINT_Result reached(const GLAYPAINT_Painter * painter, const GMARK_Tree_Node * svg, const GMARK_Tree_Node ** roots, size_t * count) {
  roots[0] = svg;
  *count = 1;
  for (size_t at = 0; at < *count; at++) {
    for (const GMARK_Tree_Node * n = roots[at]; n; n = next_in(roots[at], n)) {
      if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
        continue;
      }
      for (size_t i = 0; i < gmark_tree_element_attribute_count(n); i++) {
        GMARK_Tree_Attribute a;
        size_t from = 0;
        if (gmark_tree_element_attribute_at(n, i, &a) != GMARK_TREE_OK) {
          continue;
        }
        while (from < a.value_length) {
          const char * id = NULL;
          size_t len = 0;
          const GMARK_Tree_Node * target;
          if (strcmp(a.local, "href") == 0 && a.value_length > 1 && a.value[0] == '#') {
            id = a.value + 1;
            len = a.value_length - 1;
            from = a.value_length;
          }
          else {
            const char * hit = NULL;
            for (size_t k = from; k + 5 <= a.value_length && !hit; k++) {
              hit = memcmp(a.value + k, "url(", 4) == 0 ? a.value + k + 4 : NULL;
            }
            if (!hit) {
              break;
            }
            from = (size_t)(hit - a.value);
            if (from < a.value_length && (*hit == '"' || *hit == '\'')) {
              hit++;
            }
            if (hit >= a.value + a.value_length || *hit != '#') {
              continue;
            }
            id = ++hit;
            while (hit + len < a.value + a.value_length && hit[len] != ')' && hit[len] != '"' && hit[len] != '\'') {
              len++;
            }
          }
          target = element_of(painter, id, len);
          if (target && is_svg_element(target) && !inside(target, roots, *count)) {
            if (*count == MOST_ROOTS) {
              return GLAYPAINT_ERR_LIMIT;
            }
            roots[(*count)++] = target;
          }
        }
      }
    }
  }
  return GLAYPAINT_OK;
}

static int by_copy(const void * a, const void * b) {
  const uintptr_t x = (uintptr_t)((const GLAYPAINT_SvgCopy *)a)->copy, y = (uintptr_t)((const GLAYPAINT_SvgCopy *)b)->copy;
  return x < y ? -1 : x > y;
}

/** Record which element of `original`'s subtree each element of its clone `copy` is, for the page's cascade. */
static GLAYPAINT_Result map_copies(const GLAYPAINT_Painter * painter, GLAYPAINT_SvgHost * host, const GMARK_Tree_Node * original,
    const GMARK_Tree_Node * copy) {
  const GLAYPAINT_Allocator * al = &painter->allocator;
  const GMARK_Tree_Node * o = original, * c = copy;
  for (; o && c; o = next_in(original, o), c = next_in(copy, c)) {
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
    host->copies[host->copy_count++].original = o;
  }
  return GLAYPAINT_OK;
}

/**
 * A document of `roots[0]` with the other roots in a `defs` of it, where a reference finds them: the lowering reads one tree
 * (SVG 2, "References": an id of the whole document).
 */
static GLAYPAINT_Result join(const GLAYPAINT_Painter * painter, GLAYPAINT_SvgHost * host, const GMARK_Tree_Node * const * roots, size_t count,
    GMARK_Tree_Document ** out) {
  GMARK_Tree_Document * doc = NULL;
  GMARK_Tree_Node * top = NULL, * defs = NULL, * copy = NULL;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  if (gmark_tree_document_new(NULL, &doc) != GMARK_TREE_OK || gmark_tree_clone(doc, roots[0], true, &top) != GMARK_TREE_OK ||
      gmark_tree_append_child(gmark_tree_document_root(doc), top) != GMARK_TREE_OK ||
      gmark_tree_create_element(doc, gmark_tree_element_namespace(roots[0]), NULL, "defs", &defs) != GMARK_TREE_OK) {
    r = GLAYPAINT_ERR_OOM;
  }
  if (r == GLAYPAINT_OK) {
    r = map_copies(painter, host, roots[0], top);
  }
  if (r == GLAYPAINT_OK && gmark_tree_append_child(top, defs) != GMARK_TREE_OK) {
    r = GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 1; r == GLAYPAINT_OK && i < count; i++) {
    if (gmark_tree_clone(doc, roots[i], true, &copy) != GMARK_TREE_OK || gmark_tree_append_child(defs, copy) != GMARK_TREE_OK) {
      r = GLAYPAINT_ERR_OOM;
    }
    else {
      r = map_copies(painter, host, roots[i], copy);
    }
  }
  if (r != GLAYPAINT_OK) {
    gmark_tree_document_free(doc);
    return r;
  }
  if (host->copy_count) {
    qsort(host->copies, host->copy_count, sizeof *host->copies, by_copy);
  }
  *out = doc;
  return GLAYPAINT_OK;
}

/** The document and session of the `svg` element `svg`, made once. */
static GLAYPAINT_Result source_of(const GLAYPAINT_Surface * s, const GMARK_Tree_Node * svg, bool page, Source ** out) {
  GLAYPAINT_Effects * e = s->effects;
  const GLAYPAINT_Allocator * al = &e->painter->allocator;
  GVEC_Load_Options load;
  GVEC_Lower_Options lower;
  Source * src;
  GVEC_Result r;
  for (size_t i = 0; i < e->count; i++) {
    if (e->items[i]->svg == svg) {
      *out = e->items[i];
      return GLAYPAINT_OK;
    }
  }
  if (e->count == e->cap) {
    size_t cap = e->cap ? e->cap * 2 : 4;
    Source ** grown = al->realloc_fn(al->ctx, e->items, cap * sizeof *grown);
    if (!grown) {
      return GLAYPAINT_ERR_OOM;
    }
    e->items = grown;
    e->cap = cap;
  }
  src = al->calloc_fn(al->ctx, 1, sizeof *src);
  if (!src) {
    return GLAYPAINT_ERR_OOM;
  }
  src->svg = svg;
  gvec_diagnostics_init(&src->diagnostics, al);
  memset(&load, 0, sizeof load);
  load.allocator = al;
  memset(&lower, 0, sizeof lower);
  glaypaint__svg_options(&src->host, s, &load, &lower, page); /* the page's sheets do not reach another document */
  if (page) {
    const GMARK_Tree_Node * roots[MOST_ROOTS];
    size_t count = 0;
    GLAYPAINT_Result q = reached(e->painter, svg, roots, &count);
    if (q == GLAYPAINT_OK && count > 1) {
      q = join(e->painter, &src->host, roots, count, &src->joined);
    }
    if (q != GLAYPAINT_OK) {
      source_free(e->painter, src);
      return q;
    }
  }
  r = gvec_doc_load_tree(src->joined ? gmark_tree_document_element(src->joined) : svg, &load, &src->diagnostics, &src->doc);
  if (r == GVEC_OK) {
    r = gvec_effects_create(src->doc, &lower, &src->diagnostics, &src->session);
  }
  if (r != GVEC_OK) {
    source_free(e->painter, src);
    return from_vector(r);
  }
  e->items[e->count++] = src;
  *out = src;
  return GLAYPAINT_OK;
}

bool glaypaint__is_mask_reference(const GLAYPAINT_Painter * painter, const GMARK_CSS_Value * v) {
  const GMARK_Tree_Node * node;
  const char * hash;
  char id[ID_MAX];
  size_t length = 0;
  if (!glaypaint__is_url(v)) {
    return false;
  }
  if (v->text.data[0] == '#') {
    return true;
  }
  hash = memchr(v->text.data, '#', v->text.length);
  if (!hash || !decode_id(hash + 1, (size_t)(v->text.data + v->text.length - (hash + 1)), id, &length)) {
    return false;
  }
  node = external_element(painter, v->text.data, (size_t)(hash - v->text.data), id, length);
  return is_svg_element(node) && strcmp(gmark_tree_element_local_name(node), "mask") == 0;
}

GLAYPAINT_Result glaypaint__effect(const GLAYPAINT_Surface * s, const GLAYPAINT_Rect * box, double zoom, const GMARK_CSS_Value * v,
    GVEC_Effect_Kind kind, uint32_t mask_mode, const char * property, bool source_tainted, GVEC_Effect * out, GLAYPAINT_Aff * local) {
  const GMARK_Tree_Node * node, * svg = NULL;
  GVEC_Effect_Request request;
  Source * src = NULL;
  GLAYPAINT_Result r;
  char id[ID_MAX];
  size_t length = 0;
  const char * hash;
  bool page;
  double unit = zoom;
  memset(out, 0, sizeof *out);
  *local = glaypaint__aff_compose(s->map, glaypaint__aff_compose(glaypaint__aff_translate(box->x, box->y), glaypaint__aff_scale(unit, unit)));
  if (!glaypaint__is_url(v)) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  hash = memchr(v->text.data, '#', v->text.length);
  if (!s->effects || !hash || !decode_id(hash + 1, (size_t)(v->text.data + v->text.length - (hash + 1)), id, &length)) {
    return glaypaint_report_refuse(s->report, property, REFUSAL_OWNER);
  }
  page = hash == v->text.data;
  if (!page) {
    /* `document_element` is not told what the modifiers ask: another document is not followed as though they asked nothing. */
    GMARK_CSS_Url_Request * asked = NULL;
    const bool any = (r = glaypaint__url_request(v, &asked)) == GLAYPAINT_OK && asked;
    gmark_css_url_request_free(asked);
    if (r != GLAYPAINT_OK) {
      return r;
    }
    if (any) {
      return glaypaint_report_refuse(s->report, GLAYPAINT_URL_REQUEST, REFUSAL_OWNER);
    }
  }
  node = page ? element_of(s->painter, id, length)
              : external_element(s->painter, v->text.data, (size_t)(hash - v->text.data), id, length);
  for (; node; node = gmark_tree_node_parent(node)) {
    if (is_svg_element(node) && strcmp(gmark_tree_element_local_name(node), "svg") == 0) {
      svg = node;
    }
  }
  if (!svg) {
    /* No such element of an `svg` element: the reference names nothing the box can be drawn with. */
    return GLAYPAINT_OK;
  }
  if ((r = source_of(s, svg, page, &src)) != GLAYPAINT_OK) {
    return r;
  }
  memset(&request, 0, sizeof request);
  request.kind = kind;
  request.id = id;
  request.width = unit > 0 ? box->w / unit : 0;
  request.height = unit > 0 ? box->h / unit : 0;
  request.map = glaypaint__aff_map(*local);
  request.mask_mode = mask_mode;
  request.source_tainted = source_tainted;
  if ((r = from_vector(gvec_effects_lower(src->session, &request, out))) != GLAYPAINT_OK) {
    return r;
  }
  if (out->state == GVEC_EFFECT_REFUSED) {
    gvec_effect_release(out);
    return glaypaint_report_refuse(s->report, property, REFUSAL_OWNER);
  }
  return GLAYPAINT_OK;
}
