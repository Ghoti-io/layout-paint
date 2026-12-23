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
 * layout context of a `foreignObject`'s content and the laid out document of an `iframe` (its `srcdoc`). Included by
 * render.c; nothing here is shared with any other file.
 */

#include <ghoti.io/font/discover.h>
#include <ghoti.io/vector/fonts.h>

#define RN_MAX 16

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

static GLAYPAINT_Result rn_foreign(void * user, const GMARK_Tree_Node * element, GLAY_ContextOptions * out, bool * found) {
  GLAY_MarkupTreeOptions to = g_rn.page;
  GLAY_Error error;
  size_t i = 0;
  (void)user;
  /* A `foreignObject` of an SVG image is of the image's document, for which this renderer keeps no CSSOM: its content is left out. */
  if (gmark_tree_node_document(element) != g_rn.page.tree) {
    *found = false;
    return GLAYPAINT_OK;
  }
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
  *out = g_rn.context;
  out->tree = glay_markup_tree_interface(g_rn.foreign[i]);
  *found = true;
  return GLAYPAINT_OK;
}

/** The conditions a document's media queries are asked under: those of its own viewport and ratio, in `env`. The document retains them. */
static GMARK_CSS_Conditions * rn_conditions(const GMARK_CSS_Registry * registry, const GMARK_CSS_Environment * env) {
  GMARK_CSS_Media_Environment media = gmark_css_media_environment_default(env);
  GMARK_CSS_Conditions_Options options = gmark_css_conditions_options_default();
  GMARK_CSS_Conditions * conditions = NULL;
  options.media = &media;
  if (gmark_css_conditions_new(registry, &options, &conditions) != GMARK_CSS_OK) {
    die("the media environment", NULL);
  }
  return conditions;
}

/* One frame at a time is enough: a frame's picture is made before the next is asked for. */
static struct {
  GMARK_Tree_Document * markup;
  GMARK_CSS_Markup_Adapter * css;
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
} g_rf[RN_MAX];
static size_t g_rf_count;

static struct {
  GMARK_CSSOM_Config config;
} g_rf_template;

static GLAYPAINT_Result rn_frame(void * user, GLAY_Node element, double width, double height, double ratio, GLAYPAINT_Frame * out, bool * found) {
  GMARK_Tree_Attribute source;
  GMARK_HTML_Result hr;
  GMARK_CSS_Selector_Match_Options mo;
  GMARK_CSS_Element_Interface elements;
  GMARK_CSSOM_Config config = g_rf_template.config;
  GMARK_CSSOM_Markup_Options bo = gmark_cssom_markup_options_default();
  GLAY_MarkupTreeOptions to;
  GLAY_ContextOptions co = g_rn.context;
  GLAY_Error error;
  bool clamped = false;
  size_t i = g_rf_count;
  GMARK_CSS_Conditions * conditions;
  (void)user;
  *found = false;
  if (!gmark_tree_element_get_attribute((const GMARK_Tree_Node *)element, NULL, "srcdoc", &source)) {
    return GLAYPAINT_OK;
  }
  if (i == RN_MAX) {
    die("the case has more iframes than render keeps", NULL);
  }
  g_rf_count++;
  memset(&hr, 0, sizeof hr);
  memset(&error, 0, sizeof error);
  {
    const GMARK_HTML_Status status = gmark_html_parse(source.value, source.value_length, NULL, &g_rf[i].markup, &hr);
    gmark_html_result_free(&hr);
    if (status != GMARK_HTML_OK) {
      die("a srcdoc cannot be read", NULL);
    }
  }
  if (gmark_css_markup_adapter_new(g_rf[i].markup, NULL, &g_rf[i].css) != GMARK_CSS_OK) {
    die("a srcdoc cannot be read", NULL);
  }
  mo = gmark_css_markup_match_options(g_rf[i].css);
  elements = *gmark_css_markup_interface(g_rf[i].css);
  /* The document's own viewport, ratio and fonts. */
  g_rf[i].cenv = *g_rf_template.config.environment;
  g_rf[i].cenv.device_pixel_ratio = ratio;
  g_rf[i].cenv.small_viewport.width = g_rf[i].cenv.large_viewport.width = g_rf[i].cenv.dynamic_viewport.width = width;
  g_rf[i].cenv.small_viewport.height = g_rf[i].cenv.large_viewport.height = g_rf[i].cenv.dynamic_viewport.height = height;
  g_rf[i].cenv.user = NULL; /* the page's metrics */
  g_rf[i].fonts = *co.fonts;
  g_rf[i].fonts.user = &g_rf[i].web;
  if (glay_font_metrics_create(&g_rf[i].fonts, NULL, &g_rf[i].metrics, &error) != GLAY_OK ||
      glay_font_metrics_environment(g_rf[i].metrics, &g_rf[i].cenv, &error) != GLAY_OK) {
    die("the fonts of a srcdoc", error.message);
  }
  config.environment = &g_rf[i].cenv;
  config.conditions = conditions = rn_conditions(config.registry, &g_rf[i].cenv);
  config.element_interface = &elements;
  config.match_options = &mo;
  config.tree_version_user = g_rf[i].markup;
  if (gmark_cssom_document_new(&config, &g_rf[i].doc) != GMARK_CSS_OK ||
      gmark_cssom_document_register_html_ua_sheet(g_rf[i].doc, GMARK_CSS_HTML_UA_STANDARD, NULL, NULL) != GMARK_CSS_OK ||
      gmark_cssom_document_register_html_ua_sheet(g_rf[i].doc, GMARK_CSS_HTML_UA_CSS_MODULES, NULL, NULL) != GMARK_CSS_OK ||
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
  to.replaced = &ri_replaced;
  to.image = &ri_image;
  to.image_alpha = &ra_image_alpha;
  if (glay_markup_tree_create(&to, &g_rf[i].adapter, &error) != GLAY_OK) {
    die("the adapter of a srcdoc", error.message);
  }
  co.tree = glay_markup_tree_interface(g_rf[i].adapter);
  memset(&g_rf[i].env, 0, sizeof g_rf[i].env);
  g_rf[i].env = *g_rn_env;
  g_rf[i].env.view = NULL;
  g_rf[i].env.device_pixel_ratio = ratio;
  g_rf[i].env.viewport_width = glay_unit_from_raw((int64_t)(width * 64), &clamped);
  g_rf[i].env.viewport_height = glay_unit_from_raw((int64_t)(height * 64), &clamped);
  if (glay_context_create(&co, &g_rf[i].context, &error) != GLAY_OK ||
      glay_context_layout(g_rf[i].context, &g_rf[i].env, &g_rf[i].result, &error) != GLAY_OK) {
    die("the layout of a srcdoc", error.message);
  }
  out->context = g_rf[i].context;
  out->result = g_rf[i].result;
  out->environment = &g_rf[i].env;
  out->tree = co.tree;
  *found = true;
  return GLAYPAINT_OK;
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
