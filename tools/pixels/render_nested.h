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

/*
 * What the harness answers for the documents inside a page: the markup node of a styled node, the fonts of SVG text, the
 * layout context of a `foreignObject`'s content and the document of an `iframe` (its `srcdoc`), `object` or `embed`. Included by
 * render.c; nothing here is shared with any other file.
 */

#include <ghoti.io/font/discover.h>
#include <ghoti.io/vector/fonts.h>

#define RN_MAX 32

static const GLAY_Environment * g_rn_env;

static struct {
  GLAY_MarkupTreeOptions page;   ///< What the page's adapter was made with.
  GLAY_ContextOptions context;
  GLAY_MarkupTree * foreign[RN_MAX];
  const GMARK_Tree_Node * foreign_root[RN_MAX];
  size_t foreign_count;
  GFNT_FontSet * set;
  GVEC_Fonts * fonts;
} g_rn;

static const GMARK_Tree_Node * rn_element_node(void * user, GLAY_Node node) {
  (void)user;
  return (const GMARK_Tree_Node *)node;
}

/** The conditions a document's media queries are asked under: those of its own viewport and ratio, in `env`. The document retains them. */
static GMARK_CSS_Conditions * rn_conditions(const GMARK_CSS_Registry * registry, const GMARK_CSS_Environment * env) {
  GMARK_CSS_Media_Environment media = gmark_css_media_environment_default(env);
  GMARK_CSS_Conditions_Options options = gmark_css_conditions_options_default();
  GMARK_CSS_Conditions * conditions = NULL;
  media.scripting = GMARK_CSS_MQ_SCRIPTING_NONE; /* no script runs here, and `noscript` is parsed and shown as it is then */
  options.media = &media;
  options.policy = &g_wf_policy;
  if (gmark_css_conditions_new(registry, &options, &conditions) != GMARK_CSS_OK) {
    die("the media environment", NULL);
  }
  return conditions;
}

/* The documents inside the page: those of frames, and the copies of SVG documents whose `foreignObject`s are styled. */
static struct {
  GMARK_Tree_Document * markup;
  GMARK_CSS_Markup_Adapter * css;
  GMARK_CSS_Element_Interface elements;
  GMARK_CSSOM_Document * doc;
  GMARK_CSSOM_Markup_Binding * binding;
  GLAY_MarkupTree * adapter;
  GLAY_Context * context;
  GLAY_LayoutResult * result;
  GLAY_Environment env;
  WebFonts web;
  GLAY_Fonts fonts;
  GLAY_FontMetrics * metrics;
  GMARK_CSS_Environment cenv;
  GLAY_ContextOptions options;
  GLAY_ViewSource view;
  const void * scrolled; ///< The root element, when the document is scrolled to what its URL names; else NULL.
  GLAY_Unit scroll;      ///< How far, down.
  char dir[sizeof g_wpt_dir]; ///< What the document's relative URLs are beside.
} g_rf[RN_MAX];
static size_t g_rf_count;

static struct {
  GMARK_CSSOM_Config config;
} g_rf_template;

/* Every element of a framed document is on the screen, as on_screen() has those of the page. */
static bool rn_relevant(void * user, const void * element, int pseudo) {
  (void)user;
  (void)element;
  (void)pseudo;
  return true;
}

static bool rn_scrolled(void * user, const void * element, int pseudo, GLAY_ScrollState * out) {
  const size_t i = (size_t)((char *)user - (char *)0) - 1;
  if (pseudo != GLAY_PSEUDO_NONE || element != g_rf[i].scrolled) {
    return false;
  }
  out->inline_offset = glay_unit_from_raw(0, NULL);
  out->block_offset = g_rf[i].scroll;
  return true;
}

/** Whether the URL of a frame is of the page's own origin, as the web platform tests' server has it: one with no authority, or with the main
    host and the main port. */
