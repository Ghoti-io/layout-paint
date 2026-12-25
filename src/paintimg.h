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
 * What image.c, gradient.c and layer.c share: the properties they read, the surface the lowering lends them, and the
 * shapes they pass between them. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_PAINTIMG_H
#define GHOTI_IO_GLAYPAINT_PAINTIMG_H
#include <ghoti.io/layout-paint/macros.h>

#include "internal.h"

#include <ghoti.io/layout-paint/painter.h>

#include <ghoti.io/layout/layout.h>
#include <ghoti.io/shape-geometry/map.h>
#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-scene/shape-scene.h>
#include <ghoti.io/markup/css/css_link_params.h>

/** The properties of images and layers, found on first use. */
typedef struct GLAYPAINT_ImageProps {
  GMARK_CSS_Property_Id bg_image, bg_repeat, bg_position, bg_repeat_x, bg_repeat_y, bg_size, bg_position_x, bg_position_y, bg_origin, bg_attachment,
      bg_clip;
  GMARK_CSS_Property_Id border_image_source, border_image_slice, border_image_width, border_image_outset, border_image_repeat;
  GMARK_CSS_Property_Id object_fit, object_position, object_view_box, image_rendering, image_orientation, image_resolution, list_style_image, image_animation, content;
  GMARK_CSS_Property_Id mask_image, mask_mode, mask_repeat, mask_position, mask_size, mask_origin, mask_clip, mask_composite;
  GMARK_CSS_Property_Id mask_border_source, mask_border_slice, mask_border_width, mask_border_outset, mask_border_repeat, mask_border_mode;
} GLAYPAINT_ImageProps;

/** An axis-aligned rectangle in device pixels. */
typedef struct GLAYPAINT_Rect {
  double x, y, w, h;
} GLAYPAINT_Rect;

/** A rounded rectangle: a rectangle and four radii in the shape waist's order (top-left, top-right, bottom-right, bottom-left). */
typedef struct GLAYPAINT_RoundRect {
  GLAYPAINT_Rect r;
  GSHGEOM_Corner c[4];
  bool shaped;         ///< Some corner is not round (`corner-shape`): `c` are the radii of the box it was cut from, and the corners follow from `k` and the anchors.
  double k[4];         ///< The `K` of each corner's superellipse, when `shaped`.
  double ax[4], ay[4]; ///< The corner of the box each corner was cut from, when `shaped`.
} GLAYPAINT_RoundRect;

/** An affine map: x' = a x + c y + e, y' = b x + d y + f. */
typedef struct GLAYPAINT_Aff {
  double a, b, c, d, e, f;
} GLAYPAINT_Aff;

/**
 * What the lowering lends the files that draw images: where the item is drawn through (the chain's map to device
 * pixels) and the scene it is drawn into.
 */
typedef struct GLAYPAINT_Surface {
  GLAYPAINT_Painter * painter;
  GSHSCENE_Store * store;
  GSHSCENE_List * list;
  GLAYPAINT_Report * report;
  double ratio; ///< Device pixels in a CSS px.
  GLAYPAINT_Aff map;      ///< The item's chain.
  GLAYPAINT_Aff root_map; ///< The viewport's chain (node 0), which a `fixed` background is drawn through.
  /** Counts one more scene item against the limit; not OK when it is past. */
  GLAYPAINT_Result (*count)(void * ctx);
  void * ctx;
  /** Draw the geometry of the box's text (opaque black, in this surface's clip state): the mask a layer of `background-clip: text` is
      cut to. NULL where there is no text to follow; such a layer is then refused. */
  GLAYPAINT_Result (*clip_text)(void * ctx);
  /** Draw the area the box's border paints, in opaque black: the mask a layer of `background-clip: border-area` is cut to. NULL where
      there is no border to follow; such a layer is then refused. */
  GLAYPAINT_Result (*clip_border)(void * ctx);
  /** Both of them, for `background-clip: border-area text`: the union of the border's area and the text. */
  GLAYPAINT_Result (*clip_border_text)(void * ctx);
  double viewport_w, viewport_h; ///< The viewport in device pixels.
  /** The style whose `image-animation` the images drawn through this surface take, or NULL for the style they are drawn for: the
      canvas's images take the root element's, whichever element gives the background (CSS Image Animation 1). */
  const GMARK_CSS_Computed_Style * animation_style;
  struct GLAYPAINT_Effects * effects; ///< The `url()` effects of boxes (effects.h).
  const GLAY_Environment * env;       ///< The environment the layout was made in, which the documents nested in the page share.
  /** The bounding box of a `url()` filter where it is more than the box the effect is asked for, or NULL: the box. */
  const GLAYPAINT_Rect * ink;
} GLAYPAINT_Surface;

