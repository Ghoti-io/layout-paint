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
 * An HTML document printed to a tagged PDF.
 *
 *   print [--accessible | --ua2] [--lang LANGUAGE] [--title TITLE] [--uncompressed] FONTS FONTS_DIR IN.html OUT.pdf
 *
 * The page is read and styled as the pixel gate's renderer does it (tools/pixels/page.h), laid out on US Letter pages with
 * margins of half an inch (an @page rule of the document says otherwise), and each page's list is written by ghoti.io
 * pdf-scene. The document's headings, paragraphs, lists, tables, figures and links become the structure elements of the same
 * names, and its headings the outline. What the painter adds of its own (backgrounds, borders, running headers) is an
 * artifact. An element that is `display: none` has no structure element.
 *
 * The fonts are those of the table given, matched by family name; text that names none of them is set in Lato, and
 * a formula's in STIXTwoMath.
 *
 * A table cell takes the rows and columns it covers from `rowspan` and `colspan`, clipped to its row group, and a `th` its
 * scope from the HTML standard's rules: `col` and `colgroup` head columns, `row` and `rowgroup` rows, and without one of
 * those a `th` heads its column where its rows hold no `td`, else its row where its columns hold none, else nothing. A
 * cell's `headers` names the `th` elements of its table that head it; a name of anything else is dropped.
 *
 * An image's description is the text of the elements its `aria-labelledby` names, or else its `aria-label`, or else its
 * `alt`; an `svg`'s ends in its `title` child instead, and a `math`'s in its `alttext`. An image with an empty `alt`,
 * `role="none"` or `"presentation"` and no label, or with `aria-hidden="true"`, is an artifact. Nothing else is taken for
 * a description, and none is made up. A link's and a heading's name is taken from `aria-labelledby` in the same way. The
 * language is the root element's `lang` and the title the `title` element's text, unless the options give them.
 *
 * A picture is read from a `data:` URL, or from a file named by a relative reference that stays within the document's
 * directory once `..` and symbolic links are followed. Nothing else is read, and nothing is fetched: an address with a
 * scheme or a leading `/` is a warning on standard error, and the picture shows its `alt` text. (On Windows only `data:`
 * URLs are read.)
 *
 * With --accessible the file follows PDF/UA-1. A document that cannot is not written: each thing missing is named on
 * standard error. It needs a glyph for each character; a language; a title; a description for each picture that is not
 * decoration; a scope for each `th`; tables whose cells fill their rows; headings that start at `h1` and skip no level;
 * list and table parts inside their lists and tables; a shown `th` of the same table for each name in `headers`; and text
 * for each link. What a program cannot judge, whether a
 * description says what a picture shows and whether headings and tables are used for what they are, stays with the document's author.
 *
 * A link (an HTML `a` with an `href`) is an area over each rectangle of it on each page, those of a table header's repeats
 * with them, and over what of its content lies outside them (an image, which is taller than the line's area). A fragment
 * alone leads to the element it names; any other address is written as it is, spaces and bytes past ASCII escaped, so a
 * relative one is relative to where the PDF is read. Not made: a link that is not visible, a `javascript:` one, and one
 * inside `svg`. A scroll container's content is as at its initial position, and a link there that is clipped away has its
 * area all the same.
 *
 * With --ua2 the file follows PDF/UA-2 (ISO 14289-2), which asks all of the above and these besides, which the tool sees to:
 * each outline entry and each link within the document names the element it goes to, a list says how its items are numbered,
 * and nothing is content of an element that only groups (`Document`, `Sect`, `Art`, `L`). Text, generated content and pictures
 * drawn there become a `P`, one for each stretch between the blocks around it; in a list, an item of its own. What a table's
 * own parts are given to draw stays with them, and the file is then refused. --ua2 takes the place of --accessible.
 *
 * The exit status is 0 when the file was written, 3 when it was written but the painter or the writer refused part of a
 * page (each refusal is on standard error), and 2 when it was not written. With --accessible or --ua2 a refused part means the file
 * is not written.
 */

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE /* realpath() */
#endif
#define RI_MAX 1024 /* a document may hold many more pictures than a case of the gate */
#include "../pixels/page.h"

#include <strings.h>
#include <sys/stat.h>

#include <ghoti.io/layout/element_rects.h>
#include <ghoti.io/pdf/metadata.h>
#include <ghoti.io/pdf-scene/write.h>

#define MOST_PAGES 2000
#define MOST_TITLE 512
#define MOST_REFERENCES 32 /* that one `aria-labelledby` is followed for */
#define MOST_COLUMNS GPDFSCENE_MOST_SPAN
#define XML_NAMESPACE "http://www.w3.org/XML/1998/namespace"

/* The structure element an HTML element's content belongs to. */
typedef struct Mapped {
  const void * node;
  uint32_t tag;   /* 1 + the index in `elements`. */
  uint32_t label; /* A list item's marker: 1 + the index of its `Lbl`, or 0. */
  /* PDF/UA-2, where `tag` holds no content: 1 + the element of what is drawn before the node's children and of what is
     drawn after them, or 0. */
  uint32_t before, after;
  bool hidden;    /* In a `display: none` subtree. */
} Mapped;

typedef struct Heading {
  const void * node;
  int rank; /* 1 to 6. */
  char title[MOST_TITLE];
  size_t page;
  double y; /* CSS px down that page. */
  bool placed;
} Heading;

/* A link, or a place one may lead to. */
typedef struct Anchor {
  GMARK_Tree_Node * node;
  char * text; /* a link's `href`, or a place's `id` */
  size_t order; /* in the document, where the list is sorted */
} Anchor;

typedef struct Anchors {
  Anchor * items;
  size_t count, capacity;
} Anchors;

typedef struct Nodes {
  GMARK_Tree_Node ** items;
  size_t count, capacity;
} Nodes;

typedef struct Document {
  const Page * page;
  GPDFSCENE_Element * elements;
  GMARK_Tree_Node ** sources; /* The node each element is of. */
  size_t element_count, element_capacity;
  char ** strings; /* The elements' descriptions and languages, to free. */
  size_t string_count, string_capacity;
  Mapped * nodes;
  size_t node_count, node_capacity;
  Heading * headings;
  size_t heading_count, heading_capacity;
  Anchors links, places;
  Nodes tables;
  Anchors ids;           /* Every element with an `id`, by it and then in document order. */
  bool accessible;
  bool ua2;
  const char * language; /* The document's, or NULL. */
  char * title;          /* The document's, or NULL. */
  bool * drawn;          /* The elements a first painting asked for content of. */
  bool * dropped;        /* Rows with nothing in them or across them. */
  size_t problems;       /* What keeps the document from PDF/UA-1. */
} Document;

static bool among(const char * type, const char * list) {
  const size_t length = strlen(type);
  for (const char * at = list; (at = strstr(at, type)) != NULL; at += length) {
    if ((at == list || at[-1] == ' ') && (at[length] == ' ' || at[length] == '\0')) {
      return true;
    }
  }
  return false;
}

static const char * structure_type(const char * name) {
  static const char * const types[][2] = {{"h1", "H1"}, {"h2", "H2"}, {"h3", "H3"}, {"h4", "H4"}, {"h5", "H5"}, {"h6", "H6"},
      {"p", "P"}, {"ul", "L"}, {"ol", "L"}, {"menu", "L"}, {"li", "LI"}, {"table", "Table"}, {"thead", "THead"},
      {"tbody", "TBody"}, {"tfoot", "TFoot"}, {"tr", "TR"}, {"th", "TH"}, {"td", "TD"}, {"caption", "Caption"},
      {"figure", "Sect"}, {"figcaption", "Caption"}, {"img", "Figure"}, {"svg", "Figure"}, {"math", "Formula"}, {"a", "Link"},
      {"blockquote", "BlockQuote"}, {"section", "Sect"}, {"article", "Art"}, {"code", "Code"}};
  for (size_t i = 0; i < sizeof types / sizeof *types; i++) {
    if (strcmp(name, types[i][0]) == 0) {
      return types[i][1];
    }
  }
  return NULL;
}

static void * grown(void * p, size_t count, size_t * capacity, size_t size) {
  if (count < *capacity) {
    return p;
  }
  *capacity = *capacity ? *capacity * 2 : 64;
  return xrealloc(p, *capacity * size);
}

static size_t add_element(Document * d, const char * type, size_t parent, GMARK_Tree_Node * source) {
  size_t capacity = d->element_capacity;
  d->elements = grown(d->elements, d->element_count, &d->element_capacity, sizeof *d->elements);
  d->sources = grown(d->sources, d->element_count, &capacity, sizeof *d->sources);
  GPDFSCENE_Element * e = &d->elements[d->element_count];
  memset(e, 0, sizeof *e);
  e->type = type;
  e->parent = parent;
  d->sources[d->element_count] = source;
  return d->element_count++;
}

static const char * keep(Document * d, char * text) {
  d->strings = grown(d->strings, d->string_count, &d->string_capacity, sizeof *d->strings);
  d->strings[d->string_count++] = text;
  return text;
}

static void add_node(Nodes * nodes, GMARK_Tree_Node * node) {
  nodes->items = grown(nodes->items, nodes->count, &nodes->capacity, sizeof *nodes->items);
  nodes->items[nodes->count++] = node;
}

static char * attribute(const GMARK_Tree_Node * node, const char * name) {
  GMARK_Tree_Attribute found;
  if (!gmark_tree_element_get_attribute(node, NULL, name, &found)) {
    return NULL;
  }
  char * copy = xrealloc(NULL, found.value_length + 1);
  memcpy(copy, found.value, found.value_length);
  copy[found.value_length] = '\0';
  return copy;
}

static void add_anchor(Anchors * anchors, GMARK_Tree_Node * node, char * text) {
  anchors->items = grown(anchors->items, anchors->count, &anchors->capacity, sizeof *anchors->items);
  anchors->items[anchors->count].node = node;
  anchors->items[anchors->count].order = 0;
  anchors->items[anchors->count++].text = text;
}

/* The computed value of `property`, cut to fit `out`; "" where there is none. */
static void computed(const Page * page, const GMARK_Tree_Node * node, const char * property, char * out, size_t size) {
  GMARK_CSSOM_Decl * decl = NULL;
  char * text = NULL;
  size_t length = 0;
  if (gmark_cssom_computed_style(page->doc, node, NULL, 0, &decl) != GMARK_CSS_OK ||
      gmark_cssom_decl_get_property_value(decl, property, strlen(property), &text, &length) != GMARK_CSS_OK) {
    length = 0;
  }
  length = length < size ? length : size - 1;
  if (length) {
    memcpy(out, text, length);
  }
  out[length] = '\0';
  gmark_cssom_buffer_free(NULL, text);
  gmark_cssom_decl_release(decl);
}

/* Whether the computed value of `property` is `value`, which is under 63 bytes. */
static bool computes_to(const Page * page, const GMARK_Tree_Node * node, const char * property, const char * value) {
  char found[64];
  computed(page, node, property, found, sizeof found);
  return strcmp(found, value) == 0;
}

static bool is_element(const GMARK_Tree_Node * node, const char * name) {
  const char * found = gmark_tree_node_kind(node) == GMARK_TREE_KIND_ELEMENT ? gmark_tree_element_local_name(node) : NULL;
  return found && strcmp(found, name) == 0;
}

/* Whether the attribute is `value`, ASCII case aside. */
static bool attribute_is(const GMARK_Tree_Node * node, const char * name, const char * value) {
  char * found = attribute(node, name);
  const bool same = found && strcasecmp(found, value) == 0;
  free(found);
  return same;
}

/* A string of at most MOST_TITLE bytes being gathered, its white space collapsed; one too long is cut at a character. */
typedef struct Text {
  char bytes[MOST_TITLE];
  size_t length;
} Text;

static void append(Text * out, const char * data, size_t n) {
  for (size_t i = 0; i < n && out->length + 5 < MOST_TITLE; i++) {
    const bool space = data[i] && strchr(" \t\r\n\f", data[i]) != NULL;
    if (space && (!out->length || out->bytes[out->length - 1] == ' ')) {
      continue;
    }
    if (!space && (unsigned char)data[i] < 0x20) {
      continue; /* XML, and so the metadata, cannot hold it */
    }
    out->bytes[out->length++] = space ? ' ' : data[i];
    while (i + 1 < n && ((unsigned char)data[i + 1] & 0xC0) == 0x80) {
      out->bytes[out->length++] = data[++i];
    }
  }
}

static const char * finish(Text * text) {
  while (text->length && text->bytes[text->length - 1] == ' ') {
    text->length--;
  }
  text->bytes[text->length] = '\0';
  return text->bytes;
}

static void text_of(const GMARK_Tree_Node * node, Text * out) {
  if (gmark_tree_node_kind(node) == GMARK_TREE_KIND_TEXT) {
    size_t n = 0;
    const char * data = gmark_tree_node_data(node, &n);
    append(out, data, n);
    return;
  }
  for (GMARK_Tree_Node * child = gmark_tree_node_first_child(node); child; child = gmark_tree_node_next_sibling(child)) {
    text_of(child, out);
  }
}

/* The attribute as a description: false where it is absent or only white space. */
static bool labelled(const GMARK_Tree_Node * node, const char * name, Text * out) {
  char * value = attribute(node, name);
  Text text = {.length = 0};
  if (value) {
    append(&text, value, strlen(value));
  }
  free(value);
  if (!*finish(&text)) {
    return false;
  }
  append(out, text.bytes, text.length);
  return true;
}

typedef struct Id {
  const char * text;
  size_t length;
} Id;

static int compare_ids(const void * a, const void * b) {
  const Id * key = a;
  const char * other = ((const Anchor *)b)->text;
  const int c = strncmp(key->text, other, key->length);
  return c ? c : other[key->length] ? -1 : 0;
}

static int by_id(const void * a, const void * b) {
  const Anchor * x = a, * y = b;
  const int c = strcmp(x->text, y->text);
  return c ? c : x->order < y->order ? -1 : x->order > y->order;
}

/* The first element of the document whose `id` is the token, or NULL. */
static const GMARK_Tree_Node * element_named(const Document * d, const char * text, size_t length) {
  const Id key = {text, length};
  const Anchor * found = d->ids.count ? bsearch(&key, d->ids.items, d->ids.count, sizeof *d->ids.items, compare_ids) : NULL;
  while (found && found > d->ids.items && !compare_ids(&key, found - 1)) {
    found--;
  }
  return found ? found->node : NULL;
}

/* The next of the attribute's space-separated tokens from `*at`, or NULL. */
static const char * token(const char ** at, size_t * length) {
  const char * start = *at + strspn(*at, " \t\r\n\f");
  *length = strcspn(start, " \t\r\n\f");
  *at = start + *length;
  return *length ? start : NULL;
}

static void index_ids(Document * d, GMARK_Tree_Node * root) {
  for (GMARK_Tree_Node * n = root; n; n = gmark_tree_node_next_in_order(root, n, false)) {
    char * id = gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT ? attribute(n, "id") : NULL;
    if (id) {
      add_anchor(&d->ids, n, id);
      d->ids.items[d->ids.count - 1].order = d->ids.count;
    }
  }
}

static void name_of(const Document * d, const GMARK_Tree_Node * node, Text * out, bool root, bool referred, bool all);

/* Whether the element or one it is in is kept from being read. */
static bool is_hidden(const Page * page, const GMARK_Tree_Node * node) {
  for (; node && gmark_tree_node_kind(node) == GMARK_TREE_KIND_ELEMENT; node = gmark_tree_node_parent(node)) {
    if (attribute_is(node, "aria-hidden", "true") || computes_to(page, node, "display", "none")) {
      return true;
    }
  }
  return false;
}

/* The text of the elements `aria-labelledby` names (Accessible Name and Description Computation, step 2B), of at most
   MOST_REFERENCES of them; false where they give none. A referred element's own `aria-labelledby` is not followed. */
static bool labelled_by(const Document * d, const GMARK_Tree_Node * node, Text * out) {
  char * value = attribute(node, "aria-labelledby");
  Text text = {.length = 0};
  const char * at = value ? value : "", * id;
  size_t length;
  for (int i = 0; i < MOST_REFERENCES && (id = token(&at, &length)) != NULL; i++) {
    const GMARK_Tree_Node * named = element_named(d, id, length);
    if (named) {
      append(&text, " ", 1);
      name_of(d, named, &text, true, true, is_hidden(d->page, named));
    }
  }
  free(value);
  if (!*finish(&text)) {
    return false;
  }
  append(out, text.bytes, text.length);
  return true;
}

/* What describes a picture, when the document says. */
static bool description_of(const Document * d, const GMARK_Tree_Node * node, Text * out, bool referred) {
  if ((!referred && labelled_by(d, node, out)) || labelled(node, "aria-label", out)) {
    return true;
  }
  if (is_element(node, "img")) {
    return labelled(node, "alt", out);
  }
  if (is_element(node, "math")) {
    return labelled(node, "alttext", out);
  }
  for (GMARK_Tree_Node * child = gmark_tree_node_first_child(node); child; child = gmark_tree_node_next_sibling(child)) {
    if (is_element(child, "title")) {
      Text title = {.length = 0};
      text_of(child, &title);
      if (*finish(&title)) {
        append(out, title.bytes, title.length);
        return true;
      }
    }
  }
  return false;
}

/* What `node` says: what labels it, or else its content, a picture's description being part of it. `referred` is inside
   what an `aria-labelledby` names, and `all` inside a hidden element so named, whose hidden parts count. */
static void name_of(const Document * d, const GMARK_Tree_Node * node, Text * out, bool root, bool referred, bool all) {
  if (out->length + 5 >= MOST_TITLE) {
    return;
  }
  if (gmark_tree_node_kind(node) != GMARK_TREE_KIND_ELEMENT) {
    text_of(node, out);
    return;
  }
  if (is_element(node, "script") || is_element(node, "style") ||
      (!root && !all && (attribute_is(node, "aria-hidden", "true") || computes_to(d->page, node, "display", "none")))) {
    return;
  }
  const bool apart = !root && !computes_to(d->page, node, "display", "inline");
  if (apart || is_element(node, "br")) {
    append(out, " ", 1);
  }
  if (is_element(node, "img") || is_element(node, "svg") || is_element(node, "math")) {
    description_of(d, node, out, referred);
  }
  else if (!(!referred && labelled_by(d, node, out)) && !labelled(node, "aria-label", out)) {
    for (GMARK_Tree_Node * child = gmark_tree_node_first_child(node); child; child = gmark_tree_node_next_sibling(child)) {
      name_of(d, child, out, false, referred, all);
    }
  }
  if (apart) {
    append(out, " ", 1);
  }
}

static bool decorative(const Document * d, const GMARK_Tree_Node * node) {
  Text label = {.length = 0};
  if (attribute_is(node, "aria-hidden", "true")) {
    return true;
  }
  if (labelled_by(d, node, &label) || labelled(node, "aria-label", &label)) {
    return false;
  }
  return attribute_is(node, "role", "none") || attribute_is(node, "role", "presentation") ||
      (is_element(node, "img") && attribute_is(node, "alt", ""));
}

static char * duplicate(const char * text) {
  char * copy = xrealloc(NULL, strlen(text) + 1);
  strcpy(copy, text);
  return copy;
}

/* The language an element says it is in, or NULL. */
static char * language_of(const GMARK_Tree_Node * node) {
  GMARK_Tree_Attribute found;
  char * language = NULL;
  if (gmark_tree_element_get_attribute(node, XML_NAMESPACE, "lang", &found)) {
    language = xrealloc(NULL, found.value_length + 1);
    memcpy(language, found.value, found.value_length);
    language[found.value_length] = '\0';
  }
  else {
    language = attribute(node, "lang");
  }
  if (language && !*language) {
    free(language);
    language = NULL;
  }
  return language;
}

/* The `html` element, or NULL. */
static const GMARK_Tree_Node * html_element(const GMARK_Tree_Node * node) {
  if (is_element(node, "html")) {
    return node;
  }
  if (gmark_tree_node_kind(node) == GMARK_TREE_KIND_ELEMENT) {
    return NULL;
  }
  for (GMARK_Tree_Node * child = gmark_tree_node_first_child(node); child; child = gmark_tree_node_next_sibling(child)) {
    const GMARK_Tree_Node * found = html_element(child);
    if (found) {
      return found;
    }
  }
  return NULL;
}

/* PDF/UA-2's wrapper for content that would be directly in an element that only groups; the type's address marks it. */
static const char anonymous_paragraph[] = "P";

/* Whether PDF/UA-2 takes content directly in element `at`. */
static bool holds_content(const Document * d, size_t at) {
  while (at && strcmp(d->elements[at].type, "Div") == 0) {
    at = d->elements[at].parent;
  }
  return !among(d->elements[at].type, "Document Sect Art L Table THead TBody TFoot TR");
}

/* An element in `container`, made of `source`, that holds content: a `P`, or in a list an item's body. A table's parts
   have no place for one, so theirs stays with them for the writer to refuse. */
static size_t wrapper(Document * d, size_t container, GMARK_Tree_Node * source) {
  const char * type = d->elements[container].type;
  if (strcmp(type, "L") == 0) {
    return add_element(d, "LBody", add_element(d, "LI", container, source), source);
  }
  if (among(type, "Table THead TBody TFoot TR")) {
    return container;
  }
  return add_element(d, anonymous_paragraph, container, source);
}

static size_t add_mapped(Document * d, const void * node, size_t tag, size_t label, bool hidden) {
  d->nodes = grown(d->nodes, d->node_count, &d->node_capacity, sizeof *d->nodes);
  Mapped * m = &d->nodes[d->node_count];
  memset(m, 0, sizeof *m);
  m->node = node;
  m->tag = tag == SIZE_MAX ? 0 : (uint32_t)tag + 1;
  m->label = label == SIZE_MAX ? 0 : (uint32_t)label + 1;
  m->hidden = hidden;
  return d->node_count++;
}

/* Whether an element displayed as a block is under `node`. */
static bool holds_a_block(const Document * d, const GMARK_Tree_Node * node, unsigned depth) {
  for (GMARK_Tree_Node * child = gmark_tree_node_first_child(node); child; child = gmark_tree_node_next_sibling(child)) {
    if (gmark_tree_node_kind(child) != GMARK_TREE_KIND_ELEMENT) {
      continue;
    }
    char display[64];
    computed(d->page, child, "display", display, sizeof display);
    if (strcmp(display, "none") != 0 && (strncmp(display, "inline", 6) != 0 || (depth < 512 && holds_a_block(d, child, depth + 1)))) {
      return true;
    }
  }
  return false;
}

/* Whether `node` goes on a stretch of inline content rather than ending it. */
static bool inline_level(const Document * d, const GMARK_Tree_Node * node) {
  if (gmark_tree_node_kind(node) != GMARK_TREE_KIND_ELEMENT) {
    return true;
  }
  char display[64];
  computed(d->page, node, "display", display, sizeof display);
  if (strcmp(display, "none") == 0) {
    return true;
  }
  const char * name = gmark_tree_element_local_name(node);
  const char * type = name ? structure_type(name) : NULL;
  if (strncmp(display, "inline", 6) != 0 || (type && !among(type, "Link Code Figure Formula"))) {
    return false;
  }
  return type || !holds_a_block(d, node, 0);
}

/* Whether the stretch from `first` to `end` has anything a `P` would be made for: an element that is displayed, or text
   that is not all white space. */
static bool says_something(const Document * d, const GMARK_Tree_Node * first, const GMARK_Tree_Node * end) {
  for (const GMARK_Tree_Node * node = first; node != end; node = gmark_tree_node_next_sibling(node)) {
    if (gmark_tree_node_kind(node) == GMARK_TREE_KIND_ELEMENT && !computes_to(d->page, node, "display", "none")) {
      return true;
    }
    if (gmark_tree_node_kind(node) == GMARK_TREE_KIND_TEXT) {
      size_t n = 0;
      const char * data = gmark_tree_node_data(node, &n);
      for (size_t i = 0; i < n; i++) {
        if (!data[i] || !strchr(" \t\r\n\f", data[i])) {
          return true;
        }
      }
    }
  }
  return false;
}

static void map(Document * d, GMARK_Tree_Node * node, size_t parent, const char * language, bool hidden, bool atomic,
    unsigned depth);

/* map() for the children of a node whose element only groups: each stretch of inline content is in a wrapper of its own,
   and one of white space alone, as between the items of a list set in a line, is an artifact. */
static void map_grouped(Document * d, GMARK_Tree_Node * node, size_t container, const char * language, unsigned depth) {
  GMARK_Tree_Node * child = gmark_tree_node_first_child(node);
  while (child) {
    if (!inline_level(d, child)) {
      map(d, child, container, language, false, false, depth + 1);
      child = gmark_tree_node_next_sibling(child);
      continue;
    }
    GMARK_Tree_Node * end = gmark_tree_node_next_sibling(child);
    while (end && inline_level(d, end)) {
      end = gmark_tree_node_next_sibling(end);
    }
    const bool said = says_something(d, child, end);
    const size_t holder = said ? wrapper(d, container, node) : container;
    for (; child != end; child = gmark_tree_node_next_sibling(child)) {
      if (gmark_tree_node_kind(child) == GMARK_TREE_KIND_TEXT) {
        add_mapped(d, child, said ? holder : SIZE_MAX, SIZE_MAX, false);
      }
      map(d, child, holder, language, false, false, depth + 1);
    }
  }
}

/* Give every element of the tree under `node` the structure element its content belongs to. `language` is the one in force,
   `atomic` whether this is inside a picture, which is one element whole. */
static void map(Document * d, GMARK_Tree_Node * node, size_t parent, const char * language, bool hidden, bool atomic,
    unsigned depth) {
  size_t mine = parent, label = SIZE_MAX;
  size_t entry = SIZE_MAX; /* Of a node whose content PDF/UA-2 has in wrappers. */
  if (depth > 512) {
    die("print", "the document is nested too deeply");
  }
  if (gmark_tree_node_kind(node) == GMARK_TREE_KIND_ELEMENT) {
    const char * name = gmark_tree_element_local_name(node);
    const bool html = !strcmp(gmark_tree_element_namespace(node), "http://www.w3.org/1999/xhtml");
    if (html && name && !d->title && strcmp(name, "title") == 0) {
      Text title = {.length = 0};
      text_of(node, &title);
      d->title = *finish(&title) ? duplicate(title.bytes) : NULL;
    }
    hidden = hidden || computes_to(d->page, node, "display", "none");
    const char * type = name && !hidden && !atomic ? structure_type(name) : NULL;
    /* An `a` with nowhere to go has no annotation, so for PDF/UA-2 it is no `Link`. */
    char * href_here = d->ua2 && type && !strcmp(type, "Link") ? attribute(node, "href") : NULL;
    if (d->ua2 && type && !strcmp(type, "Link") && !href_here) {
      type = NULL;
    }
    free(href_here);
    const bool picture = type && (!strcmp(type, "Figure") || !strcmp(type, "Formula"));
    char * own = !hidden && !atomic && parent != SIZE_MAX ? language_of(node) : NULL;
    /* The root's is the document's. */
    if (own && (!strcmp(name, "html") || (language && strcasecmp(own, language) == 0))) {
      free(own);
      own = NULL;
    }
    /* A language on an element that has no structure element of its own needs one, where one may be. */
    if (own && !type) {
      const char * above = d->elements[parent].type;
      if (strcmp(above, "Table") && strcmp(above, "THead") && strcmp(above, "TBody") && strcmp(above, "TFoot") &&
          strcmp(above, "TR") && strcmp(above, "L")) {
        type = computes_to(d->page, node, "display", "inline") ? "Span" : "Div";
      }
    }
    if (picture && decorative(d, node)) {
      mine = SIZE_MAX;
    }
    else if (type) {
      mine = add_element(d, type, parent == SIZE_MAX ? 0 : parent, node);
      if (own) {
        d->elements[mine].language = language = keep(d, own);
        own = NULL;
      }
      if (picture) {
        Text text = {.length = 0};
        if (description_of(d, node, &text, false)) {
          d->elements[mine].alternate = keep(d, duplicate(finish(&text)));
        }
      }
      if (!strcmp(type, "Table")) {
        add_node(&d->tables, node);
      }
      if (!strcmp(type, "LI")) {
        /* A list item holds its label and its body, and nothing else. */
        const size_t item = mine;
        label = add_element(d, "Lbl", item, node);
        mine = add_element(d, "LBody", item, node);
      }
      if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2]) {
        d->headings = grown(d->headings, d->heading_count, &d->heading_capacity, sizeof *d->headings);
        Heading * h = &d->headings[d->heading_count];
        memset(h, 0, sizeof *h);
        h->node = node;
        h->rank = name[1] - '0';
        Text text = {.length = 0};
        name_of(d, node, &text, true, false, false);
        strcpy(h->title, finish(&text));
        d->heading_count += *h->title != '\0';
      }
    }
    free(own);
    atomic = atomic || picture;
    if (name && html) {
      char * href = strcmp(name, "a") == 0 ? attribute(node, "href") : NULL;
      if (href) {
        add_anchor(&d->links, node, href);
      }
      char * id = attribute(node, "id");
      if (id) {
        add_anchor(&d->places, node, id);
      }
      char * anchor = strcmp(name, "a") == 0 ? attribute(node, "name") : NULL;
      if (anchor) {
        add_anchor(&d->places, node, anchor);
      }
    }
    const size_t added = add_mapped(d, node, mine, label, hidden);
    if (d->ua2 && !hidden && !atomic && mine != SIZE_MAX && !holds_content(d, mine)) {
      entry = added;
      const uint32_t before = (uint32_t)wrapper(d, mine, node) + 1; /* `::before`, a marker, a replaced element */
      d->nodes[entry].before = before;
    }
  }
  if (entry != SIZE_MAX) {
    map_grouped(d, node, mine, language, depth);
    const uint32_t after = (uint32_t)wrapper(d, mine, node) + 1;
    d->nodes[entry].after = after;
    return;
  }
  for (GMARK_Tree_Node * child = gmark_tree_node_first_child(node); child; child = gmark_tree_node_next_sibling(child)) {
    map(d, child, mine, language, hidden, atomic, depth + 1);
  }
}