static bool rn_same_url(const char * url, size_t length) {
  static const char * const hosts[] = {"{{host}}", "{{hosts[][]}}", "{{location[host]}}", "{{location[hostname]}}"};
  static const char * const ports[] = {"", ":{{ports[http][0]}}", ":{{ports[https][0]}}", ":{{location[port]}}"};
  size_t at = 0;
  if (length >= 5 && memcmp(url, "data:", 5) == 0) {
    return false;
  }
  if (length >= 5 && memcmp(url, "http:", 5) == 0) {
    at = 5;
  }
  else if (length >= 6 && memcmp(url, "https:", 6) == 0) {
    at = 6;
  }
  if (length - at < 2 || url[at] != '/' || url[at + 1] != '/') {
    return true;
  }
  at += 2;
  for (size_t h = 0; h < sizeof hosts / sizeof *hosts; h++) {
    const size_t n = strlen(hosts[h]);
    if (length - at < n || memcmp(url + at, hosts[h], n) != 0) {
      continue;
    }
    for (size_t p = 0; p < sizeof ports / sizeof *ports; p++) {
      const size_t m = strlen(ports[p]), end = at + n + m;
      if (end <= length && memcmp(url + at + n, ports[p], m) == 0 &&
          (end == length || url[end] == '/' || (end + 2 <= length && memcmp(url + end, "{{", 2) == 0))) {
        return true;
      }
    }
  }
  return false;
}

/** Whether the document `element` shows may be read by the one that holds it: not sandboxed away from its origin, nor from another. */
static bool rn_same_origin(const GMARK_Tree_Node * element) {
  GMARK_Tree_Attribute a;
  const char * url;
  size_t length = 0;
  if (gmark_tree_element_get_attribute(element, NULL, "sandbox", &a)) {
    static const char word[] = "allow-same-origin";
    bool allowed = false;
    for (size_t i = 0; i + sizeof word - 1 <= a.value_length; i++) {
      allowed = allowed || memcmp(a.value + i, word, sizeof word - 1) == 0;
    }
    if (!allowed) {
      return false;
    }
  }
  if (gmark_tree_element_get_attribute(element, NULL, "srcdoc", &a) && strcmp(gmark_tree_element_local_name(element), "iframe") == 0) {
    return true;
  }
  url = ri_source(element, &length);
  return !url || rn_same_url(url, length);
}

bool glaypaint__read_length(const GMARK_CSS_Value * v, double zoom, double basis, double * out);
bool glaypaint__is_keyword(const GMARK_CSS_Value * v, const char * word);

/** A side's `scroll-margin` or `scroll-padding` of `element` in framed document `i`, in px; a percentage is of `basis`. */
static double rn_length(size_t i, GLAY_Node element, const char * name, double basis) {
  const GLAY_StyledTree * tree = g_rf[i].options.tree;
  GMARK_CSS_Computed_Style * style = NULL;
  GLAY_Error error;
  uint64_t version;
  double px = 0;
  const GMARK_CSS_Property_Id id = gmark_css_registry_find_property(g_rf_template.config.registry, name, strlen(name));
  memset(&error, 0, sizeof error);
  if (id && tree->style(tree->user, element, GLAY_PSEUDO_NONE, &style, &version, &error) == GLAY_OK && style) {
    if (!glaypaint__read_length(gmark_css_computed_root(style, id), 1, basis, &px)) {
      px = 0; /* `auto` */
    }
    gmark_css_computed_free(style);
  }
  return px;
}

