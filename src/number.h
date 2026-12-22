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
 * A number written into CSS or SVG. The decimal point of printf() is the locale's, and `0,5` is no number of either.
 */

#ifndef GHOTI_IO_GLAYPAINT_NUMBER_H
#define GHOTI_IO_GLAYPAINT_NUMBER_H

#include <ghoti.io/layout-paint/macros.h>

#include <stddef.h>

/** Room for what glaypaint__format_number() writes: a sign, 17 digits, `e-1234` and the end. */
#define NUMBER_TEXT 32

/**
 * Write `v` rounded to `significant` digits (1 to 17): digits and, when it is not 0, an exponent (`125e-1`). What is not finite is
 * `nan`, which no grammar takes. Returns `out`.
 */
const char * glaypaint__format_number(char out[NUMBER_TEXT], double v, unsigned significant);

#endif // GHOTI_IO_GLAYPAINT_NUMBER_H
