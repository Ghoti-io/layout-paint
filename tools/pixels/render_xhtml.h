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
 * The character entities of XHTML 1.0's three sets, without XML's own five: what a browser knows of the DTDs of XHTML, which it does not
 * load. In pieces, since a string literal of C is that long at most.
 */
static const char * const g_rx_entities[] = {
  "<!ENTITY nbsp '&#160;'>" "<!ENTITY iexcl '&#161;'>" "<!ENTITY cent '&#162;'>" "<!ENTITY pound '&#163;'>" "<!ENTITY curren '&#164;'>"
  "<!ENTITY yen '&#165;'>" "<!ENTITY brvbar '&#166;'>" "<!ENTITY sect '&#167;'>" "<!ENTITY uml '&#168;'>" "<!ENTITY copy '&#169;'>"
  "<!ENTITY ordf '&#170;'>" "<!ENTITY laquo '&#171;'>" "<!ENTITY not '&#172;'>" "<!ENTITY shy '&#173;'>" "<!ENTITY reg '&#174;'>"
  "<!ENTITY macr '&#175;'>" "<!ENTITY deg '&#176;'>" "<!ENTITY plusmn '&#177;'>" "<!ENTITY sup2 '&#178;'>" "<!ENTITY sup3 '&#179;'>"
  "<!ENTITY acute '&#180;'>" "<!ENTITY micro '&#181;'>" "<!ENTITY para '&#182;'>" "<!ENTITY middot '&#183;'>" "<!ENTITY cedil '&#184;'>"
  "<!ENTITY sup1 '&#185;'>" "<!ENTITY ordm '&#186;'>" "<!ENTITY raquo '&#187;'>" "<!ENTITY frac14 '&#188;'>" "<!ENTITY frac12 '&#189;'>"
  "<!ENTITY frac34 '&#190;'>" "<!ENTITY iquest '&#191;'>" "<!ENTITY Agrave '&#192;'>" "<!ENTITY Aacute '&#193;'>" "<!ENTITY Acirc '&#194;'>"
  "<!ENTITY Atilde '&#195;'>" "<!ENTITY Auml '&#196;'>" "<!ENTITY Aring '&#197;'>" "<!ENTITY AElig '&#198;'>" "<!ENTITY Ccedil '&#199;'>"
  "<!ENTITY Egrave '&#200;'>" "<!ENTITY Eacute '&#201;'>" "<!ENTITY Ecirc '&#202;'>" "<!ENTITY Euml '&#203;'>" "<!ENTITY Igrave '&#204;'>"
  "<!ENTITY Iacute '&#205;'>" "<!ENTITY Icirc '&#206;'>" "<!ENTITY Iuml '&#207;'>" "<!ENTITY ETH '&#208;'>" "<!ENTITY Ntilde '&#209;'>"
  "<!ENTITY Ograve '&#210;'>" "<!ENTITY Oacute '&#211;'>" "<!ENTITY Ocirc '&#212;'>" "<!ENTITY Otilde '&#213;'>" "<!ENTITY Ouml '&#214;'>"
  "<!ENTITY times '&#215;'>" "<!ENTITY Oslash '&#216;'>" "<!ENTITY Ugrave '&#217;'>" "<!ENTITY Uacute '&#218;'>" "<!ENTITY Ucirc '&#219;'>"
  "<!ENTITY Uuml '&#220;'>" "<!ENTITY Yacute '&#221;'>" "<!ENTITY THORN '&#222;'>" "<!ENTITY szlig '&#223;'>" "<!ENTITY agrave '&#224;'>"
  "<!ENTITY aacute '&#225;'>" "<!ENTITY acirc '&#226;'>" "<!ENTITY atilde '&#227;'>" "<!ENTITY auml '&#228;'>" "<!ENTITY aring '&#229;'>"
  "<!ENTITY aelig '&#230;'>" "<!ENTITY ccedil '&#231;'>" "<!ENTITY egrave '&#232;'>" "<!ENTITY eacute '&#233;'>" "<!ENTITY ecirc '&#234;'>"
  "<!ENTITY euml '&#235;'>" "<!ENTITY igrave '&#236;'>" "<!ENTITY iacute '&#237;'>" "<!ENTITY icirc '&#238;'>" "<!ENTITY iuml '&#239;'>"
  "<!ENTITY eth '&#240;'>" "<!ENTITY ntilde '&#241;'>" "<!ENTITY ograve '&#242;'>" "<!ENTITY oacute '&#243;'>",
  "<!ENTITY ocirc '&#244;'>" "<!ENTITY otilde '&#245;'>" "<!ENTITY ouml '&#246;'>" "<!ENTITY divide '&#247;'>" "<!ENTITY oslash '&#248;'>"
  "<!ENTITY ugrave '&#249;'>" "<!ENTITY uacute '&#250;'>" "<!ENTITY ucirc '&#251;'>" "<!ENTITY uuml '&#252;'>" "<!ENTITY yacute '&#253;'>"
  "<!ENTITY thorn '&#254;'>" "<!ENTITY yuml '&#255;'>" "<!ENTITY OElig '&#338;'>" "<!ENTITY oelig '&#339;'>" "<!ENTITY Scaron '&#352;'>"
  "<!ENTITY scaron '&#353;'>" "<!ENTITY Yuml '&#376;'>" "<!ENTITY fnof '&#402;'>" "<!ENTITY circ '&#710;'>" "<!ENTITY tilde '&#732;'>"
  "<!ENTITY Alpha '&#913;'>" "<!ENTITY Beta '&#914;'>" "<!ENTITY Gamma '&#915;'>" "<!ENTITY Delta '&#916;'>" "<!ENTITY Epsilon '&#917;'>"
  "<!ENTITY Zeta '&#918;'>" "<!ENTITY Eta '&#919;'>" "<!ENTITY Theta '&#920;'>" "<!ENTITY Iota '&#921;'>" "<!ENTITY Kappa '&#922;'>"
  "<!ENTITY Lambda '&#923;'>" "<!ENTITY Mu '&#924;'>" "<!ENTITY Nu '&#925;'>" "<!ENTITY Xi '&#926;'>" "<!ENTITY Omicron '&#927;'>"
  "<!ENTITY Pi '&#928;'>" "<!ENTITY Rho '&#929;'>" "<!ENTITY Sigma '&#931;'>" "<!ENTITY Tau '&#932;'>" "<!ENTITY Upsilon '&#933;'>"
  "<!ENTITY Phi '&#934;'>" "<!ENTITY Chi '&#935;'>" "<!ENTITY Psi '&#936;'>" "<!ENTITY Omega '&#937;'>" "<!ENTITY alpha '&#945;'>"
  "<!ENTITY beta '&#946;'>" "<!ENTITY gamma '&#947;'>" "<!ENTITY delta '&#948;'>" "<!ENTITY epsilon '&#949;'>" "<!ENTITY zeta '&#950;'>"
  "<!ENTITY eta '&#951;'>" "<!ENTITY theta '&#952;'>" "<!ENTITY iota '&#953;'>" "<!ENTITY kappa '&#954;'>" "<!ENTITY lambda '&#955;'>"
  "<!ENTITY mu '&#956;'>" "<!ENTITY nu '&#957;'>" "<!ENTITY xi '&#958;'>" "<!ENTITY omicron '&#959;'>" "<!ENTITY pi '&#960;'>"
  "<!ENTITY rho '&#961;'>" "<!ENTITY sigmaf '&#962;'>" "<!ENTITY sigma '&#963;'>" "<!ENTITY tau '&#964;'>" "<!ENTITY upsilon '&#965;'>"
  "<!ENTITY phi '&#966;'>" "<!ENTITY chi '&#967;'>" "<!ENTITY psi '&#968;'>" "<!ENTITY omega '&#969;'>" "<!ENTITY thetasym '&#977;'>"
  "<!ENTITY upsih '&#978;'>" "<!ENTITY piv '&#982;'>" "<!ENTITY ensp '&#8194;'>" "<!ENTITY emsp '&#8195;'>" "<!ENTITY thinsp '&#8201;'>"
  "<!ENTITY zwnj '&#8204;'>" "<!ENTITY zwj '&#8205;'>" "<!ENTITY lrm '&#8206;'>" "<!ENTITY rlm '&#8207;'>" "<!ENTITY ndash '&#8211;'>"
  "<!ENTITY mdash '&#8212;'>" "<!ENTITY lsquo '&#8216;'>" "<!ENTITY rsquo '&#8217;'>" "<!ENTITY sbquo '&#8218;'>",
  "<!ENTITY ldquo '&#8220;'>" "<!ENTITY rdquo '&#8221;'>" "<!ENTITY bdquo '&#8222;'>" "<!ENTITY dagger '&#8224;'>" "<!ENTITY Dagger '&#8225;'>"
  "<!ENTITY bull '&#8226;'>" "<!ENTITY hellip '&#8230;'>" "<!ENTITY permil '&#8240;'>" "<!ENTITY prime '&#8242;'>" "<!ENTITY Prime '&#8243;'>"
  "<!ENTITY lsaquo '&#8249;'>" "<!ENTITY rsaquo '&#8250;'>" "<!ENTITY oline '&#8254;'>" "<!ENTITY frasl '&#8260;'>" "<!ENTITY euro '&#8364;'>"
  "<!ENTITY image '&#8465;'>" "<!ENTITY weierp '&#8472;'>" "<!ENTITY real '&#8476;'>" "<!ENTITY trade '&#8482;'>" "<!ENTITY alefsym '&#8501;'>"
  "<!ENTITY larr '&#8592;'>" "<!ENTITY uarr '&#8593;'>" "<!ENTITY rarr '&#8594;'>" "<!ENTITY darr '&#8595;'>" "<!ENTITY harr '&#8596;'>"
  "<!ENTITY crarr '&#8629;'>" "<!ENTITY lArr '&#8656;'>" "<!ENTITY uArr '&#8657;'>" "<!ENTITY rArr '&#8658;'>" "<!ENTITY dArr '&#8659;'>"
  "<!ENTITY hArr '&#8660;'>" "<!ENTITY forall '&#8704;'>" "<!ENTITY part '&#8706;'>" "<!ENTITY exist '&#8707;'>" "<!ENTITY empty '&#8709;'>"
  "<!ENTITY nabla '&#8711;'>" "<!ENTITY isin '&#8712;'>" "<!ENTITY notin '&#8713;'>" "<!ENTITY ni '&#8715;'>" "<!ENTITY prod '&#8719;'>"
  "<!ENTITY sum '&#8721;'>" "<!ENTITY minus '&#8722;'>" "<!ENTITY lowast '&#8727;'>" "<!ENTITY radic '&#8730;'>" "<!ENTITY prop '&#8733;'>"
  "<!ENTITY infin '&#8734;'>" "<!ENTITY ang '&#8736;'>" "<!ENTITY and '&#8743;'>" "<!ENTITY or '&#8744;'>" "<!ENTITY cap '&#8745;'>"
  "<!ENTITY cup '&#8746;'>" "<!ENTITY int '&#8747;'>" "<!ENTITY there4 '&#8756;'>" "<!ENTITY sim '&#8764;'>" "<!ENTITY cong '&#8773;'>"
  "<!ENTITY asymp '&#8776;'>" "<!ENTITY ne '&#8800;'>" "<!ENTITY equiv '&#8801;'>" "<!ENTITY le '&#8804;'>" "<!ENTITY ge '&#8805;'>"
  "<!ENTITY sub '&#8834;'>" "<!ENTITY sup '&#8835;'>" "<!ENTITY nsub '&#8836;'>" "<!ENTITY sube '&#8838;'>" "<!ENTITY supe '&#8839;'>"
  "<!ENTITY oplus '&#8853;'>" "<!ENTITY otimes '&#8855;'>" "<!ENTITY perp '&#8869;'>" "<!ENTITY sdot '&#8901;'>" "<!ENTITY lceil '&#8968;'>"
  "<!ENTITY rceil '&#8969;'>" "<!ENTITY lfloor '&#8970;'>" "<!ENTITY rfloor '&#8971;'>" "<!ENTITY lang '&#9001;'>" "<!ENTITY rang '&#9002;'>"
  "<!ENTITY loz '&#9674;'>" "<!ENTITY spades '&#9824;'>" "<!ENTITY clubs '&#9827;'>" "<!ENTITY hearts '&#9829;'>" "<!ENTITY diams '&#9830;'>",
};

