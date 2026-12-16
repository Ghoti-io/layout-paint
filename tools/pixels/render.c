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
 * The renderer of the pixel gate: one case, from HTML to pixels through the whole stack this library sits in.
 *
 *   render FONTS FONTS_DIR CASE.html WIDTH HEIGHT DPR OUT.pam
 *
 * CASE.html is parsed by markup's HTML parser and styled as a browser styles a page (the HTML Standard's user-agent
 * sheet, its quirks sheet in quirks mode, the CSS modules' own rules, the presentational hints, the page's own style
 * elements); layout runs it in a viewport of WIDTH by HEIGHT CSS px; the painter lowers the result into a scene list;
 * shape-cpu renders the list at DPR device pixels per CSS px into a raster of the viewport's size in device pixels;
 * and the raster is written to OUT.pam (P7, RGB_ALPHA, straight, 8 bit), which the comparator reads. Text is set in the
 * fonts the table FONTS pins, each loaded from FONTS_DIR, and a query naming no pinned family has no face.
 *
 * The exit status is the verdict on the render itself: 0 when the picture was written; 3 when the painter refused part
 * of the page (each refusal is printed on standard error as "refused: PROPERTY (owner SLICE)" and nothing is written,
 * so a picture that is missing parts is never scored); 2 when the case, the arguments or a stage failed.
 *
 * A case declaring states (scroll, images, restyles) needs the readers layout's own corpus driver has; they are added
 * with the slice that draws what they decide. The top layer is read here: `<meta name="top-layer" content="modal ID">`
 * (or `popover ID`) puts that element in it, as showModal() and showPopover() do in a browser.
 */

#include <ghoti.io/font/blob.h>
#include <ghoti.io/font/face.h>
#include <ghoti.io/image/image.h>
#include <ghoti.io/layout-paint/layout-paint.h>
#include <ghoti.io/layout/layout.h>
#include <ghoti.io/layout/paint.h>
#include <ghoti.io/markup/css.h>
#include <ghoti.io/markup/html.h>
#include <ghoti.io/markup/xml.h>
#include <ghoti.io/markup/tree.h>
#include <ghoti.io/shape-cpu/shape-cpu.h>
#include <ghoti.io/shape-scene/shape-scene.h>
#include <ghoti.io/shape-scene/sink.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { EXIT_REFUSED = 3, MAX_FAMILIES = 24, MAX_LISTS = 16 };

static void die(const char * what, const char * why) {
  fprintf(stderr, "render: %s%s%s\n", what, why ? ": " : "", why ? why : "");
  exit(2);
}

static void * xrealloc(void * p, size_t n) {
  void * q = realloc(p, n ? n : 1);
  if (!q) {
    die("out of memory", NULL);
  }
  return q;
}

static char * read_file(const char * path, size_t * len) {
  FILE * f = fopen(path, "rb");
  char * data = NULL;
  size_t n = 0, cap = 0;
  if (!f) {
    die(path, strerror(errno));
  }
  for (;;) {
    size_t got;
    if (n == cap) {
      cap = cap ? cap * 2 : 4096;
      data = (char *)xrealloc(data, cap);
    }
    got = fread(data + n, 1, cap - n, f);
    n += got;
    if (got == 0) {
      break;
    }
  }
  if (ferror(f)) {
    die(path, "read error");
  }
  fclose(f);
  *len = n;
  return data;
}

/* ---- the fonts: the pinned families, by name ---- */
/* ---- the top layer: what `<meta name="top-layer" content="modal ID">` (or `popover ID`) declares ---- */

typedef struct TopEntry {
  const GMARK_Tree_Node * node;
  bool modal;
} TopEntry;

static TopEntry g_top[16];
static size_t g_top_count;

static const TopEntry * top_of(const GMARK_Tree_Node * n) {
  for (size_t i = 0; i < g_top_count; i++) {
    if (g_top[i].node == n) {
      return &g_top[i];
    }
  }
  return NULL;
}

/* An element of the top layer gets the `overlay: auto` of the user agent (CSS Positioned Layout 4). */
static bool top_in_layer(void * user, GMARK_CSS_Element_Handle element) {
  (void)user;
  return top_of((const GMARK_Tree_Node *)element) != NULL;
}

