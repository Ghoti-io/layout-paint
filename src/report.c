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
 * The report of a painting: two growing arrays.
 */

#include <ghoti.io/layout-paint/macros.h>

#include <ghoti.io/layout-paint/report.h>

#include <float.h>
#include <stdbool.h>
#include <string.h>

struct GLAYPAINT_Report {
  GLAYPAINT_Allocator allocator;
  GLAYPAINT_Refusal * refusals;
  size_t refusal_count, refusal_capacity;
  GLAYPAINT_Diagnostic * diagnostics;
  size_t diagnostic_count, diagnostic_capacity;
};

GLAYPAINT_Result glaypaint_report_create(const GLAYPAINT_Allocator * allocator, GLAYPAINT_Report ** out) {
  GLAYPAINT_Report * report;
  if (!out) {
    return GLAYPAINT_ERR_INVALID;
  }
  if (!allocator) {
    allocator = glaypaint_allocator_default();
  }
  report = allocator->calloc_fn(allocator->ctx, 1, sizeof *report);
  if (!report) {
    return GLAYPAINT_ERR_OOM;
  }
  report->allocator = *allocator;
  *out = report;
  return GLAYPAINT_OK;
}

void glaypaint_report_destroy(GLAYPAINT_Report * report) {
  if (!report) {
    return;
  }
  for (size_t i = 0; i < report->diagnostic_count; i++) {
    report->allocator.free_fn(report->allocator.ctx, (void *)report->diagnostics[i].message);
  }
  report->allocator.free_fn(report->allocator.ctx, report->refusals);
  report->allocator.free_fn(report->allocator.ctx, report->diagnostics);
  report->allocator.free_fn(report->allocator.ctx, report);
}

size_t glaypaint_report_refusal_count(const GLAYPAINT_Report * report) {
  return report ? report->refusal_count : 0;
}

const GLAYPAINT_Refusal * glaypaint_report_refusal(const GLAYPAINT_Report * report, size_t index) {
  return report && index < report->refusal_count ? &report->refusals[index] : NULL;
}

size_t glaypaint_report_diagnostic_count(const GLAYPAINT_Report * report) {
  return report ? report->diagnostic_count : 0;
}

const GLAYPAINT_Diagnostic * glaypaint_report_diagnostic(const GLAYPAINT_Report * report, size_t index) {
  return report && index < report->diagnostic_count ? &report->diagnostics[index] : NULL;
}

/* The array grown to hold one more element of `size` bytes, or NULL on overflow or failure (the array is then intact). */
static void * grow(GLAYPAINT_Report * report, void * array, size_t count, size_t * capacity, size_t size) {
  size_t wanted;
  void * bigger;
  if (count < *capacity) {
    return array;
  }
  wanted = *capacity ? *capacity * 2 : 8;
  if (wanted < *capacity || wanted > (size_t)-1 / size) {
    return NULL;
  }
  bigger = report->allocator.realloc_fn(report->allocator.ctx, array, wanted * size);
  if (bigger) {
    *capacity = wanted;
  }
  return bigger;
}

GLAYPAINT_Result glaypaint_report_refuse(GLAYPAINT_Report * report, const char * property, const char * owner) {
  void * bigger;
  if (!report || !property || !owner) {
    return GLAYPAINT_ERR_INVALID;
  }
  for (size_t i = 0; i < report->refusal_count; i++) {
    if (strcmp(report->refusals[i].property, property) == 0 && strcmp(report->refusals[i].owner, owner) == 0) {
      return GLAYPAINT_OK;
    }
  }
  bigger = grow(report, report->refusals, report->refusal_count, &report->refusal_capacity, sizeof *report->refusals);
  if (!bigger) {
    return GLAYPAINT_ERR_OOM;
  }
  report->refusals = bigger;
  report->refusals[report->refusal_count++] = (GLAYPAINT_Refusal){property, owner};
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint_report_note(GLAYPAINT_Report * report, GLAYPAINT_DiagnosticKind kind, double bound,
    const char * message) {
  size_t length;
  char * copy;
  void * bigger;
  if (!report || !message || (unsigned)kind >= (unsigned)GLAYPAINT_DIAGNOSTIC_KIND_COUNT || !(bound >= 0) || bound > DBL_MAX) {
    return GLAYPAINT_ERR_INVALID;
  }
  length = strlen(message) + 1;
  copy = report->allocator.malloc_fn(report->allocator.ctx, length);
  if (!copy) {
    return GLAYPAINT_ERR_OOM;
  }
  memcpy(copy, message, length);
  bigger = grow(report, report->diagnostics, report->diagnostic_count, &report->diagnostic_capacity,
      sizeof *report->diagnostics);
  if (!bigger) {
    report->allocator.free_fn(report->allocator.ctx, copy);
    return GLAYPAINT_ERR_OOM;
  }
  report->diagnostics = bigger;
  report->diagnostics[report->diagnostic_count++] = (GLAYPAINT_Diagnostic){kind, bound, copy};
  return GLAYPAINT_OK;
}
