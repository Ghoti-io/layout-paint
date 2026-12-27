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
 * What a case may ask of the render beyond its page, for the cases whose scrollbars are the painter's own (analytic cases):
 * `<meta name="scrollbar-thickness" content="AUTO THIN">` gives the thickness in CSS px that the environment reports for a classic
 * scrollbar and a `scrollbar-width: thin` one (0 0 is an overlay scrollbar, which takes no room), and `<meta
 * name="scrollbar-buttons" content="yes">` makes the painter draw arrow buttons at the ends of a track. Included by render.c;
 * nothing here is shared with any other file.
 */

#define RO_MAX_SETS 8
#define RO_MAX_RANGES 16

typedef struct RoOptions {
  bool thickness_set;
  double auto_px, thin_px;
  bool buttons;
  int forced;        /* 0 not in forced colors mode, 1 the light emulation theme, 2 the dark */
  bool pref_dark;    /* `<meta name="color-scheme-pref" content="dark">`: the user prefers a dark scheme */
  bool economy;      /* the output is a print without background graphics */
  bool backplate;    /* the forced colors backplate is drawn */
  bool widget;       /* the test widget painter is installed */
  bool forms;        /* the toolkit of form controls (render_forms.h), which web-platform-tests pages always have */
  bool no_requests;  /* the content table has no image_request() */
  bool no_ua;        /* the document has no style sheet of the user agent */
  uint32_t math_extensions; /* `<meta name="math-extensions" content="...">`: GLAY_ContextOptions::math_extensions */
  GLAYPAINT_HighlightSet sets[RO_MAX_SETS];
  size_t set_count;
  GLAYPAINT_HighlightRange ranges[RO_MAX_SETS][RO_MAX_RANGES];
  char names[RO_MAX_SETS][32];
  GLAYPAINT_Highlights highlights;
} RoOptions;

static RoOptions g_ro;

/* One `highlight` declaration: the set it belongs to (made on first use), and a range in it. */
static void ro_highlight(GMARK_Tree_Document * markup, const char * text, const char * file) {
  char kind[16] = "", name[32] = "", id[64] = "";
  int priority = 0;
  unsigned long from = 0, to = 0;
  int kind_code = GLAY_HIGHLIGHT_CUSTOM;
  GMARK_Tree_Node * owner;
  const GMARK_Tree_Node * node;
  char * data = NULL;
  size_t length = 0, a = 0, b = 0, k;
  if (sscanf(text, "custom %31s %d %63s %lu %lu", name, &priority, id, &from, &to) == 5) {
    strcpy(kind, "custom");
  }
  else if (sscanf(text, "%15s %63s %lu %lu", kind, id, &from, &to) == 4) {
    kind_code = strcmp(kind, "selection") == 0         ? GLAY_HIGHLIGHT_SELECTION
        : strcmp(kind, "target-text") == 0             ? GLAY_HIGHLIGHT_TARGET_TEXT
        : strcmp(kind, "search-text") == 0             ? GLAY_HIGHLIGHT_SEARCH_TEXT
        : strcmp(kind, "spelling-error") == 0          ? GLAY_HIGHLIGHT_SPELLING_ERROR
        : strcmp(kind, "grammar-error") == 0           ? GLAY_HIGHLIGHT_GRAMMAR_ERROR
                                                       : 0;
  }
  if (!kind_code) {
    die("not a highlight declaration", file);
  }
  owner = element_by_id(markup, id, strlen(id));
  node = owner ? gmark_tree_node_first_child(owner) : NULL;
  if (node && gmark_tree_node_kind(node) == GMARK_TREE_KIND_TEXT && gmark_tree_node_text_content(node, NULL, &data, &length) == GMARK_TREE_OK) {
    if (glay_text_utf16_to_utf8(data, length, from, &a) != GLAY_OK || glay_text_utf16_to_utf8(data, length, to, &b) != GLAY_OK) {
      die("a highlight range is outside its text", id);
    }
    gmark_tree_string_free(NULL, data);
  }
  else if (owner && !node && from == 0 && to == 1) {
    node = owner; /* a replaced element: the range is around the element */
    a = 0;
    b = 1;
  }
  else {
    die("a highlight names an element with no text node", id);
  }
  for (k = 0; k < g_ro.set_count; k++) {
    GLAYPAINT_HighlightSet * set = &g_ro.sets[k];
    if (set->kind == kind_code && (kind_code != GLAY_HIGHLIGHT_CUSTOM || strcmp(g_ro.names[k], name) == 0)) {
      break;
    }
  }
  if (k == g_ro.set_count) {
    if (k == RO_MAX_SETS) {
      die("too many highlights", file);
    }
    g_ro.set_count++;
    g_ro.sets[k].kind = kind_code;
    g_ro.sets[k].priority = priority;
    if (kind_code == GLAY_HIGHLIGHT_CUSTOM) {
      strcpy(g_ro.names[k], name);
      g_ro.sets[k].name = g_ro.names[k];
      g_ro.sets[k].name_length = strlen(name);
    }
    g_ro.sets[k].ranges = g_ro.ranges[k];
  }
  if (g_ro.sets[k].range_count == RO_MAX_RANGES) {
    die("too many ranges in a highlight", file);
  }
  g_ro.ranges[k][g_ro.sets[k].range_count].node = node;
  g_ro.ranges[k][g_ro.sets[k].range_count].start = a;
  g_ro.ranges[k][g_ro.sets[k].range_count].end = b;
  g_ro.sets[k].range_count++;
  g_ro.highlights.size = sizeof g_ro.highlights;
  g_ro.highlights.sets = g_ro.sets;
  g_ro.highlights.set_count = g_ro.set_count;
}