/* The `:modal` and `:popover-open` states showModal() and showPopover() give. */
static uint64_t top_state(void * user, const GMARK_Tree_Node * element) {
  const TopEntry * t = top_of(element);
  (void)user;
  return !t ? 0 : t->modal ? GMARK_CSS_STATE_MODAL : GMARK_CSS_STATE_POPOVER_OPEN;
}

static const GMARK_Tree_Node * top_element(void * user, size_t index) {
  (void)user;
  return index < g_top_count ? g_top[index].node : NULL;
}

static GMARK_Tree_Node * next_in_document(GMARK_Tree_Node * n) {
  GMARK_Tree_Node * next = gmark_tree_node_first_child(n);
  while (!next && n) {
    next = gmark_tree_node_next_sibling(n);
    if (!next) {
      n = gmark_tree_node_parent(n);
    }
  }
  return next;
}

static GMARK_Tree_Node * element_by_id(GMARK_Tree_Document * markup, const char * id, size_t length) {
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = next_in_document(n)) {
    GMARK_Tree_Attribute a;
    if (gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT && gmark_tree_element_get_attribute(n, NULL, "id", &a) &&
        a.value_length == length && memcmp(a.value, id, length) == 0) {
      return n;
    }
  }
  return NULL;
}

/* The element a `url(#id)` of an effect names. */
static const GMARK_Tree_Node * content_element(void * user, const char * id, size_t length) {
  return element_by_id((GMARK_Tree_Document *)user, id, length);
}

/* The element `url`#`id` names in another document: an SVG file of the corpus's images, parsed once. */
static const GMARK_Tree_Node * content_document_element(void * user, const char * url, size_t url_length, const char * id, size_t length) {
  static GMARK_Tree_Document * other;
  static char other_path[256];
  char path[256];
  (void)user;
  if (url_length < 2 || url_length > 100 || memcmp(url, "/images/", 8) != 0) {
    return NULL;
  }
  snprintf(path, sizeof path, "tools/pixels%.*s", (int)url_length, url);
  if (!other || strcmp(path, other_path) != 0) {
    size_t size = 0;
    char * data = read_file(path, &size);
    GMARK_XML_Error error;
    memset(&error, 0, sizeof error);
    if (gmark_xml_parse(data, size, NULL, &other, &error) != GMARK_XML_OK) {
      die(path, "markup's XML parser refused it");
    }
    free(data);
    strcpy(other_path, path);
  }
  return element_by_id(other, id, length);
}

#include "render_view.h"

#include "render_images.h"

#include "render_nested.h"

#include "render_options.h"

/* Shows what the case declares in the top layer, before any style is computed: a modal dialog gets the `open`
   attribute showModal() sets; a popover needs none, its state is `:popover-open`. */
static void read_top_layer(GMARK_Tree_Document * markup, const char * file) {
  g_top_count = 0;
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = next_in_document(n)) {
    GMARK_Tree_Attribute name, content;
    const char * local;
    char text[128], kind[16], id[64];
    GMARK_Tree_Node * e;
    if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
      continue;
    }
    local = gmark_tree_element_local_name(n);
    if (!local || strcmp(local, "meta") != 0 || !gmark_tree_element_get_attribute(n, NULL, "name", &name) ||
        name.value_length != 9 || memcmp(name.value, "top-layer", 9) != 0 ||
        !gmark_tree_element_get_attribute(n, NULL, "content", &content)) {
      continue;
    }
    if (content.value_length >= sizeof text) {
      die("a top-layer declaration is too long", file);
    }
    memcpy(text, content.value, content.value_length);
    text[content.value_length] = '\0';
    if (sscanf(text, "%15s %63s", kind, id) != 2 || (strcmp(kind, "modal") != 0 && strcmp(kind, "popover") != 0) ||
        !(e = element_by_id(markup, id, strlen(id))) || g_top_count == sizeof g_top / sizeof g_top[0]) {
      die("not a top-layer declaration", file);
    }
    g_top[g_top_count].node = e;
    g_top[g_top_count].modal = strcmp(kind, "modal") == 0;
    g_top_count++;
    if (strcmp(kind, "modal") == 0 && gmark_tree_element_set_attribute(e, NULL, NULL, "open", "", 0) != GMARK_TREE_OK) {
      die("could not open a dialog", file);
    }
  }
}


static struct {
  char family[64];
  GFNT_Blob * blob;
  GFNT_Face * face;
} g_fonts[MAX_FAMILIES];
static size_t g_font_count;
static const GFNT_Face ** g_lists[MAX_LISTS];
static size_t g_list_count;