/** `scroll-snap-align` of `element` in the block axis: the first keyword. */
static int rn_align(size_t i, GLAY_Node element) {
  const GLAY_StyledTree * tree = g_rf[i].options.tree;
  GMARK_CSS_Computed_Style * style = NULL;
  GLAY_Error error;
  uint64_t version;
  int align = 0;
  const GMARK_CSS_Property_Id id = gmark_css_registry_find_property(g_rf_template.config.registry, "scroll-snap-align", 17);
  memset(&error, 0, sizeof error);
  if (id && tree->style(tree->user, element, GLAY_PSEUDO_NONE, &style, &version, &error) == GLAY_OK && style) {
    const GMARK_CSS_Value * v = gmark_css_computed_root(style, id);
    if (v && v->kind == GMARK_CSS_VAL_LIST && v->child_count) {
      v = &v->children[0];
    }
    if (v) {
      align = glaypaint__is_keyword(v, "center") ? 1 : glaypaint__is_keyword(v, "end") ? 2 : 0;
    }
    gmark_css_computed_free(style);
  }
  return align;
}

/**
 * Scroll framed document `i` to the element whose id is its URL's fragment, as a browser does when it loads it (CSSOM View,
 * "scroll a target into view", in a horizontal writing mode's block axis; CSS Scroll Snap 1 gives the margins, the padding and the alignment).
 */
static void rn_scroll_to(size_t i, const char * id, size_t length, double height) {
  GMARK_Tree_Node * target = rv_element_by_id(g_rf[i].markup, id, length), * root = rv_root_element(g_rf[i].markup);
  GLAY_PaintList * list = NULL;
  GLAY_Error error;
  memset(&error, 0, sizeof error);
  if (!target || !root || glay_context_paint_list(g_rf[i].context, g_rf[i].result, &list, &error) != GLAY_OK) {
    return;
  }
  for (size_t k = 0; k < glay_paint_list_count(list); k++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, k);
    GLAY_Node element = NULL;
    double top, bottom, from, to, at;
    bool clamped = false;
    int align;
    if (!it->box || glay_context_box_element(g_rf[i].context, it->box, &element) != GLAY_OK || element != (GLAY_Node)target) {
      continue;
    }
    top = glay_unit_to_px(it->rect.y) - rn_length(i, element, "scroll-margin-top", height);
    bottom = glay_unit_to_px(it->rect.y) + glay_unit_to_px(it->rect.height) + rn_length(i, element, "scroll-margin-bottom", height);
    from = rn_length(i, (GLAY_Node)root, "scroll-padding-top", height);
    to = height - rn_length(i, (GLAY_Node)root, "scroll-padding-bottom", height);
    align = rn_align(i, element);
    at = align == 1 ? (top + bottom - from - to) / 2 : align == 2 ? bottom - to : top - from;
    if (at > 0) {
      g_rf[i].scrolled = root;
      g_rf[i].scroll = glay_unit_from_css_px(at, 1.0, &clamped);
    }
    break;
  }
  glay_paint_list_destroy(list);
}

/** Styles a document of its own, in a viewport of its own, whose tree this owns from here on; `root` is the element its layout starts at, or NULL;
    `base` is the file it was read from, which its relative URLs are beside, or NULL. The index in `g_rf`. */
