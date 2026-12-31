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
 * The page the harnesses paint: from HTML through markup, the cascade and layout to the painter and shape-cpu. The renderer of the pixel
 * gate, the tests of the whole stack and the fuzz target include this; nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_HARNESS_PAGE_H
#define GHOTI_IO_GLAYPAINT_HARNESS_PAGE_H

#include <ctype.h>
#include <unistd.h>
#include <ghoti.io/font/blob.h>
#include <ghoti.io/font/face.h>
#include <ghoti.io/image/image.h>
#include <ghoti.io/layout-paint/layout-paint.h>
#include <ghoti.io/layout/layout.h>
#include <ghoti.io/layout/paint.h>
#include <ghoti.io/markup/css.h>
#include <ghoti.io/markup/encoding.h>
#include <ghoti.io/markup/html.h>
#include <ghoti.io/markup/xml.h>
#include <ghoti.io/markup/tree.h>
#include <ghoti.io/shape-cpu/shape-cpu.h>
#include <ghoti.io/shape-scene/shape-scene.h>
#include <ghoti.io/shape-scene/sink.h>

#include <errno.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif

enum { EXIT_REFUSED = 3, MAX_FAMILIES = 32, MAX_LISTS = 16 };

/* A harness that goes on after a page fails (the tests, the fuzz target) arms `g_die`; the renderer leaves it unarmed and exits. */
static jmp_buf g_die;
static bool g_die_armed;
static bool g_die_quiet;

static _Noreturn void die(const char * what, const char * why) {
  if (!g_die_quiet) {
    fprintf(stderr, "render: %s%s%s\n", what, why ? ": " : "", why ? why : "");
  }
  if (g_die_armed) {
    longjmp(g_die, 1);
  }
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
    if (n + 1 >= cap) {
      cap = cap ? cap * 2 : 4096;
      data = (char *)xrealloc(data, cap);
    }
    got = fread(data + n, 1, cap - n - 1, f);
    n += got;
    if (got == 0) {
      break;
    }
  }
  if (ferror(f)) {
    die(path, "read error");
  }
  fclose(f);
  data[n] = 0; /* (it is searched as a string) */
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

/** The root of a web-platform-tests checkout when the page is one of its tests, and the page's directory; NULL for the corpus. */
static const char * g_wpt_root;
static char g_wpt_dir[4096];

/** Decodes the percent-encoded bytes of a path in place, as a server does. */
static void wpt_unescape(char * path) {
  char * out = path;
  for (const char * p = path; *p; p++) {
    if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
      const char hex[3] = {p[1], p[2], 0};
      *out++ = (char)strtoul(hex, NULL, 16);
      p += 2;
    }
    else {
      *out++ = *p;
    }
  }
  *out = '\0';
}

/** The file a URL of a test names: `/x` under the checkout's root, `x` beside the page. False for a URL with a scheme. */
static bool wpt_path(const char * url, size_t length, char * out, size_t size) {
  const char * end = url + length;
  for (const char * p = url; p < end; p++) {
    if (*p == ':') {
      return false;
    }
    if (*p == '?' || *p == '#') {
      end = p;
    }
  }
  length = (size_t)(end - url);
  if (!length || length >= size || snprintf(out, size, "%s/%.*s", url[0] == '/' ? g_wpt_root : g_wpt_dir, (int)length, url) >= (int)size) {
    return false;
  }
  wpt_unescape(out);
  return true;
}

/*
 * As wpt_path(), for the document a frame navigates to, which may name the test server's hosts and ports by the templates of a `.sub.` page
 * (web-platform-tests, "server features"). Every one of them is this one tree of files: the authority is taken off, and
 * `{{location[path]}}/../` is the page's directory. A picture or a sheet named so stays unread: whether another origin may be read depends
 * on the request and the answer's headers, which the harness has neither of.
 */
static bool wpt_frame_path(const char * url, size_t length, char * out, size_t size) {
  static const char page[] = "{{location[path]}}/../";
  const char * end = url + length;
  const char * at = url;
  if (length > 5 && memcmp(at, "http:", 5) == 0) {
    at += 5;
  }
  else if (length > 6 && memcmp(at, "https:", 6) == 0) {
    at += 6;
  }
  if ((size_t)(end - at) > 4 && memcmp(at, "//{{", 4) == 0) {
    for (at += 2; at < end && *at != '/'; at++) {
      if ((size_t)(end - at) >= sizeof page - 1 && memcmp(at, page, sizeof page - 1) == 0) {
        at += sizeof page - 1;
        break;
      }
    }
    return wpt_path(at, (size_t)(end - at), out, size);
  }
  return wpt_path(url, length, out, size);
}

/** What the page's relative URLs are beside: the first `base` with a `href`, else the page (HTML, "document base URL"). */
static void wpt_read_base(GMARK_Tree_Document * markup) {
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = next_in_document(n)) {
    GMARK_Tree_Attribute href;
    const char * local = gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT ? gmark_tree_element_local_name(n) : NULL;
    char path[sizeof g_wpt_dir];
    char * slash;
    if (!local || strcmp(local, "base") != 0 || !gmark_tree_element_get_attribute(n, NULL, "href", &href)) {
      continue;
    }
    if (memchr(href.value, ':', href.value_length)) {
      snprintf(g_wpt_dir, sizeof g_wpt_dir, "/nonexistent"); /* another origin, whose files are not here */
    }
    else if (wpt_path(href.value, href.value_length, path, sizeof path) && (slash = strrchr(path, '/'))) {
      *slash = '\0';
      memcpy(g_wpt_dir, path, strlen(path) + 1);
    }
    return;
  }
}

/* A page's parse: a browser's, so with declarative shadow roots. */
static GMARK_HTML_Parse_Options page_parse_options(void) {
  GMARK_HTML_Parse_Options o = gmark_html_parse_options_default();
  o.declarative_shadow_roots = true;
  return o;
}

#include "render_sheets.h"
#include "render_xhtml.h"

#include "render_view.h"

#include "render_forms.h"

#include "render_images.h"

/* render_alpha.h, which draws pages itself and so comes last. */
static GLAY_Result ra_image_alpha(void * user, const GMARK_Tree_Node * element, GLAY_Pseudo pseudo, const GMARK_CSS_Value * image,
    uint32_t width, uint32_t height, const uint8_t ** alpha, size_t * stride, bool * valid, GLAY_Error * error);
static void ra_free(void);

static const char * g_case_path; ///< The page's, for what is drawn for it (render_nested.h, render_alpha.h).
static const char * g_fonts_dir; ///< Where the pinned fonts were loaded from.
static void layout_refused(void * user, const GLAY_Refusal * r);
static GLAY_Result match_fonts(void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error * error);

#include "render_fonts.h"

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
/* A Japanese face of the fetched web-platform-tests checkout, listed after whatever a test names: a browser's system has a face
   for these characters, and without one they are all one missing glyph of a fractional advance, which ruby columns and a run of
   text place a fraction of a pixel apart. */
static struct {
  GFNT_Blob * blob;
  GFNT_Face * face;
} g_cjk;
/* The Arabic face of the checkout, one of those a browser's `system-ui` falls back to. */
static struct {
  GFNT_Blob * blob;
  GFNT_Face * face;
} g_arabic;
/* What a browser's system fallback would find, asked after everything a query lists: the geometric shapes the text faces
   lack (the triangles of `disclosure-open`), then Hangul and the ideographs the Japanese face has not. The shapes are the
   pinned monospace face's, held to their block: its other characters would draw text that no pinned face was meant for. */