static GLAY_Result match_pinned(void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error * error) {
  const GFNT_Face * found[MAX_FAMILIES];
  size_t n = 0;
  (void)user;
  (void)error;
  out->variations = NULL;
  out->count = 0;
  out->faces = NULL;
  for (size_t i = 0; i < query->family_count; i++) {
    for (size_t k = 0; k < g_font_count; k++) {
      bool dup = false;
      for (size_t m = 0; m < n; m++) {
        dup = dup || found[m] == g_fonts[k].face;
      }
      if (!dup && n < MAX_FAMILIES && strcasecmp(query->families[i], g_fonts[k].family) == 0) {
        found[n++] = g_fonts[k].face;
      }
    }
  }
  if (!n) {
    return GLAY_OK;
  }
  for (size_t l = 0; l < g_list_count; l++) {
    size_t m = 0;
    while (m < n && g_lists[l][m] == found[m]) {
      m++;
    }
    if (m == n && !g_lists[l][n]) {
      out->faces = g_lists[l];
      out->count = n;
      return GLAY_OK;
    }
  }
  if (g_list_count == MAX_LISTS) {
    die("the fonts", "more lists of pinned families than render keeps");
  }
  g_lists[g_list_count] = (const GFNT_Face **)xrealloc(NULL, sizeof *found * (n + 1));
  memcpy(g_lists[g_list_count], found, sizeof *found * n);
  g_lists[g_list_count][n] = NULL;
  out->faces = g_lists[g_list_count++];
  out->count = n;
  return GLAY_OK;
}

/* Load every font of the table (tab-separated: file, family, ...; `-` a style sheet, `#` a comment) from `dir`. */
static void load_fonts(const char * table, const char * dir) {
  FILE * f = fopen(table, "r");
  char line[2048], path[4096];
  if (!f) {
    die(table, strerror(errno));
  }
  while (fgets(line, sizeof line, f)) {
    char * file = line, * family, * end;
    if (line[0] == '#' || line[0] == '\n') {
      continue;
    }
    if (!(family = strchr(file, '\t')) || !(end = strchr(family + 1, '\t'))) {
      die(table, "a row is not file, family, ... tab-separated");
    }
    *family++ = '\0';
    *end = '\0';
    if (strcmp(family, "-") == 0) {
      continue;
    }
    if (g_font_count == MAX_FAMILIES || strlen(family) >= sizeof g_fonts[0].family) {
      die(table, "more fonts, or a longer family name, than render keeps");
    }
    snprintf(path, sizeof path, "%s/%s", dir, file);
    if (gfnt_blob_create_file(path, NULL, NULL, &g_fonts[g_font_count].blob, NULL) != GFNT_OK ||
        gfnt_face_load(g_fonts[g_font_count].blob, 0, NULL, NULL, &g_fonts[g_font_count].face, NULL) != GFNT_OK) {
      die(path, "cannot be loaded as a font (tools/fonts/fetch.sh puts it there)");
    }
    memcpy(g_fonts[g_font_count].family, family, strlen(family) + 1);
    g_font_count++;
  }
  fclose(f);
  if (!g_font_count) {
    die(table, "no font");
  }
}

/* Whether an element whose `content-visibility` is `auto` is relevant to the user: the cases put every such element
   inside the viewport, as layout's own corpus does. */
static bool on_screen(void * user, const void * element, int pseudo) {
  (void)user;
  (void)element;
  (void)pseudo;
  return true;
}

/* Layout's refusals are not the painter's: a page that layout refuses is not a page to paint. */
static unsigned g_layout_refusals;

static void layout_refused(void * user, const GLAY_Refusal * r) {
  (void)user;
  g_layout_refusals++;
  fprintf(stderr, "render: layout refuses %s (step %s)\n", r && r->feature ? r->feature : "(unnamed)", r && r->step ? r->step : "?");
}

static GLAY_Unit css_px(const char * text) {
  char * end = NULL;
  long v = strtol(text, &end, 10);
  GLAY_Unit u;
  bool clamped = false;
  if (!end || *end || v <= 0 || v > 16384 || !glay_unit_from_px((double)v, &u, &clamped) || clamped) {
    die("a viewport size is a positive whole number of CSS px", text);
  }
  return u;
}

/* The wider surface a case asks for (pixel-target): its pixels are numbers of that space, which is what the case's reference draws. */
static int g_target = GLAYPAINT_TARGET_SRGB;

