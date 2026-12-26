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
 * Gap decorations: the lists and the stretches (gaps.h).
 */

#include "gaps.h"

#include <string.h>

/* ---------------------------------------------------------------------------------------------------------------- */
/* The lists                                                                                                         */
/* ---------------------------------------------------------------------------------------------------------------- */

#define MOST_ENTRIES ((uint64_t)1 << 62)

static bool list_push(const GLAYPAINT_Allocator * a, GLAYPAINT_RuleList * l, const GMARK_CSS_Value * v) {
  if (l->count == l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 8;
    const GMARK_CSS_Value ** more = a->realloc_fn(a->ctx, l->values, cap * sizeof *more);
    if (!more) {
      return false;
    }
    l->values = more;
    l->cap = cap;
  }
  l->values[l->count++] = v;
  return true;
}

/* The values from `first` on, `times` over, at the end of `part`. */
static bool part_push(const GLAYPAINT_Allocator * a, GLAYPAINT_RuleList * l, GLAYPAINT_RulePart * part, size_t first, double times) {
  const size_t n = l->count - first;
  if (!n || !(times >= 1) || part->total >= MOST_ENTRIES) {
    return true;
  }
  if (part->count == part->cap) {
    size_t cap = part->cap ? part->cap * 2 : 4;
    GLAYPAINT_RuleRepeat * more = a->realloc_fn(a->ctx, part->at, cap * sizeof *more);
    if (!more) {
      return false;
    }
    part->at = more;
    part->cap = cap;
  }
  part->at[part->count++] = (GLAYPAINT_RuleRepeat){first, n, part->total};
  {
    /* (a product past 2^62 is past every gap there can be) */
    const double all = times * (double)n;
    part->total = all >= 4.0e18 ? MOST_ENTRIES : part->total + (uint64_t)glaypaint__i64(all);
    part->total = part->total > MOST_ENTRIES ? MOST_ENTRIES : part->total;
  }
  return true;
}

/* Markup nests a list with an auto repeater in it, and keeps its commas: the walk looks through both. */
static bool walk_list(const GLAYPAINT_Allocator * a, GLAYPAINT_RuleList * l, const GMARK_CSS_Value * v, bool repeated, int depth) {
  if (!v || v->kind == GMARK_CSS_VAL_TOKEN || depth > 16) {
    return true;
  }
  if (v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      if (!walk_list(a, l, &v->children[i], repeated, depth + 1)) {
        return false;
      }
    }
    return true;
  }
  if (!repeated && v->kind == GMARK_CSS_VAL_FUNCTION && v->text.length == 6 && v->text.data && memcmp(v->text.data, "repeat", 6) == 0) {
    const GMARK_CSS_Value * args = v->child_count == 1 && v->children[0].kind == GMARK_CSS_VAL_LIST ? &v->children[0] : v;
    const size_t first = l->count;
    const bool automatic = args->child_count && glaypaint__is_keyword(&args->children[0], "auto");
    for (size_t i = 1; i < args->child_count; i++) {
      if (!walk_list(a, l, &args->children[i], true, depth + 1)) {
        return false;
      }
    }
    if (automatic) {
      l->automatic = true;
      return part_push(a, l, &l->part[1], first, 1);
    }
    return part_push(a, l, &l->part[l->automatic ? 2 : 0], first, args->child_count ? args->children[0].number : 0);
  }
  {
    const size_t first = l->count;
    return list_push(a, l, v) && (repeated || part_push(a, l, &l->part[l->automatic ? 2 : 0], first, 1));
  }
}

GLAYPAINT_Result glaypaint__rule_list_read(const GLAYPAINT_Allocator * a, const GMARK_CSS_Value * value, GLAYPAINT_RuleList * out) {
  memset(out, 0, sizeof *out);
  return walk_list(a, out, value, false, 0) ? GLAYPAINT_OK : GLAYPAINT_ERR_OOM;
}

