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

#include "bounds.h"
#include "far.h"
#include "shield.h"
#include <ghoti.io/layout-paint/macros.h>

#include "internal.h"

#include <stdio.h>
#include <string.h>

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
  if (options->size < offsetof(GLAYPAINT_Options, tree) + sizeof options->tree || !options->registry) {
    return fail(error, GLAYPAINT_ERR_INVALID, "registry", "the painter reads computed values and needs the registry the layout used");
  }
  allocator = options->allocator ? options->allocator : glaypaint_allocator_default();
  painter = allocator->calloc_fn(allocator->ctx, 1, sizeof *painter);
  if (!painter) {
    return fail(error, GLAYPAINT_ERR_OOM, NULL, "out of memory");
  }
  painter->allocator = *allocator;
  painter->limits = limits;
  painter->strict = options->strict;
  painter->registry = options->registry;
  painter->tree = options->tree;
  if (options->size >= offsetof(GLAYPAINT_Options, content) + sizeof options->content) {
    painter->content = options->content;
  }
  if (options->size >= offsetof(GLAYPAINT_Options, scrollbar_buttons) + sizeof options->scrollbar_buttons) {
    painter->scrollbar_buttons = options->scrollbar_buttons;
  }
  if (options->size >= offsetof(GLAYPAINT_Options, platform) + sizeof options->platform) {
    painter->platform = options->platform;
  }
  if (options->size >= offsetof(GLAYPAINT_Options, highlights) + sizeof options->highlights) {
    painter->highlights = options->highlights;
  }
  if (options->size >= offsetof(GLAYPAINT_Options, widgets) + sizeof options->widgets) {
    painter->widgets = options->widgets;
  }
  if (options->size >= offsetof(GLAYPAINT_Options, print_economy) + sizeof options->print_economy) {
    painter->print_economy = options->print_economy;
  }
  if (options->size >= offsetof(GLAYPAINT_Options, forced_backplate) + sizeof options->forced_backplate) {
    painter->forced_backplate = options->forced_backplate;
  }
  if (options->size >= offsetof(GLAYPAINT_Options, exact_glyph_positions) + sizeof options->exact_glyph_positions) {
    painter->exact_glyph_positions = options->exact_glyph_positions;
  }
  if (options->size >= offsetof(GLAYPAINT_Options, target_space) + sizeof options->target_space) {
    if (options->target_space < GLAYPAINT_TARGET_SRGB || options->target_space > GLAYPAINT_TARGET_REC2020) {
      allocator->free_fn(allocator->ctx, painter);
      return fail(error, GLAYPAINT_ERR_INVALID, "target_space", "not a target space");
    }
    painter->target_space = options->target_space;
  }
  if (options->size >= offsetof(GLAYPAINT_Options, tag_user) + sizeof options->tag_user) {
    painter->tag = options->tag;
    painter->tag_user = options->tag_user;
  }
  {
    GLAYPAINT_Result r = glaypaint__props_init(painter, error);
    if (r != GLAYPAINT_OK) {
      glaypaint_painter_destroy(painter);
      return r;
    }
  }
  *out = painter;
  return GLAYPAINT_OK;
}

void glaypaint_painter_destroy(GLAYPAINT_Painter * painter) {
  if (painter) {
    glaypaint__images_free(painter);
    glaypaint__pages_free(painter->pages);
    painter->allocator.free_fn(painter->allocator.ctx, painter->refused);
    painter->allocator.free_fn(painter->allocator.ctx, painter->svg_props);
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
  GLAYPAINT_Shield shield;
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
  if (glaypaint__pages_find(painter->pages, result) == SIZE_MAX && glaypaint__pages_recorded(painter->pages) && glaypaint__is_page(result)) {
    return fail(error, GLAYPAINT_ERR_INVALID, "result", "a page that glaypaint_painter_give_page() was not given");
  }
  if (glaypaint__pages_find(painter->pages, result) == SIZE_MAX && !glaypaint__page_alone(result)) {
    return fail(error, GLAYPAINT_ERR_INVALID, "result", "a page of a document that goes on to others, which glaypaint_painter_set_pages() was not given");
  }
  if (glaypaint__pages_recorded(painter->pages)) {
    const size_t at = glaypaint__pages_find(painter->pages, result);
    const size_t missing = at == SIZE_MAX ? SIZE_MAX : glaypaint__pages_missing(painter->pages, at);
    if (missing != SIZE_MAX) {
      char message[128];
      snprintf(message, sizeof message, "page %zu cannot be painted without page %zu, which was not given", at + 1, missing + 1);
      return fail(error, GLAYPAINT_ERR_INVALID, "pages", message);
    }
  }
  r = glaypaint_report_create(&painter->allocator, &noted);
  if (r != GLAYPAINT_OK) {
    return fail(error, r, NULL, "out of memory");
  }
  if (gshscene_list_create(NULL, NULL, store, &made) != GSHSCENE_OK) {
    glaypaint_report_destroy(noted);
    return fail(error, GLAYPAINT_ERR_OOM, NULL, "out of memory making the list");
  }
  memset(&shield, 0, sizeof shield);
  painter->shield = &shield;
  r = glaypaint__lower(painter, context, result, environment, store, made, noted, error);
  painter->shield = NULL;
  if (r != GLAYPAINT_OK) {
    glaypaint__shield_free(&painter->allocator, &shield);
    gshscene_list_destroy(made);
    glaypaint_report_destroy(noted);
    return r;
  }
  if (painter->strict && glaypaint_report_refusal_count(noted) > 0) {
    const GLAYPAINT_Refusal * first = glaypaint_report_refusal(noted, 0);
    gshscene_list_destroy(made);
    glaypaint__shield_free(&painter->allocator, &shield);
    if (report) {
      *report = noted;
    } else {
      glaypaint_report_destroy(noted);
    }
    return fail(error, GLAYPAINT_ERR_UNSUPPORTED, first->property, "a property or feature is not drawn yet");
  }
  if (gshscene_list_close(made) != GSHSCENE_OK) {
    gshscene_list_destroy(made);
    glaypaint__shield_free(&painter->allocator, &shield);
    glaypaint_report_destroy(noted);
    return fail(error, GLAYPAINT_ERR_INTERNAL, NULL, "the scene refused to close the list");
  }
  r = glaypaint__shield_apply(&painter->allocator, store, &shield, painter->limits.max_items, &made);
  glaypaint__shield_free(&painter->allocator, &shield);
  if (r != GLAYPAINT_OK) {
    gshscene_list_destroy(made);
    glaypaint_report_destroy(noted);
    return fail(error, r, NULL, r == GLAYPAINT_ERR_LIMIT ? "the painting is past a limit" : "a filter could not be kept off a frame");
  }
  if ((r = glaypaint__far_trim(&painter->allocator, store, &made)) != GLAYPAINT_OK) {
    gshscene_list_destroy(made);
    glaypaint_report_destroy(noted);
    return fail(error, r, NULL, "what is far outside the picture could not be left out");
  }
  if ((r = glaypaint__bounds_check(&painter->allocator, made, &painter->limits)) != GLAYPAINT_OK) {
    gshscene_list_destroy(made);
    glaypaint_report_destroy(noted);
    return fail(error, r, NULL, r == GLAYPAINT_ERR_LIMIT ? "the painting is past a limit" : "the list could not be checked");
  }
  *list = made;
  if (report) {
    *report = noted;
  } else {
    glaypaint_report_destroy(noted);
  }
  return GLAYPAINT_OK;
}
