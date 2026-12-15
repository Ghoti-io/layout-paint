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

typedef struct RoOptions {
  bool thickness_set;
  double auto_px, thin_px;
  bool buttons;
} RoOptions;

static RoOptions g_ro;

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
  }
}