static size_t rn_document(GMARK_Tree_Document * markup, const GMARK_Tree_Node * root, const char * base, double width, double height, double ratio,
    int dark, GLAY_ContextOptions * out) {
  GMARK_CSS_Selector_Match_Options mo;
  GMARK_CSSOM_Config config = g_rf_template.config;
  GMARK_CSSOM_Markup_Options bo = gmark_cssom_markup_options_default();
  GLAY_MarkupTreeOptions to;
  GLAY_ContextOptions co = g_rn.context;
  GLAY_Error error;
  bool clamped = false;
  size_t i = g_rf_count;
  GMARK_CSS_Conditions * conditions;
  if (i == RN_MAX) {
    die("the case has more documents inside it than render keeps", NULL);
  }
  g_rf_count++;
  memset(&error, 0, sizeof error);
  bo.shadow_trees = true;
  g_rf[i].markup = markup;
  if (gmark_css_markup_adapter_new(g_rf[i].markup, NULL, &g_rf[i].css) != GMARK_CSS_OK) {
    die("a srcdoc cannot be read", NULL);
  }
  mo = gmark_css_markup_match_options(g_rf[i].css);
  g_rf[i].elements = *gmark_css_markup_interface(g_rf[i].css);
  /* The document's own viewport, ratio and fonts. */
  g_rf[i].cenv = *g_rf_template.config.environment;
  g_rf[i].cenv.device_pixel_ratio = ratio;
  g_rf[i].cenv.small_viewport.width = g_rf[i].cenv.large_viewport.width = g_rf[i].cenv.dynamic_viewport.width = width;
  g_rf[i].cenv.small_viewport.height = g_rf[i].cenv.large_viewport.height = g_rf[i].cenv.dynamic_viewport.height = height;
  g_rf[i].cenv.user = NULL; /* the page's metrics */
  g_rf[i].cenv.page_color_schemes = gmark_css_markup_page_color_schemes(g_rf[i].css); /* its own `meta`, not the page's */
  if (dark >= 0) { /* the embedding element's color scheme is the document's preferred one */
    g_rf[i].cenv.color_scheme = dark ? GMARK_CSS_SCHEME_DARK : GMARK_CSS_SCHEME_LIGHT;
    g_rf[i].cenv.system_color_palette = g_rf[i].cenv.system_color_palette || dark;
  }
  memcpy(g_rf[i].dir, g_wpt_dir, sizeof g_rf[i].dir);
  if (base) {
    g_rf[i].cenv.base_url = base;
    bo.base_url = base;
    bo.link = rs_link;
  }
  g_rf[i].fonts = *co.fonts;
  g_rf[i].fonts.user = &g_rf[i].web;
  if (glay_font_metrics_create(&g_rf[i].fonts, NULL, &g_rf[i].metrics, &error) != GLAY_OK ||
      glay_font_metrics_environment(g_rf[i].metrics, &g_rf[i].cenv, &error) != GLAY_OK) {
    die("the fonts of a srcdoc", error.message);
  }
  config.environment = &g_rf[i].cenv;
  config.conditions = conditions = rn_conditions(config.registry, &g_rf[i].cenv);
  config.element_interface = &g_rf[i].elements;
  config.match_options = &mo;
  config.tree_version_user = g_rf[i].markup;
  if (gmark_cssom_document_new(&config, &g_rf[i].doc) != GMARK_CSS_OK ||
      gmark_cssom_document_register_html_ua_sheet(g_rf[i].doc, GMARK_CSS_HTML_UA_STANDARD, NULL, NULL) != GMARK_CSS_OK ||
      gmark_cssom_document_register_html_ua_sheet(g_rf[i].doc, GMARK_CSS_HTML_UA_CSS_MODULES, NULL, NULL) != GMARK_CSS_OK ||
      (gmark_tree_document_mode(markup) == GMARK_TREE_MODE_QUIRKS &&
          gmark_cssom_document_register_html_ua_sheet(g_rf[i].doc, GMARK_CSS_HTML_UA_QUIRKS, NULL, NULL) != GMARK_CSS_OK) ||
      gmark_cssom_document_register_html_presentational_hints(g_rf[i].doc, NULL, NULL) != GMARK_CSS_OK ||
        gmark_cssom_document_register_mathml_presentational_hints(g_rf[i].doc, NULL) != GMARK_CSS_OK ||
      gmark_cssom_markup_binding_new(g_rf[i].doc, gmark_cssom_document_scope(g_rf[i].doc), g_rf[i].markup, &bo, &g_rf[i].binding) != GMARK_CSS_OK ||
      gmark_cssom_markup_sync(g_rf[i].binding, NULL) != GMARK_CSS_OK) {
    die("the styles of a srcdoc", NULL);
  }
  gmark_css_conditions_free(conditions);
  wf_open(&g_rf[i].web, g_rf[i].doc, g_case_path);
  co.fonts = &g_rf[i].fonts;
  co.font_metrics = g_rf[i].metrics;
  to = glay_markup_tree_options_default();
  to.document = g_rf[i].doc;
  to.tree = g_rf[i].markup;
  to.root = root;
  to.replaced = &ri_replaced;
  to.html_rendering = &ri_html_rendering;
  to.image = &ri_image;
  to.image_alpha = &ra_image_alpha;
  to.image_alpha_user = &g_rf[i].adapter;
  if (glay_markup_tree_create(&to, &g_rf[i].adapter, &error) != GLAY_OK) {
    die("the adapter of a srcdoc", error.message);
  }
  co.tree = glay_markup_tree_interface(g_rf[i].adapter);
  memset(&g_rf[i].env, 0, sizeof g_rf[i].env);
  g_rf[i].env = *g_rn_env;
  g_rf[i].view.size = sizeof g_rf[i].view;
  g_rf[i].view.user = (char *)0 + i + 1;
  g_rf[i].view.relevant = rn_relevant;
  g_rf[i].view.state = rn_scrolled;
  g_rf[i].scrolled = NULL;
  g_rf[i].env.view = &g_rf[i].view;
  g_rf[i].env.device_pixel_ratio = ratio;
  g_rf[i].env.viewport_width = glay_unit_from_raw((int64_t)(width * 64), &clamped);
  g_rf[i].env.viewport_height = glay_unit_from_raw((int64_t)(height * 64), &clamped);
  *out = g_rf[i].options = co;
  return i;
}

