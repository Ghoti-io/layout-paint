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
 * Subresource integrity (https://www.w3.org/TR/SRI/): whether a file's bytes match the metadata an `integrity()` modifier gives. Included
 * by render.c; nothing here is shared with any other file.
 */

#include <ghoti.io/security/sha256.h>
#include <ghoti.io/security/sha384.h>
#include <ghoti.io/security/sha512.h>

/** Whether the base64 `text` (with the URL alphabet too, as browsers read it) spells the `n` bytes of `digest`. */
static bool ig_spells(const char * text, size_t length, const unsigned char * digest, size_t n) {
  static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t at = 0;
  for (size_t bit = 0; bit < n * 8; bit += 6, at++) {
    unsigned six = 0;
    char c;
    for (size_t b = bit; b < bit + 6; b++) {
      six = six << 1 | (b < n * 8 ? digest[b / 8] >> (7 - b % 8) & 1u : 0u);
    }
    if (at >= length) {
      return false;
    }
    c = text[at] == '-' ? '+' : text[at] == '_' ? '/' : text[at];
    if (c != alphabet[six]) {
      return false;
    }
  }
  while (at < length && text[at] == '=') {
    at++;
  }
  return at == length;
}

/**
 * Whether the file at `path` matches `metadata`: one of the hashes of the strongest algorithm it names is the file's. Metadata that names no
 * algorithm known here asks for nothing, as the specification has it. A file that cannot be read matches nothing.
 */
static bool ig_matches(const char * path, const char * metadata, size_t length) {
  static const char * const names[] = {"sha256-", "sha384-", "sha512-"};
  int strongest = -1;
  bool matched = false;
  size_t size = 0;
  char * bytes;
  FILE * f = fopen(path, "rb");
  if (!f) {
    return false;
  }
  fclose(f);
  bytes = read_file(path, &size);
  for (size_t i = 0; i < length;) {
    size_t from, end;
    if (strchr(" \t\r\n\f", metadata[i])) {
      i++;
      continue;
    }
    for (from = i; i < length && !strchr(" \t\r\n\f", metadata[i]); i++) {
    }
    for (end = from; end < i && metadata[end] != '?'; end++) { /* options follow a `?` and none is defined */
    }
    for (int k = 0; k < 3; k++) {
      unsigned char digest[64];
      size_t n = k == 0 ? 32 : k == 1 ? 48 : 64;
      if (end - from < 7 || strncasecmp(metadata + from, names[k], 7) != 0 || k < strongest) {
        continue;
      }
      if (k > strongest) {
        strongest = k;
        matched = false;
      }
      if ((k == 0 ? gsec_sha256(bytes, size, digest) : k == 1 ? gsec_sha384(bytes, size, digest) : gsec_sha512(bytes, size, digest)) != GSEC_OK) {
        die(path, "hashing");
      }
      matched |= ig_spells(metadata + from + 7, end - from - 7, digest, n);
    }
  }
  free(bytes);
  return strongest < 0 || matched;
}
