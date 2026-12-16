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

#include <stddef.h>

bool glaypaint__dash_square(bool dotted, double width) {
  return dotted && width <= 3;
}

GLAYPAINT_DashPlan glaypaint__dash_plan(bool dotted, double width, double length, bool closed) {
  GLAYPAINT_DashPlan plan = {false, false, 0, 0, 0};
  double dash, gap;
  if (glaypaint__dash_square(dotted, width)) {
    plan.square = true;
    dotted = false;
    dash = gap = width;
  }
  else if (dotted) {
    dash = 0;
    gap = 2 * width;
  }
  else {
    dash = width * (width >= 3 ? 2.0 : 3.0);
    gap = width * (width >= 3 ? 1.0 : 2.0);
  }
  if (length <= (dotted ? width : dash) * 2) {
    plan.square = false;
    plan.solid = true;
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
  return plan;
}
