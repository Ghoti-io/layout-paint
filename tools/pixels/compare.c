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
 * The pixel gate's comparator: the only reader of PNG in the gate (through the image library, so no imaging library
 * stands behind a verdict). A picture is a PNG or a PAM (P7, RGB_ALPHA, 8 bit, which render writes); it is made straight
 * RGBA8 and flattened over the canvas's white, and every comparison is of RGB.
 *
 *   compare distance A B                       the largest channel difference and how many pixels differ
 *   compare exact A B                          pass when no pixel differs
 *   compare envelope DELTA PPM OURS B1 B2      pass when at most PPM of every million pixels of OURS have a channel
 *                                              outside the range of B1 and B2 on that channel, widened by DELTA
 *   compare textink INK MASS OURS REF          pass when the ink (pixels INK levels or more from the corner pixel) of
 *                                              the two pictures forms the same number of 8-connected marks, each
 *                                              mark's box within 1 px of its partner's on every side, and the
 *                                              coverage mass of each, with the fainter pixels that touch it, within MASS
 *                                              per mille
 *   compare near RADIUS DELTA COUNT MASS OURS REF [X Y U V W H]
 *                                              for whole pages (tools/mixed), where marks touch: pass when every pixel of OURS lies
 *                                              in the range of the pixels within RADIUS of it in REF, widened by DELTA, and the same the
 *                                              other way round, but for COUNT of them (`outside` and `lost`; `x0` to `y1` hold them), and no
 *                                              square of 32 pixels has a sum that is off by more than MASS per mille of full ink.
 *                                              With six more numbers the W by H pixels at X, Y of OURS are compared with those at U, V
 *                                              of REF
 *   compare blank A                            pass when the picture is one uniform color
 *   compare size A                             print the width and height
 *
 * One line is printed, "VERDICT key=value ...", VERDICT being PASS, FAIL or ERROR; the exit status is 0, 1 or 2.
 * Pictures of different sizes fail every comparison, naming both sizes.
 */

#include <ghoti.io/image/codec.h>
#include <ghoti.io/image/doc.h>
#include <ghoti.io/image/ops.h>
#include <ghoti.io/image/raster.h>
#include <ghoti.io/image/stream.h>

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DIM 16384u

typedef struct Picture {
  uint32_t w, h;
  uint8_t * rgb; /* w * h * 3 */
} Picture;

static int fail_error(const char * what, const char * path) {
  printf("ERROR %s file=%s\n", what, path);
  return 2;
}

static uint8_t * read_file(const char * path, size_t * size) {
  FILE * f = fopen(path, "rb");
  uint8_t * data = NULL;
  size_t used = 0, capacity = 0;
  if (!f) {
    return NULL;
  }
  for (;;) {
    uint8_t * bigger;
    size_t got;
    if (used == capacity) {
      capacity = capacity ? capacity * 2 : 65536;
      if (capacity > ((size_t)1 << 30) || !(bigger = realloc(data, capacity))) {
        free(data);
        fclose(f);
        return NULL;
      }
      data = bigger;
    }
    got = fread(data + used, 1, capacity - used, f);
    used += got;
    if (got == 0) {
      break;
    }
  }
  fclose(f);
  *size = used;
  return data;
}

static int is_straight_rgba8(const GIMG_Pixel_Format * f) {
  return f->channel_model == GIMG_CHANNEL_RGBA && f->channel_count == 4 && f->bits_per_channel[0] == 8 &&
      f->bits_per_channel[1] == 8 && f->bits_per_channel[2] == 8 && f->bits_per_channel[3] == 8 &&
      f->alpha_form == GIMG_ALPHA_STRAIGHT;
}

/* RGBA to RGB over white; the rounding is the nearest integer, ties up. */
static void flatten(const uint8_t * rgba, size_t stride, Picture * p) {
  for (uint32_t y = 0; y < p->h; y++) {
    for (uint32_t x = 0; x < p->w; x++) {
      const uint8_t * s = rgba + (size_t)y * stride + (size_t)x * 4;
      uint8_t * d = p->rgb + ((size_t)y * p->w + x) * 3;
      unsigned a = s[3];
      for (int c = 0; c < 3; c++) {
        d[c] = (uint8_t)((s[c] * a + 255u * (255u - a) + 127u) / 255u);
      }
    }
  }
}

