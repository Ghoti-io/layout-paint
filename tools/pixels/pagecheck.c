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
 * The whole-stack properties of the painter, on real pages:
 *
 * - determinism: a page painted twice, in two stores, gives one list;
 * - repaint: a page changed and laid out again, painted by the same painter into the same store, gives the list a page built
 *   changed from the start gives, and not the list of before;
 * - angles past the range: an infinite or enormous angle gives the list 0deg gives;
 * - the characters beside the runs: a ligature, combining marks, right-to-left text, and which of the runs drawn for one text has them;
 * - runs of a line: text of one face, size and color paints the list it paints as one run, in however many boxes it is;
 * - far things: a page with a length past the range has the pixels of the page with one that only ends outside the picture;
 * - the caller's locale: a page paints the same list where the decimal point of printf() is a comma, though numbers are written into CSS and SVG
 *   on the way;
 * - limits: each field of GLAYPAINT_Limits, and the step limit of a filter list, holds at its bound: the smallest value a page
 *   passes with succeeds and one less is GLAYPAINT_ERR_LIMIT;
 * - allocation failure: the painter's allocations failed in turn (all of the first 400, then every 97th) are each GLAYPAINT_ERR_OOM, and nothing is left allocated.
 * - the styled tree out of memory or past a limit: each answer it gives a painting failed in turn is that failure, or leaves the picture as it
 *   was.
 *
 *   pagecheck FONTS FONTS_DIR
 *
 * Run from the library's root (a page's pictures are those of the pixel corpus).
 */

#ifndef _WIN32
#define _DEFAULT_SOURCE /* mkdtemp() and setenv() */
#endif

#define PAGE_RESTYLES
#include "page.h"

#include <locale.h>
#include <stddef.h>

static const char * g_fonts_dir;
static unsigned g_checks, g_failures;

#define CHECK(c, ...)                                                                                                  \
  do {                                                                                                                 \
    g_checks++;                                                                                                        \
    if (!(c)) {                                                                                                        \
      g_failures++;                                                                                                    \
      fprintf(stderr, "pagecheck: line %d: ", __LINE__);                                                               \
      fprintf(stderr, __VA_ARGS__);                                                                                    \
      fputc('\n', stderr);                                                                                             \
    }                                                                                                                  \
  } while (0)

#define HEAD "<!doctype html><style>html,body{margin:0;background:#fff;font:10px Ahem}div{width:60px;height:40px;background:#3a7}</style>"

/** The page a painting is of when it is a file of `tree/`, read as a test of the web platform is; NULL: the pages written here. */
static const char * g_test;

static void open_html(Page * pg, const char * html) {
  size_t n = strlen(html);
  char * copy = xrealloc(NULL, n + 1);
  memcpy(copy, html, n + 1);
  page_open(pg, copy, n, g_test ? g_test : "tools/pixels/cases/pagecheck.html", 120, 100, 1.0, "none", !g_test);
}

/** Paints the open page with `painter`, a failure being the answer. */
static GLAYPAINT_Result paint(Page * pg, GLAYPAINT_Painter * painter, GSHSCENE_Store * store, GSHSCENE_List ** list) {
  GLAYPAINT_Report * report = NULL;
  GLAYPAINT_Error error;
  GLAYPAINT_Result r;
  memset(&error, 0, sizeof error);
  *list = NULL;
  r = glaypaint_paint(painter, pg->context, pg->result, &pg->env, store, list, &report, &error);
  if (r == GLAYPAINT_OK && glaypaint_report_refusal_count(report)) {
    r = GLAYPAINT_ERR_UNSUPPORTED;
  }
  /* Past `max_planes` the painting is made, with a note that says so (the one limit that does not fail). */
  for (size_t i = 0; r == GLAYPAINT_OK && i < glaypaint_report_diagnostic_count(report); i++) {
    if (glaypaint_report_diagnostic(report, i)->kind == GLAYPAINT_DIAGNOSTIC_LIMIT) {
      r = GLAYPAINT_ERR_LIMIT;
    }
  }
  glaypaint_report_destroy(report);
  return r;
}

/** One painting of `html` with these limits, in a store of its own. */
static GLAYPAINT_Result paint_once(const char * html, const GLAYPAINT_Limits * limits, const GLAYPAINT_Allocator * al, uint64_t * hash) {
  Page pg;
  GLAYPAINT_Options base = glaypaint_options_default();
  GLAYPAINT_Painter * painter;
  GSHSCENE_Store * store = NULL;
  GSHSCENE_List * list = NULL;
  GLAYPAINT_Result r = GLAYPAINT_ERR_INTERNAL;
  if (limits) {
    base.limits = *limits;
  }
  base.allocator = al;
  open_html(&pg, html);
  if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK) {
    die("the scene store", NULL);
  }
  painter = page_painter(&pg, &base, g_fonts_dir, &r);
  if (painter) {
    r = paint(&pg, painter, store, &list);
    if (hash && r == GLAYPAINT_OK) {
      *hash = gshscene_list_hash(list);
    }
  }
  gshscene_list_destroy(list);
  glaypaint_painter_destroy(painter);
  gshscene_store_destroy(store);
  page_close(&pg);
  return r;
}

/* ---- determinism and repaint ---- */

typedef struct Change {
  const char * name;
  const char * body;          /**< With `%s` where the style of the element `m` goes. */
  const char * before, * after;
} Change;

static const Change CHANGES[] = {
    {"background", "<div id=m style=\"%s\"></div><div></div>", "background:#d00", "background:#00d"},
    {"opacity", "<div id=m style=\"%s\">text</div>", "opacity:1", "opacity:.5"},
    {"transform", "<div id=m style=\"%s\"></div>", "transform:none", "transform:translate(7px,3px) rotate(10deg)"},
    {"filter", "<div id=m style=\"%s\"><div></div></div>", "", "filter:blur(2px) invert(1)"},
    {"clip", "<div id=m style=\"%s\"><div style=\"width:90px\"></div></div>", "overflow:visible", "overflow:hidden;border-radius:12px"},
    {"structure", "<div id=m style=\"%s\">one</div><div>two</div>", "display:block", "display:none"},
    {"backdrop", "<div></div><div id=m style=\"%s\"></div>", "margin-top:-20px;background:transparent",
        "margin-top:-20px;background:transparent;backdrop-filter:blur(3px)"},
};

static void page_of(char * out, size_t size, const Change * c, const char * style) {
  char body[512];
  snprintf(body, sizeof body, c->body, style);
  snprintf(out, size, HEAD "%s", body);
}

/* The elements an edit restyles, as markup tells them, for the layout context. */
typedef struct Restyled {
  GLAY_Change changes[8];
  size_t count;
} Restyled;

static void restyled(void * user, GMARK_CSS_Element_Handle element) {
  Restyled * r = user;
  if (r->count < sizeof r->changes / sizeof r->changes[0]) {
    r->changes[r->count].node = element;
    r->changes[r->count].reasons = GLAY_CHANGE_STYLE;
  }
  r->count++;
}

static void determinism_and_repaint(void) {
  for (size_t i = 0; i < sizeof CHANGES / sizeof CHANGES[0]; i++) {
    const Change * c = &CHANGES[i];
    char before[1024], after[1024];
    Page pg;
    GSHSCENE_Store * store = NULL;
    GLAYPAINT_Painter * painter = NULL;
    GSHSCENE_List * a = NULL, * b = NULL, * fresh = NULL;
    GIMG_Raster * rb = NULL, * rf = NULL;
    uint64_t one = 1, two = 2, list_b, pixels_b, list_f, pixels_f;
    GMARK_Tree_Node * m;
    Restyled told = {0};
    const GMARK_CSS_Rule_Index * index = NULL;
    GMARK_CSS_Edit edit = {0};
    bool all = false;
    page_of(before, sizeof before, c, c->before);
    page_of(after, sizeof after, c, c->after);
    CHECK(paint_once(before, NULL, NULL, &one) == GLAYPAINT_OK && paint_once(before, NULL, NULL, &two) == GLAYPAINT_OK && one == two,
        "%s: two paintings differ", c->name);
    open_html(&pg, before);
    if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK || !(painter = page_painter(&pg, NULL, g_fonts_dir, NULL))) {
      die("the repaint setup", c->name);
    }
    CHECK(paint(&pg, painter, store, &a) == GLAYPAINT_OK, "%s: the first painting", c->name);
    m = element_by_id(pg.markup, "m", 1);
    edit.kind = GMARK_CSS_EDIT_ATTRIBUTE;
    edit.element = m;
    edit.name.data = "style";
    edit.name.length = 5;
    if (!m || gmark_tree_element_set_attribute(m, NULL, NULL, "style", c->after, strlen(c->after)) != GMARK_TREE_OK ||
        gmark_cssom_markup_sync(pg.binding, NULL) != GMARK_CSS_OK || gmark_cssom_document_index(pg.doc, &index) != GMARK_CSS_OK ||
        gmark_css_rule_index_restyles(index, &pg.elements, &edit, restyled, &told, &all) != GMARK_CSS_OK) {
      die("the change", c->name);
    }
    /* (A style attribute is the element's own: its subtree and no more.) */
    CHECK(!all && told.count == 1 && told.changes[0].node == m, "%s: %zu elements restyled, all %d", c->name, told.count, (int)all);
    if (glay_context_changed(pg.context, told.changes, told.count, NULL) != GLAY_OK) {
      die("the change", c->name);
    }
    glay_layout_result_unref(pg.result);
    pg.result = NULL;
    pg.env.version++;
    if (glay_context_layout(pg.context, &pg.env, &pg.result, &pg.error) != GLAY_OK) {
      die("the layout after the change", c->name);
    }
    CHECK(paint(&pg, painter, store, &b) == GLAYPAINT_OK, "%s: the repaint", c->name);
    if (b) {
      CHECK(page_raster(&pg, b, &rb) == 0, "%s: the repaint's pixels", c->name);
    }
    if (b && rb) {
      page_hashes(store, b, rb, &list_b, &pixels_b);
    }
    glaypaint_painter_destroy(painter);
    page_close(&pg);
    /* From scratch, into the same store: equal content is one handle there, so the lists compare item for item. */
    open_html(&pg, after);
    if (!(painter = page_painter(&pg, NULL, g_fonts_dir, NULL))) {
      die("the scratch painter", c->name);
    }
    CHECK(paint(&pg, painter, store, &fresh) == GLAYPAINT_OK, "%s: the painting from scratch", c->name);
    if (fresh && b && rb) {
      CHECK(page_raster(&pg, fresh, &rf) == 0, "%s: the scratch pixels", c->name);
      page_hashes(store, fresh, rf, &list_f, &pixels_f);
      CHECK(gshscene_list_equal(b, fresh), "%s: the repaint is not the painting from scratch", c->name);
      CHECK(pixels_b == pixels_f && list_b == list_f, "%s: the repaint's pixels or hash differ from scratch", c->name);
      CHECK(!gshscene_list_equal(a, fresh), "%s: the change did not change the list, so it shows nothing", c->name);
    }
    gimg_raster_destroy(rb);
    gimg_raster_destroy(rf);
    gshscene_list_destroy(a);
    gshscene_list_destroy(b);
    gshscene_list_destroy(fresh);
    glaypaint_painter_destroy(painter);
    gshscene_store_destroy(store);
    page_close(&pg);
  }
}

/* ---- angles past the range ---- */

