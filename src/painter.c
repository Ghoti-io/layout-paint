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
 * The painter object and the entry point.
 */

#include <ghoti.io/layout-paint/macros.h>

#include <ghoti.io/layout-paint/painter.h>

#include <stdio.h>
#include <string.h>

struct GLAYPAINT_Painter {
  GLAYPAINT_Allocator allocator;
  GLAYPAINT_Limits limits;
  bool strict;
};

static GLAYPAINT_Result fail(GLAYPAINT_Error * error, GLAYPAINT_Result result, const char * field, const char * what) {
  if (error) {
    error->result = result;
    error->field = field;
    snprintf(error->message, sizeof error->message, "%s", what);
  }
  return result;
}

GLAYPAINT_Options glaypaint_options_default(void) {
  GLAYPAINT_Options options;
  memset(&options, 0, sizeof options);
  options.size = sizeof options;
  return options;
}

GLAYPAINT_Result glaypaint_painter_create(const GLAYPAINT_Options * options, GLAYPAINT_Painter ** out,
    GLAYPAINT_Error * error) {
  GLAYPAINT_Options defaults = glaypaint_options_default();
  GLAYPAINT_Painter * painter;
  const GLAYPAINT_Allocator * allocator;
  const char * field = NULL;
  GLAYPAINT_Limits limits;
  if (!out) {
    return fail(error, GLAYPAINT_ERR_INVALID, "out", "no place to put the painter");
  }
  if (!options) {
    options = &defaults;
  }
  if (options->size < sizeof(size_t) + sizeof(GLAYPAINT_Limits)) {
    return fail(error, GLAYPAINT_ERR_INVALID, "size", "the options struct is shorter than the first version's");
  }
  if (glaypaint_limits_resolve(&options->limits, &limits, &field) != GLAYPAINT_OK) {
    return fail(error, GLAYPAINT_ERR_INVALID, field, "a limit is above its hard maximum");
  }
  allocator = options->allocator ? options->allocator : glaypaint_allocator_default();
  painter = allocator->calloc_fn(allocator->ctx, 1, sizeof *painter);
  if (!painter) {
    return fail(error, GLAYPAINT_ERR_OOM, NULL, "out of memory");
  }
  painter->allocator = *allocator;
  painter->limits = limits;
  painter->strict = options->strict;
  *out = painter;
  return GLAYPAINT_OK;
}

void glaypaint_painter_destroy(GLAYPAINT_Painter * painter) {
  if (painter) {
    painter->allocator.free_fn(painter->allocator.ctx, painter);
  }
}

const GLAYPAINT_Limits * glaypaint_painter_limits(const GLAYPAINT_Painter * painter) {
  return painter ? &painter->limits : NULL;
}

GLAYPAINT_Result glaypaint_paint(GLAYPAINT_Painter * painter, GLAY_Context * context, const GLAY_LayoutResult * result,
    const GLAY_Environment * environment, GSHSCENE_Store * store, GSHSCENE_List ** list, GLAYPAINT_Report ** report,
    GLAYPAINT_Error * error) {
  GSHSCENE_List * made = NULL;
  GLAYPAINT_Report * noted = NULL;
  GLAYPAINT_Result r;
  if (!painter) {
    return fail(error, GLAYPAINT_ERR_INVALID, "painter", "no painter");
  }
  if (!context) {
    return fail(error, GLAYPAINT_ERR_INVALID, "context", "no layout context");
  }
  if (!result) {
    return fail(error, GLAYPAINT_ERR_INVALID, "result", "no layout result");
  }
  if (!environment) {
    return fail(error, GLAYPAINT_ERR_INVALID, "environment", "no environment");
  }
  if (!store) {
    return fail(error, GLAYPAINT_ERR_INVALID, "store", "no scene store");
  }
  if (!list) {
    return fail(error, GLAYPAINT_ERR_INVALID, "list", "no place to put the list");
  }
  r = glaypaint_report_create(&painter->allocator, &noted);
  if (r != GLAYPAINT_OK) {
    return fail(error, r, NULL, "out of memory");
  }
  /* The lowering is built from slice 5.2 on: until then nothing is drawn, and the report says so. */
  r = glaypaint_report_refuse(noted, "paint-list", "5.2");
  if (r != GLAYPAINT_OK) {
    glaypaint_report_destroy(noted);
    return fail(error, r, NULL, "out of memory");
  }
  if (painter->strict) {
    if (report) {
      *report = noted;
    } else {
      glaypaint_report_destroy(noted);
    }
    return fail(error, GLAYPAINT_ERR_UNSUPPORTED, "paint-list", "painting is not built yet");
  }
  if (gshscene_list_create(NULL, NULL, store, &made) != GSHSCENE_OK) {
    glaypaint_report_destroy(noted);
    return fail(error, GLAYPAINT_ERR_OOM, NULL, "out of memory making the list");
  }
  if (gshscene_list_close(made) != GSHSCENE_OK) {
    gshscene_list_destroy(made);
    glaypaint_report_destroy(noted);
    return fail(error, GLAYPAINT_ERR_INTERNAL, NULL, "the scene refused to close an empty list");
  }
  *list = made;
  if (report) {
    *report = noted;
  } else {
    glaypaint_report_destroy(noted);
  }
  return GLAYPAINT_OK;
}
