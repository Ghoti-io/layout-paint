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
 * The documents inside the page (svgdoc.h).
 */

#include <ghoti.io/layout-paint/macros.h>

#include "scale.h"
#include "svgdoc.h"
#include "internal.h"
#include "shield.h"
#include "number.h"

#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_style.h>
#include <ghoti.io/markup/tree.h>
#include <ghoti.io/markup/xml.h>

#include <stdio.h>
#include <string.h>

#define SVG_NAMESPACE "http://www.w3.org/2000/svg"
#define HTML_NAMESPACE "http://www.w3.org/1999/xhtml"

/** How many documents deep a painting goes (a foreignObject in an svg in a foreignObject ...) before it is refused. */
#define NESTING_MAX 16

#define HAS(content, member) \
  ((content) && (content)->size >= offsetof(GLAYPAINT_Content, member) + sizeof(content)->member && (content)->member)

static GLAYPAINT_Result from_vector(GVEC_Result r) {
  switch (r) {
    case GVEC_OK: return GLAYPAINT_OK;
    case GVEC_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    case GVEC_ERR_OOM: return GLAYPAINT_ERR_OOM;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

static GLAYPAINT_Result from_scene(GSHSCENE_Result r) {
  return r == GSHSCENE_OK ? GLAYPAINT_OK : r == GSHSCENE_ERR_OOM ? GLAYPAINT_ERR_OOM : r == GSHSCENE_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT
                                                                                                             : GLAYPAINT_ERR_INTERNAL;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The page's styles for an inline svg                                                                               */
/* ---------------------------------------------------------------------------------------------------------------- */

/** Add the property `id`, or the longhands of a shorthand, to the painter's table; one that is there already is not added again. */
static bool svg_prop_add(GLAYPAINT_Painter * painter, size_t * capacity, GMARK_CSS_Property_Id id) {
  GMARK_CSS_Property_Info info;
  if (!gmark_css_registry_property_info(painter->registry, id, &info)) {
    return true; /* the registry has no such property */
  }
  if (info.flags & GMARK_CSS_PROP_ALIAS) {
    return svg_prop_add(painter, capacity, info.alias_of);
  }
  if (info.flags & GMARK_CSS_PROP_SHORTHAND) {
    for (size_t i = 0; i < info.longhand_count; i++) {
      if (!svg_prop_add(painter, capacity, gmark_css_registry_longhand(painter->registry, id, i))) {
        return false;
      }
    }
    return true;
  }
  for (size_t i = 0; i < painter->svg_prop_count; i++) {
    if (painter->svg_props[i].id == id) {
      return true;
    }
  }
  if (painter->svg_prop_count == *capacity) {
    const size_t more = *capacity ? *capacity * 2 : 128;
    GLAYPAINT_SvgProp * grown = painter->allocator.realloc_fn(painter->allocator.ctx, painter->svg_props, more * sizeof *grown);
    if (!grown) {
      return false;
    }
    painter->svg_props = grown;
    *capacity = more;
  }
  painter->svg_props[painter->svg_prop_count++] =
      (GLAYPAINT_SvgProp){info.name, info.name_length, id, info.inherited == GMARK_CSS_INHERIT_YES};
  return true;
}

/* The table is made from the vector library's own list, so that no property it draws by is one a page's sheet sets in vain. */
bool glaypaint__svg_props_init(GLAYPAINT_Painter * painter) {
  static const char links[] = "link-parameters"; /* read by the caller of the vector library, not by it */
  size_t capacity = 0;
  bool ok = svg_prop_add(painter, &capacity, gmark_css_registry_find_property(painter->registry, links, sizeof links - 1));
  for (int p = 0; ok && p < GVEC_SVG_PROP_COUNT; p++) {
    const char * name = gvec_svg_property_name((GVEC_Svg_Property)p);
    ok = !name || svg_prop_add(painter, &capacity, gmark_css_registry_find_property(painter->registry, name, strlen(name)));
  }
  return ok;
}

/** Keep that the styled tree ran out of memory or past a limit: vector's callbacks have no way to say so, and the caller reads the host after. */
static void keep_failure(GLAYPAINT_SvgHost * h, GLAY_Result r) {
  if (r == GLAY_ERR_OOM || r == GLAY_ERR_LIMIT) {
    h->status = r == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_LIMIT;
  }
}

static bool text_add(GLAYPAINT_SvgHost * h, const char * bytes, size_t length) {
  const GLAYPAINT_Allocator * a = &h->surface.painter->allocator;
  if (h->text_length + length + 1 > h->text_capacity) {
    size_t cap = h->text_capacity ? h->text_capacity : 256;
    char * grown;
    while (cap < h->text_length + length + 1) {
      cap *= 2;
    }
    grown = a->realloc_fn(a->ctx, h->text, cap);
    if (!grown) {
      h->status = GLAYPAINT_ERR_OOM;
      return false;
    }
    h->text = grown;
    h->text_capacity = cap;
  }
  memcpy(h->text + h->text_length, bytes, length);
  h->text_length += length;
  return true;
}

static GMARK_Tree_Status text_write(void * user, const char * bytes, size_t length) {
  return text_add(user, bytes, length) ? GMARK_TREE_OK : GMARK_TREE_E_OOM;
}

static bool is_svg(const GMARK_Tree_Node * n, const char * local) {
  const char * ns = n && gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT ? gmark_tree_element_namespace(n) : NULL;
  return ns && strcmp(ns, SVG_NAMESPACE) == 0 && strcmp(gmark_tree_element_local_name(n), local) == 0;
}

/** What the page's element is that `element` is a copy of, or NULL for one that is no copy. */
static const GLAYPAINT_SvgCopy * copy_of(const GLAYPAINT_SvgHost * h, const GMARK_Tree_Node * element) {
  for (size_t lo = 0, hi = h->copy_count; lo < hi;) {
    const size_t mid = lo + (hi - lo) / 2;
    if (h->copies[mid].copy == element) {
      return &h->copies[mid];
    }
    if ((uintptr_t)h->copies[mid].copy < (uintptr_t)element) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  return NULL;
}

static void clones_keep(GLAYPAINT_SvgHost * h, size_t count) {
  while (h->clone_count > count) {
    gmark_css_computed_free(h->clones[--h->clone_count].style);
  }
}

/* The style of the page's `element` at `depth` of a chain of clones whose entries above it are in `h->clones`, kept there; NULL when the page's
 * styles cannot say. Depth 0 is the outermost `use`, which inherits as the tree says. */
static const GMARK_CSS_Computed_Style * clone_entry(GLAYPAINT_SvgHost * h, const GMARK_Tree_Node * element, size_t depth) {
  const GLAY_StyledTree * tree = h->surface.painter->tree;
  const GLAYPAINT_Allocator * a = &h->surface.painter->allocator;
  const GLAYPAINT_SvgCopy * copy = copy_of(h, element);
  GMARK_CSS_Computed_Style * style = NULL;
  GLAY_Result r;
  GLAY_Error error;
  uint64_t version;
  element = copy ? copy->original : element;
  if (depth < h->clone_count && h->clones[depth].element == element) {
    return h->clones[depth].style;
  }
  clones_keep(h, depth);
  if (depth == h->clone_capacity) {
    const size_t cap = h->clone_capacity ? h->clone_capacity * 2 : 16;
    GLAYPAINT_SvgClone * grown = a->realloc_fn(a->ctx, h->clones, cap * sizeof *grown);
    if (!grown) {
      h->status = GLAYPAINT_ERR_OOM;
      return NULL;
    }
    h->clones = grown;
    h->clone_capacity = cap;
  }
  memset(&error, 0, sizeof error);
  r = depth ? tree->style_with_parents(tree->user, (GLAY_Node)element, GLAY_PSEUDO_NONE, h->clones[depth - 1].style, NULL, &style, &version, &error)
            : tree->style(tree->user, (GLAY_Node)element, GLAY_PSEUDO_NONE, &style, &version, &error);
  if (r != GLAY_OK || !style) {
    keep_failure(h, r);
    return NULL;
  }
  h->clones[h->clone_count++] = (GLAYPAINT_SvgClone){element, style};
  return style;
}

/**
 * The declarations of the page's cascade for `element` (GVEC_Load_Options::host_style): every property a declaration won, and for
 * the outermost `svg` the inherited ones too, at their computed values. The outermost element's effects and its clipping are the box's, so they
 * are set to nothing here. Of a pseudo-element of a `text` they are what the page's rules declare for it: what it inherits is the document's.
 *
 * An element in the clone a `use` makes is computed under what it inherits from there, from the `use` in, so that what its declarations say of
 * an inherited value (`var()`, `em`, `inherit`, a keyframe) is said of the clone's (SVG 2, 5.5). A tree without `style_with_parents` cannot
 * say, and answers as for the element where it is written.
 */
static const char * host_style(void * user, const GMARK_Tree_Node * element, GVEC_Pseudo pseudo, const GMARK_Tree_Node * const * clone_parents,
    size_t clone_parent_count, size_t * length) {
  GLAYPAINT_SvgHost * h = user;
  const GLAYPAINT_Painter * painter = h->surface.painter;
  const GLAY_StyledTree * tree = painter->tree;
  GMARK_CSS_Computed_Style * owned = NULL; /* what is not kept in `h->clones` */
  GMARK_Tree_Sink sink = {text_write, h};
  GMARK_CSS_Serialize_Options options = gmark_css_serialize_options_default();
  GLAY_Error error;
  uint64_t version;
  GLAY_Pseudo of = GLAY_PSEUDO_NONE;
  const GLAYPAINT_SvgCopy * copy;
  const bool cloned = clone_parent_count && glay_styled_tree_has(tree, GLAY_STYLED_CB_STYLE_WITH_PARENTS);
  const GMARK_CSS_Computed_Style * style = NULL;
  bool outer = !clone_parent_count && is_svg(element, "svg"), inherits;
  for (const GMARK_Tree_Node * p = gmark_tree_node_parent(element); outer && p; p = gmark_tree_node_parent(p)) {
    outer = !is_svg(p, "svg");
  }
  inherits = outer;
  /* The page's cascade is of the page's elements: a copy is asked about as its original. */
  if ((copy = copy_of(h, element)) != NULL) {
    element = copy->original;
    inherits = outer || copy->inherits;
  }
  if (clone_parent_count) {
    inherits = false; /* a clone inherits from its `use`, not from where the original is */
  }
  if (pseudo != GVEC_PSEUDO_NONE) {
    of = pseudo == GVEC_PSEUDO_FIRST_LINE ? GLAY_PSEUDO_FIRST_LINE : GLAY_PSEUDO_FIRST_LETTER;
    outer = inherits = false;
  }
  h->text_length = 0;
  options.numbers = GMARK_CSS_NUMBERS_EXACT; /* the drawing reads the declarations again: a number keeps every digit */
  memset(&error, 0, sizeof error);
  if (!tree || !tree->style) {
    return NULL;
  }
  if (cloned) {
    for (size_t i = 0; i < clone_parent_count; i++) {
      if (!clone_entry(h, clone_parents[clone_parent_count - 1 - i], i)) {
        return NULL;
      }
    }
    style = clone_entry(h, element, clone_parent_count);
    if (style && of != GLAY_PSEUDO_NONE) {
      const GLAY_Result r = tree->style_with_parents(tree->user, (GLAY_Node)element, of, style, NULL, &owned, &version, &error);
      if (r != GLAY_OK) {
        keep_failure(h, r);
        return NULL;
      }
      style = owned;
    }
  }
  else {
    const GLAY_Result r = tree->style(tree->user, (GLAY_Node)element, of, &owned, &version, &error);
    keep_failure(h, r);
    style = r == GLAY_OK ? owned : NULL;
  }
  if (!style) {
    return NULL;
  }
  for (size_t i = 0; i < painter->svg_prop_count; i++) {
    const GLAYPAINT_SvgProp * p = &painter->svg_props[i];
    size_t mark = h->text_length;
    GMARK_CSS_Cascade_Entry won;
    const bool specified = gmark_css_computed_specified(style, p->id, &won);
    /* (An animation's value is no declaration of the cascade's winners, and is as much the element's.) */
    if (!(inherits && p->inherited) && !specified && !gmark_css_computed_animation_applied(style, p->id)) {
      continue;
    }
    bool whole = text_add(h, p->name, p->length) && text_add(h, ":", 1);
    if (whole) {
      const GMARK_CSS_Status said = gmark_css_computed_serialize(style, p->id, &options, &sink);
      if (said == GMARK_CSS_E_OOM) {
        h->status = GLAYPAINT_ERR_OOM;
      }
      whole = said == GMARK_CSS_OK && (specified && won.important ? text_add(h, "!important;", 11) : text_add(h, ";", 1)); /* an animation of SVG's is below an important one */
    }
    if (!whole) {
      h->text_length = mark;
    }
  }
  gmark_css_computed_free(owned);
  if (outer) {
    static const char neutral[] = "opacity:1!important;transform:none!important;translate:none!important;rotate:none!important;"
                                  "scale:none!important;filter:none!important;clip-path:none!important;mask-image:none!important;"
                                  "mask-border-source:none!important;"
                                  "mix-blend-mode:normal!important;will-change:auto!important;display:inline!important;"
                                  "background-color:transparent!important;background-image:none!important;overflow:visible!important;";
    char size[128];
    char w[NUMBER_TEXT], tall[NUMBER_TEXT];
    int n = snprintf(size, sizeof size, "width:%spx!important;height:%spx!important;", glaypaint__format_number(w, h->viewport_width, 17),
        glaypaint__format_number(tall, h->viewport_height, 17));
    (void)text_add(h, neutral, sizeof neutral - 1);
    if (h->viewport_width > 0 && n > 0 && (size_t)n < sizeof size) {
      (void)text_add(h, size, (size_t)n);
    }
  }
  *length = h->text_length;
  return h->text_length ? h->text : NULL;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Painting a nested layout                                                                                          */
/* ---------------------------------------------------------------------------------------------------------------- */

/** The picture of a layout painted by a painter of its own: `embedded` is the content of a `foreignObject`. */
static GLAYPAINT_Result paint_layout(const GLAYPAINT_Surface * s, const GLAY_StyledTree * tree, bool embedded, GLAY_Context * context,
    const GLAY_LayoutResult * result, const GLAY_Environment * env, const GSHSCENE_Resource ** out) {
  GLAYPAINT_Painter child = *s->painter;
  child.tag = NULL; /* the drawing's items go with the element that embeds it */
  GSHSCENE_List * list = NULL;
  GLAYPAINT_Error error;
  GLAYPAINT_Result r;
  GSHSCENE_Result sr;
  *out = NULL;
  if (child.nesting >= NESTING_MAX) {
    return glaypaint_report_refuse(s->report, "document-nesting", "limit");
  }
  child.nesting++;
  child.tree = tree;
  child.embedded = embedded;
  child.embedded_root = NULL;
  child.framed = !embedded;
  if (embedded) {
    const GLAY_Fragment * root = glay_layout_result_fragment(result);
    const GLAY_Box * box = root ? glay_fragment_box(root) : NULL;
    child.embedded_root = box ? glay_box_first_child(box) : NULL;
  }
  if (gshscene_list_create(NULL, NULL, s->store, &list) != GSHSCENE_OK) {
    return GLAYPAINT_ERR_OOM;
  }
  memset(&error, 0, sizeof error);
  r = glaypaint__lower(&child, context, result, env, s->store, list, s->report, &error);
  /* What the child found of the registry's properties is kept for the next painting. */
  s->painter->images = child.images;
  if (r == GLAYPAINT_OK) {
    if ((sr = gshscene_list_close(list)) != GSHSCENE_OK || (sr = gshscene_store_intern_picture(s->store, list, out)) != GSHSCENE_OK) {
      r = from_scene(sr);
    }
  }
  gshscene_list_destroy(list);
  return r;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* foreignObject                                                                                                      */
/* ---------------------------------------------------------------------------------------------------------------- */

/** A length of a foreignObject's rectangle as a layout unit, truncated toward zero; `*clamped` set where it saturates. */
static GLAY_Unit unit_of(double px, bool * clamped) {
  double raw = trunc(px * GLAY_UNIT_PER_PX); /* toward zero */
  return glay_unit_from_raw(raw >= 9.0e18 ? INT64_MAX : raw <= -9.0e18 ? INT64_MIN : glaypaint__i64(raw), clamped);
}

static GVEC_Result foreign_object(void * user, const GVEC_Foreign_Request * q, GVEC_Foreign_Result * result) {
  GLAYPAINT_SvgHost * h = user;
  const GLAYPAINT_Surface * s = &h->surface;
  const GLAYPAINT_Content * content = s->painter->content;
  GLAY_ContextOptions options;
  GLAY_ContainingBlock block;
  GLAY_Context * context = NULL;
  GLAY_LayoutResult * layout = NULL;
  const GSHSCENE_Resource * inner = NULL;
  GLAY_Error error;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  GSHSCENE_List * wrap = NULL;
  GSHGEOM_Map scale;
  GSHSCENE_Result sr = GSHSCENE_OK;
  GMARK_CSS_Computed_Style * style = NULL;
  uint64_t version;
  double zoom = 1;
  const GLAYPAINT_SvgCopy * copy;
  bool found = false, clamped[4] = {false, false, false, false};
  GLAY_Unit x, y;
  double values[4];
  if (q->store != s->store || !q->markup || !HAS(content, foreign) || !s->env) {
    r = glaypaint_report_refuse(s->report, "foreign-object", "host");
    goto done;
  }
  memset(&options, 0, sizeof options);
  copy = copy_of(h, q->markup);
  if ((r = content->foreign(content->user, copy ? copy->original : q->markup, &options, &found)) != GLAYPAINT_OK) {
    goto done;
  }
  if (!found || !options.tree) {
    r = glaypaint_report_refuse(s->report, "foreign-object", "host");
    goto done;
  }
  /* Its content is laid out under the `zoom` it computes, and the rectangle is in the element's own user units. */
  memset(&error, 0, sizeof error);
  {
    const GLAY_Result g = options.tree->style(options.tree->user, options.tree->root(options.tree->user), GLAY_PSEUDO_NONE, &style, &version, &error);
    if (g != GLAY_OK || !style) {
      r = g == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : g == GLAY_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : glaypaint_report_refuse(s->report, "foreign-object", "layout");
      goto done;
    }
  }
  zoom = glaypaint__used_zoom(style) / s->ratio;
  gmark_css_computed_free(style);
  x = unit_of(q->x, &clamped[0]);
  y = unit_of(q->y, &clamped[1]);
  block.width = unit_of(q->width * zoom, &clamped[2]);
  block.height = unit_of(q->height * zoom, &clamped[3]);
  values[0] = glay_unit_to_px(x);
  values[1] = glay_unit_to_px(y);
  values[2] = glay_unit_to_px(block.width) / zoom;
  values[3] = glay_unit_to_px(block.height) / zoom;
  /* Only a saturated side is a change to the rectangle: the truncation to 1/64 px moves no device pixel of it. */
  if (clamped[0]) result->x = values[0];
  if (clamped[1]) result->y = values[1];
  if (clamped[2]) result->width = values[2];
  if (clamped[3]) result->height = values[3];
  {
    GLAY_Result g = glay_context_create(&options, &context, &error);
    if (g == GLAY_OK) {
      g = glay_context_layout_embedded(context, &block, s->env, &layout, &error);
    }
    if (g != GLAY_OK) {
      if (g == GLAY_ERR_OOM || g == GLAY_ERR_LIMIT) {
        r = g == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_LIMIT;
      }
      else {
        r = glaypaint_report_refuse(s->report, "foreign-object", "layout");
      }
      goto done;
    }
  }
  if ((r = paint_layout(s, options.tree, true, context, layout, s->env, &inner)) != GLAYPAINT_OK || !inner) {
    goto done;
  }
  /* The content is painted in device pixels, under its zoom; the picture vector places is in the element's user units. */
  if (s->ratio * zoom != 1) {
    if (gshgeom_map_scale(2, 1.0 / (s->ratio * zoom), 1.0 / (s->ratio * zoom), 1, &scale) != GSHGEOM_OK) {
      r = GLAYPAINT_ERR_INTERNAL;
    }
    else if (gshscene_list_create(NULL, NULL, s->store, &wrap) != GSHSCENE_OK) {
      r = GLAYPAINT_ERR_OOM;
    }
    else if ((sr = gshscene_list_instance(wrap, inner, &scale, 0, 0.0)) != GSHSCENE_OK || (sr = gshscene_list_close(wrap)) != GSHSCENE_OK ||
        (sr = gshscene_store_intern_picture(s->store, wrap, &result->picture)) != GSHSCENE_OK) {
      r = from_scene(sr);
    }
    gshscene_list_destroy(wrap);
  }
  else {
    result->picture = inner;
    inner = NULL;
  }
done:
  if (inner) {
    gshscene_resource_release(inner);
  }
  glay_layout_result_unref(layout);
  glay_context_destroy(context);
  if (r != GLAYPAINT_OK) {
    h->status = r;
    return r == GLAYPAINT_ERR_OOM ? GVEC_ERR_OOM : GVEC_ERR_LIMIT;
  }
  return GVEC_OK;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Lowering an SVG document                                                                                           */
/* ---------------------------------------------------------------------------------------------------------------- */

/** Vector's resolver: the caller's `resource` callback. */
static GVEC_Resource_Status resolve_resource(void * user, const GVEC_Resource_Request * request, GVEC_Resource_Reply * reply) {
  GLAYPAINT_SvgHost * h = user;
  const GLAYPAINT_Content * content = h->surface.painter->content;
  bool found = false;
  GLAYPAINT_Result r = content->resource(content->user, request->url, strlen(request->url), &reply->bytes, &reply->size, &found);
  if (r != GLAYPAINT_OK) {
    h->status = r;
    return r == GLAYPAINT_ERR_OOM ? GVEC_RESOURCE_OOM : GVEC_RESOURCE_FAILED;
  }
  return found ? GVEC_RESOURCE_OK : GVEC_RESOURCE_NOT_FOUND;
}

/** The resolver of an SVG image: there is nothing at any URL. */
static GVEC_Resource_Status no_resource(void * user, const GVEC_Resource_Request * request, GVEC_Resource_Reply * reply) {
  (void)user;
  (void)request;
  (void)reply;
  return GVEC_RESOURCE_NOT_FOUND;
}

/** The face the text of an inline `svg` has for a character: the page's, as the text around it is set in. */
static GVEC_Result page_font(void * user, const GFNT_FontQuery * query, uint32_t codepoint, GFNT_Tag language, GVEC_Page_Font * out) {
  GLAYPAINT_SvgHost * h = user;
  GLAY_FontFor font;
  GLAY_Result r = glay_context_font_for(h->context, query, codepoint, language, &font, NULL);
  if (r != GLAY_OK) {
    h->status = r == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : r == GLAY_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_ERR_INTERNAL;
    return r == GLAY_ERR_OOM ? GVEC_ERR_OOM : r == GLAY_ERR_LIMIT ? GVEC_ERR_LIMIT : GVEC_ERR_INTERNAL;
  }
  out->face = font.face;
  out->order = font.order;
  out->fallback = font.provided;
  out->axes = font.axes;
  out->optical_size_set = font.optical_size_set;
  out->variation = font.variation;
  out->features = font.features;
  out->feature_count = font.feature_count;
  return GVEC_OK;
}

/**
 * The declarations of the page's root element for its font properties (GVEC_Load_Options::host_root_style), which the `rem` and `rlh` units of
 * an inline `svg` are of, in `h->root_style`; left NULL when the page's styles cannot say. In memory of the painter's, which
 * glaypaint__svg_host_clear() frees. ::GLAYPAINT_ERR_OOM when there is none for it.
 */
static GLAYPAINT_Result root_style(GLAYPAINT_SvgHost * h) {
  static const char * const names[] = {"font-family", "font-size", "font-weight", "font-style", "font-stretch", "line-height", "writing-mode", "text-orientation"};
  const GLAYPAINT_Painter * painter = h->surface.painter;
  const GLAY_StyledTree * tree = painter->tree;
  GMARK_CSS_Computed_Style * style = NULL;
  GMARK_Tree_Sink sink = {text_write, h};
  GMARK_CSS_Serialize_Options exact = gmark_css_serialize_options_default();
  GLAY_Error error;
  uint64_t version;
  bool whole = true;
  exact.numbers = GMARK_CSS_NUMBERS_EXACT;
  memset(&error, 0, sizeof error);
  h->text_length = 0;
  if (!tree || !tree->style || !tree->root) {
    return GLAYPAINT_OK;
  }
  const GLAY_Result styled = tree->style(tree->user, tree->root(tree->user), GLAY_PSEUDO_NONE, &style, &version, &error);
  if (styled != GLAY_OK || !style) {
    return styled == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_OK;
  }
  for (size_t i = 0; i < painter->svg_prop_count && whole; i++) {
    const GLAYPAINT_SvgProp * p = &painter->svg_props[i];
    size_t k = 0, mark = h->text_length;
    while (k < sizeof names / sizeof names[0] && !(strlen(names[k]) == p->length && !memcmp(names[k], p->name, p->length))) {
      k++;
    }
    if (k == sizeof names / sizeof names[0]) {
      continue;
    }
    whole = text_add(h, p->name, p->length) && text_add(h, ":", 1);
    const GMARK_CSS_Status said = whole ? gmark_css_computed_serialize(style, p->id, &exact, &sink) : GMARK_CSS_E_OOM;
    whole = whole && said != GMARK_CSS_E_OOM && text_add(h, ";", 1);
    if (said != GMARK_CSS_OK) {
      h->text_length = mark; /* a property with no serialization is not said */
    }
  }
  gmark_css_computed_free(style);
  if (!whole) {
    return GLAYPAINT_ERR_OOM;
  }
  if (!h->text_length) {
    return GLAYPAINT_OK;
  }
  if (!(h->root_style = painter->allocator.malloc_fn(painter->allocator.ctx, h->text_length + 1))) {
    return GLAYPAINT_ERR_OOM;
  }
  memcpy(h->root_style, h->text, h->text_length);
  h->root_style[h->text_length] = '\0';
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__svg_options(GLAYPAINT_SvgHost * host, const GLAYPAINT_Surface * s, GVEC_Load_Options * load,
    GVEC_Lower_Options * lower, bool styled) {
  /* What a foreignObject's content may be beyond SVG: MathML Core, "HTML and SVG", asks a user agent to claim the namespace of MathML, and both
     pinned browsers claim that of XHTML too and no other. */
  static const char * const extensions[] = {"http://www.w3.org/1999/xhtml", "http://www.w3.org/1998/Math/MathML"};
  const GLAYPAINT_Content * content = s->painter->content;
  load->extensions = extensions;
  load->extension_count = sizeof extensions / sizeof extensions[0];
  memset(host, 0, sizeof *host);
  host->surface = *s;
  lower->store = s->store;
  lower->fonts = content && content->size >= offsetof(GLAYPAINT_Content, svg_fonts) + sizeof content->svg_fonts ? content->svg_fonts : NULL;
  lower->foreign = foreign_object;
  lower->foreign_user = host;
  /* A document's time runs from when it is loaded: the picture is the one at its begin, where an animation that begins at 0 has. */
  lower->flags |= GVEC_LOWER_ANIMATED;
  if (content && content->size >= offsetof(GLAYPAINT_Content, resource) + sizeof content->resource && content->resource) {
    lower->resolver = resolve_resource;
    lower->resolver_user = host;
  }
  if (styled) {
    load->host_style = host_style;
    load->host_user = host;
    const GLAYPAINT_Result r = root_style(host);
    if (r != GLAYPAINT_OK) {
      return r;
    }
    load->host_root_style = host->root_style;
    host->context = s->painter->context;
    if (host->context) {
      lower->page_font = page_font;
      lower->page_font_user = host;
    }
  }
  return GLAYPAINT_OK;
}

void glaypaint__svg_host_clear(GLAYPAINT_SvgHost * host) {
  if (host->clones) {
    clones_keep(host, 0);
    host->surface.painter->allocator.free_fn(host->surface.painter->allocator.ctx, host->clones);
    host->clones = NULL;
    host->clone_capacity = 0;
  }
  if (host->root_style) {
    host->surface.painter->allocator.free_fn(host->surface.painter->allocator.ctx, host->root_style);
    host->root_style = NULL;
  }
  if (host->text) {
    host->surface.painter->allocator.free_fn(host->surface.painter->allocator.ctx, host->text);
    host->text = NULL;
  }
  if (host->copies) {
    host->surface.painter->allocator.free_fn(host->surface.painter->allocator.ctx, host->copies);
    host->copies = NULL;
    host->copy_count = 0;
  }
}

/** Report what vector did not draw of a lowering. */
static GLAYPAINT_Result report(const GLAYPAINT_Surface * s, const GVEC_Diagnostics * d) {
  GLAYPAINT_Result r = GLAYPAINT_OK;
  for (size_t i = 0; r == GLAYPAINT_OK && i < d->count; i++) {
    if (d->items[i].code == GVEC_DIAG_LOWER_REFUSED) {
      r = glaypaint_report_refuse(s->report, gvec_lower_reason_string((GVEC_Lower_Reason)d->items[i].detail), "vector");
    }
    else if (d->items[i].code == GVEC_DIAG_FOREIGN_OBJECT_CLAMPED) {
      r = glaypaint_report_note(s->report, GLAYPAINT_DIAGNOSTIC_APPROXIMATION, 0, "a foreignObject is drawn at another size than its own");
    }
  }
  return r;
}

/**
 * The picture of the document `doc`, loaded from bytes or a tree: in the CSS px of the viewport it was loaded with. `host` is what
 * the document and the options were set up with.
 */
static GLAYPAINT_Result lower_document(const GLAYPAINT_Surface * s, GLAYPAINT_SvgHost * host, const GVEC_Doc * doc,
    const GVEC_Lower_Options * options, GVEC_Diagnostics * diagnostics, const GSHSCENE_Resource ** out) {
  GSHSCENE_List * list = NULL;
  GLAYPAINT_Result r;
  GSHSCENE_Result sr;
  GVEC_Result v;
  *out = NULL;
  if (gshscene_list_create(NULL, NULL, s->store, &list) != GSHSCENE_OK) {
    return GLAYPAINT_ERR_OOM;
  }
  v = gvec_doc_lower_list(doc, options, list, diagnostics);
  r = host->status != GLAYPAINT_OK ? host->status : from_vector(v);
  if (r == GLAYPAINT_OK) {
    r = report(s, diagnostics);
  }
  if (r == GLAYPAINT_OK && ((sr = gshscene_list_close(list)) != GSHSCENE_OK ||
                               (sr = gshscene_store_intern_picture(s->store, list, out)) != GSHSCENE_OK)) {
    r = from_scene(sr);
  }
  gshscene_list_destroy(list);
  return r;
}

static void load_options(const GMARK_CSS_Computed_Style * style, double width, double height, GVEC_Load_Options * load) {
  memset(load, 0, sizeof *load);
  load->viewport_width = width < 1e9 ? width : 1e9;
  load->viewport_height = height < 1e9 ? height : 1e9;
  load->color_scheme = style && glaypaint__dark(style) ? GVEC_COLOR_SCHEME_DARK : GVEC_COLOR_SCHEME_LIGHT;
}

bool glaypaint__svg_parameters(const GLAYPAINT_Allocator * a, const GMARK_CSS_Link_Parameters * link, GVEC_Load_Options * load, GVEC_Link_Parameter ** out) {
  *out = NULL;
  if (!link->count) {
    return true;
  }
  if (!(*out = a->calloc_fn(a->ctx, link->count, sizeof **out))) {
    return false;
  }
  for (size_t i = 0; i < link->count; i++) {
    (*out)[i].name = link->items[i].name.data;
    (*out)[i].value = link->items[i].value.data;
  }
  load->parameters = *out;
  load->parameter_count = link->count;
  return true;
}

/** How a document of its own is shown: as an image, in an `iframe` at its own size, or in an `object` or an `embed`, which it fills (both pinned browsers). */
typedef enum Shown { SHOWN_IMAGE, SHOWN_FRAMED, SHOWN_FILLING } Shown;

/** The picture of an SVG document's bytes in an area of that size; `root_dark`, when asked for, whether its root's used color scheme is dark. */
static GLAYPAINT_Result load_and_lower(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, const void * bytes, size_t length,
    const char * fragment, const GMARK_CSS_Link_Parameters * link, Shown shown, double width, double height, const GSHSCENE_Resource ** out,
    bool * root_dark) {
  GVEC_Link_Parameter * passed = NULL;
  GVEC_Load_Options load;
  GVEC_Lower_Options lower;
  GVEC_Diagnostics diagnostics;
  GLAYPAINT_SvgHost host;
  GVEC_Stream * stream = NULL;
  GVEC_Doc * doc = NULL;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  GVEC_Result v;
  *out = NULL;
  load_options(style, width, height, &load);
  load.fragment = fragment;
  if (link && !glaypaint__svg_parameters(&s->painter->allocator, link, &load, &passed)) {
    return GLAYPAINT_ERR_OOM;
  }
  load.image = shown == SHOWN_IMAGE;
  load.fills_viewport = shown == SHOWN_FILLING;
  memset(&lower, 0, sizeof lower);
  (void)glaypaint__svg_options(&host, s, &load, &lower, false); /* with no host style there is nothing to fail */
  if (shown == SHOWN_IMAGE) {
    lower.resolver = no_resource; /* an image loads no resource: what it names draws nothing, and that is no refusal */
  }
  gvec_diagnostics_init(&diagnostics, NULL);
  if (gvec_stream_create_memory(bytes, length, &stream) != GVEC_OK) {
    gvec_diagnostics_destroy(&diagnostics);
    glaypaint__svg_host_clear(&host);
    s->painter->allocator.free_fn(s->painter->allocator.ctx, passed);
    return GLAYPAINT_ERR_OOM;
  }
  v = gvec_doc_load(stream, &load, &diagnostics, &doc);
  s->painter->allocator.free_fn(s->painter->allocator.ctx, passed);
  if (v == GVEC_OK && root_dark) {
    GVEC_Color_Scheme used = GVEC_COLOR_SCHEME_LIGHT;
    v = gvec_doc_color_scheme(doc, &used);
    *root_dark = used == GVEC_COLOR_SCHEME_DARK;
  }
  if (v == GVEC_OK) {
    r = lower_document(s, &host, doc, &lower, &diagnostics, out);
  }
  else if (v == GVEC_ERR_OOM || v == GVEC_ERR_LIMIT) {
    r = from_vector(v);
  }
  else {
    r = glaypaint_report_note(s->report, GLAYPAINT_DIAGNOSTIC_MISSING, 0, "an SVG image is not a document that can be read");
  }
  gvec_doc_free(doc);
  gvec_stream_destroy(stream);
  gvec_diagnostics_destroy(&diagnostics);
  glaypaint__svg_host_clear(&host);
  return r;
}

GLAYPAINT_Result glaypaint__svg_image(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, const void * bytes, size_t length,
    const char * fragment, const GMARK_CSS_Link_Parameters * link, double width, double height, const GSHSCENE_Resource ** out) {
  return load_and_lower(s, style, bytes, length, fragment, link, SHOWN_IMAGE, width, height, out, NULL);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Replaced elements drawn from the tree                                                                              */
/* ---------------------------------------------------------------------------------------------------------------- */

static const GMARK_Tree_Node * node_of(const GLAYPAINT_Surface * s, GLAY_Node element) {
  const GLAYPAINT_Content * content = s->painter->content;
  return HAS(content, element_node) ? content->element_node(content->user, element) : NULL;
}

/** Whether an element shows a document of its own: an `iframe` or a frameset's `frame`, or an `object` or `embed` whose resource is one. */
static bool is_frame(const GLAYPAINT_Surface * s, GLAY_Node element) {
  const GLAY_StyledTree * tree = s->painter->tree;
  const GLAYPAINT_Content * content = s->painter->content;
  const char * name = tree && tree->html_name ? tree->html_name(tree->user, element) : NULL;
  if (!name || !HAS(content, frame)) {
    return false;
  }
  return strcmp(name, "iframe") == 0 || strcmp(name, "frame") == 0 ||
      ((strcmp(name, "object") == 0 || strcmp(name, "embed") == 0) && HAS(content, shows_document) && content->shows_document(content->user, element));
}

bool glaypaint__nested_replaced(const GLAYPAINT_Surface * s, GLAY_Node element) {
  const GMARK_Tree_Node * node = node_of(s, element);
  return (node && is_svg(node, "svg")) || is_frame(s, element);
}

/** Whether `element` is an inline `svg` with an element in it whose `name` is not the keyword `without`. */
static GLAYPAINT_Result svg_holds(const GLAYPAINT_Painter * painter, GLAY_Node element, const char * name, const char * without, bool * holds) {
  const GLAYPAINT_Content * content = painter->content;
  const GLAY_StyledTree * tree = painter->tree;
  const GMARK_CSS_Property_Id id = gmark_css_registry_find_property(painter->registry, name, strlen(name));
  const GMARK_Tree_Node * root;
  *holds = false;
  if (!id || !tree || !tree->style || !HAS(content, element_node)) {
    return GLAYPAINT_OK;
  }
  root = content->element_node(content->user, element);
  if (!root || !is_svg(root, "svg")) {
    return GLAYPAINT_OK;
  }
  for (const GMARK_Tree_Node * n = gmark_tree_node_next_in_order(root, root, false); n; n = gmark_tree_node_next_in_order(root, n, false)) {
    GMARK_CSS_Computed_Style * style = NULL;
    GLAY_Error error;
    uint64_t version;
    if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
      continue;
    }
    memset(&error, 0, sizeof error);
    const GLAY_Result styled = tree->style(tree->user, (GLAY_Node)n, GLAY_PSEUDO_NONE, &style, &version, &error);
    if (styled == GLAY_ERR_OOM || styled == GLAY_ERR_LIMIT) {
      return styled == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_LIMIT;
    }
    if (styled != GLAY_OK || !style) {
      continue;
    }
    bool initial = true;
    *holds = gmark_css_computed_is_initial_status(style, id, &initial) == GMARK_CSS_OK && !initial &&
        !glaypaint__is_keyword(gmark_css_computed_root(style, id), without);
    gmark_css_computed_free(style);
    if (*holds) {
      break;
    }
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__svg_blends(const GLAYPAINT_Painter * painter, GLAY_Node element, bool * blends) {
  return svg_holds(painter, element, "mix-blend-mode", "normal", blends);
}

GLAYPAINT_Result glaypaint__svg_backdrops(const GLAYPAINT_Painter * painter, GLAY_Node element, bool * backdrops) {
  return svg_holds(painter, element, "backdrop-filter", "none", backdrops);
}

/** Instance `picture` under `map` into the surface, inside `box`'s rounded edge when `clip`. */
static GLAYPAINT_Result place(const GLAYPAINT_Surface * s, const GSHSCENE_Resource * picture, GLAYPAINT_Aff map,
    const GLAYPAINT_RoundRect * box, bool clip) {
  GSHGEOM_Map m = glaypaint__aff_map(map);
  GLAYPAINT_Result r = GLAYPAINT_OK;
  GSHSCENE_Result sr;
  if (clip && (r = glaypaint__clip_round_rect(s, s->map, box)) != GLAYPAINT_OK) {
    return r;
  }
  if ((r = s->count(s->ctx)) == GLAYPAINT_OK && (sr = gshscene_list_instance(s->list, picture, &m, 0, 0.0)) != GSHSCENE_OK) {
    r = from_scene(sr);
  }
  if (clip) {
    GLAYPAINT_Result q = glaypaint__clip_pop(s);
    r = r != GLAYPAINT_OK ? r : q;
  }
  return r;
}

GLAYPAINT_Result glaypaint__embedded_natural(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, GLAY_Node element,
    const GLAYPAINT_RoundRect * box, double unit, double * width, double * height, double * ratio, bool * found) {
  const GLAYPAINT_Content * content = s->painter->content;
  const GLAY_StyledTree * tree = s->painter->tree;
  const char * name = tree && tree->html_name ? tree->html_name(tree->user, element) : NULL;
  GLAYPAINT_Frame frame;
  GVEC_Load_Options load;
  GVEC_Natural_Size size;
  GVEC_Stream * stream = NULL;
  GVEC_Doc * doc = NULL;
  GLAYPAINT_Result r;
  GVEC_Result v;
  bool framed = false;
  *found = false;
  if (!name || (strcmp(name, "object") != 0 && strcmp(name, "embed") != 0) || !is_frame(s, element) || !(box->r.w > 0 && box->r.h > 0) ||
      !(unit > 0)) {
    return GLAYPAINT_OK;
  }
  memset(&frame, 0, sizeof frame);
  frame.size = sizeof frame;
  if ((r = content->frame(content->user, element, box->r.w / unit, box->r.h / unit, unit, &frame, &framed)) != GLAYPAINT_OK || !framed ||
      !frame.svg) {
    return r;
  }
  load_options(style, box->r.w / unit, box->r.h / unit, &load);
  load.fragment = frame.svg_fragment;
  if (gvec_stream_create_memory(frame.svg, frame.svg_length, &stream) != GVEC_OK) {
    return GLAYPAINT_ERR_OOM;
  }
  /* A document that cannot be read has no natural size; drawing it says what is wrong with it. */
  v = gvec_doc_load(stream, &load, NULL, &doc);
  if (v == GVEC_OK) {
    v = gvec_doc_natural_size(doc, &size);
  }
  if (v == GVEC_OK) {
    *width = size.has_width ? size.width : 0;
    *height = size.has_height ? size.height : 0;
    *ratio = size.ratio;
    *found = true;
  }
  gvec_doc_free(doc);
  gvec_stream_destroy(stream);
  return v == GVEC_ERR_OOM || v == GVEC_ERR_LIMIT ? from_vector(v) : GLAYPAINT_OK;
}

/** Note the picture of a document that is not of this one's origin: no reference filter is to read it (shield.h). */
static GLAYPAINT_Result keep_foreign(const GLAYPAINT_Surface * s, const GLAYPAINT_Frame * frame, const GSHSCENE_Resource * picture) {
  return frame->same_origin || !s->painter->shield ? GLAYPAINT_OK : glaypaint__shield_foreign(&s->painter->allocator, s->painter->shield, picture);
}

/**
 * Fill a frame's content box with the `Canvas` color of the scheme of its document's root; `style` is what the platform's system colors
 * are asked with.
 */
static GLAYPAINT_Result opaque_canvas(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, bool root_dark,
    const GLAYPAINT_RoundRect * box, const GLAYPAINT_RoundRect * clip) {
  double rgba[4];
  GLAYPAINT_Result r;
  if (!glaypaint__system_color(s->painter, style, "Canvas", root_dark, rgba)) {
    return GLAYPAINT_OK;
  }
  if ((r = glaypaint__clip_round_rect(s, s->map, clip)) != GLAYPAINT_OK) {
    return r;
  }
  r = glaypaint__fill_rect(s, s->map, box->r, rgba);
  {
    const GLAYPAINT_Result q = glaypaint__clip_pop(s);
    return r != GLAYPAINT_OK ? r : q;
  }
}

/**
 * Where the color scheme of a frame's root element is not the embedding element's, the frame's canvas is opaque, of the `Canvas`
 * color of the root's (CSS Color Adjust 1, "Color Scheme Effects"): fill the content box with it, under the document.
 */
static GLAYPAINT_Result frame_canvas(const GLAYPAINT_Surface * s, const GLAYPAINT_Frame * frame, bool dark, const GLAYPAINT_RoundRect * box,
    const GLAYPAINT_RoundRect * clip) {
  const GLAY_StyledTree * tree = frame->tree;
  GMARK_CSS_Computed_Style * style = NULL;
  GLAY_Error error;
  uint64_t version;
  bool root_dark;
  GLAYPAINT_Result r;
  memset(&error, 0, sizeof error);
  if (!tree || !tree->style || !tree->root) {
    return GLAYPAINT_OK;
  }
  const GLAY_Result styled = tree->style(tree->user, tree->root(tree->user), GLAY_PSEUDO_NONE, &style, &version, &error);
  if (styled != GLAY_OK || !style) {
    return styled == GLAY_ERR_OOM ? GLAYPAINT_ERR_OOM : styled == GLAY_ERR_LIMIT ? GLAYPAINT_ERR_LIMIT : GLAYPAINT_OK;
  }
  root_dark = glaypaint__dark(style);
  r = root_dark != dark ? opaque_canvas(s, style, root_dark, box, clip) : GLAYPAINT_OK;
  gmark_css_computed_free(style);
  return r;
}

static GLAYPAINT_Result draw_frame(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, GLAY_Node element,
    const GLAYPAINT_RoundRect * box, const GLAYPAINT_RoundRect * clip, double unit) {
  const GLAYPAINT_Content * content = s->painter->content;
  const GSHSCENE_Resource * picture = NULL;
  GLAYPAINT_Frame frame;
  GLAYPAINT_Result r;
  bool found = false;
  memset(&frame, 0, sizeof frame);
  frame.size = sizeof frame;
  frame.dark = style && glaypaint__dark(style);
  const bool dark = frame.dark; /* the embedding element's color scheme */
  if ((r = content->frame(content->user, element, box->r.w / unit, box->r.h / unit, unit, &frame, &found)) != GLAYPAINT_OK) {
    return r;
  }
  if (found && frame.svg) {
    const GLAY_StyledTree * tree = s->painter->tree;
    const char * const name = tree->html_name(tree->user, element); /* is_frame() asked for it */
    const Shown shown = strcmp(name, "frame") == 0 || strcmp(name, "iframe") == 0 ? SHOWN_FRAMED : SHOWN_FILLING;
    bool root_dark = false;
    if ((r = load_and_lower(s, style, frame.svg, frame.svg_length, frame.svg_fragment, NULL, shown, box->r.w / unit, box->r.h / unit, &picture,
             &root_dark)) != GLAYPAINT_OK || !picture) {
      return r;
    }
    /* Under forced colors the document would be shown in the embedding one's palette, so the two schemes are one. */
    if ((r = keep_foreign(s, &frame, picture)) == GLAYPAINT_OK && root_dark != dark && !(style && gmark_css_computed_forced_colors(style))) {
      r = opaque_canvas(s, style, root_dark, box, clip);
    }
    if (r == GLAYPAINT_OK) {
      r = place(s, picture,
          glaypaint__aff_compose(s->map,
              glaypaint__aff_compose(glaypaint__aff_translate(box->r.x, box->r.y), glaypaint__aff_scale(unit, unit))),
          clip, true);
    }
    gshscene_resource_release(picture);
    return r;
  }
  if (!found || !frame.context || !frame.result || !frame.environment) {
    return glaypaint_report_note(s->report, GLAYPAINT_DIAGNOSTIC_MISSING, 0, "the content table has no document for a frame");
  }
  if ((r = paint_layout(s, frame.tree, false, frame.context, frame.result, frame.environment, &picture)) != GLAYPAINT_OK || !picture) {
    return r;
  }
  if ((r = keep_foreign(s, &frame, picture)) == GLAYPAINT_OK && (r = frame_canvas(s, &frame, dark, box, clip)) == GLAYPAINT_OK) {
    r = place(s, picture, glaypaint__aff_compose(s->map, glaypaint__aff_translate(box->r.x, box->r.y)), clip, true);
  }
  gshscene_resource_release(picture);
  return r;
}

GLAYPAINT_Result glaypaint__draw_nested(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, GLAY_Node element,
    const GLAYPAINT_RoundRect * box, const GLAYPAINT_RoundRect * clip_box, double zoom) {
  const GMARK_Tree_Node * node = node_of(s, element);
  double unit = zoom;
  GVEC_Load_Options load;
  GVEC_Lower_Options lower;
  GVEC_Diagnostics diagnostics;
  GLAYPAINT_SvgHost host;
  GVEC_Doc * doc = NULL;
  GMARK_Tree_Document * joined = NULL;
  const GSHSCENE_Resource * picture = NULL;
  GLAYPAINT_Result r;
  GVEC_Result v;
  bool clip;
  if (!(box->r.w > 0 && box->r.h > 0) || !(unit > 0)) {
    return GLAYPAINT_OK;
  }
  if (!node || !is_svg(node, "svg")) {
    const char * const name = s->painter->tree && s->painter->tree->html_name ? s->painter->tree->html_name(s->painter->tree->user, element) : NULL;
    if (name && strcmp(name, "frame") == 0) {
      /* "A frame's document fits the whole cell", whatever its CSS borders and padding (HTML, "Frames and framesets"). */
      GLAYPAINT_RoundRect cell;
      glaypaint__box_edge(s, g, 0, &cell);
      return draw_frame(s, g->style, element, &cell, &cell, unit);
    }
    return draw_frame(s, g->style, element, box, clip_box, unit);
  }
  load_options(g->style, box->r.w / unit, box->r.h / unit, &load);
  memset(&lower, 0, sizeof lower);
  if ((r = glaypaint__svg_options(&host, s, &load, &lower, true)) != GLAYPAINT_OK) {
    glaypaint__svg_host_clear(&host);
    return r;
  }
  if (s->env) {
    load.unit_viewport_width = glay_unit_to_px(s->env->viewport_width); /* `vw` in the drawing is the page's */
    load.unit_viewport_height = glay_unit_to_px(s->env->viewport_height);
  }
  host.viewport_width = load.viewport_width;
  host.viewport_height = load.viewport_height;
  gvec_diagnostics_init(&diagnostics, NULL);
  if ((r = glaypaint__svg_join(s->painter, &host, node, &joined)) != GLAYPAINT_OK) {
    gvec_diagnostics_destroy(&diagnostics);
    glaypaint__svg_host_clear(&host);
    return r;
  }
  v = gvec_doc_load_tree(joined ? gmark_tree_document_element(joined) : node, &load, &diagnostics, &doc);
  if (v == GVEC_OK) {
    r = lower_document(s, &host, doc, &lower, &diagnostics, &picture);
  }
  else {
    r = from_vector(v);
  }
  if (r == GLAYPAINT_OK && picture) {
    GLAYPAINT_RoundRect cut;
    if ((r = glaypaint__replaced_clip(s, g, &cut, &clip)) == GLAYPAINT_OK) {
      r = place(s, picture,
          glaypaint__aff_compose(s->map,
              glaypaint__aff_compose(glaypaint__aff_translate(box->r.x, box->r.y), glaypaint__aff_scale(unit, unit))),
          &cut, clip);
    }
  }
  if (picture) {
    gshscene_resource_release(picture);
  }
  gvec_doc_free(doc);
  if (joined) {
    gmark_tree_document_free(joined);
  }
  gvec_diagnostics_destroy(&diagnostics);
  glaypaint__svg_host_clear(&host);
  return r;
}
