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
 * and the raster is written to OUT.pam (P7, RGB_ALPHA, straight, 8 bit), which the comparator reads; standard output has the
 * determinism hashes (`hashes LIST PIXELS`, page_hashes()). Text is set in the
 * fonts the table FONTS pins, each loaded from FONTS_DIR, and a query naming no pinned family has no face.
 *
 * With `print` as the last argument (`render FONTS FONTS_DIR CASE.html WIDTH HEIGHT DPR OUT.pam none none print`), WIDTH by HEIGHT is
 * the page box a page without an @page size has, with margins of 48 px, and OUT.pam holds one picture a page, one after the
 * other. With `print2` they are twice as wide and high, from the same list: laid out and snapped at DPR, drawn at two pixels to each of its.
 *
 * The exit status is the verdict on the render itself: 0 when the picture was written; 3 when the painter refused part
 * of the page (each refusal is printed on standard error as "refused: PROPERTY (owner SLICE)" and nothing is written,
 * so a picture that is missing parts is never scored); 2 when the case, the arguments or a stage failed.
 *
 * A case declaring states (scroll, images, restyles) needs the readers layout's own corpus driver has; they are added
 * with the slice that draws what they decide. The top layer is read here: `<meta name="top-layer" content="modal ID">`
 * (or `popover ID`) puts that element in it, as showModal() and showPopover() do in a browser.
 */

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE /* mkdtemp() */
#endif

#include "page.h"

/* A printed document is drawn a page at a time, and its finished pages let go (GLAY_ContextOptions::release_pages,
   glaypaint_painter_record_page()): the renderer sets it from GLAYPAINT_RELEASE_PAGES. Its value `without` takes a page away that
   another needs before that is painted, and `other` gives the second page as the first: the painter has to refuse both. */
static const char * g_release_plant;

/* GLAYPAINT_DRAW_BUDGET, in bytes: a page is drawn in bands so that what the sink holds for it (its working block and stroke cache) is within it
   (gshcpu_sink_create_within()), with the same pixels. Without it a page is drawn whole. */

#include <ghoti.io/vector/codec.h>
#include <ghoti.io/vector/lower.h>
#include <ghoti.io/vector/stream.h>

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

/** Clears what lies right of `w` or below `h` device pixels. */
static void cut_to_document(GIMG_Raster * raster, double w, double h) {
  const uint32_t across = gimg_raster_width(raster), down = gimg_raster_height(raster);
  const uint32_t keep_w = w < (double)across ? (uint32_t)ceil(w) : across, keep_h = h < (double)down ? (uint32_t)ceil(h) : down;
  const size_t stride = gimg_raster_stride_bytes(raster);
  uint8_t * p = gimg_raster_pixels(raster);
  for (uint32_t y = 0; y < down; y++) {
    const uint32_t from = y < keep_h ? keep_w : 0;
    memset(p + y * stride + (size_t)from * 4, 0, (size_t)(across - from) * 4);
  }
}

/** The picture as a browser's window shows it: what the painter leaves clear is the white page, put under the finished picture. */
static void on_white(GIMG_Raster * raster) {
  const uint32_t w = gimg_raster_width(raster), h = gimg_raster_height(raster);
  const size_t stride = gimg_raster_stride_bytes(raster);
  uint8_t * p = gimg_raster_pixels(raster);
  const bool premultiplied = gimg_raster_format(raster)->alpha_form == GIMG_ALPHA_PREMULTIPLIED;
  for (uint32_t y = 0; y < h; y++) {
    for (uint32_t x = 0; x < w; x++) {
      uint8_t * q = p + y * stride + x * 4;
      const unsigned a = q[3];
      for (int c = 0; c < 3; c++) {
        const unsigned v = premultiplied ? q[c] : (q[c] * a + 127) / 255;
        const unsigned over = v + 255 - a;
        q[c] = (uint8_t)(over > 255 ? 255 : over);
      }
      q[3] = 255;
    }
  }
}

