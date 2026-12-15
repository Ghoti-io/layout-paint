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
 * The arithmetic of transform nodes: see transform.h and documentation/design.md, section 16.
 */

#include "transform.h"

#include <string.h>

/* Entry (row, column) of a column-major matrix. */
#define M(m, row, col) ((m)[4 * (col) + (row)])

bool glaypaint__matrix_is_2d(const double m[16]) {
  return m[2] == 0 && m[3] == 0 && m[6] == 0 && m[7] == 0 && m[8] == 0 && m[9] == 0 && m[10] == 1 && m[11] == 0 && m[14] == 0 &&
      m[15] == 1;
}

void glaypaint__matrix_multiply(double out[16], const double a[16], const double b[16]) {
  double t[16];
  for (int col = 0; col < 4; col++) {
    for (int row = 0; row < 4; row++) {
      t[4 * col + row] = M(a, row, 0) * M(b, 0, col) + M(a, row, 1) * M(b, 1, col) + M(a, row, 2) * M(b, 2, col) +
          M(a, row, 3) * M(b, 3, col);
    }
  }
  memcpy(out, t, sizeof t);
}

void glaypaint__matrix_translate(double out[16], double x, double y) {
  memset(out, 0, 16 * sizeof *out);
  out[0] = out[5] = out[10] = out[15] = 1;
  out[12] = x;
  out[13] = y;
}

void glaypaint__matrix_device(double out[16], const double m[16], double dpr, bool flattens) {
  memcpy(out, m, 16 * sizeof *out);
  /* S = diag(dpr, dpr, dpr, 1): a translation (the last column, above the w) grows by dpr, and the row of w (below the 3 by 3 part)
     shrinks by it. */
  out[12] *= dpr;
  out[13] *= dpr;
  out[14] *= dpr;
  out[3] /= dpr;
  out[7] /= dpr;
  out[11] /= dpr;
  if (flattens) {
    out[2] = out[6] = out[10] = out[14] = 0;
  }
}

bool glaypaint__matrix_plane_affine(const double m[16], double aff[6]) {
  double w = M(m, 3, 3);
  /* A point (x, y, 0, 1) maps to w' = m30 x + m31 y + m33: affine when the first two do not vary it. */
  if (M(m, 3, 0) != 0 || M(m, 3, 1) != 0 || !(w != 0)) {
    return false;
  }
  aff[0] = M(m, 0, 0);
  aff[1] = M(m, 1, 0);
  aff[2] = M(m, 0, 1);
  aff[3] = M(m, 1, 1);
  aff[4] = M(m, 0, 3);
  aff[5] = M(m, 1, 3);
  if (w != 1) {
    for (int i = 0; i < 6; i++) {
      aff[i] /= w;
    }
  }
  return true;
}

/* The determinant of the 3 by 3 matrix of rows r and columns c of `m`. */
static double det3(const double m[16], const int r[3], const int c[3]) {
  return M(m, r[0], c[0]) * (M(m, r[1], c[1]) * M(m, r[2], c[2]) - M(m, r[1], c[2]) * M(m, r[2], c[1])) -
      M(m, r[0], c[1]) * (M(m, r[1], c[0]) * M(m, r[2], c[2]) - M(m, r[1], c[2]) * M(m, r[2], c[0])) +
      M(m, r[0], c[2]) * (M(m, r[1], c[0]) * M(m, r[2], c[1]) - M(m, r[1], c[1]) * M(m, r[2], c[0]));
}

bool glaypaint__matrix_back_faces(const double m[16]) {
  /* The normal of the plane z = 0 goes through the inverse transpose, and its z is the (2, 2) entry of the inverse: the cofactor of
     (2, 2), which is the determinant of what is left without that row and column (what x, y and w make of x, y and w), over the
     determinant of the whole. The signs are compared as a product so that nothing is divided. */
  static const int keep[3] = {0, 1, 3}, below[3] = {1, 2, 3};
  double det = 0, cofactor = det3(m, keep, keep);
  /* The determinant, along the first row: each minor is the rows below it and the columns but its own. */
  for (int col = 0; col < 4; col++) {
    const int across[3] = {col == 0 ? 1 : 0, col <= 1 ? 2 : 1, col <= 2 ? 3 : 2};
    det += (col % 2 ? -1.0 : 1.0) * M(m, 0, col) * det3(m, below, across);
  }
  return cofactor * det < 0;
}