/** What is known of the box whose background and border image are drawn. */
typedef struct GLAYPAINT_BoxGeometry {
  const GMARK_CSS_Computed_Style * style;
  GLAYPAINT_RoundRect border;  ///< The border box, rounded by the radii as they stand (after a cut of `box-decoration-break`).
  double bw[4];                ///< The used border widths in device pixels: top, right, bottom, left.
  double scroll_dx, scroll_dy; ///< The box's own scroll offset in device pixels (for `background-attachment: local`).
  bool transformed;            ///< A transform node is in the element's chain: `background-attachment: fixed` is then `scroll` (CSS Transforms 1).
  bool is_root;                ///< The root element's background (its positioning area under `fixed` is the viewport; unused by `scroll`).
  bool first, last;            ///< The first and last fragment of a box broken over several.
  bool sliced;                 ///< The box is broken over several fragments and each is a slice of one box (`box-decoration-break: slice`).
  GLAYPAINT_Rect whole;        ///< When `sliced`: the border box of the unbroken box, in the same space as `border`.
  double bw_full[4];           ///< The border widths of the unbroken box (the same as `bw` unless `sliced`).
  double pad[4];               ///< The used padding in device pixels, top, right, bottom, left; layout's, so a percentage is already resolved. The content edge it gives is on a device pixel.
  double pad_exact[4];         ///< The same before its edge is put on a device pixel.
  bool scroll_container;       ///< The box clips and scrolls its content.
  bool local_ok;               ///< `scrollport` and `scroll_area` are set (the box is a scroll container, drawn at its position).
  double scrollport[4];        ///< The scrollport (x, y, width, height) in device px, in the box's own unscrolled space.
  double scroll_area[4];       ///< The scrolling area in the same space and units: what a `local` background is positioned in.
  bool canvas;                 ///< The layers are the canvas's: painted over `canvas_area` whatever `background-clip` says.
  GLAYPAINT_RoundRect canvas_area; ///< The viewport, or a page's border box with its corners, in the box's own space.
  double zoom;
  GLAYPAINT_RoundRect whole_border; ///< When `sliced`: the unbroken box's border box with its own radii.
  bool cut[4];                      ///< When `sliced`: the sides of `border` that are a cut, physical.
  bool margin_used;                 ///< `margin` is what layout used.
  double margin[4];                 ///< The used margins in device pixels, top, right, bottom, left.
  bool part;                        ///< The layers are a row's, a column's or a group's of them: painted over `cell` whatever `background-clip` says.
  GLAYPAINT_RoundRect cell;         ///< The cell they are shown in.
  bool inside_borders;              ///< The background is over the collapsed borders of its table, and is clipped inside them.
  double hidden[4];                 ///< How far under the border, from each side, a layer clipped to the border box ends: an opaque border covers what is left out.
  bool cut_to_piece;                ///< `border` is an undivided box's, of which only `piece` is drawn: what is outside it is clipped, and need not be made.
  GLAYPAINT_Rect piece;
  GLAYPAINT_Rect unsnapped;         ///< The border box in device pixels, before its edges are put on them; of no size: `border`.
  /** The box has a `border-shape`: what a `background-clip: border-area` layer is painted over, which reaches past the border box. */
  bool shape_reaches;
  GLAYPAINT_Rect shape_reach;
} GLAYPAINT_BoxGeometry;

/* ---- pictures: a CSS <image> made ready to draw ---------------------------------------------------------------- */

