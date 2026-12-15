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

#include "contour.h"

#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>

#include <stddef.h>
#include <stdbool.h>

#define PI_2 1.5707963267948966
#define INF_K 1e300

static double dclamp(double v, double lo, double hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

static void unit(double v[2]) {
  double l = gmath_hypot(v[0], v[1]);
  if (l > 0) {
    v[0] /= l;
    v[1] /= l;
  }
}

/** Intersect the lines (p, p + d) and (q, q + e); false when they are parallel. */
static bool meet(const double p[2], const double d[2], const double q[2], const double e[2], double out[2]) {
  double det = d[0] * e[1] - d[1] * e[0], t;
  if (det > -1e-12 && det < 1e-12) {
    return false;
  }
  t = ((q[0] - p[0]) * e[1] - (q[1] - p[1]) * e[0]) / det;
  out[0] = p[0] + d[0] * t;
  out[1] = p[1] + d[1] * t;
  return true;
}

/** Append the part of the segment p to q that lies in a >= wx and b >= wy. */
static size_t clip_segment(const double p[2], const double q[2], double wx, double wy, double (*out)[2], size_t n) {
  double t0 = 0, t1 = 1, d[2] = {q[0] - p[0], q[1] - p[1]}, lo[2] = {wx, wy};
  for (int k = 0; k < 2; k++) {
    if (d[k] == 0) {
      if (p[k] < lo[k]) {
        return n;
      }
      continue;
    }
    {
      double t = (lo[k] - p[k]) / d[k];
      if (d[k] > 0) {
        if (t > t0) t0 = t;
      }
      else if (t < t1) {
        t1 = t;
      }
    }
  }
  if (t0 > t1) {
    return n;
  }
  {
    double a[2] = {p[0] + d[0] * t0, p[1] + d[1] * t0}, b[2] = {p[0] + d[0] * t1, p[1] + d[1] * t1};
    double dx = n ? out[n - 1][0] - a[0] : 1, dy = n ? out[n - 1][1] - a[1] : 1;
    if (!n || dx * dx + dy * dy > 1e-18) {
      out[n][0] = a[0];
      out[n][1] = a[1];
      n++;
    }
    out[n][0] = b[0];
    out[n][1] = b[1];
    return n + 1;
  }
}

size_t glaypaint__corner_points(double K, double sr, double er, double wx, double wy, double (*out)[2]) {
  double raw[2 * GLAYPAINT_CONTOUR_MAX + 8][2], adjS[2], adjE[2], sN[2], eN[2];
  size_t m = 0, n = 0;
  double hc, cp, d, scp, ecp;
  if (sr <= 0 || er <= 0 || K >= INF_K) { /* square: the corner of the box itself */
    out[0][0] = wx;
    out[0][1] = wy;
    return 1;
  }
  if (K <= -INF_K) {
    hc = 0;
  }
  else {
    double conv = gmath_pow(0.5, 1.0 / gmath_pow(2.0, K < 0 ? -K : K));
    hc = K < 0 ? 1 - conv : conv;
  }
  cp = dclamp(1.0 / (1.4142135623730951 - 1.0) * hc - 0.7071067811865476, 0, 1);
  d = dclamp(wy - wx, -sr, er);
  if (K <= 0 && (d == -sr || d == er)) {
    out[0][0] = wx;
    out[0][1] = wy;
    return 1;
  }
  scp = ecp = cp;
  if (d != 0) {
    double s = gmath_sqrt(dclamp(sr * sr + er * er - d * d, 0, 1e300));
    double X = er * d + sr * s, Y = -sr * d + er * s, bcp = sr * Y / (sr * Y + er * X);
    scp = K < 0 ? bcp * (2 * cp) : 1 - (1 - bcp) * (2 * (1 - cp));
    ecp = 2 * cp - scp;
  }
  {
    double us[2] = {(1 - scp) * sr, scp * er}, ue[2] = {ecp * sr, (1 - ecp) * er};
    unit(us);
    unit(ue);
    sN[0] = us[1]; sN[1] = us[0];
    eN[0] = ue[1]; eN[1] = ue[0];
  }
  adjS[0] = sN[0] * wx;      adjS[1] = er + sN[1] * wx;
  adjE[0] = sr + eN[0] * wy; adjE[1] = eN[1] * wy;
  {
    double h = adjE[0] - adjS[0];
    double outer[2] = {adjE[0] - h, adjE[1]}, center[2] = {adjS[0] + h, adjS[1]};
    /* The polyline from the start (on the vertical edge) to the end (on the horizontal one). */
    raw[m][0] = adjS[0]; raw[m][1] = adjS[1]; m++;
    if (K <= -INF_K) {
      raw[m][0] = center[0]; raw[m][1] = center[1]; m++;
    }
    else if (K > 0 || K <= -1) {
      double nn = gmath_pow(2.0, K < 0 ? -K : K), e = 2.0 / nn, r = sr > er ? sr : er;
      const double * cc = K < 0 ? outer : center;
      double step = 2.0 * gmath_sqrt(2.0 / 256.0 / r);
      size_t segs = (size_t)(PI_2 / step) + 1;
      if (nn > 2) {
        segs *= 2;
      }
      if (segs < 8) segs = 8;
      if (segs > GLAYPAINT_CONTOUR_MAX) segs = GLAYPAINT_CONTOUR_MAX;
      for (size_t i = 1; i < segs; i++) {
        double t = PI_2 * (double)i / (double)segs;
        double x = gmath_pow(gmath_sin(t), e), y = gmath_pow(gmath_cos(t), e);
        raw[m][0] = cc[0] + (adjE[0] - cc[0]) * x + (adjS[0] - cc[0]) * y;
        raw[m][1] = cc[1] + (adjE[1] - cc[1]) * x + (adjS[1] - cc[1]) * y;
        m++;
      }
    }
    else if (K > -1 && K < 0) {
      double sT[2] = {sN[1], -sN[0]}, eT[2] = {-eN[1], eN[0]}, ti[2];
      if (meet(adjS, sT, adjE, eT, ti)) {
        size_t segs = 32;
        for (size_t i = 1; i < segs; i++) {
          double t = (double)i / (double)segs;
          double x = 1 - gmath_sqrt(1 - t), y = 1 - gmath_sqrt(t);
          raw[m][0] = ti[0] + (adjE[0] - ti[0]) * x + (adjS[0] - ti[0]) * y;
          raw[m][1] = ti[1] + (adjE[1] - ti[1]) * x + (adjS[1] - ti[1]) * y;
          m++;
        }
      }
    }
    raw[m][0] = adjE[0]; raw[m][1] = adjE[1]; m++;
  }
  /* Keep what is inside the box (a >= wx, b >= wy), walking from the horizontal edge to the vertical one. */
  for (size_t i = m - 1; i > 0; i--) {
    n = clip_segment(raw[i], raw[i - 1], wx, wy, out, n);
  }
  if (n == 0) {
    out[0][0] = wx;
    out[0][1] = wy;
    return 1;
  }
  if (out[0][1] > wy + 1e-9) { /* a box grown past the corner it was cut from: the edge runs straight to the curve */
    for (size_t i = n; i > 0; i--) {
      out[i][0] = out[i - 1][0];
      out[i][1] = out[i - 1][1];
    }
    out[0][1] = wy;
    n++;
  }
  if (out[n - 1][0] > wx + 1e-9) {
    out[n][0] = wx;
    out[n][1] = out[n - 1][1];
    n++;
  }
  return n;
}

GSHGEOM_Result glaypaint__path_add_shaped(GSHGEOM_Path * path, double x, double y, double w, double h, const GSHGEOM_Corner c[4],
    const double k[4], const double ax[4], const double ay[4]) {
  /* The corner of the box, and the signs toward the horizontal and the vertical edge. */
  const double cx[4] = {x, x + w, x + w, x}, cy[4] = {y, y, y + h, y + h};
  const double sx[4] = {1, -1, -1, 1}, sy[4] = {1, 1, -1, -1};
  bool first = true;
  for (int i = 0; i < 4; i++) {
    double pts[2 * GLAYPAINT_CONTOUR_MAX + 12][2];
    /* The box a corner was cut from, and how far inside it the current box's corner lies. */
    size_t n = glaypaint__corner_points(k[i], c[i].rx, c[i].ry, sx[i] * (cx[i] - ax[i]), sy[i] * (cy[i] - ay[i]), pts);
    /* The points run from the horizontal edge to the vertical one; clockwise the top-left and bottom-right corners are
       entered from the vertical one. */
    bool reverse = i == 0 || i == 2;
    for (size_t j = 0; j < n; j++) {
      const double * p = pts[reverse ? n - 1 - j : j];
      GSHGEOM_Point q = {ax[i] + sx[i] * p[0], ay[i] + sy[i] * p[1], 0};
      GSHGEOM_Result r = first ? gshgeom_path_move_to(path, q) : gshgeom_path_line_to(path, q);
      first = false;
      if (r != GSHGEOM_OK) {
        return r;
      }
    }
  }
  return gshgeom_path_close(path);
}

/* The hull of a corner (CSS Borders 4, "normalized inner corner hull"), mapped into the box and scaled about the box's corner by `f`. */
static size_t hull(double K, double cx, double cy, double sx, double sy, double rx, double ry, double f, double (*out)[2]) {
  double u[5][2];
  size_t n;
  if (K >= 0) {
    static const double tri[3][2] = {{1, 1}, {1, 0}, {0, 1}};
    for (size_t i = 0; i < 3; i++) {
      u[i][0] = tri[i][0];
      u[i][1] = tri[i][1];
    }
    n = 3;
  }
  else {
    double h2 = K <= -INF_K ? 0 : 2 * (1 - gmath_pow(0.5, 1.0 / gmath_pow(2.0, -K)));
    static const double base[5][2] = {{1, 1}, {1, 0}, {0, 0}, {0, 0}, {0, 1}};
    for (size_t i = 0; i < 5; i++) {
      u[i][0] = base[i][0];
      u[i][1] = base[i][1];
    }
    u[2][0] = h2; /* where the tangent at the half corner meets the two edges */
    u[3][1] = h2;
    n = 5;
  }
  for (size_t i = 0; i < n; i++) {
    out[i][0] = cx + sx * rx * f * (1 - u[i][1]);
    out[i][1] = cy + sy * ry * f * (1 - u[i][0]);
  }
  return n;
}

/** Whether the convex polygons overlap by more than touching (a separating axis among their edge normals). */
static bool overlap(double (*a)[2], size_t na, double (*b)[2], size_t nb) {
  double (*poly[2])[2] = {a, b};
  size_t cnt[2] = {na, nb};
  for (int w = 0; w < 2; w++) {
    for (size_t i = 0; i < cnt[w]; i++) {
      size_t j = (i + 1) % cnt[w];
      double nx = poly[w][j][1] - poly[w][i][1], ny = -(poly[w][j][0] - poly[w][i][0]);
      double min0 = 1e300, max0 = -1e300, min1 = 1e300, max1 = -1e300;
      for (size_t k = 0; k < na; k++) {
        double d = a[k][0] * nx + a[k][1] * ny;
        min0 = d < min0 ? d : min0;
        max0 = d > max0 ? d : max0;
      }
      for (size_t k = 0; k < nb; k++) {
        double d = b[k][0] * nx + b[k][1] * ny;
        min1 = d < min1 ? d : min1;
        max1 = d > max1 ? d : max1;
      }
      {
        double len = gmath_hypot(nx, ny), eps = 1e-9 * (len > 0 ? len : 1);
        if (max0 <= min1 + eps || max1 <= min0 + eps) {
          return false;
        }
      }
    }
  }
  return true;
}

static double pair_scale(double K0, double K1, double c0x, double c0y, double s0x, double s0y, double r0x, double r0y, double c1x,
    double c1y, double s1x, double s1y, double r1x, double r1y) {
  double a[5][2], b[5][2], lo = 0, hi = 1;
  size_t na, nb;
  na = hull(K0, c0x, c0y, s0x, s0y, r0x, r0y, 1, a);
  nb = hull(K1, c1x, c1y, s1x, s1y, r1x, r1y, 1, b);
  if (!overlap(a, na, b, nb)) {
    return 1;
  }
  for (int i = 0; i < 50; i++) {
    double mid = (lo + hi) / 2;
    na = hull(K0, c0x, c0y, s0x, s0y, r0x, r0y, mid, a);
    nb = hull(K1, c1x, c1y, s1x, s1y, r1x, r1y, mid, b);
    if (overlap(a, na, b, nb)) {
      hi = mid;
    }
    else {
      lo = mid;
    }
  }
  return lo;
}

double glaypaint__opposite_scale(double w, double h, const GSHGEOM_Corner c[4], const double k[4]) {
  double a, b;
  if (!(k[0] < 0 || k[1] < 0 || k[2] < 0 || k[3] < 0)) {
    return 1;
  }
  a = pair_scale(k[0], k[2], 0, 0, 1, 1, c[0].rx, c[0].ry, w, h, -1, -1, c[2].rx, c[2].ry);
  b = pair_scale(k[1], k[3], w, 0, -1, 1, c[1].rx, c[1].ry, 0, h, 1, -1, c[3].rx, c[3].ry);
  return a < b ? a : b;
}
