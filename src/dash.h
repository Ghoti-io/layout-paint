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
 * How dots and dashes are laid out along a border: geometry only, with no scene and no style. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_DASH_H
#define GHOTI_IO_GLAYPAINT_DASH_H

#include <ghoti.io/layout-paint/macros.h>

#include <stdbool.h>
#include <stddef.h>

/** How a line of dots or dashes is laid out. */
typedef struct GLAYPAINT_DashPlan {
  bool solid;  ///< No room for the pattern: the line is drawn whole.
  bool square; ///< Dots too thin to be round: squares as wide as the line, set on whole pixels (a dotted border of 3 pixels or less).
  double dash; ///< The length of a dash; 0 for a dot (a zero length dash under a round cap).
  double gap;  ///< From the end of a dash to the start of the next; for a dot, from one center to the next.
  double offset; ///< Where in the pattern the line starts (the contour of a shaped corner starts with a gap).
  const double * each; ///< When not NULL, the lengths of every dash and gap along the line in turn, which `dash` and `gap` then only sum up.
  size_t count;        ///< The lengths `each` holds.
} GLAYPAINT_DashPlan;

/**
 * @brief The dots or dashes of a border side `width` thick along a line of `length` device pixels (CSS Backgrounds 3,
 *   "border-style": the text asks for round dots and short segments and leaves the spacing to the user agent).
 *
 * The layout is Chromium's, which the case set shows Firefox shares for dots (tools/pixels/rulings.tsv): a dot is as wide
 * as the border and its centers are about two widths apart; a dash is twice the width (three times under 3 device pixels)
 * and its gap is the width (twice under 3). The gap is then stretched or shrunk so that a whole number of dashes fills the
 * line exactly: of the count that fits and one more, the one whose gap is nearer the wanted gap wins, and a tie takes the
 * smaller gap. A line no longer than two dashes is solid. One with room for two dashes but not for the whole gap has the
 * dashes and the gap shorter in proportion. Round dots end a hundredth of a pixel short of fitting for every gap. An open line of them has one
 * dot, at its start, where its length is under the width, and is solid with round ends where it is just the width.
 *
 * Dots of 3 device pixels or less are square, as wide as the border and as far apart as they are wide, and are measured along the
 * whole length of the line, from one end of it to the other (`square` is then set, and glaypaint__dash_square_dot() says where each
 * is on an open line). Along a closed line they keep that distance and are not fitted to it.
 *
 * @param dotted Dots, not dashes.
 * @param width The border's width in device pixels, positive.
 * @param length For dashes, and for square dots, the length of the line; for round dots the distance between the centers of the
 *   first and the last.
 * @param closed The line is a closed path (a border along a radius): as many gaps as dashes, not one fewer.
 */
GLAYPAINT_DashPlan glaypaint__dash_plan(bool dotted, double width, double length, bool closed);

/** @brief Whether a border side is of square dots: dotted, and 3 device pixels thick or less. */
bool glaypaint__dash_square(bool dotted, double width);

/**
 * @brief Where square dot `k` of an open line is. Every dot is on whole pixels, and there is one at either end. The gaps are as wide as
 *   the dots, but the first and the last, which share what the length has over or misses.
 *
 * @param width The border's width: 1, 2 or 3 device pixels.
 * @param length The length of the line in whole device pixels, over two widths.
 * @param k Which dot, from 0.
 * @param[out] at Where it starts.
 * @param[out] size How long it is.
 * @return Whether there is such a dot.
 */
bool glaypaint__dash_square_dot(double width, double length, size_t k, double * at, double * size);

/**
 * @brief The length of a round corner's quarter ellipse along chords whose middles are within `tolerance` of the curve on either
 *   axis. Chromium lays dashes out along chords of half a pixel, which come out up to half a pixel shorter than the curve.
 *
 * @param rx The horizontal radius of the line, positive.
 * @param ry The vertical one.
 * @param tolerance How far off the curve a chord may be, positive.
 */
double glaypaint__dash_corner_length(double rx, double ry, double tolerance);

#endif // GHOTI_IO_GLAYPAINT_DASH_H
