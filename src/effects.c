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
  GMARK_CSS_Link_Parameters link; /* what another document is passed: one document is loaded once for each list */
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
  gmark_css_link_parameters_clear(&s->link);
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

bool glaypaint__decode_fragment(const char * text, size_t length, char * out, size_t size, size_t * out_length) {
  size_t n = 0;
  for (size_t i = 0; i + 3 <= length; i++) {
    if (memcmp(text + i, ":~:", 3) == 0) {
      length = i; /* the rest is the fragment directive, which names no element */
    }
  }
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
    if (n + 1 >= size) {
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

static bool same_parameters(const GMARK_CSS_Link_Parameters * a, const GMARK_CSS_Link_Parameters * b) {
  if (a->count != b->count) {
    return false;
  }
  for (size_t i = 0; i < a->count; i++) {
    const GMARK_CSS_String * x[2] = {&a->items[i].name, &a->items[i].value}, * y[2] = {&b->items[i].name, &b->items[i].value};
    for (int k = 0; k < 2; k++) {
      if (x[k]->length != y[k]->length || (x[k]->length && memcmp(x[k]->data, y[k]->data, x[k]->length) != 0)) {
        return false;
      }
    }
  }
  return true;
}

/** The document and session of the `svg` element `svg` passed `link` (which it takes), made once. */
static GLAYPAINT_Result source_of(const GLAYPAINT_Surface * s, const GMARK_Tree_Node * svg, bool page, GMARK_CSS_Link_Parameters * link, Source ** out) {
  GLAYPAINT_Effects * e = s->effects;
  const GLAYPAINT_Allocator * al = &e->painter->allocator;
  GVEC_Load_Options load;
  GVEC_Lower_Options lower;
  GVEC_Link_Parameter * passed = NULL;
  Source * src;
  GVEC_Result r;
  for (size_t i = 0; i < e->count; i++) {
    if (e->items[i]->svg == svg && same_parameters(&e->items[i]->link, link)) {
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
  src->link = *link;
  gmark_css_link_parameters_init(link, NULL);
  gvec_diagnostics_init(&src->diagnostics, al);
  memset(&load, 0, sizeof load);
  load.allocator = al;
  memset(&lower, 0, sizeof lower);
  const GLAYPAINT_Result said = glaypaint__svg_options(&src->host, s, &load, &lower, page); /* the page's sheets do not reach another document */
  if (said != GLAYPAINT_OK) {
    source_free(e->painter, src);
    return said;
  }
  if (page) {
    GLAYPAINT_Result q = glaypaint__svg_join(e->painter, &src->host, svg, &src->joined);
    if (q != GLAYPAINT_OK) {
      source_free(e->painter, src);
      return q;
    }
  }
  if (!glaypaint__svg_parameters(al, &src->link, &load, &passed)) {
    source_free(e->painter, src);
    return GLAYPAINT_ERR_OOM;
  }
  r = gvec_doc_load_tree(src->joined ? gmark_tree_document_element(src->joined) : svg, &load, &src->diagnostics, &src->doc);
  al->free_fn(al->ctx, passed);
  if (r == GVEC_OK) {
    r = gvec_effects_create(src->doc, &lower, &src->diagnostics, &src->session);
  }
  /* (A host style that could not be made is none to vector: what it failed on is kept in the host.) */
  if (r != GVEC_OK || src->host.status != GLAYPAINT_OK) {
    const GLAYPAINT_Result failed = src->host.status != GLAYPAINT_OK ? src->host.status : from_vector(r);
    source_free(e->painter, src);
    return failed;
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
  if (!hash || !glaypaint__decode_fragment(hash + 1, (size_t)(v->text.data + v->text.length - (hash + 1)), id, sizeof id, &length)) {
    return false;
  }
  node = external_element(painter, v->text.data, (size_t)(hash - v->text.data), id, length);
  return is_svg_element(node) && strcmp(gmark_tree_element_local_name(node), "mask") == 0;
}

GLAYPAINT_Result glaypaint__effect(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, const GLAYPAINT_Rect * box, double zoom, const GMARK_CSS_Value * v,
    GVEC_Effect_Kind kind, uint32_t mask_mode, const char * property, bool source_tainted, GVEC_Effect * out, GLAYPAINT_Aff * local) {
  const GMARK_Tree_Node * node, * svg = NULL;
  GVEC_Effect_Request request;
  Source * src = NULL;
  GMARK_CSS_Link_Parameters link;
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
  if (!s->effects || !hash || !glaypaint__decode_fragment(hash + 1, (size_t)(v->text.data + v->text.length - (hash + 1)), id, sizeof id, &length)) {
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
  if (page && is_svg_element(node)) {
    bool off;
    const GLAYPAINT_Result shown = glaypaint__svg_off(s->painter, node, &off);
    if (shown != GLAYPAINT_OK || off) {
      return shown; /* one that is off is as one that is not there */
    }
  }
  for (; node; node = gmark_tree_node_parent(node)) {
    if (is_svg_element(node) && strcmp(gmark_tree_element_local_name(node), "svg") == 0) {
      svg = node;
    }
  }
  if (!svg) {
    /* No such element of an `svg` element: the reference names nothing the box can be drawn with. */
    return GLAYPAINT_OK;
  }
  gmark_css_link_parameters_init(&link, NULL);
  if (!page && (r = glaypaint__link_parameters(s, style, v, hash + 1, (size_t)(v->text.data + v->text.length - (hash + 1)), &link)) != GLAYPAINT_OK) {
    return r;
  }
  r = source_of(s, svg, page, &link, &src);
  gmark_css_link_parameters_clear(&link);
  if (r != GLAYPAINT_OK) {
    return r;
  }
  memset(&request, 0, sizeof request);
  request.kind = kind;
  request.id = id;
  request.width = unit > 0 ? box->w / unit : 0;
  request.height = unit > 0 ? box->h / unit : 0;
  if (kind == GVEC_EFFECT_FILTER && s->ink && unit > 0) {
    /* The units of the bounding box are of the ink, and user space stays that of the border box. */
    request.viewport_width = request.width;
    request.viewport_height = request.height;
    request.x = (s->ink->x - box->x) / unit;
    request.y = (s->ink->y - box->y) / unit;
    request.width = s->ink->w / unit;
    request.height = s->ink->h / unit;
  }
  request.map = glaypaint__aff_map(*local);
  request.mask_mode = mask_mode;
  request.source_tainted = source_tainted;
  r = from_vector(gvec_effects_lower(src->session, &request, out));
  if (src->host.status != GLAYPAINT_OK) {
    gvec_effect_release(out);
    return src->host.status;
  }
  if (r != GLAYPAINT_OK) {
    return r;
  }
  if (out->state == GVEC_EFFECT_REFUSED) {
    gvec_effect_release(out);
    return glaypaint_report_refuse(s->report, property, REFUSAL_OWNER);
  }
  return GLAYPAINT_OK;
}