/* An angle past the range supported is a multiple of 360deg (CSS Values 4, "Numeric Data Types"): the page is the one of 0deg. */
static void angles_past_the_range(void) {
  static const char * const forms[] = {
      "<div style=\"background:conic-gradient(from %s, red, blue)\"></div>",
      "<div style=\"background:repeating-conic-gradient(from %s, red, blue 10%%)\"></div>",
      "<div style=\"background:conic-gradient(in oklab from %s, red, blue)\"></div>",
      "<div style=\"background:linear-gradient(%s, red, blue)\"></div>",
      "<div style=\"clip-path:shape(from 0 0, arc to 40px 0 of 30px 20px rotate %s, line to 0 40px)\"></div>",
  };
  static const char * const past[] = {"calc(infinity * 1deg)", "calc(-infinity * 1deg)", "calc(NaN * 1deg)", "1e30deg", "-1e20turn"};
  for (size_t i = 0; i < sizeof forms / sizeof forms[0]; i++) {
    char html[1024];
    uint64_t zero = 0, other = 0;
    int at = snprintf(html, sizeof html, HEAD);
    snprintf(html + at, sizeof html - (size_t)at, forms[i], "0deg");
    CHECK(paint_once(html, NULL, NULL, &zero) == GLAYPAINT_OK, "angle form %zu at 0deg is not painted", i);
    snprintf(html + at, sizeof html - (size_t)at, forms[i], "30deg");
    CHECK(paint_once(html, NULL, NULL, &other) == GLAYPAINT_OK && other != zero, "angle form %zu does not read its angle", i);
    for (size_t k = 0; k < sizeof past / sizeof past[0]; k++) {
      uint64_t hash = 0;
      GLAYPAINT_Result r;
      snprintf(html + at, sizeof html - (size_t)at, forms[i], past[k]);
      r = paint_once(html, NULL, NULL, &hash);
      CHECK(r == GLAYPAINT_OK && hash == zero, "angle form %zu at %s: result %d, or not the list of 0deg", i, past[k], (int)r);
    }
  }
}

/* ---- runs of one line ---- */

/* Text of one face, size and color is one shape, however many boxes it is in: letters that join across them have no seam. What is drawn between
   two runs is still drawn between them. */
static void runs_of_a_line(void) {
  static const struct {
    const char * name, * whole, * parts;
    bool same;
  } lines[] = {
      {"a span", "<p>XXXX", "<p>XX<span>XX</span>", true},
      {"two boxes in each other", "<p>XXXX", "<p>X<b style=\"font-weight:400\"><i style=\"font-style:normal\">X</i>X</b>X", true},
      {"a translucent color", "<p style=\"color:#0008\">XXXX", "<p style=\"color:#0008\">XX<span>XX</span>", true},
      {"a turned line", "<p style=\"transform:matrix(0,1,-1,0,0,0)\">XXXX", "<p style=\"transform:matrix(0,1,-1,0,0,0)\">XX<span>XX</span>", true},
      {"another color", "<p>XXXX", "<p>XX<span style=\"color:#00d\">XX</span>", false},
      {"another size", "<p>XXXX", "<p>XX<span style=\"font-size:20px\">XX</span>", false},
      {"a line over the first run", "<p>XXXX", "<p><s>XX</s>XX", false},
      /* The second run's shadow lies over the first run and under the second. */
      {"a shadow between two runs", "<p style=\"text-shadow:-5px 0 #d00\">XX<span>XX</span>", "<p style=\"text-shadow:-5px 0 #d00\">XXXX", false},
  };
  for (size_t i = 0; i < sizeof lines / sizeof lines[0]; i++) {
    char html[1024];
    uint64_t whole = 0, parts = 1;
    snprintf(html, sizeof html, HEAD "%s", lines[i].whole);
    CHECK(paint_once(html, NULL, NULL, &whole) == GLAYPAINT_OK, "%s: the whole line is not painted", lines[i].name);
    snprintf(html, sizeof html, HEAD "%s", lines[i].parts);
    CHECK(paint_once(html, NULL, NULL, &parts) == GLAYPAINT_OK, "%s: the line in parts is not painted", lines[i].name);
    CHECK((whole == parts) == lines[i].same, "%s: the two lists are %s", lines[i].name, lines[i].same ? "not one" : "one");
  }
}

/* ---- names of one thing ---- */

/* `-webkit-image-set()` is `image-set()` (CSS Images 4, appendix A), wherever an image is. */
static void prefixed_image_sets(void) {
  static const char * const forms[] = {
      "<div style=\"width:40px;height:40px;background:%simage-set(url(/images/alpha-8x8.png) 1x, url(/images/none.png) 2x)\"></div>",
      "<div style=\"width:40px;height:40px;background:#ddd;mask-image:%simage-set(url(/images/alpha-8x8.png) 0.5x)\"></div>",
      "<div style=\"content:%simage-set(url(/images/alpha-8x8.png) 0.5x)\"></div>",
  };
  for (size_t i = 0; i < sizeof forms / sizeof forms[0]; i++) {
    uint64_t hash[2] = {0, 1};
    for (int k = 0; k < 2; k++) {
      char html[1024];
      int at = snprintf(html, sizeof html, HEAD);
      snprintf(html + at, sizeof html - (size_t)at, forms[i], k ? "-webkit-" : "");
      CHECK(paint_once(html, NULL, NULL, &hash[k]) == GLAYPAINT_OK, "image-set() form %zu, %s, is not painted", i, k ? "prefixed" : "plain");
    }
    CHECK(hash[0] == hash[1], "image-set() form %zu: the prefixed name draws another list", i);
  }
}

/* ---- the pixels of a framed document of another origin ---- */

/** The pixels of `html`, 120 by 100, RGBA; false when the page is not drawn whole. */
static bool viewport_pixels(const char * html, uint8_t * out) {
  Page pg;
  GLAYPAINT_Options base = glaypaint_options_default();
  GLAYPAINT_Painter * painter;
  GSHSCENE_Store * store = NULL;
  GSHSCENE_List * list = NULL;
  GIMG_Raster * raster = NULL;
  GLAYPAINT_Result r = GLAYPAINT_ERR_INTERNAL;
  open_html(&pg, html);
  if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK) {
    die("the scene store", NULL);
  }
  painter = page_painter(&pg, &base, g_fonts_dir, &r);
  if (painter) {
    r = paint(&pg, painter, store, &list);
  }
  if (r == GLAYPAINT_OK && page_raster(&pg, list, &raster) == 0) {
    for (uint32_t y = 0; y < 100; y++) {
      memcpy(out + (size_t)y * 480, (const uint8_t *)gimg_raster_pixels(raster) + (size_t)y * gimg_raster_stride_bytes(raster), 480);
    }
  }
  else {
    r = GLAYPAINT_ERR_INTERNAL;
  }
  gshscene_list_destroy(list);
  glaypaint_painter_destroy(painter);
  gshscene_store_destroy(store);
  page_close(&pg);
  return r == GLAYPAINT_OK;
}

#define FRAMED_HEAD                                                                                                    \
  "<!doctype html><style>html,body{margin:0;background:#fff}"                                                          \
  "iframe{display:block;border:0;width:40px;height:30px;margin:20px}p{margin:10px 0 0;width:30px;height:30px;background:#0f0}" \
  "svg{display:block}svg.defs{position:absolute}</style>"                                                              \
  "<svg class=defs width=0 height=0><filter id=o x=-3 y=-3 width=7 height=7><feOffset dx=40 dy=10 /></filter></svg>"
/** A frame of one color; `%s` is `sandbox` (another origin) or nothing, then the color. */
#define FRAME "<iframe %s srcdoc='<body style=margin:0;background:%s>'></iframe>"

/*
 * A reference filter is not applied to the pixels of a framed document of another origin (Filter Effects 1, "Clickjacking Attacks"):
 * drawing the page with the frame red and then blue, the two differ only where the frame itself is, and there by the frame's own
 * color. The filter moves what it reads, so a pixel of the frame that it read would show elsewhere.
 */
static void framed_pixels_are_kept(void) {
  static const struct {
    const char * name;
    const char * page; /**< Two `%s` for the frame's sandbox and color. */
    bool backdrop;     /**< The filter is one of what is behind. */
  } FORMS[] = {
      {"a filter on the frame", "<style>iframe{filter:url(#o)}</style>" FRAME, false},
      {"a filter on an ancestor", "<div style=filter:url(#o)>" FRAME "<p></p></div>", false},
      {"a filter on the root", "<style>html{filter:url(#o)}</style>" FRAME "<p></p>", false},
      {"a filter in a filter", "<div style=filter:url(#o)><div style=isolation:isolate;filter:url(#o)>" FRAME "</div></div>", false},
      {"a filter after a function", "<div style='filter:brightness(1) url(#o)'>" FRAME "</div>", false},
      {"a filter in SVG",
          "<svg width=120 height=100><g filter=url(#o)><foreignObject x=0 y=0 width=80 height=70>" FRAME "</foreignObject></g></svg>",
          false},
      {"a backdrop filter", FRAME "<div style=position:absolute;left:0;top:0;width:120px;height:100px;backdrop-filter:url(#o)></div>", true},
  };
  static uint8_t red[48000], blue[48000];
  for (size_t i = 0; i < sizeof FORMS / sizeof FORMS[0]; i++) {
    for (int cross = 1; cross >= 0; cross--) {
      char a[2048], b[2048];
      unsigned outside = 0, inside = 0;
      snprintf(a, sizeof a, "%s", FRAMED_HEAD);
      snprintf(b, sizeof b, "%s", FRAMED_HEAD);
      snprintf(a + strlen(a), sizeof a - strlen(a), FORMS[i].page, cross ? "sandbox" : "", "#f00");
      snprintf(b + strlen(b), sizeof b - strlen(b), FORMS[i].page, cross ? "sandbox" : "", "#00f");
      if (!viewport_pixels(a, red) || !viewport_pixels(b, blue)) {
        CHECK(false, "%s: not drawn", FORMS[i].name);
        continue;
      }
      for (uint32_t y = 0; y < 100; y++) {
        for (uint32_t x = 0; x < 120; x++) {
          const uint8_t * p = red + (y * 120 + x) * 4, * q = blue + (y * 120 + x) * 4;
          if (x >= 20 && x < 60 && y >= 20 && y < 50) {
            inside += p[0] == 255 && p[1] == 0 && p[2] == 0 && q[0] == 0 && q[1] == 0 && q[2] == 255;
          }
          else {
            outside += memcmp(p, q, 4) != 0;
          }
        }
      }
      if (cross) {
        CHECK(outside == 0 && inside == 1200, "%s: the frame's pixels reach %u others, and %u of its 1200 are its own", FORMS[i].name,
            outside, inside);
      }
      else if (!FORMS[i].backdrop) {
        /* The control: the same page with a frame of its own origin is filtered, which is what the check above would see. */
        CHECK(outside > 0, "%s: a frame of this origin is not filtered", FORMS[i].name);
      }
    }
  }
  { /* What is painted round a frame is still filtered, and a CSS filter function still reads the frame. */
    char a[2048];
    snprintf(a, sizeof a, FRAMED_HEAD "<div style=filter:url(#o)>" FRAME "<p></p></div>", "sandbox", "#f00");
    CHECK(viewport_pixels(a, red) && red[(85 * 120 + 50) * 4] == 0 && red[(85 * 120 + 50) * 4 + 1] == 255 && red[(85 * 120 + 10) * 4] == 255,
        "the content after a cross-origin frame is not filtered");
    snprintf(a, sizeof a, FRAMED_HEAD "<div style=filter:invert(1)>" FRAME "</div>", "sandbox", "#f00");
    CHECK(viewport_pixels(a, red) && red[(30 * 120 + 30) * 4] == 0 && red[(30 * 120 + 30) * 4 + 1] == 255,
        "a filter function does not read a cross-origin frame");
    /* A frame in a frame: of this origin round one of another. */
    for (int color = 0; color < 2; color++) {
      snprintf(a, sizeof a,
          FRAMED_HEAD "<div style=filter:url(#o)><iframe srcdoc=\"<style>body{margin:0}iframe{display:block;border:0;width:20px;height:30px}</style>"
                      "<iframe sandbox srcdoc='<body style=margin:0;background:%s>'></iframe>\"></iframe></div>",
          color ? "blue" : "red");
      CHECK(viewport_pixels(a, color ? blue : red), "a frame in a frame: not drawn");
    }
    {
      unsigned outside = 0, inside = 0;
      for (uint32_t y = 0; y < 100; y++) {
        for (uint32_t x = 0; x < 120; x++) {
          const size_t at = (y * 120 + x) * 4;
          if (x >= 20 && x < 40 && y >= 20 && y < 50) {
            inside += red[at] == 255 && blue[at + 2] == 255 && red[at + 2] == 0;
          }
          else {
            outside += memcmp(red + at, blue + at, 4) != 0;
          }
        }
      }
      CHECK(outside == 0 && inside == 600, "a frame in a frame: the inner pixels reach %u others, and %u of 600 are its own", outside, inside);
    }
  }
}