static struct {
  const GFNT_Blob * blob; ///< Of g_fonts.
  GFNT_Face * face;
} g_shapes;
static const GFNT_Face ** g_lists[MAX_LISTS];
static size_t g_list_count;

/** The pinned family that stands for font name `i` of a query, one a browser's system would have, or NULL. `monospace` is no name of a font
    but one sole criterion, "that all glyphs have the same fixed width" (CSS Fonts 4, "monospace"), by which pages count columns; so a face
    that keeps it stands for that one and for the names a system answers with such a face. `math` is a font with a `MATH` table, which has
    the larger forms of operators. Lato stands for every other. */
static const char * stand_in_for(const WebFonts * wf, const GFNT_FontQuery * query, size_t i) {
  static const char * const fixed[] = {"monospace", "ui-monospace", "courier", "courier new"};
  static const char * const other[] = {"serif", "sans-serif", "cursive", "fantasy", "system-ui", "ui-serif", "ui-sans-serif", "ui-rounded",
      "arial", "helvetica", "times", "times new roman", "georgia", "verdana"};
  const size_t fixed_generic = 2, other_generic = 8;   /* the generic families, which come first: a name spelled as one is not it */
  const char * name = query->families[i];
  const bool named = query->family_named && query->family_named[i];
  if (named && wf_describes(wf, name)) {
    return NULL;
  }
  for (size_t k = 0; k < sizeof fixed / sizeof fixed[0]; k++) {
    if (strcasecmp(name, fixed[k]) == 0 && !(named && k < fixed_generic)) {
      return "DejaVuSansMono";
    }
  }
  if (strcasecmp(name, "math") == 0 && !named) {
    return "STIXTwoMath";
  }
  for (size_t k = 0; k < sizeof other / sizeof other[0]; k++) {
    if (strcasecmp(name, other[k]) == 0 && !(named && k < other_generic)) {
      return "Lato";
    }
  }
  return NULL;
}

/** The pinned family that stands for the first of the names a browser's system would have. */
static const char * stand_in(const WebFonts * wf, const GFNT_FontQuery * query) {
  for (size_t i = 0; i < query->family_count; i++) {
    const char * family = stand_in_for(wf, query, i);
    if (family) {
      return family;
    }
  }
  return "Lato";
}

/** The pinned family text is set in where no name of a query matches, as a browser has its default font; NULL: layout refuses. */
static const char * g_default_family;

/** The pinned family for the generic `math` where no name of a query matches; NULL: as for any other name. */
static const char * g_math_family;

/** Append the pinned face of `family` to the `n` of `found`, unless it is there. */
static void add_pinned(const char * family, const GFNT_Face ** found, size_t * n) {
  for (size_t k = 0; k < g_font_count; k++) {
    if (*n == MAX_FAMILIES || strcasecmp(family, g_fonts[k].family) != 0) {
      continue;
    }
    for (size_t m = 0; m < *n; m++) {
      if (found[m] == g_fonts[k].face) {
        return;
      }
    }
    found[(*n)++] = g_fonts[k].face;
  }
}

static void add_face(const GFNT_Face * face, const GFNT_Face ** found, size_t * n) {
  for (size_t m = 0; m < *n; m++) {
    if (found[m] == face) {
      return;
    }
  }
  if (face && *n < MAX_FAMILIES) {
    found[(*n)++] = face;
  }
}

/** add_pinned(), with the bold face of the family a browser's page is set in before its regular one where the query's weight is
    over 500, as CSS Fonts 4 searches a family of the two weights. Only Lato has a second weight here. */
static void add_weight(const GFNT_FontQuery * query, const char * family, const GFNT_Face ** found, size_t * n) {
  if (g_wpt_root && query->weight > 500 * 65536 && strcasecmp(family, "Lato") == 0) {
    add_pinned("LatoBold", found, n);
  }
  add_pinned(family, found, n);
}

/** What layout asks for fonts, `user` the WebFonts of the document it lays out: of each family the page's own faces, or else the pinned
    font of that name. */
