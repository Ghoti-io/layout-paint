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
 * The harness's toolkit of form controls, on for web-platform-tests pages and for a case that says `form-controls`. A control's native
 * look and size are the user agent's (CSS Basic UI 4, "appearance"), which here is the caller: this file adds the style a toolkit
 * gives the controls, at user-agent origin, and the painter asks it for their pictures. The sizes are the HTML Standard's where its rendering section gives one (`meter`, `progress`) and else near the
 * pinned Chromium's. The shapes are plain; nothing here claims to look like a browser's.
 *
 * A control's own pseudo-elements (`::placeholder`, `::file-selector-button` and, under `appearance: none`, `::slider-track`,
 * `::slider-fill` and `::slider-thumb`) are what a browser has in the control's own tree. Here they are elements this file adds to the
 * control, `ghoti-part`s, each styled as the pseudo-element it stands for (fm_part_style()).
 *
 * Not here: an editable value apart from the `value` attribute, and a fieldset's legend on its border.
 */

/* What the page's style is asked of; set where the page is made. */
static GMARK_CSSOM_Document * g_fm_doc;
static const GMARK_CSS_Registry * g_fm_registry;
static bool g_fm_on;

#define FM_BUTTON_FACE "rgb(239, 239, 239)"
#define FM_FIELD "rgb(255, 255, 255)"
/* How much of a bar its `value` fills, from 0 to 1. */
#define FM_SHARE(value, max) \
  "clamp(0, (attr(value type(<number>), " value ") - attr(min type(<number>), 0)) / (attr(max type(<number>), " max ") - attr(min type(<number>), 0)), 1)"

/* The text controls show their value as generated content: what a browser draws from its own tree inside the control. */
static const char fm_sheet_text[] =
    "@namespace \"http://www.w3.org/1999/xhtml\";\n"
    "input, textarea, select { margin: 0; border: 2px inset rgb(118, 118, 118); padding-block: 1px; padding-inline: 2px; background-color: " FM_FIELD "; color: black;"
    " font-size: 13.333px; font-family: sans-serif }\n"
    "textarea, select { display: inline-block }\n"
    "input::before { content: attr(value) \"\\200B\"; white-space: pre }\n"
    "input:not([type]), input[type=text i], input[type=search i], input[type=tel i], input[type=url i], input[type=email i],"
    " input[type=password i], input[type=number i] { contain: inline-size; contain-intrinsic-inline-size: 20ch }\n"
    "input[size] { contain-intrinsic-inline-size: calc(attr(size type(<integer>), 20) * 1ch) }\n"
    "input[type=password i][value]::before { content: \"\\2022\\2022\\2022\" }\n"
    "input[type=date i]::before { content: \"mm/dd/yyyy\" }\n"
    "input[type=month i]::before { content: \"--------- ----\" }\n"
    "input[type=week i]::before { content: \"Week --, ----\" }\n"
    "input[type=time i]::before { content: \"--:-- --\" }\n"
    "input[type=datetime-local i]::before { content: \"mm/dd/yyyy, --:-- --\" }\n"
    "button, input[type=button i], input[type=submit i], input[type=reset i] { margin: 0; padding-block: 1px; padding-inline: 6px; border: 2px outset rgb(118, 118, 118);"
    " background-color: " FM_BUTTON_FACE "; color: black; font-size: 13.333px; font-family: sans-serif }\n"
    "input[type=submit i]:not([value])::before { content: \"Submit\" }\n"
    "input[type=reset i]:not([value])::before { content: \"Reset\" }\n"
    "input[type=file i] { border: none; padding: 0; background-color: transparent; white-space: nowrap }\n"
    "input[type=file i]::before { content: none }\n"
    "input[type=checkbox i], input[type=radio i], input[type=range i], input[type=color i] { border: none; padding: 0; background-color: transparent }\n"
    "input[type=checkbox i] { margin: 3px 3px 3px 4px }\n"
    "input[type=radio i] { margin: 3px 3px 0 5px }\n"
    "input[type=range i] { margin: 2px }\n"
    "input[type=range i], input[type=color i], meter, progress { background-color: " FM_BUTTON_FACE " }\n"
    "input[type=checkbox i]::before, input[type=radio i]::before, input[type=range i]::before, input[type=color i]::before,"
    " input[type=image i]::before, input[type=hidden i]::before { content: none }\n"
    "meter, progress { display: inline-block; vertical-align: -0.2em; color: transparent }\n"
    "meter > *, progress > * { display: none }\n"
    /* The controls that are only a picture: ordinary boxes of a size of their own, which rotates with the writing mode and which
       `stretch` still stretches. */
    "input[type=checkbox i], input[type=radio i], input[type=range i], input[type=color i], meter, progress { contain: size }\n"
    "input[type=checkbox i], input[type=radio i] { contain-intrinsic-size: 13px }\n"
    "input[type=range i] { display: inline-block; contain-intrinsic-inline-size: 129px; contain-intrinsic-block-size: 16px }\n"
    "input[type=color i] { contain-intrinsic-inline-size: 50px; contain-intrinsic-block-size: 27px }\n"
    "meter { contain-intrinsic-inline-size: 5em; contain-intrinsic-block-size: 1em }\n"
    "progress { contain-intrinsic-inline-size: 10em; contain-intrinsic-block-size: 1em }\n"
    "textarea { overflow: auto; contain: size; contain-intrinsic-inline-size: calc(20ch + 15px); contain-intrinsic-block-size: 2lh }\n"
    "textarea[cols] { contain-intrinsic-inline-size: calc(attr(cols type(<integer>), 20) * 1ch + 15px) }\n"
    "textarea[rows] { contain-intrinsic-block-size: calc(attr(rows type(<integer>), 2) * 1lh) }\n"
    "textarea[wrap=off i] { white-space: pre }\n"
    "select { padding-inline-end: 18px; white-space: nowrap }\n"
    "select option { display: block }\n"
    "select:not([multiple], [size]):has(option[selected]) option:not([selected]),"
    " select:not([multiple], [size], :has(option[selected])) option:not(:first-of-type) { block-size: 0; overflow: hidden; visibility: hidden }\n"
    "select:is([multiple], [size]:not([size=\"1\"])) { padding-inline-end: 2px; overflow: auto; block-size: 4lh }\n"
    "select[size]:not([size=\"1\"]) { block-size: calc(attr(size type(<integer>), 4) * 1lh) }\n";