typedef enum GLAYPAINT_PictureKind {
  GLAYPAINT_PIC_NONE = 0, ///< Nothing: `none`, an image that did not load, an `image()` with no usable source and no color.
  GLAYPAINT_PIC_RASTER,   ///< A decoded raster the caller gave.
  GLAYPAINT_PIC_GRADIENT, ///< A gradient function, sized when it is drawn.
  GLAYPAINT_PIC_COLOR,    ///< A flat color: `image(<color>)`.
  GLAYPAINT_PIC_CROSSFADE, ///< A weighted mix of images and colors: `cross-fade()` (crossfade.c).
  GLAYPAINT_PIC_FILTER,    ///< An image through filter functions: `filter()` (filterimage.c).
  GLAYPAINT_PIC_SVG,       ///< An SVG image the caller gave, lowered at the size it is drawn at (svgdoc.c).
  GLAYPAINT_PIC_ELEMENT    ///< `element()`: the element's painting, in `prep`, of `w` by `h` device px.
} GLAYPAINT_PictureKind;

typedef struct GLAYPAINT_GradientSpec GLAYPAINT_GradientSpec;
typedef struct GLAYPAINT_CrossFade GLAYPAINT_CrossFade;
typedef struct GLAYPAINT_FilterImage GLAYPAINT_FilterImage;

/**
 * A resolved CSS `<image>`. The natural dimensions are in device pixels (the image's own pixels at its resolution, times the
 * element's effective zoom times the device pixel ratio); a gradient and a flat color have none and no ratio.
 */
typedef struct GLAYPAINT_Picture {
  GLAYPAINT_PictureKind kind;
  bool has_w, has_h, has_ratio;
  double w, h, ratio;
  const GSHSCENE_Resource * image; ///< A raster: the interned samples, which the picture holds a reference to.
  uint32_t iw, ih;                 ///< A raster: the stored size in texels.
  int orientation;                 ///< A raster: the EXIF orientation to apply, 1 to 8.
  GLAYPAINT_GradientSpec * gradient;
  GLAYPAINT_CrossFade * cross;     ///< A cross-fade: its arguments and their weights.
  GLAYPAINT_FilterImage * filtered; ///< A filtered image: its image and the function.
  double rgba[4];                  ///< A flat color.
  bool repeat_x, repeat_y;         ///< A raster: what is drawn is one pattern of it, repeated along the axis as it is shown.
  bool pattern;                    ///< Another picture: what is drawn is one pattern of it, repeated both ways without gaps.
  bool lone;                       ///< One tile covers all that is drawn; an SVG image's pattern is then of it and its mirror images.
  bool in_cell;                    ///< It is being drawn as the tile of a pattern, whose cell cuts it.
  const GLAYPAINT_RoundRect * outline; ///< A raster or a pattern: what is filled with it, in place of the rectangle; NULL: that.
  int rendering;                   ///< The `image-rendering` mode: 0 auto, 1 smooth, 2 pixelated, 3 crisp-edges.
  const GSHSCENE_Resource * prep;  ///< The gradient made for `prep_w` by `prep_h`, kept while tiles are drawn.
  double view_w, view_h;           ///< An SVG image: the size in device px it is lowered at, then scaled to the size drawn; 0: that size.
  double prep_w, prep_h;
  unsigned char * svg;             ///< An SVG image: a copy of its bytes.
  size_t svg_length;
  char * fragment;                 ///< An SVG image: the fragment of its URL; NULL for none.
  GMARK_CSS_Link_Parameters link;  ///< An SVG image: the link parameters it is loaded with.
  double unit;                     ///< An SVG image: device px per CSS px where it is used.
  const GMARK_CSS_Computed_Style * style; ///< An SVG image: whose color scheme it is loaded with; a filtered image: whose the functions are.
} GLAYPAINT_Picture;

/** The properties, found on first use. NULL on out of memory; sets `*missing` to a property the registry lacks. */
const GLAYPAINT_ImageProps * glaypaint__image_props(GLAYPAINT_Painter * painter, const char ** missing);