static int by_node(const void * a, const void * b) {
  const uintptr_t x = (uintptr_t)((const Mapped *)a)->node, y = (uintptr_t)((const Mapped *)b)->node;
  return x < y ? -1 : x > y;
}

static const Mapped * mapped(const Document * d, const void * node) {
  const Mapped key = {.node = node};
  return bsearch(&key, d->nodes, d->node_count, sizeof *d->nodes, by_node);
}

static uint32_t tag_of(void * user, const GLAYPAINT_TagRequest * request) {
  const Document * d = user;
  if (request->part != GLAYPAINT_TAG_CONTENT || request->repeated || !request->element ||
      (request->pseudo >= GLAY_PSEUDO_PAGE && request->pseudo <= GLAY_PSEUDO_PAGE_TOP_LEFT_CORNER + 15)) {
    return 0;
  }
  const Mapped * found = mapped(d, request->element);
  const Mapped * text = d->ua2 && request->text ? mapped(d, request->text) : NULL;
  uint32_t tag = 0;
  if (text) {
    tag = text->tag;
  }
  else if (found) {
    tag = request->pseudo == GLAY_PSEUDO_MARKER && found->label ? found->label
        : request->pseudo == GLAY_PSEUDO_AFTER && found->after ? found->after
        : found->before ? found->before
                        : found->tag;
  }
  /* The painter asks for more than it draws; PDF/UA-2 goes by what carries the tags. */
  if (tag && d->drawn && !d->ua2) {
    d->drawn[tag - 1] = true;
  }
  return tag;
}