/* The controls' own pseudo-elements, which are the styles of their parts (fm_add_parts()). A sheet of its own: one string literal is
   not to pass 4095 characters. */
static const char fm_sheet_parts[] =
    "@namespace \"http://www.w3.org/1999/xhtml\";\n"
    "input::placeholder, textarea::placeholder { color: darkgray; white-space: pre }\n"
    "input[type=file i]::file-selector-button { display: inline-block; margin-inline-end: 4px; padding-block: 1px; padding-inline: 6px;"
    " border: 2px outset rgb(118, 118, 118); background-color: " FM_BUTTON_FACE "; color: black }\n"
    /* The parts of a bar under `appearance: none`, one over another in the control's block axis: the writing mode and the direction
       the parts inherit turn them. */
    "input::slider-track, meter::slider-track, progress::slider-track { display: block; block-size: 4px; margin-block-start: 6px;"
    " background-color: rgb(200, 200, 200) }\n"
    "input::slider-fill, meter::slider-fill, progress::slider-fill { display: block; block-size: 4px; margin-block-start: -4px;"
    " background-color: rgb(0, 117, 255) }\n"
    "input::slider-fill { inline-size: calc(100% * " FM_SHARE("50", "100") ") }\n"
    "meter::slider-fill { inline-size: calc(100% * " FM_SHARE("0", "1") ") }\n"
    "progress::slider-fill { inline-size: calc(100% * " FM_SHARE("0.25", "1") ") }\n"
    "input::slider-thumb { display: block; block-size: 16px; inline-size: 16px; border-radius: 8px; margin-block-start: -10px;"
    " margin-inline-start: calc((100% - 16px) * " FM_SHARE("50", "100") "); background-color: rgb(0, 92, 200) }\n";