static int load_pam(const uint8_t * bytes, size_t size, Picture * p) {
  unsigned w = 0, h = 0, depth = 0, maxval = 0;
  char tuple[32] = "";
  const char * text = (const char *)bytes;
  const char * end = NULL;
  size_t at = 0;
  if (size < 3 || memcmp(bytes, "P7\n", 3) != 0) {
    return 0;
  }
  at = 3;
  while (at < size) {
    const char * line = text + at;
    const char * nl = memchr(line, '\n', size - at);
    char copy[64];
    size_t n;
    if (!nl) {
      return 0;
    }
    n = (size_t)(nl - line);
    if (n >= sizeof copy) {
      return 0;
    }
    memcpy(copy, line, n);
    copy[n] = 0;
    at += n + 1;
    if (strcmp(copy, "ENDHDR") == 0) {
      end = nl + 1;
      break;
    }
    if (sscanf(copy, "WIDTH %u", &w) == 1 || sscanf(copy, "HEIGHT %u", &h) == 1 || sscanf(copy, "DEPTH %u", &depth) == 1 ||
        sscanf(copy, "MAXVAL %u", &maxval) == 1 || sscanf(copy, "TUPLTYPE %31s", tuple) == 1) {
      continue;
    }
    return 0;
  }
  if (!end || depth != 4 || maxval != 255 || strcmp(tuple, "RGB_ALPHA") != 0 || w == 0 || h == 0 || w > MAX_DIM ||
      h > MAX_DIM || size - (size_t)(end - text) != (size_t)w * h * 4) {
    return 0;
  }
  p->w = w;
  p->h = h;
  p->rgb = malloc((size_t)w * h * 3);
  if (!p->rgb) {
    return 0;
  }
  flatten((const uint8_t *)end, (size_t)w * 4, p);
  return 1;
}

static int load_png(const uint8_t * bytes, size_t size, Picture * p) {
  GIMG_Stream * stream = NULL;
  GIMG_Diagnostics diag = GIMG_DIAGNOSTICS_INIT;
  GIMG_Doc * doc = NULL;
  GIMG_Raster * raster = NULL;
  GIMG_Raster * converted = NULL;
  int ok = 0;
  if (gimg_stream_create_memory(bytes, size, &stream) != GIMG_OK) {
    return 0;
  }
  if (gimg_doc_load(stream, NULL, &diag, &doc) == GIMG_OK && gimg_doc_item_count(doc) >= 1 &&
      gimg_item_decode(gimg_doc_item(doc, 0), NULL, &raster) == GIMG_OK && raster) {
    const GIMG_Raster * use = raster;
    if (!is_straight_rgba8(gimg_raster_format(raster))) {
      if (gimg_ops_convert_pixel_format(raster, &GIMG_PIXEL_RGBA8, &converted) != GIMG_OK) {
        goto done;
      }
      use = converted;
    }
    p->w = gimg_raster_width(use);
    p->h = gimg_raster_height(use);
    if (p->w == 0 || p->h == 0 || p->w > MAX_DIM || p->h > MAX_DIM) {
      goto done;
    }
    p->rgb = malloc((size_t)p->w * p->h * 3);
    if (!p->rgb) {
      goto done;
    }
    flatten((const uint8_t *)gimg_raster_pixels_const(use), gimg_raster_stride_bytes(use), p);
    ok = 1;
  }
done:
  gimg_raster_destroy(converted);
  gimg_raster_destroy(raster);
  if (doc) {
    gimg_doc_destroy(doc);
  }
  gimg_diagnostics_destroy(&diag);
  gimg_stream_destroy(stream);
  return ok;
}

static int load(const char * path, Picture * p) {
  size_t size = 0;
  uint8_t * bytes = read_file(path, &size);
  int ok;
  memset(p, 0, sizeof *p);
  if (!bytes) {
    return fail_error("unreadable", path);
  }
  ok = size >= 3 && memcmp(bytes, "P7\n", 3) == 0 ? load_pam(bytes, size, p) : load_png(bytes, size, p);
  free(bytes);
  if (!ok) {
    return fail_error("does not decode as a PNG or a PAM", path);
  }
  return 0;
}

