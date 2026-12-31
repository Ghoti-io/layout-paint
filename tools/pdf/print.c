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
 * artifact. Links do not yet lead anywhere: layout has no call for the rectangles of an inline element.
 *
 * The exit status is 0 when the file was written, 3 when it was written but the painter or the writer refused part of a
 * page (each refusal is on standard error), and 2 when it was not written.
 */

#include "../pixels/page.h"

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

typedef struct Document {
  GPDFSCENE_Element * elements;
  char ** texts; /* The alternate descriptions, to free. */
  size_t element_count, element_capacity;
  Mapped * nodes;
  size_t node_count, node_capacity;
  Heading * headings;
  size_t heading_count, heading_capacity;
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

/* Where each heading first stands. `y` is the top of `f` on its page, in layout's device px, which are CSS px here. Only
   pages that flow downward are measured; in others a heading is at the top of its page. */
static void place(Document * d, const GLAY_Context * context, const GLAY_Fragment * f, double y, size_t page, unsigned depth) {
  const GLAY_Box * box = glay_fragment_box(f);
  GLAY_Node node = NULL;
  if (box && !glay_box_anonymous(box) && glay_context_box_element(context, box, &node) == GLAY_OK && node) {
    for (size_t i = 0; i < d->heading_count; i++) {
      Heading * h = &d->headings[i];
      if (!h->placed && h->node == node) {
        h->placed = true;
        h->page = page;
        h->y = y > 0 ? y : 0;
      }
    }
  }
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  const bool downward = !flow || flow->writing_mode == GMARK_CSS_WRITING_MODE_HORIZONTAL_TB;
  for (size_t i = 0; depth < 512 && i < glay_fragment_child_count(f); i++) {
    if (!glay_fragment_child_suppressed(f, i)) {
      const GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
      place(d, context, glay_fragment_child(f, i), downward ? y + glay_unit_to_css_px(at.block_offset, 1.0) : y, page, depth + 1);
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
    place(&d, page.context, glay_layout_result_fragment(pages[i].result), 0, i, 0);
    gshscene_report_destroy(written);
    gshscene_list_destroy(list);
    glaypaint_report_destroy(report);
  }
  outline(writer, &d);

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
  free(d.elements);
  free(d.nodes);
  free(d.headings);
  return status;
}
