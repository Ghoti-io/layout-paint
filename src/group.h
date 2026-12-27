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
 * Groups (CSS Color 4, "opacity"; Compositing and Blending 1, "mix-blend-mode", "isolation" and "background-blend-mode"; CSS Images
 * 4, "cross-fade()"): which stacking contexts are a scene group and what the group is, the blend mode of a background layer, and the
 * weights of a cross-fade. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_GROUP_H
#define GHOTI_IO_GLAYPAINT_GROUP_H

#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/layout-paint/painter.h>

#include "internal.h"

#include <ghoti.io/layout/layout.h>
#include <ghoti.io/shape-scene/shape-scene.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What a style asks of the group its stacking context is. */
typedef struct GLAYPAINT_GroupEffect {
  double opacity;            ///< The group's opacity, quantized to eight bits as both pinned browsers do: `round(opacity * 255) / 255`.
  GSHSCENE_Composite blend;  ///< The operator the group composites with: source-over for `normal`, else the blend mode (`plus-lighter` is `PLUS`).
  bool blends;               ///< `mix-blend-mode` is not `normal`.
  bool isolate;              ///< `isolation: isolate`.
  bool filtered;             ///< `filter` is not `none`: the group is processed by it (filter.c).
  bool backdrop;             ///< `backdrop-filter` is not `none`: what is behind the group is processed by it, under the group.
  bool masked;               ///< `mask-image` or `mask-border-source` is not `none`: the group's result is weighed by a mask (mask.c).
} GLAYPAINT_GroupEffect;

/** The effects `style` asks for. `GLAYPAINT_ERR_INTERNAL` when the registry lacks a property the painter reads. */
GLAYPAINT_Result glaypaint__group_effect(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, GLAYPAINT_GroupEffect * out);

/** That of the stacking context `it` begins: its box's, or of a `::first-line` the `opacity` alone, the one such property that applies to it. */
GLAYPAINT_Result glaypaint__item_effect(const GLAYPAINT_Painter * painter, const GLAY_PaintItem * it, GLAYPAINT_GroupEffect * out);

/** Whether the group `e` is more than the identity: opacity below one, a blend mode, a filter or a backdrop filter. */
bool glaypaint__group_effect_visible(const GLAYPAINT_GroupEffect * e);

/** The operator for the keyword of a blend mode (`normal`, the fifteen modes, `plus-lighter`); false for a word that is none. */
bool glaypaint__blend_mode_from_name(const char * name, size_t length, GSHSCENE_Composite * out);

/** Which of a paint list's stacking contexts are scene groups (see `glaypaint__group_plan`). */
typedef struct GLAYPAINT_GroupPlan {
  unsigned char * grouped; ///< Per item of the list: for a ::GLAY_PAINT_CONTEXT_BEGIN, 1 when its context is a scene group.
  size_t count;            ///< The items.
} GLAYPAINT_GroupPlan;

/**
 * @brief Decide, once for a list, which contexts are scene groups.
 *
 * A context is a group when its style asks for an effect (opacity below one, a blend mode) or when one of the contexts directly
 * in it blends: Compositing and Blending 1 makes every stacking context an isolated group, and a group that nothing would show
 * as isolated is no group (the scene is told the context anyway, by the order of the list). The outermost context is the root
 * element's: its blending children blend with what the page has painted, as both pinned browsers draw it, so it is a group for its
 * own effects only. An inline `svg` drawn in a context counts as a blending child when an element in it blends. The content of a
 * `foreignObject` is a stacking context whole (SVG 2, 3.4), so there the outermost context is a group for its children too.
 */
GLAYPAINT_Result glaypaint__group_plan(const GLAYPAINT_Painter * painter, const GLAY_Context * context, const GLAY_PaintList * list, GLAYPAINT_GroupPlan * out);
/** Whether `box`, or a box around it, says by `will-change` that it will be transformed: rendered as transforms render it (CSS Will Change 1). */
bool glaypaint__will_transform(const GLAYPAINT_Painter * painter, const GLAY_Box * box);
void glaypaint__group_plan_free(const GLAYPAINT_Painter * painter, GLAYPAINT_GroupPlan * plan);

/** Begin a scene group of `e`'s opacity and operator (isolated, as every stacking context is). */
GLAYPAINT_Result glaypaint__group_push(GSHSCENE_List * list, const GLAYPAINT_GroupEffect * e);
/** Begin a scene group of `e`'s opacity and operator, processed by the filter resource `filter` (or NULL) and weighed by the mask resource `mask` (or NULL). */
GLAYPAINT_Result glaypaint__group_push_full(GSHSCENE_List * list, const GLAYPAINT_GroupEffect * e, const GSHSCENE_Resource * filter,
    const GSHSCENE_Resource * mask);
/** End the innermost group. */
GLAYPAINT_Result glaypaint__group_pop(GSHSCENE_List * list);

/** Whether `background-blend-mode` of `style` is other than `normal` for some layer. */
bool glaypaint__bbm_active(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style);
/** The operator of layer `index` (0 is the top layer) of `style`: the list of `background-blend-mode` repeats to the layers. */
GSHSCENE_Composite glaypaint__bbm_layer(const GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, size_t index);

/** The weights of a `cross-fade()`'s arguments (CSS Images 4, "Normalize mix percentages"), as fractions, and what is left over. */
void glaypaint__crossfade_weights(const double * given, const bool * has, size_t count, double * out, double * leftover);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_GROUP_H
