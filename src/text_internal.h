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
 * What the files of the text lowering share: its state, the properties it reads, and the two drawing primitives (a run of
 * glyphs, a filled path) every part of text is made of. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_TEXT_INTERNAL_H
#define GHOTI_IO_GLAYPAINT_TEXT_INTERNAL_H

#include <ghoti.io/layout-paint/macros.h>

#include "text.h"

#include <ghoti.io/font/face.h>
#include <ghoti.io/font/scene.h>
#include <ghoti.io/layout/paint_text.h>
#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/shape-geometry/map.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/shape-geometry/path.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** x' = a x + c y + e, y' = b x + d y + f (the same convention as the walker's maps). */
typedef struct TAff {
  double a, b, c, d, e, f;
} TAff;

/** The properties text reads, found once per paint. */
typedef struct TextProps {
  GMARK_CSS_Property_Id fill_color, font_weight, font_style, font_size, font_synthesis_weight, font_synthesis_style;
  GMARK_CSS_Property_Id decoration_line, decoration_style, decoration_color, decoration_thickness, underline_offset,
      underline_position, decoration_skip_ink, decoration_skip_spaces, decoration_skip_box, decoration_skip_self,
      decoration_inset;
  GMARK_CSS_Property_Id direction, padding[4], border_width[4], border_style[4]; ///< Top, right, bottom, left.
  GMARK_CSS_Property_Id emphasis_style, emphasis_color, emphasis_position, emphasis_skip;
  GMARK_CSS_Property_Id text_overflow, white_space_collapse, font_palette, text_rendering, writing_mode, display, break_decoration, position;
  GMARK_CSS_Property_Id text_color, fill_color_std, fill_image, fill_opacity, fill_origin, fill_position, fill_size, fill_repeat, fill_break;
  GMARK_CSS_Property_Id stroke_color, stroke_image, stroke_opacity, stroke_origin, stroke_position, stroke_size, stroke_repeat, stroke_break;
  GMARK_CSS_Property_Id stroke_width, stroke_align, stroke_linecap, stroke_linejoin, stroke_miterlimit, stroke_dasharray, stroke_dashoffset,
      stroke_dash_corner, stroke_dash_justify, paint_order, text_stroke_width, text_stroke_color;
} TextProps;

/** A face the paint has made a scene resource of: its scene font, and the resource at its variation. */
typedef struct TextFace {
  const GFNT_Face * face;
  const GFNT_Variation * variation;
  GFNT_SceneFont * font;
  const GSHSCENE_Resource * resource;
} TextFace;

/** How many runs of one box a line's items have used (an item is the box's `n`th run with glyphs). */
typedef struct TextTaken {
  const void * fragment;
  const void * box;
  size_t copy; ///< GLAY_PaintItem::copy: a line of a repeated table header is drawn in each of its places.
  size_t count;
} TextTaken;

/** What one glyph stands for. */
typedef struct TextPiece {
  const char * bytes; ///< Its cluster's characters; NULL: not known. "" with `length` 0: none.
  size_t offset;      ///< The cluster's offset, which orders the clusters of one run.
  uint32_t length;
  bool owner;         ///< The first glyph of its cluster: the one the characters come with.
} TextPiece;

/** A fill of glyphs that waits (GLAYPAINT_Text::waiting); none when `count` is 0. */
typedef struct TextWaiting {
  GSHSCENE_Glyph * glyphs;
  TextPiece * pieces; ///< One per glyph.
  size_t count, cap;
  const GSHSCENE_Resource * face; ///< Held by the text's faces.
  double size;
  uint32_t hint;
  TAff map;
  double rgba[4];
  size_t node;
  const void * line;
  double embolden; ///< The width of a synthetic bold's stroke over the fill, or 0.
} TextWaiting;

