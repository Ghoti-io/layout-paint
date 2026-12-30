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
 * What the painter's source files share: the painter's state, the properties it reads, and the readers of computed
 * values. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_INTERNAL_H
#define GHOTI_IO_GLAYPAINT_INTERNAL_H

#include <ghoti.io/layout/fragment_index.h>
#include <ghoti.io/layout/paint.h>
#include <ghoti.io/markup/css/css_color_convert.h>
#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/layout-paint/painter.h>

#include <ghoti.io/markup/css/css_color.h>
#include <ghoti.io/markup/css/css_forced_colors.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_registry.h>
#include <ghoti.io/markup/css/css_value.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** The sides in the order markup's ::GMARK_CSS_Side has them: top, right, bottom, left. */
enum { GLAYPAINT_TOP = 0, GLAYPAINT_RIGHT, GLAYPAINT_BOTTOM, GLAYPAINT_LEFT };
/** The corners in the order the shape waist has them: top-left, top-right, bottom-right, bottom-left. */
enum { GLAYPAINT_TL = 0, GLAYPAINT_TR, GLAYPAINT_BR, GLAYPAINT_BL };

/** The properties the painter reads, found once in the registry the painter was made with. */
typedef struct GLAYPAINT_Props {
  GMARK_CSS_Property_Id border_color[4], border_style[4], border_width[4], padding[4];
  GMARK_CSS_Property_Id radius[4];
  GMARK_CSS_Property_Id border_limit, border_clip[4]; ///< `border-limit` and the physical `border-*-clip`, top, right, bottom, left.
  GMARK_CSS_Property_Id corner_shape[4];             ///< The physical `corner-*-shape`, in the order of the radii.
  GMARK_CSS_Property_Id empty_cells;
  GMARK_CSS_Property_Id display;
  GMARK_CSS_Property_Id background_color, background_clip, background_image, box_shadow_offset; ///< The last is `none` where there is no shadow.
  GMARK_CSS_Property_Id outline_color, outline_style, outline_width, outline_offset;
  GMARK_CSS_Property_Id visibility, color, box_sizing, float_;
  GMARK_CSS_Property_Id overflow_x, overflow_y;
  GMARK_CSS_Property_Id backface_visibility, perspective;
  GMARK_CSS_Property_Id print_color_adjust, appearance, accent_color, text_shadow;
  GMARK_CSS_Property_Id rule_width[2], rule_style[2], rule_color[2], rule_break[2], rule_items[2]; ///< By GLAY_GapAxis: `column-rule-*`, `row-rule-*`.
  GMARK_CSS_Property_Id rule_inset[2][2][2]; ///< [axis][cap, junction][start, end].
  GMARK_CSS_Property_Id rule_overlap;
} GLAYPAINT_Props;

/** One row of the table of what is not drawn yet (refused.inc), with the property's id in the registry. */
typedef struct GLAYPAINT_RefusedRow {
  const char * property;
  const char * owner;
  GMARK_CSS_Property_Id id;
} GLAYPAINT_RefusedRow;

/** A property the page's sheets may set on an element of an inline `svg` (svgdoc.c). */
typedef struct GLAYPAINT_SvgProp {
  const char * name; ///< The registry's.
  size_t length;
  GMARK_CSS_Property_Id id;
  bool inherited;
} GLAYPAINT_SvgProp;