/* Mark the elements a list's items are content of. */
static void mark_drawn(const GSHSCENE_List * list, bool * drawn) {
  for (size_t i = 0; i < gshscene_list_count(list); i++) {
    const GSHSCENE_Item * item = NULL;
    if (gshscene_list_item(list, i, &item) != GSHSCENE_OK) {
      continue;
    }
    if (item->tag) {
      drawn[item->tag - 1] = true;
    }
    if (item->resource && gshscene_resource_kind(item->resource) == GSHSCENE_RESOURCE_PICTURE) {
      mark_drawn(gshscene_resource_picture(item->resource), drawn);
    }
  }
}

static void problem(Document * d, const char * what, const GMARK_Tree_Node * node) {
  Text text = {.length = 0};
  char * source = node && is_element(node, "img") ? attribute(node, "src") : NULL;
  if (source) {
    append(&text, source, strlen(source));
  }
  else if (node) {
    text_of(node, &text);
  }
  finish(&text);
  text.bytes[text.length > 60 ? 60 : text.length] = '\0';
  fprintf(stderr, "accessible: %s%s%s%s\n", what, *text.bytes ? " (\"" : "", text.bytes, *text.bytes ? "\")" : "");
  free(source);
  d->problems++;
}

/* A cell of a table, where HTML's table model puts it. */
typedef struct Cell {
  size_t element, x, y, width, height;
  bool header;
  uint32_t scope; /* As its `scope` attribute says, or none. */
} Cell;