struct GLAYPAINT_Text {
  GLAYPAINT_TextHost h;
  TextProps p;
  TextFace * faces;
  size_t face_count, face_cap;
  TextTaken * taken;
  size_t taken_cap, taken_count;
  size_t copy, walk_copy; ///< GLAY_PaintItem::copy of the item being drawn; the walk's, kept as `walk_taken` is.
  /** A text shadow is being drawn: the run's shapes (and its decorations') are in this color, moved by this offset in the run's own space (device px). */
  bool shadow_on;
  double shadow_rgba[4];
  double shadow_dx, shadow_dy;
  /**
   * With `shadow_on`, device pixels: the shapes are grown by `shadow_spread` from every point of their outline (an outer shadow's
   * spread), or shrunk by `shadow_erode` (the hole of an inner shadow's), which is done in two passes, the second (`shadow_ring`)
   * drawing only the ring along the outline that the first leaves to be taken away.
   */
  double shadow_spread, shadow_erode;
  bool shadow_ring;
  /**
   * The text is the mask of `background-clip: text` (CSS Backgrounds 4): only the geometry of the text of `mask_root` and its in-flow and
   * floated descendants is wanted, so every shape is drawn opaque black, shadows are left out, and the items made on the way are
   * counted apart from the ones the walk makes (`taken` is the walk's, kept here meanwhile).
   */
  bool mask_on;
  const GLAY_Box * mask_root;
  TextTaken * walk_taken;
  size_t walk_taken_cap, walk_taken_count;
  /**
   * The text of a box is being measured for a `fill-box` or `stroke-box` area: nothing is drawn, and what each run covers is added to
   * `measured` (x0, y0, x1, y1, the device px of `measured_node`). `measure_line` keeps one line's (`clone`).
   */
  bool measure_on, measure_stroke;
  const GLAY_TextAnnotationRun * annotation; ///< While a run of a ruby annotation's text is drawn, that one: the runs beside it are the annotation's and not the line's.
  size_t annotation_index; ///< And which of the line's annotations it is in.
  double measured[4];
  double measure_shift[2]; ///< What is added to each line's before it is joined.
  size_t measured_node; ///< The chain of the box being measured, in whose coordinates `measured` is.
  const void * measure_line;
  /** The box of the line's item being drawn: what a mark of the line takes its areas from. */
  const GLAY_Box * line_box;
  const void * line_fragment;
  /**
   * A run's fill that waits for the next run of its line: two runs side by side of one face, size and color are filled as one shape, so
   * that letters that join across them (an Arabic word of two spans) have no seam where their edges overlap. `join_on` while a run is drawn
   * that may wait; glaypaint__text_settle() draws what waits, before anything else is drawn.
   */
  bool join_on;
  TextWaiting waiting;
  /** The text a run that is not one of the line's own (a hyphen, a mark, an ellipsis) is drawn from; NULL: not known. */
  const char * mark_text;
  size_t mark_length;
  bool mark_silent; ///< What is drawn stands for no characters (emphasis marks).
  /* The marks that stand after the run being drawn and are not yet drawn (glaypaint__marks_line()): NULL for none. */
  const GLAY_PaintItem * after_item;
  const GLAY_LineText * after_line;
  double after_x, after_y;
  size_t after_run;
};