struct GLAYPAINT_Painter {
  uint32_t (*tag)(void * user, const GLAYPAINT_TagRequest * request); ///< The caller's tags (painter.h), or NULL.
  void * tag_user;
  GLAYPAINT_Allocator allocator;
  GLAYPAINT_Limits limits;
  bool strict;
  const GMARK_CSS_Registry * registry;
  const GLAY_StyledTree * tree;
  GLAYPAINT_Props props;
  GLAYPAINT_RefusedRow * refused; ///< The rows of refused.inc, resolved.
  size_t refused_count;
  GLAYPAINT_SvgProp * svg_props; ///< Every property the vector library reads that the registry has, longhands only.
  size_t svg_prop_count;
  const GLAYPAINT_Content * content;       ///< The caller's decoded pictures, or NULL (painter.h).
  bool scrollbar_buttons;                  ///< Arrow buttons at the ends of a scrollbar's track (painter.h).
  const GLAYPAINT_Platform * platform;     ///< The platform's answers, or NULL (painter.h).
  const GLAYPAINT_Highlights * highlights; ///< The frame's highlights, or NULL (painter.h).
  const GLAYPAINT_Widgets * widgets;       ///< The toolkit's widget painter, or NULL (painter.h).
  bool print_economy;                      ///< `print-color-adjust: economy` drops backgrounds (painter.h).
  bool forced_backplate;                   ///< The forced colors backplate is drawn (painter.h).
  int target_space;                        ///< A ::GLAYPAINT_Target (color.c).
  bool exact_glyph_positions;              ///< Glyph origins are not put on quarter pixels (painter.h).
  struct GLAYPAINT_ImageProps * images;    ///< The properties image.c, gradient.c and layer.c read, found on first use (paintimg.h).
  bool embedded;                           ///< Painting the content of a `foreignObject` (svgdoc.c): no canvas of its own.
  const GLAY_Box * embedded_root;          ///< Then the root's box, whose effects the SVG element already applies.
  int nesting;                             ///< How many documents deep this painting is (`foreignObject`, `iframe`).
  bool framed;                             ///< Painting the document of a frame, whose canvas is transparent where it has no color.
  struct GLAYPAINT_Shield * shield;        ///< What the painting in progress keeps from reference filters (shield.h).
  GLAY_Context * context;                  ///< The layout being painted, for `element()`; set by glaypaint__lower().
  const GLAY_LayoutResult * result;
  const GLAY_Environment * environment;
  struct GLAYPAINT_Pages * pages;          ///< The pages of the document being printed, or NULL (pages.c).
  struct GLAYPAINT_Element * element;      ///< While painting one element as an image: that element; NULL otherwise.
};

/** An element being painted as an image (`element()`): the lowering draws its subtree alone, and says where it was. */
typedef struct GLAYPAINT_Element {
  const GLAY_Box * box;
  const struct GLAYPAINT_Element * outer; ///< The element whose painting asked for this one: a chain that may not repeat.
  bool found;                             ///< An item of the box was met; what follows holds its border box.
  double x, y, w, h;                      ///< Device px, in the box's own plane.
  double map[6];                          ///< From there to the target.
} GLAYPAINT_Element;

/** Free what image.c keeps in the painter (a no-op for a painter that never drew an image). */
void glaypaint__images_free(GLAYPAINT_Painter * painter);

/** Find every property the vector library reads in the registry; false when out of memory. */
bool glaypaint__svg_props_init(GLAYPAINT_Painter * painter);

/** Find every property the painter reads and every row of refused.inc in the registry. */
GLAYPAINT_Result glaypaint__props_init(GLAYPAINT_Painter * painter, GLAYPAINT_Error * error);

/** The number of rows of refused.inc, which the unit tests check against the table. */
size_t glaypaint__refused_table_count(void);
/** Row `index` of refused.inc: its property and owner (static); false past the end. */
bool glaypaint__refused_table_at(size_t index, const char ** property, const char ** owner);

/** Whether `v` is the keyword `word` (ASCII case-insensitive), looking through a list of one. */
bool glaypaint__is_keyword(const GMARK_CSS_Value * v, const char * word);
/** Whether a computed `display` is that of an inline box: outside `inline` and inside `flow`, a list item or not. */
bool glaypaint__inline_flow(const GMARK_CSS_Value * display);

/** The `K` of a computed `corner-*-shape` (`superellipse(K)`): 1 for round, 0 bevel, -1 scoop, 2 squircle, 1e308 square, -1e308 notch; 1 for a value it does not know. */
double glaypaint__read_corner_shape(const GMARK_CSS_Value * v);