/** Writes the raster to `path`, or after what is in it: the pages of a printed document are pictures one after the other. */
/** Writes `raster`, turned by a quarter to the right (`turn` above 0) or to the left (below 0). */
static void write_pam(const char * path, const GIMG_Raster * raster, bool after, int turn) {
  FILE * f = fopen(path, after ? "ab" : "wb");
  const uint32_t rw = gimg_raster_width(raster), rh = gimg_raster_height(raster), w = turn ? rh : rw, h = turn ? rw : rh;
  const uint8_t * pixels = (const uint8_t *)gimg_raster_pixels_const(raster);
  if (!f) {
    die(path, strerror(errno));
  }
  fprintf(f, "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", w, h);
  for (uint32_t y = 0; y < h; y++) {
    for (uint32_t x = 0; x < w; x++) {
      const uint32_t from_x = !turn ? x : turn > 0 ? y : rw - 1 - y, from_y = !turn ? y : turn > 0 ? rh - 1 - x : x;
      if (fwrite(pixels + (size_t)from_y * gimg_raster_stride_bytes(raster) + (size_t)from_x * 4, 4, 1, f) != 1) {
        die(path, "write error");
      }
    }
  }
  if (fclose(f) != 0) {
    die(path, "write error");
  }
}

/** A file under the tests' root that an SVG document names: an image, a sheet, a font or another document. */
static GVEC_Resource_Status svg_resource(void * user, const GVEC_Resource_Request * request, GVEC_Resource_Reply * reply) {
  bool found = false;
  (void)user;
  (void)ri_resource(NULL, request->url, strlen(request->url), &reply->bytes, &reply->size, &found);
  return found ? GVEC_RESOURCE_OK : GVEC_RESOURCE_NOT_FOUND;
}

/*
 * A web-platform-tests page that is an SVG document: the document is the vector library's, so it is loaded and lowered as one, in a viewport
 * of the view's size, with the files under the tests' root for what it names.
 */
static int render_svg(const char * path, int width, int height, double dpr, const char * fonts_dir, const char * out) {
  size_t length = 0;
  char * text = read_file(path, &length);
  GVEC_Stream * stream = NULL;
  GVEC_Doc * doc = NULL;
  GVEC_Diagnostics diagnostics;
  GVEC_Load_Options load;
  GVEC_Limits limits;
  GVEC_Lower_Options lower;
  GSHSCENE_Store * store = NULL;
  GSHSCENE_List * list = NULL;
  GIMG_Raster * raster = NULL;
  Page page;
  int status;
  if (strncmp(path, g_wpt_root, strlen(g_wpt_root)) != 0) {
    die("the SVG document is not under the tests' root", path);
  }
  rn_fonts(fonts_dir);
  gvec_diagnostics_init(&diagnostics, NULL);
  memset(&load, 0, sizeof load);
  load.viewport_width = width;
  load.viewport_height = height;
  gvec_limits_default(&limits);
  limits.max_image_pixels = (size_t)1 << 27; /* the set has an image of 10240 by 10240 */
  limits.max_image_decoded_bytes = (size_t)1 << 31;
  load.limits = &limits;
  if (gvec_stream_create_memory(text, length, &stream) != GVEC_OK || gvec_doc_load(stream, &load, &diagnostics, &doc) != GVEC_OK) {
    die("the SVG document does not load", path);
  }
  if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK || gshscene_list_create(NULL, NULL, store, &list) != GSHSCENE_OK) {
    die("the scene store", NULL);
  }
  memset(&lower, 0, sizeof lower);
  lower.store = store;
  lower.fonts = g_rn.fonts;
  lower.flags = GVEC_LOWER_ANIMATED; /* at its begin, where the painter draws an inline one */
  lower.resolver = svg_resource;
  lower.base_uri = path + strlen(g_wpt_root); /* "/svg/shapes/rect-01.svg": what it names is then under the root too */
  if (gvec_doc_lower_list(doc, &lower, list, &diagnostics) != GVEC_OK || gshscene_list_close(list) != GSHSCENE_OK) {
    die("the SVG document does not lower", path);
  }
  status = 0;
  for (size_t i = 0; i < diagnostics.count; i++) {
    const GVEC_Diagnostic * d = &diagnostics.items[i];
    if (d->code == GVEC_DIAG_LOWER_REFUSED) {
      fprintf(stderr, "refused: %s (owner vector)\n", d->element);
      status = EXIT_REFUSED;
    }
  }
  memset(&page, 0, sizeof page);
  if (!glay_unit_from_px((double)width, &page.vw, &(bool){false}) || !glay_unit_from_px((double)height, &page.vh, &(bool){false})) {
    die("the view", path);
  }
  page.dpr = dpr;
  if (!status && !(status = page_raster(&page, list, &raster))) {
    /* A root smaller than the view ends at its own edges, whatever it draws past them, as in both browsers. */
    GVEC_Natural_Size natural;
    if (gvec_doc_natural_size(doc, &natural) == GVEC_OK) {
      cut_to_document(raster, natural.has_width ? natural.width * dpr : width * dpr, natural.has_height ? natural.height * dpr : height * dpr);
    }
    on_white(raster);
    write_pam(out, raster, false, 0);
  }
  gimg_raster_destroy(raster);
  gshscene_list_destroy(list);
  gshscene_store_destroy(store);
  gvec_doc_free(doc);
  gvec_stream_destroy(stream);
  gvec_diagnostics_destroy(&diagnostics);
  rn_free();
  ri_free();
  free(text);
  return status;
}

