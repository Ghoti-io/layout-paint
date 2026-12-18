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
 * See join.h.
 */

#include "join.h"

#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>

#include <math.h>

/** The arc of one stroke edge: a circle about (x, y), or a line where `r` is 0. */
typedef struct Edge {
  double x, y, r;
  double nx, ny; ///< The outer normal at the vertex.
  double side;   ///< For a circle: 1 where the stroke is inside it, -1 where outside.
} Edge;

/** How far (x, y) is inside the edge, from the side of the stroke. */
static double inside(const Edge * e, const GLAYPAINT_Vertex * v, double half, double x, double y) {
  if (!(e->r > 0)) {
    return half - ((x - v->x) * e->nx + (y - v->y) * e->ny);
  }
  return e->side * (e->r - gmath_hypot(x - e->x, y - e->y));
}

static Edge edge_of(const GLAYPAINT_Vertex * v, double half, double nx, double ny, double tx, double ty, double k) {
  Edge e = {0, 0, 0, nx, ny, 1};
  if (gmath_fabs(k) * half > 1e-6) {
    const double ax = v->x + half * nx, ay = v->y + half * ny;
    e.x = v->x - ty / k;
    e.y = v->y + tx / k;
    e.r = gmath_hypot(ax - e.x, ay - e.y);
    e.side = gmath_hypot(v->x - e.x, v->y - e.y) <= e.r ? 1 : -1;
    if (!(e.r > 1e-9)) {
      e.r = 0;
    }
  }
  return e;
}

/** Points of the circle about (cx, cy) from (ax, ay) to (bx, by), the shorter way, after what `points` already holds. */
static size_t arc(double * points, size_t n, double cx, double cy, double ax, double ay, double bx, double by) {
  const double r = gmath_hypot(ax - cx, ay - cy), from = gmath_atan2(ay - cy, ax - cx);
  double turn = gmath_atan2(by - cy, bx - cx) - from;
  turn = gmath_remainder(turn, 6.283185307179586);
  for (int i = 0; i <= 32; i++) {
    const double a = from + turn * i / 32.0;
    points[2 * n] = cx + r * gmath_cos(a);
    points[2 * n + 1] = cy + r * gmath_sin(a);
    n++;
  }
  return n;
}

/** Where the two edges meet nearest the vertex, on its outer side; false where they do not. */
static bool meet(const Edge * a, const Edge * b, const GLAYPAINT_Vertex * v, double half, double bx, double by, double * x, double * y) {
  double px[2], py[2], best = HUGE_VAL;
  int count = 0;
  if (a->r > 0 && b->r > 0) {
    const double dx = b->x - a->x, dy = b->y - a->y, d = gmath_hypot(dx, dy);
    const double l = d > 0 ? (a->r * a->r - b->r * b->r + d * d) / (2 * d) : 0, h2 = a->r * a->r - l * l;
    if (!(d > 0) || h2 < 0) {
      return false;
    }
    for (int i = 0; i < 2; i++) {
      const double h = (i ? -1 : 1) * gmath_sqrt(h2);
      px[count] = a->x + (l * dx - h * dy) / d;
      py[count++] = a->y + (l * dy + h * dx) / d;
    }
  }
  else {
    const Edge * c = a->r > 0 ? a : b, * s = a->r > 0 ? b : a; /* a circle and a line */
    const double ox = v->x + half * s->nx - c->x, oy = v->y + half * s->ny - c->y, tx = -s->ny, ty = s->nx;
    const double p = ox * tx + oy * ty, q = p * p - (ox * ox + oy * oy - c->r * c->r);
    if (q < 0) {
      return false;
    }
    for (int i = 0; i < 2; i++) {
      const double u = -p + (i ? -1 : 1) * gmath_sqrt(q);
      px[count] = c->x + ox + u * tx;
      py[count++] = c->y + oy + u * ty;
    }
  }
  for (int i = 0; i < count; i++) {
    const double d = gmath_hypot(px[i] - v->x, py[i] - v->y);
    if ((px[i] - v->x) * bx + (py[i] - v->y) * by > 0 && d < best) {
      best = d;
      *x = px[i];
      *y = py[i];
    }
  }
  return best < HUGE_VAL;
}