typedef struct Table {
  Cell * cells;
  size_t cell_count, cell_capacity;
  size_t until[MOST_COLUMNS]; /* The row each column is taken until. */
  size_t rows;
} Table;

/* HTML's "rules for parsing non-negative integers"; `missing` where there is none. */
static size_t span(const GMARK_Tree_Node * node, const char * name, size_t missing) {
  char * value = attribute(node, name);
  const char * p = value ? value : "";
  while (*p && strchr(" \t\r\n\f", *p)) {
    p++;
  }
  p += *p == '+';
  size_t n = 0;
  const bool number = *p >= '0' && *p <= '9';
  while (*p >= '0' && *p <= '9') {
    n = n * 10 + (size_t)(*p++ - '0');
    n = n > 65534 ? 65534 : n;
  }
  free(value);
  return number ? n : missing;
}

static void table_row(Document * d, Table * t, const GMARK_Tree_Node * row, size_t group_end) {
  const size_t y = t->rows;
  size_t x = 0, cells = 0;
  for (GMARK_Tree_Node * cell = gmark_tree_node_first_child(row); cell; cell = gmark_tree_node_next_sibling(cell)) {
    const Mapped * found = is_element(cell, "td") || is_element(cell, "th") ? mapped(d, cell) : NULL;
    if (!found || found->hidden || !found->tag) {
      continue;
    }
    while (x < MOST_COLUMNS && t->until[x] > y) {
      x++;
    }
    cells++;
    if (x == MOST_COLUMNS) {
      continue; /* the writer refuses a table so wide */
    }
    size_t width = span(cell, "colspan", 1), height = span(cell, "rowspan", 1);
    width = width < 1 ? 1 : width > MOST_COLUMNS ? MOST_COLUMNS : width;
    height = !height || height > group_end - y ? group_end - y : height;
    height = height > GPDFSCENE_MOST_SPAN ? GPDFSCENE_MOST_SPAN : height;
    width = width > MOST_COLUMNS - x ? MOST_COLUMNS - x : width;
    for (size_t i = x; i < x + width; i++) {
      t->until[i] = y + height;
    }
    t->cells = grown(t->cells, t->cell_count, &t->cell_capacity, sizeof *t->cells);
    Cell * c = &t->cells[t->cell_count++];
    *c = (Cell){.element = found->tag - 1, .x = x, .y = y, .width = width, .height = height, .header = is_element(cell, "th")};
    if (attribute_is(cell, "scope", "col") || attribute_is(cell, "scope", "colgroup")) {
      c->scope = GPDFSCENE_SCOPE_COLUMN;
    }
    else if (attribute_is(cell, "scope", "row") || attribute_is(cell, "scope", "rowgroup")) {
      c->scope = GPDFSCENE_SCOPE_ROW;
    }
    d->elements[c->element].row_span = height > 1 ? (uint32_t)height : 0;
    d->elements[c->element].column_span = width > 1 ? (uint32_t)width : 0;
    x += width;
  }
  size_t end = 0;
  while (end < MOST_COLUMNS && t->until[end] > y) {
    end++;
  }
  if (!cells && !end) {
    d->dropped[mapped(d, row)->tag - 1] = true; /* nothing in it, nothing across it: no row of the table */
    return;
  }
  t->rows++;
}

static bool shown_row(const Document * d, const GMARK_Tree_Node * node) {
  const Mapped * found = is_element(node, "tr") ? mapped(d, node) : NULL;
  return found && !found->hidden && found->tag;
}

/* The rows of a group: those of a `thead`, `tbody` or `tfoot`, or the `tr` children of the table that follow one another.
   A cell's rows end where its group does. */
static void table_group(Document * d, Table * t, GMARK_Tree_Node * first, const GMARK_Tree_Node * end) {
  size_t rows = 0;
  for (GMARK_Tree_Node * row = first; row != end; row = gmark_tree_node_next_sibling(row)) {
    rows += shown_row(d, row);
  }
  const size_t group_end = t->rows + rows;
  for (GMARK_Tree_Node * row = first; row != end; row = gmark_tree_node_next_sibling(row)) {
    if (shown_row(d, row)) {
      table_row(d, t, row, group_end);
    }
  }
}