/* A page with the toolkit's controls, their text in the one face that every run of this program has. */
#define HEAD_FORMS \
  "<!doctype html><style>html,body{margin:0;font:10px Ahem}input,textarea,select,button{font-family:Ahem}</style>"

/* The control's own pseudo-elements, and what `appearance` leaves of a control (render_forms.h). */
static void the_parts_of_form_controls(void) {
  static const struct {
    const char * body;
    bool green; /**< Whether pure green is painted. */
  } FORMS[] = {
      {"<style>::file-selector-button{background:#0f0}</style><input type=file>", true},
      {"<style>input{color:transparent}input::file-selector-button{float:left;background:#0f0}</style><input type=file>", true},
      {"<style>::placeholder{color:#0f0;font:40px Ahem}</style><input type=number placeholder=MMMM>", true},
      {"<style>::placeholder{color:#0f0;font:40px Ahem}</style><textarea placeholder=MMMM></textarea>", true},
      {"<style>::placeholder{color:#0f0;font:40px Ahem}</style><input value=x placeholder=MMMM>", false},
      {"<style>input{appearance:none}::slider-track{background:#0f0}</style><input type=range>", true},
      {"<style>input{appearance:none}::slider-fill{background:#0f0}</style><input type=range>", true},
      {"<style>input{appearance:none}::slider-thumb{background:#0f0}</style><input type=range>", true},
      {"<style>::slider-track,::slider-fill,::slider-thumb{background:#0f0}</style><input type=range>", false},
      {"<style>meter{appearance:none}::slider-track{background:#0f0}</style><meter value=.5></meter>", true},
      {"<style>meter{appearance:none}::slider-fill{background:#0f0}</style><meter value=.5></meter>", true},
      {"<style>progress{appearance:none}::slider-track{background:#0f0}</style><progress value=.5></progress>", true},
      {"<style>progress{appearance:none}::slider-fill{background:#0f0}</style><progress value=.5></progress>", true},
      {"<style>progress{appearance:none}::slider-fill{background:#0f0}</style><progress value=0></progress>", false},
  };
  static uint8_t pixels[48000], other[48000];
  const char * const root = g_wpt_root;
  g_wpt_root = "."; /* the toolkit is on for a test of the web platform's */
  for (size_t i = 0; i < sizeof FORMS / sizeof FORMS[0]; i++) {
    char html[1024];
    unsigned green = 0;
    snprintf(html, sizeof html, HEAD_FORMS "%s", FORMS[i].body);
    CHECK(viewport_pixels(html, pixels), "control part %zu: not drawn", i);
    for (size_t at = 0; at < sizeof pixels; at += 4) {
      green += pixels[at] == 0 && pixels[at + 1] == 255 && pixels[at + 2] == 0;
    }
    CHECK((green > 0) == FORMS[i].green, "control part %zu: %u green pixels", i, green);
  }
  { /* A bar's fill is as long as its value's share of it, at the inline start. */
    CHECK(viewport_pixels(HEAD_FORMS "<style>progress{appearance:none;background:#fff;"
                          "inline-size:100px;margin:0}::slider-fill{background:#0f0}::slider-track{background:#f00}</style>"
                          "<progress value=30 max=120></progress>",
              pixels),
        "a bar's fill: not drawn");
    unsigned green = 0, red = 0;
    for (size_t at = 0; at < sizeof pixels; at += 4) {
      green += pixels[at] == 0 && pixels[at + 1] == 255;
      red += pixels[at] == 255 && pixels[at + 1] == 0;
    }
    CHECK(green > 0 && red == 3 * green, "a bar's fill: %u of %u pixels", green, green + red);
  }
  { /* `appearance: none` on a text field, and `menulist-button` on a select, are not the native look. */
    static const char * const PAIRS[][2] = {{"<input>", "<input style=appearance:none>"},
        {"<select><option>a</select>", "<select style=appearance:menulist-button><option>a</select>"}};
    for (size_t i = 0; i < sizeof PAIRS / sizeof PAIRS[0]; i++) {
      char html[512];
      snprintf(html, sizeof html, HEAD_FORMS "%s", PAIRS[i][0]);
      CHECK(viewport_pixels(html, pixels), "appearance pair %zu: not drawn", i);
      snprintf(html, sizeof html, HEAD_FORMS "%s", PAIRS[i][1]);
      CHECK(viewport_pixels(html, other) && memcmp(pixels, other, sizeof pixels) != 0, "appearance pair %zu: the same picture", i);
    }
  }
  g_wpt_root = root;
}

/* `-webkit-clip-path` is another name of `clip-path` on an HTML box. */
static void the_prefixed_clip_path_clips(void) {
  static uint8_t pixels[48000];
  CHECK(viewport_pixels("<!doctype html><body style='margin:0;background:blue'>"
                        "<div style='width:60px;height:60px;background:red;-webkit-clip-path: inset(0 30px 0 0)'></div>",
            pixels) &&
          pixels[(30 * 120 + 10) * 4] == 255 && pixels[(30 * 120 + 50) * 4] == 0 && pixels[(30 * 120 + 50) * 4 + 2] == 255,
      "-webkit-clip-path does not clip");
}

/* A list marker's shape is a square of whole pixels of the font's ascent: in a font of a pixel or two there is none, and the item is
   drawn without one. */
static void a_marker_of_no_size_is_nothing(void) {
  static const char * const SHAPES[] = {"disc", "circle", "square"};
  static uint8_t pixels[48000];
  for (size_t i = 0; i < sizeof SHAPES / sizeof SHAPES[0]; i++) {
    for (int size = 0; size <= 2; size++) {
      char html[256];
      snprintf(html, sizeof html, "<!doctype html><body style='font:%dpx Ahem'><ul style='list-style:%s'><li>x</li></ul>", size, SHAPES[i]);
      CHECK(viewport_pixels(html, pixels), "a %s marker in a %dpx font is not drawn", SHAPES[i], size);
    }
  }
}

/* A frameset's frames show their documents, each over its whole cell (HTML, "Frames and framesets"). */
static void framesets_frames_are_drawn(void) {
  static uint8_t pixels[48000];
  const char * const root = g_wpt_root;
  g_wpt_root = "."; /* a framed document is read in a test of the web platform's only */
  CHECK(viewport_pixels("<!doctype html><frameset cols='60,*' border=0>"
                        "<frame src='data:text/html,<body style=margin:0;background:red>' style='border:4px solid;padding:4px'>"
                        "<frame src='data:text/html,<body style=margin:0;background:blue>'></frameset>",
            pixels) &&
          pixels[(1 * 120 + 1) * 4] == 255 && pixels[(1 * 120 + 1) * 4 + 2] == 0 && pixels[(50 * 120 + 90) * 4] == 0 &&
          pixels[(50 * 120 + 90) * 4 + 2] == 255,
      "a frameset's frames are not drawn");
  g_wpt_root = root;
}

/* A frame's preferred color scheme is its element's used one, and its canvas is opaque where its root's scheme is another. */
static void the_color_scheme_of_a_frame(void) {
  static const struct {
    const char * element, * document;
    uint8_t r, g, b; /**< What a pixel of the frame is, over an element whose background is red. */
  } FORMS[] = {
      {"", "", 255, 0, 0},
      {"", "<style>:root{color-scheme:dark}</style>", 28, 27, 34},
      {"color-scheme:dark", "<style>:root{color-scheme:dark}</style>", 255, 0, 0},
      {"", "<style>:root{color-scheme:dark;background:#00800080}</style>", 14, 78, 17}, /* half green over the canvas */
      {"color-scheme:dark", "<style>@media(prefers-color-scheme:dark){body{margin:0;background:#00f}}</style>", 0, 0, 255},
  };
  static uint8_t pixels[48000];
  for (size_t i = 0; i < sizeof FORMS / sizeof FORMS[0]; i++) {
    char html[1024];
    const uint8_t * p = pixels + (30 * 120 + 30) * 4;
    snprintf(html, sizeof html, FRAMED_HEAD "<iframe style='background:#f00;%s' srcdoc='%s'></iframe>", FORMS[i].element, FORMS[i].document);
    CHECK(viewport_pixels(html, pixels) && abs(p[0] - FORMS[i].r) <= 1 && abs(p[1] - FORMS[i].g) <= 1 && abs(p[2] - FORMS[i].b) <= 1,
        "frame color scheme %zu: %u %u %u", i, p[0], p[1], p[2]);
  }
  { /* A frame given as SVG bytes: by an iframe, an object or an embed, and not by an image, which is a picture. */
    static const struct {
      const char * tag, * source, * element, * root;
      uint8_t r, g, b;
    } SVG[] = {
        {"iframe", "src", "", "", 255, 0, 0},
        {"iframe", "src", "color-scheme:dark", "", 255, 255, 255},
        {"object", "data", "color-scheme:dark", "", 255, 255, 255},
        {"embed", "src", "color-scheme:dark", "", 255, 255, 255},
        {"img", "src", "color-scheme:dark", "", 255, 0, 0},
        {"iframe", "src", "", "color-scheme:dark", 28, 27, 34},
        {"object", "data", "", "color-scheme:dark", 28, 27, 34},
        {"iframe", "src", "color-scheme:dark", "color-scheme:dark", 255, 0, 0},
    };
    for (size_t i = 0; i < sizeof SVG / sizeof SVG[0]; i++) {
      char html[1024];
      const uint8_t * p = pixels + (30 * 120 + 30) * 4;
      snprintf(html, sizeof html,
          FRAMED_HEAD "<%s type=image/svg+xml style='display:block;width:60px;height:60px;border:0;background:#f00;%s' "
                      "%s=\"data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' style='%s'/>\"></%s>",
          SVG[i].tag, SVG[i].element, SVG[i].source, SVG[i].root, SVG[i].tag);
      CHECK(viewport_pixels(html, pixels) && abs(p[0] - SVG[i].r) <= 1 && abs(p[1] - SVG[i].g) <= 1 && abs(p[2] - SVG[i].b) <= 1,
          "svg frame color scheme %zu: %u %u %u", i, p[0], p[1], p[2]);
    }
  }
}

/* ---- far things ---- */

/** The pixels of `form` with `length` for each `@`; false when the page is not drawn whole. */
static bool far_pixels(const char * form, const char * length, uint64_t * pixels) {
  char html[2048];
  Page pg;
  GLAYPAINT_Options base = glaypaint_options_default();
  GLAYPAINT_Painter * painter;
  GSHSCENE_Store * store = NULL;
  GSHSCENE_List * list = NULL;
  GIMG_Raster * raster = NULL;
  GLAYPAINT_Result r = GLAYPAINT_ERR_INTERNAL;
  uint64_t of_list;
  size_t at = (size_t)snprintf(html, sizeof html, HEAD);
  for (const char * c = form; *c && at + 64 < sizeof html; c++) {
    at += *c == '@' ? (size_t)snprintf(html + at, sizeof html - at, "%s", length) : 1;
    if (*c != '@') {
      html[at - 1] = *c;
    }
  }
  html[at] = 0;
  open_html(&pg, html);
  if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK) {
    die("the scene store", NULL);
  }
  painter = page_painter(&pg, &base, g_fonts_dir, &r);
  if (painter) {
    r = paint(&pg, painter, store, &list);
  }
  if (r == GLAYPAINT_OK && page_raster(&pg, list, &raster) != 0) {
    r = GLAYPAINT_ERR_LIMIT;
  }
  if (r == GLAYPAINT_OK) {
    page_hashes(store, list, raster, &of_list, pixels);
  }
  gimg_raster_destroy(raster);
  gshscene_list_destroy(list);
  glaypaint_painter_destroy(painter);
  gshscene_store_destroy(store);
  page_close(&pg);
  return r == GLAYPAINT_OK;
}