/** Writes what the painter refused. @return EXIT_REFUSED when there is any, or 0. */
static int refusals(const GLAYPAINT_Report * report) {
  for (size_t i = 0; i < glaypaint_report_refusal_count(report); i++) {
    const GLAYPAINT_Refusal * r = glaypaint_report_refusal(report, i);
    fprintf(stderr, "refused: %s (owner %s)\n", r->property, r->owner);
  }
  return glaypaint_report_refusal_count(report) > 0 ? EXIT_REFUSED : 0;
}

/** What `<meta name="safe-printable-inset" content="CM">` says a printer leaves blank along each side of a page, as the web-platform-tests give it. */
static GLAY_Unit safe_inset(GMARK_Tree_Document * markup, const char * file) {
  GLAY_Unit inset = glay_unit_zero();
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = next_in_document(n)) {
    GMARK_Tree_Attribute name, content;
    const char * local = gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT ? gmark_tree_element_local_name(n) : NULL;
    char text[32], * end = NULL;
    double cm = 0;
    if (!local || strcmp(local, "meta") != 0 || !gmark_tree_element_get_attribute(n, NULL, "name", &name) || name.value_length != 20 ||
        memcmp(name.value, "safe-printable-inset", 20) != 0 || !gmark_tree_element_get_attribute(n, NULL, "content", &content)) {
      continue;
    }
    if (content.value_length < sizeof text) {
      memcpy(text, content.value, content.value_length);
      text[content.value_length] = '\0';
      cm = strtod(text, &end);
    }
    if (!end || end == text || *end || !(cm >= 0 && cm <= 10000) || !glay_unit_from_px(cm * 96 / 2.54, &inset, &(bool){false})) {
      die("not a safe printable inset", file);
    }
  }
  return inset;
}

static bool g_picture; /**< It is a printed pixel case, of which one page is written, and not a document with all its pages. */
static uint32_t g_shown; /**< The page of a printed case that is written; 0 for one that has a single page. */

/** What page `number` of the document is laid out from: the sheet, and the token of the page before. */
static GLAY_PageInput page_input(const Page * page, uint32_t number, const GLAY_BreakToken * after, GLAY_Unit inset) {
  GLAY_PageInput in;
  memset(&in, 0, sizeof in);
  in.size = sizeof in;
  in.number = number;
  in.width = page->vw;
  in.height = page->vh;
  for (int i = 0; i < 4; i++) {
    in.safe_inset[i] = inset;
    in.sheet_room[i] = glay_unit_from_css_px(g_sheet_room / page->dpr, 1.0, NULL);
  }
  in.after = after;
  return in;
}

/** Lays one page out, at the sheet's size `width` by `height` whatever the page before was drawn at. */
static void page_lay(Page * page, const char * case_path, uint32_t number, const GLAY_BreakToken * after, GLAY_Unit inset, GLAY_Unit width,
    GLAY_Unit height, GLAY_Page * made) {
  GLAY_PageInput in = page_input(page, number, after, inset);
  GLAY_Result laid;
  in.width = width;
  in.height = height;
  memset(made, 0, sizeof *made);
  made->size = sizeof *made;
  laid = glay_context_layout_page(page->context, &in, &page->env, made, &page->error);
  if (laid != GLAY_OK) {
    layout_failed(case_path, laid, &page->error);
  }
  if (g_layout_refusals) {
    die(case_path, "layout refused part of a page, which is not the painter's to paint around");
  }
}