GLAYPAINT_Aff glaypaint__aff_identity(void);
GLAYPAINT_Aff glaypaint__aff_compose(GLAYPAINT_Aff outer, GLAYPAINT_Aff inner);
GLAYPAINT_Aff glaypaint__aff_translate(double x, double y);
GLAYPAINT_Aff glaypaint__aff_scale(double x, double y);
GSHGEOM_Map glaypaint__aff_map(GLAYPAINT_Aff m);

/** The square root, without libm (check-libm): Newton's method in doubles, within an ulp. */
double glaypaint__sqrt(double v);

/**
 * Resolve the computed value `v` of an `<image>` for the element `style` belongs to. A failure to load is
 * ::GLAYPAINT_PIC_NONE with a diagnostic, not an error; a form the painter does not draw is a refusal
 * (and ::GLAYPAINT_PIC_NONE).
 */
GLAYPAINT_Result glaypaint__picture_resolve(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom,
    const GMARK_CSS_Value * v, GLAYPAINT_Picture * out);

/** The image that is filtered by a `filter()`, however many are around it; any other picture is its own. */
const GLAYPAINT_Picture * glaypaint__picture_source(const GLAYPAINT_Picture * pic);

/** Release what a picture holds (the interned raster, a parsed gradient). Safe on a zeroed picture. */
void glaypaint__picture_release(const GLAYPAINT_Surface * s, GLAYPAINT_Picture * pic);

/** The `image-animation` of `style` as a ::GLAYPAINT_Animation, for the callbacks of the content table. */
int glaypaint__animation_of(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style);

/**
 * The image a replaced box that layout made from generated content shows, which the style holds: the `list-style-image` of a marker
 * whose `content` is `normal`, else an image of the box's `content` (the whole list for the element itself, where `content` makes
 * it replaced; for a pseudo-element the `ordinal`-th image of the list, which glay_box_content_image() gives). NULL when there is
 * none to be found there.
 */
const GMARK_CSS_Value * glaypaint__generated_image(const GLAYPAINT_ImageProps * P, const GMARK_CSS_Computed_Style * style, int pseudo, size_t ordinal);

/** Intern a picture's raster from the content table's answer (or take its natural size from it). */
GLAYPAINT_Result glaypaint__picture_from_content(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom,
    const struct GLAYPAINT_ContentImage * content, GLAYPAINT_Picture * out);

/**
 * Draw `pic` in a region.
 *
 * The picture is first put at `size` (the concrete object size, device px: a raster is scaled to it, a gradient is
 * resolved against it), then `to_local` takes that sized picture's own space (origin at its top-left corner) to the local
 * space of `fill_map`, and the region `clip` of the local space is filled with it. The picture does not repeat or extend:
 * what the region shows outside the sized picture is nothing, except that a raster edge pixel is not sampled past its edge.
 * `window`, when not NULL, is a sub-rectangle of the sized picture (x, y, w, h) that is all the picture is sampled from: the
 * caller's `clip` is the region filled, and the caller puts it where the window lands.
 */
GLAYPAINT_Result glaypaint__picture_draw(const GLAYPAINT_Surface * s, GLAYPAINT_Aff fill_map, GLAYPAINT_Picture * pic,
    double size_w, double size_h, GLAYPAINT_Aff to_local, GLAYPAINT_Rect clip, const GLAYPAINT_Rect * window);

/** The properties of one kind of image layer: `background-*`, or `mask-*` (mask.c), which the same tiling draws. A zero is absent. */
typedef struct GLAYPAINT_LayerIds {
  GMARK_CSS_Property_Id image, repeat, repeat_x, repeat_y, size, position, position_x, position_y, origin, clip, attachment;
  bool mask; ///< The layers are mask layers: their boxes may be the geometry boxes, `no-clip` is a clip, and a refusal names `mask-*`.
} GLAYPAINT_LayerIds;

/**
 * Run `paint` (which draws what a `background-clip: text` layer or color shows) cut to the geometry of the box's text: the surface's
 * `clip_text` draws the text; a surface without one is an internal error (`mask-clip` has no `text` value, and markup drops it).
 */