/** A stop with a component of `none` has the one of the color on either side of it, so it is two colors where those differ. */
static void missing_components_of_stops(void) {
  static const char * const kSame[][2] = {
      {"linear-gradient(90deg in srgb,color(srgb .2 0 0),color(srgb none .4 .4),color(srgb .8 .4 0))",
          "linear-gradient(90deg in srgb,color(srgb .2 0 0),color(srgb .2 .4 .4) 50%,color(srgb .8 .4 .4) 50%,color(srgb .8 .4 0))"},
      {"linear-gradient(90deg in oklch,oklch(.5 .1 90),oklch(.5 .1 none),oklch(.5 .1 180))",
          "linear-gradient(90deg,oklch(.5 .1 90) 50%,oklch(.5 .1 180) 50%)"},
      {"linear-gradient(90deg in srgb,color(srgb none 0 0),color(srgb none 0 0))", "#000"},
  };
  for (size_t i = 0; i < sizeof kSame / sizeof kSame[0]; i++) {
    uint64_t drawn = 0, color = 1;
    CHECK(far_pixels("<p style=\"background:@\">X", kSame[i][0], &drawn) && far_pixels("<p style=\"background:@\">X", kSame[i][1], &color),
        "%s is not painted", kSame[i][0]);
    CHECK(drawn == color, "%s is not %s", kSame[i][0], kSame[i][1]);
  }
}

/** Stops very far apart with a hint between them: the hint's curve has an exponent of a hundred million, and painting it ends. */
static void hint_between_far_stops(void) {
  uint64_t drawn = 0;
  CHECK(far_pixels("<p style=\"background:@\">X", "radial-gradient(green -1540359700%, 0px, darkgrey 2%)", &drawn), "a far color hint is not painted");
}

/** A repeating gradient whose stops are at one place is its last color; one too short to be seen, the average of its colors. */
static void repeats_of_no_length(void) {
  static const char * const kSame[][2] = {
      {"repeating-linear-gradient(#d00 50%,#0d0 50%,#00d 50%)", "#00d"},
      {"repeating-conic-gradient(#d00 50%,#00d 50%)", "#00d"},
      {"repeating-radial-gradient(#d00 50%,#00d 50%)", "#00d"},
      {"repeating-radial-gradient(40px 0,#e00,#00e)", "#770077"},
      {"repeating-radial-gradient(0 40px,#e00,#00e)", "#770077"},
      {"repeating-linear-gradient(#e00 0,#00e .0001px,#00e .0003px)", "#2800c6"},
  };
  for (size_t i = 0; i < sizeof kSame / sizeof kSame[0]; i++) {
    uint64_t drawn = 0, color = 1;
    CHECK(far_pixels("<p style=\"background:@\">X", kSame[i][0], &drawn) && far_pixels("<p style=\"background:@\">X", kSame[i][1], &color),
        "%s is not painted", kSame[i][0]);
    CHECK(drawn == color, "%s is not %s", kSame[i][0], kSame[i][1]);
  }
}

/* Two pages with one picture, where the picture of the first is known from the second. */
static void same_pictures(const char * what, const char * const (*pairs)[2], size_t count) {
  for (size_t i = 0; i < count; i++) {
    uint64_t drawn = 0, plain = 1;
    CHECK(far_pixels(pairs[i][0], "", &drawn) && far_pixels(pairs[i][1], "", &plain), "%s %zu is not painted", what, i);
    CHECK(drawn == plain, "%s %zu is not the picture it should be", what, i);
  }
}

/* A calculation with a percentage in the center of a gradient is of the box the gradient is drawn in, which is known when it is drawn. */
static void center_of_a_gradient_by_calculation(void) {
#define GRADIENT_BOX(image) "<p style=\"width:100px;height:60px;background:" image "\">"
  static const char * const kSame[][2] = {
      {GRADIENT_BOX("radial-gradient(circle farthest-side at calc(50% - 10px) calc(100% - 20px),red,blue)"),
          GRADIENT_BOX("radial-gradient(circle farthest-side at 40px 40px,red,blue)")},
      {GRADIENT_BOX("radial-gradient(at right calc(50% + 10px) top 5px,red,blue)"), GRADIENT_BOX("radial-gradient(at 40px 5px,red,blue)")},
      {GRADIENT_BOX("conic-gradient(from 1deg at min(50%,20px) 50%,red,blue)"), GRADIENT_BOX("conic-gradient(from 1deg at 20px 30px,red,blue)")},
      {GRADIENT_BOX("linear-gradient(red,red) no-repeat 0 0/100% calc(100% / round(up,100% / 25px))"),
          GRADIENT_BOX("linear-gradient(red,red) no-repeat 0 0/100% 20px")},
  };
#undef GRADIENT_BOX
  same_pictures("a gradient by a calculation", kSame, sizeof kSame / sizeof kSame[0]);
}

/* A mask, a clip path and the back face of a table are of its wrapper, the caption in it. */
#define TABLE(style, caption, cell)                                                                                                    \
  "<table style=\"border-spacing:0;" style "\"><caption style=\"height:15px;padding:0;" caption "\"></caption><tr><td style=\"width:40px;height:20px;"  \
  "padding:0;" cell "\"></table>"
#define HALF(color) "background:linear-gradient(90deg," color " 50%,transparent 0)"
static void groups_of_a_table(void) {
  static const char * const kSame[][2] = {
      {TABLE("mask:linear-gradient(90deg,#000 50%,transparent 0)", "background:red", "background:blue"), TABLE("", HALF("red"), HALF("blue"))},
      {TABLE("clip-path:inset(0 50% 0 0)", "background:red", "background:blue"), TABLE("", HALF("red"), HALF("blue"))},
      {TABLE("transform:rotateX(180deg);backface-visibility:hidden", "background:red", "background:blue"), TABLE("", "", "")},
  };
  same_pictures("a table", kSame, sizeof kSame / sizeof kSame[0]);
}

/* The body's background is the canvas's in a root that is a table too, and is not drawn a second time. */
static void canvas_of_a_table(void) {
#define ROOT_(html, body) "<html style=\"background:transparent;" html "\"><body style=\"background:transparent;" body "\"><div></div>"
  static const char * const kSame[][2] = {
      {ROOT_("display:table", "background:rgba(0,0,255,.5)"), ROOT_("", "background:rgba(0,0,255,.5)")},
      {ROOT_("display:table", "display:table;background:rgba(0,0,255,.5)"), ROOT_("", "background:rgba(0,0,255,.5)")},
      {ROOT_("", "display:table;background:rgba(0,0,255,.5)"), ROOT_("", "background:rgba(0,0,255,.5)")},
      {ROOT_("display:table;background:rgba(0,0,255,.5)", ""), ROOT_("background:rgba(0,0,255,.5)", "")},
      {ROOT_("display:table;background:linear-gradient(rgba(0,0,255,.5),rgba(0,0,255,.5))", ""), ROOT_("background:rgba(0,0,255,.5)", "")},
      {ROOT_("display:table", "background:linear-gradient(rgba(0,0,255,.5),rgba(0,0,255,.5))"), ROOT_("", "background:rgba(0,0,255,.5)")},
  };
#undef ROOT_
  same_pictures("the canvas of a table", kSame, sizeof kSame / sizeof kSame[0]);
}

/* A block that splits an inline box is decorated by it, unless a box on the way says it is not to be. */
static void decorations_of_a_split_inline(void) {
  static const char * const kSame[][2] = {
      {"<u>x<p>Ap</p>y</u>", "<u>x</u><p style=\"text-decoration:underline\">Ap</p><u>y</u>"},
      {"<u>x<p style=\"text-decoration-skip-self:skip-all\">Ap</p>y</u>", "<u>x</u><p>Ap</p><u>y</u>"},
  };
  same_pictures("a decoration of a split inline box", kSame, sizeof kSame / sizeof kSame[0]);
}

/* A decoration is as far from its box's baseline over a raised or lowered part of the text. */
static void decorated_shifts(void) {
#define ROW(css, u) "<style>p{margin:20px 0;font-size:20px;line-height:40px;color:transparent}b{font-weight:inherit;line-height:0;" css "}</style><p>a<u style=\"text-decoration-color:red;text-decoration-skip-ink:none;" u "\">x<b>x</b></u></p>"
#define SHIFTS(css) {ROW("", css), ROW("vertical-align:6px", css)}, {ROW("", css), ROW("vertical-align:-3px", css)}
  static const char * const kSame[][2] = {
      SHIFTS("text-decoration-line:underline"),
      SHIFTS("text-decoration-line:overline"),
      SHIFTS("text-decoration-line:line-through"),
      SHIFTS("text-decoration-line:underline;vertical-align:2px"),
  };
#undef SHIFTS
#undef ROW
  same_pictures("the decoration of a shifted text", kSame, sizeof kSame / sizeof kSame[0]);
}

/* A wave goes on from one run of the decorated text to the next. */
static void wave_over_runs(void) {
#define WAVE(text) "<p style=\"margin:0;font-size:20px;color:transparent\"><span style=\"text-decoration:underline wavy red;text-decoration-skip-ink:none\">" text "</span></p>"
  static const char * const kSame[][2] = {
      {WAVE("AAA<b style=\"font-weight:inherit\">AA</b>AAA"), WAVE("AAAAAAAA")},
  };
#undef WAVE
  same_pictures("a wave", kSame, sizeof kSame / sizeof kSame[0]);
}

/* A decoration's length that adds a share to a length is of the font size, or of the box for `text-decoration-inset`. */
static void calculated_decorations(void) {
#define U(style) "<style>p{margin:0;width:60px;font-size:20px}</style><p><span style=\"text-decoration:underline;" style "\">Aaaa</span></p>"
  static const char * const kSame[][2] = {
      {U("text-decoration-thickness:calc(10% + 3px)"), U("text-decoration-thickness:5px")},
      {U("text-decoration-thickness:min(50%,4px)"), U("text-decoration-thickness:4px")},
      {U("text-underline-offset:calc(10% + 3px)"), U("text-underline-offset:5px")},
      {U("text-decoration-inset:calc(100% + 1px)"), U("text-decoration:none")},
  };
#undef U
  same_pictures("a calculated decoration", kSame, sizeof kSame / sizeof kSame[0]);
}

/* CSS UI 4, 3.4: the outside of an outline is never smaller than twice its width, in each dimension on its own, and stays in the middle. */
static void outlines_drawn_in(void) {
#define INNER(style) "<style>p{margin:0;position:relative;width:60px;height:30px}b{position:absolute;background:red;" style "}</style>"
  static const char * const kSame[][2] = {
      {INNER("") "<p style=\"outline:4px solid red;outline-offset:-60px\"></p>", INNER("left:26px;top:11px;width:8px;height:8px") "<p><b></b></p>"},
      {INNER("") "<p style=\"outline:4px solid red;outline-offset:-20px;border-radius:9px\"></p>", INNER("left:16px;top:11px;width:28px;height:8px") "<p><b></b></p>"},
  };
#undef INNER
  same_pictures("an outline drawn in", kSame, sizeof kSame / sizeof kSame[0]);
}