typedef struct {
  size_t piece, at;
} RxReader;

static GMARK_XML_Source_Read_Result rx_read(void * handle, unsigned char * buffer, size_t capacity, size_t * bytes_read) {
  RxReader * const r = (RxReader *)handle;
  size_t n;
  *bytes_read = 0;
  if (r->piece == sizeof g_rx_entities / sizeof *g_rx_entities) {
    return GMARK_XML_SOURCE_EOF;
  }
  n = strlen(g_rx_entities[r->piece] + r->at);
  n = n < capacity ? n : capacity;
  memcpy(buffer, g_rx_entities[r->piece] + r->at, n);
  r->at += n;
  if (!g_rx_entities[r->piece][r->at]) {
    r->piece++;
    r->at = 0;
  }
  *bytes_read = n;
  return GMARK_XML_SOURCE_DATA;
}

static void rx_close(void * handle) {
  (void)handle;
}

/** The entities for a document type of XHTML, by its public identifier; no other external text is read. */
static GMARK_XML_Resolver_Result rx_resolve(const GMARK_XML_Resolve_Request * request, void * user, GMARK_XML_External_Source * out) {
  static RxReader reader;
  (void)user;
  if (request->kind != GMARK_XML_RESOURCE_EXTERNAL_SUBSET || !request->public_id || !strstr(request->public_id, "//DTD XHTML")) {
    return GMARK_XML_RESOLVER_DECLINED;
  }
  reader = (RxReader){0, 0};
  *out = (GMARK_XML_External_Source){&reader, g_rx_entities, "about:xhtml", rx_read, rx_close};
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
  options.dtd_mode = GMARK_XML_DTD_PROCESS;
  options.external_access = GMARK_XML_EXTERNAL_ACCESS_ALLOW;
  options.resolver = &rx_resolve;
  if (gmark_xml_parse(text, length, &options, &tree, &error) != GMARK_XML_OK) {
    char why[200];
    snprintf(why, sizeof why, "markup's XML parser refused it at line %zu: %s", error.line, error.message ? error.message : "");
    die(path, why);
  }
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
