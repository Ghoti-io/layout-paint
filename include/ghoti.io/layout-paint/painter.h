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
 * What is lowered so far: the canvas, background colors and layers (images, gradients, repeat, size, position, origin,
 * clip and attachment), borders in every style and border images, border radii, outlines, replaced images with
 * `object-fit` and `object-position`, visibility and the order the paint list gives, through the chain of clips,
 * scroll offsets and two dimensional transforms. A
 * property or feature that is not drawn yet is reported as a refusal, by its ledger name and the slice that draws it.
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
#include <ghoti.io/markup/css/css_registry.h>
#include <ghoti.io/shape-scene/shape-scene.h>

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
 * painter never decodes and never guesses a color: `space` says what the samples mean (the zero value is the target's, which
 * is where an untagged or sRGB image stands), and an image the caller cannot describe in a space the scene carries (an ICC
 * profile) must be converted by the caller first; the painter refuses a space it cannot carry by name (`image-color`, owner
 * 5.7). The natural size of the image is not asked here: layout has measured it already, through the callback that was given
 * to it, and the painter reads it back from the box (`GLAY_Replaced`).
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
   * False when the color is written in a color space the caller could not give in sRGB (`oklch()`, `color(display-p3 ...)`):
   * the painter refuses the palette (`override-colors`, owned by 5.7) rather than draw another color.
   */
  bool srgb;
} GLAYPAINT_PaletteOverride;

/** @brief What a `@font-palette-values` rule says, as the caller resolved it. The arrays belong to the caller until the call returns. */
typedef struct GLAYPAINT_PaletteValues {
  int base;                                  ///< A ::GLAYPAINT_PaletteBase.
  uint32_t base_index;                       ///< With ::GLAYPAINT_PALETTE_BASE_INDEX.
  const GLAYPAINT_PaletteOverride * overrides; ///< In the rule's order: where an index repeats, the last is used.
  size_t override_count;
} GLAYPAINT_PaletteValues;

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
} GLAYPAINT_Content;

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
 * @brief Lower a layout into a closed scene list.
 *
 * @param painter The painter.
 * @param context The layout context `result` came from.
 * @param result The layout to paint.
 * @param environment The environment the layout was run with (scroll state and device pixel ratio are read from it).
 * @param store The scene store the list's resources are interned in; the caller owns it and the list.
 * @param list Receives the closed list; free it with gshscene_list_destroy().
 * @param report Receives the report, or NULL for none; free it with ::glaypaint_report_destroy. Written on success and
 *   on ::GLAYPAINT_ERR_UNSUPPORTED.
 * @param error Receives the reason on failure; NULL is accepted.
 * @return ::GLAYPAINT_OK; ::GLAYPAINT_ERR_INVALID (a NULL argument, naming it); ::GLAYPAINT_ERR_UNSUPPORTED (the strict
 *   form, the first refusal in `error->field`); ::GLAYPAINT_ERR_LIMIT; ::GLAYPAINT_ERR_OOM. On failure `*list` is untouched.
 */
GLAYPAINT_API GLAYPAINT_Result glaypaint_paint(GLAYPAINT_Painter * painter, GLAY_Context * context,
    const GLAY_LayoutResult * result, const GLAY_Environment * environment, GSHSCENE_Store * store,
    GSHSCENE_List ** list, GLAYPAINT_Report ** report, GLAYPAINT_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_PAINTER_H