static int same_size(const Picture * a, const Picture * b) {
  if (a->w == b->w && a->h == b->h) {
    return 1;
  }
  printf("FAIL size=%ux%u-vs-%ux%u\n", a->w, a->h, b->w, b->h);
  return 0;
}

static int parse_uint(const char * s, uint64_t * out) {
  char * end;
  unsigned long long v;
  if (!*s || *s == '-') {
    return 0;
  }
  v = strtoull(s, &end, 10);
  if (*end) {
    return 0;
  }
  *out = v;
  return 1;
}

static int cmd_distance(const Picture * a, const Picture * b, int require_zero) {
  uint64_t differ = 0, total = (uint64_t)a->w * a->h;
  unsigned max = 0;
  if (!same_size(a, b)) {
    return 1;
  }
  for (uint64_t i = 0; i < total; i++) {
    int d = 0;
    for (int c = 0; c < 3; c++) {
      int x = a->rgb[i * 3 + (unsigned)c] - b->rgb[i * 3 + (unsigned)c];
      x = x < 0 ? -x : x;
      if ((unsigned)x > max) {
        max = (unsigned)x;
      }
      d |= x != 0;
    }
    differ += (uint64_t)d;
  }
  printf("%s max=%u differ=%" PRIu64 " total=%" PRIu64 "\n", differ == 0 || !require_zero ? "PASS" : "FAIL", max, differ, total);
  return differ == 0 || !require_zero ? 0 : 1;
}

static int cmd_envelope(uint64_t delta, uint64_t ppm, const Picture * o, const Picture * a, const Picture * b) {
  uint64_t outside = 0, total = (uint64_t)o->w * o->h;
  if (!same_size(o, a) || !same_size(o, b)) {
    return 1;
  }
  for (uint64_t i = 0; i < total; i++) {
    int out = 0;
    for (int c = 0; c < 3; c++) {
      int v = o->rgb[i * 3 + (unsigned)c], x = a->rgb[i * 3 + (unsigned)c], y = b->rgb[i * 3 + (unsigned)c];
      int lo = (x < y ? x : y) - (int)delta, hi = (x > y ? x : y) + (int)delta;
      out |= v < lo || v > hi;
    }
    outside += (uint64_t)out;
  }
  /* outside / total <= ppm / 1e6, without a division or a float */
  {
    int pass = outside * 1000000u <= ppm * total;
    printf("%s outside=%" PRIu64 " total=%" PRIu64 " delta=%" PRIu64 " ppm=%" PRIu64 "\n", pass ? "PASS" : "FAIL", outside, total, delta, ppm);
    return pass ? 0 : 1;
  }
}

typedef struct Mark {
  uint32_t x0, y0, x1, y1;
  uint64_t mass; /* sum of the per-pixel ink in levels, the fainter pixels that touch the mark with it */
} Mark;