/** What reading a color gave. */
typedef enum GLAYPAINT_ColorKind {
  GLAYPAINT_COLOR_OK = 0,   ///< `rgba` holds a straight sRGB color, red, green and blue in 0 to 1.
  GLAYPAINT_COLOR_UNRESOLVED, ///< A color nothing gives numbers for (`device-cmyk()`, a custom color space): a refusal owned by 5.7.1.
  GLAYPAINT_COLOR_ERROR     ///< The value is not a color at all: an internal error.
} GLAYPAINT_ColorKind;

/**
 * @brief The color a computed value gives, with `currentcolor` resolved to the style's used `color`.
 *
 * @param style The style whose `color` a `currentcolor` takes.
 */
GLAYPAINT_ColorKind glaypaint__read_color(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Value * v, double rgba[4]);

/** The gamut colors are mapped into: the target's. */
GMARK_CSS_Gamut glaypaint__gamut(const GLAYPAINT_Painter * painter);

/** Name sRGB as the space of a paint that names none, when the target is not sRGB (color.c). */
void glaypaint__label_space(const GLAYPAINT_Painter * painter, GSHSCENE_Color_Space * space);
/** Gives a paint color in extended sRGB coordinates with a channel outside 0 to 1 as linear sRGB, which the scene reads as meant. */
void glaypaint__extended_to_linear(double rgba[4], GSHSCENE_Color_Space * space);
/** The relative luminance of a color in sRGB coordinates: 0 for black, 1 for white. */
double glaypaint__luminance(const double rgb[3]);
/** label_space and extended_to_linear, for a solid paint or a gradient's stop. */
void glaypaint__label_paint(const GLAYPAINT_Painter * painter, double rgba[4], GSHSCENE_Color_Space * space);

/** A computed color in the space the standard computes it in, unmapped: what gradients interpolate. */
GLAYPAINT_ColorKind glaypaint__color_value(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Value * v, GMARK_CSS_Color_Value * out);

/** `value` as straight sRGB, mapped into `gamut` and held in bytes as a browser holds it; false for a space with no numbers. */
bool glaypaint__color_finish(const GMARK_CSS_Color_Value * value, GMARK_CSS_Gamut gamut, double rgba[4]);

/** Straight sRGB `rgba` of a browser's byte color: `raw` is red, green and blue in 0 to 255 and the alpha in 0 to 1 (see style.c). */
void glaypaint__quantize_color(const double raw[4], double rgba[4]);

/** Whether `v` is `currentcolor`, as a keyword or as a color. */
bool glaypaint__is_currentcolor(const GMARK_CSS_Value * v);

/** Whether the element's used color scheme is dark (Color Adjust 1, 2.3), as markup computed it; false for no style. */
bool glaypaint__dark(const GMARK_CSS_Computed_Style * style);

/** System color `name` (CSS Color 4 spelling) of the scheme in sRGB, from the platform option or the library's default palette. */
bool glaypaint__system_color(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, const char * name, bool dark, double rgba[4]);

/**
 * @brief The color `v` gives as the value of `property` of the element `element`, with forced colors mode applied: where the element's
 * colors are forced (Color Adjust 1) and the property is one the draft forces, the forced system color, else what
 * glaypaint__read_color() gives.
 */
GLAYPAINT_ColorKind glaypaint__read_forced(const GLAYPAINT_Painter * painter, GLAY_Node element, const GMARK_CSS_Computed_Style * style,
    GMARK_CSS_Property_Id property, const GMARK_CSS_Value * v, double rgba[4]);

/**
 * @brief A computed length as device pixels: the value times `zoom` (the style's used one, scale.h), a percentage of
 *   `basis` (in the same unit, device pixels) first. False for what is not a length.
 */
bool glaypaint__read_length(const GMARK_CSS_Value * v, double zoom, double basis, double * out);

/** Round to the nearest integer, a half going up (the pinned browsers' rule for a box edge, PROBES.md section 2). */
double glaypaint__snap(double v);