static GLAYPAINT_Result rn_foreign(void * user, const GMARK_Tree_Node * element, GLAY_ContextOptions * out, bool * found) {
  GLAY_MarkupTreeOptions to = g_rn.page;
  GLAY_Error error;
  size_t i = 0;
  (void)user;
  *found = true;
  while (i < g_rf_count && g_rf[i].markup != gmark_tree_node_document(element)) {
    i++;
  }
  *out = g_rn.context;
  if (i < g_rf_count) { /* one inside another */
    *out = g_rf[i].options;
    to.document = g_rf[i].doc;
    to.tree = g_rf[i].markup;
  }
  else if (gmark_tree_node_document(element) != g_rn.page.tree) {
    /* A `foreignObject` of an SVG document that is an image or in a frame: the document is the vector library's and gone when it is drawn, so a
       copy is styled. */
    const GMARK_Tree_Node * from = gmark_tree_document_root(gmark_tree_node_document(element)), * o = from;
    GMARK_Tree_Document * copy = NULL;
    GMARK_Tree_Node * root, * child, * c;
    if (gmark_tree_document_new(NULL, &copy) != GMARK_TREE_OK) {
      die("the copy of an SVG document", NULL);
    }
    root = c = gmark_tree_document_root(copy);
    for (const GMARK_Tree_Node * n = gmark_tree_node_first_child(from); n; n = gmark_tree_node_next_sibling(n)) {
      if (gmark_tree_clone(copy, n, true, &child) != GMARK_TREE_OK || gmark_tree_append_child(root, child) != GMARK_TREE_OK) {
        die("the copy of an SVG document", NULL);
      }
    }
    while (o != element) {
      o = gmark_tree_node_next_in_order(from, o, false);
      c = gmark_tree_node_next_in_order(root, c, false);
    }
    (void)rn_document(copy, c, NULL, g_rf_template.config.environment->small_viewport.width, g_rf_template.config.environment->small_viewport.height,
        g_rf_template.config.environment->device_pixel_ratio, -1, out);
    return GLAYPAINT_OK;
  }
  i = 0;
  while (i < g_rn.foreign_count && g_rn.foreign_root[i] != element) {
    i++;
  }
  if (i == g_rn.foreign_count) {
    if (i == RN_MAX) {
      die("the case has more foreignObject elements than render keeps", NULL);
    }
    memset(&error, 0, sizeof error);
    to.root = element;
    /* The page's adapter keeps the document's container queries; a second one would take them from it. */
    to.registry = NULL;
    if (glay_markup_tree_create(&to, &g_rn.foreign[i], &error) != GLAY_OK) {
      die("the adapter of a foreignObject", error.message);
    }
    g_rn.foreign_root[i] = element;
    g_rn.foreign_count++;
  }
  out->tree = glay_markup_tree_interface(g_rn.foreign[i]);
  return GLAYPAINT_OK;
}

