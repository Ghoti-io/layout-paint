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
 * The geometry of 3D rendering contexts: see plane.h and documentation/design.md, section 5.
 */

#include "plane.h"

#include <math.h>
#include <string.h>

double glaypaint__poly_area(const GLAYPAINT_Poly * poly) {
  double a = 0;
  if (poly->n < 3) {
    return 0;
  }
  for (size_t i = 0; i < poly->n; i++) {
    const double * p = poly->v[i], * q = poly->v[(i + 1) % poly->n];
    a += p[0] * q[1] - q[0] * p[1];
  }
  return fabs(a) / 2;
}

bool glaypaint__poly_clip(GLAYPAINT_Poly * poly, double a, double b, double c) {
  GLAYPAINT_Poly out;
  out.n = 0;
  for (size_t i = 0; i < poly->n; i++) {
    const double * p = poly->v[i], * q = poly->v[(i + 1) % poly->n];
    double sp = a * p[0] + b * p[1] + c, sq = a * q[0] + b * q[1] + c;
    if (sp >= 0) {
      if (out.n == GLAYPAINT_POLY_MAX) {
        return false;
      }
      out.v[out.n][0] = p[0];
      out.v[out.n][1] = p[1];
      out.n++;
    }
    if ((sp >= 0) != (sq >= 0)) {
      double t = sp / (sp - sq);
      if (out.n == GLAYPAINT_POLY_MAX) {
        return false;
      }
      out.v[out.n][0] = p[0] + t * (q[0] - p[0]);
      out.v[out.n][1] = p[1] + t * (q[1] - p[1]);
      out.n++;
    }
  }
  if (out.n < 3) {
    out.n = 0;
  }
  *poly = out;
  return true;
}

static double dmax(double a, double b) {
  return a > b ? a : b;
}

/* The determinant of the 3 by 3 matrix of three 4-vectors with component `skip` left out. */
static double minor4(const double a[4], const double b[4], const double c[4], int skip) {
  int k[3], n = 0;
  for (int i = 0; i < 4; i++) {
    if (i != skip) {
      k[n++] = i;
    }
  }
  return a[k[0]] * (b[k[1]] * c[k[2]] - b[k[2]] * c[k[1]]) - a[k[1]] * (b[k[0]] * c[k[2]] - b[k[2]] * c[k[0]]) +
      a[k[2]] * (b[k[0]] * c[k[1]] - b[k[1]] * c[k[0]]);
}

bool glaypaint__plane_equation(const double m[16], double h[4]) {
  /* Three points of the plane: the origin, (1, 0) and (0, 1) of its own coordinates, as 4-vectors. */
  double p0[4], p1[4], p2[4], big = 0;
  for (int i = 0; i < 4; i++) {
    p0[i] = m[12 + i];
    p1[i] = m[i] + m[12 + i];
    p2[i] = m[4 + i] + m[12 + i];
  }
  for (int i = 0; i < 4; i++) {
    h[i] = (i % 2 ? -1.0 : 1.0) * minor4(p0, p1, p2, i);
    big = fabs(h[i]) > big ? fabs(h[i]) : big;
  }
  if (!(big > 0) || !(big - big == 0.0)) {
    return false;
  }
  for (int i = 0; i < 4; i++) {
    h[i] /= big;
  }
  /* A plane whose normal has no depth part contains the viewer's direction. */
  if (fabs(h[2]) < 1e-12) {
    return false;
  }
  if (h[2] < 0) {
    for (int i = 0; i < 4; i++) {
      h[i] = -h[i];
    }
  }
  return true;
}

void glaypaint__plane_line(const double h[4], const double m[16], double out[3], double tol[3]) {
  /* The terms are off by what a column of the matrix is rounded to, whatever is left of one of them: the sine of half a turn is not 0. */
  double big[3] = {0, 0, 0};
  out[0] = out[1] = out[2] = 0;
  tol[0] = tol[1] = tol[2] = 0;
  for (int i = 0; i < 4; i++) {
    big[0] = dmax(big[0], fabs(m[i]));
    big[1] = dmax(big[1], fabs(m[4 + i]));
    big[2] = dmax(big[2], fabs(m[12 + i]));
  }
  for (int i = 0; i < 4; i++) {
    out[0] += h[i] * m[i];
    out[1] += h[i] * m[4 + i];
    out[2] += h[i] * m[12 + i];
    for (int k = 0; k < 3; k++) {
      tol[k] += fabs(h[i]) * big[k];
    }
  }
  for (int i = 0; i < 3; i++) {
    tol[i] *= 1e-9;
  }
}

void glaypaint__homography(const double m[16], double out[9]) {
  out[0] = m[0];
  out[1] = m[4];
  out[2] = m[12];
  out[3] = m[1];
  out[4] = m[5];
  out[5] = m[13];
  out[6] = m[3];
  out[7] = m[7];
  out[8] = m[15];
}