/* What a backdrop filter reads ends at the nearest backdrop root, and what it makes is composited over what it read. */
static void backdrops(void) {
#define ON_BLUE(style, filter)                                                                                                         \
  "<style>p{margin:0;width:40px;height:30px}b{display:block;width:40px;height:30px;" filter "}</style>"                                  \
  "<div style=\"background:#00f\"><p style=\"" style "\"><b></b></p></div>"
#define INVERT "backdrop-filter:invert(1)"
  static const char * const kSame[][2] = {
      {ON_BLUE("clip-path:inset(-100%)", INVERT), ON_BLUE("", "")},
      {ON_BLUE("will-change:mask-image", INVERT), ON_BLUE("", "")},
      {ON_BLUE("will-change:top,Mix-Blend-Mode", INVERT), ON_BLUE("", "")},
      {ON_BLUE("will-change:transform", INVERT), ON_BLUE("", "background:#ff0")},
      {ON_BLUE("transform:translateX(0)", INVERT), ON_BLUE("", "background:#ff0")},
      {ON_BLUE("", "backdrop-filter:opacity(0)"), ON_BLUE("", "")},
      {ON_BLUE("", "backdrop-filter:invert(1) opacity(0)"), ON_BLUE("", "")},
  };
#undef INVERT
#undef ON_BLUE
  same_pictures("a backdrop", kSame, sizeof kSame / sizeof kSame[0]);
}

/* A plane of a 3D rendering context that no perspective bends has the edges a 2D transform gives it. */
static void flat_planes(void) {
#define IN_3D(style) "<div style=\"transform-style:preserve-3d;width:50px;height:50px\"><p style=\"width:40px;height:30px;background:red;" style "\"></div>"
  static const char * const kSame[][2] = {
      {IN_3D("transform:translateZ(5px)"), IN_3D("")},
      {IN_3D("transform:rotateY(180deg)"), IN_3D("")},
      {IN_3D("transform:scale3d(.5,.5,3) translateX(5px);border-radius:9px"), "<div style=\"width:50px;height:50px\"><p style=\"width:40px;height:30px;background:red;transform:scale(.5) translateX(5px);border-radius:9px\"></div>"},
      {IN_3D("transform:rotateX(90deg)"), IN_3D("background:none")},
  };
#undef IN_3D
  /* Coplanar planes are drawn in painting order: what the root's own plane shows after another plane of the context is over it. */
#define THREE(a, b, c)                                                                                                                 \
  "<style>div{position:relative}p{position:absolute;margin:0;width:40px;height:30px}</style><div style=\"transform-style:preserve-3d\"><p style=\"" a  \
  "\"></p><p style=\"left:10px;top:5px;" b "\"></p><p style=\"left:20px;top:9px;" c "\"></p></div>"
  static const char * const kOrder[][2] = {
      {THREE("background:red", "background:blue;transform:rotateX(0)", "background:lime"), THREE("background:red", "background:blue", "background:lime")},
      {THREE("background:red;transform:rotateX(0)", "background:blue;opacity:.5", "background:lime;transform:rotateX(0)"),
          THREE("background:red", "background:blue;opacity:.5", "background:lime")},
      {THREE("background:red", "background:blue;transform:translateZ(1px)", "background:lime"), THREE("background:red", "background:blue;z-index:1", "background:lime")},
  };
#undef THREE
  /* A plane a perspective bends is drawn from a picture of its ink alone, whatever makes the ink. */
#define TILT "transform:perspective(80px) rotateY(60deg);"
#define PLAIN "<p style=\"margin:0;width:40px;height:30px;background:red;" TILT "\"></p>"
  static const char * const kInk[][2] = {
      {"<p style=\"margin:0;width:40px;height:30px;background:red;filter:brightness(1);" TILT "\"></p>", PLAIN},
      {"<p style=\"margin:0;width:40px;height:30px;background:red;border-image:linear-gradient(red,red) 1;" TILT "\"></p>", PLAIN},
      {"<table style=\"border-spacing:0\"><tbody style=\"background:red;" TILT "\"><tr><td style=\"padding:0;width:40px;height:30px\"></table>",
          "<table style=\"border-spacing:0\"><tbody style=\"" TILT "\"><tr><td style=\"padding:0;width:40px;height:30px;background:red\"></table>"},
      {"<table style=\"border-spacing:0\"><tbody style=\"background:red;" TILT "\"><tr><td style=\"padding:0;width:40px;height:30px\"></table>",
          "<div style=\"width:40px;height:30px;background:none\">" PLAIN "</div>"},
  };
#undef PLAIN
#undef TILT
  same_pictures("a coplanar plane", kOrder, sizeof kOrder / sizeof kOrder[0]);
  same_pictures("a tilted plane", kInk, sizeof kInk / sizeof kInk[0]);
  same_pictures("a plane", kSame, sizeof kSame / sizeof kSame[0]);
}

/*
 * What lies outside the picture shows nothing, however far it is, and the part of a thing that is inside is drawn whatever its length:
 * the page is the one of a length that is only a few pictures long.
 */
static void far_things(void) {
  static const char * const forms[] = {
      "<div style=\"height:@\"></div>",
      "<div style=\"height:@;border:5px solid red;border-left-color:blue\"></div>",
      "<div style=\"height:@;border:9px double red\"></div>",
      "<div style=\"height:@;border:5px solid red;border-radius:20px\"></div>",
      "<div style=\"width:@;height:@;border:5px solid red;border-radius:20px\"></div>",
      "<div style=\"height:@;background:linear-gradient(90deg,red,blue)\"></div>",
      "<div style=\"height:@;background:linear-gradient(red,blue 30px,lime 70px,#000 100px)\"></div>",
      "<div style=\"height:@;background:repeating-linear-gradient(90deg,red 0 5px,blue 5px 9px) 3px 0/20px 100%\"></div>",
      "<div style=\"height:@;background:radial-gradient(circle at 20px 30px,red,blue 40px);border-radius:15px 4px\"></div>",
      "<div style=\"height:@;border:6px solid;border-image:linear-gradient(90deg,red,blue) 6\"></div>",
      "<div style=\"height:@;margin:20px;outline:5px solid red;box-shadow:9px 9px 3px blue\"></div>",
      "<div style=\"height:@;overflow:hidden;border-radius:9px\"><p style=\"width:200px;height:20px;background:red\"></p></div>",
      "<section style=\"transform:scale(2);transform-origin:0 0\"><div style=\"height:@\"></div></section>",
      "<div>x</div><span style=\"position:absolute;left:-@;border:2px solid;background:red\">zz</span>",
      "<div>x</div><span style=\"position:absolute;top:-@;writing-mode:vertical-rl;text-decoration:underline\">zz</span>",
      "<div>x</div><p style=\"position:absolute;left:-@;overflow:hidden;width:50px\"><b style=\"display:block;width:90px;background:red\">z</b></p>",
      "<div>x</div><p style=\"position:absolute;left:-@;opacity:.5;text-shadow:3px 3px red\">zz</p>",
      "<div>x</div><p style=\"position:absolute;left:-@;filter:blur(3px)\">zz</p>",
      "<div>x</div><p style=\"position:absolute;left:-@;clip-path:circle(20px);background:red\">zz</p>",
      "<div>x</div><p style=\"position:absolute;left:-@;transform:rotate(30deg);background:red\">zz</p>",
      "<div>x</div><img width=20 height=20 style=\"position:absolute;left:-@\" "
      "src=\"data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' width='20' height='20'><rect width='9' height='9' fill='red'/></svg>\">",
      "<div style=\"text-indent:-@\">x<br>y</div>",
  };
  uint64_t blank = 0;
  CHECK(far_pixels("", "", &blank), "the empty page is not drawn");
  for (size_t i = 0; i < sizeof forms / sizeof forms[0]; i++) {
    uint64_t ordinary = 0, distant = 0, edge = 0;
    CHECK(far_pixels(forms[i], "2000px", &ordinary) && ordinary != blank, "far form %zu is not drawn, or shows nothing", i);
    CHECK(far_pixels(forms[i], "99999999999px", &distant) && distant == ordinary, "far form %zu: past the range it is not drawn as it was", i);
    CHECK(far_pixels(forms[i], "8388600px", &edge) && edge == ordinary, "far form %zu: at the edge it is not drawn as it was", i);
  }
  {
    /* A run of glyphs whose first is far and whose second is in sight. */
    static const char run[] = "<p style=\"--s:@;position:absolute;left:0;margin:0;font-size:1px;word-spacing:var(--s);white-space:pre;"
        "transform-origin:0 0;transform:translate(calc(-4000*var(--s) - 7980px),-770px) scale(4000)\">x M</p>";
    uint64_t ordinary = 0, distant = 0;
    CHECK(far_pixels(run, "100px", &ordinary) && ordinary != blank, "the far run is not drawn, or shows nothing");
    CHECK(far_pixels(run, "4000px", &distant) && distant == ordinary, "far form 22: a run of a far glyph and a near one is not drawn as it was");
  }
  /* Dashes are fitted to the whole of a side, so a side that crosses the limit is drawn exactly or not at all. */
  CHECK(!far_pixels("<div style=\"height:40000000px;border:5px dashed red\"></div>", "", &blank), "a dashed side is cut off unsaid");
  /* A slanted edge that crosses the limit is drawn exactly or not at all. */
  CHECK(!far_pixels("<div style=\"height:40000000px;clip-path:polygon(0 0,100% 0,0 100%)\"></div>", "", &blank), "a slanted edge is moved unsaid");
}

/* ---- the caller's locale ---- */

/** Whether printf() writes `0,5` now. */
static bool comma_here(void) {
  char text[16];
  snprintf(text, sizeof text, "%.1f", 0.5);
  return strcmp(text, "0,5") == 0;
}

/** Puts LC_NUMERIC in a locale whose decimal point is a comma: an installed one, or one made with localedef in `dir`. */
static bool comma_locale(char * dir) {
  static const char * const names[] = {"de_DE.UTF-8", "fr_FR.UTF-8", "de-DE", "German_Germany.1252"};
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
    if (setlocale(LC_NUMERIC, names[i]) && comma_here()) {
      return true;
    }
  }
#ifndef _WIN32
  {
    char command[256];
    if (!mkdtemp(dir)) {
      *dir = 0;
      return false;
    }
    /* Under a sanitizer the runtime is preloaded, and localedef would fail on leaks of its own. */
    snprintf(command, sizeof command, "env -u LD_PRELOAD -u LD_LIBRARY_PATH localedef -i de_DE -f UTF-8 '%s/de_DE.UTF-8' >/dev/null 2>&1", dir);
    if (system(command) != 0 || setenv("LOCPATH", dir, 1) != 0) {
      return false;
    }
    return setlocale(LC_NUMERIC, "de_DE.UTF-8") && comma_here();
  }
#else
  return false;
#endif
}

/* A number the painter writes into CSS or SVG is read as the same number in every locale. */
static void the_locale_of_the_caller(void) {
  static const struct {
    const char * name, * body;
  } pages[] = {
      /* The size the drawing is told is the box's, which stands on whole device pixels: it has a fraction only under a zoom (76 / 1.5). The
         svg's own width is a percentage, which is another size when the one it is told is lost. */
      {"an inline svg", "<div style=\"zoom:1.5;width:101px\"><svg style=\"display:block;width:50%;height:90.25px\" viewBox=\"0 0 10 10\">"
                        "<rect width=\"7.5\" height=\"5\" fill=\"#00d\"/></svg></div>"},
      {"an svg image with no viewBox", "<img style=\"display:block;width:60px;height:40px\" src=\"data:image/svg+xml,"
                                       "<svg xmlns='http://www.w3.org/2000/svg' width='40.5' height='20.25'><rect width='20' height='10' fill='blue'/></svg>\">"},
  };
  enum { PAGES = sizeof pages / sizeof pages[0] };
  uint64_t point[PAGES], comma[PAGES];
  GLAYPAINT_Result before[PAGES], after[PAGES];
  char dir[] = "/tmp/pagecheck-locale-XXXXXX", html[1024];
  const char * root = g_wpt_root;
  bool made;
  g_wpt_root = "."; /* a `data:` picture is read in a test of the web platform's only */
  for (size_t i = 0; i < PAGES; i++) {
    snprintf(html, sizeof html, HEAD "%s", pages[i].body);
    before[i] = paint_once(html, NULL, NULL, &point[i]);
  }
  made = comma_locale(dir);
  for (size_t i = 0; made && i < PAGES; i++) {
    snprintf(html, sizeof html, HEAD "%s", pages[i].body);
    after[i] = paint_once(html, NULL, NULL, &comma[i]);
  }
  setlocale(LC_NUMERIC, "C");
  g_wpt_root = root;
  CHECK(made, "there is no locale with a decimal comma and localedef made none, so nothing is shown of it");
  for (size_t i = 0; made && i < PAGES; i++) {
    CHECK(before[i] == GLAYPAINT_OK && after[i] == GLAYPAINT_OK && point[i] == comma[i], "%s: results %d and %d, or the list is another where the decimal point is a comma",
        pages[i].name, (int)before[i], (int)after[i]);
  }
#ifndef _WIN32
  if (strstr(dir, "XXXXXX") == NULL && *dir) {
    char command[128];
    snprintf(command, sizeof command, "rm -rf '%s'", dir);
    CHECK(system(command) == 0, "the locale's directory is not removed");
  }
#endif
}

