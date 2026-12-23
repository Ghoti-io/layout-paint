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
 * The style sheets a page of web-platform-tests loads: by `<link rel=stylesheet>` and by `@import`, from the checkout and from `data:` URLs. Each is
 * read as the test server serves it, with the `Content-Type` of the `.headers` file beside it, and decoded as CSS Syntax 3, 3.2 says. Part of page.h.
 */

#ifndef GHOTI_IO_GLAYPAINT_HARNESS_RENDER_SHEETS_H
#define GHOTI_IO_GLAYPAINT_HARNESS_RENDER_SHEETS_H

/** Deepest chain of `@import` that is followed; the files of the chain that is being read are here, so that a cycle is seen. */
#define RS_DEPTH 16
static char g_rs_chain[RS_DEPTH + 1][4800];

static bool g_rs_quirks;               ///< The page is in quirks mode, where a sheet of its own origin may be served as any type.
static GMARK_Encoding g_rs_encoding;   ///< The page's encoding, which a sheet without one of its own has.

static bool ri_data_file(const char * url, size_t length, char * name, size_t name_size, char * path, size_t path_size);

/** The file a URL in a sheet names: beside the sheet when `base` is its file, else beside the page; a `data:` URL is written to one. */
static bool rs_path(const char * url, size_t length, const char * base, char * out, size_t size) {
  const char * const slash = base ? strrchr(base, '/') : NULL;
  if (length > 5 && strncasecmp(url, "data:", 5) == 0) {
    char name[64];
    return ri_data_file(url, length, name, sizeof name, out, size);
  }
  for (size_t i = 0; i < length; i++) {
    if (url[i] == ':') {
      return false;
    }
    if (url[i] == '?' || url[i] == '#') {
      length = i;
    }
  }
  if (!length) {
    return false;
  }
  if (url[0] == '/' || !slash) {
    return wpt_path(url, length, out, size);
  }
  if ((size_t)snprintf(out, size, "%.*s/%.*s", (int)(slash - base), base, (int)length, url) >= size) {
    return false;
  }
  wpt_unescape(out);
  return true;
}

/**
 * A relative URL in a sheet that is a file, as one from the root of the checkout, which is how the page names it (`wpt_path()`). One that has a
 * scheme, starts at the root or is a fragment alone is kept as it is, as every URL of the page's own `<style>` is, which has no base.
 */
static bool rs_resolve(void * user, const char * base, size_t base_length, const char * url, size_t url_length, GMARK_CSS_String * out) {
  static char text[4800];
  const size_t root = g_wpt_root ? strlen(g_wpt_root) : 0;
  size_t directory = base_length;
  int n;
  (void)user;
  while (directory && base[directory - 1] != '/') {
    directory--;
  }
  if (!root || directory <= root || strncmp(base, g_wpt_root, root) != 0 || !url_length || url[0] == '/' || url[0] == '#') {
    return false;
  }
  for (size_t i = 0; i < url_length && url[i] != '/' && url[i] != '?' && url[i] != '#'; i++) {
    if (url[i] == ':') {
      return false;
    }
  }
  n = snprintf(text, sizeof text, "%s%.*s%.*s", base[root] == '/' ? "" : "/", (int)(directory - root), base + root, (int)url_length, url);
  if (n < 0 || (size_t)n >= sizeof text) {
    return false;
  }
  out->data = text;
  out->length = (size_t)n;
  return true;
}

/** The type and the `charset` of a `Content-Type`: empty where it has none. */
static void rs_content_type(const char * text, size_t length, char * type, size_t type_size, char * charset, size_t charset_size) {
  size_t at = 0, n = 0;
  type[0] = charset[0] = '\0';
  while (at < length && (text[at] == ' ' || text[at] == '\t')) {
    at++;
  }
  while (at < length && text[at] != ';' && !isspace((unsigned char)text[at]) && n + 1 < type_size) {
    type[n++] = text[at++];
  }
  type[n] = '\0';
  for (; at + 8 < length; at++) {
    if (strncasecmp(text + at, "charset=", 8) == 0) {
      at += 8;
      for (n = 0; at < length && text[at] != ';' && !isspace((unsigned char)text[at]) && n + 1 < charset_size; at++) {
        if (text[at] != '"') {
          charset[n++] = text[at];
        }
      }
      charset[n] = '\0';
      return;
    }
  }
}