/** What a run of glyphs is drawn from (a line's run, a mark, an annotation's run). */
typedef struct TextGlyphs {
  const GFNT_Face * face;
  const GFNT_Variation * variation;
  const GLAYINLINE_PlacedGlyph * glyphs;
  size_t count;
  /** The bytes the glyphs' clusters are offsets of, those from `chars_base` to `chars_base + chars_length`; NULL: not known. */
  const char * chars;
  size_t chars_base, chars_length;
  bool silent;                ///< The glyphs stand for no characters.
  size_t chars_total;         ///< How much of `chars` is the whole text's, past the run's own; 0: `chars_length`.
  bool hyphen;                ///< The hyphen of a word broken over two lines, which stands for one soft hyphen (U+00AD).
  const bool * skip;          ///< Per glyph, true to leave out (a cluster `text-overflow` hides); NULL for none.
  double size;                ///< The face's size in layout px.
  double small_caps_scale;    ///< As GLAYINLINE_LineRun::small_caps_scale.
  double position_scale;      ///< As GLAYINLINE_LineRun::position_scale.
  double combine_scale;       ///< As GLAYINLINE_LineRun::combine_scale.
  unsigned quarter_turns;     ///< As GLAY_TextRun::quarter_turns.
  bool snap_baseline;         ///< Round the baseline to a device pixel (a row of horizontal text).
  double x, y;                ///< Added to a glyph's coordinates to bring them to the page, in layout px (CSS px at zoom 1).
  size_t node;                ///< The chain node it is drawn through.
  const GMARK_CSS_Computed_Style * style; ///< The style the run's text has, which gives `font-palette`; NULL: the font's default palette.
  const GMARK_CSS_Computed_Style * paint_style; ///< The style whose fill and stroke the run takes; NULL: one solid color.
  const GLAY_Box * box;       ///< The box whose areas `fill-origin` and `stroke-origin` are found from; NULL: none.
  const void * line;          ///< The line's fragment.
  uint32_t hint;              ///< A GSHSCENE_Hint_Mode: what both pinned browsers do is the automatic light hinter; geometricPrecision turns it off.
} TextGlyphs;

/** How a run is emboldened and slanted when its face lacks the weight or the style asked for. */
typedef struct TextSynth {
  bool bold;
  bool oblique;
  double tan_angle;           ///< Tangent of the skew angle.
} TextSynth;

/** The palette a color glyph is drawn in: straight sRGB entries, as `CPAL` has them (and `override-colors` changes them). */
typedef struct TextPalette {
  size_t count;
  double (*rgba)[4];
} TextPalette;

/** The palette `style`'s `font-palette` chooses of `face` (colorglyph.c); free it with glaypaint__text_palette_free(). A face with no `CPAL` has none: `count` 0. */
GLAYPAINT_Result glaypaint__text_palette(GLAYPAINT_Text * t, const GFNT_Face * face, const GMARK_CSS_Computed_Style * style, TextPalette * out);
void glaypaint__text_palette_free(GLAYPAINT_Text * t, TextPalette * p);

/** Whether the face has strikes of color pictures (`CBDT`, `sbix`). */
bool glaypaint__text_bitmap_face(const GFNT_Face * face);

/**
 * Draw one glyph's document of the `SVG ` table, `size` device px to the em. `map` takes the space of a square of three ems whose
 * point one em in and two down is the glyph origin. `*drawn` is false for a glyph the table does not describe.
 */
GLAYPAINT_Result glaypaint__text_svg_glyph(GLAYPAINT_Text * t, const TextFace * face, const GMARK_CSS_Computed_Style * style, uint32_t glyph,
    double size, size_t node, const GSHGEOM_Map * map, const TextPalette * pal, const double rgba[4], const double * tint, bool * drawn);

/**
 * Draw one glyph's picture from a color strike, `size` device px to the em, under `map`, as glaypaint__text_color_glyph() does a `COLR` glyph.
 * `*drawn` is false for a glyph no strike pictures, and `*outline` true where the font asks for its outline over the picture (`sbix`).
 */
GLAYPAINT_Result glaypaint__text_bitmap_glyph(GLAYPAINT_Text * t, const TextFace * face, uint32_t glyph, double size, size_t node,
    const GSHGEOM_Map * map, const double * tint, bool * drawn, bool * outline);

/**
 * Draw one glyph of a face with a `COLR` description, `size` device px to the em, under `map` (the map of the glyph's origin to the page's
 * pixels), in `pal` with `fg` (straight sRGB) as the text color. `*drawn` is false for a glyph with no color description: the caller draws it
 * as an outline. `tint` (NULL for none) draws the glyph's silhouette in that color and alpha, which is what a text shadow and the mask of `background-clip: text` are.
 */