size_t glaypaint__corner(GLAYPAINT_Corner kind, const GLAYPAINT_Vertex * v, double half, double limit, double * points) {
  const double cross = v->in_x * v->out_y - v->in_y * v->out_x, dot = v->in_x * v->out_x + v->in_y * v->out_y;
  const double s = cross > 0 ? 1 : -1;
  const double oax = s * v->in_y, oay = -s * v->in_x, obx = s * v->out_y, oby = -s * v->out_x;
  const double ax = v->x + half * oax, ay = v->y + half * oay, bx_ = v->x + half * obx, by_ = v->y + half * oby;
  const double len = gmath_hypot(oax + obx, oay + oby);
  double bx, by, cosine, reach = limit * half, mx, my, tx, ty, c, cx, cy, r;
  Edge ea, eb;
  bool arcs, met = false, cut;
  double x = 0, y = 0;
  size_t n = 1;
  if (!(half > 0) || (gmath_fabs(cross) < 1e-9 && dot > 0) || !(len > 1e-6)) {
    return 0; /* a smooth vertex, or a reversal, has no corner */
  }
  bx = (oax + obx) / len;
  by = (oay + oby) / len;
  cosine = oax * bx + oay * by;
  ea = edge_of(v, half, oax, oay, v->in_x, v->in_y, v->in_k);
  eb = edge_of(v, half, obx, oby, v->out_x, v->out_y, v->out_k);
  arcs = kind != GLAYPAINT_CORNER_MITER_ROUND && (ea.r > 0 || eb.r > 0) && (met = meet(&ea, &eb, v, half, bx, by, &x, &y));
  /* The cut of the limit: a line through M, the point `reach` along the corner's diagonal, whose tangent there is (tx, ty).
     The diagonal of arcs is a circle's, tangent to the bisector at the vertex and through the corner's tip. */
  mx = v->x + reach * bx;
  my = v->y + reach * by;
  tx = bx;
  ty = by;
  if (arcs) {
    const double dx = x - v->x, dy = y - v->y, side = -dx * by + dy * bx;
    double length = gmath_hypot(dx, dy);
    if (gmath_fabs(side) > 1e-9 * half) {
      const double m = (dx * dx + dy * dy) / (2 * side), qx = v->x - m * by, qy = v->y + m * bx;
      const double from = gmath_atan2(v->y - qy, v->x - qx), turn = gmath_remainder(gmath_atan2(y - qy, x - qx) - from, 6.283185307179586);
      const double step = (turn < 0 ? -1 : 1) * reach / gmath_fabs(m);
      length = gmath_fabs(turn * m);
      mx = qx + gmath_fabs(m) * gmath_cos(from + step);
      my = qy + gmath_fabs(m) * gmath_sin(from + step);
      tx = -gmath_sin(from + step) * (turn < 0 ? -1 : 1);
      ty = gmath_cos(from + step) * (turn < 0 ? -1 : 1);
    }
    cut = length > reach;
  }
  else {
    cut = 1 > limit * cosine;
  }
  points[0] = v->x;
  points[1] = v->y;
  if (!cut) {
    if (arcs) {
      if (ea.r > 0) {
        n = arc(points, n, ea.x, ea.y, ax, ay, x, y);
      }
      else {
        points[2] = ax;
        points[3] = ay;
        points[4] = x;
        points[5] = y;
        n = 3;
      }
      if (eb.r > 0) {
        return arc(points, n, eb.x, eb.y, x, y, bx_, by_);
      }
      points[2 * n] = bx_;
      points[2 * n + 1] = by_;
      return n + 1;
    }
    if (!(cosine > 1e-9)) {
      return 0;
    }
    points[2] = ax;
    points[3] = ay;
    points[4] = v->x + bx * half / cosine;
    points[5] = v->y + by * half / cosine;
    points[6] = bx_;
    points[7] = by_;
    return 4;
  }
  if (kind == GLAYPAINT_CORNER_ARCS_FALLBACK) {
    return 0;
  }
  /* The circle touching both edges and the cut: for straight edges it is in closed form, and that is the start for arcs. */
  c = cosine < 1 - 1e-12 ? ((reach - half) > 0 ? (reach - half) : 0) / (1 - cosine) : 0;
  r = half - c * cosine;
  if (!(r > 0)) {
    return 0;
  }
  cx = v->x + c * bx;
  cy = v->y + c * by;
  if (arcs) {
    double u[3] = {cx, cy, r};
    for (int step = 0; step < 32; step++) {
      double f[3], j[3][3], d[3], det;
      for (int col = -1; col < 3; col++) {
        double w[3] = {u[0], u[1], u[2]}, g[3];
        if (col >= 0) {
          w[col] += 1e-6 * half;
        }
        g[0] = inside(&ea, v, half, w[0], w[1]) - w[2];
        g[1] = inside(&eb, v, half, w[0], w[1]) - w[2];
        g[2] = -((w[0] - mx) * tx + (w[1] - my) * ty) - w[2];
        for (int i = 0; i < 3; i++) {
          if (col < 0) {
            f[i] = g[i];
          }
          else {
            j[i][col] = (g[i] - f[i]) / (1e-6 * half);
          }
        }
      }
      det = j[0][0] * (j[1][1] * j[2][2] - j[1][2] * j[2][1]) - j[0][1] * (j[1][0] * j[2][2] - j[1][2] * j[2][0]) +
          j[0][2] * (j[1][0] * j[2][1] - j[1][1] * j[2][0]);
      if (!(gmath_fabs(det) > 1e-9)) {
        return 0;
      }
      for (int col = 0; col < 3; col++) {
        double k[3][3];
        for (int i = 0; i < 3; i++) {
          for (int q = 0; q < 3; q++) {
            k[i][q] = q == col ? f[i] : j[i][q];
          }
        }
        d[col] = (k[0][0] * (k[1][1] * k[2][2] - k[1][2] * k[2][1]) - k[0][1] * (k[1][0] * k[2][2] - k[1][2] * k[2][0]) +
                     k[0][2] * (k[1][0] * k[2][1] - k[1][1] * k[2][0])) / det;
      }
      for (int i = 0; i < 3; i++) {
        u[i] -= d[i];
      }
      if (gmath_hypot(d[0], d[1]) < 1e-9 * half) {
        break;
      }
    }
    if (!(u[2] > 0) || !(u[0] - u[0] == 0.0) || !(u[1] - u[1] == 0.0)) {
      return 0;
    }
    cx = u[0];
    cy = u[1];
    r = u[2];
  }
  /* The points of each edge the circle touches. */
  {
    double t[2][2];
    const Edge * e[2] = {&ea, &eb};
    for (int i = 0; i < 2; i++) {
      if (e[i]->r > 0) {
        const double d = gmath_hypot(cx - e[i]->x, cy - e[i]->y);
        t[i][0] = e[i]->x + (cx - e[i]->x) * e[i]->r / d;
        t[i][1] = e[i]->y + (cy - e[i]->y) * e[i]->r / d;
      }
      else {
        t[i][0] = cx + r * e[i]->nx;
        t[i][1] = cy + r * e[i]->ny;
      }
    }
    if (arcs && ea.r > 0) {
      n = arc(points, n, ea.x, ea.y, ax, ay, t[0][0], t[0][1]);
    }
    else {
      points[2 * n] = ax;
      points[2 * n + 1] = ay;
      n++;
    }
    /* A third of the way at a time, so that a turn of half a circle keeps to the outer side. */
    {
      const double from = gmath_atan2(t[0][1] - cy, t[0][0] - cx), turn = gmath_remainder(gmath_atan2(t[1][1] - cy, t[1][0] - cx) - from, 6.283185307179586);
      for (int i = 0; i <= 16; i++) {
        points[2 * n] = cx + r * gmath_cos(from + turn * i / 16.0);
        points[2 * n + 1] = cy + r * gmath_sin(from + turn * i / 16.0);
        n++;
      }
    }
    if (arcs && eb.r > 0) {
      return arc(points, n, eb.x, eb.y, t[1][0], t[1][1], bx_, by_);
    }
    points[2 * n] = bx_;
    points[2 * n + 1] = by_;
    return n + 1;
  }
}
