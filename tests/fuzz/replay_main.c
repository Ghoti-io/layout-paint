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
 * The fuzz target's committed seeds, fed once each through LLVMFuzzerTestOneInput in an ordinary build with the build's own compiler,
 * so that an input a campaign kept is a test. It fails on no input, which would report success over nothing; a crash fails the run,
 * naming the file it was reading.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size);

int main(int argc, char ** argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: replay FILE...\n");
    return 2;
  }
  for (int i = 1; i < argc; i++) {
    FILE * f = fopen(argv[i], "rb");
    static uint8_t bytes[1u << 16];
    size_t n;
    if (!f) {
      fprintf(stderr, "replay: cannot open %s\n", argv[i]);
      return 2;
    }
    n = fread(bytes, 1, sizeof bytes, f);
    fclose(f);
    fprintf(stderr, "replay: %s\n", argv[i]); /* the last name printed is the input a crash came from */
    LLVMFuzzerTestOneInput(bytes, n);
#ifdef GLAYPAINT_REPLAY_PLANT
    abort(); /* the gate's plant: a crash after the first input, which the gate must see */
#endif
  }
  printf("replay: %d inputs, no crash\n", argc - 1);
  return 0;
}