/* The `th` cells each cell's `headers` names (HTML, "Forming header cells"): an element of the same table, not itself. */
static void table_headers(Document * d, const Table * t) {
  size_t * cell_of = xrealloc(NULL, d->element_count * sizeof *cell_of); /* 1 + an element's place in `cells` */
  memset(cell_of, 0, d->element_count * sizeof *cell_of);
  for (size_t i = 0; i < t->cell_count; i++) {
    cell_of[t->cells[i].element] = i + 1;
  }
  for (size_t i = 0; i < t->cell_count; i++) {
    const Cell * c = &t->cells[i];
    char * value = attribute(d->sources[c->element], "headers");
    const char * at = value ? value : "", * id;
    size_t length, count = 0;
    size_t * headers = NULL;
    bool missed = false;
    while (count < GPDFSCENE_MOST_HEADERS && (id = token(&at, &length)) != NULL) {
      const GMARK_Tree_Node * named = element_named(d, id, length);
      const Mapped * found = named && is_element(named, "th") ? mapped(d, named) : NULL;
      const size_t at_cell = found && found->tag ? cell_of[found->tag - 1] : 0;
      const Cell * head = at_cell ? &t->cells[at_cell - 1] : NULL;
      if (!head) {
        missed = true;
        continue;
      }
      bool listed = head == c;
      for (size_t k = 0; !listed && k < count; k++) {
        listed = headers[k] == head->element;
      }
      if (!listed) {
        headers = xrealloc(headers, (count + 1) * sizeof *headers);
        headers[count++] = head->element;
      }
    }
    if (count) {
      d->elements[c->element].headers = (const size_t *)keep(d, (char *)headers);
      d->elements[c->element].header_count = count;
    }
    if (missed && d->accessible) {
      problem(d, "`headers` names no `th` of its table", d->sources[c->element]);
    }
    free(value);
  }
  free(cell_of);
}

/* The spans and header scopes of one table. */
static void table(Document * d, const GMARK_Tree_Node * node) {
  Table * t = xrealloc(NULL, sizeof *t);
  memset(t, 0, sizeof *t);
  for (int feet = 0; feet < 2; feet++) { /* every `tfoot` comes last */
    GMARK_Tree_Node * child = gmark_tree_node_first_child(node);
    while (child) {
      if (is_element(child, "tr")) {
        GMARK_Tree_Node * end = child;
        while (end && !is_element(end, "thead") && !is_element(end, "tbody") && !is_element(end, "tfoot")) {
          end = gmark_tree_node_next_sibling(end);
        }
        if (!feet) {
          table_group(d, t, child, end);
        }
        child = end;
        continue;
      }
      if (feet ? is_element(child, "tfoot") : is_element(child, "thead") || is_element(child, "tbody")) {
        table_group(d, t, gmark_tree_node_first_child(child), NULL);
      }
      child = gmark_tree_node_next_sibling(child);
    }
  }
  /* Which rows and columns hold a data cell, for the headers that do not say. */
  bool * data_row = xrealloc(NULL, t->rows + 1);
  bool data_column[MOST_COLUMNS] = {false};
  memset(data_row, 0, t->rows + 1);
  for (size_t i = 0; i < t->cell_count; i++) {
    const Cell * c = &t->cells[i];
    if (!c->header) {
      memset(data_row + c->y, 1, c->height);
      memset(data_column + c->x, 1, c->width);
    }
  }
  for (size_t i = 0; i < t->cell_count; i++) {
    const Cell * c = &t->cells[i];
    if (!c->header) {
      continue;
    }
    uint32_t scope = c->scope;
    if (!scope) {
      if (!memchr(data_row + c->y, 1, c->height)) {
        scope = GPDFSCENE_SCOPE_COLUMN;
      }
      else if (!memchr(data_column + c->x, 1, c->width)) {
        scope = GPDFSCENE_SCOPE_ROW;
      }
    }
    d->elements[c->element].scope = scope;
  }
  table_headers(d, t);
  free(data_row);
  free(t->cells);
  free(t);
}

/* Name what the document must add for PDF/UA-1, where the writer could not say which element lacks it. What else it asks of
   the structure the writer checks, and says. */
static void check_structure(Document * d) {
  if (!d->language) {
    problem(d, "no language: give `html` a `lang`, or use --lang", NULL);
  }
  if (!d->title) {
    problem(d, "no title: give the document a `title`, or use --title", NULL);
  }
  for (size_t i = 1; i < d->element_count; i++) {
    const GPDFSCENE_Element * e = &d->elements[i];
    const GMARK_Tree_Node * node = d->sources[i];
    if (!strcmp(e->type, "Figure") && !e->alternate) {
      problem(d, is_element(node, "img") ? "an image has no `alt` or `aria-label`" : "an `svg` has no `aria-label` or `title`",
          node);
    }
    if (!strcmp(e->type, "Formula") && !e->alternate) {
      problem(d, "a formula has no `aria-label` or `alttext`", node);
    }
    if (!strcmp(e->type, "TH") && !e->scope) {
      problem(d, "a `th` heads neither its row nor its column: give it a `scope`", node);
    }
  }
}

static int refusals(const GLAYPAINT_Report * report) {
  for (size_t i = 0; i < glaypaint_report_refusal_count(report); i++) {
    const GLAYPAINT_Refusal * r = glaypaint_report_refusal(report, i);
    fprintf(stderr, "refused: %s (owner %s)\n", r->property, r->owner);
  }
  return glaypaint_report_refusal_count(report) > 0 ? EXIT_REFUSED : 0;
}

/* Lay out page `number`, from where the page before it ended. */
static void lay(Page * page, const char * in, uint32_t number, const GLAY_BreakToken * after, GLAY_Unit width, GLAY_Unit height,
    GLAY_Page * made) {
  GLAY_PageInput input;
  memset(&input, 0, sizeof input);
  input.size = sizeof input;
  input.number = number;
  input.width = width;
  input.height = height;
  input.after = after;
  memset(made, 0, sizeof *made);
  made->size = sizeof *made;
  const GLAY_Result laid = glay_context_layout_page(page->context, &input, &page->env, made, &page->error);
  if (laid != GLAY_OK) {
    layout_failed(in, laid, &page->error);
  }
}

/* Drop the elements nothing was drawn for, and number the tags anew. The rows and cells of a table stay with it, and a
   described picture with what it is in, drawn or not. A wrapper that nothing is directly drawn in gives its children back
   to the element above it, unless one is a `Span`, which may not be there. */
static void prune(Document * d) {
  const size_t n = d->element_count;
  bool * kept = d->drawn;
  uint32_t * renumbered = xrealloc(NULL, n * sizeof *renumbered);
  bool * direct = xrealloc(NULL, 2 * n * sizeof *direct); /* content of its own, and a `Span` child */
  bool * spanned = direct + n;
  memcpy(direct, kept, n * sizeof *direct);
  memset(spanned, 0, n * sizeof *spanned);
  for (size_t i = 1; i < n; i++) {
    spanned[d->elements[i].parent] |= strcmp(d->elements[i].type, "Span") == 0;
  }
  /* A child comes after its parent: going backward, each parent learns of its children. */
  for (size_t i = n; i-- > 1;) {
    if (kept[i]) {
      kept[d->elements[i].parent] = true;
    }
  }
  kept[0] = true;
  size_t count = 0;
  for (size_t i = 0; i < n; i++) {
    GPDFSCENE_Element e = d->elements[i];
    const bool held = among(e.type, "THead TBody TFoot TR TH TD") || e.alternate;
    if (i && held && kept[e.parent]) {
      kept[i] = true;
    }
    if (i && (d->dropped[i] || (e.parent && !renumbered[e.parent]))) {
      kept[i] = false;
    }
    if (!kept[i]) {
      renumbered[i] = 0;
      continue;
    }
    if (e.type == anonymous_paragraph && !direct[i] && !spanned[i]) {
      renumbered[i] = renumbered[e.parent];
      continue;
    }
    if (i) {
      e.parent = renumbered[e.parent] - 1;
    }
    d->elements[count] = e;
    d->sources[count] = d->sources[i];
    renumbered[i] = (uint32_t)++count;
  }
  d->element_count = count;
  /* A cell's headers, which may come after it, by their new places. */
  for (size_t i = 0; i < count; i++) {
    size_t * headers = (size_t *)d->elements[i].headers;
    size_t held = 0;
    for (size_t k = 0; k < d->elements[i].header_count; k++) {
      if (renumbered[headers[k]]) {
        headers[held++] = renumbered[headers[k]] - 1;
      }
    }
    d->elements[i].header_count = held;
  }
  for (size_t i = 0; i < d->node_count; i++) {
    if (d->nodes[i].tag) {
      d->nodes[i].tag = renumbered[d->nodes[i].tag - 1];
    }
    if (d->nodes[i].label) {
      d->nodes[i].label = renumbered[d->nodes[i].label - 1];
    }
    if (d->nodes[i].before) {
      d->nodes[i].before = renumbered[d->nodes[i].before - 1];
    }
    if (d->nodes[i].after) {
      d->nodes[i].after = renumbered[d->nodes[i].after - 1];
    }
  }
  free(direct);
  free(renumbered);
  free(d->drawn);
  d->drawn = NULL;
}

