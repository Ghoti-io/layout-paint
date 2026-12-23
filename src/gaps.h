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
 * Gap decorations (CSS Gap Decorations 1): which value of a rule's list each gap takes, and which stretches of a gap its
 * rule is drawn in. Style and geometry only, no scene: lower.c draws the stretches. It knows a container by the record
 * layout made of it (<ghoti.io/layout/gaps.h>) and by nothing else.
 */

#ifndef GHOTI_IO_GLAYPAINT_GAPS_H
#define GHOTI_IO_GLAYPAINT_GAPS_H

#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/layout-paint/painter.h>
#include <ghoti.io/layout/gaps.h>

#include "internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Values `first` to `first + n` of a list, `times` over: entries `start` and on of their part of it. */
typedef struct GLAYPAINT_RuleRepeat {
  size_t first, n;
  uint64_t start;
} GLAYPAINT_RuleRepeat;

/** One of the three parts of a list: before its auto repeater, in it, and after it. */
typedef struct GLAYPAINT_RulePart {
  GLAYPAINT_RuleRepeat * at;
  size_t count, cap;
  uint64_t total; ///< Its entries once every repeat() is written out, at most 2^62.
} GLAYPAINT_RulePart;

/** A computed `*-rule-width`, `-style` or `-color`, read; the values are the computed value's. */
typedef struct GLAYPAINT_RuleList {
  const GMARK_CSS_Value ** values;
  size_t count, cap;
  GLAYPAINT_RulePart part[3];
  bool automatic; ///< It holds an auto repeater; without one everything is in part 0.
} GLAYPAINT_RuleList;

/** Read `value`. `out` is released by glaypaint__rule_list_free(), whatever this returns. */
GLAYPAINT_Result glaypaint__rule_list_read(const GLAYPAINT_Allocator * a, const GMARK_CSS_Value * value, GLAYPAINT_RuleList * out);
void glaypaint__rule_list_free(const GLAYPAINT_Allocator * a, GLAYPAINT_RuleList * list);
/** The value gap `index` of `gaps` takes ("Assigning gap decoration values to gaps"); NULL from an empty list. */
const GMARK_CSS_Value * glaypaint__rule_list_at(const GLAYPAINT_RuleList * list, size_t index, size_t gaps);

/** The same of gap `index` of `axis` in a container's record. The gap counts by its number in the whole container and not by its
    place in the list, which has only the gaps of one fragment: one that a break takes out "still consumes a gap decoration
    value" (CSS Gap Decorations 1). */
const GMARK_CSS_Value * glaypaint__rule_value(const GLAYPAINT_RuleList * list, const GLAY_FragmentGaps * gaps, GLAY_GapAxis axis, size_t index);

typedef enum GLAYPAINT_RuleBreak { GLAYPAINT_BREAK_NORMAL = 0, GLAYPAINT_BREAK_NONE, GLAYPAINT_BREAK_INTERSECTION } GLAYPAINT_RuleBreak;
typedef enum GLAYPAINT_RuleItems {
  GLAYPAINT_ITEMS_NORMAL = 0,
  GLAYPAINT_ITEMS_ALL,
  GLAYPAINT_ITEMS_AROUND,
  GLAYPAINT_ITEMS_BETWEEN
} GLAYPAINT_RuleItems;

/** What decides where the rules of one axis run. */
typedef struct GLAYPAINT_RuleSpec {
  GLAYPAINT_RuleBreak brk;
  GLAYPAINT_RuleItems items;
  const GMARK_CSS_Value * inset[2][2]; ///< [cap, junction][start, end]
  const double * width; ///< Each gap's rule's width in device px, 0 where its style draws nothing.
} GLAYPAINT_RuleSpec;

/** Everything a container's rules are placed from: the record, the two axes (::GLAY_GapAxis), and the scale. */
typedef struct GLAYPAINT_RuleInput {
  const GLAY_FragmentGaps * gaps;
  GLAYPAINT_RuleSpec spec[2];
  double zoom, dpr;
} GLAYPAINT_RuleInput;

/** One stretch: from `start` to `end`, in device px along the gap from the border box's start edge, `end` the greater. */
typedef GLAYPAINT_Result (*GLAYPAINT_RuleStretchFn)(void * ctx, double start, double end);

/**
 * The stretches the rule of gap `index` of `axis` is drawn in, in order. `*work` counts what is looked at, and
 * ::GLAYPAINT_ERR_LIMIT is the answer once it passes `limit`: a grid's rules broken at every crossing are as many as its
 * cells, whatever the record's size.
 */
GLAYPAINT_Result glaypaint__rule_stretches(const GLAYPAINT_RuleInput * in, GLAY_GapAxis axis, size_t index, uint64_t limit,
    uint64_t * work, GLAYPAINT_RuleStretchFn fn, void * ctx);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_GAPS_H