/* What the pages of web-platform-tests ask of the harness beside the markup: XHTML read as XML, the headers of a page, the encoding a
   link states, the directory of a sheet, the order of the names of fonts, `base`, a language by `meta`, a name with escapes, a sheet served as text,
   and the pictures of `srcset` and `poster`. Each page is drawn as its reference is. */
static void the_files_of_a_test(void) {
  static const struct {
    const char * page, * reference;
  } tests[] = {
      {"tools/pixels/tree/xml.xht", "tools/pixels/tree/green.html"},
      {"tools/pixels/tree/entity.xht", "tools/pixels/tree/green.html"},
      {"tools/pixels/tree/mathml-entity.xht", "tools/pixels/tree/green.html"},
      {"tools/pixels/tree/meta-charset.xht", "tools/pixels/tree/green.html"},
      {"tools/pixels/tree/language.xht", "tools/pixels/tree/green.html"},
      {"tools/pixels/tree/charset.html", "tools/pixels/tree/green.html"},
      {"tools/pixels/tree/base.html", "tools/pixels/tree/base-ref.html"},
      {"tools/pixels/tree/families.html", "tools/pixels/tree/families-ref.html"},
      {"tools/pixels/tree/names.html", "tools/pixels/tree/names-ref.html"},
      {"tools/pixels/tree/pictures.html", "tools/pixels/tree/pictures-ref.html"},
  };
  const char * const root = g_wpt_root;
  g_wpt_root = "tools/pixels/tree";
  for (size_t i = 0; i < sizeof tests / sizeof tests[0]; i++) {
    uint64_t hash[2] = {0, 1};
    GLAYPAINT_Result r[2];
    for (size_t k = 0; k < 2; k++) {
      size_t length = 0;
      char * text;
      g_test = k ? tests[i].reference : tests[i].page;
      text = read_file(g_test, &length);
      text = xrealloc(text, length + 1);
      text[length] = '\0';
      r[k] = paint_once(text, NULL, NULL, &hash[k]);
      free(text);
    }
    CHECK(r[0] == GLAYPAINT_OK && r[1] == GLAYPAINT_OK && hash[0] == hash[1], "%s: results %d and %d, or it is not drawn as its reference is",
        tests[i].page, (int)r[0], (int)r[1]);
  }
  g_test = NULL;
  g_wpt_root = root;
}

/* ---- limits ---- */

typedef struct Bound {
  const char * field;
  size_t offset;
  const char * html;
  uint64_t expect; /**< The smallest value that passes, where the page fixes it; 0 where it depends on the painter. */
} Bound;

#define AT(f) #f, offsetof(GLAYPAINT_Limits, f)

static const Bound BOUNDS[] = {
    {AT(max_depth), HEAD "<div style=\"position:relative;z-index:1\"><div style=\"position:relative;z-index:1\"><div></div></div></div>", 0},
    {AT(max_items), HEAD "<div></div><div></div><div></div>", 0},
    {AT(max_groups), HEAD "<div style=\"opacity:.5\"></div><div style=\"opacity:.5\"></div><div style=\"opacity:.5\"></div>", 3},
    {AT(max_filter_depth),
        HEAD "<div style=\"filter:invert(1)\"><div style=\"filter:invert(1)\"><div style=\"filter:invert(1)\"></div></div></div>", 3},
    {AT(max_mask_depth),
        HEAD "<div style=\"mask-image:linear-gradient(#000,#0000)\"><div style=\"mask-image:linear-gradient(#000,#0000)\"></div></div>", 2},
    {AT(max_mask_depth),
        HEAD "<div style=\"clip-path:circle(50%)\"><div style=\"clip-path:circle(40%)\"><div style=\"clip-path:circle(30%)\"></div></div></div>", 3},
    {AT(max_picture_bytes), HEAD "<div style=\"mask-image:linear-gradient(#000,#0000)\"></div>", 0},
    {AT(max_image_bytes), HEAD "<img src=\"/images/alpha-8x8.png\" width=40 height=40>", 0},
    {AT(max_glyph_runs), HEAD "<div style=\"font:10px Ahem\">a<br>b<br>c</div>", 3},
    {AT(max_planes),
        HEAD "<div style=\"transform-style:preserve-3d\"><div style=\"transform:rotateY(40deg)\"></div>"
             "<div style=\"margin-top:-40px;transform:rotateY(-40deg);background:#d40\"></div></div>",
        0},
};

static GLAYPAINT_Result bounded(const Bound * b, uint64_t value) {
  GLAYPAINT_Limits limits;
  memset(&limits, 0, sizeof limits);
  memcpy((char *)&limits + b->offset, &value, sizeof value);
  return paint_once(b->html, &limits, NULL, NULL);
}

static void limits_hold(void) {
  bool seen[16] = {false};
  for (size_t i = 0; i < sizeof BOUNDS / sizeof BOUNDS[0]; i++) {
    const Bound * b = &BOUNDS[i];
    uint64_t low = 1, high = UINT64_C(1) << 26; /* every page here passes far below this, and it is under each hard maximum */
    GLAYPAINT_Result top = bounded(b, b->offset == offsetof(GLAYPAINT_Limits, max_depth) ? high : UINT64_C(1) << 12);
    if (b->offset != offsetof(GLAYPAINT_Limits, max_picture_bytes) && b->offset != offsetof(GLAYPAINT_Limits, max_image_bytes)) {
      high = UINT64_C(1) << 12;
    }
    else {
      top = bounded(b, high);
    }
    CHECK(top == GLAYPAINT_OK, "%s: the page does not pass with room to spare (%d)", b->field, (int)top);
    while (low < high) {
      uint64_t mid = low + (high - low) / 2;
      if (bounded(b, mid) == GLAYPAINT_OK) {
        high = mid;
      }
      else {
        low = mid + 1;
      }
    }
    CHECK(low > 1, "%s: a value of 1 passes, so the page shows no bound", b->field);
    CHECK(low <= 1 || bounded(b, low - 1) == GLAYPAINT_ERR_LIMIT, "%s: %llu - 1 is not GLAYPAINT_ERR_LIMIT", b->field, (unsigned long long)low);
    CHECK(!b->expect || low == b->expect, "%s: the smallest value is %llu and the page makes %llu", b->field, (unsigned long long)low,
        (unsigned long long)b->expect);
    for (unsigned f = 0; f < glaypaint_limits_field_count() && f < 16; f++) {
      const char * name = NULL;
      if (glaypaint_limits_field_info(f, &name, NULL, NULL) && strcmp(name, b->field) == 0) {
        seen[f] = true;
      }
    }
  }
  for (unsigned f = 0; f < glaypaint_limits_field_count(); f++) {
    CHECK(f < 16 && seen[f], "limit %u has no page", f);
  }
  /* The step limit of a filter list: eight `url()` references are eight steps, a ninth is past it. */
  {
    char html[2048];
    for (int n = 8; n <= 9; n++) {
      int at = snprintf(html, sizeof html, HEAD "<svg width=0 height=0><filter id=f><feOffset dx=\"1\"/></filter></svg><div style=\"filter:");
      for (int k = 0; k < n; k++) {
        at += snprintf(html + at, sizeof html - (size_t)at, " url(#f)");
      }
      snprintf(html + at, sizeof html - (size_t)at, "\"></div>");
      CHECK(paint_once(html, NULL, NULL, NULL) == (n == 8 ? GLAYPAINT_OK : GLAYPAINT_ERR_LIMIT), "%d filter steps", n);
    }
  }
}

/* ---- allocation failure ---- */

typedef struct Failing {
  uint64_t made, fail_at;
  int64_t live;
} Failing;

static void * fail_malloc(void * ctx, size_t n) {
  Failing * f = ctx;
  void * p = ++f->made == f->fail_at ? NULL : malloc(n ? n : 1);
  f->live += p != NULL;
  return p;
}

static void * fail_calloc(void * ctx, size_t n, size_t size) {
  Failing * f = ctx;
  void * p = ++f->made == f->fail_at ? NULL : calloc(n ? n : 1, size ? size : 1);
  f->live += p != NULL;
  return p;
}

static void * fail_realloc(void * ctx, void * old, size_t n) {
  Failing * f = ctx;
  void * p = ++f->made == f->fail_at ? NULL : realloc(old, n ? n : 1);
  f->live += p != NULL && !old;
  return p;
}

static void fail_free(void * ctx, void * p) {
  Failing * f = ctx;
  f->live -= p != NULL;
  free(p);
}

/** Pages that between them reach the painter's allocating parts. */
static const char * const ALLOCATING[] = {
    HEAD "<div style=\"border:4px dashed #000;border-radius:9px;box-shadow:2px 2px 3px #000\">text</div>",
    HEAD "<div style=\"filter:blur(1px) url(#f);mask-image:linear-gradient(#000,#0000);opacity:.5\"></div>"
         "<svg width=0 height=0><filter id=f><feOffset dx=\"1\"/></filter></svg>",
    HEAD "<div style=\"transform-style:preserve-3d\"><div style=\"transform:rotateY(40deg)\"></div></div><img src=\"/images/alpha-8x8.png\">",
    HEAD "<div style=\"overflow:hidden;backdrop-filter:blur(2px);transform:skewX(9deg);background:linear-gradient(#f00,#00f)\">"
         "<div style=\"clip-path:circle(40%);text-shadow:1px 1px 2px;text-decoration:underline wavy\">abc</div></div>",
    HEAD "<div style=\"filter:url(#f);mask-image:linear-gradient(#000,#000)\"><iframe sandbox srcdoc='x<p style=opacity:.5>y'></iframe><div></div></div>"
         "<svg width=0 height=0><filter id=f><feOffset dx=\"1\"/></filter></svg>",
};

static void allocation_failure(void) {
  for (size_t i = 0; i < sizeof ALLOCATING / sizeof ALLOCATING[0]; i++) {
    GLAYPAINT_Result r = GLAYPAINT_ERR_OOM;
    uint64_t at = 0;
    while (r != GLAYPAINT_OK && at < 1000000) {
      Failing f = {0, 0, 0};
      GLAYPAINT_Allocator al = {&f, fail_malloc, fail_calloc, fail_realloc, fail_free};
      at += at < 400 ? 1 : 97; /* every one of the first, then a sample of the rest of a long painting */
      f.fail_at = at;
      r = paint_once(ALLOCATING[i], NULL, &al, NULL);
      CHECK(f.live == 0, "page %llu, allocation %llu failed: %lld left allocated", (unsigned long long)i, (unsigned long long)at, (long long)f.live);
      CHECK(f.made >= f.fail_at ? r == GLAYPAINT_ERR_OOM : r == GLAYPAINT_OK, "page %llu, allocation %llu: result %d after %llu allocations",
          (unsigned long long)i, (unsigned long long)at, (int)r, (unsigned long long)f.made);
      if (g_failures > 20) {
        return;
      }
    }
    CHECK(at > 10, "page %llu: only %llu allocations, the failing allocator is not the painter's", (unsigned long long)i, (unsigned long long)at);
  }
}