/* The 8-connected marks of the ink, ordered by (y0, x0); *count is -1 when the marks do not fit. */
static Mark * marks(const Picture * p, unsigned ink, long * count) {
  size_t total = (size_t)p->w * p->h;
  uint8_t * level = malloc(total);
  uint8_t * faint = malloc(total);                      /* what is under the threshold */
  uint32_t * weighed = calloc(total, sizeof *weighed);  /* the last mark, from 1, that took this faint pixel */
  uint32_t * stack = malloc(total * sizeof *stack);
  uint8_t * seen = calloc(total, 1);
  Mark * list = NULL;
  size_t n = 0, capacity = 0;
  const uint8_t * bg = p->rgb;
  *count = -1;
  if (!level || !faint || !weighed || !stack || !seen) {
    goto done;
  }
  for (size_t i = 0; i < total; i++) {
    unsigned m = 0;
    for (int c = 0; c < 3; c++) {
      int d = p->rgb[i * 3 + (unsigned)c] - bg[c];
      unsigned x = (unsigned)(d < 0 ? -d : d);
      m = x > m ? x : m;
    }
    level[i] = (uint8_t)(m >= ink ? m : 0);
    faint[i] = (uint8_t)(m >= ink ? 0 : m);
  }
  for (size_t i = 0; i < total; i++) {
    size_t top = 0;
    Mark m;
    if (!level[i] || seen[i]) {
      continue;
    }
    m = (Mark){p->w, p->h, 0, 0, 0};
    stack[top++] = (uint32_t)i;
    seen[i] = 1;
    while (top) {
      uint32_t at = stack[--top];
      uint32_t x = at % p->w, y = at / p->w;
      m.x0 = x < m.x0 ? x : m.x0;
      m.y0 = y < m.y0 ? y : m.y0;
      m.x1 = x + 1 > m.x1 ? x + 1 : m.x1;
      m.y1 = y + 1 > m.y1 ? y + 1 : m.y1;
      m.mass += level[at];
      for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
          int64_t nx = (int64_t)x + dx, ny = (int64_t)y + dy;
          size_t to;
          if (nx < 0 || ny < 0 || nx >= (int64_t)p->w || ny >= (int64_t)p->h) {
            continue;
          }
          to = (size_t)ny * p->w + (size_t)nx;
          if (level[to] && !seen[to]) {
            seen[to] = 1;
            stack[top++] = (uint32_t)to;
          }
          /* The threshold says where a mark is, not what it weighs: a mark moved by a fraction of a pixel keeps its mass, part
             of it in an edge column too faint to count as ink. In a dot three pixels wide that column is a twentieth. */
          if (faint[to] && weighed[to] != (uint32_t)n + 1u) {
            weighed[to] = (uint32_t)n + 1u;
            m.mass += faint[to];
          }
        }
      }
    }
    if (n == capacity) {
      Mark * bigger;
      capacity = capacity ? capacity * 2 : 64;
      bigger = realloc(list, capacity * sizeof *list);
      if (!bigger) {
        free(list);
        list = NULL;
        goto done;
      }
      list = bigger;
    }
    list[n++] = m;
  }
  /* Marks were found in raster order of their first pixel, which is (y0, x0) order already. */
  *count = (long)n;
done:
  free(level);
  free(faint);
  free(weighed);
  free(stack);
  free(seen);
  return list;
}

static int cmd_textink(uint64_t ink, uint64_t mass_permille, const Picture * o, const Picture * r) {
  long no = 0, nr = 0;
  Mark * mo;
  Mark * mr;
  int pass = 1;
  long first_bad = -1;
  if (!same_size(o, r)) {
    return 1;
  }
  mo = marks(o, (unsigned)ink, &no);
  mr = marks(r, (unsigned)ink, &nr);
  if (no < 0 || nr < 0) {
    free(mo);
    free(mr);
    printf("ERROR marks did not fit in memory\n");
    return 2;
  }
  if (no != nr) {
    printf("FAIL marks=%ld-vs-%ld\n", no, nr);
    free(mo);
    free(mr);
    return 1;
  }
  /* Each mark of ours takes a partner of its own among the reference's: the order marks are found in depends on which of two
     marks on one row reaches the threshold first, so they are not paired by index. */
  {
    char * taken = no ? calloc((size_t)no, 1) : NULL;
    if (no && !taken) {
      free(mo);
      free(mr);
      printf("ERROR marks did not fit in memory\n");
      return 2;
    }
    for (long i = 0; i < no && pass; i++) {
      long found = -1;
      for (long j = 0; j < nr && found < 0; j++) {
        int64_t d0 = (int64_t)mo[i].x0 - (int64_t)mr[j].x0, d1 = (int64_t)mo[i].y0 - (int64_t)mr[j].y0,
                d2 = (int64_t)mo[i].x1 - (int64_t)mr[j].x1, d3 = (int64_t)mo[i].y1 - (int64_t)mr[j].y1;
        int64_t dm = (int64_t)mo[i].mass - (int64_t)mr[j].mass;
        int box = d0 >= -1 && d0 <= 1 && d1 >= -1 && d1 <= 1 && d2 >= -1 && d2 <= 1 && d3 >= -1 && d3 <= 1;
        int64_t limit = (int64_t)(mr[j].mass * mass_permille / 1000u);
        if (!taken[j] && box && (dm < 0 ? -dm : dm) <= limit) {
          found = j;
        }
      }
      if (found < 0) {
        pass = 0;
        first_bad = i;
      }
      else {
        taken[found] = 1;
      }
    }
    free(taken);
  }
  if (pass) {
    printf("PASS marks=%ld ink=%" PRIu64 " mass=%" PRIu64 "\n", no, ink, mass_permille);
  } else {
    printf("FAIL mark=%ld box-or-mass marks=%ld\n", first_bad, no);
  }
  free(mo);
  free(mr);
  return pass ? 0 : 1;
}

