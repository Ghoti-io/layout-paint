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
 * What the renderer of the pixel gate tells layout and the painter of how the page is viewed: where its scroll
 * containers are scrolled to (`<meta name="scroll" content="ID X Y">`, as the driver that photographs the case scrolls
 * it, ID being `(viewport)` for the viewport) and how thick the platform's scrollbars are (the browser the case is
 * recorded in, PROBES.md section 6). Included by render.c; nothing here is shared with any other file.
 *
 * Offsets are those of CSSOM View's `scrollLeft` and `scrollTop`, physical, which the painter's view source says
 * logically: in a right-to-left or vertical-rl box they are negative.
 */

#ifndef GHOTI_IO_GLAYPAINT_RENDER_VIEW_H
#define GHOTI_IO_GLAYPAINT_RENDER_VIEW_H

enum { RV_MAX_SCROLLS = 16 };

typedef struct RvScroll {
  const GMARK_Tree_Node * node; ///< The scroll container's element; the root element for the viewport.
  long x, y;                    ///< As declared, physical CSS px.
  GLAY_Unit inline_offset, block_offset; ///< The same position as the view source says it, once a layout gave the flow.
} RvScroll;

static RvScroll g_rv_scrolls[RV_MAX_SCROLLS];
static size_t g_rv_scroll_count;
/** Whether the view source says the declared positions (the page after the scrolling), or none (the page as it was laid out). */
static bool g_rv_live;
/** Whether the case is laid out again at its positions (`scroll-layout` is `after`), as a page is that re-lays out when it scrolls. */
static bool g_rv_layout_after;

static GMARK_Tree_Node * rv_next(GMARK_Tree_Node * n) {
  GMARK_Tree_Node * next = gmark_tree_node_first_child(n);
  while (!next && n) {
    next = gmark_tree_node_next_sibling(n);
    if (!next) {
      n = gmark_tree_node_parent(n);
    }
  }
  return next;
}

static GMARK_Tree_Node * rv_element_by_id(GMARK_Tree_Document * markup, const char * id, size_t length) {
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = rv_next(n)) {
    GMARK_Tree_Attribute a;
    if (gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT && gmark_tree_element_get_attribute(n, NULL, "id", &a) &&
        a.value_length == length && memcmp(a.value, id, length) == 0) {
      return n;
    }
  }
  return NULL;
}

static GMARK_Tree_Node * rv_root_element(GMARK_Tree_Document * markup) {
  for (GMARK_Tree_Node * n = gmark_tree_node_first_child(gmark_tree_document_root(markup)); n; n = gmark_tree_node_next_sibling(n)) {
    if (gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT) {
      return n;
    }
  }
  return NULL;
}

/** Read every `scroll` declaration of the case. */
static void rv_read_scrolls(GMARK_Tree_Document * markup, const char * file) {
  g_rv_scroll_count = 0;
  g_rv_layout_after = false;
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = rv_next(n)) {
    GMARK_Tree_Attribute name, content;
    const char * local;
    char text[160], id[64];
    long x, y;
    RvScroll * sc;
    if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
      continue;
    }
    local = gmark_tree_element_local_name(n);
    if (!local || strcmp(local, "meta") != 0 || !gmark_tree_element_get_attribute(n, NULL, "name", &name) ||
        !gmark_tree_element_get_attribute(n, NULL, "content", &content)) {
      continue;
    }
    if (name.value_length == 13 && memcmp(name.value, "scroll-layout", 13) == 0) {
      g_rv_layout_after = content.value_length == 5 && memcmp(content.value, "after", 5) == 0;
      continue;
    }
    if (name.value_length != 6 || memcmp(name.value, "scroll", 6) != 0) {
      continue;
    }
    if (content.value_length >= sizeof text) {
      die("a scroll declaration is too long", file);
    }
    memcpy(text, content.value, content.value_length);
    text[content.value_length] = '\0';
    if (sscanf(text, "%63s %ld %ld", id, &x, &y) != 3 || labs(x) > 1000000 || labs(y) > 1000000 ||
        g_rv_scroll_count == RV_MAX_SCROLLS) {
      die("not a scroll declaration", file);
    }
    sc = &g_rv_scrolls[g_rv_scroll_count];
    memset(sc, 0, sizeof *sc);
    sc->node = strcmp(id, "(viewport)") == 0 ? rv_root_element(markup) : rv_element_by_id(markup, id, strlen(id));
    if (!sc->node) {
      die("a scroll declaration names no element", file);
    }
    sc->x = x;
    sc->y = y;
    g_rv_scroll_count++;
  }
}

