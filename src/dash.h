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

/** How a line of dots or dashes is laid out. */
typedef struct GLAYPAINT_DashPlan {
  bool solid;  ///< No room for the pattern: the line is drawn whole.
  bool square; ///< Dots too thin to be round: squares as wide as the line, set on whole pixels (a dotted border of 3 pixels or less).
  double dash; ///< The length of a dash; 0 for a dot (a zero length dash under a round cap).
  double gap;  ///< From the end of a dash to the start of the next; for a dot, from one center to the next.
  double offset; ///< Where in the pattern the line starts (the contour of a shaped corner starts with a gap).
} GLAYPAINT_DashPlan;

/**
 * @brief The dots or dashes of a border side `width` thick along a line of `length` device pixels (CSS Backgrounds 3,
 *   "border-style": the text asks for round dots and short segments and leaves the spacing to the user agent).
 *
 * The layout is Chromium's, which the case set shows Firefox shares for dots (tools/pixels/rulings.tsv): a dot is as wide
 * as the border and its centers are about two widths apart; a dash is twice the width (three times under 3 device pixels)
 * and its gap is the width (twice under 3). The gap is then stretched or shrunk so that a whole number of dashes fills the
 * line exactly: of the count that fits and one more, the one whose gap is nearer the wanted gap wins, and a tie takes the
 * smaller gap. A line no longer than two dashes is solid.
 *
 * Dots of 3 device pixels or less are square, as wide as the border and as far apart as they are wide, and are measured along the
 * whole length of the line, from one end of it to the other (`square` is then set).
 *
 * @param dotted Dots, not dashes.
 * @param width The border's width in device pixels, positive.
 * @param length For dashes, and for square dots, the length of the line; for round dots the distance between the centers of the
 *   first and the last.
 * @param closed The line is a closed path (a border along a radius): as many gaps as dashes, not one fewer.
 */
bool glaypaint__dash_square(bool dotted, double width);
GLAYPAINT_DashPlan glaypaint__dash_plan(bool dotted, double width, double length, bool closed);

#endif // GHOTI_IO_GLAYPAINT_DASH_H