static void write_pam(const char * path, const GIMG_Raster * raster) {
  FILE * f = fopen(path, "wb");
  uint32_t w = gimg_raster_width(raster), h = gimg_raster_height(raster);
  if (!f) {
    die(path, strerror(errno));
  }
  fprintf(f, "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", w, h);
  for (uint32_t y = 0; y < h; y++) {
    if (fwrite((const uint8_t *)gimg_raster_pixels_const(raster) + (size_t)y * gimg_raster_stride_bytes(raster), 4, w, f) != w) {
      die(path, "write error");
    }
  }
  if (fclose(f) != 0) {
    die(path, "write error");
  }
}

#include "render_palette.h"
#include "render_widget.h"

int main(int argc, char ** argv) {
  const char * case_path;
  char * html;
  size_t html_length = 0;
  GLAY_Unit vw, vh;
  char * end = NULL;
  double dpr;
  GLAY_Fonts fonts;
  GMARK_Tree_Document * markup = NULL;
  GMARK_HTML_Result hr;
  GMARK_CSS_Markup_Adapter * css = NULL;
  GMARK_CSS_Selector_Match_Options mo;
  GMARK_CSSOM_Config config;
  GMARK_CSS_Environment cenv;
  GLAY_FontMetrics * metrics = NULL;
  GMARK_CSSOM_Document * doc = NULL;
  GMARK_CSSOM_Markup_Options bo;
  GMARK_CSSOM_Markup_Binding * binding = NULL;
  GMARK_CSS_Markup_Options shown;
  GMARK_CSS_Element_Interface elements;
  GMARK_CSS_Registry * registry = NULL;
  GLAY_MarkupTreeOptions to;
  GLAY_MarkupTree * adapter = NULL;
  GLAY_ContextOptions co;
  GLAY_Context * context = NULL;
  GLAY_Environment env;
  GLAY_ViewSource view;
  GLAY_LayoutResult * result = NULL;
  GLAY_Error error;
  GMARK_Tree_Mode mode;
  GLAYPAINT_Painter * painter = NULL;
  GLAYPAINT_Error perror;
  GLAYPAINT_Report * report = NULL;
  GSHSCENE_Store * store = NULL;
  GSHSCENE_List * list = NULL;
  GIMG_Raster * raster = NULL;
  GIMG_Pixel_Format format = GIMG_PIXEL_RGBA8;
  GSHSCENE_Sink * sink = NULL;
  GSHSCENE_Report * srep = NULL;
  GSHSCENE_Target target;
  GSHSCENE_Render_Request request;
  GLAYPAINT_Result pr;
  GLAYPAINT_Content content;
  int status = 0;

  if (argc > 9 && strcmp(argv[9], "none") != 0) {
    if (strcmp(argv[9], "display-p3") == 0) {
      g_target = GLAYPAINT_TARGET_DISPLAY_P3;
    } else if (strcmp(argv[9], "rec2020") == 0) {
      g_target = GLAYPAINT_TARGET_REC2020;
    } else {
      die("the target is display-p3, rec2020 or none", argv[9]);
    }
  }
  if (argc < 8 || argc > 10) {
    fprintf(stderr, "usage: render FONTS FONTS_DIR CASE.html WIDTH HEIGHT DPR OUT.pam [chromium|firefox|none]\n");
    return 2;
  }
  case_path = argv[3];
  vw = css_px(argv[4]);
  vh = css_px(argv[5]);
  dpr = strtod(argv[6], &end);
  if (!end || *end || !(dpr > 0) || dpr > 16) {
    die("the device pixel ratio is a positive number up to 16", argv[6]);
  }
  load_fonts(argv[1], argv[2]);
  memset(&fonts, 0, sizeof fonts);
  fonts.size = sizeof fonts;
  fonts.match = &match_pinned;

  html = read_file(case_path, &html_length);
  memset(&hr, 0, sizeof hr);
  if (gmark_html_parse(html, html_length, NULL, &markup, &hr) != GMARK_HTML_OK) {
    die(case_path, "markup's HTML parser refused it");
  }
  gmark_html_result_free(&hr);
  mode = gmark_tree_document_mode(markup);
  ro_read(markup, case_path);

  memset(&shown, 0, sizeof shown);
  read_top_layer(markup, case_path);
  shown.state = top_state;
  if (gmark_css_registry_new(NULL, &registry) != GMARK_CSS_OK || gmark_css_markup_adapter_new(markup, &shown, &css) != GMARK_CSS_OK) {
    die(case_path, "the CSS adapter");
  }
  mo = gmark_css_markup_match_options(css);
  config = gmark_cssom_config_default();
  config.registry = registry;
  elements = *gmark_css_markup_interface(css);
  config.element_interface = &elements;
  elements.top_layer = top_in_layer;
  config.match_options = &mo;
  config.tree_version = &gmark_cssom_markup_tree_version;
  config.tree_version_user = markup;
  cenv = gmark_css_environment_default();
  cenv.device_pixel_ratio = dpr;
  cenv.small_viewport.width = cenv.large_viewport.width = cenv.dynamic_viewport.width = atof(argv[4]);
  cenv.small_viewport.height = cenv.large_viewport.height = cenv.dynamic_viewport.height = atof(argv[5]);
  if (g_ro.forced) {
    /* Forced colors mode (Color Adjust 1): the emulation palette of the theme, which markup's default palette gives. */
    cenv.forced_colors = g_ro.forced == 2 ? GMARK_CSS_FORCED_COLORS_DARK : GMARK_CSS_FORCED_COLORS_LIGHT;
    cenv.system_color_palette = true;
  }
  else if (g_ro.pref_dark) {
    cenv.color_scheme = GMARK_CSS_SCHEME_DARK;
    cenv.system_color_palette = true;
  }
  memset(&error, 0, sizeof error);
  if (glay_font_metrics_create(&fonts, NULL, &metrics, &error) != GLAY_OK ||
      glay_font_metrics_environment(metrics, &cenv, &error) != GLAY_OK) {
    die(case_path, error.message);
  }
  config.environment = &cenv;
  if (gmark_cssom_document_new(&config, &doc) != GMARK_CSS_OK ||
      gmark_cssom_document_register_html_ua_sheet(doc, GMARK_CSS_HTML_UA_STANDARD, NULL, NULL) != GMARK_CSS_OK ||
      gmark_cssom_document_register_html_ua_sheet(doc, GMARK_CSS_HTML_UA_CSS_MODULES, NULL, NULL) != GMARK_CSS_OK ||
      (mode == GMARK_TREE_MODE_QUIRKS &&
          gmark_cssom_document_register_html_ua_sheet(doc, GMARK_CSS_HTML_UA_QUIRKS, NULL, NULL) != GMARK_CSS_OK) ||
      gmark_cssom_document_register_html_presentational_hints(doc, NULL, NULL) != GMARK_CSS_OK) {
    die(case_path, "the CSSOM document or the user-agent sheet");
  }
  g_rp_doc = doc;
  if (g_ro.forced) {
    /* The user agent's own style of an element (a link's color, a button's) for forced colors mode: a second document over the same tree
       with the user agent sheets alone. */
    GMARK_CSSOM_Markup_Binding * ua_binding = NULL;
    GMARK_CSSOM_Markup_Options uo = gmark_cssom_markup_options_default();
    uo.html = false; /* no author sheet: the user agent's own style */
    uo.svg = false;
    if (gmark_cssom_document_new(&config, &g_ua_doc) != GMARK_CSS_OK ||
        gmark_cssom_document_register_html_ua_sheet(g_ua_doc, GMARK_CSS_HTML_UA_STANDARD, NULL, NULL) != GMARK_CSS_OK ||
        gmark_cssom_document_register_html_ua_sheet(g_ua_doc, GMARK_CSS_HTML_UA_CSS_MODULES, NULL, NULL) != GMARK_CSS_OK ||
        gmark_cssom_markup_binding_new(g_ua_doc, gmark_cssom_document_scope(g_ua_doc), markup, &uo, &ua_binding) != GMARK_CSS_OK ||
        gmark_cssom_markup_sync(ua_binding, NULL) != GMARK_CSS_OK) {
      die(case_path, "the user agent style document");
    }
  }
  bo = gmark_cssom_markup_options_default();
  if (gmark_cssom_markup_binding_new(doc, gmark_cssom_document_scope(doc), markup, &bo, &binding) != GMARK_CSS_OK ||
      gmark_cssom_markup_sync(binding, NULL) != GMARK_CSS_OK) {
    die(case_path, "the CSSOM binding");
  }
  to = glay_markup_tree_options_default();
  to.document = doc;
  to.tree = markup;
  to.registry = registry;
  ri_set_directory(case_path);
  to.replaced = &ri_replaced;
  to.image = &ri_image;
  to.top_layer = top_element;
  if (glay_markup_tree_create(&to, &adapter, &error) != GLAY_OK) {
    die(case_path, error.message);
  }
  co = glay_context_options_default();
  co.tree = glay_markup_tree_interface(adapter);
  co.registry = registry;
  co.strict = false;
  co.refused = &layout_refused;
  co.fonts = &fonts;
  co.font_metrics = metrics;
  co.mode = mode == GMARK_TREE_MODE_QUIRKS           ? GLAY_DOCUMENT_QUIRKS
      : mode == GMARK_TREE_MODE_LIMITED_QUIRKS ? GLAY_DOCUMENT_LIMITED_QUIRKS
                                               : GLAY_DOCUMENT_NO_QUIRKS;
  g_rn.page = to;
  g_rn.context = co;
  g_rn_env = &env;
  g_rf_template.config = config;
  if (glay_context_create(&co, &context, &error) != GLAY_OK) {
    die(case_path, error.message);
  }
  memset(&view, 0, sizeof view);
  view.size = sizeof view;
  view.relevant = on_screen;
  view.state = rv_state;
  rv_read_scrolls(markup, case_path);
  memset(&env, 0, sizeof env);
  env.view = &view;
  env.version = 1;
  env.viewport_width = vw;
  env.viewport_height = vh;
  /* The platform's scrollbars of the browser the case is recorded in (an eighth argument; none by default, so a case
     recorded in both browsers has no scrollbar that takes room). Both browsers' screenshots show none of the root's
     (tools/pixels/PROBES.md section 1), so the cases leave the root without. */
  {
    double auto_px = 0, thin_px = 0;
    bool clamped = false;
    if (!rv_thickness(argc >= 9 ? argv[8] : "none", &auto_px, &thin_px)) {
      die("the browser a scrollbar's thickness is for is chromium, firefox or none", argv[8]);
    }
    if (g_ro.thickness_set) {
      auto_px = g_ro.auto_px;
      thin_px = g_ro.thin_px;
    }
    env.scrollbar_thickness = glay_unit_from_raw((int64_t)(auto_px * 64), &clamped);
    env.scrollbar_thin_thickness = glay_unit_from_raw((int64_t)(thin_px * 64), &clamped);
  }
  env.device_pixel_ratio = dpr;
  if (glay_context_layout(context, &env, &result, &error) != GLAY_OK) {
    die(case_path, error.message ? error.message : "layout failed");
  }
  g_rv_live = rv_resolve(context, result, case_path);
  if (g_rv_live && g_rv_layout_after) {
    /* The scroll positions are known in the flows of their containers now. A page laid out before it scrolled has the
       painter shift what the scroll moves (the default of a case); one laid out again at the positions has layout judge
       position-visibility there, and what the painter shifts is then nothing, for layout remembers the positions. */
    glay_layout_result_unref(result);
    result = NULL;
    if (glay_context_layout(context, &env, &result, &error) != GLAY_OK) {
      die(case_path, error.message ? error.message : "layout failed");
    }
  }
  if (g_layout_refusals) {
    die(case_path, "layout refused part of the page, which is not the painter's to paint around");
  }

  if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK) {
    die("the scene store", NULL);
  }
  {
    GLAYPAINT_Options po = glaypaint_options_default();
    po.registry = registry;
    content = g_ri_content;
    content.palette_values = &rp_palette_values;
    content.element = &content_element;
    content.element_node = &rn_element_node;
    content.document_element = &content_document_element;
    content.foreign = &rn_foreign;
    content.frame = &rn_frame;
    rn_fonts(argv[2]);
    content.svg_fonts = g_rn.fonts;
    content.user = markup;
    po.content = &content;
    po.target_space = g_target;
    po.scrollbar_buttons = g_ro.buttons;
    po.print_economy = g_ro.economy;
    po.forced_backplate = g_ro.backplate;
    if (g_ro.set_count) {
      po.highlights = &g_ro.highlights;
    }
    if (g_ro.forced) {
      po.platform = &g_platform;
    }
    if (g_ro.widget) {
      po.widgets = &g_widgets;
    }
    po.tree = glay_markup_tree_interface(adapter);
    if (glaypaint_painter_create(&po, &painter, &perror) != GLAYPAINT_OK) {
      die("the painter", perror.message);
    }
  }
  memset(&perror, 0, sizeof perror);
  pr = glaypaint_paint(painter, context, result, &env, store, &list, &report, &perror);
  if (pr != GLAYPAINT_OK) {
    die("the painter", perror.message);
  }
  if (glaypaint_report_refusal_count(report) > 0) {
    for (size_t i = 0; i < glaypaint_report_refusal_count(report); i++) {
      const GLAYPAINT_Refusal * r = glaypaint_report_refusal(report, i);
      fprintf(stderr, "refused: %s (owner %s)\n", r->property, r->owner);
    }
    status = EXIT_REFUSED;
    goto done;
  }

  {
    uint32_t w = (uint32_t)(glay_unit_to_raw(vw) / 64 * dpr + 0.5), h = (uint32_t)(glay_unit_to_raw(vh) / 64 * dpr + 0.5);
    if (gimg_raster_create(w, h, &format, GIMG_RASTER_OWNED, NULL, 0, &raster) != GIMG_OK ||
        gshcpu_sink_create(NULL, NULL, NULL, &sink) != GSHCPU_OK || gshscene_report_create(NULL, NULL, &srep) != GSHSCENE_OK) {
      die("the render setup", NULL);
    }
    if (g_target != GLAYPAINT_TARGET_SRGB) {
      GCOL_Color_Info info = *gimg_raster_color_info_const(raster);
      info.transfer = GCOL_TRANSFER_SRGB;
      if (!gcol_color_info_set_gamut(&info, g_target == GLAYPAINT_TARGET_DISPLAY_P3 ? GCOL_PRIMARIES_DISPLAY_P3 : GCOL_PRIMARIES_BT2020) ||
          gimg_raster_set_color_info(raster, &info) != GIMG_OK) {
        die("the render setup", "the target's space");
      }
    }
    memset(&target, 0, sizeof target);
    target.kind = GSHSCENE_TARGET_RASTER;
    target.surface = raster;
    /* The painter's list is in device pixels already: the target takes it as it is. */
    if (gshgeom_map_identity(2, &target.map) != GSHGEOM_OK) {
      die("the render setup", "the map");
    }
    memset(&request, 0, sizeof request);
    request.list = list;
    request.target = &target;
    request.report = srep;
    GSHSCENE_Result rendered = gshscene_sink_render(sink, &request);
    if (rendered != GSHSCENE_OK) {
      die("shape-cpu: the render failed", gshscene_result_string(rendered));
    }
    /* A sink that leaves something out says so in its report, and a picture with a part missing is never scored: what the scene
       refused is reported, not dropped. */
    {
      GSHSCENE_Report_Summary sum;
      if (gshscene_report_summary(srep, &sum) != GSHSCENE_OK) {
        die("shape-cpu", "the report");
      }
      if (sum.by_class[GSHSCENE_ENTRY_REFUSED] > 0) {
        for (size_t i = 0; i < gshscene_report_count(srep); i++) {
          GSHSCENE_Report_Entry e;
          if (gshscene_report_entry(srep, i, &e) == GSHSCENE_OK && e.entry_class == GSHSCENE_ENTRY_REFUSED) {
            fprintf(stderr, "refused by the scene: %s\n", gshscene_reason_string(e.reason));
          }
        }
        status = EXIT_REFUSED;
        goto done;
      }
    }
    write_pam(argv[7], raster);
  }

done:
  gimg_raster_destroy(raster);
  gshscene_report_destroy(srep);
  gshscene_sink_destroy(sink);
  gshscene_list_destroy(list);
  glaypaint_report_destroy(report);
  glaypaint_painter_destroy(painter);
  rn_free();
  gshscene_store_destroy(store);
  gvec_fonts_free(g_rn.fonts);
  gfnt_fontset_free(g_rn.set);
  glay_layout_result_unref(result);
  glay_context_destroy(context);
  glay_markup_tree_destroy(adapter);
  gmark_cssom_markup_binding_free(binding);
  gmark_cssom_document_release(doc);
  glay_font_metrics_destroy(metrics);
  gmark_css_markup_adapter_free(css);
  gmark_css_registry_free(registry);
  gmark_tree_document_free(markup);
  free(html);
  ri_free();
  for (size_t i = 0; i < g_list_count; i++) {
    free(g_lists[i]);
  }
  for (size_t i = 0; i < g_font_count; i++) {
    gfnt_face_free(g_fonts[i].face);
    gfnt_blob_destroy(g_fonts[i].blob);
  }
  return status;
}
