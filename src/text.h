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
 * What the text of a line needs of the walker (lower.c), and the entry points text.c gives it. The walker owns the scene
 * list, the chain of maps and the clip state; the text lowering draws through the functions of ::GLAYPAINT_TextHost and
 * keeps nothing of its own between two paints.
 */

#ifndef GHOTI_IO_GLAYPAINT_TEXT_H
#define GHOTI_IO_GLAYPAINT_TEXT_H

#include <ghoti.io/layout-paint/macros.h>

#include "internal.h"

#include <ghoti.io/layout/paint.h>

#include <stdbool.h>
#include <stddef.h>

/** What the walker lends the text lowering for one paint. */
struct GLAYPAINT_Surface;

/** The border boxes of one box's fragments, joined (the page's device px: x0, y0, x1, y1), its border widths and padding (top, right, bottom, left). */
typedef struct GLAYPAINT_BoxRects {
  double rect[4];
  double border[4], padding[4];
  size_t node;  ///< The chain the first is drawn through.
  size_t count; ///< How many fragments.
  /** With a line: the border box before it was broken into lines (`slice`), placed so that the line's fragment is where it stands. */
  double whole[4];
} GLAYPAINT_BoxRects;

typedef struct GLAYPAINT_TextHost {
  GLAYPAINT_Painter * painter;
  GLAY_Context * context;
  GSHSCENE_Store * store;
  GSHSCENE_List * list;
  double ratio; ///< Device pixels in a CSS px.
  void * user;
  /** Put the scene list in the clip state of chain node `node`. */
  GLAYPAINT_Result (*activate)(void * user, size_t node);
  /** The map of chain node `node` to device pixels: x' = m[0] x + m[2] y + m[4], y' = m[1] x + m[3] y + m[5]. */
  void (*node_map)(void * user, size_t node, double m[6]);
  /** Count one item made against the painter's limit. */
  GLAYPAINT_Result (*count_item)(void * user);
  /** Report what is not drawn: the property's ledger name and the slice that will. */
  GLAYPAINT_Result (*refuse)(void * user, const char * property, const char * owner);
  double viewport_w, viewport_h; ///< The viewport in device px.
  /** What the image files draw with, at chain node `node`. */
  GLAYPAINT_Result (*surface)(void * user, size_t node, struct GLAYPAINT_Surface * out);
  /** The fragments of `box` in the copy `copy` (GLAY_PaintItem::copy) (those of line `line` only, when not NULL); false when it has none. */
  bool (*box_rects)(void * user, const GLAY_Box * box, const void * line, size_t copy, GLAYPAINT_BoxRects * out);
  /** Measure the text of `box` and its in-flow and floated descendants (glaypaint__text_measure_begin()). */
  GLAYPAINT_Result (*measure)(void * user, const GLAY_Box * box, const void * line, size_t copy, bool stroke, bool sliced);
} GLAYPAINT_TextHost;

/** The text lowering's state for one paint. */
typedef struct GLAYPAINT_Text GLAYPAINT_Text;

/** The scene list the text is drawn into from now on (the walker draws the planes of a 3D rendering context into lists of their own). */
void glaypaint__text_set_list(GLAYPAINT_Text * text, GSHSCENE_List * list);

/**
 * Draw the run whose fill waits for the next one of its line, if one does: before anything but that run is drawn, and before the clips
 * or the list change.
 */
GLAYPAINT_Result glaypaint__text_settle(GLAYPAINT_Text * text);
/** The same, unless `node` is the chain node it is drawn through. */
GLAYPAINT_Result glaypaint__text_settle_at(GLAYPAINT_Text * text, size_t node);
/** The same, unless `item` may be the next run or the decorations of the box it is in, which may draw nothing. */
GLAYPAINT_Result glaypaint__text_settle_before(GLAYPAINT_Text * text, const GLAY_PaintItem * item);

/** Measure instead of draw from here (see GLAYPAINT_Text::measure_on), and stop. */
void glaypaint__text_measure_begin(GLAYPAINT_Text * text, const GLAY_Box * root, const void * line, bool stroke);
void glaypaint__text_measure_end(GLAYPAINT_Text * text);
/** Move what is measured from here on by (x, y). */
void glaypaint__text_measure_shift(GLAYPAINT_Text * text, double x, double y);

/** Begin: resolve the properties text reads. Fails with ::GLAYPAINT_ERR_INTERNAL naming the property the registry lacks. */
GLAYPAINT_Result glaypaint__text_begin(const GLAYPAINT_TextHost * host, GLAYPAINT_Text ** out);

/** Draw the item of a ::GLAY_PAINT_ANNOTATION: one ruby annotation of a line. */
GLAYPAINT_Result glaypaint__text_annotation(GLAYPAINT_Text * t, const GLAY_PaintItem * item);

/** Draw the item of a ::GLAY_PAINT_MODE: one graphical item of a math box (math.c). */
GLAYPAINT_Result glaypaint__text_math(GLAYPAINT_Text * t, const GLAY_PaintItem * item);

/** Draw the item of a ::GLAY_PAINT_TEXT: one run of a line, with what is drawn with it. */
GLAYPAINT_Result glaypaint__text_item(GLAYPAINT_Text * text, const GLAY_PaintItem * item);
/**
 * The text lowering draws the geometry of a box's text, in opaque black: begin it for `root` (the box whose `background-clip` is `text`),
 * draw the ::GLAY_PAINT_TEXT items of its subtree with glaypaint__text_item(), and end it. Items of boxes that are not `root` or an
 * in-flow or floated descendant of it draw nothing, and the items made meanwhile are counted apart from the walk's.
 */
void glaypaint__text_mask_begin(GLAYPAINT_Text * text, const GLAY_Box * root);
void glaypaint__text_mask_end(GLAYPAINT_Text * text);
/** Whether `box` is in the mask begun: `root` or an in-flow or floated descendant of it; always true outside a mask. */
bool glaypaint__text_in_mask(GLAYPAINT_Text * text, const GLAY_Box * box);

/** The washes the highlights covering the replaced element `element` lay over it, lowest first, into `out` (`cap` colors). */
GLAYPAINT_Result glaypaint__hl_wash(GLAYPAINT_Text * text, GLAY_Node element, double (*out)[4], size_t cap, size_t * count);

/** An initial letter's text, as a line's is drawn, with its box's decorations: nothing for a box that is not one. */
GLAYPAINT_Result glaypaint__text_letter(GLAYPAINT_Text * text, const GLAY_PaintItem * item);

/** End: free the state, and release the face resources it holds. NULL is accepted. */
void glaypaint__text_end(GLAYPAINT_Text * text);

#endif // GHOTI_IO_GLAYPAINT_TEXT_H