GLAYPAINT_Result glaypaint__text_color_glyph(GLAYPAINT_Text * t, const TextFace * face, uint32_t hint, uint32_t glyph, double size,
    size_t node, const GSHGEOM_Map * map, const TextPalette * pal, const double fg[4], const double * tint, bool * drawn);

/** A path made by the text lowering: filled and destroyed by glaypaint__text_fill_path(). */
GLAYPAINT_Result glaypaint__text_path_new(GLAYPAINT_Text * t, GSHGEOM_Path ** out);

/** Begin a group in the list, whose content is composited as one with `opacity` and the operator. The clip state is what it is: a caller that
 * has drawn nothing for its node activates it first. */
GLAYPAINT_Result glaypaint__text_group_begin(GLAYPAINT_Text * t, double opacity, uint32_t composite);
/** End it: `r`, or the end's own failure where that is no failure. */
GLAYPAINT_Result glaypaint__text_group_end(GLAYPAINT_Text * t, GLAYPAINT_Result r);

/**
 * @brief Fill `path` (which is destroyed) in a straight color, through the chain node's map, in the clip state of the node.
 *
 * @param offset_x Added to the path's x, in device px, before the chain (the path is built about its own origin).
 */
GLAYPAINT_Result glaypaint__text_fill_path(GLAYPAINT_Text * t, size_t node, GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule,
    const double rgba[4], double offset_x, double offset_y);

/** Draw glyphs as one or more runs filled in `rgba` (alpha applies), emboldened and slanted as `synth` says. */
GLAYPAINT_Result glaypaint__text_draw_glyphs(GLAYPAINT_Text * t, const TextGlyphs * g, const TextSynth * synth, const double rgba[4]);

/** The scale a placed glyph is drawn at: its run's synthetic small capitals, sub- and superscripts, and a composition's. */
double glaypaint__text_glyph_scale(const TextGlyphs * g, const GLAYINLINE_PlacedGlyph * p);

/** Stroke `path` (which is destroyed) with a butt-capped line of `width` device px in a straight color, through the chain node's map, within the device rectangle
    `clip` (x0, y0, x1, y1) when it is not NULL. */
GLAYPAINT_Result glaypaint__text_stroke_path(GLAYPAINT_Text * t, size_t node, GSHGEOM_Path * path, double width, const double rgba[4],
    const double clip[4]);

/** The extent across a column (page x, device px) that a vertical or turned run's content area covers: its ascent and descent about its baseline. */
void glaypaint__column_extent(const GLAY_TextRun * run, const TextGlyphs * g, double * x0, double * x1);

/**
 * @brief The decorations of a run (CSS Text Decoration 4, 5.1): its underlines and overlines before the text, its line-throughs
 * after it, each of the decorating boxes outermost first.
 *
 * @param through false for the underlines and overlines, true for the line-throughs.
 */
GLAYPAINT_Result glaypaint__decor_draw(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g, bool through);

/**
 * @brief What a line holds that no paint item of its own stands for, drawn once per line (marks.c): the hyphen, the truncation mark
 * and the block ellipsis, the `text-overflow` marks, the leaders' copies.
 *
 * @param item The line's text item that comes first; `item->fragment` is the line.
 * @param line The line's text (glay_fragment_line_text()).
 * @param tx Added to a glyph's coordinates in the paragraph to bring them to the page, in layout px, ignoring `position: relative`.
 */
/** An initial letter's glyphs (its own paragraph's line), drawn from the top left of its box at (`x`, `y`). */
/**
 * glaypaint__decor_draw() with the decoration properties read from `over` (a highlight pseudo-element's style) in place of the decorating
 * box's, which still gives the face and the places, and every line drawn in `recolor` where it is not NULL.
 */
GLAYPAINT_Result glaypaint__decor_draw_ex(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g, bool through,
    const GMARK_CSS_Computed_Style * over, const double * recolor);

/**
 * How far from the glyphs of `run`, in device px, its decorations may be drawn, at the most: what a clip that is to cut them along the line
 * only leaves on either side of it. `over` as in glaypaint__decor_draw_ex().
 */
