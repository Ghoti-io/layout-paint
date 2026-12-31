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
 * @file painter.h
 *
 * The painter: one object, made with an options record and used for many frames. It lowers a layout's paint list into
 * a closed ghoti.io shape-scene list in a store the caller owns, and reports what it refused. It opens no window and
 * links no sink.
 *
 * What is lowered: backgrounds, borders, border images, outlines and shadows; replaced images; clips, masks, scroll
 * offsets and transforms in two and three dimensions; opacity, blending and filters; text with its decorations, emphasis
 * marks, shadows and highlights; and the borders of tables, gap decorations and formulas, in the order the paint list
 * gives. A property or feature that is not drawn yet is reported as a refusal, by its ledger name and the planned step
 * that draws it (an identifier of the library's own).
 *
 * A sink draws the groups of a list inside its target alone, and a `filter` can bring into the page what lies past its edge: the shadow of a box, or
 * a blur. To have that drawn, ask gshscene_filter_reach() of the list with the page as its extent, draw over the page joined with the rectangle it
 * gives (the target's map moved by the origin of that), within a bound of your own, and keep the page.
 */

#ifndef GHOTI_IO_GLAYPAINT_PAINTER_H
#define GHOTI_IO_GLAYPAINT_PAINTER_H

#include <ghoti.io/layout-paint/allocator.h>
#include <ghoti.io/layout-paint/core.h>
#include <ghoti.io/layout-paint/limits.h>
#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/layout-paint/report.h>

#include <ghoti.io/image/raster.h>
#include <ghoti.io/layout/layout.h>
#include <ghoti.io/markup/css/css_color.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_registry.h>
#include <ghoti.io/markup/tree.h>
#include <ghoti.io/shape-scene/shape-scene.h>
#include <ghoti.io/vector/fonts.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Why a call failed: the result, the field or feature at fault, and a sentence. */
typedef struct GLAYPAINT_Error {
  GLAYPAINT_Result result; ///< The result the call returned.
  const char * field;      ///< The option, limit or property named, static; or NULL.
  char message[160];       ///< A sentence, NUL-terminated.
} GLAYPAINT_Error;

/**
 * @brief What `image-animation` asks of an animated picture (CSS Image Animation 1), told to the caller with each request for one.
 *
 * The caller owns the animation's clock and its frames: the painter draws the picture it is handed, and says which of these the
 * element it is drawn for has computed, so that the caller hands over the right frame. ::GLAYPAINT_ANIMATION_STOPPED is the picture
 * as a static image: the cover frame when the image has one, else its initial state. ::GLAYPAINT_ANIMATION_PAUSED is the frame
 * shown when the value began to apply, and ::GLAYPAINT_ANIMATION_NORMAL and ::GLAYPAINT_ANIMATION_RUNNING the frame of the
 * running animation at the time of the painting (they differ only in how the timelines of several images are grouped). A picture
 * that is not animated is the same in all four.
 */
typedef enum GLAYPAINT_Animation {
  GLAYPAINT_ANIMATION_NORMAL = 0, ///< `normal`, the initial value.
  GLAYPAINT_ANIMATION_PAUSED,
  GLAYPAINT_ANIMATION_STOPPED,
  GLAYPAINT_ANIMATION_RUNNING
} GLAYPAINT_Animation;

/**
 * @brief What the caller says of one image it has decoded: a CSS `<image>` that is a `url()`, or a replaced element's content.
 *
 * `raster` is the decoded picture as the caller holds it: gray, RGB or RGBA, 8, 12 or 16 bits or float, straight or
 * premultiplied, of any stride; the painter copies it into the scene store and keeps no pointer to it past the call. The
 * painter never decodes and never guesses a color: `space` says what the samples mean, and the zero value leaves that to the
 * raster's own color description (none is sRGB; an ICC profile or other tag is converted to the target's space). A conversion
 * the image library cannot make is refused by name (`image-color`, 5.7.1). The natural size of the image is not asked here:
 * layout has measured it already, through the callback that was given to it, and the painter reads it back from the box
 * (`GLAY_Replaced`).
 */
typedef struct GLAYPAINT_ContentImage {
  size_t size;                 ///< sizeof of this struct as the caller compiled it. Required.
  const GIMG_Raster * raster;  ///< The decoded picture; valid until the content callback is called again or the painting ends.
  GSHSCENE_Color_Space space;  ///< What the samples mean; zero: the target's.
  /**
   * The image's own orientation datum (EXIF orientation 1 to 8; 0 or 1: none). `image-orientation: from-image` applies
   * it, `none` does not; the raster's samples are as stored, unrotated.
   */
  int orientation;
  /** The image's own resolution in image pixels per CSS px, or 0 for none (`image-resolution: from-image` uses it). */
  double resolution;
  /** A change to the picture is a change to this number (a frame of an animation, a reloaded file): equal keys are equal pictures. */
  uint64_t key;
  /**
   * An input, unlike the fields above: the painter sets it before the call to the `image` and `replaced` callbacks to the element's
   * computed `image-animation` (a ::GLAYPAINT_Animation), and the caller answers with the frame that asks for. Added after the first
   * version, as the fields of the options are: it is zero, `normal`, for a caller that does not read it.
   */
  int animation;
  /**
   * An SVG image: the document's bytes (XML, or gzip), instead of `raster`, valid until the content callback is called again or the
   * painting ends. The painter loads it with the size it is drawn at as its viewport, lowers it and keeps a copy of nothing past
   * the painting. It loads no resource outside the bytes, as an image does in a browser. Added after the first version: a caller
   * that does not set it (it is zero) has a raster picture.
   */
  const void * svg;
  size_t svg_length; ///< The bytes of `svg`.
  /** The SVG image's natural dimensions in CSS px (CSS Images 3, 4.2; `svg`), each 0 for none; `natural_ratio` is width over height. */
  double natural_width, natural_height, natural_ratio;
  /**
   * The fragment of the URL the SVG image was fetched by, without its `#` and NUL-terminated (a `view`, an `svgView(...)` or a
   * `:target`, GVEC_Load_Options::fragment); NULL for none. For an image a style's `url()` names, the painter takes it from the
   * URL when this is NULL. Valid as `svg` is.
   */
  const char * svg_fragment;
} GLAYPAINT_ContentImage;

/** @brief The `base-palette` of a `@font-palette-values` rule (CSS Fonts 4, 9.2). */
typedef enum GLAYPAINT_PaletteBase {
  GLAYPAINT_PALETTE_BASE_NORMAL = 0, ///< Not written: the palette `font-palette: normal` uses.
  GLAYPAINT_PALETTE_BASE_LIGHT = 1,  ///< `light`: the first palette the font marks as usable on a light background, else as `normal`.
  GLAYPAINT_PALETTE_BASE_DARK = 2,   ///< `dark`: likewise on a dark background.
  GLAYPAINT_PALETTE_BASE_INDEX = 3   ///< An integer: that palette of the font (one the font does not have makes the rule's base `normal`).
} GLAYPAINT_PaletteBase;

/** @brief One `override-colors` pair: palette entry `index` becomes `rgba`. */
typedef struct GLAYPAINT_PaletteOverride {
  uint32_t index;   ///< The zero-based entry. One past the palette's last is ignored.
  double rgba[4];   ///< The color, straight sRGB components in `[0, 1]`, when `srgb` is true.
  /**
   * False when the color is not one `rgba` holds (`oklch()`, `color(display-p3 ...)`): the painter then converts `color`, mapped
   * into the target's gamut, and refuses the palette (`override-colors`, owned by 5.7.1) where `color` is NULL or has no numbers.
   */
  bool srgb;
  const GMARK_CSS_Color * color; ///< The color as parsed, when `srgb` is false; the caller's until the callback's answer is used.
} GLAYPAINT_PaletteOverride;

/** @brief What a `@font-palette-values` rule says, as the caller resolved it. The arrays belong to the caller until the call returns. */
typedef struct GLAYPAINT_PaletteValues {
  int base;                                  ///< A ::GLAYPAINT_PaletteBase.
  uint32_t base_index;                       ///< With ::GLAYPAINT_PALETTE_BASE_INDEX.
  const GLAYPAINT_PaletteOverride * overrides; ///< In the rule's order: where an index repeats, the last is used.
  size_t override_count;
} GLAYPAINT_PaletteValues;

/**
 * @brief The layout of the document a nested browsing context (an `iframe`) shows, which the caller made (and lays out again when the
 * frame's size changes), painted as a picture of its own in the frame's content box.
 */
typedef struct GLAYPAINT_Frame {
  size_t size;                        ///< sizeof of this struct as the painter compiled it.
  GLAY_Context * context;             ///< The context of the frame's document.
  const GLAY_LayoutResult * result;   ///< Its layout at the frame's viewport (the content box, in CSS px).
  const GLAY_Environment * environment; ///< The environment it was laid out in; its viewport is the frame's.
  const GLAY_StyledTree * tree;       ///< The tree of the context.
  /**
   * An SVG document, instead of the four above: its bytes (XML, or gzip), valid until the callback is called again or the painting ends. The
   * painter loads it at the frame's viewport, where in an `iframe` it has its own size and in an `object` or an `embed` it fills it, with what is past the content box clipped, and draws it as it
   * does an SVG image otherwise; but it is a document, so the resources it names are asked of `resource`. Added after the first version.
   */
  const void * svg;
  size_t svg_length;         ///< The bytes of `svg`.
  const char * svg_fragment; ///< The fragment of the document's URL without its `#`, NUL-terminated, or NULL; valid as `svg` is.
  /**
   * Whether the document is of the origin of the one whose element shows it, and not restricted (sandboxed without
   * `allow-same-origin`, or a plugin's). False, as the painter passes it, is the safe answer: an SVG reference filter (a `filter` element named
   * by `url()`, on an ancestor, on the element, behind it through `backdrop-filter`, or in SVG) is then not applied to the document's
   * pixels, though it is to what is painted around them (Filter Effects 1, "Clickjacking Attacks"). CSS filter functions still are. Set it
   * true only where the embedding document may read the framed one.
   */
  bool same_origin;
  /**
   * Set by the painter before the call: the embedding element's used color scheme is dark. It is the framed document's preferred color
   * scheme, in place of the user's (CSS Color Adjust 1, "color-scheme"): style the document with it.
   */
  bool dark;
} GLAYPAINT_Frame;

/**
 * @brief The content table: what the caller gives the painter to draw where layout only measured (CSS Images 3; the HTML
 *   Standard's rendering of replaced elements).
 *
 * A callback that has no answer sets `*found` false: the painter notes it (a diagnostic of kind MISSING) and draws an empty
 * box in a replaced element's place, and nothing for a CSS `<image>`, as CSS Images 3, 2.2 has an invalid image paint nothing.
 */
typedef struct GLAYPAINT_Content {
  size_t size; ///< sizeof of this struct as the caller compiled it.
  void * user; ///< Passed to each callback.
  /**
   * The picture a replaced element shows. `element` is the styled-tree node of the box (the one layout's `replaced`
   * callback was asked about); `pseudo` is the pseudo-element the box is for (a GLAY_Pseudo), 0 for the element.
   * Returns ::GLAYPAINT_OK, or a failure that ends the painting.
   */
  GLAYPAINT_Result (*replaced)(void * user, GLAY_Node element, int pseudo, GLAYPAINT_ContentImage * out, bool * found);
  /**
   * The picture a CSS `url()` names, as written in the computed value (`url` is NUL-terminated and `length` its length).
   * The same URL asked twice is the same picture unless `key` changes.
   */
  GLAYPAINT_Result (*image)(void * user, const char * url, size_t length, GLAYPAINT_ContentImage * out, bool * found);
  /**
   * The `@font-palette-values` rule of the dashed name `name` (`length` bytes, not NUL-terminated, as the computed `font-palette`
   * holds it) for the family `face` belongs to, the way the caller's font table knows it (CSS Fonts 4, 9: the rule is the one whose
   * `font-family` names that family, the last in the highest layer). `context` is the tree scope of the declaration that gave
   * `font-palette` (`gmark_css_computed_declaration_context()`). Fills `out` and sets `*found` true, or leaves `*found` false for
   * no such rule: the name then behaves as `normal`. Added after the first version, as the fields above are: NULL, or a `size`
   * that stops short of it, is no rule anywhere.
   */
  GLAYPAINT_Result (*palette_values)(void * user, const GFNT_Face * face, const char * name, size_t length, uint32_t context,
      GLAYPAINT_PaletteValues * out, bool * found);
  /**
   * The element of the document whose id is `id` (`length` bytes, not NUL-terminated): the first in tree order, as `url(#id)` names
   * it, or NULL. It is what `filter`, `backdrop-filter`, `clip-path` and `mask-image` of a `url()` fragment are read from: an
   * element inside an inline `svg` element, which the tree must keep unchanged until the painting ends. Added after the first
   * version, as the fields above are: NULL, or a `size` that stops short of it, names no element.
   */
  const GMARK_Tree_Node * (*element)(void * user, const char * id, size_t length);
  /** The markup node of a styled-tree node, or NULL: what an inline `svg` element is drawn from. Added after the first version, as are the fields below. */
  const GMARK_Tree_Node * (*element_node)(void * user, GLAY_Node node);
  /**
   * The fonts the text of SVG is drawn with; NULL: SVG text is refused. They outlive the painting. The text of an inline `svg` is set in
   * the fonts of the page first, those of the layout's ::GLAY_Fonts table, so a family an `@font-face` rule of the page describes needs nothing here:
   * the painter asks the layout (glay_context_font_for()), and these are for the characters it has no face for. An SVG image is a document of its own,
   * which the rules of the page do not reach: its text is set in these, and in what its own `@font-face` rules load.
   */
  const GVEC_Fonts * svg_fonts;
  /**
   * The content of a `foreignObject`: the options of a layout context whose styled tree is rooted at `element`, the `foreignObject`
   * (markup's adapter with its `root` option, over the page's styles), with the fonts and the rest the page's context has. The painter
   * makes the context, lays it out in the element's rectangle (glay_context_layout_embedded()) and paints it. The tree must stay
   * valid until the painting ends. `*found` false: the content is refused by name.
   */
  GLAYPAINT_Result (*foreign)(void * user, const GMARK_Tree_Node * element, GLAY_ContextOptions * out, bool * found);
  /**
   * The document an `iframe` element (`element`) shows in a content box of `width` by `height` CSS px, laid out by the caller at
   * `ratio` device px a CSS px: the page's ratio times the `zoom` the element is under, which its document is magnified by (CSS
   * Viewport 1), so that is the `device_pixel_ratio` of the layout's environment and of its styles'. The document's viewport is the
   * content box, in CSS px of its own.
   * `*found` false: the frame shows nothing (a diagnostic of kind MISSING).
   */
  GLAYPAINT_Result (*frame)(void * user, GLAY_Node element, double width, double height, double ratio, GLAYPAINT_Frame * out, bool * found);
  /**
   * The element with this `id` in another document: the one `url` names (`url_length` bytes, the URL as written without its
   * fragment), or NULL. A `url()` of `filter`, `backdrop-filter`, `clip-path` or `mask-image` with a fragment that does not start
   * with `#` is followed through it. The tree must stay unchanged until the painting ends. A NULL callback or result: the reference
   * names nothing.
   */
  const GMARK_Tree_Node * (*document_element)(void * user, const char * url, size_t url_length, const char * id, size_t id_length);
  /**
   * The bytes of the resource `url` names (`url_length` bytes, without its fragment), relative to the page's own address: what an
   * inline `svg` element, or an element of one that a box's effect refers to, names outside the document (an `image` or `feImage`
   * file, a mask image, another document's `clipPath`, `filter` or `use` target). `data:` URLs are read by the painter and are not
   * asked. Set `*bytes` and `*size`, which stay the caller's and unchanged until the next call or the end of the painting, and
   * `*found` true; or leave `*found` false for nothing there. A NULL callback refuses every such reference. An SVG image never
   * asks: an image loads no resource.
   */
  GLAYPAINT_Result (*resource)(void * user, const char * url, size_t url_length, const void ** bytes, size_t * size, bool * found);
  /**
   * As `image`, for a `url()` with request modifiers (`integrity()`, `cross-origin()`, `referrer-policy()`; CSS Values 5): `request` says
   * what they ask, and is the painter's. A picture whose bytes do not match `request->integrity` is not found. The same URL may be asked
   * with other modifiers, or by `image` with none, and need not be the same picture then, nor have the same `key`. Without this callback
   * such an image is refused: the painter does not load it as though nothing had been asked. Added after the first version.
   */
  GLAYPAINT_Result (*image_request)(void * user, const char * url, size_t length, const GMARK_CSS_Url_Request * request,
      GLAYPAINT_ContentImage * out, bool * found);
  /**
   * Whether the replaced element `element`, an `object` or an `embed`, shows a document, which is then asked of `frame` as an `iframe`'s
   * is, and not an image, which is asked of `replaced` (HTML, "The object element"). NULL: it shows an image. Added after the first version.
   */
  bool (*shows_document)(void * user, GLAY_Node element);
} GLAYPAINT_Content;

/**
 * @brief What the platform answers that no style sheet does (CSS Color 4, "System Colors"; CSS Color Adjust 1, "Forced Colors Mode").
 * Every member is optional. The painter reads the used color scheme, forced colors and the system colors of a computed style
 * from the markup environment the styles were computed in; this table holds what that environment cannot say.
 */
typedef struct GLAYPAINT_Platform {
  size_t size; ///< sizeof of this struct as the caller compiled it.
  void * user; ///< Passed to each callback.
  /**
   * The sRGB value of system color `name` (`length` bytes, as CSS Color 4 spells it, any case) in `scheme` (a GMARK_CSS_Color_Scheme),
   * which the painter needs for what the user agent draws on its own: the canvas of a page with no background (`Canvas`), the default
   * scrollbar and the default colors of the highlight pseudo-elements. Fill `rgba` (red, green, blue and alpha, each 0 to 1) and
   * return true; false (or NULL) is the library's default palette (the one markup's `system_color_palette` gives).
   */
  bool (*system_color)(void * user, const char * name, size_t length, int scheme, double rgba[4]);
  /**
   * The computed style of the user agent's own declarations of `element` alone, with no author style sheet, in the environment
   * the page's styles were computed in: what forced colors mode forces a color to ("the color that would result from an empty author
   * style sheet", Color Adjust 1: `LinkText` for a link, the face of a button). NULL, or a callback that sets `*out` NULL, leaves
   * the forced color of a property to the forced `color` (`CanvasText`). The style is the caller's and stays valid until the next
   * call or the end of the painting. Returns ::GLAYPAINT_OK, or a failure that ends the painting.
   */
  GLAYPAINT_Result (*ua_style)(void * user, GLAY_Node element, const GMARK_CSS_Computed_Style ** out);
  /**
   * The sRGB value of `color(<name> <components>)` in the custom space `name` (`length` bytes, the dashed ident as written):
   * `count` components, a percentage given as its fraction of 1 and `none` as 0. Fill `rgb` (each 0 to 1 within sRGB) and return
   * true. False (or NULL): the space is not known, and the color is an invalid color (CSS Color 5, "color-profile"), painted as
   * transparent black with a diagnostic. The alpha is the color's own. Added after the first version.
   */
  bool (*color_profile)(void * user, const char * name, size_t length, const double * components, size_t count, double rgb[3]);
} GLAYPAINT_Platform;

/**
 * @brief A stretch of one text node's data a highlight covers: bytes of its UTF-8 data (glay_text_utf16_to_utf8() converts a DOM
 * range's offsets). A range that names a replaced element instead of a text node selects the element (any `end > start`): it is washed
 * over its content box.
 */
typedef struct GLAYPAINT_HighlightRange {
  const void * node; ///< The text node, as the styled tree names it.
  size_t start;      ///< First byte of the node's data.
  size_t end;        ///< One past the last. A range with `end <= start` covers nothing.
} GLAYPAINT_HighlightRange;

/**
 * @brief One highlight: the ranges of one highlight pseudo-element's type (CSS Pseudo-Elements 4, "Highlight Pseudo-elements").
 * A selection or a found match in several text nodes is one set with a range in each node.
 */
typedef struct GLAYPAINT_HighlightSet {
  int kind;                 ///< A GLAY_Highlight: `::selection`, `::target-text`, `::search-text`, `::spelling-error`, `::grammar-error` or `::highlight()`.
  const char * name;        ///< With ::GLAY_HIGHLIGHT_CUSTOM, the registered name, `name_length` bytes (not NUL-terminated).
  size_t name_length;
  int priority;             ///< With ::GLAY_HIGHLIGHT_CUSTOM, the highlight's priority: higher paints over lower, and at equal priority the later set in the array.
  const GLAYPAINT_HighlightRange * ranges;
  size_t range_count;
} GLAYPAINT_HighlightSet;

/**
 * @brief The highlights of the frame, which belong to the caller and change from frame to frame: the pointer is the painter's option,
 * and what it points to is read at every painting.
 */
typedef struct GLAYPAINT_Highlights {
  size_t size; ///< sizeof of this struct as the caller compiled it.
  const GLAYPAINT_HighlightSet * sets;
  size_t set_count;
} GLAYPAINT_Highlights;

/**
 * @brief What the painter tells the toolkit about a box whose `appearance` is not `none` (CSS Basic UI 4, "appearance"): the used
 * values the toolkit's drawing depends on and the box's rectangle.
 */
typedef struct GLAYPAINT_WidgetRequest {
  size_t size;               ///< sizeof of this struct as the painter compiled it.
  GLAY_Node element;         ///< The element the box is of (the styled tree's node).
  const char * appearance;   ///< The computed `appearance` keyword (`auto`, `button`, `checkbox`, ...), `appearance_length` bytes; valid during the call.
  size_t appearance_length;
  bool accent_auto;          ///< `accent-color` is `auto`: the toolkit's own accent.
  double accent[4];          ///< Otherwise the accent color, straight sRGB, each 0 to 1.
  int color_scheme;          ///< The element's used color scheme (a GMARK_CSS_Color_Scheme).
  bool forced_colors;        ///< The element's colors are forced (Color Adjust 1): a control draws in the system colors.
  bool print_exact;          ///< `print-color-adjust` is `exact`.
  double x, y, width, height; ///< The border box in device pixels (the picture's own origin is its top left).
  double device_pixel_ratio;
  double zoom;               ///< The element's effective zoom.
} GLAYPAINT_WidgetRequest;

/**
 * @brief The toolkit's widget painter: layout-paint draws no form control itself (CSS Basic UI 4: a control's native look is the user
 * agent's). It is asked for every box whose `appearance` is not `none`, and answers with a picture or with nothing.
 */
typedef struct GLAYPAINT_Widgets {
  size_t size; ///< sizeof of this struct as the caller compiled it.
  void * user; ///< Passed to `paint`.
  /**
   * Draw the box's widget. A picture (a store resource made with gshscene_store_intern_picture()) is in device pixels with its origin
   * at the border box's top left and replaces the box's own background and border painting (its contents, outline and the rest are
   * still drawn); the painter instances it and releases it. Set `*picture` NULL for no widget (a `div`, or an element the toolkit does
   * not draw natively): the box is painted from its style as usual. Returns ::GLAYPAINT_OK, or a failure that ends the painting.
   */
  GLAYPAINT_Result (*paint)(void * user, const GLAYPAINT_WidgetRequest * request, GSHSCENE_Store * store,
      const GSHSCENE_Resource ** picture);
} GLAYPAINT_Widgets;

/** The color space of the surface the list will be rendered into: colors are mapped into its gamut. */
typedef enum GLAYPAINT_Target {
  GLAYPAINT_TARGET_SRGB = 0,   ///< sRGB (the default).
  GLAYPAINT_TARGET_DISPLAY_P3, ///< Display P3 with the sRGB transfer function.
  GLAYPAINT_TARGET_REC2020     ///< ITU-R BT.2020 with the sRGB transfer function.
} GLAYPAINT_Target;

/** @brief Which of an element's drawing a tag is asked for (GLAYPAINT_TagRequest). */
typedef enum GLAYPAINT_TagPart {
  GLAYPAINT_TAG_CONTENT = 0, ///< Its text with its decorations, shadows and marks, a picture, a formula, an initial letter.
  GLAYPAINT_TAG_DECORATION,  ///< Its backgrounds, borders, outlines and scrollbars, and the rules and borders of a table.
  GLAYPAINT_TAG_GROUP,       ///< The pushes of the group and clips that are the element's: they hold other elements' drawing too.
  GLAYPAINT_TAG_PAGE,        ///< The canvas, a page's background, borders and marks, the viewport's scrollbars.
} GLAYPAINT_TagPart;

/** @brief What GLAYPAINT_Options::tag is asked. */
typedef struct GLAYPAINT_TagRequest {
  size_t size;       ///< sizeof of this struct as the library compiled it.
  GLAY_Node element; ///< The box's element, or that of the nearest box above that has one; NULL where there is none (page marks,
                     ///< the viewport's scrollbars).
  int pseudo;        ///< A ::GLAY_Pseudo: a marker, `::before` or `::after`, or a page margin box (a running header or footer).
  int part;          ///< A ::GLAYPAINT_TagPart.
  bool repeated;     ///< The pages or fragments before show this too: a repeated table header or footer, what no break divides.
  GLAY_Node text;    ///< The text node, where what is drawn is a box of its text; NULL otherwise. It tells the runs of text of one
                     ///< element apart, as before and after a child.
} GLAYPAINT_TagRequest;

/** @brief What a painter is made with. Start from ::glaypaint_options_default. */
typedef struct GLAYPAINT_Options {
  size_t size;                           ///< sizeof of this struct as the caller compiled it; set by ::glaypaint_options_default.
  GLAYPAINT_Limits limits;               ///< Zero fields are the defaults.
  bool strict;                           ///< Fail with ::GLAYPAINT_ERR_UNSUPPORTED on the first refusal instead of reporting it.
  const GLAYPAINT_Allocator * allocator; ///< NULL: the default. Must outlive the painter.
  /**
   * The registry the layout's styles were computed with (the one given to the layout context). Required: the painter
   * reads computed values by property. It must outlive the painter.
   */
  const GMARK_CSS_Registry * registry;
  /**
   * The styled tree the layout context was made with, which names the elements: the painter asks it for the `body` of
   * an HTML document, whose background the canvas takes when the root's is transparent. NULL: no element is named, and
   * nothing propagates. It must outlive the painter.
   */
  const GLAY_StyledTree * tree;
  /**
   * What the caller decoded: the pictures of replaced elements and of CSS `url()` images (see ::GLAYPAINT_Content). NULL: none,
   * and a replaced element draws as an empty box. It must outlive the painter. Added after the first version: a caller whose
   * `size` stops short of it has none.
   */
  const GLAYPAINT_Content * content;
  /**
   * Draw an arrow button at each end of a scrollbar's track, as a desktop toolkit does: a square the thickness of the bar with a
   * small triangle in the thumb's color, and a thumb that runs between the two squares. CSS Scrollbars 1 gives no button (the
   * look of a scrollbar is the user agent's), so the default is a flat track and a thumb. Added after the first version: a
   * caller whose `size` stops short of it has none.
   */
  bool scrollbar_buttons;
  /**
   * The platform's answers (::GLAYPAINT_Platform). NULL: the library's default palette and no user agent styles. It must outlive the
   * painter. Added after the first version: a caller whose `size` stops short of it has none.
   */
  const GLAYPAINT_Platform * platform;
  /**
   * The frame's highlights (::GLAYPAINT_Highlights), read at every painting; the caller may change what it points to between two. NULL:
   * none. It must outlive the painter. Added after the first version: a caller whose `size` stops short of it has none.
   */
  const GLAYPAINT_Highlights * highlights;
  /** The toolkit's widget painter (::GLAYPAINT_Widgets). NULL: a box with a native `appearance` is painted from its style, and is noted missing. It must outlive the painter. Added after the first version. */
  const GLAYPAINT_Widgets * widgets;
  /**
   * The output is a print with the user's "background graphics" setting off: an element whose `print-color-adjust` is `economy` (the
   * initial value) has its background color and images left out (Color Adjust 1, "print-color-adjust"), and `exact` keeps them. Added
   * after the first version: false for a caller whose `size` stops short of it.
   */
  bool print_economy;
  /**
   * In forced colors mode draw the backplate under the text of an adjusted element, in the color
   * gmark_css_computed_forced_backplate() gives (Color Adjust 1: "may"). Neither pinned browser draws one, so the default is none.
   * Added after the first version.
   */
  bool forced_backplate;
  /**
   * The surface's gamut (::GLAYPAINT_Target). With one wider than sRGB every paint names its space as sRGB, its components
   * outside 0 to 1 where the color is outside sRGB, and the sink converts to the surface's space. Added after the first version.
   */
  int target_space;
  /**
   * The tags of what is drawn (ghoti.io shape-scene list.h, TG1 to TG4), or NULL for none, and then every item is as it is without
   * this: a tagged document's structure elements and artifacts, say. Each fill, stroke, clip push, group push and instance of a
   * painted list takes what this answers for the element it is drawn for; 0 leaves it untagged. An item with no tag inside a picture
   * belongs to the instance that draws the picture: an embedded frame's and an SVG image's items have none, and go with the element
   * that embeds them. Painting is the only time it is called; it may be asked many times for one element. `tag_user` is its first
   * argument. Added after the first version.
   */
  uint32_t (*tag)(void * user, const GLAYPAINT_TagRequest * request);
  void * tag_user;
  /**
   * Keep each glyph at the position layout gives it. By default a horizontal glyph's origin is put at the nearest quarter of a
   * device pixel (half up) where the text is only moved and scaled, as both pinned browsers rasterize it. A caller that hands
   * the list to a sink that keeps vectors (a PDF or an SVG writer) sets this. Added after the first version.
   */
  bool exact_glyph_positions;
} GLAYPAINT_Options;

/** @brief The default options. */
GLAYPAINT_API GLAYPAINT_Options glaypaint_options_default(void);

/** @brief A painter. ::glaypaint_painter_destroy frees it. */
typedef struct GLAYPAINT_Painter GLAYPAINT_Painter;

/**
 * @brief Make a painter.
 *
 * @param options NULL: the defaults.
 * @param out Receives the painter.
 * @param error Receives the reason on failure; NULL is accepted.
 * @return ::GLAYPAINT_OK; ::GLAYPAINT_ERR_INVALID (no `out`, a short `size`, no registry, a registry that lacks a property
 *   the painter reads, a limit above its hard maximum, named in `error->field`); ::GLAYPAINT_ERR_OOM.
 */
GLAYPAINT_API GLAYPAINT_Result glaypaint_painter_create(const GLAYPAINT_Options * options, GLAYPAINT_Painter ** out,
    GLAYPAINT_Error * error);

/** @brief Free a painter. NULL is accepted. */
GLAYPAINT_API void glaypaint_painter_destroy(GLAYPAINT_Painter * painter);

/** @brief The limits the painter resolved from its options; NULL for NULL. */
GLAYPAINT_API const GLAYPAINT_Limits * glaypaint_painter_limits(const GLAYPAINT_Painter * painter);

/**
 * @brief Name the pages of a document that is printed, before the first of them is painted.
 *
 * A box that pages divide is drawn as one box that was cut (CSS Fragmentation 3, 5.4): its far border, its corners and the size of its
 * images are found on other pages. So all pages are laid out, and named here, before any is painted. A document whose flow is all on one
 * page needs no naming.
 *
 * @param painter The painter. The pages take the place of those it had.
 * @param context The layout context the pages came from.
 * @param pages The results of glay_context_layout_page(), one a page, from the document's first to its last. The painter holds a reference
 *   to each until it is given others, or is destroyed. They are good for as long as the document is unchanged.
 * @param count How many; 0 for none any more, and then `context` and `pages` are not read.
 * @param error Receives the reason on failure; NULL is accepted.
 * @return ::GLAYPAINT_OK; ::GLAYPAINT_ERR_INVALID (a NULL argument; a result that is no page; pages that do not begin or end with the
 *   document's), ::GLAYPAINT_ERR_LIMIT or ::GLAYPAINT_ERR_OOM: the painter then has the pages it had.
 */
GLAYPAINT_API GLAYPAINT_Result glaypaint_painter_set_pages(GLAYPAINT_Painter * painter, GLAY_Context * context,
    const GLAY_LayoutResult * const * pages, size_t count, GLAYPAINT_Error * error);

/**
 * @name A document printed a page at a time
 *
 * glaypaint_painter_set_pages() holds every page. A caller that wants a long document's pages to be let go lays them twice. In the
 * first pass it hands each to glaypaint_painter_record_page() and releases it (GLAY_ContextOptions::release_pages lets layout drop what
 * it kept too); where glay_context_pages_settled() is false it forgets the record (glaypaint_painter_set_pages() with a count of 0)
 * and makes the pass again. In the second pass it lays the pages again, from the first, in the same way; gives each to
 * glaypaint_painter_give_page(); paints page `n` with glaypaint_paint() once every page that glaypaint_painter_page_needs() names for it
 * has been given; and takes back and releases those that no later page needs. The pictures are those of glaypaint_painter_set_pages().
 * A page that is not laid as it was, and a painting that lacks a page it needs, are refused by name.
 * @{
 */

/**
 * @brief Record the next page of the first pass. The painter keeps no reference to it. The first call replaces the pages the painter had.
 *
 * @param context The layout context the page came from.
 * @param result The result of glay_context_layout_page(), in order from the document's first.
 * @return ::GLAYPAINT_OK; ::GLAYPAINT_ERR_INVALID (a NULL argument; no page, or not the next one; a page of this record has been given),
 *   and then the record is as it was; ::GLAYPAINT_ERR_LIMIT or ::GLAYPAINT_ERR_OOM, and then there is no record any more.
 */
GLAYPAINT_API GLAYPAINT_Result glaypaint_painter_record_page(GLAYPAINT_Painter * painter, GLAY_Context * context,
    const GLAY_LayoutResult * result, GLAYPAINT_Error * error);

/** @brief How many pages are recorded; 0 where there is no record. */
GLAYPAINT_API size_t glaypaint_painter_recorded_pages(const GLAYPAINT_Painter * painter);

/** @brief Whether page `index` (from 0) of the record cannot be painted without page `other`; its own page it needs. */
GLAYPAINT_API bool glaypaint_painter_page_needs(const GLAYPAINT_Painter * painter, size_t index, size_t other);

/**
 * @brief Give page `index` of the record as the second pass laid it, or take it back.
 *
 * @param context The layout context the page came from; not read where `result` is NULL.
 * @param result The page, to which the painter holds a reference until it is taken back; NULL takes it back.
 * @return ::GLAYPAINT_OK; ::GLAYPAINT_ERR_INVALID (no record; an index past it; a record that does not end with the document's last
 *   page; a page that is not as the first pass laid it, which the message names); ::GLAYPAINT_ERR_LIMIT or ::GLAYPAINT_ERR_OOM.
 */
GLAYPAINT_API GLAYPAINT_Result glaypaint_painter_give_page(GLAYPAINT_Painter * painter, GLAY_Context * context, size_t index,
    const GLAY_LayoutResult * result, GLAYPAINT_Error * error);

/** @} */

/**
 * @brief Lower a layout into a closed scene list.
 *
 * The list draws nothing more than 2^23 device pixels from its origin that can be left out or cut off there unseen. A caller that
 * draws it through a transform of its own keeps those edges out of sight, and within what a sink holds, at a scale from
 * the size of its picture over 2^23 up to 2; it asks for another size by the environment's device pixel ratio.
 *
 * @param painter The painter.
 * @param context The layout context `result` came from.
 * @param result The layout to paint. A page of a document that goes on to others must be one that ::glaypaint_painter_set_pages named.
 * @param environment The environment the layout was run with (the viewport and scroll state are read from it).
 * @param store The scene store the list's resources are interned in; the caller owns it and the list.
 * @param list Receives the closed list; free it with gshscene_list_destroy().
 * @param report Receives the report, or NULL for none; free it with ::glaypaint_report_destroy. Written on success and
 *   on ::GLAYPAINT_ERR_UNSUPPORTED.
 * @param error Receives the reason on failure; NULL is accepted.
 * @return ::GLAYPAINT_OK; ::GLAYPAINT_ERR_INVALID (a NULL argument, naming it, or a page without the others); ::GLAYPAINT_ERR_UNSUPPORTED (the strict
 *   form, the first refusal in `error->field`); ::GLAYPAINT_ERR_LIMIT; ::GLAYPAINT_ERR_OOM. On failure `*list` is untouched.
 */
GLAYPAINT_API GLAYPAINT_Result glaypaint_paint(GLAYPAINT_Painter * painter, GLAY_Context * context,
    const GLAY_LayoutResult * result, const GLAY_Environment * environment, GSHSCENE_Store * store,
    GSHSCENE_List ** list, GLAYPAINT_Report ** report, GLAYPAINT_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_PAINTER_H