GLAYPAINT_Result glaypaint__text_clipped(const GLAYPAINT_Surface * s, GLAYPAINT_Result (*paint)(const GLAYPAINT_Surface *, void *), void * arg);

/** As ::glaypaint__text_clipped, cut to what `mask` draws; an internal error when there is no mask. */
GLAYPAINT_Result glaypaint__area_clipped(const GLAYPAINT_Surface * s, GLAYPAINT_Result (*mask)(void *),
    GLAYPAINT_Result (*paint)(const GLAYPAINT_Surface *, void *), void * arg);

/** Draw layer `index` (0 is the top) of the layers `ids` names. */
GLAYPAINT_Result glaypaint__draw_layer(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GLAYPAINT_LayerIds * ids, size_t index);
/** How many layers the list property `image` has (one for a value that is not a list). */
size_t glaypaint__layer_count(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id image);

/** Fill a rectangle with a solid color through `map`. */
GLAYPAINT_Result glaypaint__fill_rect(const GLAYPAINT_Surface * s, GLAYPAINT_Aff map, GLAYPAINT_Rect r, const double rgba[4]);

/** The border (0), padding (1) or content (2) edge of a box, rounded as it is, or (3) the unlimited painting area of `no-clip` (layer.c). */
void glaypaint__box_edge(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, int which, GLAYPAINT_RoundRect * out);
/** The scrollport at whole device pixels, where a translation leaves it between them (layer.c). */
bool glaypaint__whole_port(GLAYPAINT_Aff map, const double port[4], double out[4]);

/** Add the outline of a rounded rectangle (its corner shaping included) to `path`. */
GSHGEOM_Result glaypaint__path_add_round_rect(GSHGEOM_Path * path, const GLAYPAINT_RoundRect * rr);
/** Push a clip of `path` (which is destroyed) with the fill rule `rule` through `map`; the caller pops it with ::glaypaint__clip_pop. */
GLAYPAINT_Result glaypaint__clip_push_path(const GLAYPAINT_Surface * s, GLAYPAINT_Aff map, GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule);

/** Push, and pop, a clip of a rounded rectangle through `map`. */
GLAYPAINT_Result glaypaint__clip_round_rect(const GLAYPAINT_Surface * s, GLAYPAINT_Aff map, const GLAYPAINT_RoundRect * rr);
GLAYPAINT_Result glaypaint__clip_pop(const GLAYPAINT_Surface * s);

/** The CSS `position` machinery shared by backgrounds, object-position and gradients (see image.c). */
typedef struct GLAYPAINT_Axis {
  double pct;     ///< Fraction (0 to 1) of the free space (or of the box, for a gradient's center).
  double len;     ///< Plus this many device pixels.
} GLAYPAINT_Axis;

/** A token of a flattened computed value: the leaves of a function's or list's arguments, in order, commas made explicit. */
typedef struct GLAYPAINT_Tok {
  const GMARK_CSS_Value * v;
  bool comma;
} GLAYPAINT_Tok;

/** Flatten a computed value into tokens (allocated with the painter's allocator; free with glaypaint__toks_free). */
GLAYPAINT_Result glaypaint__toks_make(GLAYPAINT_Painter * painter, const GMARK_CSS_Value * v, GLAYPAINT_Tok ** out, size_t * count);
void glaypaint__toks_free(GLAYPAINT_Painter * painter, GLAYPAINT_Tok * toks);

/** Whether a token is the keyword `word`. */
bool glaypaint__tok_is(const GLAYPAINT_Tok * t, const char * word);

/** What `in <space> [<hue> hue]` names (CSS Color 4, "<color-interpolation-method>"). */
typedef struct GLAYPAINT_MixSpace {
  GMARK_CSS_Color_Space space;
  GMARK_CSS_Hue_Method hue;
  GSHSCENE_Color_Space scene; ///< The scene's space of that name; zero for sRGB and where it has none.
  bool scene_has;             ///< The scene can interpolate there.
} GLAYPAINT_MixSpace;
bool glaypaint__read_mix_space(const GLAYPAINT_Tok * toks, size_t count, size_t * at, GLAYPAINT_MixSpace * out);