/** The text of the sheet in a file, in UTF-8, to be freed, `environment` its encoding where it states none; NULL when there is none, or when a browser would not take it for a style sheet. */
static char * rs_text(const char * url, size_t url_length, const char * path, GMARK_Encoding environment, size_t * length) {
  GMARK_CSS_Bytes_Options options = gmark_css_bytes_options_default();
  GMARK_CSS_Encoding_Decision decision;
  GMARK_Decoder_Options decoder = gmark_decoder_options_default();
  char type[64] = "text/css", charset[64] = "", headers[4900];
  char * bytes, * decoded = NULL, * out;
  size_t size = 0, decoded_length = 0;
  const bool data_url = url_length > 5 && strncasecmp(url, "data:", 5) == 0;
  FILE * f = fopen(path, "rb");
  if (!f) {
    return NULL;
  }
  fclose(f);
  if (data_url) {
    const char * const comma = memchr(url, ',', url_length);
    rs_content_type(url + 5, comma ? (size_t)(comma - url) - 5 : 0, type, sizeof type, charset, sizeof charset);
  }
  else if (strlen(path) > 4 && strcmp(path + strlen(path) - 4, ".txt") == 0) {
    snprintf(type, sizeof type, "text/plain");
  }
  if (!data_url && snprintf(headers, sizeof headers, "%s.headers", path) < (int)sizeof headers && (f = fopen(headers, "rb"))) {
    char line[512];
    while (fgets(line, sizeof line, f)) {
      if (strncasecmp(line, "content-type:", 13) == 0) {
        rs_content_type(line + 13, strlen(line + 13), type, sizeof type, charset, sizeof charset);
      }
    }
    fclose(f);
  }
  /* HTML, "link type stylesheet": in quirks mode a sheet of the page's own origin is CSS whatever it is served as. */
  if (strcasecmp(type, "text/css") != 0 && (data_url || !g_rs_quirks)) {
    return NULL;
  }
  bytes = read_file(path, &size);
  options.protocol_label = charset[0] ? charset : NULL;
  options.environment_encoding = environment;
  decoder.bom_sniffing = true;
  if (gmark_css_determine_encoding(bytes, size, &options, &decision) != GMARK_CSS_OK ||
      gmark_encoding_decode_buffer(decision.encoding, &decoder, bytes, size, &decoded, &decoded_length, NULL) != GMARK_ENCODING_OK) {
    die("a style sheet cannot be decoded", path);
  }
  free(bytes);
  out = (char *)xrealloc(NULL, decoded_length + 1);
  memcpy(out, decoded, decoded_length + 1);
  gmark_encoding_buffer_free(decoded);
  *length = decoded_length;
  return out;
}

/** The text of a `<link rel=stylesheet>` of a test. The sheet copies it before the next call. */
static GMARK_CSS_Status rs_link(void * user, const GMARK_CSSOM_Link_Request * request, GMARK_CSSOM_Link_Text * text,
    GMARK_CSSOM_Link_Outcome * outcome) {
  static char * data;
  static char path[4800];
  size_t length = 0;
  GMARK_Tree_Attribute charset;
  GMARK_Encoding encoding = GMARK_ENCODING_NONE;
  (void)user;
  *outcome = GMARK_CSSOM_LINK_FAILED;
  if (gmark_tree_element_get_attribute(request->element, NULL, "charset", &charset)) {
    encoding = gmark_encoding_for_label(charset.value, charset.value_length);
  }
  if (encoding == GMARK_ENCODING_NONE) {
    encoding = g_rs_encoding;
  }
  free(data);
  data = NULL;
  if (request->alternate || request->disabled || !rs_path(request->href, request->href_length, NULL, path, sizeof path) ||
      !(data = rs_text(request->href, request->href_length, path, encoding, &length))) {
    return GMARK_CSS_OK;
  }
  text->text = data;
  text->length = length;
  text->base_url = path;
  text->origin_clean = true;
  *outcome = GMARK_CSSOM_LINK_LOADED;
  return GMARK_CSS_OK;
}

/** The sheet of an `@import` of a test. */
static GMARK_CSS_Status rs_import(void * user, const GMARK_CSSOM_Import_Request * request, GMARK_CSSOM_Sheet ** sheet,
    GMARK_CSSOM_Import_Outcome * outcome) {
  GMARK_CSSOM_Sheet_Options options = gmark_cssom_sheet_options_default();
  const size_t depth = request->depth;
  GMARK_CSS_Status status;
  size_t length = 0;
  char * path, * text;
  (void)user;
  *sheet = NULL;
  *outcome = GMARK_CSSOM_IMPORT_FAILED;
  if (depth >= RS_DEPTH) {
    return GMARK_CSS_OK;
  }
  path = g_rs_chain[depth + 1];
  if (depth == 0) {
    snprintf(g_rs_chain[0], sizeof g_rs_chain[0], "%s", request->base_url ? request->base_url : "");
  }
  if (!rs_path(request->href, request->href_length, request->base_url, path, sizeof g_rs_chain[0])) {
    return GMARK_CSS_OK;
  }
  for (size_t i = 0; i <= depth; i++) {
    if (strcmp(g_rs_chain[i], path) == 0) {
      return GMARK_CSS_OK; /* a cycle, which adds nothing */
    }
  }
  if (!(text = rs_text(request->href, request->href_length, path, g_rs_encoding, &length))) {
    return GMARK_CSS_OK;
  }
  options.href = path;
  options.base_url = path;
  status = gmark_cssom_sheet_new_parsed(gmark_cssom_sheet_document(request->sheet), text, length, &options, sheet);
  free(text);
  if (status == GMARK_CSS_OK) {
    *outcome = GMARK_CSSOM_IMPORT_LOADED;
  }
  return status;
}

#endif /* GHOTI_IO_GLAYPAINT_HARNESS_RENDER_SHEETS_H */
