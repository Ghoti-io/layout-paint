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
 * Result strings.
 */

#include <ghoti.io/layout-paint/macros.h>

#include <ghoti.io/layout-paint/core.h>

const char * glaypaint_result_string(GLAYPAINT_Result result) {
  switch (result) {
  case GLAYPAINT_OK:
    return "No error";
  case GLAYPAINT_ERR_IO:
    return "I/O error";
  case GLAYPAINT_ERR_FORMAT:
    return "Invalid format";
  case GLAYPAINT_ERR_UNSUPPORTED:
    return "Unsupported feature";
  case GLAYPAINT_ERR_LIMIT:
    return "Limit exceeded";
  case GLAYPAINT_ERR_CORRUPT:
    return "Corrupt data";
  case GLAYPAINT_ERR_OOM:
    return "Out of memory";
  case GLAYPAINT_ERR_INVALID:
    return "Invalid argument";
  case GLAYPAINT_ERR_INTERNAL:
    return "Internal error";
  case GLAYPAINT_RESULT_COUNT:
    break;
  }
  return "Unknown error";
}
