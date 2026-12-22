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
 * A number written into CSS or SVG (number.h).
 */

#include <ghoti.io/layout-paint/macros.h>

#include "number.h"

#include <ghoti.io/math/decimal.h>

#include <string.h>

const char * glaypaint__format_number(char out[NUMBER_TEXT], double v, unsigned significant) {
  GMATH_DecimalDigits d;
  size_t at = 0;
  if (v == 0) {
    memcpy(out, "0", 2);
    return out;
  }
  if (gmath_decimal_round_significant(v, significant, GMATH_DECIMAL_TIE_EVEN, &d) != GMATH_OK) {
    memcpy(out, "nan", 4);
    return out;
  }
  size_t length = d.length;
  int exponent = d.exponent;
  while (length > 1 && d.digits[length - 1] == '0') {
    length--;
    exponent++;
  }
  if (d.negative) {
    out[at++] = '-';
  }
  memcpy(out + at, d.digits, length);
  at += length;
  if (exponent != 0) {
    char reversed[8];
    size_t r = 0;
    unsigned e = exponent < 0 ? 0u - (unsigned)exponent : (unsigned)exponent;
    out[at++] = 'e';
    if (exponent < 0) {
      out[at++] = '-';
    }
    for (; e; e /= 10) {
      reversed[r++] = (char)('0' + e % 10);
    }
    while (r) {
      out[at++] = reversed[--r];
    }
  }
  out[at] = 0;
  return out;
}