/** Registers one sheet of the toolkit's style in `doc`; false when it cannot. The sheet lives as long as the program. */
static bool fm_register_sheet(GMARK_CSSOM_Document * doc, const GMARK_CSS_Registry * registry, const char * text, size_t length) {
  GMARK_CSS_Tree * tree = NULL;
  GMARK_CSS_Sheet * sheet = NULL;
  const bool ok = gmark_css_parse_stylesheet(text, length, NULL, &tree, NULL) == GMARK_CSS_OK &&
      gmark_css_sheet_compile(tree, registry, NULL, &sheet, NULL) == GMARK_CSS_OK &&
      gmark_cssom_document_register_sheet(doc, GMARK_CSS_ORIGIN_USER_AGENT, sheet, NULL) == GMARK_CSS_OK;
  gmark_css_tree_free(tree);
  return ok;
}

static bool fm_register(GMARK_CSSOM_Document * doc, const GMARK_CSS_Registry * registry) {
  return fm_register_sheet(doc, registry, fm_sheet_text, sizeof fm_sheet_text - 1) &&
      fm_register_sheet(doc, registry, fm_sheet_parts, sizeof fm_sheet_parts - 1);
}

static bool fm_attribute_is(const GMARK_Tree_Node * e, const char * name, const char * value) {
  GMARK_Tree_Attribute a;
  return gmark_tree_element_get_attribute(e, NULL, name, &a) && a.value_length == strlen(value) && strncasecmp(a.value, value, a.value_length) == 0;
}

static double fm_number(const GMARK_Tree_Node * e, const char * name, double otherwise) {
  GMARK_Tree_Attribute a;
  char text[64];
  char * end;
  double v;
  if (!gmark_tree_element_get_attribute(e, NULL, name, &a) || !a.value_length || a.value_length >= sizeof text) {
    return otherwise;
  }
  memcpy(text, a.value, a.value_length);
  text[a.value_length] = '\0';
  v = strtod(text, &end);
  return *end == '\0' && v - v == 0 ? v : otherwise;
}

/** The kinds of control this toolkit draws itself. */
typedef enum FmKind { FM_NONE, FM_CHECKBOX, FM_RADIO, FM_RANGE, FM_COLOR, FM_METER, FM_PROGRESS, FM_SELECT, FM_BUTTON, FM_TEXT } FmKind;

static FmKind fm_kind(const GMARK_Tree_Node * e) {
  const char * local = gmark_tree_element_local_name(e);
  if (!local) {
    return FM_NONE;
  }
  if (strcmp(local, "input") == 0) {
    return fm_attribute_is(e, "type", "checkbox") ? FM_CHECKBOX
        : fm_attribute_is(e, "type", "radio")     ? FM_RADIO
        : fm_attribute_is(e, "type", "range")     ? FM_RANGE
        : fm_attribute_is(e, "type", "color")     ? FM_COLOR
        : fm_attribute_is(e, "type", "button") || fm_attribute_is(e, "type", "submit") || fm_attribute_is(e, "type", "reset") ? FM_BUTTON
        : fm_attribute_is(e, "type", "file") || fm_attribute_is(e, "type", "image") || fm_attribute_is(e, "type", "hidden")  ? FM_NONE
                                                                                                                             : FM_TEXT;
  }
  if (strcmp(local, "textarea") == 0) {
    return FM_TEXT;
  }
  return strcmp(local, "meter") == 0 ? FM_METER
      : strcmp(local, "progress") == 0 ? FM_PROGRESS
      : strcmp(local, "select") == 0   ? FM_SELECT
      : strcmp(local, "button") == 0   ? FM_BUTTON
                                       : FM_NONE;
}

static const GMARK_CSS_Value * fm_value(const GMARK_CSS_Computed_Style * style, const char * property) {
  return gmark_css_computed_root(style, gmark_css_registry_find_property(g_fm_registry, property, strlen(property)));
}

static bool fm_keyword_starts(const GMARK_CSS_Value * v, const char * prefix) {
  return v && v->kind == GMARK_CSS_VAL_KEYWORD && v->text.length >= strlen(prefix) && memcmp(v->text.data, prefix, strlen(prefix)) == 0;
}

/** Whether the control's inline axis is vertical, and whether it runs against the axis (rtl, and `sideways-lr` whose lines go up). */
static void fm_axis(const GMARK_CSS_Computed_Style * style, bool * vertical, bool * reversed) {
  const GMARK_CSS_Value * mode = fm_value(style, "writing-mode");
  *vertical = fm_keyword_starts(mode, "vertical") || fm_keyword_starts(mode, "sideways");
  *reversed = fm_keyword_starts(fm_value(style, "direction"), "rtl") != fm_keyword_starts(mode, "sideways-lr");
}