double glaypaint__decor_reach(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const GMARK_CSS_Computed_Style * over);

/** The shadows of `style`'s `text-shadow` over the glyphs of `g` (and, with `decorations`, over the run's decorations), as the run's own are drawn. */
GLAYPAINT_Result glaypaint__text_shadows(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const GMARK_CSS_Computed_Style * style,
    const TextGlyphs * g, const TextSynth * synth, bool decorations, bool inset);

/** Clip the list to `count` rectangles (x0, y0, x1, y1 each, in device pixels before the chain of `node`), until glaypaint__text_clip_pop(). */
GLAYPAINT_Result glaypaint__text_clip_push(GLAYPAINT_Text * t, size_t node, const double * rects, size_t count);
GLAYPAINT_Result glaypaint__text_clip_pop(GLAYPAINT_Text * t);

/** One run's highlights: see highlight.c. NULL plan: nothing covers the run. */
typedef struct HlPlan HlPlan;
GLAYPAINT_Result glaypaint__hl_plan(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const double base[4], HlPlan ** out);
GLAYPAINT_Result glaypaint__hl_draw(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g,
    const TextSynth * synth, const double base[4], HlPlan * plan);
/** The backplate of forced colors mode under the run, where the painter's option asks for it and the style is adjusted. */
GLAYPAINT_Result glaypaint__text_backplate(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g,
    const GMARK_CSS_Computed_Style * style);
void glaypaint__hl_free(GLAYPAINT_Text * t, HlPlan * plan);

GLAYPAINT_Result glaypaint__text_letter(GLAYPAINT_Text * t, const GLAY_PaintItem * item);
GLAYPAINT_Result glaypaint__marks_letter(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, const GLAYINLINE_LineRun * run, double x, double y,
    size_t node);
/** The glyphs of run `index` of `line` that `text-overflow` hides, one flag for each of its `count`; NULL in `*skip` for none, else the
    caller frees it with the painter's allocator. */
GLAYPAINT_Result glaypaint__text_skip(GLAYPAINT_Text * t, const GLAY_Fragment * line, size_t index, size_t count, bool ** skip);
GLAYPAINT_Result glaypaint__marks_line(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_LineText * line, double tx, double ty, size_t after);

/**
 * @brief The emphasis marks of the text `run` stands for, drawn between it and its line-throughs (CSS Text Decoration 4, "Painting
 * Order of Text Decorations"), or as shadows while one is being drawn; they cast none of their own.
 */
GLAYPAINT_Result glaypaint__marks_emphasis(GLAYPAINT_Text * t, const GLAY_PaintItem * item, const GLAY_TextRun * run, const TextGlyphs * g);

/** The synthesis (bold, slant) a style asks of a face. */
void glaypaint__text_synthesis(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, const GFNT_Face * face, TextSynth * out);

/** The hinting mode the text of `box` asks of the scene. */
uint32_t glaypaint__text_hint(GLAYPAINT_Text * t, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style);

/** The fill color of a style's text; `*ok` false with an OK result where a refusal was reported instead. */
GLAYPAINT_Result glaypaint__text_fill(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, double rgba[4], bool * ok);

/** The face resource of a face at a variation, made on first use. */
GLAYPAINT_Result glaypaint__text_face(GLAYPAINT_Text * t, const GFNT_Face * face, const GFNT_Variation * variation, TextFace ** out);

/** Whether the style's `visibility` leaves its text visible. */
bool glaypaint__text_visible(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style);

/** The keyword a value is (ASCII case-insensitive), through a list of one: glaypaint__is_keyword. */
GMARK_CSS_Property_Id glaypaint__text_prop(GLAYPAINT_Text * t, const char * name);

/** The value of `property` in `style` (never NULL for a property of the registry). */
const GMARK_CSS_Value * glaypaint__text_value(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property);

#endif // GHOTI_IO_GLAYPAINT_TEXT_INTERNAL_H