/** The view source's answer for a scroll container: the declared position, or none (the initial one). */
static bool rv_state(void * user, const void * element, int pseudo, GLAY_ScrollState * out) {
  (void)user;
  if (pseudo != GLAY_PSEUDO_NONE || !g_rv_live) {
    return false;
  }
  for (size_t i = 0; i < g_rv_scroll_count; i++) {
    if ((const void *)g_rv_scrolls[i].node == element) {
      out->inline_offset = g_rv_scrolls[i].inline_offset;
      out->block_offset = g_rv_scrolls[i].block_offset;
      return true;
    }
  }
  return false;
}

/**
 * Say each declared position in the flow of its scroll container, which a layout has now given it: the container's
 * fragment is found from the paint list's scroll nodes (the viewport's, whose box has no element, stands for the
 * root element). Offsets are not held to a range here: the painter holds them, and a case that scrolls past the end
 * is how that is tested. Returns whether any position was declared, so that layout is to be run again.
 */
static bool rv_resolve(GLAY_Context * context, const GLAY_LayoutResult * result, const char * file) {
  GLAY_PaintList * list = NULL;
  GLAY_Error error;
  const double ratio = glay_layout_result_device_pixel_ratio(result);
  memset(&error, 0, sizeof error);
  if (!g_rv_scroll_count) {
    return false;
  }
  if (glay_context_paint_list(context, result, &list, &error) != GLAY_OK) {
    die(file, error.message);
  }
  for (size_t i = 0; i < glay_paint_list_node_count(list); i++) {
    const GLAY_PaintNode * k = glay_paint_list_node(list, i);
    const GLAY_Box * box;
    GLAY_Node element = NULL;
    const GMARK_CSS_Flow * flow;
    GMARK_CSS_Side is, bs;
    bool horizontal, inline_reversed, block_reversed, clamped = false;
    if (k->kind != GLAY_PAINT_NODE_SCROLL || !k->fragment || !(box = glay_fragment_box(k->fragment)) ||
        !(flow = glay_fragment_flow(k->fragment))) {
      continue;
    }
    if (glay_context_box_element(context, box, &element) != GLAY_OK || !element) {
      /* The viewport's box: the declaration of the root element. */
      element = NULL;
      for (const GLAY_Box * c = glay_box_first_child(box); c && !element; c = glay_box_next_sibling(c)) {
        if (!glay_box_anonymous(c) && glay_context_box_element(context, c, &element) != GLAY_OK) {
          element = NULL;
        }
      }
    }
    is = gmark_css_flow_inline_side(flow, true);
    bs = gmark_css_flow_block_side(flow, true);
    horizontal = glay_flow_inline_is_horizontal(flow);
    inline_reversed = is == GMARK_CSS_SIDE_LEFT || is == GMARK_CSS_SIDE_TOP;
    block_reversed = bs == GMARK_CSS_SIDE_LEFT || bs == GMARK_CSS_SIDE_TOP;
    for (size_t s = 0; s < g_rv_scroll_count; s++) {
      RvScroll * sc = &g_rv_scrolls[s];
      long i_phys, b_phys;
      if ((const void *)sc->node != element) {
        continue;
      }
      i_phys = horizontal ? sc->x : sc->y;
      b_phys = horizontal ? sc->y : sc->x;
      sc->inline_offset = glay_unit_from_css_px((double)(inline_reversed ? -i_phys : i_phys), ratio, &clamped);
      sc->block_offset = glay_unit_from_css_px((double)(block_reversed ? -b_phys : b_phys), ratio, &clamped);
    }
  }
  glay_paint_list_destroy(list);
  return true;
}

/**
 * The thickness of a platform scrollbar in CSS px for the browser a case is recorded in, `auto` and `thin`
 * (PROBES.md section 6: Chromium 15 and 10, Firefox 12 and 6). A case with no one browser as its oracle has none: it
 * lays out with scrollbars that take no room, so it must not depend on them.
 */
static bool rv_thickness(const char * engine, double * auto_px, double * thin_px) {
  if (strcmp(engine, "chromium") == 0) {
    *auto_px = 15;
    *thin_px = 10;
    return true;
  }
  if (strcmp(engine, "firefox") == 0) {
    *auto_px = 12;
    *thin_px = 6;
    return true;
  }
  *auto_px = *thin_px = 0;
  return strcmp(engine, "none") == 0;
}

#endif // GHOTI_IO_GLAYPAINT_RENDER_VIEW_H