typedef struct FmCanvas {
  GSHSCENE_Store * store;
  GSHSCENE_List * list;
  bool failed;
} FmCanvas;

static void fm_rect(FmCanvas * c, double x, double y, double w, double h, double radius, const double rgba[4]) {
  GSHGEOM_Path * path = NULL;
  const GSHSCENE_Resource * shape = NULL;
  GSHSCENE_Paint paint;
  GSHGEOM_Map map;
  const double limit = fmin(radius, fmin(w, h) / 2);
  const GSHGEOM_Corner corner = {limit, limit};
  const GSHGEOM_Corner corners[4] = {corner, corner, corner, corner};
  if (c->failed || w <= 0 || h <= 0) {
    return;
  }
  memset(&paint, 0, sizeof paint);
  paint.kind = GSHSCENE_PAINT_SOLID;
  memcpy(paint.rgba, rgba, sizeof paint.rgba);
  c->failed = gshgeom_map_identity(2, &map) != GSHGEOM_OK || gshgeom_path_create(NULL, NULL, 2, &path) != GSHGEOM_OK ||
      gshgeom_path_add_rounded_rect(path, x, y, w, h, corners, 0, 0) != GSHGEOM_OK || gshscene_store_intern_path(c->store, path, &shape) != GSHSCENE_OK ||
      gshscene_list_fill(c->list, shape, &map, GSHGEOM_FILL_NONZERO, &paint, 0, 0.0) != GSHSCENE_OK;
  gshscene_resource_release(shape);
  gshgeom_path_destroy(path);
}

/** A bar of the part from `from` to `to` (fractions from the inline start), `share` of the control across. */
static void fm_bar(FmCanvas * c, const GLAYPAINT_WidgetRequest * r, bool vertical, bool reversed, double from, double to, double share,
    double radius, const double rgba[4]) {
  const double length = vertical ? r->height : r->width, across = vertical ? r->width : r->height;
  const double start = (reversed ? 1 - to : from) * length, size = (to - from) * length, side = across * (1 - share) / 2;
  fm_rect(c, vertical ? side : start, vertical ? start : side, vertical ? across * share : size, vertical ? size : across * share, radius, rgba);
}

/** Whether a button or select still has the toolkit's border and face: a page's own disables the native look (CSS Basic UI 4). */
static bool fm_own_border(const GMARK_CSS_Computed_Style * style, FmKind kind) {
  const GMARK_CSS_Value * line = fm_value(style, "border-top-style");
  const GMARK_CSS_Value * back = fm_value(style, "background-color");
  const bool field = kind == FM_SELECT || kind == FM_TEXT;
  const char * own = field ? FM_FIELD : FM_BUTTON_FACE;
  return fm_keyword_starts(line, field ? "inset" : "outset") && back && back->text.length == strlen(own) &&
      memcmp(back->text.data, own, back->text.length) == 0;
}