/* The range of a channel in the pixels within `radius` of `x`, `y` on both axes, as far as the picture goes. */
static void around(const Picture * p, int64_t radius, int64_t x, int64_t y, int c, int * lo, int * hi) {
  *lo = 255;
  *hi = 0;
  for (int64_t j = y - radius; j <= y + radius; j++) {
    for (int64_t i = x - radius; i <= x + radius; i++) {
      int v;
      if (i < 0 || j < 0 || i >= (int64_t)p->w || j >= (int64_t)p->h) {
        continue;
      }
      v = p->rgb[((size_t)j * p->w + (size_t)i) * 3 + (unsigned)c];
      *lo = v < *lo ? v : *lo;
      *hi = v > *hi ? v : *hi;
    }
  }
}

#define TILE 32

/* `at` is X Y U V W H; what lies outside of either picture is not compared. */
static int cmd_near(int64_t radius, uint64_t delta, uint64_t count, uint64_t mass_permille, const Picture * o, const Picture * r, const uint64_t at[6]) {
  uint64_t outside = 0, lost = 0, worst = 0;
  int64_t x0 = INT64_MAX, y0 = INT64_MAX, x1 = 0, y1 = 0;
  const int slack = (int)delta;
  int pass;
  for (uint64_t ty = 0; ty < at[5]; ty += TILE) {
    for (uint64_t tx = 0; tx < at[4]; tx += TILE) {
      int64_t sum[3] = {0, 0, 0};
      uint64_t off = 0;
      for (uint64_t y = ty; y < ty + TILE && y < at[5]; y++) {
        for (uint64_t x = tx; x < tx + TILE && x < at[4]; x++) {
          const uint64_t ox = at[0] + x, oy = at[1] + y, rx = at[2] + x, ry = at[3] + y;
          int out = 0, gone = 0;
          if (ox >= o->w || oy >= o->h || rx >= r->w || ry >= r->h) {
            continue;
          }
          for (int c = 0; c < 3; c++) {
            const int a = o->rgb[(oy * o->w + ox) * 3 + (unsigned)c], b = r->rgb[(ry * r->w + rx) * 3 + (unsigned)c];
            int lo, hi;
            sum[c] += a - b;
            if (a - b <= slack && b - a <= slack) {
              continue;
            }
            around(r, radius, (int64_t)rx, (int64_t)ry, c, &lo, &hi);
            out |= a < lo - slack || a > hi + slack;
            around(o, radius, (int64_t)ox, (int64_t)oy, c, &lo, &hi);
            gone |= b < lo - slack || b > hi + slack;
          }
          outside += (uint64_t)out;
          lost += (uint64_t)gone;
          if (out || gone) {
            x0 = (int64_t)x < x0 ? (int64_t)x : x0;
            y0 = (int64_t)y < y0 ? (int64_t)y : y0;
            x1 = (int64_t)x + 1 > x1 ? (int64_t)x + 1 : x1;
            y1 = (int64_t)y + 1 > y1 ? (int64_t)y + 1 : y1;
          }
        }
      }
      for (int c = 0; c < 3; c++) {
        const uint64_t s = (uint64_t)(sum[c] < 0 ? -sum[c] : sum[c]);
        off = s > off ? s : off;
      }
      off = off * 1000u / (255u * TILE * TILE);
      worst = off > worst ? off : worst;
    }
  }
  pass = outside + lost <= count && worst <= mass_permille;
  printf("%s outside=%" PRIu64 " lost=%" PRIu64 " mass=%" PRIu64, pass ? "PASS" : "FAIL", outside, lost, worst);
  if (outside || lost) {
    printf(" x0=%" PRId64 " y0=%" PRId64 " x1=%" PRId64 " y1=%" PRId64, x0, y0, x1, y1);
  }
  printf("\n");
  return pass ? 0 : 1;
}

