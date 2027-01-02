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
 * An XHTML page of web-platform-tests, which its server sends as XML and a browser parses as XML. Part of page.h.
 */

#ifndef GHOTI_IO_GLAYPAINT_HARNESS_RENDER_XHTML_H
#define GHOTI_IO_GLAYPAINT_HARNESS_RENDER_XHTML_H

/**
 * The DTD a browser supplies in place of the one a document type of these public identifiers names (HTML, "Parsing XML documents"): it
 * declares HTML's named character references. Only those the page writes are declared, each as HTML's parser reads it.
 */
static const char * const g_rx_public_ids[] = {
  "-//W3C//DTD XHTML 1.0 Transitional//EN", "-//W3C//DTD XHTML 1.1//EN", "-//W3C//DTD XHTML 1.0 Strict//EN",
  "-//W3C//DTD XHTML 1.0 Frameset//EN", "-//W3C//DTD XHTML Basic 1.0//EN", "-//W3C//DTD XHTML 1.1 plus MathML 2.0//EN",
  "-//W3C//DTD XHTML 1.1 plus MathML 2.0 plus SVG 1.1//EN", "-//W3C//DTD MathML 2.0//EN", "-//WAPFORUM//DTD XHTML Mobile 1.0//EN",
  "-//WAPFORUM//DTD XHTML Mobile 1.1//EN", "-//WAPFORUM//DTD XHTML Mobile 1.2//EN",
};

typedef struct {
  const char * page;
  size_t page_length, at;
  char * text; /**< the declarations */
  size_t length, capacity;
} RxDtd;

static void rx_append(RxDtd * dtd, const char * text) {
  const size_t n = strlen(text);
  if (dtd->length + n + 1 > dtd->capacity) {
    dtd->capacity = (dtd->length + n + 1) * 2;
    if (!(dtd->text = realloc(dtd->text, dtd->capacity))) {
      die("out of memory", NULL);
    }
  }
  memcpy(dtd->text + dtd->length, text, n + 1);
  dtd->length += n;
}

/** Declare the named character reference `name`, if HTML has it. XML's own five need no declaration. */
static void rx_declare(RxDtd * dtd, const char * name) {
  static const char * const own[] = {"amp", "apos", "gt", "lt", "quot"};
  char said[96], piece[32];
  GMARK_Tree_Document * document = NULL;
  GMARK_HTML_Result result = {0};
  const GMARK_HTML_Parse_Options po = page_parse_options();
  const char * value = NULL;
  size_t length = 0, points = 0;
  uint32_t last = 0;
  for (size_t i = 0; i < sizeof own / sizeof *own; i++) {
    if (strcmp(name, own[i]) == 0) {
      return;
    }
  }
  snprintf(said, sizeof said, "<!ENTITY %s '", name);
  if (dtd->text && strstr(dtd->text, said)) {
    return;
  }
  snprintf(said, sizeof said, "<!doctype html><body>&%s;", name);
  if (gmark_html_parse(said, strlen(said), &po, &document, &result) != GMARK_HTML_OK) {
    die("markup's HTML parser refused a character reference", name);
  }
  gmark_html_result_free(&result);
  for (GMARK_Tree_Node * n = gmark_tree_document_root(document); n; n = next_in_document(n)) {
    if (gmark_tree_node_kind(n) == GMARK_TREE_KIND_TEXT) {
      value = gmark_tree_node_data(n, &length);
    }
  }
  /* A name HTML does not have is left as text, whole or after the shorter name it begins with, and so ends in its `;`. */
  for (size_t i = 0; i < length; points++) {
    const unsigned char b = (unsigned char)value[i];
    const size_t bytes = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
    last = bytes == 1 ? b : b & (0x7Fu >> bytes);
    for (size_t k = 1; k < bytes; k++) {
      last = last << 6 | ((unsigned char)value[i + k] & 0x3F);
    }
    i += bytes;
  }
  if (points && !(points > 1 && last == ';')) {
    snprintf(said, sizeof said, "<!ENTITY %s '", name);
    rx_append(dtd, said);
    for (size_t i = 0; i < length;) {
      const unsigned char b = (unsigned char)value[i];
      const size_t bytes = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
      uint32_t c = bytes == 1 ? b : b & (0x7Fu >> bytes);
      for (size_t k = 1; k < bytes; k++) {
        c = c << 6 | ((unsigned char)value[i + k] & 0x3F);
      }
      i += bytes;
      /* `<` and `&` by XML's own names: by number they would be markup where the entity is referenced (XML 1.0 4.5). */
      snprintf(piece, sizeof piece, "&#%u;", (unsigned)c);
      rx_append(dtd, c == '<' ? "&lt;" : c == '&' ? "&amp;" : piece);
    }
    rx_append(dtd, "'>");
  }
  gmark_tree_document_free(document);
}

