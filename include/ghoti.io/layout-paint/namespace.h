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
 * @file namespace.h
 *
 * Maps every public name of this library into its version namespace.
 *
 * Kept in one file rather than beside each declaration: a type rename has to
 * be in effect before any struct tag that uses the name, and an internal
 * header may define such a tag without including the public header that
 * declares the typedef.
 *
 * `make check-symbols` fails if an exported symbol is missing from this list.
 */

#ifndef GHOTI_IO_GLAYPAINT_NAMESPACE_H
#define GHOTI_IO_GLAYPAINT_NAMESPACE_H

#include <ghoti.io/layout-paint/libver.h>

/// @cond HIDDEN_SYMBOLS

/* Public types. */
#define GLAYPAINT_Allocator GHOTIIO_LAYOUT_PAINT(GLAYPAINT_Allocator)
#define GLAYPAINT_Result GHOTIIO_LAYOUT_PAINT(GLAYPAINT_Result)
#define GLAYPAINT_Diagnostic GHOTIIO_LAYOUT_PAINT(GLAYPAINT_Diagnostic)
#define GLAYPAINT_DiagnosticKind GHOTIIO_LAYOUT_PAINT(GLAYPAINT_DiagnosticKind)
#define GLAYPAINT_Target GHOTIIO_LAYOUT_PAINT(GLAYPAINT_Target)
#define GLAYPAINT_Error GHOTIIO_LAYOUT_PAINT(GLAYPAINT_Error)
#define GLAYPAINT_Limits GHOTIIO_LAYOUT_PAINT(GLAYPAINT_Limits)
#define GLAYPAINT_Options GHOTIIO_LAYOUT_PAINT(GLAYPAINT_Options)
#define GLAYPAINT_TagPart GHOTIIO_LAYOUT_PAINT(GLAYPAINT_TagPart)
#define GLAYPAINT_TagRequest GHOTIIO_LAYOUT_PAINT(GLAYPAINT_TagRequest)
#define GLAYPAINT_Painter GHOTIIO_LAYOUT_PAINT(GLAYPAINT_Painter)
#define GLAYPAINT_Refusal GHOTIIO_LAYOUT_PAINT(GLAYPAINT_Refusal)
#define GLAYPAINT_Report GHOTIIO_LAYOUT_PAINT(GLAYPAINT_Report)

/* Public functions. */
#define glaypaint_allocator_default                                            \
  GHOTIIO_LAYOUT_PAINT(glaypaint_allocator_default)
#define glaypaint_result_string GHOTIIO_LAYOUT_PAINT(glaypaint_result_string)
#define glaypaint_version_number GHOTIIO_LAYOUT_PAINT(glaypaint_version_number)
#define glaypaint_version_string GHOTIIO_LAYOUT_PAINT(glaypaint_version_string)
#define glaypaint_limits_field_count GHOTIIO_LAYOUT_PAINT(glaypaint_limits_field_count)
#define glaypaint_limits_field_info GHOTIIO_LAYOUT_PAINT(glaypaint_limits_field_info)
#define glaypaint_limits_resolve GHOTIIO_LAYOUT_PAINT(glaypaint_limits_resolve)
#define glaypaint_options_default GHOTIIO_LAYOUT_PAINT(glaypaint_options_default)
#define glaypaint_paint GHOTIIO_LAYOUT_PAINT(glaypaint_paint)
#define glaypaint_painter_create GHOTIIO_LAYOUT_PAINT(glaypaint_painter_create)
#define glaypaint_painter_destroy GHOTIIO_LAYOUT_PAINT(glaypaint_painter_destroy)
#define glaypaint_painter_limits GHOTIIO_LAYOUT_PAINT(glaypaint_painter_limits)
#define glaypaint_painter_set_pages GHOTIIO_LAYOUT_PAINT(glaypaint_painter_set_pages)
#define glaypaint_painter_record_page GHOTIIO_LAYOUT_PAINT(glaypaint_painter_record_page)
#define glaypaint_painter_recorded_pages GHOTIIO_LAYOUT_PAINT(glaypaint_painter_recorded_pages)
#define glaypaint_painter_page_needs GHOTIIO_LAYOUT_PAINT(glaypaint_painter_page_needs)
#define glaypaint_painter_give_page GHOTIIO_LAYOUT_PAINT(glaypaint_painter_give_page)
#define glaypaint_report_create GHOTIIO_LAYOUT_PAINT(glaypaint_report_create)
#define glaypaint_report_destroy GHOTIIO_LAYOUT_PAINT(glaypaint_report_destroy)
#define glaypaint_report_diagnostic GHOTIIO_LAYOUT_PAINT(glaypaint_report_diagnostic)
#define glaypaint_report_diagnostic_count GHOTIIO_LAYOUT_PAINT(glaypaint_report_diagnostic_count)
#define glaypaint_report_note GHOTIIO_LAYOUT_PAINT(glaypaint_report_note)
#define glaypaint_report_refusal GHOTIIO_LAYOUT_PAINT(glaypaint_report_refusal)
#define glaypaint_report_refusal_count GHOTIIO_LAYOUT_PAINT(glaypaint_report_refusal_count)
#define glaypaint_report_refuse GHOTIIO_LAYOUT_PAINT(glaypaint_report_refuse)

/// @endcond

#endif // GHOTI_IO_GLAYPAINT_NAMESPACE_H