/** Paints page `i` (from 0), which the painter has, and writes it. */
static int page_picture(Page * page, GLAYPAINT_Painter * painter, GSHSCENE_Store * store, const GLAY_Page * made, uint32_t i, const char * out) {
  GLAYPAINT_Error perror;
  GLAYPAINT_Report * report = NULL;
  GSHSCENE_List * list = NULL;
  GIMG_Raster * raster = NULL;
  int status;
  memset(&perror, 0, sizeof perror);
  page->vw = glay_unit_from_css_px(glay_unit_to_css_px(made->width, page->dpr), 1.0, NULL); /* what page_raster() draws */
  page->vh = glay_unit_from_css_px(glay_unit_to_css_px(made->height, page->dpr), 1.0, NULL);
  if (glaypaint_paint(painter, page->context, made->result, &page->env, store, &list, &report, &perror) != GLAYPAINT_OK) {
    die("the painter", perror.message);
  }
  if (!(status = refusals(report)) && !(status = page_raster(page, list, &raster))) {
    on_white(raster);
    write_pam(out, raster, !g_shown && i > 0, made->rotation); /* the page is displayed turned (CSS Paged Media 3, `page-orientation`) */
  }
  gimg_raster_destroy(raster);
  gshscene_list_destroy(list);
  glaypaint_report_destroy(report);
  return status;
}

#define MAX_PAGES 2000

/** page_print() with finished pages let go: a first pass records each page, a second lays each again, paints it and lets it go. */
static int page_print_released(Page * page, GLAYPAINT_Painter * painter, GSHSCENE_Store * store, const char * case_path, const char * out) {
  static GLAY_Page held[MAX_PAGES];
  const GLAY_Unit width = page->vw, height = page->vh, inset = safe_inset(page->markup, case_path);
  GLAY_BreakToken * after = NULL;
  GLAYPAINT_Error perror;
  uint32_t count = 0, laid = 0, from = 0;
  int status = 0, passes = 0;
  bool more;
  memset(&perror, 0, sizeof perror);
  do {
    GLAY_Page made;
    if (count == MAX_PAGES) {
      die(case_path, "more than 2000 pages");
    }
    page_lay(page, case_path, count + 1, after, inset, width, height, &made);
    if (glaypaint_painter_record_page(painter, page->context, made.result, &perror) != GLAYPAINT_OK) {
      die("the painter", perror.message);
    }
    count++;
    glay_break_token_unref(after);
    after = glay_break_token_ref(made.next);
    more = made.next != NULL;
    glay_page_release(&made);
    if (!more && !glay_context_pages_settled(page->context) && ++passes < 8) {
      /* A page lacks what a later one found to be on it. */
      if (glaypaint_painter_set_pages(painter, NULL, NULL, 0, &perror) != GLAYPAINT_OK) {
        die("the painter", perror.message);
      }
      glay_break_token_unref(after);
      after = NULL;
      count = 0;
      more = true;
    }
  } while (more);
  if (g_picture && (g_shown ? g_shown > count : count > 1)) {
    die(case_path, "a printed case is one page, or says which it is of");
  }
  const uint32_t first = g_shown ? g_shown - 1 : 0, end = g_shown ? g_shown : count;
  for (uint32_t i = first; !status && i < end; i++) {
    uint32_t last = i;
    for (uint32_t j = i + 1; j < count; j++) {
      last = glaypaint_painter_page_needs(painter, i, j) ? j : last;
    }
    while (laid <= last) {
      page_lay(page, case_path, laid + 1, after, inset, width, height, &held[laid]);
      glay_break_token_unref(after);
      after = glay_break_token_ref(held[laid].next);
      if ((after == NULL) != (laid + 1 == count)) {
        die(case_path, "the second pass has not the pages of the first");
      }
      if (glaypaint_painter_give_page(painter, page->context, laid, held[laid].result, &perror) != GLAYPAINT_OK) {
        die("the painter", perror.message);
      }
      if (laid == 1 && g_release_plant && strcmp(g_release_plant, "other") == 0 &&
          glaypaint_painter_give_page(painter, page->context, 0, held[1].result, &perror) != GLAYPAINT_OK) {
        die("the painter", perror.message);
      }
      laid++;
    }
    for (uint32_t j = 0; g_release_plant && strcmp(g_release_plant, "without") == 0 && j < laid; j++) {
      if (j != i && glaypaint_painter_page_needs(painter, i, j) &&
          glaypaint_painter_give_page(painter, page->context, j, NULL, &perror) != GLAYPAINT_OK) {
        die("the painter", perror.message);
      }
    }
    status = status ? status : page_picture(page, painter, store, &held[i], i, out);
    for (uint32_t j = from; j < laid; j++) {
      bool wanted = false;
      for (uint32_t k = i + 1; !wanted && k < end; k++) {
        wanted = glaypaint_painter_page_needs(painter, k, j);
      }
      if (!wanted && held[j].result) {
        if (glaypaint_painter_give_page(painter, page->context, j, NULL, &perror) != GLAYPAINT_OK) {
          die("the painter", perror.message);
        }
        glay_page_release(&held[j]);
      }
    }
    while (from < laid && !held[from].result) {
      from++;
    }
  }
  for (uint32_t i = 0; i < laid; i++) {
    glay_page_release(&held[i]);
  }
  glay_break_token_unref(after);
  return status;
}