static void rx_declare_written(RxDtd * dtd) {
  rx_append(dtd, "");
  for (size_t i = 0; i < dtd->page_length; i++) {
    char name[40]; /* HTML's longest is 31 */
    size_t n = 0;
    if (dtd->page[i] != '&') {
      continue;
    }
    while (i + 1 + n < dtd->page_length && n < sizeof name - 1 && isalnum((unsigned char)dtd->page[i + 1 + n])) {
      n++;
    }
    if (n && isalpha((unsigned char)dtd->page[i + 1]) && i + 1 + n < dtd->page_length && dtd->page[i + 1 + n] == ';') {
      memcpy(name, dtd->page + i + 1, n);
      name[n] = '\0';
      rx_declare(dtd, name);
    }
  }
}

static GMARK_XML_Source_Read_Result rx_read(void * handle, unsigned char * buffer, size_t capacity, size_t * bytes_read) {
  RxDtd * const dtd = (RxDtd *)handle;
  size_t n = dtd->length - dtd->at;
  n = n < capacity ? n : capacity;
  memcpy(buffer, dtd->text + dtd->at, n);
  dtd->at += n;
  *bytes_read = n;
  return n ? GMARK_XML_SOURCE_DATA : GMARK_XML_SOURCE_EOF;
}

static void rx_close(void * handle) {
  (void)handle;
}

/** The entities for a document type of XHTML or MathML, by its public identifier; no other external text is read. */
static GMARK_XML_Resolver_Result rx_resolve(const GMARK_XML_Resolve_Request * request, void * user, GMARK_XML_External_Source * out) {
  RxDtd * const dtd = (RxDtd *)user;
  size_t i = 0;
  if (request->kind != GMARK_XML_RESOURCE_EXTERNAL_SUBSET || !request->public_id) {
    return GMARK_XML_RESOLVER_DECLINED;
  }
  while (i < sizeof g_rx_public_ids / sizeof *g_rx_public_ids && strcmp(request->public_id, g_rx_public_ids[i]) != 0) {
    i++;
  }
  if (i == sizeof g_rx_public_ids / sizeof *g_rx_public_ids) {
    return GMARK_XML_RESOLVER_DECLINED;
  }
  rx_declare_written(dtd);
  dtd->at = 0;
  *out = (GMARK_XML_External_Source){dtd, g_rx_public_ids, "about:xhtml", rx_read, rx_close};
  return GMARK_XML_RESOLVER_OPENED;
}

/** Whether the test server sends the file as `application/xhtml+xml`. */
static bool rx_is_xhtml(const char * path) {
  const char * const dot = strrchr(path, '.');
  return dot && (strcmp(dot, ".xht") == 0 || strcmp(dot, ".xhtml") == 0);
}