/* ---- a styled tree that runs out of memory ---- */

typedef struct Starved {
  GLAY_StyledTree tree, inner;
  uint64_t asked, fail_at;
  GLAY_Result failure;
} Starved;

static Starved g_starved;

static GLAY_Result starved_style(void * user, GLAY_Node node, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error) {
  if (++g_starved.asked == g_starved.fail_at) {
    return g_starved.failure;
  }
  return g_starved.inner.style(user, node, pseudo, out, version, error);
}

static GLAY_Result starved_with_parents(void * user, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * parent,
    const GMARK_CSS_Computed_Style * grandparent, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error) {
  if (++g_starved.asked == g_starved.fail_at) {
    return g_starved.failure;
  }
  return g_starved.inner.style_with_parents(user, node, pseudo, parent, grandparent, out, version, error);
}

/** Pages whose drawings ask the tree for the page's declarations. */
static const char * const STARVING[] = {
    HEAD "<style>svg{color:#00f}rect{fill:currentColor}</style><svg width=40 height=30><rect width=20 height=20></rect></svg>",
    HEAD "<style>rect{fill:var(--c,#0f0)}</style><svg width=40 height=30><defs><g id=g><rect width=9 height=9></rect></g></defs>"
         "<use href=#g style=--c:#f00></use></svg>",
    HEAD "<style>rect{fill:url(#p)}</style><svg width=0 height=0><linearGradient id=p><stop stop-color=red></stop></linearGradient></svg>"
         "<svg width=40 height=30><rect width=20 height=20></rect></svg>",
    HEAD "<svg width=60 height=40><foreignObject width=60 height=40><p>x</p></foreignObject></svg>",
    /* a blend in a drawing makes a group of the stacking context around it */
    HEAD "<div style=position:relative;z-index:0;background:#f00><svg width=40 height=30><rect width=20 height=20 style=mix-blend-mode:difference>"
         "</rect></svg></div>",
    /* a backdrop filter in a drawing has the white canvas of a page with no background of its own painted */
    "<!doctype html><style>body{margin:0;font:10px Ahem}</style><svg width=40 height=30><rect width=20 height=20 style=backdrop-filter:invert(1)>"
    "</rect></svg>",
    /* a clip path under an element that is not displayed, outside its svg, is as one that is not there */
    HEAD "<div style=display:none><svg width=0 height=0><clipPath id=c><rect width=5 height=5></rect></clipPath></svg></div>"
         "<div style=clip-path:url(#c)></div>",
    HEAD "<style>rect.r{fill:url(#p)}</style><div style=display:none><svg width=0 height=0><linearGradient id=p><stop stop-color=red></stop>"
         "</linearGradient></svg></div><svg width=40 height=30><rect class=r width=20 height=20></rect></svg>",
};

/** Each time the styled tree is asked in a painting, one is answered `failure`: the painting says `said_as`, or is as it was. */
static void the_tree_fails(GLAY_Result failure, GLAYPAINT_Result said_as) {
  for (size_t i = 0; i < sizeof STARVING / sizeof STARVING[0]; i++) {
    uint64_t whole = 0, at = 0, said = 0;
    do {
      Page pg;
      GLAYPAINT_Options base = glaypaint_options_default();
      GSHSCENE_Store * store = NULL;
      GSHSCENE_List * list = NULL;
      GLAYPAINT_Result r = GLAYPAINT_ERR_INTERNAL;
      open_html(&pg, STARVING[i]);
      g_starved.inner = *glay_markup_tree_interface(pg.adapter);
      g_starved.tree = g_starved.inner;
      g_starved.tree.style = starved_style;
      if (g_starved.inner.style_with_parents) {
        g_starved.tree.style_with_parents = starved_with_parents;
      }
      g_starved.asked = 0;
      g_starved.fail_at = at;
      g_starved.failure = failure;
      base.tree = &g_starved.tree;
      if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK) {
        die("the scene store", NULL);
      }
      GLAYPAINT_Painter * painter = page_painter(&pg, &base, g_fonts_dir, &r);
      if (painter) {
        r = paint(&pg, painter, store, &list);
      }
      const uint64_t hash = r == GLAYPAINT_OK ? gshscene_list_hash(list) : 0;
      if (!at) {
        CHECK(r == GLAYPAINT_OK && g_starved.asked, "page %llu: result %d, the tree asked %llu times", (unsigned long long)i, (int)r,
            (unsigned long long)g_starved.asked);
        whole = hash;
      }
      else if (g_starved.asked >= at) {
        said += r == said_as;
        CHECK(r == said_as || (r == GLAYPAINT_OK && hash == whole), "page %llu, the tree answered %d at ask %llu: result %d, %s",
            (unsigned long long)i, (int)failure, (unsigned long long)at, (int)r, hash == whole ? "the same picture" : "another picture");
      }
      gshscene_list_destroy(list);
      glaypaint_painter_destroy(painter);
      gshscene_store_destroy(store);
      page_close(&pg);
    } while (g_starved.asked >= at++ && g_failures <= 20);
    CHECK(said, "page %llu: no failure of the tree reached the caller", (unsigned long long)i);
  }
}

/* ---- the characters beside the runs of glyphs ---- */

/** Appends each run of glyphs of `list`, pictures included: its text, its clusters and `;`, `-` for a text of no characters, `?` for none. */
static void texts_of(const GSHSCENE_List * list, char * out, size_t size) {
  for (size_t i = 0; i < gshscene_list_count(list); i++) {
    const GSHSCENE_Item * item;
    GSHSCENE_Run_Text t;
    size_t n = strlen(out);
    if (gshscene_list_item(list, i, &item) != GSHSCENE_OK || !item->resource) {
      continue;
    }
    if (gshscene_resource_kind(item->resource) == GSHSCENE_RESOURCE_PICTURE) {
      texts_of(gshscene_resource_picture(item->resource), out, size);
    }
    if (gshscene_resource_kind(item->resource) != GSHSCENE_RESOURCE_GLYPH_RUN) {
      continue;
    }
    if (!item->text || gshscene_resource_run_text(item->text, &t) != GSHSCENE_OK) {
      snprintf(out + n, size - n, "?;");
      continue;
    }
    if (!t.length) {
      snprintf(out + n, size - n, "-;");
      continue;
    }
    snprintf(out + n, size - n, "%s[", t.text);
    for (size_t k = 0; k < t.cluster_count; k++) {
      n = strlen(out);
      snprintf(out + n, size - n, "%s%u", k ? "," : "", (unsigned)t.clusters[k]);
    }
    n = strlen(out);
    snprintf(out + n, size - n, "];");
  }
}