/** The painter's widget for the toolkit's controls: a picture, or none for one that is drawn from its style (a text control). */
static GLAYPAINT_Result fm_paint(const GLAYPAINT_WidgetRequest * r, GSHSCENE_Store * store, const GSHSCENE_Resource ** picture) {
  static const double edge[4] = {118.0 / 255, 118.0 / 255, 118.0 / 255, 1}, face[4] = {239.0 / 255, 239.0 / 255, 239.0 / 255, 1},
                      white[4] = {1, 1, 1, 1};
  const GMARK_Tree_Node * e = (const GMARK_Tree_Node *)r->element;
  const FmKind kind = fm_kind(e);
  const double px = r->device_pixel_ratio * r->zoom, w = r->width, h = r->height, round = (w < h ? w : h) / 2;
  double accent[4] = {0, 117.0 / 255, 1, 1};
  GMARK_CSS_Computed_Style * style = NULL;
  GMARK_Tree_Attribute a;
  FmCanvas c = {store, NULL, false};
  bool vertical, reversed, checked;
  if (kind == FM_NONE || gmark_cssom_document_computed_style(g_fm_doc, e, NULL, 0, &style) != GMARK_CSS_OK) {
    return GLAYPAINT_OK;
  }
  fm_axis(style, &vertical, &reversed);
  if ((kind == FM_BUTTON || kind == FM_SELECT || kind == FM_TEXT) && !fm_own_border(style, kind)) {
    gmark_css_computed_free(style);
    return GLAYPAINT_OK;
  }
  gmark_css_computed_free(style);
  if (!r->accent_auto) {
    memcpy(accent, r->accent, sizeof accent);
  }
  checked = gmark_tree_element_get_attribute(e, NULL, "checked", &a);
  if (gshscene_list_create(NULL, NULL, store, &c.list) != GSHSCENE_OK) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  switch (kind) {
    case FM_CHECKBOX:
    case FM_RADIO: {
      const double radius = kind == FM_RADIO ? round : 2 * px;
      fm_rect(&c, 0, 0, w, h, radius, checked ? accent : edge);
      fm_rect(&c, px, px, w - 2 * px, h - 2 * px, kind == FM_RADIO ? radius - px : px, checked && kind == FM_CHECKBOX ? accent : white);
      if (checked) {
        fm_rect(&c, w / 4, h / 4, w / 2, h / 2, kind == FM_RADIO ? round / 2 : 0, kind == FM_RADIO ? accent : white);
      }
      break;
    }
    case FM_RANGE: {
      const double lo = fm_number(e, "min", 0), hi = fm_number(e, "max", 100), v = fm_number(e, "value", (lo + hi) / 2);
      const double at = hi > lo ? fmin(fmax((v - lo) / (hi - lo), 0), 1) : 0, length = vertical ? h : w, thumb = fmin(16 * px, length);
      const double start = (reversed ? 1 - at : at) * (length - thumb);
      fm_bar(&c, r, vertical, reversed, 0, 1, 0.25, 2 * px, face);
      fm_bar(&c, r, vertical, reversed, 0, at, 0.25, 2 * px, accent);
      fm_rect(&c, vertical ? (w - thumb) / 2 : start, vertical ? start : (h - thumb) / 2, thumb, thumb, thumb / 2, accent);
      break;
    }
    case FM_METER:
    case FM_PROGRESS: {
      const double lo = kind == FM_METER ? fm_number(e, "min", 0) : 0, hi = fm_number(e, "max", 1), v = fm_number(e, "value", -1);
      fm_bar(&c, r, vertical, reversed, 0, 1, 0.75, 0, face);
      if (kind == FM_PROGRESS && !gmark_tree_element_get_attribute(e, NULL, "value", &a)) {
        fm_bar(&c, r, vertical, reversed, 0.1, 0.35, 0.75, 0, accent);
      }
      else if (hi > lo) {
        fm_bar(&c, r, vertical, reversed, 0, fmin(fmax((v - lo) / (hi - lo), 0), 1), 0.75, 0, accent);
      }
      break;
    }
    case FM_COLOR: {
      double rgba[4] = {0, 0, 0, 1};
      unsigned red, green, blue;
      char text[8] = {0};
      if (gmark_tree_element_get_attribute(e, NULL, "value", &a) && a.value_length == 7) {
        memcpy(text, a.value, 7);
        if (sscanf(text, "#%2x%2x%2x", &red, &green, &blue) == 3) {
          rgba[0] = red / 255.0;
          rgba[1] = green / 255.0;
          rgba[2] = blue / 255.0;
        }
      }
      fm_rect(&c, 0, 0, w, h, 3 * px, edge);
      fm_rect(&c, px, px, w - 2 * px, h - 2 * px, 2 * px, face);
      fm_rect(&c, 4 * px, 4 * px, w - 8 * px, h - 8 * px, 0, rgba);
      break;
    }
    case FM_TEXT: /* The native field: a thin rounded line, where the primitive one is the style's inset border. */
      fm_rect(&c, 0, 0, w, h, 2 * px, edge);
      fm_rect(&c, px, px, w - 2 * px, h - 2 * px, px, white);
      break;
    case FM_SELECT:
    case FM_BUTTON:
      /* `menulist-button` is `auto`, but that on a drop-down select it keeps the style's own box and draws the button alone (CSS Basic UI 4). */
      if (!(kind == FM_SELECT && !gmark_tree_element_get_attribute(e, NULL, "multiple", &a) && fm_number(e, "size", 1) <= 1 &&
              r->appearance_length == 15 && memcmp(r->appearance, "menulist-button", 15) == 0)) {
        fm_rect(&c, 0, 0, w, h, 4 * px, edge);
        fm_rect(&c, px, px, w - 2 * px, h - 2 * px, 3 * px, kind == FM_SELECT ? white : face);
      }
      if (kind == FM_SELECT && !gmark_tree_element_get_attribute(e, NULL, "multiple", &a) && fm_number(e, "size", 1) <= 1) {
        /* The drop-down button, at the inline end. */
        const double side = 6 * px, end = (vertical ? h : w) - side - 6 * px, at = reversed ? (vertical ? h : w) - end - side : end;
        fm_rect(&c, vertical ? (w - side) / 2 : at, vertical ? at : (h - side) / 2, side, side, px, edge);
      }
      break;
    case FM_NONE:
      break;
  }
  c.failed = c.failed || gshscene_list_close(c.list) != GSHSCENE_OK || gshscene_store_intern_picture(store, c.list, picture) != GSHSCENE_OK;
  gshscene_list_destroy(c.list);
  return c.failed ? GLAYPAINT_ERR_INTERNAL : GLAYPAINT_OK;
}

