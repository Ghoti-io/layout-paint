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

#include "clipmath.h"

#include <ghoti.io/layout-paint/allocator.h>

#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>

#include <stddef.h>
#include <stdbool.h>
#include <stdlib.h>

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

size_t glaypaint__corner_points(double K, double sr, double er, double wx, double wy, double coverage, double (*out)[2]) {
  double raw[2 * GLAYPAINT_CONTOUR_MAX + 12][2], adjS[2], adjE[2], sN[2], eN[2], miterS[2], miterE[2], cross[2];
  size_t m = 0, n = 0;
  double hc, cp, d, scp, ecp;
  /* The edge's signed insets from the box the corner was cut from, and where the corner they start from lies. A round corner's
     outsets are adjusted as a box shadow's radius is ("adjustedInset", CSS Borders 4, "border contour path"); Chromium, the
     one browser with `corner-shape`, leaves the other shapes' as they are. */
  const double ix = K == 1 && wx < 0 && sr > 0 ? sr - glaypaint__adjusted_radius(coverage, sr, -wx) : wx;
  const double iy = K == 1 && wy < 0 && er > 0 ? er - glaypaint__adjusted_radius(coverage, er, -wy) : wy;
  const double ox = wx - ix, oy = wy - iy;
  const bool grown = ix < 0 || iy < 0;
  bool crossed = false;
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
  d = dclamp(iy - ix, -sr, er);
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
  adjS[0] = sN[0] * ix;      adjS[1] = er + sN[1] * ix;
  adjE[0] = sr + eN[0] * iy; adjE[1] = eN[1] * iy;
  miterS[0] = adjS[0];       miterS[1] = adjS[1];
  miterE[0] = adjE[0];       miterE[1] = adjE[1];
  {
    /* An edge grown outward: the curve's end is carried along its tangent to the new edge ("miterStart", "miterEnd"). */
    double sT[2] = {sN[1], -sN[0]}, eT[2] = {-eN[1], eN[0]};
    const double edge[2] = {ix, iy}, along[2][2] = {{0, 1}, {1, 0}};
    if (ix < 0 && meet(adjS, sT, edge, along[0], miterS) && K >= 0) {
      adjS[0] = miterS[0];
      adjS[1] = miterS[1];
    }
    if (iy < 0 && meet(adjE, eT, edge, along[1], miterE) && K >= 0) {
      adjE[0] = miterE[0];
      adjE[1] = miterE[1];
    }
    /* A concave corner grown far outward: its two straight ends cross before they reach the curve ("selfIntersection"). */
    if (K < 0 && ix < 0 && iy < 0) {
      double sD[2] = {adjS[0] - miterS[0], adjS[1] - miterS[1]}, eD[2] = {adjE[0] - miterE[0], adjE[1] - miterE[1]};
      if (meet(miterS, sD, miterE, eD, cross)) {
        const bool on_s = (cross[0] - miterS[0]) * (cross[0] - adjS[0]) <= 0 && (cross[1] - miterS[1]) * (cross[1] - adjS[1]) <= 0;
        const bool on_e = (cross[0] - miterE[0]) * (cross[0] - adjE[0]) <= 0 && (cross[1] - miterE[1]) * (cross[1] - adjE[1]) <= 0;
        crossed = (-iy >= sr && on_s) || (-ix >= er && on_e);
      }
    }
  }
  if (grown && (!(adjE[0] > adjS[0]) || !(adjS[1] > adjE[1]))) { /* the insets have passed the curve's center */
    out[0][0] = wx;
    out[0][1] = wy;
    return 1;
  }
  {
    double h = adjE[0] - adjS[0];
    double outer[2] = {adjE[0] - h, adjE[1]}, center[2] = {adjS[0] + h, adjS[1]};
    /* The polyline from the start (on the vertical edge) to the end (on the horizontal one). */
    if (miterS[0] != adjS[0] || miterS[1] != adjS[1]) {
      raw[m][0] = miterS[0]; raw[m][1] = miterS[1]; m++;
    }
    if (crossed) {
      raw[m][0] = cross[0]; raw[m][1] = cross[1]; m++;
    }
    else {
      raw[m][0] = adjS[0]; raw[m][1] = adjS[1]; m++;
    }
    if (crossed) {
    }
    else if (K <= -INF_K) {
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
    if (!crossed) {
      raw[m][0] = adjE[0]; raw[m][1] = adjE[1]; m++;
    }
    if (crossed || miterE[0] != adjE[0] || miterE[1] != adjE[1]) {
      raw[m][0] = miterE[0]; raw[m][1] = miterE[1]; m++;
    }
  }
  for (size_t i = 0; i < m; i++) { /* into the frame of the box the corner was cut from */
    raw[i][0] += ox;
    raw[i][1] += oy;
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

/* The four corners' boundaries in the box's own coordinates, for corners whose cuts run into each other. */
typedef struct {
  double (*p[4])[2]; /* from the end on the horizontal edge to the end on the vertical one */
  size_t n[4];
} Corners;

/** The y of corner `i`'s boundary in the column `at`, as the line through the ends of the segment that holds `mid`; false
 * where the corner cuts nothing in that column. */
static bool corner_line(const Corners * s, int i, double mid, double at, double * y) {
  for (size_t j = 0; j + 1 < s->n[i]; j++) {
    const double * a = s->p[i][j], * b = s->p[i][j + 1];
    if ((a[0] - mid) * (b[0] - mid) < 0) {
      *y = a[1] + (b[1] - a[1]) * (at - a[0]) / (b[0] - a[0]);
      return true;
    }
  }
  return false;
}

/** The rect's edge and the two corners that cut down from it (or up), as lines over the column (l, r). */
static void side_lines(const Corners * s, int first, int second, double edge, double l, double r, double out[3][2], bool cut[2]) {
  double mid = (l + r) / 2;
  const int which[2] = {first, second};
  out[0][0] = out[0][1] = edge;
  for (int k = 0; k < 2; k++) {
    cut[k] = corner_line(s, which[k], mid, l, &out[k + 1][0]) && corner_line(s, which[k], mid, r, &out[k + 1][1]);
    if (!cut[k]) {
      out[k + 1][0] = out[k + 1][1] = edge;
    }
  }
}

static int compare_double(const void * a, const void * b) {
  double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y ? 1 : 0;
}

/**
 * Where the cuts of two corners run into each other (the inner edge of a border around concave corners), the outline is not the
 * corners end to end, which would cross itself: it is what is left of the box after every corner has cut it. Each corner cuts
 * a column from the top or the bottom edge, so what is left of a column is one span. `*done` is false, with nothing added,
 * when no two cuts meet.
 */
static GSHGEOM_Result path_add_overlapped(GSHGEOM_Path * path, double x, double y, double w, double h, const Corners * s, bool * done) {
  size_t points = 2, nx = 0, nbreak;
  double * at, (*ring)[2];
  bool meets = false;
  size_t top_count = 0, bottom_count = 0;
  GSHGEOM_Result result = GSHGEOM_OK;
  const GLAYPAINT_Allocator * a_ = glaypaint_allocator_default();
  *done = false;
  for (int i = 0; i < 4; i++) {
    points += s->n[i];
  }
  at = a_->malloc_fn(a_->ctx, 8 * points * sizeof *at);
  ring = a_->malloc_fn(a_->ctx, 32 * points * sizeof *ring);
  if (!at || !ring) {
    a_->free_fn(a_->ctx, at);
    a_->free_fn(a_->ctx, ring);
    return GSHGEOM_ERR_OOM;
  }
  at[nx++] = x;
  at[nx++] = x + w;
  for (int i = 0; i < 4; i++) {
    for (size_t j = 0; j < s->n[i]; j++) {
      double v = s->p[i][j][0];
      if (v > x && v < x + w) {
        at[nx++] = v;
      }
      else if (v < x - 1e-6 || v > x + w + 1e-6) {
        meets = true;
      }
    }
  }
  if (nx > 1) {
    qsort(at, nx, sizeof *at, compare_double);
  }
  nbreak = nx;
  /* The columns: between breakpoints every boundary is straight, so split also where two of them cross. Top points are kept
     at the front of `ring` and bottom points from its middle. */
  for (size_t c = 0; c + 1 < nbreak && result == GSHGEOM_OK; c++) {
    double l = at[c], r = at[c + 1], top[3][2], bottom[3][2], split[20];
    bool tc[2], bc[2];
    size_t ns = 0;
    if (r - l <= 1e-9) {
      continue;
    }
    side_lines(s, 0, 1, y, l, r, top, tc);
    side_lines(s, 3, 2, y + h, l, r, bottom, bc);
    if (r - l > 1e-6 && ((tc[0] && tc[1]) || (bc[0] && bc[1]))) {
      meets = true;
    }
    split[ns++] = 0;
    split[ns++] = 1;
    for (int a = 0; a < 6; a++) {
      for (int b = a + 1; b < 6; b++) {
        const double * p = a < 3 ? top[a] : bottom[a - 3], * q = b < 3 ? top[b] : bottom[b - 3];
        double d0 = p[0] - q[0], d1 = p[1] - q[1];
        if (d0 * d1 < 0) {
          split[ns++] = d0 / (d0 - d1);
        }
      }
    }
    if (ns > 1) {
      qsort(split, ns, sizeof *split, compare_double);
    }
    for (size_t k = 0; k + 1 < ns; k++) {
      double t0 = split[k], t1 = split[k + 1], tm = (t0 + t1) / 2, hi = -1e300, lo = 1e300;
      int it = 0, ib = 0;
      if (t1 - t0 <= 1e-12) {
        continue;
      }
      for (int a = 0; a < 3; a++) {
        double v = top[a][0] + (top[a][1] - top[a][0]) * tm, u = bottom[a][0] + (bottom[a][1] - bottom[a][0]) * tm;
        if (v > hi) { hi = v; it = a; }
        if (u < lo) { lo = u; ib = a; }
      }
      if (lo - hi > 1e-9) {
        const double ts[2] = {t0, t1};
        for (int e = 0; e < 2; e++) {
          ring[top_count][0] = l + (r - l) * ts[e];
          ring[top_count++][1] = top[it][0] + (top[it][1] - top[it][0]) * ts[e];
          ring[16 * points + bottom_count][0] = l + (r - l) * ts[e];
          ring[16 * points + bottom_count++][1] = bottom[ib][0] + (bottom[ib][1] - bottom[ib][0]) * ts[e];
        }
      }
      else {
        if (lo - hi < -1e-6) {
          meets = true;
        }
      }
    }
  }
  /* Emit: a run of columns with something left is one subpath, clockwise. */
  if (meets) {
    size_t start = 0;
    *done = true;
    for (size_t i = 2; i <= top_count && result == GSHGEOM_OK; i += 2) {
      if (i < top_count && ring[i][0] - ring[i - 1][0] <= 1e-9) {
        continue;
      }
      for (size_t j = start; j < i && result == GSHGEOM_OK; j++) {
        GSHGEOM_Point q = {ring[j][0], ring[j][1], 0};
        result = j == start ? gshgeom_path_move_to(path, q) : gshgeom_path_line_to(path, q);
      }
      for (size_t j = i; j > start && result == GSHGEOM_OK; j--) {
        GSHGEOM_Point q = {ring[16 * points + j - 1][0], ring[16 * points + j - 1][1], 0};
        result = gshgeom_path_line_to(path, q);
      }
      if (result == GSHGEOM_OK) {
        result = gshgeom_path_close(path);
      }
      start = i;
    }
  }
  a_->free_fn(a_->ctx, at);
  a_->free_fn(a_->ctx, ring);
  return result;
}

GSHGEOM_Result glaypaint__path_add_shaped(GSHGEOM_Path * path, double x, double y, double w, double h, const GSHGEOM_Corner c[4],
    const double k[4], const double ax[4], const double ay[4]) {
  /* The corner of the box, and the signs toward the horizontal and the vertical edge. */
  const double cx[4] = {x, x + w, x + w, x}, cy[4] = {y, y, y + h, y + h};
  const double sx[4] = {1, -1, -1, 1}, sy[4] = {1, 1, -1, -1};
  const size_t each = 2 * GLAYPAINT_CONTOUR_MAX + 12;
  const GLAYPAINT_Allocator * a_ = glaypaint_allocator_default(); /* as the path itself */
  double (*all)[2] = a_->malloc_fn(a_->ctx, 4 * each * sizeof *all);
  Corners s;
  bool first = true, done = false;
  GSHGEOM_Result r = GSHGEOM_OK;
  if (!all) {
    return GSHGEOM_ERR_OOM;
  }
  for (int i = 0; i < 4; i++) {
    s.p[i] = all + (size_t)i * each;
    /* The box a corner was cut from, and how far inside it the current box's corner lies. */
    const double bw = ax[1] - ax[0], bh = ay[3] - ay[0]; /* the border box, which the anchors are the corners of */
    const double coverage = bw > 0 && bh > 0 ? 2 * dclamp(c[i].rx / bw, 0, c[i].ry / bh) : 2;
    s.n[i] = glaypaint__corner_points(k[i], c[i].rx, c[i].ry, sx[i] * (cx[i] - ax[i]), sy[i] * (cy[i] - ay[i]), coverage, s.p[i]);
    for (size_t j = 0; j < s.n[i]; j++) {
      s.p[i][j][0] = ax[i] + sx[i] * s.p[i][j][0];
      s.p[i][j][1] = ay[i] + sy[i] * s.p[i][j][1];
    }
  }
  if ((k[0] < 1 || k[1] < 1 || k[2] < 1 || k[3] < 1) && w > 0 && h > 0) {
    r = path_add_overlapped(path, x, y, w, h, &s, &done);
  }
  for (int i = 0; !done && r == GSHGEOM_OK && i < 4; i++) {
    /* The points run from the horizontal edge to the vertical one; clockwise the top-left and bottom-right corners are
       entered from the vertical one. */
    bool reverse = i == 0 || i == 2;
    for (size_t j = 0; j < s.n[i] && r == GSHGEOM_OK; j++) {
      const double * p = s.p[i][reverse ? s.n[i] - 1 - j : j];
      GSHGEOM_Point q = {p[0], p[1], 0};
      r = first ? gshgeom_path_move_to(path, q) : gshgeom_path_line_to(path, q);
      first = false;
    }
  }
  if (!done && r == GSHGEOM_OK) {
    r = gshgeom_path_close(path);
  }
  a_->free_fn(a_->ctx, all);
  return r;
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
  bool axes = false;
  for (int w = 0; w < 2; w++) {
    for (size_t i = 0; i < cnt[w]; i++) {
      size_t j = (i + 1) % cnt[w];
      double nx = poly[w][j][1] - poly[w][i][1], ny = -(poly[w][j][0] - poly[w][i][0]);
      double min0 = 1e300, max0 = -1e300, min1 = 1e300, max1 = -1e300;
      if (nx == 0 && ny == 0) {
        continue; /* an edge of no length (a notch's hull has two) separates nothing */
      }
      axes = true;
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
  return axes; /* two points overlap nothing */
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