static GLAY_Result match_fonts(void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error * error) {
  WebFonts * wf = (WebFonts *)user;
  const GFNT_Face * found[MAX_FAMILIES];
  const WebFace * webs[MAX_FAMILIES] = {NULL};
  size_t n = 0, of_page = 0;
  (void)error;
  out->variations = NULL;
  out->count = 0;
  out->faces = NULL;
  for (size_t i = 0; i < query->family_count; i++) {
    const WebFace * own[MAX_FAMILIES];
    size_t owned = of_page;
    for (size_t m = 0, k = 0; m < n; m++) {
      if (webs[m]) {
        own[k++] = webs[m];
      }
    }
    if (query->family_named && query->family_named[i] && wf_match(wf, query->families[i], query, own, &owned, MAX_FAMILIES)) {
      for (; of_page < owned; of_page++, n++) {
        if (n == MAX_FAMILIES) {
          die("the fonts", "more faces in one list than render keeps");
        }
        webs[n] = own[of_page];
        found[n] = own[of_page]->face;
      }
      continue;
    }
    add_weight(query, query->families[i], found, &n);
    /* A name of the system's fonts before any the pinned ones have: what stands for it comes first. */
    const char * family = !n && g_wpt_root ? stand_in_for(wf, query, i) : NULL;
    if (family) {
      add_weight(query, family, found, &n);
    }
    /* The generic `system-ui` is a whole system's face, which has more scripts than the one that stands for it. */
    if (g_wpt_root && strcasecmp(query->families[i], "system-ui") == 0 && !(query->family_named && query->family_named[i])) {
      add_weight(query, "Lato", found, &n);
      add_face(g_arabic.face, found, &n);
      add_face(g_cjk.face, found, &n);
    }
  }
  if ((!n || of_page) && g_wpt_root) {
    /* (After the page's own faces too, which may lack a character.) A test names fonts a browser's system would have: a pinned face stands for them, in the test and its reference alike. */
    add_weight(query, stand_in(wf, query), found, &n);
  }
  if (g_wpt_root) {
    add_face(g_cjk.face, found, &n);
    add_face(g_shapes.face, found, &n);
    add_pinned("NotoSansCJKkr", found, &n);
  }
  for (size_t i = 0; !n && g_math_family && i < query->family_count; i++) {
    if (strcasecmp(query->families[i], "math") == 0 && !(query->family_named && query->family_named[i])) {
      add_pinned(g_math_family, found, &n);
    }
  }
  for (size_t k = 0; !n && g_default_family && k < g_font_count; k++) {
    if (strcmp(g_fonts[k].family, g_default_family) == 0) {
      found[n++] = g_fonts[k].face;
    }
  }
  if (!n) {
    return GLAY_OK;
  }
  if (of_page) {
    wf_give(wf, query, found, webs, n, out);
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
/* The Japanese and Arabic faces of the checkout under `root`. A checkout without it is an error, so that a score is never taken without it. */
static void load_cjk(const char * root) {
  char path[4096];
  snprintf(path, sizeof path, "%s/fonts/mplus-1p-regular.woff", root);
  if (gfnt_blob_create_file(path, NULL, NULL, &g_cjk.blob, NULL) != GFNT_OK ||
      gfnt_face_load(g_cjk.blob, 0, NULL, NULL, &g_cjk.face, NULL) != GFNT_OK) {
    die(path, "cannot be loaded as a font (tools/wpt/fetch.sh puts it there)");
  }
  snprintf(path, sizeof path, "%s/fonts/noto/NotoNaskhArabic-regular.woff2", root);
  if (gfnt_blob_create_file(path, NULL, NULL, &g_arabic.blob, NULL) != GFNT_OK ||
      gfnt_face_load(g_arabic.blob, 0, NULL, NULL, &g_arabic.face, NULL) != GFNT_OK) {
    die(path, "cannot be loaded as a font (tools/wpt/fetch.sh puts it there)");
  }
}

/* The hyphenation patterns given to layout's context: none until load_hyphenation(). */
#define PAGE_HYPHENATION_LANGUAGES 4
static GLAY_HyphenationPatterns g_hyphenation[PAGE_HYPHENATION_LANGUAGES];
static size_t g_hyphenation_count;

/* The patterns of `dir` (tools/hyphen/fetch.sh puts them there): American English for text in `en`, and Dutch, Hungarian and
   pinyin, which the pages of css-text/hyphens/i18n are in. TeX's distribution has none for the other two of their languages,
   Uyghur and Cree. A directory without a file named here is an error, so that a score is never taken without it. */
static void load_hyphenation(const char * dir) {
  static const struct { const char * language, * file; bool exceptions; } table[PAGE_HYPHENATION_LANGUAGES] = {
      {"en", "en-us", true}, {"nl", "nl", true}, {"hu", "hu", false}, {"zh-Latn-pinyin", "zh-latn-pinyin", false}};
  for (size_t i = 0; i < PAGE_HYPHENATION_LANGUAGES; i++) {
    GLAY_HyphenationPatterns * p = &g_hyphenation[i];
    char path[4096];
    snprintf(path, sizeof path, "%s/hyph-%s.pat.txt", dir, table[i].file);
    p->patterns = read_file(path, &p->patterns_length);
    if (table[i].exceptions) {
      snprintf(path, sizeof path, "%s/hyph-%s.hyp.txt", dir, table[i].file);
      p->exceptions = read_file(path, &p->exceptions_length);
    }
    p->language = table[i].language;
  }
  g_hyphenation_count = PAGE_HYPHENATION_LANGUAGES;
}

static void load_fonts(const char * table, const char * dir) {
  g_fonts_dir = dir;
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
  for (size_t i = 0; i < g_font_count; i++) {
    static GFNT_CodeRange shapes = {0x25A0, 0x25FF};
    GFNT_FaceDescriptors described = {.ranges = &shapes, .range_count = 1};
    if (strcmp(g_fonts[i].family, "DejaVuSansMono") == 0) {
      g_shapes.blob = g_fonts[i].blob;
      if (gfnt_face_load_described(g_shapes.blob, 0, &described, NULL, NULL, &g_shapes.face, NULL) != GFNT_OK) {
        die(table, "the geometric shapes of DejaVuSansMono cannot be loaded");
      }
    }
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
static char g_refused[128]; /* the feature of the last refusal */

static void layout_refused(void * user, const GLAY_Refusal * r) {
  (void)user;
  g_layout_refusals++;
  snprintf(g_refused, sizeof g_refused, "%s", r && r->feature ? r->feature : "(unnamed)");
  if (!g_die_quiet) fprintf(stderr, "render: layout refuses %s (step %s)\n", r && r->feature ? r->feature : "(unnamed)", r && r->step ? r->step : "?");
}

/* A layout that failed. One that fails by name for a feature a later step builds (a measure has no way to report a refusal and
   go on) is said as a refusal, which tools/wpt/wpt.py reads as layout's, with the step. */
static _Noreturn void layout_failed(const char * case_path, GLAY_Result result, const GLAY_Error * error) {
  if (result == GLAY_ERR_UNSUPPORTED && error->field && !g_die_quiet) {
    fprintf(stderr, "render: layout cannot go on without %s\n", error->field);
  }
  die(case_path, error->message ? error->message : "layout failed");
}

/* The wider surface a case asks for (pixel-target): its pixels are numbers of that space, which is what the case's reference draws. */
static int g_target = GLAYPAINT_TARGET_SRGB;

#include "render_palette.h"
#include "render_widget.h"

/** The time of an animation on the picture of a page, which is taken as the page is first drawn: every animation is new there, running or
    paused, and its local time is 0. What it shows is its delays' and its keyframes' to say. */
static GMARK_CSS_Status page_animation_time(void * user, const void * element, const GMARK_CSS_Selector_List * pseudo,
    const GMARK_CSS_Anim_Effect * effect, double * time_ms, bool * known) {
  (void)user;
  (void)element;
  (void)pseudo;
  (void)effect;
  *time_ms = 0;
  *known = true;
  return GMARK_CSS_OK;
}

/** The time never moves, so that a style computed once stands: without this no style is kept between reads while there are keyframes, and a
    layout begun on one page of a document could not be carried on to the next. */
static uint64_t page_timeline_version(void * user) {
  (void)user;
  return 0;
}

static const GMARK_CSSOM_Layout_Interface g_page_layout = {
    .size = sizeof(GMARK_CSSOM_Layout_Interface), .animation_time = page_animation_time, .timeline_version = page_timeline_version};

/* Where the scroll markers and buttons are (CSS Overflow 5) is layout's to say, through its adapter, which is made
   after markup's (page_open()): these are defined where the page is. */
static uint64_t page_state(void * user, const GMARK_Tree_Node * element);
static uint64_t page_pseudo_state(void * user, const GMARK_Tree_Node * element, const GMARK_CSS_Selector_List * pseudo, size_t links);

/** One page, from its HTML to the layout the painter lowers. Every object the page owns is here or in the headers' globals, so that
    page_close() frees it all, after a failure too. One page at a time: the headers above keep the page's state in globals. */
typedef struct Page {
  char * html;
  size_t html_length;
  GLAY_Unit vw, vh;
  double dpr;
  GLAY_Fonts fonts;
  GMARK_Tree_Document * markup;
  GMARK_HTML_Result hr;
  GMARK_CSS_Markup_Adapter * css;
  GMARK_CSS_Selector_Match_Options mo;
  GMARK_CSSOM_Config config;
  GMARK_CSS_Environment cenv;
  GLAY_FontMetrics * metrics;
  GMARK_CSS_Conditions * conditions;
  GMARK_CSSOM_Document * doc;
  GMARK_CSSOM_Markup_Options bo;
  GMARK_CSSOM_Markup_Binding * binding;
  GMARK_CSS_Markup_Options shown;
  GMARK_CSS_Element_Interface elements;
  GMARK_CSS_Registry * registry;
  GLAY_MarkupTreeOptions to;
  GLAY_MarkupTree * adapter;
  GLAY_ContextOptions co;
  GLAY_Context * context;
  GLAY_Environment env;
  GLAY_ViewSource view;
  GLAY_LayoutResult * result;
  GLAY_Error error;
  GMARK_Tree_Mode mode;
  GLAYPAINT_Content content;
  GMARK_CSS_Sheet * sheet; /* a printed page's margins, as the user agent's style */
} Page;

/** The history a page is shown with: the page itself, which its own origin has seen, so a link of an empty `href` is visited and no other
    (Selectors 4, "Example Privacy-Preserving :visited Restrictions": a visit is matched only by an origin that could have observed it). */
static bool page_visited(void * user, const GMARK_Tree_Node * link) {
  GMARK_Tree_Attribute href;
  (void)user;
  return (gmark_tree_element_get_attribute(link, NULL, "href", &href) ||
             gmark_tree_element_get_attribute(link, GMARK_TREE_NS_XLINK, "href", &href)) &&
      href.value_length == 0;
}

static uint64_t page_state(void * user, const GMARK_Tree_Node * element) {
  const Page * pg = user;
  return top_state(NULL, element) | glay_markup_tree_state(pg->adapter, element);
}

static uint64_t page_pseudo_state(void * user, const GMARK_Tree_Node * element, const GMARK_CSS_Selector_List * pseudo, size_t links) {
  const Page * pg = user;
  return glay_markup_tree_pseudo_state(pg->adapter, element, pseudo, links);
}

/* The fragment of `element`'s own box in the tree under `f`, or NULL. */
static const GLAY_Fragment * pg_fragment_of(const Page * pg, const GLAY_Fragment * f, const GMARK_Tree_Node * element) {
  const GLAY_Box * box = glay_fragment_box(f);
  GLAY_Node node = NULL;
  if (box && !glay_box_anonymous(box) && glay_context_box_element(pg->context, box, &node) == GLAY_OK && node == (GLAY_Node)element) {
    return f;
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * inner = pg_fragment_of(pg, glay_fragment_child(f, i), element);
    if (inner) {
      return inner;
    }
  }
  return NULL;
}

/*
 * CSS Sizing 4, "Responsively-sized iframes". The page has been laid out with each frame at its default size. A frame that `frame-sizing`
 * sizes has its document loaded at the size it has, and, where that document opts in, what it measures is given to the frame, and the page is
 * laid out again. The pages are served from one origin; a frame of another has an origin of its own.
 */
static void pg_size_frames(Page * pg, const char * case_path) {
  static const char * const page_origin = "http://web-platform.test:8000", * const other_origin = "http://not-web-platform.test:8000";
  GMARK_Tree_Node * const root = gmark_tree_document_root(pg->markup);
  GLAY_Change changes[RI_SIZED_MAX];
  memset(changes, 0, sizeof changes);
  for (GMARK_Tree_Node * n = root; n && g_ri_sized_count < RI_SIZED_MAX; n = gmark_tree_node_next_in_order(root, n, false)) {
    const char * local = gmark_tree_element_local_name(n);
    GMARK_CSS_Computed_Style * style = NULL;
    const GLAY_Fragment * f;
    GLAY_FrameSizing axis;
    GLAYPAINT_Frame frame;
    GLAY_Unit padding[4];
    uint64_t version = 0;
    double size[2], border[4];
    bool found = false;
    static const char * const sides[4] = {"border-top-width", "border-right-width", "border-bottom-width", "border-left-width"};
    if (!local || strcmp(local, "iframe") != 0 ||
        pg->co.tree->style(pg->co.tree->user, (GLAY_Node)n, GLAY_PSEUDO_NONE, &style, &version, &pg->error) != GLAY_OK || !style) {
      continue;
    }
    axis = glay_frame_sizing(pg->registry, style);
    for (int i = 0; i < 4; i++) {
      const GMARK_CSS_Property_Id id = gmark_css_registry_find_property(pg->registry, sides[i], strlen(sides[i]));
      if (!glaypaint__read_length(gmark_css_computed_root(style, id), 1, 0, &border[i])) {
        border[i] = 0;
      }
    }
    gmark_css_computed_free(style);
    if (axis == GLAY_FRAME_SIZING_NONE || !(f = pg_fragment_of(pg, glay_layout_result_fragment(pg->result), n))) {
      continue;
    }
    if (!glay_fragment_padding(f, padding)) {
      memset(padding, 0, sizeof padding);
    }
    {
      const bool horizontal = glay_flow_inline_is_horizontal(glay_fragment_flow(f));
      const GLAY_LogicalSize own = glay_fragment_size(f);
      size[0] = glay_unit_to_px(horizontal ? own.inline_size : own.block_size) / pg->dpr - border[1] - border[3] -
          (glay_unit_to_px(padding[1]) + glay_unit_to_px(padding[3])) / pg->dpr;
      size[1] = glay_unit_to_px(horizontal ? own.block_size : own.inline_size) / pg->dpr - border[0] - border[2] -
          (glay_unit_to_px(padding[0]) + glay_unit_to_px(padding[2])) / pg->dpr;
    }
    memset(&frame, 0, sizeof frame);
    frame.dark = false;
    if (rn_frame(NULL, (GLAY_Node)n, size[0], size[1], pg->dpr, &frame, &found) != GLAYPAINT_OK || !found || !frame.result) {
      continue;
    }
    if (!gmark_html_responsive_embedded_sizing(g_rf[g_rf_count - 1].markup, page_origin, rn_same_origin(n) ? page_origin : other_origin) ||
        !glay_result_content_size(frame.result, frame.environment, &g_ri_sized[g_ri_sized_count].width,
            &g_ri_sized[g_ri_sized_count].height)) {
      continue;
    }
    g_ri_sized[g_ri_sized_count].element = n;
    g_ri_sized[g_ri_sized_count].axis = axis;
    g_ri_sized[g_ri_sized_count].initial_width = size[0];
    g_ri_sized[g_ri_sized_count].initial_height = size[1];
    changes[g_ri_sized_count].node = (GLAY_Node)n;
    changes[g_ri_sized_count].reasons = GLAY_CHANGE_REPLACED;
    g_ri_sized_count++;
  }
  if (!g_ri_sized_count) {
    return;
  }
  glay_layout_result_unref(pg->result);
  pg->result = NULL;
  if (glay_context_changed(pg->context, changes, g_ri_sized_count, &pg->error) != GLAY_OK) {
    die(case_path, pg->error.message);
  }
  {
    GLAY_Result laid = glay_context_layout(pg->context, &pg->env, &pg->result, &pg->error);
    if (laid != GLAY_OK) {
      layout_failed(case_path, laid, &pg->error);
    }
  }
}

/** Whether the next page_open() is of a document that is printed: `width` by `height` is then the size of its pages, their margins are
    half an inch where it has no `@page` rule of its own, the medium is `print`, and nothing is laid out: page_print() does that. */
static bool g_print;
/* A printed document is drawn a page at a time, and its finished pages let go (GLAY_ContextOptions::release_pages): render.c sets it. */
static bool g_release_pages;

/** What `@media` rules are evaluated in where pages `width` by `height` are printed: `width` and `height` are those of the page's area
    inside its default margins, whatever its `@page` rules say (both browsers). Printing is light whatever scheme the page names (both
    browsers), the user agent's override that `only` forbids (CSS Color Adjust 1): then the page's scheme is what is matched. */
static GMARK_CSS_Conditions * print_conditions(const GMARK_CSS_Registry * registry, const GMARK_CSS_Environment * env, bool only,
    int width, int height) {
  GMARK_CSS_Media_Environment media = gmark_css_media_environment_default(env);
  GMARK_CSS_Conditions_Options options = gmark_css_conditions_options_default();
  GMARK_CSS_Conditions * conditions = NULL;
  media.medium = GMARK_CSS_MEDIUM_PRINT;
  if (!only && media.forced_colors == GMARK_CSS_FORCED_COLORS_NONE) {
    media.prefers_color_scheme = GMARK_CSS_MQ_SCHEME_LIGHT;
  }
  media.scripting = GMARK_CSS_MQ_SCRIPTING_NONE;
  media.viewport.width = width - 96;
  media.viewport.height = height - 96;
  media.device.width = width;
  media.device.height = height;
  options.media = &media;
  options.policy = &g_wf_policy;
  if (gmark_css_conditions_new(registry, &options, &conditions) != GMARK_CSS_OK) {
    die("the media environment of a page", NULL);
  }
  return conditions;
}

/**
 * Parses, styles and lays out `length` bytes of HTML, which the page takes (they are freed with it). `case_path` is where its pictures
 * are found from, `browser` whose scrollbars it has. A `plain` page reads no case declarations: what a hostile input says in a `meta`
 * is not the harness's to obey. die() when a stage refuses the input.
 */
static void page_open(Page * pg, char * html, size_t length, const char * case_path, int width, int height, double dpr,
    const char * browser, bool plain) {
  bool clamped_size = false;
  memset(pg, 0, sizeof *pg);
  pg->html = html;
  pg->html_length = length;
  pg->dpr = dpr;
  g_case_path = case_path;
  (void)clamped_size;
  if (width <= 0 || height <= 0 || !glay_unit_from_px((double)width, &pg->vw, &clamped_size) ||
      !glay_unit_from_px((double)height, &pg->vh, &clamped_size)) {
    die("a viewport size is a positive whole number of CSS px", NULL);
  }
  if (g_print && (width <= 96 || height <= 96)) {
    die("a page is larger than its margins of half an inch", NULL);
  }
  pg->fonts.size = sizeof pg->fonts;
  pg->fonts.match = &match_fonts;
  pg->fonts.user = &g_wf;

  memset(&pg->hr, 0, sizeof pg->hr);
  if (g_wpt_root && !plain && rx_is_xhtml(case_path)) {
    pg->markup = rx_parse(pg->html, pg->html_length, case_path);
    g_rs_encoding = rx_sheet_encoding(pg->markup);
  }
  else {
    const GMARK_HTML_Parse_Options po = page_parse_options();
    const GMARK_HTML_Status status = gmark_html_parse(pg->html, pg->html_length, &po, &pg->markup, &pg->hr);
    g_rs_encoding = pg->hr.encoding ? gmark_encoding_for_label(pg->hr.encoding, strlen(pg->hr.encoding)) : GMARK_ENCODING_NONE;
    gmark_html_result_free(&pg->hr); /* a refusal keeps errors too */
    if (status != GMARK_HTML_OK) {
      die(case_path, "markup's HTML parser refused it");
    }
  }
  pg->mode = gmark_tree_document_mode(pg->markup);
  g_rs_quirks = pg->mode == GMARK_TREE_MODE_QUIRKS;
  if (plain) {
    memset(&g_ro, 0, sizeof g_ro);
  }
  else {
    ro_read(pg->markup, case_path);
  }

  memset(&pg->shown, 0, sizeof pg->shown);
  if (!plain) {
    read_top_layer(pg->markup, case_path);
  }
  pg->shown.state = page_state;
  pg->shown.visited = plain ? NULL : page_visited;
  pg->shown.pseudo_state = page_pseudo_state;
  pg->shown.user = pg;
  /* a web-platform-tests page has the address the tests' server would give it, which `:link-to()` resolves its links against */
  static char document_url[4200];
  const size_t root = g_wpt_root ? strlen(g_wpt_root) : 0;
  if (root && !plain && strncmp(case_path, g_wpt_root, root) == 0 && case_path[root] == '/' &&
      (size_t)snprintf(document_url, sizeof document_url, "http://web-platform.test%s", case_path + root) < sizeof document_url) {
    pg->shown.document_url = document_url;
  }
  if (gmark_css_registry_new(NULL, &pg->registry) != GMARK_CSS_OK || gmark_css_markup_adapter_new(pg->markup, &pg->shown, &pg->css) != GMARK_CSS_OK) {
    die(case_path, "the CSS adapter");
  }
  pg->mo = gmark_css_markup_match_options(pg->css);
  pg->config = gmark_cssom_config_default();
  pg->config.registry = pg->registry;
  pg->config.layout = &g_page_layout;
  pg->config.import = g_wpt_root ? &rs_import : NULL;
  pg->elements = *gmark_css_markup_interface(pg->css);
  pg->config.element_interface = &pg->elements;
  pg->elements.top_layer = top_in_layer;
  if (g_wpt_root) {
    rx_read_language(case_path, pg->markup);
    g_rx_element_lang = pg->elements.lang;
    pg->elements.lang = rx_lang;
  }
  pg->config.match_options = &pg->mo;
  pg->config.tree_version = &gmark_cssom_markup_tree_version;
  pg->config.tree_version_user = pg->markup;
  pg->cenv = gmark_css_environment_default();
  pg->cenv.resolve_url = g_wpt_root ? &rs_resolve : NULL;
  pg->cenv.device_pixel_ratio = pg->dpr;
  pg->cenv.small_viewport.width = pg->cenv.large_viewport.width = pg->cenv.dynamic_viewport.width = (double)(glay_unit_to_raw(pg->vw) / 64);
  pg->cenv.small_viewport.height = pg->cenv.large_viewport.height = pg->cenv.dynamic_viewport.height = (double)(glay_unit_to_raw(pg->vh) / 64);
  if (g_ro.forced) {
    /* Forced colors mode (Color Adjust 1): the emulation palette of the theme, which markup's default palette gives. */
    pg->cenv.forced_colors = g_ro.forced == 2 ? GMARK_CSS_FORCED_COLORS_DARK : GMARK_CSS_FORCED_COLORS_LIGHT;
    pg->cenv.system_color_palette = true;
  }
  else if (g_ro.pref_dark) {
    pg->cenv.color_scheme = GMARK_CSS_SCHEME_DARK;
    pg->cenv.system_color_palette = true;
  }
  /* HTML, `<meta name="color-scheme">`: what a root of `color-scheme: normal` supports. */
  pg->cenv.page_color_schemes = gmark_css_markup_page_color_schemes(pg->css);
  /* A system color is computed where it is named, so what inherits it keeps that color under a `color-scheme` of its own, as both
     browsers have it (CSS Color 4: the computed value of a system color is the corresponding color). */
  pg->cenv.system_color_palette = true;
  memset(&pg->error, 0, sizeof pg->error);
  if (glay_font_metrics_create(&pg->fonts, NULL, &pg->metrics, &pg->error) != GLAY_OK ||
      glay_font_metrics_environment(pg->metrics, &pg->cenv, &pg->error) != GLAY_OK) {
    die(case_path, pg->error.message);
  }
  pg->config.environment = &pg->cenv;
  pg->conditions = g_print ? print_conditions(pg->config.registry, &pg->cenv, gmark_css_markup_page_color_schemes_only(pg->css), width, height) : rn_conditions(pg->config.registry, &pg->cenv);
  pg->config.conditions = pg->conditions;
  if (gmark_cssom_document_new(&pg->config, &pg->doc) != GMARK_CSS_OK ||
      (!g_ro.no_ua && (gmark_cssom_document_register_html_ua_sheet(pg->doc, GMARK_CSS_HTML_UA_STANDARD, NULL, NULL) != GMARK_CSS_OK ||
          gmark_cssom_document_register_html_ua_sheet(pg->doc, GMARK_CSS_HTML_UA_CSS_MODULES, NULL, NULL) != GMARK_CSS_OK)) ||
      (pg->mode == GMARK_TREE_MODE_QUIRKS &&
          gmark_cssom_document_register_html_ua_sheet(pg->doc, GMARK_CSS_HTML_UA_QUIRKS, NULL, NULL) != GMARK_CSS_OK) ||
      gmark_cssom_document_register_html_presentational_hints(pg->doc, NULL, NULL) != GMARK_CSS_OK ||
      gmark_cssom_document_register_mathml_presentational_hints(pg->doc, NULL) != GMARK_CSS_OK) {
    die(case_path, "the CSSOM document or the user-agent sheet");
  }
  if (g_print) {
    static const char margins[] = "@page { margin: 0.5in }";
    GMARK_CSS_Tree * tree = NULL;
    if (gmark_css_parse_stylesheet(margins, sizeof margins - 1, NULL, &tree, NULL) != GMARK_CSS_OK ||
        gmark_css_sheet_compile(tree, pg->registry, NULL, &pg->sheet, NULL) != GMARK_CSS_OK ||
        gmark_cssom_document_register_sheet(pg->doc, GMARK_CSS_ORIGIN_USER_AGENT, pg->sheet, NULL) != GMARK_CSS_OK) {
      die(case_path, "the margins of a printed page");
    }
    gmark_css_tree_free(tree);
  }
  g_rp_doc = pg->doc;
  g_fm_doc = pg->doc;
  g_fm_registry = pg->registry;
  g_fm_on = g_ro.forms || g_wpt_root;
  if (g_fm_on && !g_ro.no_ua && !fm_register(pg->doc, pg->registry)) {
    die(case_path, "the style of the form controls");
  }
  if (g_ro.forced) {
    /* The user agent's own style of an element (a link's color, a button's) for forced colors mode: a second document over the same tree
       with the user agent sheets alone. */
    GMARK_CSSOM_Markup_Binding * ua_binding = NULL;
    GMARK_CSSOM_Markup_Options uo = gmark_cssom_markup_options_default();
    uo.shadow_trees = true;
    uo.html = false; /* no author sheet: the user agent's own style */
    uo.svg = false;
    if (gmark_cssom_document_new(&pg->config, &g_ua_doc) != GMARK_CSS_OK ||
        gmark_cssom_document_register_html_ua_sheet(g_ua_doc, GMARK_CSS_HTML_UA_STANDARD, NULL, NULL) != GMARK_CSS_OK ||
        gmark_cssom_document_register_html_ua_sheet(g_ua_doc, GMARK_CSS_HTML_UA_CSS_MODULES, NULL, NULL) != GMARK_CSS_OK ||
        (g_fm_on && !fm_register(g_ua_doc, pg->registry)) ||
        gmark_cssom_markup_binding_new(g_ua_doc, gmark_cssom_document_scope(g_ua_doc), pg->markup, &uo, &ua_binding) != GMARK_CSS_OK ||
        gmark_cssom_markup_sync(ua_binding, NULL) != GMARK_CSS_OK) {
      die(case_path, "the user agent style document");
    }
  }
  pg->bo = gmark_cssom_markup_options_default();
  pg->bo.shadow_trees = true;
  if (g_wpt_root) {
    const char * slash = strrchr(case_path, '/');
    snprintf(g_wpt_dir, sizeof g_wpt_dir, "%.*s", slash ? (int)(slash - case_path) : 1, slash ? case_path : ".");
    wpt_read_base(pg->markup);
    pg->bo.link = rs_link;
  }
  if (gmark_cssom_markup_binding_new(pg->doc, gmark_cssom_document_scope(pg->doc), pg->markup, &pg->bo, &pg->binding) != GMARK_CSS_OK ||
      gmark_cssom_markup_sync(pg->binding, NULL) != GMARK_CSS_OK) {
    die(case_path, "the CSSOM binding");
  }
  if (g_fm_on && !g_ro.no_ua && fm_add_parts(pg->markup) && gmark_cssom_markup_sync(pg->binding, NULL) != GMARK_CSS_OK) {
    die(case_path, "the CSSOM binding");
  }
  wf_open(&g_wf, pg->doc, case_path);
  pg->to = glay_markup_tree_options_default();
  pg->to.document = pg->doc;
  pg->to.tree = pg->markup;
  pg->to.registry = pg->registry;
  ri_set_directory(case_path);
  g_ri_sized_count = 0;
  pg->to.replaced = &ri_replaced;
  pg->to.html_rendering = &ri_html_rendering;
  pg->to.image = &ri_image;
  pg->to.image_alpha = &ra_image_alpha;
  pg->to.image_alpha_user = &pg->adapter;
  pg->to.top_layer = top_element;
  if (glay_markup_tree_create(&pg->to, &pg->adapter, &pg->error) != GLAY_OK) {
    die(case_path, pg->error.message);
  }
  pg->co = glay_context_options_default();
  pg->co.tree = fm_tree(glay_markup_tree_interface(pg->adapter));
  pg->co.registry = pg->registry;
  pg->co.strict = false;
  pg->co.math_extensions = g_ro.math_extensions;
  pg->co.refused = &layout_refused;
  pg->co.release_pages = g_release_pages;
  pg->co.fonts = &pg->fonts;
  pg->co.hyphenation = g_hyphenation_count ? g_hyphenation : NULL;
  pg->co.hyphenation_count = g_hyphenation_count;
  pg->co.font_metrics = pg->metrics;
  pg->co.mode = pg->mode == GMARK_TREE_MODE_QUIRKS           ? GLAY_DOCUMENT_QUIRKS
      : pg->mode == GMARK_TREE_MODE_LIMITED_QUIRKS ? GLAY_DOCUMENT_LIMITED_QUIRKS
                                               : GLAY_DOCUMENT_NO_QUIRKS;
  g_rn.page = pg->to;
  g_rn.context = pg->co;
  g_rn_env = &pg->env;
  g_rf_template.config = pg->config;
#ifdef PAGE_RESTYLES
  /* The program reports every element an edit restyles, and has the context check it. */
  pg->co.restyles_reported = true;
  pg->co.check_restyles = true;
#endif
  if (glay_context_create(&pg->co, &pg->context, &pg->error) != GLAY_OK) {
    die(case_path, pg->error.message);
  }
  memset(&pg->view, 0, sizeof pg->view);
  pg->view.size = sizeof pg->view;
  pg->view.relevant = on_screen;
  pg->view.state = rv_state;
  if (!plain) {
    rv_read_scrolls(pg->markup, case_path);
  }
  memset(&pg->env, 0, sizeof pg->env);
  pg->env.view = &pg->view;
  pg->env.version = 1;
  pg->env.viewport_width = pg->vw;
  pg->env.viewport_height = pg->vh;
  /* The platform's scrollbars of the browser the case is recorded in (an eighth argument; none by default, so a case
     recorded in both browsers has no scrollbar that takes room). Both browsers' screenshots show none of the root's
     (tools/pixels/PROBES.md section 1), so the cases leave the root without. */
  {
    double auto_px = 0, thin_px = 0;
    bool clamped = false;
    if (!rv_thickness(browser, &auto_px, &thin_px)) {
      die("the browser a scrollbar's thickness is for is chromium, firefox or none", browser);
    }
    if (g_ro.thickness_set) {
      auto_px = g_ro.auto_px;
      thin_px = g_ro.thin_px;
    }
    pg->env.scrollbar_thickness = glay_unit_from_raw((int64_t)(auto_px * 64), &clamped);
    pg->env.scrollbar_thin_thickness = glay_unit_from_raw((int64_t)(thin_px * 64), &clamped);
  }
  pg->env.device_pixel_ratio = pg->dpr;
  g_ri_ratio = pg->dpr;
  g_ri_width = (double)(glay_unit_to_raw(pg->vw) / 64);
  if (g_print) {
    return;
  }
  {
    GLAY_Result laid = glay_context_layout(pg->context, &pg->env, &pg->result, &pg->error);
    if (laid != GLAY_OK) {
      layout_failed(case_path, laid, &pg->error);
    }
  }
  pg_size_frames(pg, case_path);
  g_rv_live = rv_resolve(pg->context, pg->result, case_path);
  if (g_rv_live && g_rv_layout_after) {
    /* The scroll positions are known in the flows of their containers now. A page laid out before it scrolled has the
       painter shift what the scroll moves (the default of a case); one laid out again at the positions has layout judge
       position-visibility there, and what the painter shifts is then nothing, for layout remembers the positions. */
    glay_layout_result_unref(pg->result);
    pg->result = NULL;
    {
      GLAY_Result laid = glay_context_layout(pg->context, &pg->env, &pg->result, &pg->error);
      if (laid != GLAY_OK) {
        layout_failed(case_path, laid, &pg->error);
      }
    }
  }
  if (g_layout_refusals) {
    die(case_path, "layout refused part of the page, which is not the painter's to paint around");
  }
}

static void unload_fonts(void) {
  gfnt_face_free(g_shapes.face);
  gfnt_face_free(g_cjk.face);
  gfnt_blob_destroy(g_cjk.blob);
  gfnt_face_free(g_arabic.face);
  gfnt_blob_destroy(g_arabic.blob);
  gfnt_fontset_free(g_wf_local);
  g_wf_local = NULL;
  for (size_t i = 0; i < g_font_count; i++) {
    gfnt_face_free(g_fonts[i].face);
    gfnt_blob_destroy(g_fonts[i].blob);
  }
  g_font_count = 0;
}

/** A painter for the page. `base` gives the limits, the allocator and `strict`; the rest is what the page declares. */
static GLAYPAINT_Painter * page_painter(Page * pg, const GLAYPAINT_Options * base, const char * fonts_dir, GLAYPAINT_Result * why) {
  GLAYPAINT_Painter * painter = NULL;
  GLAYPAINT_Error perror;
  GLAYPAINT_Result r;
  {
    GLAYPAINT_Options po = glaypaint_options_default();
    po.registry = pg->registry;
    pg->content = g_ri_content;
    pg->content.palette_values = &rp_palette_values;
    pg->content.element = &content_element;
    pg->content.element_node = &rn_element_node;
    pg->content.document_element = &ri_document_element;
    pg->content.foreign = &rn_foreign;
    pg->content.frame = &rn_frame;
    if (!g_rn.fonts) {
      rn_fonts(fonts_dir);
    }
    pg->content.svg_fonts = g_rn.fonts;
    pg->content.user = pg->markup;
    if (g_ro.no_requests) {
      pg->content.image_request = NULL;
    }
    po.content = &pg->content;
    po.target_space = g_target;
    po.scrollbar_buttons = g_ro.buttons;
    po.print_economy = g_ro.economy;
    po.exact_glyph_positions = g_print; /* a browser's print is vectors, as its PDF keeps them */
    po.forced_backplate = g_ro.backplate;
    if (g_ro.set_count) {
      po.highlights = &g_ro.highlights;
    }
    po.platform = &g_platform;
    if (g_ro.widget || g_fm_on) {
      po.widgets = &g_widgets;
    }
    po.tree = fm_tree(glay_markup_tree_interface(pg->adapter));
    if (base && base->tree) {
      po.tree = base->tree; /* a check's own wrapping of the page's tree */
    }
    if (base) {
      po.limits = base->limits;
      po.allocator = base->allocator;
      po.strict = base->strict;
      po.tag = base->tag;
      po.tag_user = base->tag_user;
    }
    r = glaypaint_painter_create(&po, &painter, &perror);
  }
  if (why) {
    *why = r;
  }
  return painter;
}

/* What page_raster holds while it renders: file-scope, so that a die() that longjmps out of it leaves them to be released. */
static GIMG_Raster * g_page_raster;
static uint32_t g_sheet_room; /* how far the sheet a page is printed on goes past it, device px */
static uint32_t g_zoom = 1; /* pixels of the raster to a device px of the list, along each axis */
static GSHSCENE_Sink * g_page_sink;
static GSHSCENE_Report * g_page_report;
static size_t g_draw_budget; /* the most memory the sink may draw with, in bytes; 0: no budget (GLAYPAINT_DRAW_BUDGET) */

/**
 * Layout frees much that the C library keeps, and the sink's memory for a page is mapped on top of it. A program that draws after it
 * lays out gives it back first, where the platform has a way to: that is the program's business, not a library's.
 */
static void give_back_freed(void) {
#if defined(__GLIBC__)
  malloc_trim(0);
#endif
}

static void page_raster_release(void) {
  gimg_raster_destroy(g_page_raster);
  gshscene_report_destroy(g_page_report);
  gshscene_sink_destroy(g_page_sink);
  g_page_raster = NULL;
  g_page_report = NULL;
  g_page_sink = NULL;
}

/**
 * The list in pixels: a raster of the viewport at the page's ratio, in the case's target space. Returns 0, or EXIT_REFUSED when the
 * scene left a part out (each reason printed). die() when the render fails.
 */
static int page_raster(const Page * pg, GSHSCENE_List * list, GIMG_Raster ** out) {
  GIMG_Pixel_Format format = GIMG_PIXEL_RGBA8;
  GSHSCENE_Target target;
  GSHSCENE_Render_Request request;
  int status = 0;
  {
    uint32_t w = (uint32_t)(glay_unit_to_raw(pg->vw) / 64 * pg->dpr + 0.5) * g_zoom + 2 * g_sheet_room, h = (uint32_t)(glay_unit_to_raw(pg->vh) / 64 * pg->dpr + 0.5) * g_zoom + 2 * g_sheet_room;
    /* A filter sees what its region holds beyond the viewport, so the render covers the regions' reach too, within a bound,
       and the viewport is what is kept. */
    GSHSCENE_Rect reach;
    int found = 0;
    uint32_t left = 0, top = 0, width = w, height = h;
    /* (the page in the list's own pixels) */
    const GSHSCENE_Rect extent = {-(int64_t)g_sheet_room, -(int64_t)g_sheet_room, ((int64_t)w - g_sheet_room) / g_zoom, ((int64_t)h - g_sheet_room) / g_zoom};
    if (gshscene_filter_reach(list, NULL, &extent, NULL, &reach, &found) != GSHSCENE_OK) {
      die("the render setup", "the filters' reach");
    }
    if (found) {
      const int64_t bound = 1024; /* (device pixels a side: a list asks for as much as its longest offset) */
      reach.x0 *= g_zoom;
      reach.y0 *= g_zoom;
      reach.x1 *= g_zoom;
      reach.y1 *= g_zoom;
      reach.x0 += g_sheet_room;
      reach.y0 += g_sheet_room;
      reach.x1 += g_sheet_room;
      reach.y1 += g_sheet_room;
      left = reach.x0 >= 0 ? 0 : (uint32_t)(reach.x0 < -bound ? bound : -reach.x0);
      top = reach.y0 >= 0 ? 0 : (uint32_t)(reach.y0 < -bound ? bound : -reach.y0);
      width = w + left + (reach.x1 <= (int64_t)w ? 0 : (uint32_t)(reach.x1 - w > bound ? bound : reach.x1 - w));
      height = h + top + (reach.y1 <= (int64_t)h ? 0 : (uint32_t)(reach.y1 - h > bound ? bound : reach.y1 - h));
    }
    give_back_freed();
    if (gimg_raster_create(width, height, &format, GIMG_RASTER_OWNED, NULL, 0, &g_page_raster) != GIMG_OK ||
        gshcpu_sink_create_within(NULL, NULL, NULL, g_draw_budget, &g_page_sink) != GSHCPU_OK || gshscene_report_create(NULL, NULL, &g_page_report) != GSHSCENE_OK) {
      die("the render setup", NULL);
    }
    if (g_target != GLAYPAINT_TARGET_SRGB) {
      GCOL_Color_Info info = *gimg_raster_color_info_const(g_page_raster);
      info.transfer = GCOL_TRANSFER_SRGB;
      if (!gcol_color_info_set_gamut(&info, g_target == GLAYPAINT_TARGET_DISPLAY_P3 ? GCOL_PRIMARIES_DISPLAY_P3 : GCOL_PRIMARIES_BT2020) ||
          gimg_raster_set_color_info(g_page_raster, &info) != GIMG_OK) {
        die("the render setup", "the target's space");
      }
    }
    memset(&target, 0, sizeof target);
    target.kind = GSHSCENE_TARGET_RASTER;
    target.surface = g_page_raster;
    /* The painter's list is in device pixels already: the target takes it as it is, or enlarged. */
    GSHGEOM_Map moved;
    if ((g_zoom == 1 ? gshgeom_map_identity(2, &target.map) : gshgeom_map_scale(2, g_zoom, g_zoom, 1, &target.map)) != GSHGEOM_OK ||
        ((left || top || g_sheet_room) && (gshgeom_map_translate(2, left + g_sheet_room, top + g_sheet_room, 0, &moved) != GSHGEOM_OK ||
                                              gshgeom_map_compose(&moved, &target.map, &target.map) != GSHGEOM_OK))) {
      die("the render setup", "the map");
    }
    memset(&request, 0, sizeof request);
    request.list = list;
    request.target = &target;
    request.report = g_page_report;
    GSHSCENE_Job job;
    memset(&job, 0, sizeof job);
    GSHSCENE_Result rendered = gshscene_sink_begin(g_page_sink, &request, &job);
    if (rendered == GSHSCENE_OK) {
      rendered = gshscene_sink_wait(g_page_sink, &job);
    }
    if (rendered != GSHSCENE_OK) {
      die("shape-cpu: the render failed", gshscene_result_string(rendered));
    }
    if (g_draw_budget) {
      fprintf(stderr, "drawn in bands: %zu\n", (size_t)gshscene_job_impl_value(&job));
    }
    /* A sink that leaves something out says so in its report, and a picture with a part missing is never scored: what the scene
       refused is reported, not dropped. */
    {
      GSHSCENE_Report_Summary sum;
      if (gshscene_report_summary(g_page_report, &sum) != GSHSCENE_OK) {
        die("shape-cpu", "the report");
      }
      if (sum.by_class[GSHSCENE_ENTRY_REFUSED] > 0) {
        for (size_t i = 0; i < gshscene_report_count(g_page_report); i++) {
          GSHSCENE_Report_Entry e;
          if (gshscene_report_entry(g_page_report, i, &e) == GSHSCENE_OK && e.entry_class == GSHSCENE_ENTRY_REFUSED) {
            fprintf(stderr, "refused by the scene: %s\n", gshscene_reason_string(e.reason));
          }
        }
        status = EXIT_REFUSED;
        goto finished;
      }
    }
    if (width != w || height != h) {
      GIMG_Raster * kept = NULL;
      if (gimg_raster_create(w, h, &format, GIMG_RASTER_OWNED, NULL, 0, &kept) != GIMG_OK ||
          gimg_raster_set_color_info(kept, gimg_raster_color_info_const(g_page_raster)) != GIMG_OK) {
        die("the render setup", "the viewport's raster");
      }
      for (uint32_t y = 0; y < h; y++) {
        memcpy((uint8_t *)gimg_raster_pixels(kept) + (size_t)y * gimg_raster_stride_bytes(kept),
            (const uint8_t *)gimg_raster_pixels(g_page_raster) + (size_t)(y + top) * gimg_raster_stride_bytes(g_page_raster) + (size_t)left * 4, (size_t)w * 4);
      }
      gimg_raster_destroy(g_page_raster);
      g_page_raster = kept;
    }
  }
finished:
  *out = status ? NULL : g_page_raster;
  if (!status) {
    g_page_raster = NULL;
  }
  page_raster_release();
  return status;
}

/**
 * The determinism hashes of a painting: the content hash of the list (interned as a picture of the store) and an FNV-1a of the
 * raster's rows. Both are the same on every host, byte order and word size alike. die() when the list cannot be interned.
 */
static void page_hashes(GSHSCENE_Store * store, const GSHSCENE_List * list, const GIMG_Raster * raster, uint64_t * of_list,
    uint64_t * of_pixels) {
  const GSHSCENE_Resource * picture = NULL;
  uint64_t h = UINT64_C(0xcbf29ce484222325);
  if (gshscene_store_intern_picture(store, list, &picture) != GSHSCENE_OK) {
    die("the list's hash", "it cannot be interned");
  }
  *of_list = gshscene_resource_hash(picture);
  gshscene_resource_release(picture);
  for (uint32_t y = 0; y < gimg_raster_height(raster); y++) {
    const uint8_t * row = (const uint8_t *)gimg_raster_pixels_const(raster) + (size_t)y * gimg_raster_stride_bytes(raster);
    for (size_t x = 0; x < (size_t)gimg_raster_width(raster) * 4; x++) {
      h = (h ^ row[x]) * UINT64_C(0x100000001b3);
    }
  }
  *of_pixels = h;
}

/** Frees the page and what the headers kept for it. The fonts stay loaded. The painter, the store and the lists are the caller's and
    are destroyed before this. */
static void page_close(Page * pg) {
  rn_free();
  gvec_fonts_free(g_rn.fonts);
  gfnt_fontset_free(g_rn.set);
  memset(&g_rn, 0, sizeof g_rn);
  g_rf_count = 0;
  g_rn_env = NULL;
  glay_layout_result_unref(pg->result);
  glay_context_destroy(pg->context);
  glay_markup_tree_destroy(pg->adapter);
  gmark_cssom_markup_binding_free(pg->binding);
  gmark_cssom_document_release(pg->doc);
  gmark_css_conditions_free(pg->conditions);
  gmark_css_sheet_free(pg->sheet);
  glay_font_metrics_destroy(pg->metrics);
  wf_close(&g_wf);
  gmark_css_markup_adapter_free(pg->css);
  gmark_css_registry_free(pg->registry);
  gmark_tree_document_free(pg->markup);
  free(pg->html);
  ri_free();
  ra_free();
  g_ri_count = 0;
  for (size_t i = 0; i < g_list_count; i++) {
    free(g_lists[i]);
  }
  g_list_count = 0;
  g_top_count = 0;
  g_layout_refusals = 0;
  g_rv_scroll_count = 0;
  g_rv_live = false;
  g_rv_layout_after = false;
  g_rp_doc = NULL;
  g_target = GLAYPAINT_TARGET_SRGB;
  memset(pg, 0, sizeof *pg);
}

#include "render_alpha.h"

#endif