static void text_beside_runs(void) {
#define TEXT_PAGE(body) "<!doctype html><meta charset=utf-8><style>html,body{margin:0;background:#fff;color:#000;font:16px Lato}p{margin:0}</style>" body
  static const struct {
    const char * name, * html, * want;
  } cases[] = {
      {"a ligature is one cluster", TEXT_PAGE("<p>fin</p>"), "fin[0,2];"},
      {"a mark its face composes", TEXT_PAGE("<p>e\xCC\x81x</p>"), "e\xCC\x81x[0,3];"},
      {"a mark its face places", TEXT_PAGE("<p>q\xCC\x81x</p>"), "q\xCC\x81x[0,0,3];"},
      {"right to left, in logical order", TEXT_PAGE("<p dir=rtl style='font-family:DejaVuSansMono'>\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D</p>"),
          "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D[6,4,2,0];"},
      {"the characters once under a shadow", TEXT_PAGE("<p style='text-shadow:1px 1px red'>ab</p>"), "-;ab[0,1];"},
      {"the characters once under a stroke", TEXT_PAGE("<p style='-webkit-text-stroke:1px red'>ab</p>"), "ab[0,1];-;"},
      {"the hyphen at a soft hyphen is that soft hyphen, once", TEXT_PAGE("<p style='width:20px'>ab&shy;cd</p>"), "ab[0,1,1];\xC2\xAD[0];cd[0,1];"},
      {"an added hyphen is a soft hyphen", TEXT_PAGE("<p lang=en style='width:20px;hyphens:auto'>abcde</p>"), "ab[0,1];\xC2\xAD[0];cde[0,1,2];"},
      {"a hyphen the source wrote is a hyphen", TEXT_PAGE("<p style='width:20px'>ab-cd</p>"), "ab-[0,1,2];cd[0,1];"},
      {"an emphasis mark is no character", TEXT_PAGE("<p style='text-emphasis:dot'>a</p>"), "a[0];-;"},
      {"a glyph brought out of the square takes its characters", TEXT_PAGE("<p style='font-size:1px;word-spacing:20000000px;white-space:pre;transform-origin:0 0;transform:scale(40)'>x M</p>"), "x [0,1];"},
      {"two runs of one fill", TEXT_PAGE("<p>ab<span>cd</span></p>"), "abcd[0,1,2,3];"},
      /* The order of the list is the order a sink reads: what follows text of a line comes after it. */
      {"an added hyphen under a shadow", TEXT_PAGE("<p lang=en style='width:20px;hyphens:auto;text-shadow:1px 1px red'>abcde</p>"), "-;-;ab[0,1];\xC2\xAD[0];-;cde[0,1,2];"},
      {"a hyphen before the end of the line's last element", TEXT_PAGE("<p style='width:20px'><span style='color:red'>a</span>b&shy;cd</p>"), "a[0];b[0,0];\xC2\xAD[0];cd[0,1];"},
      {"the hyphen of right-to-left text", TEXT_PAGE("<p dir=rtl style='width:20px;font-family:DejaVuSansMono'>\xD7\x90\xD7\x91&shy;\xD7\x92\xD7\x93</p>"), "\xD7\x90\xD7\x91[2,2,0];\xC2\xAD[0];\xD7\x92\xD7\x93[2,0];"},
      {"a clamped block's ellipsis", TEXT_PAGE("<p style='width:40px;overflow:hidden;line-clamp:1;-webkit-line-clamp:1;display:-webkit-box;-webkit-box-orient:vertical'>ab cd ef</p>"), "ab [0,1,2,2];"},
      {"a text-overflow mark", TEXT_PAGE("<p style='width:40px;overflow:hidden;white-space:nowrap;text-overflow:ellipsis'>abcdefgh</p>"), "abc[0,1,2];-;"},
      {"a text-overflow mark, right to left", TEXT_PAGE("<p dir=rtl style='width:40px;overflow:hidden;white-space:nowrap;text-overflow:ellipsis'>abcdefgh</p>"), "fgh[0,1,2];-;"},
      {"marks at both ends", TEXT_PAGE("<p style='width:40px;overflow:hidden;white-space:nowrap;text-overflow:ellipsis ellipsis;margin-left:0'><span style='margin-left:-10px'>abcdefgh</span></p>"), "-;ad[0,1];-;"},
      {"one mark at the start", TEXT_PAGE("<p style='width:40px;overflow:hidden;white-space:nowrap;text-overflow:ellipsis clip'><span style='margin-left:-10px'>abcdefgh</span></p>"), "-;adefgh[0,1,2,3,4,5];"},
      {"a leader between its text", TEXT_PAGE("<style>p::after{content:leader('.') '7'}</style><p style='width:60px'>ab</p>"), "ab[0,1];.[0];.[0];.[0];.[0];.[0];.[0];.[0];.[0];7[0];"},
      {"a list marker outside", TEXT_PAGE("<ol style='margin:0'><li>ab</li></ol>"), "1. [0,1,2];ab[0,1];"},
      {"a list marker inside", TEXT_PAGE("<ol style='margin:0;list-style-position:inside'><li>ab</li></ol>"), "1. ab[0,1,2,3,4];"},
      {"ruby", TEXT_PAGE("<p><ruby>ab<rt>cd</ruby>ef</p>"), "ab[0,1];cd[0,1];ef[0,1];"},
      {"a floated first letter", TEXT_PAGE("<style>.f::first-letter{float:left;font-size:32px}</style><p>ab</p><p class=f>cd</p>"), "c[0];ab[0,1];d[0];"},
      {"an initial letter", TEXT_PAGE("<style>.f::first-letter{initial-letter:2}</style><p>ab</p><p class=f>cd</p>"), "ab[0,1];c[0];d[0];"},
      {"mixed directions", TEXT_PAGE("<p>ab \xD7\xA9\xD7\x9C <b>\xD7\x95\xD7\x9D</b> cd</p>"), "ab \xD7\xA9\xD7\x9C [0,1,2,7,5,3];\xD7\x95\xD7\x9D[2,0];-; cd[0,1,2];"},
      /* text-transform changes what is drawn and not what is copied (CSS Text 3, 2). */
      {"uppercase that lengthens", TEXT_PAGE("<p style='text-transform:uppercase'>a\xC3\x9Fz</p>"), "a\xC3\x9Fz[0,1,1,3];"},
      {"uppercase that drops accents", TEXT_PAGE("<p lang=el style='text-transform:uppercase'>\xCE\xAC\xCE\xBB</p>"), "\xCE\xAC\xCE\xBB[0,2];"},
      {"Turkish capitals", TEXT_PAGE("<p lang=tr style='text-transform:uppercase'>i\xC4\xB1</p>"), "i\xC4\xB1[0,1];"},
      {"lowercase and capitalize", TEXT_PAGE("<p style='text-transform:lowercase'>AB <span style='text-transform:capitalize'>cd</span></p>"), "AB cd[0,1,2,3,4];"},
      {"collapsed white space under a transform", TEXT_PAGE("<p style='text-transform:uppercase'>a  \n  b</p>"), "a b[0,1,2,2,2,2,2];"},
      {"white space that wraps", TEXT_PAGE("<p style='width:20px'>ab  \n  cd </p>"), "ab [0,1,2];cd [0,0,0,0,0,1,2];"},
      {"white space across elements and at the ends", TEXT_PAGE("<p>  a<span>  </span>  b  </p>"), "a b [0,0,0,1,2,2,2,2,3,3];"},
      {"preserved white space", TEXT_PAGE("<p style='white-space:pre'>a  \tb\nc</p>"), "a  \tb\n[0,1,2,3,4,5];c[0];"},
      {"preserved breaks", TEXT_PAGE("<p style='white-space:pre-line'>a  \n  b</p>"), "a\n[0,1,1,1];b[0,0,0];"},
      {"a break between ideographs", TEXT_PAGE("<p>\xE4\xB8\xAD\n\xE6\x96\x87</p>"), "\xE4\xB8\xAD\xE6\x96\x87[0,3,3];"},
      {"a break between ideographs in two elements", TEXT_PAGE("<p><span>\xE4\xB8\xAD</span> \n <span>\xE6\x96\x87</span></p>"), "\xE4\xB8\xAD\xE6\x96\x87[0,3,3,3,3];"},
      {"a break between kana past a soft hyphen", TEXT_PAGE("<p lang=ja>\xE3\x81\x82&shy;\n  \xE3\x81\x84</p>"), "\xE3\x81\x82\xC2\xAD\xE3\x81\x84[0,3,5,5,5,5];"},
      {"a break between an ideograph and a letter", TEXT_PAGE("<p>\xE4\xB8\xAD\nab</p>"), "\xE4\xB8\xAD ab[0,3,4,5];"},
      {"a break between Hangul", TEXT_PAGE("<p>\xED\x95\x9C\n\xEA\xB8\x80</p>"), "\xED\x95\x9C \xEA\xB8\x80[0,3,4];"},
      {"a break beside a zero width space", TEXT_PAGE("<p>ab&#x200B;\ncd</p>"), "ab\xE2\x80\x8B" "cd[0,1,2,5,5,6];"},
      {"a preserved break between ideographs", TEXT_PAGE("<p style='white-space:pre-line'>\xE4\xB8\xAD\n\xE6\x96\x87</p>"), "\xE4\xB8\xAD\n[0,3];\xE6\x96\x87[0];"},
      {"a mark of text-overflow's own string", TEXT_PAGE("<p style='width:40px;overflow:hidden;white-space:nowrap;text-overflow:\"~\"'>abcdefgh</p>"), "abc[0,1,2];-;"},
      {"full width", TEXT_PAGE("<p style='text-transform:full-width'>ab</p>"), "ab[0,1];"},
      {"a transformed first letter", TEXT_PAGE("<style>p::first-letter{text-transform:uppercase;color:red}</style><p>\xC3\x9F" "a</p>"), "\xC3\x9F[0,0];a[0];"},
      {"a transformed hyphenated word", TEXT_PAGE("<p lang=en style='width:30px;hyphens:auto;text-transform:uppercase'>abcde</p>"), "ab[0,1];\xC2\xAD[0];cde[0,1,2];"},
      {"an ellipsized transformed line", TEXT_PAGE("<p style='width:40px;overflow:hidden;white-space:nowrap;text-overflow:ellipsis;text-transform:uppercase'>abcdefgh</p>"), "ab[0,1];-;"},
  };
  /* A dictionary of one pattern, which breaks between "b" and "c". */
  static char pattern[] = "b1c\n", language[] = "en";
  memset(&g_hyphenation[0], 0, sizeof g_hyphenation[0]);
  g_hyphenation[0].language = language;
  g_hyphenation[0].patterns = pattern;
  g_hyphenation[0].patterns_length = strlen(pattern);
  g_hyphenation_count = 1;
  for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
    Page pg;
    GSHSCENE_Store * store = NULL;
    GSHSCENE_List * list = NULL;
    GLAYPAINT_Painter * painter;
    char got[512] = "";
    open_html(&pg, cases[i].html);
    if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK || !(painter = page_painter(&pg, NULL, g_fonts_dir, NULL))) {
      die("the scene store or the painter", NULL);
    }
    CHECK(paint(&pg, painter, store, &list) == GLAYPAINT_OK, "%s: not painted", cases[i].name);
    if (list) {
      texts_of(list, got, sizeof got);
    }
    CHECK(!strcmp(got, cases[i].want), "%s: got %s, want %s", cases[i].name, got, cases[i].want);
    gshscene_list_destroy(list);
    glaypaint_painter_destroy(painter);
    gshscene_store_destroy(store);
    page_close(&pg);
  }
  memset(&g_hyphenation[0], 0, sizeof g_hyphenation[0]);
  g_hyphenation_count = 0;
#undef TEXT_PAGE
}

#define SIZED_HEAD "<!doctype html><style>html,body{margin:0;background:#fff}iframe{display:block;border:0;width:60px}" \
  "p{margin:0;width:60px;height:10px;background:#f00}</style>"
#define OPT_IN "<meta name=responsive-embedded-sizing content=\"allow-origins=*\">"
/** A framed document of 30px, after its opt-in (or what stands for one). */
#define SHORT "<style>body{margin:0;background:#080}div{height:30px}</style><div></div>"
/** One whose content is 10px and a fifth of its initial containing block: 40px in the 150px a frame begins with. */
#define SHARE(second) "<style>body{margin:0;background:#080}div{height:10px}#b{position:absolute;left:0;right:0;top:10px;background:#00f;height:" \
  second "}</style><div></div><div id=b></div>"

/** One 40px wide, and a box out of flow a tenth of its initial containing block wide: 30px of the 300px a frame begins with. */
#define WIDE(out) "<style>html{width:40px}body{margin:0;background:#080;height:20px}div{position:absolute;left:0;top:20px;height:5px;background:#00f;width:" out \
  "}</style><div></div>"

/*
 * A frame that `frame-sizing` sizes is as tall (or wide) as its document where that document opts in (CSS Sizing 4,
 * "Responsively-sized iframes"): each page is drawn as the one that gives the frame that size by hand. The document's initial
 * containing block stays at the size the frame began with, its content box, so a percentage in it is of that.
 */
static void frames_sized_by_their_documents(void) {
  static const char * const PAIRS[][3] = {
      {"a frame is not sized by its document",
          SIZED_HEAD "<iframe style=frame-sizing:content-height srcdoc='" OPT_IN SHORT "'></iframe><p></p>",
          SIZED_HEAD "<iframe style=height:30px srcdoc='" SHORT "'></iframe><p></p>"},
      {"a document that does not opt in sizes its frame",
          SIZED_HEAD "<iframe style=frame-sizing:content-height srcdoc='" SHORT "'></iframe><p></p>",
          SIZED_HEAD "<iframe srcdoc='" SHORT "'></iframe><p></p>"},
      {"an opaque origin is matched by 'self'",
          SIZED_HEAD "<iframe sandbox style=frame-sizing:content-height srcdoc=\"<meta name=responsive-embedded-sizing content=&quot;allow-origins=&#39;self&#39;&quot;>"
                     SHORT "\"></iframe><p></p>",
          SIZED_HEAD "<iframe sandbox srcdoc=\"" SHORT "\"></iframe><p></p>"},
      {"the initial containing block of a frame sized to its height is not locked",
          SIZED_HEAD "<iframe style='frame-sizing:content-height;border:4px solid #000;padding:3px' srcdoc='" OPT_IN SHARE("20%") "'></iframe><p></p>",
          SIZED_HEAD "<iframe style='height:40px;border:4px solid #000;padding:3px' srcdoc='" SHARE("30px") "'></iframe><p></p>"},
      {"a frame is not sized to the width of its document, or its initial containing block is not locked in that axis",
          SIZED_HEAD "<iframe style='width:auto;height:30px;frame-sizing:content-width' srcdoc='" OPT_IN WIDE("10%") "'></iframe>",
          SIZED_HEAD "<iframe style='width:40px;height:30px' srcdoc='" WIDE("30px") "'></iframe>"},
  };
  static uint8_t sized[48000], by_hand[48000];
  for (size_t i = 0; i < sizeof PAIRS / sizeof PAIRS[0]; i++) {
    CHECK(viewport_pixels(PAIRS[i][1], sized) && viewport_pixels(PAIRS[i][2], by_hand) && !memcmp(sized, by_hand, sizeof sized), "%s",
        PAIRS[i][0]);
  }
}

int main(int argc, char ** argv) {
  if (argc != 3) {
    fprintf(stderr, "usage: pagecheck FONTS FONTS_DIR\n");
    return 2;
  }
  g_fonts_dir = argv[2];
  load_fonts(argv[1], argv[2]);
  determinism_and_repaint();
  angles_past_the_range();
  runs_of_a_line();
  text_beside_runs();
  prefixed_image_sets();
  missing_components_of_stops();
  hint_between_far_stops();
  repeats_of_no_length();
  center_of_a_gradient_by_calculation();
  groups_of_a_table();
  flat_planes();
  backdrops();
  canvas_of_a_table();
  decorations_of_a_split_inline();
  outlines_drawn_in();
  calculated_decorations();
  wave_over_runs();
  decorated_shifts();
  far_things();
  the_prefixed_clip_path_clips();
  framesets_frames_are_drawn();
  a_marker_of_no_size_is_nothing();
  frames_sized_by_their_documents();
  framed_pixels_are_kept();
  the_color_scheme_of_a_frame();
  the_parts_of_form_controls();
  the_locale_of_the_caller();
  the_files_of_a_test();
  limits_hold();
  allocation_failure();
  the_tree_fails(GLAY_ERR_OOM, GLAYPAINT_ERR_OOM);
  the_tree_fails(GLAY_ERR_LIMIT, GLAYPAINT_ERR_LIMIT);
  unload_fonts();
  fprintf(stdout, "pagecheck: %u checks, %u failed\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