/* The frame of `element`, sized by the document in it, has that document's initial containing block stay as it was, in that axis. */
static void rn_lock_icb(size_t i, const GMARK_Tree_Node * element) {
  const size_t k = ri_sized(element);
  bool clamped = false;
  if (k == g_ri_sized_count) {
    return;
  }
  g_rf[i].env.lock_icb_width = g_ri_sized[k].axis == GLAY_FRAME_SIZING_WIDTH;
  g_rf[i].env.lock_icb_height = g_ri_sized[k].axis == GLAY_FRAME_SIZING_HEIGHT;
  g_rf[i].env.icb_width = glay_unit_from_raw((int64_t)(g_ri_sized[k].initial_width * 64), &clamped);
  g_rf[i].env.icb_height = glay_unit_from_raw((int64_t)(g_ri_sized[k].initial_height * 64), &clamped);
}

static GLAYPAINT_Result rn_frame_here(void * user, GLAY_Node element, double width, double height, double ratio, GLAYPAINT_Frame * out, bool * found) {
  GMARK_Tree_Attribute source;
  GMARK_Tree_Document * markup = NULL;
  GMARK_HTML_Result hr;
  GLAY_ContextOptions co;
  GLAY_Error error;
  size_t i;
  (void)user;
  *found = false;
  out->same_origin = rn_same_origin((const GMARK_Tree_Node *)element);
  {
    RiImage * ri = ri_embedded_svg((const GMARK_Tree_Node *)element);
    if (ri) {
      out->svg = ri->svg;
      out->svg_length = ri->svg_length;
      out->svg_fragment = ri->view[0] ? ri->view : NULL;
      *found = true;
      return GLAYPAINT_OK;
    }
  }
  memset(&error, 0, sizeof error);
  if (gmark_tree_element_get_attribute((const GMARK_Tree_Node *)element, NULL, "srcdoc", &source)) {
    memset(&hr, 0, sizeof hr);
    {
      const GMARK_HTML_Parse_Options po = page_parse_options();
      const GMARK_HTML_Status status = gmark_html_parse(source.value, source.value_length, &po, &markup, &hr);
      gmark_html_result_free(&hr);
      if (status != GMARK_HTML_OK) {
        die("a srcdoc cannot be read", NULL);
      }
    }
    i = rn_document(markup, NULL, NULL, width, height, ratio, out->dark, &co);
    rn_lock_icb(i, (const GMARK_Tree_Node *)element);
    if (glay_context_create(&co, &g_rf[i].context, &error) != GLAY_OK ||
        glay_context_layout(g_rf[i].context, &g_rf[i].env, &g_rf[i].result, &error) != GLAY_OK) {
      die("the layout of a srcdoc", error.message);
    }
  }
  else {
    char path[4800], beside[sizeof g_wpt_dir];
    static char bases[RN_MAX][4800];
    size_t length = 0, frame;
    char * text, * slash;
    const bool quirks = g_rs_quirks;
    if (!ri_embedded_html((const GMARK_Tree_Node *)element, path, sizeof path)) {
      return GLAYPAINT_OK;
    }
    if (g_rf_count == RN_MAX) {
      die("the case has more documents inside it than render keeps", NULL);
    }
    frame = g_rf_count;
    memcpy(bases[frame], path, strlen(path) + 1);
    text = read_file(bases[frame], &length);
    if (rx_is_xhtml(path)) {
      markup = rx_parse(text, length, path);
    }
    else {
      memset(&hr, 0, sizeof hr);
      const GMARK_HTML_Parse_Options po = page_parse_options();
      const GMARK_HTML_Status status = gmark_html_parse(text, length, &po, &markup, &hr);
      gmark_html_result_free(&hr);
      if (status != GMARK_HTML_OK) {
        die(path, "markup's HTML parser refused it");
      }
    }
    free(text);
    /* What the frame's document names, it names from where it is. */
    memcpy(beside, g_wpt_dir, sizeof beside);
    if ((slash = strrchr(path, '/'))) {
      *slash = '\0';
      snprintf(g_wpt_dir, sizeof g_wpt_dir, "%s", path);
    }
    g_rs_quirks = gmark_tree_document_mode(markup) == GMARK_TREE_MODE_QUIRKS;
    i = rn_document(markup, NULL, bases[frame], width, height, ratio, out->dark, &co);
    rn_lock_icb(i, (const GMARK_Tree_Node *)element);
    if (glay_context_create(&co, &g_rf[i].context, &error) != GLAY_OK ||
        glay_context_layout(g_rf[i].context, &g_rf[i].env, &g_rf[i].result, &error) != GLAY_OK) {
      die("the layout of a framed document", error.message);
    }
    {
      size_t n = 0;
      const char * url = ri_source((const GMARK_Tree_Node *)element, &n);
      const char * hash = url ? memchr(url, '#', n) : NULL;
      if (hash) {
        rn_scroll_to(i, hash + 1, n - (size_t)(hash + 1 - url), height);
      }
    }
    memcpy(g_wpt_dir, beside, sizeof beside);
    g_rs_quirks = quirks;
  }
  out->context = g_rf[i].context;
  out->result = g_rf[i].result;
  out->environment = &g_rf[i].env;
  out->tree = co.tree;
  *found = true;
  return GLAYPAINT_OK;
}