void glaypaint__rule_list_free(const GLAYPAINT_Allocator * a, GLAYPAINT_RuleList * list) {
  a->free_fn(a->ctx, list->values);
  for (int i = 0; i < 3; i++) {
    a->free_fn(a->ctx, list->part[i].at);
  }
  memset(list, 0, sizeof *list);
}

/* Entry `i` of a part, which repeats as a whole. */
static const GMARK_CSS_Value * part_at(const GLAYPAINT_RuleList * l, const GLAYPAINT_RulePart * part, uint64_t i) {
  size_t low = 0, high = part->count;
  if (!part->total) {
    return NULL;
  }
  i %= part->total;
  while (high - low > 1) {
    const size_t mid = low + (high - low) / 2;
    if (part->at[mid].start <= i) {
      low = mid;
    }
    else {
      high = mid;
    }
  }
  return l->values[part->at[low].first + (size_t)((i - part->at[low].start) % part->at[low].n)];
}

const GMARK_CSS_Value * glaypaint__rule_list_at(const GLAYPAINT_RuleList * list, size_t index, size_t gaps) {
  const uint64_t leading = list->part[0].total, after = list->part[2].total;
  uint64_t trailing;
  if (!list->automatic || index < leading) {
    return part_at(list, &list->part[0], index);
  }
  /* The last gaps take the entries after the repeater, but for the ones the entries before it have; where too few are
     left the entries are taken from the first. */
  trailing = gaps > after ? gaps - after : 0;
  trailing = trailing < leading ? leading : trailing;
  return index >= trailing ? part_at(list, &list->part[2], index - trailing) : part_at(list, &list->part[1], index - leading);
}

