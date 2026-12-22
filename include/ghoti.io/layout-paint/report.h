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
 * @file report.h
 *
 * What a painting says about itself besides the list it made: the refusals (a property or value it does not draw yet,
 * by the name the property ledger gives, with the slice of the build plan that owns it), and the diagnostics (a clamp,
 * an approximation with its bound, a missing answer from the caller).
 *
 * A refusal is never a wrong picture: what is refused is not drawn, and the report says so. The strict form of the
 * painter fails on the first one.
 */

#ifndef GHOTI_IO_GLAYPAINT_REPORT_H
#define GHOTI_IO_GLAYPAINT_REPORT_H

#include <ghoti.io/layout-paint/allocator.h>
#include <ghoti.io/layout-paint/core.h>
#include <ghoti.io/layout-paint/macros.h>

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A property, value or feature that is not drawn. Both strings are static. */
typedef struct GLAYPAINT_Refusal {
  const char * property; ///< The ledger's name of the property, or the feature (`paint-list`) when it is not one.
  const char * owner;    ///< The slice that builds it (`5.2` to `5.14`, `7.PT1` to `7.PT4` for floats, tables, fragments and pages, or a later step: `9` for `paint()`), or who is short of it: `host`, `layout`, `vector`, `limit`.
} GLAYPAINT_Refusal;

/** @brief What kind of thing a diagnostic reports. */
typedef enum {
  GLAYPAINT_DIAGNOSTIC_CLAMP,         ///< A value was saturated to what the scene or the target can hold.
  GLAYPAINT_DIAGNOSTIC_APPROXIMATION, ///< Something was drawn to a stated bound rather than exactly; `bound` says how far.
  GLAYPAINT_DIAGNOSTIC_MISSING,       ///< The caller's content table had no answer; an empty box was drawn.
  GLAYPAINT_DIAGNOSTIC_LIMIT,         ///< A limit in the options was met; `message` names it.
  GLAYPAINT_DIAGNOSTIC_KIND_COUNT     ///< Number of kinds; not itself one.
} GLAYPAINT_DiagnosticKind;

/** @brief One diagnostic. `message` is owned by the report. */
typedef struct GLAYPAINT_Diagnostic {
  GLAYPAINT_DiagnosticKind kind; ///< What it reports.
  double bound;                  ///< For an approximation, the largest distance from the exact result, in device px; else 0.
  const char * message;          ///< A sentence naming the property, the value and what was done.
} GLAYPAINT_Diagnostic;

/** @brief The report of one painting; ::glaypaint_report_destroy frees it. */
typedef struct GLAYPAINT_Report GLAYPAINT_Report;

/** @brief Make an empty report. NULL `allocator`: the default. Returns ::GLAYPAINT_ERR_INVALID (no `out`) or ::GLAYPAINT_ERR_OOM. */
GLAYPAINT_API GLAYPAINT_Result glaypaint_report_create(const GLAYPAINT_Allocator * allocator, GLAYPAINT_Report ** out);

/** @brief Free a report. NULL is accepted. */
GLAYPAINT_API void glaypaint_report_destroy(GLAYPAINT_Report * report);

/** @brief The number of refusals; 0 for NULL. */
GLAYPAINT_API size_t glaypaint_report_refusal_count(const GLAYPAINT_Report * report);

/** @brief Refusal `index`, in the order met; NULL when out of range. Valid until the report is destroyed. */
GLAYPAINT_API const GLAYPAINT_Refusal * glaypaint_report_refusal(const GLAYPAINT_Report * report, size_t index);

/** @brief The number of diagnostics; 0 for NULL. */
GLAYPAINT_API size_t glaypaint_report_diagnostic_count(const GLAYPAINT_Report * report);

/** @brief Diagnostic `index`, in the order met; NULL when out of range. Valid until the report is destroyed. */
GLAYPAINT_API const GLAYPAINT_Diagnostic * glaypaint_report_diagnostic(const GLAYPAINT_Report * report, size_t index);

/**
 * @brief Record a refusal; the same property and owner are recorded once.
 *
 * @param property Static string. @param owner Static string.
 * @return ::GLAYPAINT_OK, ::GLAYPAINT_ERR_INVALID (a NULL argument) or ::GLAYPAINT_ERR_OOM.
 */
GLAYPAINT_API GLAYPAINT_Result glaypaint_report_refuse(GLAYPAINT_Report * report, const char * property, const char * owner);

/**
 * @brief Record a diagnostic; `message` is copied.
 *
 * @return ::GLAYPAINT_OK, ::GLAYPAINT_ERR_INVALID (a NULL argument or a kind outside the enum) or ::GLAYPAINT_ERR_OOM.
 */
GLAYPAINT_API GLAYPAINT_Result glaypaint_report_note(GLAYPAINT_Report * report, GLAYPAINT_DiagnosticKind kind, double bound,
    const char * message);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_REPORT_H