/** Prints the document that page_open() opened with `g_print` set: each of its pages, at its own size. */
static int page_print(Page * page, GLAYPAINT_Painter * painter, GSHSCENE_Store * store, const char * case_path, const char * out) {
  static GLAY_Page pages[MAX_PAGES];
  static const GLAY_LayoutResult * results[MAX_PAGES];
  const GLAY_Unit width = page->vw, height = page->vh, inset = safe_inset(page->markup, case_path);
  GLAYPAINT_Error perror;
  uint32_t count = 0;
  int status = 0, passes = 0;
  bool more;
  if (g_release_pages) {
    return page_print_released(page, painter, store, case_path, out);
  }
  memset(&perror, 0, sizeof perror);
  /* A box that pages divide is drawn by its size on all of them, so every page is laid out before the first is painted. */
  do {
    if (count == MAX_PAGES) {
      die(case_path, "more than 2000 pages");
    }
    page_lay(page, case_path, count + 1, count ? pages[count - 1].next : NULL, inset, width, height, &pages[count]);
    results[count] = pages[count].result;
    count++;
    more = pages[count - 1].next != NULL;
    if (!more && !glay_context_pages_settled(page->context) && ++passes < 8) {
      /* A page lacks what a later one found to be on it. */
      while (count) {
        glay_page_release(&pages[--count]);
      }
      more = true;
    }
  } while (more);
  if (g_picture && (g_shown ? g_shown > count : count > 1)) {
    die(case_path, "a printed case is one page, or says which it is of");
  }
  if (glaypaint_painter_set_pages(painter, page->context, results, count, &perror) != GLAYPAINT_OK) {
    die("the painter", perror.message);
  }
  for (uint32_t i = g_shown ? g_shown - 1 : 0; !status && i < (g_shown ? g_shown : count); i++) {
    status = page_picture(page, painter, store, &pages[i], i, out);
  }
  for (uint32_t i = 0; i < count; i++) {
    glay_page_release(&pages[i]);
  }
  return status;
}

static bool holds_text(const char * text, size_t length, const char * word) {
  const size_t n = strlen(word);
  for (size_t i = 0; i + n <= length; i++) {
    if (memcmp(text + i, word, n) == 0) {
      return true;
    }
  }
  return false;
}