/* How the items of a list are labeled, from the style of one of them. `labeled` is whether any label is drawn. */
static uint32_t numbering_of(const Document * d, const GMARK_Tree_Node * item, const GMARK_Tree_Node * list, bool labeled) {
  static const struct {
    const char * style;
    uint32_t numbering;
  } styles[] = {{"disc", GPDFSCENE_NUMBERING_DISC}, {"circle", GPDFSCENE_NUMBERING_CIRCLE},
      {"square", GPDFSCENE_NUMBERING_SQUARE}, {"decimal", GPDFSCENE_NUMBERING_DECIMAL},
      {"decimal-leading-zero", GPDFSCENE_NUMBERING_DECIMAL}, {"upper-roman", GPDFSCENE_NUMBERING_UPPER_ROMAN},
      {"lower-roman", GPDFSCENE_NUMBERING_LOWER_ROMAN}, {"upper-alpha", GPDFSCENE_NUMBERING_UPPER_ALPHA},
      {"upper-latin", GPDFSCENE_NUMBERING_UPPER_ALPHA}, {"lower-alpha", GPDFSCENE_NUMBERING_LOWER_ALPHA},
      {"lower-latin", GPDFSCENE_NUMBERING_LOWER_ALPHA}, {"disclosure-open", GPDFSCENE_NUMBERING_UNORDERED},
      {"disclosure-closed", GPDFSCENE_NUMBERING_UNORDERED}};
  if (!labeled) {
    return GPDFSCENE_NUMBERING_NONE;
  }
  char style[64], image[8];
  computed(d->page, item, "list-style-type", style, sizeof style);
  computed(d->page, item, "list-style-image", image, sizeof image);
  if (*image && strcmp(image, "none") != 0) {
    return GPDFSCENE_NUMBERING_UNORDERED;
  }
  for (size_t i = 0; i < sizeof styles / sizeof *styles; i++) {
    if (strcmp(style, styles[i].style) == 0) {
      return styles[i].numbering;
    }
  }
  /* A string is a bullet; any other counter style counts. With no style the label is the document's own `::marker`. */
  const bool bullet = *style == '"' || *style == '\'' || (strcmp(style, "none") == 0 && !is_element(list, "ol"));
  return bullet ? GPDFSCENE_NUMBERING_UNORDERED : GPDFSCENE_NUMBERING_ORDERED;
}

static void number_lists(Document * d) {
  for (size_t i = 1; i < d->element_count; i++) {
    const size_t body = d->elements[i].parent;
    if (strcmp(d->elements[i].type, "Lbl") == 0) {
      const size_t list = d->elements[body].parent;
      if (strcmp(d->elements[list].type, "L") == 0 && !d->elements[list].numbering) {
        d->elements[list].numbering = numbering_of(d, d->sources[i], d->sources[list], true);
      }
    }
  }
  for (size_t i = 1; i < d->element_count; i++) {
    if (strcmp(d->elements[i].type, "L") == 0 && !d->elements[i].numbering) {
      d->elements[i].numbering = numbering_of(d, NULL, NULL, false);
    }
  }
}

/* The element `node` is, or is in, numbered as a tag is: the document's where none was kept for it. */
static size_t element_of(const Document * d, const GMARK_Tree_Node * node) {
  for (; node && gmark_tree_node_kind(node) == GMARK_TREE_KIND_ELEMENT; node = gmark_tree_node_parent(node)) {
    const Mapped * found = mapped(d, node);
    if (found && found->tag) {
      return found->tag;
    }
  }
  return 1;
}

/* The first character of a list drawn as a font's `.notdef`, 0 where it cannot be told which; -1 where there is none. */
static long missing_glyph(const GSHSCENE_List * list) {
  for (size_t i = 0; i < gshscene_list_count(list); i++) {
    const GSHSCENE_Item * item = NULL;
    if (gshscene_list_item(list, i, &item) != GSHSCENE_OK || !item->resource) {
      continue;
    }
    if (gshscene_resource_kind(item->resource) == GSHSCENE_RESOURCE_PICTURE) {
      const long found = missing_glyph(gshscene_resource_picture(item->resource));
      if (found >= 0) {
        return found;
      }
      continue;
    }
    GSHSCENE_Glyph_Run run;
    if (gshscene_resource_glyph_run(item->resource, &run) != GSHSCENE_OK || run.source != GSHSCENE_GLYPHS_FROM_FONT) {
      continue;
    }
    for (size_t g = 0; g < run.glyph_count; g++) {
      if (run.glyphs[g].id) {
        continue;
      }
      GSHSCENE_Run_Text text;
      if (!item->text || gshscene_resource_run_text(item->text, &text) != GSHSCENE_OK || g >= text.cluster_count ||
          text.clusters[g] >= text.length) {
        return 0;
      }
      const unsigned char * p = (const unsigned char *)text.text + text.clusters[g];
      long point = *p < 0x80 ? *p : *p < 0xE0 ? *p & 0x1F : *p < 0xF0 ? *p & 0x0F : *p & 0x07;
      for (p++; (*p & 0xC0) == 0x80; p++) {
        point = point << 6 | (*p & 0x3F);
      }
      return point;
    }
  }
  return -1;
}

static void check(GPDFSCENE_Result result, const char * what) {
  if (result != GPDFSCENE_OK) {
    die("the PDF writer", what);
  }
}

static _Noreturn void not_written(const char * out, const char * why) {
  fprintf(stderr, "accessible: %s\nprint: %s is not written\n", why, out);
  exit(2);
}

/* As check(), saying the writer's reason where it has one. */
static void asked(GPDFSCENE_Writer * writer, GPDFSCENE_Result result, const char * what, const char * out) {
  const char * why = result == GPDFSCENE_ERR_UNSUPPORTED ? gpdfscene_writer_refusal(writer) : NULL;
  if (why) {
    not_written(out, why);
  }
  check(result, what);
}

/* An element's rectangle on the first page that has one, and that page. */
static const GLAY_ElementRect * first_rect(GLAY_ElementRects * const * rects, size_t pages, const void * node, size_t * page) {
  for (size_t i = 0; i < pages; i++) {
    size_t count = 0;
    const GLAY_ElementRect * r = glay_element_rects_of(rects[i], node, &count);
    if (count) {
      *page = i;
      return r;
    }
  }
  return NULL;
}

static void place_headings(Document * d, GLAY_ElementRects * const * rects, size_t pages) {
  for (size_t i = 0; i < d->heading_count; i++) {
    Heading * h = &d->headings[i];
    const GLAY_ElementRect * r = first_rect(rects, pages, h->node, &h->page);
    if (r) {
      const double y = glay_unit_to_css_px(r->y, 1.0);
      h->placed = true;
      h->y = y > 0 ? y : 0;
    }
  }
}