/** The tree of an XHTML page. A page that is not well-formed ends the run, as it ends in an error page in a browser. */
static GMARK_Tree_Document * rx_parse(const char * text, size_t length, const char * path) {
  GMARK_XML_Parse_Options options = gmark_xml_parse_options_default();
  GMARK_XML_Error error;
  GMARK_Tree_Document * tree = NULL;
  RxDtd dtd = {text, length, 0, NULL, 0, 0};
  options.dtd_mode = GMARK_XML_DTD_PROCESS;
  options.external_access = GMARK_XML_EXTERNAL_ACCESS_ALLOW;
  options.resolver = &rx_resolve;
  options.resolver_user_data = &dtd;
  if (gmark_xml_parse(text, length, &options, &tree, &error) != GMARK_XML_OK) {
    char why[200];
    snprintf(why, sizeof why, "markup's XML parser refused it at line %zu: %s", error.line, error.message ? error.message : "");
    die(path, why);
  }
  free(dtd.text);
  return tree;
}

/**
 * The encoding a sheet of an XHTML page has where it states none: the one a `meta` of the page states for `Content-Type`, else UTF-8. The
 * page's own text is not read in it (both pinned browsers).
 */
static GMARK_Encoding rx_sheet_encoding(GMARK_Tree_Document * markup) {
  char type[64], charset[64];
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = next_in_document(n)) {
    GMARK_Tree_Attribute at, content;
    const char * local = gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT ? gmark_tree_element_local_name(n) : NULL;
    if (local && strcmp(local, "meta") == 0 && gmark_tree_element_get_attribute(n, NULL, "http-equiv", &at) && at.value_length == 12 &&
        strncasecmp(at.value, "content-type", 12) == 0 && gmark_tree_element_get_attribute(n, NULL, "content", &content)) {
      rs_content_type(content.value, content.value_length, type, sizeof type, charset, sizeof charset);
      const GMARK_Encoding encoding = charset[0] ? gmark_encoding_for_label(charset, strlen(charset)) : GMARK_ENCODING_NONE;
      if (encoding != GMARK_ENCODING_NONE) {
        return encoding;
      }
    }
  }
  return GMARK_ENCODING_UTF_8;
}

/**
 * The language the page's `Content-Language` states, or "" (HTML, "language": it is the page's where no element states one): the `meta`'s,
 * which sets the pragma-set default language, else the header's.
 */
static char g_rx_language[64];
static bool (*g_rx_element_lang)(void * user, GMARK_CSS_Element_Handle element, GMARK_CSS_String * out);

static void rx_read_language(const char * path, GMARK_Tree_Document * markup) {
  char name[4900], line[512];
  FILE * f;
  g_rx_language[0] = '\0';
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = next_in_document(n)) {
    GMARK_Tree_Attribute at, content;
    const char * local = gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT ? gmark_tree_element_local_name(n) : NULL;
    if (local && strcmp(local, "meta") == 0 && gmark_tree_element_get_attribute(n, NULL, "http-equiv", &at) && at.value_length == 16 &&
        strncasecmp(at.value, "content-language", 16) == 0 && gmark_tree_element_get_attribute(n, NULL, "content", &content) &&
        content.value_length && content.value_length < sizeof line && !memchr(content.value, ',', content.value_length)) {
      memcpy(line, content.value, content.value_length);
      line[content.value_length] = '\0';
      sscanf(line, " %63[^ \t\r\n]", g_rx_language);
    }
  }
  if (g_rx_language[0]) {
    return;
  }
  if (snprintf(name, sizeof name, "%s.headers", path) >= (int)sizeof name || !(f = fopen(name, "rb"))) {
    return;
  }
  while (fgets(line, sizeof line, f)) {
    /* A list of languages states none. */
    if (strncasecmp(line, "content-language:", 17) == 0 && !strchr(line, ',')) {
      sscanf(line + 17, " %63[^ \t\r\n]", g_rx_language);
    }
  }
  fclose(f);
}

static bool rx_lang(void * user, GMARK_CSS_Element_Handle element, GMARK_CSS_String * out) {
  if (g_rx_element_lang && g_rx_element_lang(user, element, out)) {
    return true;
  }
  out->data = g_rx_language;
  out->length = strlen(g_rx_language);
  return out->length > 0;
}

#endif /* GHOTI_IO_GLAYPAINT_HARNESS_RENDER_XHTML_H */
