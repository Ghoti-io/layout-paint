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
 * The fill and stroke of a run of HTML text (CSS Fill and Stroke 3, `-webkit-text-stroke`, SVG 2's `paint-order`): what a
 * style asks of the run beyond one solid color, and the drawing of it. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_FILLSTROKE_H
#define GHOTI_IO_GLAYPAINT_FILLSTROKE_H

#include "join.h"
#include <ghoti.io/layout-paint/macros.h>

#include "paintimg.h"
#include "text_internal.h"

#define GLAYPAINT_JUSTIFY_STRETCH 1u
#define GLAYPAINT_JUSTIFY_COMPRESS 2u
#define GLAYPAINT_JUSTIFY_DASHES 4u
#define GLAYPAINT_JUSTIFY_GAPS 8u

/** What a style asks of its text's fill and stroke. */
typedef struct GLAYPAINT_TextPaint {
  bool active;                ///< Something beyond one solid fill in the text color is asked; false: the plain path draws it.
  bool stroke_first;          ///< `paint-order` puts the stroke under the fill.
  bool stroke_visible;        ///< Some layer of the stroke has a width and a color or an image.
  bool fill_images;           ///< `fill-image` names an image.
  double fill_opacity;        ///< `fill-opacity`.
  double stroke_opacity;      ///< `stroke-opacity`.
  double legacy_width;        ///< `-webkit-text-stroke-width` in device px; above 0 it is the stroke, and `stroke-*` paint is not read.
  double legacy_rgba[4];      ///< `-webkit-text-stroke-color`.
  GSHSCENE_Stroke_Style stroke; ///< The stroke's geometry (join, cap, miter limit, alignment, dashes); the width is per layer.
  double * dashes;            ///< Owned: `stroke.dashes`.
  GLAYPAINT_Corner corner;    ///< A join the scene has none of: `stroke.join` is then the bevel the corners are added to.
  double dash_corner;         ///< `stroke-dash-corner` in device px; below 0: none.
  unsigned dash_justify;      ///< GLAYPAINT_JUSTIFY_* of `stroke-dash-justify`; 0: none.
  size_t layers;              ///< How many stroke layers (0 is the top).
  size_t images, colors, widths;
} GLAYPAINT_TextPaint;

/** Read what `style` asks of a run; refusals are reported to the text host. Release with glaypaint__textpaint_free(). */
GLAYPAINT_Result glaypaint__textpaint_read(GLAYPAINT_Text * t, const GMARK_CSS_Computed_Style * style, GLAYPAINT_TextPaint * out);
void glaypaint__textpaint_free(GLAYPAINT_Text * t, GLAYPAINT_TextPaint * p);

/** A run of glyphs as interned, ready to be painted. */
typedef struct GLAYPAINT_PaintedRun {
  const GSHSCENE_Resource * run; ///< The glyph run.
  TAff map;                      ///< Run space to device pixels, the chain included.
  TAff local;                    ///< Run space to the page's device pixels, before the chain.
  TAff chain;                    ///< The chain.
  double bold;                   ///< The width of the synthetic bold stroke, 0 for none.
  bool oblique;
  const TextGlyphs * glyphs;     ///< What the run is of (its box and style).
} GLAYPAINT_PaintedRun;

/** Fill and stroke the run as `p` asks, in `rgba` (the text's fill color). */
GLAYPAINT_Result glaypaint__textpaint_draw(GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GLAYPAINT_PaintedRun * run,
    const double rgba[4]);

/** Add what the run covers (its outlines; with `p`, their stroke too) to the box being measured, in the page's device px. */
GLAYPAINT_Result glaypaint__textpaint_measure(GLAYPAINT_Text * t, const GLAYPAINT_TextPaint * p, const GLAYPAINT_PaintedRun * run);

#endif // GHOTI_IO_GLAYPAINT_FILLSTROKE_H
