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
 * The limits checked over the finished list. Nothing here is installed.
 */

#ifndef GHOTI_IO_GLAYPAINT_BOUNDS_H
#define GHOTI_IO_GLAYPAINT_BOUNDS_H

#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/layout-paint/allocator.h>
#include <ghoti.io/layout-paint/limits.h>

#include <ghoti.io/shape-scene/list.h>

/** ::GLAYPAINT_ERR_LIMIT when `list`, with the pictures it draws, is past a limit on groups, glyph runs, nesting or picture bytes. */
GLAYPAINT_Result glaypaint__bounds_check(const GLAYPAINT_Allocator * al, const GSHSCENE_List * list, const GLAYPAINT_Limits * limits);

#endif