int main(int argc, char ** argv) {
  Page page;
  const char * case_path;
  char * html;
  size_t html_length = 0;
  char * end = NULL;
  double dpr;
  GLAYPAINT_Painter * painter = NULL;
  GLAYPAINT_Error perror;
  GLAYPAINT_Report * report = NULL;
  GSHSCENE_Store * store = NULL;
  GSHSCENE_List * list = NULL;
  GIMG_Raster * raster = NULL;
  GLAYPAINT_Result pr;
  int status = 0, sheet = 0;
  if (argc > 9 && strcmp(argv[9], "none") != 0) {
    if (strcmp(argv[9], "display-p3") == 0) {
      g_target = GLAYPAINT_TARGET_DISPLAY_P3;
    } else if (strcmp(argv[9], "rec2020") == 0) {
      g_target = GLAYPAINT_TARGET_REC2020;
    } else {
      die("the target is display-p3, rec2020 or none", argv[9]);
    }
  }
  if (argc < 8 || argc > 11 || (argc == 11 && strcmp(argv[10], "print") != 0 && strcmp(argv[10], "print2") != 0)) {
    fprintf(stderr, "usage: render FONTS FONTS_DIR CASE.html WIDTH HEIGHT DPR OUT.pam [chromium|firefox|none [display-p3|rec2020|none [print|print2]]]\n");
    return 2;
  }
  case_path = argv[3];
  css_px(argv[4]);
  css_px(argv[5]);
  dpr = strtod(argv[6], &end);
  if (!end || *end || !(dpr > 0) || dpr > 16) {
    die("the device pixel ratio is a positive number up to 16", argv[6]);
  }
  load_fonts(argv[1], argv[2]);
  g_wpt_root = getenv("GLAYPAINT_WPT_ROOT"); /* the pictures and linked sheets of a web-platform-tests page (wpt.py) */
  if (g_wpt_root) {
    load_cjk(g_wpt_root);
    if (getenv("GLAYPAINT_HYPHEN_DIR")) {
      load_hyphenation(getenv("GLAYPAINT_HYPHEN_DIR"));
    }
  }
  html = read_file(case_path, &html_length);
  g_print = argc == 11;
  g_release_plant = getenv("GLAYPAINT_RELEASE_PAGES");
  g_release_pages = g_release_plant != NULL && strcmp(g_release_plant, "0") != 0;
  if (getenv("GLAYPAINT_DRAW_BUDGET")) {
    g_draw_budget = (size_t)strtoull(getenv("GLAYPAINT_DRAW_BUDGET"), NULL, 10);
  }
  g_zoom = g_print && strcmp(argv[10], "print2") == 0 ? 2 : 1;
  if (g_wpt_root && strlen(case_path) > 4 && strcmp(case_path + strlen(case_path) - 4, ".svg") == 0) {
    static const char frame[] = "<!doctype html><style>html, body { margin: 0 } iframe { position: absolute; border: 0; width: 100%%; height: 100%% }"
                                "</style><iframe src=\"%s\"></iframe>";
    const size_t root = strlen(g_wpt_root), size = sizeof frame + strlen(case_path);
    if (!holds_text(html, html_length, "foreignObject") || strncmp(case_path, g_wpt_root, root) != 0) {
      free(html);
      status = render_svg(case_path, atoi(argv[4]), atoi(argv[5]), dpr, argv[2], argv[7]);
      unload_fonts();
      return status;
    }
    /* What is in a `foreignObject` is laid out and painted here: the document is one that fills a page. */
    free(html);
    if (!(html = malloc(size))) {
      die("out of memory", NULL);
    }
    html_length = (size_t)snprintf(html, size, frame, case_path + root);
  }
  if (!g_wpt_root) {
    /* A printed case: its viewport is the sheet, which goes so many px past the page on each side. */
    static const char said[] = "<meta name=\"pixel-print\" content=\"";
    const char * at = strstr(html, said);
    if (at) {
      char * rest = NULL;
      sheet = (int)strtol(at + sizeof said - 1, &rest, 10);
      g_shown = (uint32_t)strtoul(rest, NULL, 10); /* which of its pages is the picture; 0: it has one */
      g_print = g_picture = true;
      g_sheet_room = (uint32_t)(sheet * dpr + 0.5);
    }
  }
  {
    /* page_close() puts the target back to sRGB, so the arguments' is read above it. */
    page_open(&page, html, html_length, case_path, atoi(argv[4]) - 2 * sheet, atoi(argv[5]) - 2 * sheet, dpr, argc >= 9 ? argv[8] : "none", false);
  }
  if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK) {
    die("the scene store", NULL);
  }
  if (!(painter = page_painter(&page, NULL, argv[2], NULL))) {
    die("the painter", "it cannot be made");
  }
  if (g_print) {
    status = page_print(&page, painter, store, case_path, argv[7]);
    goto done;
  }
  memset(&perror, 0, sizeof perror);
  pr = glaypaint_paint(painter, page.context, page.result, &page.env, store, &list, &report, &perror);
  if (pr != GLAYPAINT_OK) {
    die("the painter", perror.message);
  }
  if ((status = refusals(report))) {
    goto done;
  }

  status = page_raster(&page, list, &raster);
  if (!status) {
    uint64_t of_list, of_pixels;
    page_hashes(store, list, raster, &of_list, &of_pixels);
    printf("hashes %016llx %016llx\n", (unsigned long long)of_list, (unsigned long long)of_pixels);
    if (g_wpt_root) {
      on_white(raster);
    }
    write_pam(argv[7], raster, false, 0);
  }

done:
  gimg_raster_destroy(raster);
  gshscene_list_destroy(list);
  glaypaint_report_destroy(report);
  glaypaint_painter_destroy(painter);
  gshscene_store_destroy(store);
  page_close(&page);
  unload_fonts();
  return status;
}
