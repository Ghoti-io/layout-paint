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
 *   print FONTS FONTS_DIR IN.html OUT.pdf
 *
 * The page is read and styled as the pixel gate's renderer does it (tools/pixels/page.h), laid out on US Letter pages with
 * margins of half an inch (an @page rule of the document says otherwise), and each page's list is written by ghoti.io
 * pdf-scene. The document's headings, paragraphs, lists, tables, figures and links become the structure elements of the same
 * names, and its headings the outline. What the painter adds of its own (backgrounds, borders, running headers) is an
 * artifact.
 *
 * A link (an HTML `a` with an `href`) is an area over each rectangle of it on each page, those of a table header's repeats
 * with them, and over what of its content lies outside them (an image, which is taller than the line's area). A fragment
 * alone leads to the element it names; any other address is written as it is, spaces and bytes past ASCII escaped, so a
 * relative one is relative to where the PDF is read. Not made: a link that is not visible, a `javascript:` one, and one
 * inside `svg`. A scroll container's content is as at its initial position, and a link there that is clipped away has its
 * area all the same.
 *
 * The exit status is 0 when the file was written, 3 when it was written but the painter or the writer refused part of a
 * page (each refusal is on standard error), and 2 when it was not written.
 */

#include "../pixels/page.h"

#include <strings.h>

#include <ghoti.io/layout/element_rects.h>
#include <ghoti.io/pdf-scene/write.h>

#define MOST_PAGES 2000
#define MOST_TITLE 512

/* The structure element an HTML element's content belongs to. */
typedef struct Mapped {
  const void * node;
  uint32_t tag; /* 1 + the index in `elements`. */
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
} Anchor;

typedef struct Anchors {
  Anchor * items;
  size_t count, capacity;
} Anchors;

typedef struct Document {
  GPDFSCENE_Element * elements;
  char ** texts; /* The alternate descriptions, to free. */
  size_t element_count, element_capacity;
  Mapped * nodes;
  size_t node_count, node_capacity;
  Heading * headings;
  size_t heading_count, heading_capacity;
  Anchors links, places;
  char language[36];
  bool * drawn; /* The elements a first painting asked for content of. */
} Document;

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

static size_t add_element(Document * d, const char * type, size_t parent, char * alternate) {
  size_t capacity = d->element_capacity;
  d->elements = grown(d->elements, d->element_count, &d->element_capacity, sizeof *d->elements);
  d->texts = grown(d->texts, d->element_count, &capacity, sizeof *d->texts);
  GPDFSCENE_Element * e = &d->elements[d->element_count];
  memset(e, 0, sizeof *e);
  e->type = type;
  e->parent = parent;
  e->alternate = alternate;
  d->texts[d->element_count] = alternate;
  return d->element_count++;
}

/* The text under `node`, its white space collapsed. A title too long is cut at a character. */
static void title_of(const GMARK_Tree_Node * node, char * out, size_t * length) {
  if (gmark_tree_node_kind(node) == GMARK_TREE_KIND_TEXT) {
    size_t n = 0;
    const char * data = gmark_tree_node_data(node, &n);
    for (size_t i = 0; i < n && *length + 5 < MOST_TITLE; i++) {
      const bool space = strchr(" \t\r\n\f", data[i]) != NULL;
      if (space && (!*length || out[*length - 1] == ' ')) {
        continue;
      }
      out[(*length)++] = space ? ' ' : data[i];
      while (i + 1 < n && ((unsigned char)data[i + 1] & 0xC0) == 0x80) {
        out[(*length)++] = data[++i];
      }
    }
    return;
  }
  for (GMARK_Tree_Node * child = gmark_tree_node_first_child(node); child; child = gmark_tree_node_next_sibling(child)) {
    title_of(child, out, length);
  }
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
  anchors->items[anchors->count++].text = text;
}

/* Give every element of the tree under `node` the structure element its content belongs to. */
static void map(Document * d, GMARK_Tree_Node * node, size_t parent, unsigned depth) {
  size_t mine = parent;
  if (depth > 512) {
    die("print", "the document is nested too deeply");
  }
  if (gmark_tree_node_kind(node) == GMARK_TREE_KIND_ELEMENT) {
    const char * name = gmark_tree_element_local_name(node);
    const char * type = name ? structure_type(name) : NULL;
    if (name && strcmp(name, "html") == 0) {
      char * language = attribute(node, "lang");
      if (language && strlen(language) < sizeof d->language) {
        strcpy(d->language, language);
      }
      free(language);
    }
    if (type) {
      char * alternate = strcmp(name, "img") == 0 ? attribute(node, "alt") : NULL;
      /* An image whose description is empty is there for its look alone. */
      if (alternate && !*alternate) {
        free(alternate);
        mine = SIZE_MAX;
      } else {
        mine = add_element(d, type, parent == SIZE_MAX ? 0 : parent, alternate);
      }
      if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2]) {
        d->headings = grown(d->headings, d->heading_count, &d->heading_capacity, sizeof *d->headings);
        Heading * h = &d->headings[d->heading_count];
        memset(h, 0, sizeof *h);
        h->node = node;
        h->rank = name[1] - '0';
        size_t length = 0;
        title_of(node, h->title, &length);
        while (length && h->title[length - 1] == ' ') {
          length--;
        }
        h->title[length] = '\0';
        d->heading_count += length > 0;
      }
    }
    if (name && !strcmp(gmark_tree_element_namespace(node), "http://www.w3.org/1999/xhtml")) {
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
    d->nodes = grown(d->nodes, d->node_count, &d->node_capacity, sizeof *d->nodes);
    d->nodes[d->node_count].node = node;
    d->nodes[d->node_count++].tag = mine == SIZE_MAX ? 0 : (uint32_t)mine + 1;
  }
  for (GMARK_Tree_Node * child = gmark_tree_node_first_child(node); child; child = gmark_tree_node_next_sibling(child)) {
    map(d, child, mine, depth + 1);
  }
}