/**
 * @p v truncated toward zero as an int64, in exact steps of 32-bit integers: on 32-bit x86 the plain conversion goes through the x87
 * unit whatever -mfpmath says (check-no-x87). A magnitude of 9e18 or more, and NaN, saturate at 9e18.
 */
static inline int64_t glaypaint__i64(double v) {
  double a = v < 0 ? -v : v;
  if (!(a < 9.0e18)) {
    a = 9.0e18;
  }
  const int32_t high = (int32_t)(a / 4294967296.0);
  const double rest = a - (double)high * 4294967296.0;   /* exact, and under 2^32 */
  const uint32_t low = rest < 2147483648.0 ? (uint32_t)(int32_t)rest : (uint32_t)(int32_t)(rest - 2147483648.0) + 0x80000000u;
  const int64_t t = (int64_t)(((uint64_t)(uint32_t)high << 32) | low);
  return v < 0 ? -t : t;
}

/** The pages of a printed document: see pages.c. */
typedef struct GLAYPAINT_Pages GLAYPAINT_Pages;
void glaypaint__pages_free(GLAYPAINT_Pages * pages);
/** Whether `result` is the layout of no page, or of the only page with a part of the document's flow. */
bool glaypaint__page_alone(const GLAY_LayoutResult * result);
/** Which of the pages `result` is; SIZE_MAX for none of them. NULL is no pages. */
size_t glaypaint__pages_find(const GLAYPAINT_Pages * pages, const GLAY_LayoutResult * result);
/** The index of the divided boxes over all pages. */
const GLAY_FragmentIndex * glaypaint__pages_index(const GLAYPAINT_Pages * pages);
/** Whether the pages are recorded and given one at a time, and then the index of the divided boxes over all of them, made anew from the
 * record and the pages given; the caller's. */
bool glaypaint__pages_recorded(const GLAYPAINT_Pages * pages);
/** Whether `result` is the layout of a page. */
bool glaypaint__is_page(const GLAY_LayoutResult * result);
/** Of recorded pages, one that page `page` needs and was not given; SIZE_MAX for none. */
size_t glaypaint__pages_missing(const GLAYPAINT_Pages * pages, size_t page);
GLAY_Result glaypaint__pages_index_make(const GLAYPAINT_Pages * pages, GLAY_FragmentIndex ** out, GLAY_Error * error);
/** The paint list of one of the pages, with what others move onto it. */
GLAY_Result glaypaint__pages_list(const GLAYPAINT_Pages * pages, size_t page, const GLAY_Context * context, GLAY_PaintList ** out, GLAY_Error * error);
/** For a box, by its glaypaint__piece_key(), with a piece on `page`: how many pieces come before its first one there and how many are on all, and their inline extents; `ends`, or NULL: the fragments of its first piece
    and of its last. Otherwise nothing is set. */
void glaypaint__pages_pieces(const GLAYPAINT_Pages * pages, size_t page, const void * of, GLAY_Pseudo pseudo, size_t * seen, size_t * count,
    double * before, double * total, const GLAY_Fragment * ends[2]);
/** What tells the pieces of one box from those of another, with `*pseudo`: see lower.c. */
const void * glaypaint__piece_key(const GLAYPAINT_Painter * painter, const GLAY_Box * box, GLAY_Pseudo * pseudo);
/** The inline extent of the piece of a box that `it` is, in device pixels, snapped by its edges like the border box. `forward` may be NULL:
    whether the line runs to the right or down. */
double glaypaint__piece_extent(const GLAY_PaintItem * it, const GMARK_CSS_Computed_Style * style, bool * forward);

/** The lowering: see lower.c. */
GLAYPAINT_Result glaypaint__lower(GLAYPAINT_Painter * painter, GLAY_Context * context, const GLAY_LayoutResult * result,
    const GLAY_Environment * environment, GSHSCENE_Store * store, GSHSCENE_List * list, GLAYPAINT_Report * report, GLAYPAINT_Error * error);

#endif // GHOTI_IO_GLAYPAINT_INTERNAL_H