static void ro_read(GMARK_Tree_Document * markup, const char * file) {
  memset(&g_ro, 0, sizeof g_ro);
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = rv_next(n)) {
    GMARK_Tree_Attribute name, content;
    const char * local;
    char text[64];
    if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
      continue;
    }
    local = gmark_tree_element_local_name(n);
    if (!local || strcmp(local, "meta") != 0 || !gmark_tree_element_get_attribute(n, NULL, "name", &name) ||
        !gmark_tree_element_get_attribute(n, NULL, "content", &content)) {
      continue;
    }
    if (content.value_length >= sizeof text) {
      continue; /* no declaration of these is that long; the checker reads the others */
    }
    memcpy(text, content.value, content.value_length);
    text[content.value_length] = '\0';
    if (name.value_length == 19 && memcmp(name.value, "scrollbar-thickness", 19) == 0) {
      if (sscanf(text, "%lf %lf", &g_ro.auto_px, &g_ro.thin_px) != 2 || g_ro.auto_px < 0 || g_ro.thin_px < 0 || g_ro.auto_px > 64 ||
          g_ro.thin_px > 64) {
        die("not a scrollbar-thickness declaration", file);
      }
      g_ro.thickness_set = true;
    }
    else if (name.value_length == 17 && memcmp(name.value, "scrollbar-buttons", 17) == 0) {
      g_ro.buttons = strcmp(text, "yes") == 0;
    }
    else if (name.value_length == 13 && memcmp(name.value, "forced-colors", 13) == 0) {
      g_ro.forced = strcmp(text, "dark") == 0 ? 2 : 1;
    }
    else if (name.value_length == 17 && memcmp(name.value, "color-scheme-pref", 17) == 0) {
      g_ro.pref_dark = true;
    }
    else if (name.value_length == 13 && memcmp(name.value, "print-economy", 13) == 0) {
      g_ro.economy = true;
    }
    else if (name.value_length == 16 && memcmp(name.value, "forced-backplate", 16) == 0) {
      g_ro.backplate = true;
    }
    else if (name.value_length == 14 && memcmp(name.value, "widget-painter", 14) == 0) {
      g_ro.widget = true;
    }
    else if (name.value_length == 13 && memcmp(name.value, "form-controls", 13) == 0) {
      g_ro.forms = true;
    }
    else if (name.value_length == 16 && memcmp(name.value, "no-image-request", 16) == 0) {
      g_ro.no_requests = true;
    }
    else if (name.value_length == 16 && memcmp(name.value, "user-agent-sheet", 16) == 0) {
      g_ro.no_ua = true;
    }
    else if (name.value_length == 15 && memcmp(name.value, "math-extensions", 15) == 0) {
      if (strcmp(text, "menclose") == 0) {
        g_ro.math_extensions |= GLAY_MATH_EXTENSION_MENCLOSE;
      }
      else if (strcmp(text, "elementary") == 0) {
        g_ro.math_extensions |= GLAY_MATH_EXTENSION_ELEMENTARY;
      }
      else if (strcmp(text, "linebreak") == 0) {
        g_ro.math_extensions |= GLAY_MATH_EXTENSION_LINEBREAK;
      }
      else {
        die("not a math-extensions declaration", file);
      }
    }
    else if (name.value_length == 9 && memcmp(name.value, "highlight", 9) == 0) {
      ro_highlight(markup, text, file);
    }
  }
}
