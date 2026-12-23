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
 * The elements of the document that a box's `filter`, `clip-path` and `mask-image` name by `url(#id)`, lowered by vector for the box
 * (Filter Effects 1, "filter"; CSS Masking 1, "clip-path" and "mask-image"). See documentation/design.md, section 18.
 */

#ifndef GHOTI_IO_GLAYPAINT_EFFECTS_H
#define GHOTI_IO_GLAYPAINT_EFFECTS_H

#include <ghoti.io/layout-paint/macros.h>

#include "paintimg.h"

#include <ghoti.io/vector/vector.h>

/** What one painting knows of the `svg` elements it was asked about: their documents and lowering sessions. */
typedef struct GLAYPAINT_Effects GLAYPAINT_Effects;

/** A session cache for one painting, its resources made in `store`; NULL when memory is out. */
GLAYPAINT_Effects * glaypaint__effects_new(const GLAYPAINT_Painter * painter, GSHSCENE_Store * store);
void glaypaint__effects_free(GLAYPAINT_Effects * effects);

/** The name a `url()` with request modifiers is refused under, where the caller's table has no way to be told them. */
#define GLAYPAINT_URL_REQUEST "url()-request-modifiers"

/** The request modifiers of a `url()` (to free with gmark_css_url_request_free()), NULL for none (image.c). */
GLAYPAINT_Result glaypaint__url_request(const GMARK_CSS_Value * url, GMARK_CSS_Url_Request ** out);

/**
 * What a document that the `url()` value `url` (or NULL) of an element of style `style` names is passed (CSS Linked Parameters 1, 2): the
 * element's `link-parameters`, the directives of the URL's `fragment` and the `param()` of `url`. A value that cannot be worked out is a
 * refusal, with the list empty. Clear `out` with gmark_css_link_parameters_clear() (image.c).
 */
GLAYPAINT_Result glaypaint__link_parameters(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Value * url,
    const char * fragment, size_t length, GMARK_CSS_Link_Parameters * out);

/** Whether `v` is a `url()`. */
bool glaypaint__is_url(const GMARK_CSS_Value * v);

/**
 * The effect of `kind` that the `url()` value `v` of an element of style `style` names, for the border box `box` of an element of zoom `zoom` drawn through `s->map`.
 * `local` receives the map of the box's own space (CSS px from its top left corner) to the space of `s->map`'s target, which is what
 * the effect's resources are placed by. `out->state` is GVEC_EFFECT_NONE where nothing is to be done (no such element, or a form that is
 * refused by name, as `property`), else GVEC_EFFECT_APPLY or GVEC_EFFECT_HIDES. Release `out` with gvec_effect_release().
 */
/**
 * Whether the `mask-image` value `v` names a `mask` element rather than an image: any `url(#id)`, or a URL of another document whose
 * fragment is a `mask` there.
 */
bool glaypaint__is_mask_reference(const GLAYPAINT_Painter * painter, const GMARK_CSS_Value * v);

GLAYPAINT_Result glaypaint__effect(const GLAYPAINT_Surface * s, const GMARK_CSS_Computed_Style * style, const GLAYPAINT_Rect * box, double zoom, const GMARK_CSS_Value * v,
    GVEC_Effect_Kind kind, uint32_t mask_mode, const char * property, bool source_tainted, GVEC_Effect * out, GLAYPAINT_Aff * local);

#endif // GHOTI_IO_GLAYPAINT_EFFECTS_H