/* -------------------------------------------------------------------------------------------------------------- */
/* The controls' own pseudo-elements                                                                               */
/* -------------------------------------------------------------------------------------------------------------- */

#define FM_PART "ghoti-part"
#define FM_HTML "http://www.w3.org/1999/xhtml"

/** Adds to `control` the part that stands for its pseudo-element `pseudo`, with `text` in it (NULL for none). */
static bool fm_add_part(GMARK_Tree_Document * tree, GMARK_Tree_Node * control, const char * pseudo, const char * text, size_t length) {
  GMARK_Tree_Node * part = NULL, * words = NULL;
  return gmark_tree_create_element(tree, FM_HTML, NULL, FM_PART, &part) == GMARK_TREE_OK &&
      gmark_tree_element_set_attribute(part, NULL, NULL, "pseudo", pseudo, strlen(pseudo)) == GMARK_TREE_OK &&
      (!text || (gmark_tree_create_text(tree, text, length, &words) == GMARK_TREE_OK && gmark_tree_append_child(part, words) == GMARK_TREE_OK)) &&
      gmark_tree_append_child(control, part) == GMARK_TREE_OK;
}

/** Whether the element's `appearance` computes to `none`, which leaves a bar the parts that make it (its primitive appearance). */
static bool fm_appearance_none(const GMARK_Tree_Node * e) {
  GMARK_CSS_Computed_Style * style = NULL;
  bool none = false;
  if (gmark_cssom_document_computed_style(g_fm_doc, e, NULL, 0, &style) == GMARK_CSS_OK && style) {
    const GMARK_CSS_Value * v = fm_value(style, "appearance");
    none = v && v->kind == GMARK_CSS_VAL_KEYWORD && v->text.length == 4 && memcmp(v->text.data, "none", 4) == 0;
    gmark_css_computed_free(style);
  }
  return none;
}

/**
 * Gives every control of the tree its parts, when the styles have been computed once (a bar's depend on its `appearance`). True when the
 * tree changed, and the styles are to be synchronized again; dies when a part cannot be made.
 */