double glaypaint__homography_stretch(const double h[9], double x, double y) {
  double X = h[0] * x + h[1] * y + h[2], Y = h[3] * x + h[4] * y + h[5], W = h[6] * x + h[7] * y + h[8];
  double w2, j00, j01, j10, j11, a, d, b;
  if (!(W > 0)) {
    return 0;
  }
  w2 = W * W;
  j00 = (h[0] * W - X * h[6]) / w2;
  j01 = (h[1] * W - X * h[7]) / w2;
  j10 = (h[3] * W - Y * h[6]) / w2;
  j11 = (h[4] * W - Y * h[7]) / w2;
  a = j00 * j00 + j10 * j10;
  d = j01 * j01 + j11 * j11;
  b = j00 * j01 + j10 * j11;
  return sqrt((a + d) / 2 + sqrt((a - d) * (a - d) / 4 + b * b));
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The depth sort                                                                                                     */
/* ---------------------------------------------------------------------------------------------------------------- */

typedef struct Task {
  bool emit;    ///< Draw the listed pieces as they are (they lie in one surface), else sort them.
  size_t * idx; ///< The pieces, in paint order; owned by the task.
  size_t n;
} Task;

typedef struct Sorter {
  const GLAYPAINT_Allocator * a;
  const double (*m)[16];
  size_t max_pieces;
  bool limited;
  /* The pieces: the planes' own, then the ones a cut made. */
  GLAYPAINT_Sorted * pieces;
  size_t piece_count, piece_cap;
  Task * tasks;
  size_t task_count, task_cap;
  GLAYPAINT_Sorted * out;
  size_t out_count, out_cap;
} Sorter;

static void * grow(const GLAYPAINT_Allocator * a, void * p, size_t * cap, size_t need, size_t size) {
  size_t n = *cap ? *cap : 16;
  void * q;
  if (need <= *cap) {
    return p;
  }
  while (n < need) {
    n *= 2;
  }
  q = a->realloc_fn(a->ctx, p, n * size);
  if (q) {
    *cap = n;
  }
  return q;
}

static bool task_push(Sorter * s, bool emit, size_t * idx, size_t n) {
  Task * t;
  if (!n) {
    s->a->free_fn(s->a->ctx, idx);
    return true;
  }
  if (!(t = grow(s->a, s->tasks, &s->task_cap, s->task_count + 1, sizeof *s->tasks))) {
    s->a->free_fn(s->a->ctx, idx); /* taken either way */
    return false;
  }
  s->tasks = t;
  t = &s->tasks[s->task_count++];
  t->emit = emit;
  t->idx = idx;
  t->n = n;
  return true;
}

/* Pieces too small to see are not kept: a cut that leaves a sliver leaves nothing. */
static bool visible(const GLAYPAINT_Poly * p) {
  return p->n >= 3 && glaypaint__poly_area(p) > 1e-6;
}

/** Sort the pieces of `t` by the plane of the first of them. */
static GLAYPAINT_Result partition(Sorter * s, Task * t) {
  const GLAYPAINT_Allocator * a = s->a;
  size_t * front = a->calloc_fn(a->ctx, t->n, sizeof *front), * back = a->calloc_fn(a->ctx, t->n, sizeof *back),
    * flat = a->calloc_fn(a->ctx, t->n, sizeof *flat);
  size_t nf = 0, nb = 0, nc = 0, root = t->idx[0];
  double h[4];
  GLAYPAINT_Result r = GLAYPAINT_OK;
  if (!front || !back || !flat) {
    r = GLAYPAINT_ERR_OOM;
    goto done;
  }
  flat[nc++] = root;
  /* The first piece of the sorted ones is of a plane that can be seen: pieces of planes seen edge on were dropped before. */
  if (!glaypaint__plane_equation(s->m[s->pieces[root].plane], h)) {
    r = GLAYPAINT_ERR_INTERNAL;
    goto done;
  }
  for (size_t k = 1; k < t->n; k++) {
    size_t pi = t->idx[k];
    GLAYPAINT_Sorted * p = &s->pieces[pi];
    double line[3], tol[3], value[GLAYPAINT_POLY_MAX];
    int above = 0, below = 0;
    if (p->plane == s->pieces[root].plane) {
      flat[nc++] = pi;
      continue;
    }
    glaypaint__plane_line(h, s->m[p->plane], line, tol);
    for (size_t i = 0; i < p->poly.n; i++) {
      double x = p->poly.v[i][0], y = p->poly.v[i][1];
      double v = line[0] * x + line[1] * y + line[2], e = tol[0] * fabs(x) + tol[1] * fabs(y) + tol[2];
      value[i] = fabs(v) <= e ? 0 : v;
      above += value[i] > 0;
      below += value[i] < 0;
    }
    if (!above && !below) {
      flat[nc++] = pi;
    }
    else if (!below) {
      front[nf++] = pi;
    }
    else if (!above) {
      back[nb++] = pi;
    }
    else if (s->piece_count + 1 > s->max_pieces) {
      double sum = 0;
      s->limited = true;
      for (size_t i = 0; i < p->poly.n; i++) {
        sum += value[i];
      }
      if (sum >= 0) {
        front[nf++] = pi;
      }
      else {
        back[nb++] = pi;
      }
    }
    else {
      GLAYPAINT_Sorted * q;
      GLAYPAINT_Sorted f = *p, b = *p;
      bool ok_f = glaypaint__poly_clip(&f.poly, line[0], line[1], line[2]);
      bool ok_b = glaypaint__poly_clip(&b.poly, -line[0], -line[1], -line[2]);
      if (!ok_f || !ok_b) {
        /* A piece of more vertices than the scene takes: it is drawn whole on the side of most of it. */
        double sum = 0;
        s->limited = true;
        for (size_t i = 0; i < p->poly.n; i++) {
          sum += value[i];
        }
        if (sum >= 0) {
          front[nf++] = pi;
        }
        else {
          back[nb++] = pi;
        }
        continue;
      }
      if (!(q = grow(a, s->pieces, &s->piece_cap, s->piece_count + 1, sizeof *s->pieces))) {
        r = GLAYPAINT_ERR_OOM;
        goto done;
      }
      s->pieces = q;
      p = &s->pieces[pi];
      if (visible(&f.poly)) {
        *p = f;
        front[nf++] = pi;
      }
      if (visible(&b.poly)) {
        s->pieces[s->piece_count] = b;
        back[nb++] = s->piece_count++;
      }
    }
  }
  /* Last in, first out: the back is sorted first, then the surface of the root is drawn, then the front. */
  if (!task_push(s, false, front, nf)) {
    r = GLAYPAINT_ERR_OOM;
    front = NULL;
    goto done;
  }
  front = NULL;
  if (!task_push(s, true, flat, nc)) {
    r = GLAYPAINT_ERR_OOM;
    flat = NULL;
    goto done;
  }
  flat = NULL;
  if (!task_push(s, false, back, nb)) {
    r = GLAYPAINT_ERR_OOM;
  }
  back = NULL;
done:
  a->free_fn(a->ctx, front);
  a->free_fn(a->ctx, back);
  a->free_fn(a->ctx, flat);
  return r;
}


/** The outline of the polygon `p` of the plane whose matrix is `m`, as the screen shows it: the points after the division by w. */
static void footprint(const double m[16], const GLAYPAINT_Poly * p, double (*out)[2]) {
  for (size_t i = 0; i < p->n; i++) {
    double x = p->v[i][0], y = p->v[i][1];
    double w = m[3] * x + m[7] * y + m[15];
    out[i][0] = (m[0] * x + m[4] * y + m[12]) / w;
    out[i][1] = (m[1] * x + m[5] * y + m[13]) / w;
  }
}

/** Whether two convex outlines share area: no side of either has the other wholly on its outer side or on it (separating axes). */
static bool footprints_overlap(double (*a)[2], size_t na, double (*b)[2], size_t nb) {
  for (int pass = 0; pass < 2; pass++) {
    double (*u)[2] = pass ? b : a, (*v)[2] = pass ? a : b;
    size_t nu = pass ? nb : na, nv = pass ? na : nb;
    for (size_t i = 0; i < nu; i++) {
      double ex = u[(i + 1) % nu][0] - u[i][0], ey = u[(i + 1) % nu][1] - u[i][1];
      double len = sqrt(ex * ex + ey * ey), umin = INFINITY, umax = -INFINITY, vmin = INFINITY, vmax = -INFINITY;
      if (!(len > 1e-12)) {
        continue;
      }
      for (size_t k = 0; k < nu; k++) {
        double d = ((u[k][0] - u[i][0]) * -ey + (u[k][1] - u[i][1]) * ex) / len;
        umin = d < umin ? d : umin;
        umax = d > umax ? d : umax;
      }
      for (size_t k = 0; k < nv; k++) {
        double d = ((v[k][0] - u[i][0]) * -ey + (v[k][1] - u[i][1]) * ex) / len;
        vmin = d < vmin ? d : vmin;
        vmax = d > vmax ? d : vmax;
      }
      if (vmax <= umin + 1e-7 || vmin >= umax - 1e-7) {
        return false;
      }
    }
  }
  return true;
}

static size_t find_root(size_t * parent, size_t i) {
  while (parent[i] != i) {
    parent[i] = parent[parent[i]];
    i = parent[i];
  }
  return i;
}

GLAYPAINT_Result glaypaint__planes_sort(const GLAYPAINT_Allocator * allocator, size_t count, const double (*m)[16],
    const GLAYPAINT_Poly * polys, size_t max_pieces, GLAYPAINT_Sorted ** out, size_t * out_count, bool * limited) {
  Sorter s;
  size_t * first = NULL, n = 0;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  *out = NULL;
  *out_count = 0;
  *limited = false;
  memset(&s, 0, sizeof s);
  s.a = allocator;
  s.m = m;
  s.max_pieces = max_pieces < count ? count : max_pieces;
  if (!count) {
    return GLAYPAINT_OK;
  }
  s.pieces = allocator->calloc_fn(allocator->ctx, count, sizeof *s.pieces);
  first = allocator->calloc_fn(allocator->ctx, count, sizeof *first);
  if (!s.pieces || !first) {
    r = GLAYPAINT_ERR_OOM;
    goto done;
  }
  s.piece_cap = count;
  for (size_t i = 0; i < count; i++) {
    double h[4];
    if (!visible(&polys[i]) || !glaypaint__plane_equation(m[i], h)) {
      continue; /* nothing of it is seen: no area, or edge on */
    }
    s.pieces[s.piece_count].plane = i;
    s.pieces[s.piece_count].poly = polys[i];
    first[n++] = s.piece_count++;
  }
  /* Planes that do not overlap on the screen need no order among them: each group of planes that overlap, directly or through
     others, is sorted on its own, so that a plane is cut only for planes it can be in front of or behind. */
  {
    size_t * parent = allocator->calloc_fn(allocator->ctx, n + 1, sizeof *parent);
    double (*fp)[GLAYPAINT_POLY_MAX][2] = allocator->calloc_fn(allocator->ctx, n + 1, sizeof *fp);
    if (!parent || !fp) {
      allocator->free_fn(allocator->ctx, parent);
      allocator->free_fn(allocator->ctx, fp);
      r = GLAYPAINT_ERR_OOM;
      goto done;
    }
    for (size_t i = 0; i < n; i++) {
      parent[i] = i;
      footprint(m[s.pieces[first[i]].plane], &s.pieces[first[i]].poly, fp[i]);
    }
    for (size_t i = 0; i < n; i++) {
      for (size_t j = i + 1; j < n; j++) {
        if (footprints_overlap(fp[i], s.pieces[first[i]].poly.n, fp[j], s.pieces[first[j]].poly.n)) {
          size_t a = find_root(parent, i), b = find_root(parent, j);
          if (a != b) {
            parent[a > b ? a : b] = a < b ? a : b;
          }
        }
      }
    }
    allocator->free_fn(allocator->ctx, fp);
    /* The groups are pushed last first, so that the one with the lowest plane is taken first. */
    for (size_t g = n; g-- > 0 && r == GLAYPAINT_OK;) {
      size_t k = 0;
      size_t * group;
      if (find_root(parent, g) != g) {
        continue;
      }
      if (!(group = allocator->calloc_fn(allocator->ctx, n, sizeof *group))) {
        r = GLAYPAINT_ERR_OOM;
        break;
      }
      for (size_t i = g; i < n; i++) {
        if (find_root(parent, i) == g) {
          group[k++] = first[i];
        }
      }
      if (!task_push(&s, false, group, k)) {
        r = GLAYPAINT_ERR_OOM;
      }
    }
    allocator->free_fn(allocator->ctx, parent);
    if (r != GLAYPAINT_OK) {
      goto done;
    }
  }
  while (s.task_count && r == GLAYPAINT_OK) {
    Task t = s.tasks[--s.task_count];
    if (t.emit) {
      GLAYPAINT_Sorted * q = grow(allocator, s.out, &s.out_cap, s.out_count + t.n, sizeof *s.out);
      if (!q) {
        r = GLAYPAINT_ERR_OOM;
      }
      else {
        s.out = q;
        for (size_t k = 0; k < t.n; k++) {
          s.out[s.out_count++] = s.pieces[t.idx[k]];
        }
      }
      allocator->free_fn(allocator->ctx, t.idx);
    }
    else {
      r = partition(&s, &t);
      allocator->free_fn(allocator->ctx, t.idx);
    }
  }
done:
  while (s.task_count) {
    allocator->free_fn(allocator->ctx, s.tasks[--s.task_count].idx);
  }
  allocator->free_fn(allocator->ctx, s.tasks);
  allocator->free_fn(allocator->ctx, s.pieces);
  allocator->free_fn(allocator->ctx, first);
  if (r != GLAYPAINT_OK) {
    allocator->free_fn(allocator->ctx, s.out);
    return r;
  }
  *out = s.out;
  *out_count = s.out_count;
  *limited = s.limited;
  return GLAYPAINT_OK;
}
