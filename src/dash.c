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

#include <ghoti.io/layout-paint/macros.h>

#include "dash.h"

#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>

#include <stddef.h>

bool glaypaint__dash_square(bool dotted, double width) {
  return dotted && width <= 3;
}

GLAYPAINT_DashPlan glaypaint__dash_plan(bool dotted, double width, double length, bool closed) {
  GLAYPAINT_DashPlan plan = {false, false, 0, 0, 0, NULL, 0};
  double dash, gap;
  if (glaypaint__dash_square(dotted, width)) {
    plan.square = true;
    dotted = false;
    dash = gap = width;
    if (closed && length > 2 * dash) { /* the pinned Chromium does not fit these to a closed line: the last may touch the first */
      plan.dash = dash;
      plan.gap = gap;
      return plan;
    }
  }
  else if (dotted) {
    dash = 0;
    gap = 2 * width;
  }
  else {
    dash = width * (width >= 3 ? 2.0 : 3.0);
    gap = width * (width >= 3 ? 1.0 : 2.0);
  }
  if (dotted && !closed && length < width - 1.0e-9) { /* one dot, where the line starts */
    plan.gap = 2 * width;
    return plan;
  }
  if (dotted && !closed ? length <= width + 1.0e-9 : length <= (dotted ? width : dash) * 2 || (plan.square && dash > 2 && length < 8)) {
    plan.square = false;
    plan.solid = true;
    return plan;
  }
  if (!plan.square && !dotted && !closed && length < 2 * dash + gap) { /* two dashes and the gap between them, all as much shorter */
    plan.dash = dash * length / (2 * dash + gap);
    plan.gap = gap * length / (2 * dash + gap);
    return plan;
  }
  {
    /* Of the whole number of dashes that fits and the next one, the one whose gap is nearer the wanted gap. */
    double available = closed ? length : length + gap;
    double fit = gmath_floor(available / (dash + gap)), more = fit + 1;
    double fit_gaps = closed ? fit : fit - 1, more_gaps = closed ? more : more - 1;
    double fit_gap = fit_gaps > 0 ? (length - fit * dash) / fit_gaps : 1.0e300;
    double more_gap = more_gaps > 0 ? (length - more * dash) / more_gaps : 1.0e300;
    double d_fit = fit_gap - gap, d_more = more_gap - gap;
    if (d_fit < 0) d_fit = -d_fit;
    if (d_more < 0) d_more = -d_more;
    plan.dash = dash;
    plan.gap = more_gap <= 0 || d_fit < d_more ? fit_gap : more_gap;
  }
  if (dotted) {
    plan.gap -= 0.01; /* the pinned Chromium's, seen in how far apart the dots are */
  }
  return plan;
}

bool glaypaint__dash_square_dot(double width, double length, size_t k, double * at, double * size) {
  /* So many gaps as wide as a dot is as fits best, and what is over or missing shared by the first and the last of them. */
  const double period = 2 * width, free = length - width;
  double gaps = gmath_floor(free / period + 0.5), over = free - gaps * period, first;
  *size = width;
  if (width > 2 && over <= -width) { /* half a period off, at three pixels: the dots at both ends are a pixel longer as well */
    gaps--;
    *size = k == 0 || (double)k == gaps ? width + 1 : width;
    over = 2;
  }
  first = over < 0 ? gmath_floor(over / 2) : gmath_ceil(over / 2);
  *at = k == 0 ? 0 : (double)k == gaps ? length - *size : (double)k * period + first;
  return (double)k <= gaps;
}

/** The point of a quarter ellipse with these radii at `t`, as a rational quadratic: from the end of the vertical radius to that of the horizontal one. */
static void corner_point(double rx, double ry, double t, double out[2]) {
  double a = (1 - t) * (1 - t), b = 1.4142135623730951 * t * (1 - t), c = t * t; /* the middle weight is the cosine of 45 degrees */
  out[0] = rx * (b + c) / (a + b + c);
  out[1] = ry * (a + b) / (a + b + c);
}

/** The length of the chords from `t0` to `t1`: halved until the curve's middle is within `tol` of the chord's on both axes. */
static double corner_chords(double rx, double ry, double tol, double t0, double t1, int depth) {
  double a[2], b[2], m[2], dx, dy, t = (t0 + t1) / 2;
  corner_point(rx, ry, t0, a);
  corner_point(rx, ry, t1, b);
  corner_point(rx, ry, t, m);
  dx = m[0] - (a[0] + b[0]) / 2;
  dy = m[1] - (a[1] + b[1]) / 2;
  if (depth < 16 && (dx > tol || dx < -tol || dy > tol || dy < -tol)) {
    return corner_chords(rx, ry, tol, t0, t, depth + 1) + corner_chords(rx, ry, tol, t, t1, depth + 1);
  }
  return gmath_hypot(b[0] - a[0], b[1] - a[1]);
}

double glaypaint__dash_corner_length(double rx, double ry, double tolerance) {
  return corner_chords(rx, ry, tolerance, 0, 1, 0);
}