/**
 * Read a `<position>` (one to four tokens, CSS Values 4, 7.3) starting at `toks[*at]` into the two axes, advancing `*at`.
 * `zoom` scales lengths; `basis` gives each axis' percentage basis for calculations. False if the tokens are not one.
 */
bool glaypaint__read_position(const GLAYPAINT_Tok * toks, size_t count, size_t * at, double zoom, const double basis[2],
    GLAYPAINT_Axis out[2]);

/** One axis of a position from one or two tokens (`left`, `right 10px`, `25%`, `10px`): x when `vertical` is false. */
bool glaypaint__read_axis(const GLAYPAINT_Tok * toks, size_t count, bool vertical, double zoom, double basis, GLAYPAINT_Axis * out);

/** The angle in degrees of a dimension or `0`; false for anything else. */
bool glaypaint__read_angle_degrees(const GMARK_CSS_Value * v, double * deg);

/** The same for an angle that is a direction or a turn: one past the range supported, infinite included, is a multiple of 360deg
    (CSS Values 4, "Numeric Data Types"), and so 0. */
bool glaypaint__read_turn_degrees(const GMARK_CSS_Value * v, double * deg);

/** A parsed gradient: its function name is one of linear-gradient, radial-gradient, conic-gradient and their repeating forms. */
GLAYPAINT_Result glaypaint__gradient_parse(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, double zoom,
    const GMARK_CSS_Value * fn, GLAYPAINT_GradientSpec ** out, bool * refused);
void glaypaint__gradient_free(const GLAYPAINT_Surface * s, GLAYPAINT_GradientSpec * g);
/** Intern the scene gradient of `g` for a box of `w` by `h` device px. `*res` is released by the caller. */
GLAYPAINT_Result glaypaint__gradient_make(const GLAYPAINT_Surface * s, const GLAYPAINT_GradientSpec * g, double w, double h,
    const GSHSCENE_Resource ** res);

/**
 * Draw the background layers of a box, last layer first (below), each in the area its `background-clip` names, over the
 * color the caller has already drawn (CSS Backgrounds 3, 2.1: the color is below every layer).
 */
GLAYPAINT_Result glaypaint__draw_layers(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g);

/** Draw a box's `border-image` in place of its border; sets `*drawn` when it did (the border style is then not drawn). */
GLAYPAINT_Result glaypaint__draw_border_image(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, bool * drawn);
/** How far `style`'s border image goes past the border box, whose widest border is `border`: its largest outset. */
GLAYPAINT_Result glaypaint__border_image_reach(GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, double zoom, double border, double * reach);

/** The five properties of a border image: `border-image-*`, or `mask-border-*` (mask.c), which the same slicing draws. */
typedef struct GLAYPAINT_BorderImageIds {
  GMARK_CSS_Property_Id source, slice, width, outset, repeat;
  bool mask; ///< A mask border: the middle piece, unless `fill`, is opaque white, and a refusal names `mask-border-*`.
} GLAYPAINT_BorderImageIds;

/** A border image drawn from the properties `ids` name. */
GLAYPAINT_Result glaypaint__draw_border_image_of(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GLAYPAINT_BorderImageIds * ids,
    bool * drawn);

/**
 * What shows of a replaced element's content: `*cut` is its content box with its radii, or, under paint containment, its overflow clip
 * edge, or, for an axis that `overflow` says is visible, the box opened along that axis; `*clips` is false where nothing is cut.
 */
GLAYPAINT_Result glaypaint__replaced_clip(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, GLAYPAINT_RoundRect * cut, bool * clips);

/** Draw a replaced element's picture in its content box, with `object-fit`, `object-position` and the box's radii. */
GLAYPAINT_Result glaypaint__draw_replaced(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, GLAY_Node element, int pseudo,
    size_t content_image, const GMARK_CSS_Computed_Style * content_style);

#endif // GHOTI_IO_GLAYPAINT_PAINTIMG_H