static int hex(char c) {
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* HTML, "scrolling to a fragment": the element the fragment names as it is written, or else percent-decoded. */
static const Anchor * named(const Document * d, const char * fragment) {
  char * decoded = xrealloc(NULL, strlen(fragment) + 1);
  size_t n = 0;
  for (size_t i = 0; fragment[i]; i++) {
    if (fragment[i] == '%' && hex(fragment[i + 1]) >= 0 && hex(fragment[i + 2]) >= 0) {
      decoded[n++] = (char)(hex(fragment[i + 1]) * 16 + hex(fragment[i + 2]));
      i += 2;
    }
    else {
      decoded[n++] = fragment[i];
    }
  }
  decoded[n] = '\0';
  const Anchor * found = NULL;
  for (int pass = 0; pass < 2 && !found; pass++) {
    for (size_t i = 0; i < d->places.count && !found; i++) {
      found = strcmp(d->places.items[i].text, pass ? decoded : fragment) == 0 ? &d->places.items[i] : NULL;
    }
  }
  free(decoded);
  return found;
}

/* The address as the PDF takes it: the URL Standard's trimming, tabs and line ends dropped, and the rest of what is not
   printable ASCII escaped. */
static char * address(const char * href) {
  size_t length = strlen(href);
  while (length && (unsigned char)href[length - 1] <= ' ') {
    length--;
  }
  while (length && (unsigned char)*href <= ' ') {
    href++;
    length--;
  }
  char * out = xrealloc(NULL, length * 3 + 1);
  size_t n = 0;
  for (size_t i = 0; i < length; i++) {
    const unsigned char c = (unsigned char)href[i];
    if (c == '\t' || c == '\n' || c == '\r') {
      continue;
    }
    if (c <= ' ' || c >= 0x7F) {
      n += (size_t)snprintf(out + n, 4, "%%%02X", c);
    }
    else {
      out[n++] = (char)c;
    }
  }
  out[n] = '\0';
  return out;
}

typedef struct Areas {
  GLAY_ElementRect * items;
  size_t count, capacity;
} Areas;

static bool covered(const Areas * areas, const GLAY_ElementRect * r) {
  for (size_t i = 0; i < areas->count; i++) {
    const GLAY_ElementRect * a = &areas->items[i];
    if (glay_unit_to_raw(r->x) >= glay_unit_to_raw(a->x) && glay_unit_to_raw(r->y) >= glay_unit_to_raw(a->y) &&
        (int64_t)glay_unit_to_raw(r->x) + glay_unit_to_raw(r->width) <= (int64_t)glay_unit_to_raw(a->x) + glay_unit_to_raw(a->width) &&
        (int64_t)glay_unit_to_raw(r->y) + glay_unit_to_raw(r->height) <= (int64_t)glay_unit_to_raw(a->y) + glay_unit_to_raw(a->height)) {
      return true;
    }
  }
  return false;
}

/* The areas of `node` and of what is in it that they do not already cover, on one page. */
static void areas_of(const Page * page, const GLAY_ElementRects * rects, const GMARK_Tree_Node * node, Areas * areas) {
  if (gmark_tree_node_kind(node) != GMARK_TREE_KIND_ELEMENT) {
    return;
  }
  size_t count = 0;
  const GLAY_ElementRect * r = glay_element_rects_of(rects, node, &count);
  bool shown = false, asked = false;
  for (size_t i = 0; i < count; i++) {
    if (r[i].undrawn || glay_unit_to_raw(r[i].width) <= 0 || glay_unit_to_raw(r[i].height) <= 0 || covered(areas, &r[i])) {
      continue;
    }
    if (!asked) {
      shown = computes_to(page, node, "visibility", "visible");
      asked = true;
    }
    if (shown) {
      areas->items = grown(areas->items, areas->count, &areas->capacity, sizeof *areas->items);
      areas->items[areas->count++] = r[i];
    }
  }
  for (GMARK_Tree_Node * child = gmark_tree_node_first_child(node); child; child = gmark_tree_node_next_sibling(child)) {
    areas_of(page, rects, child, areas); /* map() has bounded the depth */
  }
}

/* Where a link leads; false for one that is not made. `*uri` holds the address and is the caller's to free. */
static bool link_target(const Document * d, const Anchor * a, GLAY_ElementRects * const * rects, size_t pages,
    GPDFSCENE_Link * link, char ** uri) {
  memset(link, 0, sizeof *link);
  *uri = address(a->text);
  if (**uri == '#') {
    const Anchor * to = named(d, *uri + 1);
    const GLAY_ElementRect * r = to ? first_rect(rects, pages, to->node, &link->to_page) : NULL;
    if (r) {
      const double y = glay_unit_to_css_px(r->y, 1.0);
      link->to_y = y > 0 ? y : 0;
      link->to_element = d->ua2 ? element_of(d, to->node) : 0;
      return true;
    }
    /* "" and "top" are the start of the document. */
    link->to_element = d->ua2 ? 1 : 0;
    return !to && (!(*uri)[1] || strcmp(*uri + 1, "top") == 0);
  }
  link->uri = *uri;
  return strncasecmp(*uri, "javascript:", strlen("javascript:")) != 0;
}

/* What a link says: its content or label, else its `title`. */
static const char * link_description(const Document * d, const GMARK_Tree_Node * node, Text * out) {
  name_of(d, node, out, true, false, false);
  if (!*finish(out)) {
    labelled(node, "title", out);
  }
  return out->length ? finish(out) : NULL;
}

/* Every link's areas. Without a `writer`, each area keeps its link's element in the tree, and the links that PDF/UA-1
   would not take are named. */
static void links(GPDFSCENE_Writer * writer, Document * d, GLAY_ElementRects * const * rects, size_t pages, const char * out) {
  Areas areas = {NULL, 0, 0};
  for (size_t i = 0; i < d->links.count; i++) {
    const Anchor * a = &d->links.items[i];
    GPDFSCENE_Link link;
    char * uri = NULL;
    const Mapped * found = mapped(d, a->node);
    if (!found->hidden && link_target(d, a, rects, pages, &link, &uri)) {
      Text text = {.length = 0};
      link.description = link_description(d, a->node, &text);
      link.element = found->tag;
      bool any = false;
      for (size_t p = 0; p < pages; p++) {
        areas.count = 0;
        areas_of(d->page, rects[p], a->node, &areas);
        any = any || areas.count;
        for (size_t k = 0; writer && k < areas.count; k++) {
          link.page = p;
          link.x = glay_unit_to_css_px(areas.items[k].x, 1.0);
          link.y = glay_unit_to_css_px(areas.items[k].y, 1.0);
          link.width = glay_unit_to_css_px(areas.items[k].width, 1.0);
          link.height = glay_unit_to_css_px(areas.items[k].height, 1.0);
          asked(writer, gpdfscene_writer_add_link(writer, &link), "a link", out);
        }
      }
      if (!writer && any) {
        const bool own = found->tag && strcmp(d->elements[found->tag - 1].type, "Link") == 0;
        if (own) {
          d->drawn[found->tag - 1] = true;
        }
        if (d->accessible && !own) {
          problem(d, "a link is part of a picture, not an element of its own", a->node);
        }
        if (d->accessible && !link.description) {
          char message[300];
          snprintf(message, sizeof message, "a link to %.200s has no text, `aria-label` or `title`", uri);
          problem(d, message, NULL);
        }
      }
    }
    free(uri);
  }
  free(areas.items);
}

static void outline(GPDFSCENE_Writer * writer, const Document * d, const char * out) {
  GPDFSCENE_Outline_Item * items = xrealloc(NULL, (d->heading_count + 1) * sizeof *items);
  int ranks[8];
  size_t count = 0, depth = 0;
  for (size_t i = 0; i < d->heading_count; i++) {
    const Heading * h = &d->headings[i];
    if (!h->placed) {
      continue; /* not shown: `display: none` */
    }
    /* A heading goes under the last one of a smaller rank, however far the ranks are apart. */
    while (depth && ranks[depth - 1] >= h->rank) {
      depth--;
    }
    items[count++] = (GPDFSCENE_Outline_Item){.title = h->title, .level = depth, .page = h->page, .y = h->y,
        .element = d->ua2 ? element_of(d, h->node) : 0};
    ranks[depth++] = h->rank;
  }
  if (count) {
    asked(writer, gpdfscene_writer_set_outline(writer, items, count), "the outline", out);
  }
  free(items);
}

/* The file is opened at its first byte: a save that is refused leaves what was there. */
typedef struct Output {
  const char * path;
  FILE * file;
} Output;

static GPDF_Result to_file(void * context, const void * bytes, size_t length) {
  Output * out = context;
  if (!out->file && !(out->file = fopen(out->path, "wb"))) {
    die(out->path, strerror(errno));
  }
  return fwrite(bytes, 1, length, out->file) == length ? GPDF_OK : GPDF_ERR_IO;
}

/* The document's directory, resolved, and the addresses already warned of. */
static char * g_image_directory;
static Anchors g_unloaded;

/* page.h's pictures: `url` as a file within the document's directory, or a warning. */
static bool local_file(const char * url, size_t length, char * path, size_t size) {
  bool found = false;
#ifndef _WIN32
  size_t from = 0, to = length, n = 0;
  while (from < to && (unsigned char)url[from] <= ' ') {
    from++;
  }
  while (to > from && (unsigned char)url[to - 1] <= ' ') {
    to--;
  }
  char * name = xrealloc(NULL, to - from + 1);
  bool good = g_image_directory && to > from && url[from] != '/';
  for (size_t i = from; good && i < to && url[i] != '?' && url[i] != '#'; i++) {
    char c = url[i];
    if (c == '\t' || c == '\n' || c == '\r') {
      continue;
    }
    if (c == ':' && !memchr(name, '/', n)) {
      good = false; /* a scheme */
    }
    if (c == '%' && i + 2 < to && hex(url[i + 1]) >= 0 && hex(url[i + 2]) >= 0) {
      c = (char)(hex(url[i + 1]) * 16 + hex(url[i + 2]));
      i += 2;
    }
    good = good && c != '\0' && c != '\\';
    name[n++] = c;
  }
  name[n] = '\0';
  if (good && n) {
    const size_t root = strlen(g_image_directory);
    char * joined = xrealloc(NULL, root + n + 2);
    snprintf(joined, root + n + 2, "%s/%s", g_image_directory, name);
    char * real = realpath(joined, NULL);
    struct stat status;
    /* Within it after every `..` and symbolic link, and a file that can be read: not a directory, nor a pipe to wait on. */
    if (real && strncmp(real, g_image_directory, root) == 0 && (real[root] == '/' || root == 1) && strlen(real) < size &&
        stat(real, &status) == 0 && S_ISREG(status.st_mode) && access(real, R_OK) == 0) {
      memcpy(path, real, strlen(real) + 1);
      found = true;
    }
    free(real);
    free(joined);
  }
  free(name);
#else
  (void)path;
  (void)size;
#endif
  if (!found) {
    for (size_t i = 0; i < g_unloaded.count; i++) {
      if (strlen(g_unloaded.items[i].text) == length && memcmp(g_unloaded.items[i].text, url, length) == 0) {
        return false;
      }
    }
    char * copy = xrealloc(NULL, length + 1);
    memcpy(copy, url, length);
    copy[length] = '\0';
    add_anchor(&g_unloaded, NULL, copy);
    fprintf(stderr, "warning: an image is not loaded: %.200s (only files under the document's directory are)\n", copy);
  }
  return found;
}

int main(int argc, char ** argv) {
  static GLAY_Page pages[MOST_PAGES];
  static const GLAY_LayoutResult * results[MOST_PAGES];
  Page page;
  Document d;
  GLAYPAINT_Painter * painter = NULL;
  GLAYPAINT_Error perror;
  GSHSCENE_Store * store = NULL;
  GPDFSCENE_Writer * writer = NULL;
  GPDFSCENE_Write_Options options;
  const char * language = NULL;
  const char * title = NULL;
  bool accessible = false, ua2 = false, uncompressed = false;
  size_t html_length = 0;
  uint32_t count = 0;
  int status = 0, passes = 0, at = 1;
  bool more;
  for (; at < argc && strncmp(argv[at], "--", 2) == 0; at++) {
    if (strcmp(argv[at], "--accessible") == 0) {
      accessible = true;
    }
    else if (strcmp(argv[at], "--ua2") == 0) {
      accessible = ua2 = true;
    }
    else if (strcmp(argv[at], "--uncompressed") == 0) {
      uncompressed = true;
    }
    else if (strcmp(argv[at], "--lang") == 0 && at + 1 < argc && *argv[at + 1]) {
      language = argv[++at];
    }
    else if (strcmp(argv[at], "--title") == 0 && at + 1 < argc && *argv[at + 1]) {
      title = argv[++at];
    }
    else {
      break;
    }
  }
  if (argc - at != 4) {
    fprintf(stderr, "usage: print [--accessible | --ua2] [--lang LANGUAGE] [--title TITLE] [--uncompressed] FONTS FONTS_DIR IN.html OUT.pdf\n");
    return 2;
  }
  argv += at - 1;
  const char * in = argv[3];
  load_fonts(argv[1], argv[2]);
  char * html = read_file(in, &html_length);
#ifndef _WIN32
  const char * slash = strrchr(in, '/');
  char * directory = duplicate(slash ? in : ".");
  if (slash) {
    directory[slash == in ? 1 : slash - in] = '\0';
  }
  g_image_directory = realpath(directory, NULL);
  free(directory);
#endif
  g_ri_local = local_file;
  g_print = true;
  g_default_family = "Lato"; /* as a browser has one: without it text no pinned family is named for is not set */
  g_math_family = "STIXTwoMath";
  page_open(&page, html, html_length, in, 816, 1056, 1.0, "none", false);

  memset(&d, 0, sizeof d);
  d.page = &page;
  d.accessible = accessible;
  d.ua2 = ua2;
  for (GMARK_Tree_Node * n = gmark_tree_document_root(page.markup); n; n = gmark_tree_node_next_sibling(n)) {
    index_ids(&d, n);
  }
  if (d.ids.count) {
    qsort(d.ids.items, d.ids.count, sizeof *d.ids.items, by_id);
  }
  char * root_language = NULL;
  for (GMARK_Tree_Node * n = gmark_tree_document_root(page.markup); n && !root_language; n = gmark_tree_node_next_sibling(n)) {
    const GMARK_Tree_Node * root = html_element(n);
    root_language = root ? language_of(root) : NULL;
  }
  d.language = language ? language : root_language;
  add_element(&d, "Document", GPDFSCENE_NO_PARENT, NULL);
  for (GMARK_Tree_Node * n = gmark_tree_document_root(page.markup); n; n = gmark_tree_node_next_sibling(n)) {
    map(&d, n, 0, d.language, false, false, 0);
  }
  qsort(d.nodes, d.node_count, sizeof *d.nodes, by_node);
  if (title) {
    Text text = {.length = 0};
    append(&text, title, strlen(title));
    free(d.title);
    d.title = *finish(&text) ? duplicate(text.bytes) : NULL;
  }
  d.dropped = xrealloc(NULL, d.element_count * sizeof *d.dropped);
  memset(d.dropped, 0, d.element_count * sizeof *d.dropped);
  for (size_t i = 0; i < d.tables.count; i++) {
    table(&d, d.tables.items[i]);
  }

  GLAYPAINT_Options base = glaypaint_options_default();
  base.tag = tag_of;
  base.tag_user = &d;
  if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK) {
    die("the scene store", NULL);
  }
  if (!(painter = page_painter(&page, &base, argv[2], NULL))) {
    die("the painter", "it cannot be made");
  }

  /* Every page is laid out before the first is painted, and again where a page lacks what a later one found to be on it. */
  const GLAY_Unit width = page.vw, height = page.vh;
  do {
    if (count == MOST_PAGES) {
      die(in, "more than 2000 pages");
    }
    lay(&page, in, count + 1, count ? pages[count - 1].next : NULL, width, height, &pages[count]);
    results[count] = pages[count].result;
    count++;
    more = pages[count - 1].next != NULL;
    if (!more && !glay_context_pages_settled(page.context) && ++passes < 8) {
      while (count) {
        glay_page_release(&pages[--count]);
      }
      more = true;
    }
  } while (more);
  memset(&perror, 0, sizeof perror);
  if (glaypaint_painter_set_pages(painter, page.context, results, count, &perror) != GLAYPAINT_OK) {
    die("the painter", perror.message);
  }

  /* What is drawn is known only by painting; the tree has to be told to the writer before its first page. */
  d.drawn = xrealloc(NULL, d.element_count * sizeof *d.drawn);
  memset(d.drawn, 0, d.element_count * sizeof *d.drawn);
  for (uint32_t i = 0; i < count; i++) {
    GSHSCENE_List * list = NULL;
    GLAYPAINT_Report * report = NULL;
    if (glaypaint_paint(painter, page.context, pages[i].result, &page.env, store, &list, &report, &perror) != GLAYPAINT_OK) {
      die("the painter", perror.message);
    }
    if (ua2) {
      mark_drawn(list, d.drawn);
    }
    gshscene_list_destroy(list);
    glaypaint_report_destroy(report);
  }
  /* What layout refused is not on the pages; each was named as it was met. */
  if (g_layout_refusals) {
    status = EXIT_REFUSED;
  }

  static GLAY_ElementRects * rects[MOST_PAGES];
  for (uint32_t i = 0; i < count; i++) {
    GLAY_Error error;
    memset(&error, 0, sizeof error);
    if (glay_context_element_rects(page.context, pages[i].result, NULL, &rects[i], &error) != GLAY_OK) {
      die("the elements' rectangles", error.message);
    }
  }
  links(NULL, &d, rects, count, argv[4]);
  prune(&d);
  if (accessible) {
    check_structure(&d);
    if (d.problems) {
      fprintf(stderr, "print: %s is not written: %zu thing%s to mend for PDF/UA-%d\n", argv[4], d.problems,
          d.problems == 1 ? "" : "s", ua2 ? 2 : 1);
      return 2;
    }
  }

  memset(&options, 0, sizeof options);
  options.unit = GSHSCENE_UNIT_PIXEL;
  options.accessible = accessible;
  options.require_glyphs = accessible;
  options.pdfua_part = ua2 ? 2 : 0;
  if (ua2) {
    number_lists(&d);
  }
  options.uncompressed = uncompressed;
  check(gpdfscene_writer_create(NULL, &options, &writer), "it cannot be made");
  asked(writer, gpdfscene_writer_set_structure(writer, d.elements, d.element_count, d.language), "the structure", argv[4]);
  if (d.title) {
    GPDF_Metadata metadata;
    memset(&metadata, 0, sizeof metadata);
    metadata.values[GPDF_INFO_TITLE] = d.title;
    if (gpdf_doc_set_metadata(gpdfscene_writer_document(writer), &metadata, 1u << GPDF_INFO_TITLE) != GPDF_OK) {
      die("the title", "it cannot be set");
    }
  }
  for (uint32_t i = 0; i < count; i++) {
    GSHSCENE_List * list = NULL;
    GLAYPAINT_Report * report = NULL;
    GSHSCENE_Report * written = NULL;
    if (glaypaint_paint(painter, page.context, pages[i].result, &page.env, store, &list, &report, &perror) != GLAYPAINT_OK) {
      die("the painter", perror.message);
    }
    if (refusals(report)) {
      status = EXIT_REFUSED;
    }
    const long unset = missing_glyph(list);
    if (unset >= 0) {
      fprintf(stderr, "%s: page %u: no font has a glyph for U+%04lX\n", accessible ? "accessible" : "warning", i + 1, unset);
    }
    if (gshscene_report_create(NULL, NULL, &written) != GSHSCENE_OK) {
      die("out of memory", NULL);
    }
    check(gpdfscene_writer_add_page(writer, list, glay_unit_to_css_px(pages[i].width, 1.0),
              glay_unit_to_css_px(pages[i].height, 1.0), 0, written),
        "a page");
    for (size_t k = 0; k < gshscene_report_count(written); k++) {
      GSHSCENE_Report_Entry entry;
      if (gshscene_report_entry(written, k, &entry) == GSHSCENE_OK && entry.entry_class == GSHSCENE_ENTRY_REFUSED) {
        fprintf(stderr, "refused: page %u, by the PDF writer\n", i + 1);
        status = EXIT_REFUSED;
        break;
      }
    }
    gshscene_report_destroy(written);
    gshscene_list_destroy(list);
    glaypaint_report_destroy(report);
  }
  place_headings(&d, rects, count);
  outline(writer, &d, argv[4]);
  links(writer, &d, rects, count, argv[4]);
  if (accessible && status) {
    fprintf(stderr, "print: %s is not written: what is refused above would be missing from a PDF/UA-%d file\n", argv[4],
        ua2 ? 2 : 1);
    return 2;
  }

  Output out = {argv[4], NULL};
  const GPDFSCENE_Result saved = gpdfscene_writer_save(writer, NULL, to_file, &out);
  if (saved != GPDFSCENE_OK) {
    if (out.file) {
      fclose(out.file);
      remove(argv[4]);
    }
    asked(writer, saved, "saving", argv[4]);
  }
  if (!out.file || fclose(out.file) != 0) {
    die(argv[4], strerror(errno));
  }

  gpdfscene_writer_destroy(writer);
  for (uint32_t i = 0; i < count; i++) {
    glay_element_rects_destroy(rects[i]);
    glay_page_release(&pages[i]);
  }
  glaypaint_painter_destroy(painter);
  gshscene_store_destroy(store);
  page_close(&page);
  unload_fonts();
  for (size_t i = 0; i < d.string_count; i++) {
    free(d.strings[i]);
  }
  free(d.strings);
  free(d.sources);
  free(d.tables.items);
  free(d.dropped);
  free(d.title);
  free(root_language);
  for (size_t i = 0; i < d.links.count; i++) {
    free(d.links.items[i].text);
  }
  for (size_t i = 0; i < d.places.count; i++) {
    free(d.places.items[i].text);
  }
  for (size_t i = 0; i < d.ids.count; i++) {
    free(d.ids.items[i].text);
  }
  for (size_t i = 0; i < g_unloaded.count; i++) {
    free(g_unloaded.items[i].text);
  }
  free(d.ids.items);
  free(g_unloaded.items);
  free(g_image_directory);
  free(d.links.items);
  free(d.places.items);
  free(d.elements);
  free(d.nodes);
  free(d.headings);
  return status;
}