static int cmd_blank(const Picture * p) {
  size_t total = (size_t)p->w * p->h;
  for (size_t i = 1; i < total; i++) {
    if (memcmp(p->rgb, p->rgb + i * 3, 3) != 0) {
      printf("FAIL uniform=no\n");
      return 1;
    }
  }
  printf("PASS uniform=yes color=%02x%02x%02x\n", p->rgb[0], p->rgb[1], p->rgb[2]);
  return 0;
}

int main(int argc, char ** argv) {
  Picture p[3];
  uint64_t n1 = 0, n2 = 0;
  int need, rc = 2, loaded = 0;
  const char * cmd = argc > 1 ? argv[1] : "";
  if (strcmp(cmd, "near") == 0) {
    uint64_t at[6] = {0, 0, 0, 0, 0, 0}, radius = 0, count = 0;
    int whole = argc == 8, good = (whole || argc == 14) && parse_uint(argv[2], &radius) && radius <= 8 && parse_uint(argv[3], &n1) &&
            n1 <= 255 && parse_uint(argv[4], &count) && parse_uint(argv[5], &n2);
    for (int i = 0; good && !whole && i < 6; i++) {
      good = parse_uint(argv[8 + i], &at[i]) && at[i] <= MAX_DIM;
    }
    if (!good) {
      printf("ERROR usage: near RADIUS DELTA COUNT MASS OURS REF [X Y U V W H]\n");
      return 2;
    }
    for (int i = 0; i < 2; i++) {
      if (load(argv[6 + i], &p[i]) != 0) {
        goto done;
      }
      loaded++;
    }
    if (whole) {
      at[4] = p[0].w;
      at[5] = p[0].h;
    }
    rc = whole && !same_size(&p[0], &p[1]) ? 1 : cmd_near((int64_t)radius, n1, count, n2, &p[0], &p[1], at);
    goto done;
  }
  if (strcmp(cmd, "distance") == 0 || strcmp(cmd, "exact") == 0) {
    need = 2;
  } else if (strcmp(cmd, "envelope") == 0) {
    need = 3;
  } else if (strcmp(cmd, "textink") == 0) {
    need = 2;
  } else if (strcmp(cmd, "blank") == 0 || strcmp(cmd, "size") == 0) {
    need = 1;
  } else {
    printf("ERROR usage: compare distance|exact|envelope|textink|near|blank|size ...\n");
    return 2;
  }
  {
    int args = strcmp(cmd, "envelope") == 0 || strcmp(cmd, "textink") == 0 ? 2 : 0;
    int first = 2 + args;
    if (argc != first + need) {
      printf("ERROR usage: %s takes %d numbers and %d pictures\n", cmd, args, need);
      return 2;
    }
    if (args && (!parse_uint(argv[2], &n1) || !parse_uint(argv[3], &n2))) {
      printf("ERROR the numbers are not unsigned integers\n");
      return 2;
    }
    for (int i = 0; i < need; i++) {
      if (load(argv[first + i], &p[i]) != 0) {
        rc = 2;
        goto done;
      }
      loaded++;
    }
    if (strcmp(cmd, "distance") == 0) {
      rc = cmd_distance(&p[0], &p[1], 0);
    } else if (strcmp(cmd, "exact") == 0) {
      rc = cmd_distance(&p[0], &p[1], 1);
    } else if (strcmp(cmd, "envelope") == 0) {
      rc = cmd_envelope(n1, n2, &p[0], &p[1], &p[2]);
    } else if (strcmp(cmd, "textink") == 0) {
      rc = cmd_textink(n1, n2, &p[0], &p[1]);
    } else if (strcmp(cmd, "blank") == 0) {
      rc = cmd_blank(&p[0]);
    } else {
      printf("PASS width=%u height=%u\n", p[0].w, p[0].h);
      rc = 0;
    }
  }
done:
  for (int i = 0; i < loaded; i++) {
    free(p[i].rgb);
  }
  return rc;
}