static int by_node(const void * a, const void * b) {
  const uintptr_t x = (uintptr_t)((const Mapped *)a)->node, y = (uintptr_t)((const Mapped *)b)->node;
  return x < y ? -1 : x > y;
}

static uint32_t tag_of(void * user, const GLAYPAINT_TagRequest * request) {
  const Document * d = user;
  if (request->part != GLAYPAINT_TAG_CONTENT || request->repeated || !request->element ||
      (request->pseudo >= GLAY_PSEUDO_PAGE && request->pseudo <= GLAY_PSEUDO_PAGE_TOP_LEFT_CORNER + 15)) {
    return 0;
  }
  const Mapped key = {request->element, 0};
  const Mapped * found = bsearch(&key, d->nodes, d->node_count, sizeof *d->nodes, by_node);
  if (found && found->tag && d->drawn) {
    d->drawn[found->tag - 1] = true;
  }
  return found ? found->tag : 0;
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

/* Drop the elements nothing was drawn for (`display: none` among them), and number the tags anew. A cell stays with its row,
   and a described picture with what it is in, drawn or not. */
static void prune(Document * d) {
  const size_t n = d->element_count;
  bool * kept = d->drawn;
  uint32_t * renumbered = xrealloc(NULL, n * sizeof *renumbered);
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
    const bool held = strcmp(e.type, "TD") == 0 || strcmp(e.type, "TH") == 0 || e.alternate;
    if (i && held && kept[e.parent]) {
      kept[i] = true;
    }
    if (!kept[i]) {
      renumbered[i] = 0;
      free(d->texts[i]);
      continue;
    }
    if (i) {
      e.parent = renumbered[e.parent] - 1;
    }
    d->elements[count] = e;
    d->texts[count] = d->texts[i];
    renumbered[i] = (uint32_t)++count;
  }
  d->element_count = count;
  for (size_t i = 0; i < d->node_count; i++) {
    if (d->nodes[i].tag) {
      d->nodes[i].tag = renumbered[d->nodes[i].tag - 1];
    }
  }
  free(renumbered);
  free(d->drawn);
  d->drawn = NULL;
}