static GLAYPAINT_Result rn_frame(void * user, GLAY_Node element, double width, double height, double ratio, GLAYPAINT_Frame * out, bool * found) {
  char page[sizeof g_wpt_dir];
  GLAYPAINT_Result r;
  size_t i = 0;
  while (i < g_rf_count && g_rf[i].markup != gmark_tree_node_document((const GMARK_Tree_Node *)element)) {
    i++;
  }
  memcpy(page, g_wpt_dir, sizeof page);
  if (i < g_rf_count) { /* a frame in a frame names what it shows from where that one's document is */
    memcpy(g_wpt_dir, g_rf[i].dir, sizeof g_wpt_dir);
  }
  r = rn_frame_here(user, element, width, height, ratio, out, found);
  memcpy(g_wpt_dir, page, sizeof g_wpt_dir);
  return r;
}

/** The fonts SVG text is drawn with: the pinned directory's faces. */
static void rn_fonts(const char * directory) {
  static const GFNT_FontAlias aliases[] = {{"serif", "Ahem"}, {"sans-serif", "Lato"}, {"monospace", "DejaVu Sans Mono"}};
  const char * dirs[1] = {directory};
  GFNT_Error error;
  memset(&error, 0, sizeof error);
  if (gfnt_fontset_scan(dirs, 1, aliases, 3, NULL, &g_rn.set, &error) != GFNT_OK || gvec_fonts_new(g_rn.set, NULL, &g_rn.fonts) != GVEC_OK) {
    die("the fonts of SVG text", error.message);
  }
}

static void rn_free(void) {
  for (size_t i = 0; i < g_rn.foreign_count; i++) {
    glay_markup_tree_destroy(g_rn.foreign[i]);
  }
  for (size_t i = 0; i < g_rf_count; i++) {
    glay_layout_result_unref(g_rf[i].result);
    glay_context_destroy(g_rf[i].context);
    glay_markup_tree_destroy(g_rf[i].adapter);
    gmark_cssom_markup_binding_free(g_rf[i].binding);
    gmark_cssom_document_release(g_rf[i].doc);
    gmark_css_markup_adapter_free(g_rf[i].css);
    glay_font_metrics_destroy(g_rf[i].metrics);
    wf_close(&g_rf[i].web);
    gmark_tree_document_free(g_rf[i].markup);
  }
}