const GMARK_CSS_Value * glaypaint__rule_value(const GLAYPAINT_RuleList * list, const GLAY_FragmentGaps * gaps, GLAY_GapAxis axis, size_t index) {
  const GLAY_Gap * gap = &gaps->gaps[axis][index];
  return glaypaint__rule_list_at(list, gap->number, gap->among ? gap->among : gaps->total[axis]);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The stretches                                                                                                     */
/* ---------------------------------------------------------------------------------------------------------------- */

/* What segment `at` of a gap has beside it. */
static unsigned flags_at(const GLAY_Gap * gap, size_t at) {
  size_t low = 0, high = gap->run_count;
  while (high - low > 1) {
    const size_t mid = low + (high - low) / 2;
    if (gap->runs[mid - 1].end <= at) {
      low = mid;
    }
    else {
      high = mid;
    }
  }
  return gap->runs[low].flags;
}

/* The gaps of a grid lanes container's stacking axis, each in one track: `rule-visibility-items` has "no effect" on them. */
static bool within_track(const GLAYPAINT_RuleInput * in, int axis) {
  return in->gaps->container == GLAY_GAPS_LANES && axis == (int)in->gaps->stacking;
}

static GLAYPAINT_RuleBreak used_break(const GLAYPAINT_RuleInput * in, int axis) {
  if (in->spec[axis].brk == GLAYPAINT_BREAK_NORMAL && in->gaps->container == GLAY_GAPS_MULTICOL) {
    return axis == GLAY_GAP_COLUMN ? GLAYPAINT_BREAK_INTERSECTION : GLAYPAINT_BREAK_NONE;
  }
  return in->spec[axis].brk;
}

/* Whether a rule is painted beside `flags`: whether its color or style shows is another matter. */
static bool painted(const GLAYPAINT_RuleInput * in, int axis, unsigned flags) {
  GLAYPAINT_RuleItems items = in->spec[axis].items;
  if (in->gaps->container == GLAY_GAPS_FLEX || within_track(in, axis)) {
    return true; /* `rule-visibility-items` does not apply, and no item lies across a gap */
  }
  if ((flags & GLAY_GAP_CROSSED) && used_break(in, axis) != GLAYPAINT_BREAK_NONE) {
    return false;
  }
  if (in->gaps->container == GLAY_GAPS_LANES && items != GLAYPAINT_ITEMS_AROUND) {
    return true; /* `between` is by position there: stretch() cuts to where both sides have items */
  }
  if (items == GLAYPAINT_ITEMS_NORMAL) {
    items = in->gaps->container == GLAY_GAPS_MULTICOL && axis == GLAY_GAP_COLUMN ? GLAYPAINT_ITEMS_BETWEEN : GLAYPAINT_ITEMS_ALL;
  }
  switch (items) {
    case GLAYPAINT_ITEMS_AROUND:
      return (flags & (GLAY_GAP_BEFORE | GLAY_GAP_AFTER)) != 0;
    case GLAYPAINT_ITEMS_BETWEEN:
      return (flags & GLAY_GAP_BEFORE) && (flags & GLAY_GAP_AFTER);
    default:
      return true;
  }
}

/* Whether items on both sides of junction `k` of gap `index` lie across every gap that meets it there: the rule then has
   nothing to break at. */
static bool flanked(const GLAYPAINT_RuleInput * in, int axis, size_t index, size_t k) {
  const size_t crossing = in->gaps->gaps[axis][index].junctions[k].crossing;
  if (crossing == GLAY_GAP_NONE || in->gaps->container == GLAY_GAPS_LANES) {
    return false; /* (between flex lines, or the tracks of grid lanes: the gap that meets it has no item across it) */
  }
  const GLAY_Gap * other = &in->gaps->gaps[1 - axis][crossing];
  return (flags_at(other, index) & GLAY_GAP_CROSSED) && (flags_at(other, index + 1) & GLAY_GAP_CROSSED);
}

/* Where an end of a stretch lies, moved by its inset. `end` is 0 for the stretch's start and 1 for its end, which is at
   the end (the start) of segment `at`. */
static GLAYPAINT_Result endpoint(const GLAYPAINT_RuleInput * in, int axis, size_t index, size_t at, int end, double * out) {
  const GLAY_Gap * gap = &in->gaps->gaps[axis][index];
  const bool outer = end ? at == gap->junction_count : at == 0;
  const GLAY_GapJunction * j = outer ? (end ? &gap->after : &gap->before) : &gap->junctions[end ? at : at - 1];
  const double low = glay_unit_to_px(j->start), high = glay_unit_to_px(j->end), across = high - low;
  const double edge = end ? low : high;
  bool junction, joined;
  double inset = 0, crossing = 0;
  if (outer) {
    junction = j->crossing != GLAY_GAP_NONE; /* a flex line's end, and a rule runs all along the gap that touches it */
  }
  else {
    /* Another segment that is painted touches the junction: this gap's own past it, or one of the gap that crosses.
       What spans the columns of a multi-column container is no gap. */
    /* In grid lanes a junction is where the gutters of the tracks beside are, or would be, and stays one whatever is
       painted past it. */
    junction = in->gaps->container == GLAY_GAPS_LANES || painted(in, axis, flags_at(gap, end ? at + 1 : at - 1)) ||
               (j->crossing == GLAY_GAP_NONE && in->gaps->container != GLAY_GAPS_MULTICOL);
    if (!junction && j->crossing != GLAY_GAP_NONE) {
      const GLAY_Gap * other = &in->gaps->gaps[1 - axis][j->crossing];
      junction = painted(in, 1 - axis, flags_at(other, index)) || painted(in, 1 - axis, flags_at(other, index + 1));
    }
  }
  if (j->crossing != GLAY_GAP_NONE) {
    crossing = in->spec[1 - axis].width[j->crossing];
  }
  if (j->beside != GLAY_GAP_NONE && in->spec[1 - axis].width[j->beside] > crossing) {
    crossing = in->spec[1 - axis].width[j->beside]; /* two tracks of grid lanes, each with a rule there: the wider is covered */
  }
  joined = glaypaint__is_keyword(in->spec[axis].inset[junction][end], "overlap-join");
  if (joined) {
    /* To the middle of the junction, and on over half of the rule that crosses there. */
    inset = junction ? -(across + crossing) / 2 : 0;
  }
  else if (!glaypaint__read_length(in->spec[axis].inset[junction][end], in->zoom, across, &inset)) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  *out = end ? edge - inset : edge + inset;
  return GLAYPAINT_OK;
}

static GLAYPAINT_Result stretch(const GLAYPAINT_RuleInput * in, int axis, size_t index, size_t first, size_t last,
    uint64_t limit, uint64_t * work, GLAYPAINT_RuleStretchFn fn, void * ctx) {
  const GLAY_Gap * gap = &in->gaps->gaps[axis][index];
  const GLAYPAINT_RuleItems items = in->spec[axis].items;
  double start = 0, end = 0;
  GLAYPAINT_Result r;
  if ((r = endpoint(in, axis, index, first, 0, &start)) != GLAYPAINT_OK || (r = endpoint(in, axis, index, last, 1, &end)) != GLAYPAINT_OK) {
    return r;
  }
  if (in->gaps->container != GLAY_GAPS_LANES || within_track(in, axis) || items != GLAYPAINT_ITEMS_BETWEEN) {
    return end > start ? fn(ctx, start, end) : GLAYPAINT_OK;
  }
  /* The grid axis of grid lanes: "only at positions along the gap" where an item is on each side (CSS Gap Decorations
     1, "between"). */
  const GLAY_GapStretch * at = gap->both;
  const size_t count = gap->both_count;
  size_t low = 0, high = count;
  while (low < high) { /* the first that ends past the start */
    const size_t mid = low + (high - low) / 2;
    if (glay_unit_to_px(at[mid].end) <= start) {
      low = mid + 1;
    }
    else {
      high = mid;
    }
  }
  for (size_t i = low; i < count && glay_unit_to_px(at[i].start) < end; i++) {
    const double from = glay_unit_to_px(at[i].start), to = glay_unit_to_px(at[i].end);
    const double a = from > start ? from : start, b = to < end ? to : end;
    if (++*work > limit) {
      return GLAYPAINT_ERR_LIMIT;
    }
    if (b > a && (r = fn(ctx, a, b)) != GLAYPAINT_OK) {
      return r;
    }
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__rule_stretches(const GLAYPAINT_RuleInput * in, GLAY_GapAxis axis, size_t index, uint64_t limit,
    uint64_t * work, GLAYPAINT_RuleStretchFn fn, void * ctx) {
  const GLAY_Gap * gap = &in->gaps->gaps[axis][index];
  const bool broken = used_break(in, axis) == GLAYPAINT_BREAK_INTERSECTION;
  size_t at = 0, open = 0;
  bool drawing = false;
  GLAYPAINT_Result r;
  for (size_t i = 0; i < gap->run_count; i++) {
    const size_t end = gap->runs[i].end;
    if (++*work > limit) {
      return GLAYPAINT_ERR_LIMIT;
    }
    if (!painted(in, axis, gap->runs[i].flags)) {
      if (drawing && (r = stretch(in, axis, index, open, at - 1, limit, work, fn, ctx)) != GLAYPAINT_OK) {
        return r;
      }
      drawing = false;
      at = end;
      continue;
    }
    if (!drawing) {
      open = at++;
      drawing = true;
    }
    for (; broken && at < end; at++) {
      if (++*work > limit) {
        return GLAYPAINT_ERR_LIMIT;
      }
      if (!flanked(in, axis, index, at - 1)) {
        if ((r = stretch(in, axis, index, open, at - 1, limit, work, fn, ctx)) != GLAYPAINT_OK) {
          return r;
        }
        open = at;
      }
    }
    at = end;
  }
  return drawing ? stretch(in, axis, index, open, at - 1, limit, work, fn, ctx) : GLAYPAINT_OK;
}
