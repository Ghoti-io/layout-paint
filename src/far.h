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
 * What the finished list draws far outside the picture. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_FAR_H
#define GHOTI_IO_GLAYPAINT_FAR_H

#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/layout-paint/allocator.h>
#include <ghoti.io/layout-paint/painter.h>

#include <ghoti.io/shape-scene/list.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * How far from the origin a list is drawn, in device pixels each way: 2^23, half of the 2^24 a sink's coordinates may reach.
 *
 * Every transform of the page is in the items' maps when the list is trimmed, those round a nested document too, so nothing the painter does
 * moves a trimmed edge. What may come after is the caller's own transform of the finished list. Moved or scaled up by it, a trimmed edge stays
 * within the sink's 2^24 while the scale is at most 2 (or the move at most 2^23). Scaled down by s, the edge is 2^23 s from the origin:
 * past the end of a picture of 4096 pixels while s is over 1/2048.
 */
#define GLAYPAINT_FAR 8388608.0

/** Record `it`, an item read back from a list, in `list` with `resource` for its own. */
GSHSCENE_Result glaypaint__record(GSHSCENE_List * list, const GSHSCENE_Item * it, const GSHSCENE_Resource * resource);

/**
 * Take what is more than GLAYPAINT_FAR from the origin out of the closed list `*list`: an item that is wholly that far is left out, and the
 * straight and the far parts of an outline that reaches that far are brought in to it. What is nearer is drawn as it was, to the bit. `*list` is
 * replaced (and the old one destroyed) when anything in it reaches that far, and is left as it is otherwise, and on failure.
 *
 * An outline with a slanted or curved part that crosses the limit is left as it is, for the sink to refuse by name, and so is what
 * is in a group whose filter may move it into the picture.
 */
GLAYPAINT_Result glaypaint__far_trim(const GLAYPAINT_Allocator * al, GSHSCENE_Store * store, GSHSCENE_List ** list);

#ifdef __cplusplus
}
#endif

#endif
