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
 * Prints layout's property ledger as the painter's drawn-state table reads it: one line per entry, tab-separated: name,
 * role (layout, inline, paint, none, shorthand), paint_steps, alias_of (- for none). The painter's table
 * (documentation/paint-ledger.tsv) is checked against this, so a property the ledger gains cannot go unclassified.
 */

#include <ghoti.io/layout/ledger.h>

#include <stdio.h>

static const char * role(GLAY_PropertyRole r) {
  switch (r) {
  case GLAY_PROPERTY_LAYOUT:
    return "layout";
  case GLAY_PROPERTY_INLINE:
    return "inline";
  case GLAY_PROPERTY_PAINT:
    return "paint";
  case GLAY_PROPERTY_NONE:
    return "none";
  case GLAY_PROPERTY_SHORTHAND:
    return "shorthand";
  }
  return "unknown";
}

int main(void) {
  size_t n = glay_property_ledger_count();
  if (n == 0) {
    fprintf(stderr, "dump: the ledger has no entry\n");
    return 1;
  }
  for (size_t i = 0; i < n; i++) {
    const GLAY_PropertyEntry * e = glay_property_ledger_at(i);
    printf("%s\t%s\t%s\t%s\n", e->name, role(e->role), e->paint_steps ? e->paint_steps : "-", e->alias_of ? e->alias_of : "-");
  }
  return 0;
}