static void check(GPDFSCENE_Result result, const char * what) {
  if (result != GPDFSCENE_OK) {
    die("the PDF writer", what);
  }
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

static bool visible(const Page * page, const GMARK_Tree_Node * node) {
  GMARK_CSSOM_Decl * decl = NULL;
  char * text = NULL;
  size_t length = 0;
  bool shown = true;
  if (gmark_cssom_computed_style(page->doc, node, NULL, 0, &decl) == GMARK_CSS_OK &&
      gmark_cssom_decl_get_property_value(decl, "visibility", strlen("visibility"), &text, &length) == GMARK_CSS_OK) {
    shown = length == strlen("visible") && memcmp(text, "visible", length) == 0;
  }
  gmark_cssom_buffer_free(NULL, text);
  gmark_cssom_decl_release(decl);
  return shown;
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
      shown = visible(page, node);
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

static void links(GPDFSCENE_Writer * writer, const Page * page, const Document * d, GLAY_ElementRects * const * rects, size_t pages) {
  Areas areas = {NULL, 0, 0};
  for (size_t i = 0; i < d->links.count; i++) {
    const Anchor * a = &d->links.items[i];
    GPDFSCENE_Link link;
    memset(&link, 0, sizeof link);
    char * uri = address(a->text);
    if (*uri == '#') {
      const Anchor * to = named(d, uri + 1);
      const GLAY_ElementRect * r = to ? first_rect(rects, pages, to->node, &link.to_page) : NULL;
      if (r) {
        const double y = glay_unit_to_css_px(r->y, 1.0);
        link.to_y = y > 0 ? y : 0;
      }
      /* "" and "top" are the start of the document. */
      else if (to || (uri[1] && strcmp(uri + 1, "top") != 0)) {
        free(uri);
        continue;
      }
    }
    else if (strncasecmp(uri, "javascript:", strlen("javascript:")) == 0) {
      free(uri);
      continue;
    }
    else {
      link.uri = uri;
    }
    char description[MOST_TITLE];
    size_t length = 0;
    title_of(a->node, description, &length);
    while (length && description[length - 1] == ' ') {
      length--;
    }
    description[length] = '\0';
    link.description = length ? description : NULL;
    const Mapped key = {a->node, 0};
    const Mapped * found = bsearch(&key, d->nodes, d->node_count, sizeof *d->nodes, by_node);
    link.element = found ? found->tag : 0;
    for (size_t p = 0; p < pages; p++) {
      areas.count = 0;
      areas_of(page, rects[p], a->node, &areas);
      for (size_t k = 0; k < areas.count; k++) {
        link.page = p;
        link.x = glay_unit_to_css_px(areas.items[k].x, 1.0);
        link.y = glay_unit_to_css_px(areas.items[k].y, 1.0);
        link.width = glay_unit_to_css_px(areas.items[k].width, 1.0);
        link.height = glay_unit_to_css_px(areas.items[k].height, 1.0);
        check(gpdfscene_writer_add_link(writer, &link), "a link");
      }
    }
    free(uri);
  }
  free(areas.items);
}

static void outline(GPDFSCENE_Writer * writer, const Document * d) {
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
    items[count].title = h->title;
    items[count].level = depth;
    items[count].page = h->page;
    items[count].y = h->y;
    count++;
    ranks[depth++] = h->rank;
  }
  if (count) {
    check(gpdfscene_writer_set_outline(writer, items, count), "the outline");
  }
  free(items);
}

static GPDF_Result to_file(void * file, const void * bytes, size_t length) {
  return fwrite(bytes, 1, length, file) == length ? GPDF_OK : GPDF_ERR_IO;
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
  size_t html_length = 0;
  uint32_t count = 0;
  int status = 0, passes = 0;
  bool more;
  if (argc != 5) {
    fprintf(stderr, "usage: print FONTS FONTS_DIR IN.html OUT.pdf\n");
    return 2;
  }
  const char * in = argv[3];
  load_fonts(argv[1], argv[2]);
  char * html = read_file(in, &html_length);
  g_print = true;
  page_open(&page, html, html_length, in, 816, 1056, 1.0, "none", false);

  memset(&d, 0, sizeof d);
  add_element(&d, "Document", GPDFSCENE_NO_PARENT, NULL);
  for (GMARK_Tree_Node * n = gmark_tree_document_root(page.markup); n; n = gmark_tree_node_next_sibling(n)) {
    map(&d, n, 0, 0);
  }
  qsort(d.nodes, d.node_count, sizeof *d.nodes, by_node);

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
    gshscene_list_destroy(list);
    glaypaint_report_destroy(report);
  }
  prune(&d);

  memset(&options, 0, sizeof options);
  options.unit = GSHSCENE_UNIT_PIXEL;
  check(gpdfscene_writer_create(NULL, &options, &writer), "it cannot be made");
  check(gpdfscene_writer_set_structure(writer, d.elements, d.element_count, d.language[0] ? d.language : NULL), "the structure");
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
  static GLAY_ElementRects * rects[MOST_PAGES];
  for (uint32_t i = 0; i < count; i++) {
    GLAY_Error error;
    memset(&error, 0, sizeof error);
    if (glay_context_element_rects(page.context, pages[i].result, NULL, &rects[i], &error) != GLAY_OK) {
      die("the elements' rectangles", error.message);
    }
  }
  place_headings(&d, rects, count);
  outline(writer, &d);
  links(writer, &page, &d, rects, count);

  FILE * out = fopen(argv[4], "wb");
  if (!out) {
    die(argv[4], strerror(errno));
  }
  check(gpdfscene_writer_save(writer, NULL, to_file, out), "saving");
  if (fclose(out) != 0) {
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
  for (size_t i = 0; i < d.element_count; i++) {
    free(d.texts[i]);
  }
  free(d.texts);
  for (size_t i = 0; i < d.links.count; i++) {
    free(d.links.items[i].text);
  }
  for (size_t i = 0; i < d.places.count; i++) {
    free(d.places.items[i].text);
  }
  free(d.links.items);
  free(d.places.items);
  free(d.elements);
  free(d.nodes);
  free(d.headings);
  return status;
}