static bool fm_add_parts(GMARK_Tree_Document * tree) {
  GMARK_Tree_Node * const root = gmark_tree_document_root(tree);
  bool changed = false, ok = true;
  for (GMARK_Tree_Node * e = root; e && ok; e = (GMARK_Tree_Node *)gmark_tree_node_next_in_order(root, e, false)) {
    const char * local = gmark_tree_node_kind(e) == GMARK_TREE_KIND_ELEMENT ? gmark_tree_element_local_name(e) : NULL;
    GMARK_Tree_Attribute holder, value;
    if (!local) {
      continue;
    }
    const FmKind kind = fm_kind(e);
    const bool input = strcmp(local, "input") == 0;
    if (input && fm_attribute_is(e, "type", "file")) {
      GMARK_Tree_Node * words = NULL;
      ok = fm_add_part(tree, e, "::file-selector-button", "Choose File", 11) &&
          gmark_tree_create_text(tree, "No file chosen", 14, &words) == GMARK_TREE_OK && gmark_tree_append_child(e, words) == GMARK_TREE_OK;
      changed = true;
    }
    else if (kind == FM_TEXT && gmark_tree_element_get_attribute(e, NULL, "placeholder", &holder) &&
        (input ? !gmark_tree_element_get_attribute(e, NULL, "value", &value) || !value.value_length : !gmark_tree_node_first_child(e))) {
      ok = fm_add_part(tree, e, "::placeholder", holder.value, holder.value_length);
      changed = true;
    }
    else if ((kind == FM_RANGE || kind == FM_METER || kind == FM_PROGRESS) && fm_appearance_none(e)) {
      /* A bar's own content is fallback and is not shown. */
      ok = fm_add_part(tree, e, "::slider-track", NULL, 0) && fm_add_part(tree, e, "::slider-fill", NULL, 0) &&
          (kind != FM_RANGE || fm_add_part(tree, e, "::slider-thumb", NULL, 0));
      changed = true;
    }
  }
  if (!ok) {
    die("the parts of a form control", NULL);
  }
  return changed;
}

/* The tree layout and the painter read: the markup adapter's, but that a part's style is its pseudo-element's. */
static GLAY_StyledTree g_fm_tree, g_fm_inner;

/** The pseudo-element `node` stands for, of the control `*control`; NULL for a node that is no part. */
static const char * fm_part(GLAY_Node node, const GMARK_Tree_Node ** control, size_t * length) {
  const GMARK_Tree_Node * e = (const GMARK_Tree_Node *)node;
  GMARK_Tree_Attribute a;
  const char * local = gmark_tree_node_kind(e) == GMARK_TREE_KIND_ELEMENT ? gmark_tree_element_local_name(e) : NULL;
  if (!local || strcmp(local, FM_PART) != 0 || !gmark_tree_element_get_attribute(e, NULL, "pseudo", &a)) {
    return NULL;
  }
  *control = gmark_tree_node_parent(e);
  *length = a.value_length;
  return a.value;
}

static GLAY_Result fm_part_style(const GMARK_Tree_Node * control, const char * selector, size_t length, GLAY_Pseudo pseudo,
    GMARK_CSS_Computed_Style ** out, uint64_t * version) {
  *out = NULL;
  *version = 0;
  if (pseudo != GLAY_PSEUDO_NONE) {
    return GLAY_OK;
  }
  return gmark_cssom_document_computed_style_version(g_fm_doc, control, selector, length, version) == GMARK_CSS_OK &&
          gmark_cssom_document_computed_style(g_fm_doc, control, selector, length, out) == GMARK_CSS_OK
      ? GLAY_OK
      : GLAY_ERR_INTERNAL;
}

static GLAY_Result fm_style(void * user, GLAY_Node element, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out, uint64_t * version,
    GLAY_Error * error) {
  const GMARK_Tree_Node * control = NULL;
  size_t length = 0;
  const char * selector = fm_part(element, &control, &length);
  return selector ? fm_part_style(control, selector, length, pseudo, out, version) : g_fm_inner.style(user, element, pseudo, out, version, error);
}

static GLAY_Result fm_style_with_parents(void * user, GLAY_Node element, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * parent,
    const GMARK_CSS_Computed_Style * first_line_parent, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error) {
  const GMARK_Tree_Node * control = NULL;
  size_t length = 0;
  const char * selector = fm_part(element, &control, &length);
  return selector ? fm_part_style(control, selector, length, pseudo, out, version)
                  : g_fm_inner.style_with_parents(user, element, pseudo, parent, first_line_parent, out, version, error);
}

/** `tree` with the parts styled as what they stand for, where the toolkit is on. */
static const GLAY_StyledTree * fm_tree(const GLAY_StyledTree * tree) {
  if (!g_fm_on) {
    return tree;
  }
  g_fm_inner = g_fm_tree = *tree;
  g_fm_tree.style = fm_style;
  if (tree->style_with_parents) {
    g_fm_tree.style_with_parents = fm_style_with_parents;
  }
  return &g_fm_tree;
}

