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
 * @file painter.h
 *
 * The painter: one object, made with an options record and used for many frames. It lowers a layout's paint list into
 * a closed ghoti.io shape-scene list in a store the caller owns, and reports what it refused. It opens no window and
 * links no sink.
 *
 * What is lowered so far: the canvas, background colors, borders in every style, border radii, outlines, visibility
 * and the order the paint list gives, through the chain of clips, scroll offsets and two dimensional transforms. A
 * property or feature that is not drawn yet is reported as a refusal, by its ledger name and the slice that draws it.
 */

#ifndef GHOTI_IO_GLAYPAINT_PAINTER_H
#define GHOTI_IO_GLAYPAINT_PAINTER_H

#include <ghoti.io/layout-paint/allocator.h>
#include <ghoti.io/layout-paint/core.h>
#include <ghoti.io/layout-paint/limits.h>
#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/layout-paint/report.h>

#include <ghoti.io/layout/layout.h>
#include <ghoti.io/markup/css/css_registry.h>
#include <ghoti.io/shape-scene/shape-scene.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Why a call failed: the result, the field or feature at fault, and a sentence. */
typedef struct GLAYPAINT_Error {
  GLAYPAINT_Result result; ///< The result the call returned.
  const char * field;      ///< The option, limit or property named, static; or NULL.
  char message[160];       ///< A sentence, NUL-terminated.
} GLAYPAINT_Error;

/** @brief What a painter is made with. Start from ::glaypaint_options_default. */
typedef struct GLAYPAINT_Options {
  size_t size;                           ///< sizeof of this struct as the caller compiled it; set by ::glaypaint_options_default.
  GLAYPAINT_Limits limits;               ///< Zero fields are the defaults.
  bool strict;                           ///< Fail with ::GLAYPAINT_ERR_UNSUPPORTED on the first refusal instead of reporting it.
  const GLAYPAINT_Allocator * allocator; ///< NULL: the default. Must outlive the painter.
  /**
   * The registry the layout's styles were computed with (the one given to the layout context). Required: the painter
   * reads computed values by property. It must outlive the painter.
   */
  const GMARK_CSS_Registry * registry;
  /**
   * The styled tree the layout context was made with, which names the elements: the painter asks it for the `body` of
   * an HTML document, whose background the canvas takes when the root's is transparent. NULL: no element is named, and
   * nothing propagates. It must outlive the painter.
   */
  const GLAY_StyledTree * tree;
} GLAYPAINT_Options;

/** @brief The default options. */
GLAYPAINT_API GLAYPAINT_Options glaypaint_options_default(void);

/** @brief A painter. ::glaypaint_painter_destroy frees it. */
typedef struct GLAYPAINT_Painter GLAYPAINT_Painter;

/**
 * @brief Make a painter.
 *
 * @param options NULL: the defaults.
 * @param out Receives the painter.
 * @param error Receives the reason on failure; NULL is accepted.
 * @return ::GLAYPAINT_OK; ::GLAYPAINT_ERR_INVALID (no `out`, a short `size`, no registry, a registry that lacks a property
 *   the painter reads, a limit above its hard maximum, named in `error->field`); ::GLAYPAINT_ERR_OOM.
 */
GLAYPAINT_API GLAYPAINT_Result glaypaint_painter_create(const GLAYPAINT_Options * options, GLAYPAINT_Painter ** out,
    GLAYPAINT_Error * error);

/** @brief Free a painter. NULL is accepted. */
GLAYPAINT_API void glaypaint_painter_destroy(GLAYPAINT_Painter * painter);

/** @brief The limits the painter resolved from its options; NULL for NULL. */
GLAYPAINT_API const GLAYPAINT_Limits * glaypaint_painter_limits(const GLAYPAINT_Painter * painter);

/**
 * @brief Lower a layout into a closed scene list.
 *
 * @param painter The painter.
 * @param context The layout context `result` came from.
 * @param result The layout to paint.
 * @param environment The environment the layout was run with (scroll state and device pixel ratio are read from it).
 * @param store The scene store the list's resources are interned in; the caller owns it and the list.
 * @param list Receives the closed list; free it with gshscene_list_destroy().
 * @param report Receives the report, or NULL for none; free it with ::glaypaint_report_destroy. Written on success and
 *   on ::GLAYPAINT_ERR_UNSUPPORTED.
 * @param error Receives the reason on failure; NULL is accepted.
 * @return ::GLAYPAINT_OK; ::GLAYPAINT_ERR_INVALID (a NULL argument, naming it); ::GLAYPAINT_ERR_UNSUPPORTED (the strict
 *   form, the first refusal in `error->field`); ::GLAYPAINT_ERR_LIMIT; ::GLAYPAINT_ERR_OOM. On failure `*list` is untouched.
 */
GLAYPAINT_API GLAYPAINT_Result glaypaint_paint(GLAYPAINT_Painter * painter, GLAY_Context * context,
    const GLAY_LayoutResult * result, const GLAY_Environment * environment, GSHSCENE_Store * store,
    GSHSCENE_List ** list, GLAYPAINT_Report ** report, GLAYPAINT_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAYPAINT_PAINTER_H
