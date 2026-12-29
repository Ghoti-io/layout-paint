/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout Paint.
 *
 * Ghoti.io Layout Paint is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3 as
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
 * The characters of a drawn glyph run, given to the scene beside it (GSHSCENE_Run_Text). They change no pixel: a sink that keeps
 * text as text reads them.
 */

#ifndef GHOTI_IO_GLAYPAINT_RUNTEXT_H
#define GHOTI_IO_GLAYPAINT_RUNTEXT_H

#include <ghoti.io/layout-paint/macros.h>

#include "text_internal.h"

/** What each of `g->count` glyphs stands for, into `out`. */
GLAYPAINT_Result glaypaint__runtext_pieces(GLAYPAINT_Text * t, const TextGlyphs * g, TextPiece * out);

/**
 * Give the characters of the `n` glyphs of `run` to the items that draw it in the list, from item `from` of `list` on: the first such item
 * takes them and every other takes a text of no characters, so that a writer has them once. `silent`: every item draws a copy (a shadow)
 * and takes none. A run with a glyph whose characters are not known is left without a text.
 */
GLAYPAINT_Result glaypaint__runtext_label(GLAYPAINT_Text * t, const GSHSCENE_List * list, size_t from, const GSHSCENE_Resource * run,
    const TextPiece * pieces, size_t n, bool silent);

#endif
