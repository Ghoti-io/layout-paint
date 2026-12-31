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
 * The pictures of the pixel gate: what an `img` element and a CSS `url()` show, read from the corpus's images beside the
 * cases (`images/`, made by images.py), decoded with the image library, and told both to layout (the natural size) and to
 * the painter (the content table). Included by render.c; nothing here is shared with any other file.
 *
 * A `src` or `url()` is `/images/NAME`, as the browsers are served it. A name that is not a file there is a picture that
 * failed to load (CSS Images 3, 2.2: an invalid image), which both browsers show as nothing for a `url()`.
 */

#include <ghoti.io/image/codec.h>
#include <ghoti.io/image/doc.h>
#include <ghoti.io/image/meta.h>
#include <ghoti.io/image/ops.h>
#include <ghoti.io/image/stream.h>
#include <ghoti.io/layout/markup_tree.h>
#include <ghoti.io/math/decimal.h>
#include <ghoti.io/vector/codec.h>
#include <ghoti.io/vector/lower.h>
#include <ghoti.io/vector/stream.h>

#include "render_integrity.h"

#include <dirent.h>
#ifdef _WIN32
#include <direct.h>
#endif

#ifndef RI_MAX
#define RI_MAX 32
#endif

/** Set by a program that prints a user's document (tools/pdf/print.c): every URL that is not `data:` is resolved by it, into
    `path`, and the corpus's `/images/` are not read. It returns false for a URL that is not to be read, and it must accept
    only a regular file. NULL for the gate. */
static bool (*g_ri_local)(const char * url, size_t length, char * path, size_t size);

typedef struct RiImage {
  char name[512];
  char path[4800]; ///< Its file.
  GIMG_Doc * doc;
  GIMG_Raster * raster;
  /** What `image-animation: stopped` shows (the cover frame, else the first frame) and what the others show (ri_animation_frames). All are `raster` for a picture that is not animated. */
  GIMG_Raster * stopped, * paused, * playing, * running;
  GIMG_Raster * extra[4]; ///< The rasters of the animation's own pictures, which `ri_free` destroys.
  size_t extra_count;
  int orientation;
  double resolution; ///< Image pixels per CSS px, from the file's pixel density; 0 for none.
  bool loaded;
  /** An SVG image: its bytes and natural dimensions in CSS px (0: none), in place of the rasters above. */
  char * svg;
  size_t svg_length;
  double natural_w, natural_h, ratio;
  bool empty;          /**< A natural width or height of 0: it draws nothing. */
  char view[256];      /**< The fragment the three are for. */
} RiImage;

static RiImage g_ri[RI_MAX];
static size_t g_ri_count;
static char g_ri_dir[4096];
static double g_ri_ratio = 1, g_ri_width = 800; ///< The device pixels per CSS px and the width of the page, which choose among the pictures of a `srcset`.

static void ri_set_directory(const char * case_path) {
  const char * slash = strrchr(case_path, '/');
  size_t n = slash ? (size_t)(slash - case_path) : 0;
  if (n + 12 >= sizeof g_ri_dir) {
    die("the case path is too long", case_path);
  }
  memcpy(g_ri_dir, case_path, n);
  snprintf(g_ri_dir + n, sizeof g_ri_dir - n, "%s../images", n ? "/" : "");
}

/**
 * An animated image's own pictures for the harness. The painter says which `image-animation` the element has; the caller answers with
 * the frame, and this harness's clock is made so that each answer is told from the others: `stopped` takes the cover frame, else the
 * first frame (CSS Image Animation 1), `paused` the first frame (the harness's animation had not been playing when it was paused),
 * `normal` the second frame (the frame of the shared timeline now) and `running` the third (the element's own timeline, begun earlier).
 */
static void ri_animation_frames(RiImage * ri) {
  size_t count = gimg_doc_item_count(ri->doc), frames = 0;
  GIMG_Raster * frame[3] = {NULL, NULL, NULL}, * cover = NULL;
  for (size_t i = 0; i < count; i++) {
    GIMG_Item * item = gimg_doc_item(ri->doc, i);
    GIMG_Item_Role role = gimg_item_role(item);
    GIMG_Raster * r = NULL;
    if (role != GIMG_ITEM_FRAME && role != GIMG_ITEM_STATIC_IMAGE) {
      continue;
    }
    if (gimg_item_decode(item, NULL, &r) != GIMG_OK || !r) {
      continue;
    }
    if (role == GIMG_ITEM_STATIC_IMAGE) {
      cover = r;
    }
    else if (frames < 3) {
      frame[frames++] = r;
    }
    else {
      gimg_raster_destroy(r);
    }
  }
  if (frames == 0) {
    gimg_raster_destroy(cover);
    return;
  }
  ri->stopped = cover ? cover : frame[0];
  ri->paused = frame[0];
  ri->playing = frames > 1 ? frame[1] : frame[0];
  ri->running = frames > 2 ? frame[2] : ri->playing;
  if (cover) {
    ri->extra[ri->extra_count++] = cover;
  }
  for (size_t k = 0; k < frames; k++) {
    ri->extra[ri->extra_count++] = frame[k];
  }
}

static const char * ri_attribute(const GMARK_Tree_Node * e, const char * name, size_t * length);

/** A length attribute of an SVG root that gives a natural size: a number or `px`, else 0 (a percentage gives none). */
static double ri_svg_length(const GMARK_Tree_Node * e, const char * name) {
  size_t length = 0;
  const char * v = ri_attribute(e, name, &length);
  size_t used = 0;
  double d;
  /* not strtod(), whose decimal point is the locale's */
  if (!v || gmath_decimal_parse(v, length, &d, &used, NULL) != GMATH_OK) {
    return 0;
  }
  return d > 0 && (used == length || (length - used == 2 && memcmp(v + used, "px", 2) == 0)) ? d : 0;
}

/** The natural dimensions of an `svg` element (SVG 2, 8.2; CSS Images 3, 4.2): its `width` and `height`, and the ratio of the two or
    of `viewBox`. */
static void ri_svg_natural(const GMARK_Tree_Node * e, double * w, double * h, double * ratio) {
  size_t length = 0;
  const char * v = ri_attribute(e, "viewBox", &length);
  double box[4];
  int got = 0;
  *w = ri_svg_length(e, "width");
  *h = ri_svg_length(e, "height");
  *ratio = *w > 0 && *h > 0 ? *w / *h : 0;
  if (*ratio == 0 && v) {
    for (size_t at = 0, used = 0; got < 4; got++, at += used) {
      while (at < length && strchr(" \t\r\n\f,", v[at])) {
        at++;
      }
      if (gmath_decimal_parse(v + at, length - at, &box[got], &used, NULL) != GMATH_OK) {
        break;
      }
    }
    if (got == 4 && box[2] > 0 && box[3] > 0) {
      *ratio = box[2] / box[3];
    }
  }
}

/** The natural dimensions of an SVG image with the view its URL's fragment (`n` bytes) selects. */
static bool ri_svg_view(RiImage * ri, const char * fragment, size_t n) {
  GVEC_Load_Options load;
  GVEC_Natural_Size size;
  GVEC_Stream * stream = NULL;
  GVEC_Doc * doc = NULL;
  bool good;
  if (n >= sizeof ri->view) {
    die("a fragment is longer than render reads", ri->name);
  }
  if (ri->loaded && strlen(ri->view) == n && memcmp(ri->view, fragment, n) == 0) {
    return true;
  }
  memcpy(ri->view, fragment, n);
  ri->view[n] = '\0';
  memset(&load, 0, sizeof load);
  load.fragment = ri->view;
  good = gvec_stream_create_memory(ri->svg, ri->svg_length, &stream) == GVEC_OK && gvec_doc_load(stream, &load, NULL, &doc) == GVEC_OK &&
      gvec_doc_natural_size(doc, &size) == GVEC_OK;
  if (good) {
    ri->natural_w = size.width;
    ri->natural_h = size.height;
    ri->ratio = size.ratio;
    ri->empty = (size.has_width && size.width == 0) || (size.has_height && size.height == 0);
  }
  gvec_doc_free(doc);
  gvec_stream_destroy(stream);
  return good;
}

/** An SVG image of the corpus's files. */
static bool ri_svg_load(RiImage * ri, const char * path) {
  ri->svg = read_file(path, &ri->svg_length);
  return ri_svg_view(ri, "", 0);
}

static char g_ri_data_dir[2048];

static void ri_data_dir_remove(void) {
  DIR * d = opendir(g_ri_data_dir);
  struct dirent * e;
  char path[2400];
  while (d && (e = readdir(d))) {
    if (e->d_name[0] != '.') {
      snprintf(path, sizeof path, "%s/%s", g_ri_data_dir, e->d_name);
      remove(path);
    }
  }
  if (d) {
    closedir(d);
  }
  rmdir(g_ri_data_dir);
}

/* The directory the `data:` files are written to, made on first use and removed at exit; NULL when it cannot be made. It is this
   process's alone: a name anyone could know in a directory everyone can write to could be planted before we write it. */
static const char * ri_data_dir(void) {
  if (!g_ri_data_dir[0]) {
#ifdef _WIN32
    const char * base = getenv("TEMP");
    snprintf(g_ri_data_dir, sizeof g_ri_data_dir, "%s/ri-data-%ld", base ? base : ".", (long)getpid());
    if (mkdir(g_ri_data_dir) != 0) {
#else
    const char * base = getenv("TMPDIR");
    snprintf(g_ri_data_dir, sizeof g_ri_data_dir, "%s/ri-data-XXXXXX", base && *base ? base : "/tmp");
    if (!mkdtemp(g_ri_data_dir)) {
#endif
      g_ri_data_dir[0] = 0;
      return NULL;
    }
    atexit(ri_data_dir_remove);
  }
  return g_ri_data_dir;
}

/**
 * A test's `data:` URL written to a file of the temporary directory, named after its bytes' hash, so that it is read as any other
 * picture is. False for a URL with no comma or a file that cannot be written.
 */
static bool ri_data_file(const char * url, size_t length, char * name, size_t name_size, char * path, size_t path_size) {
  const char * comma = memchr(url, ',', length), * end = url + length;
  uint64_t hash = UINT64_C(0xcbf29ce484222325);
  bool base64;
  bool svg;
  unsigned bits = 0, held = 0;
  char part[4900];
  FILE * f;
  if (!comma || !ri_data_dir()) {
    return false;
  }
  for (size_t i = 0; i < length; i++) {
    hash = (hash ^ (unsigned char)url[i]) * UINT64_C(0x100000001b3);
  }
  base64 = comma - url >= 7 && memcmp(comma - 7, ";base64", 7) == 0;
  svg = length > 18 && memcmp(url, "data:image/svg+xml", 18) == 0;
  const bool html = length > 14 && memcmp(url, "data:text/html", 14) == 0;
  snprintf(name, name_size, "data:%016llx", (unsigned long long)hash);
  snprintf(path, path_size, "%s/%016llx%s", ri_data_dir(), (unsigned long long)hash, svg ? ".svg" : html ? ".html" : "");
  snprintf(part, sizeof part, "%s.part", path);
  if (!(f = fopen(part, "wb"))) {
    return false;
  }
  for (const char * p = comma + 1; p < end; p++) {
    unsigned c = (unsigned char)*p;
    if (c == '%' && end - p > 2 && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
      const char hex[3] = {p[1], p[2], 0};
      c = (unsigned)strtoul(hex, NULL, 16);
      p += 2;
    }
    if (!base64) {
      fputc((int)c, f);
      continue;
    }
    {
      const int v = c >= 'A' && c <= 'Z' ? (int)c - 'A' : c >= 'a' && c <= 'z' ? (int)c - 'a' + 26
          : c >= '0' && c <= '9' ? (int)c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
      if (v >= 0) {
        held = (held << 6) | (unsigned)v;
        if ((bits += 6) >= 8) {
          bits -= 8;
          fputc((int)((held >> bits) & 0xff), f);
        }
      }
    }
  }
  return fclose(f) == 0 && rename(part, path) == 0;
}

/* Whether the Exif data of a PNG file stands after its first image data: "User agents should ignore any layout-impacting metadata (such as orientation or
   resolution) that occurs after the image data begins" (CSS Images 3, "Image Metadata"). The decoder reads it wherever it is. */
static bool ri_late_exif(const char * data, size_t bytes) {
  const unsigned char * p = (const unsigned char *)data;
  bool began = false;
  if (bytes < 8 || memcmp(data, "\x89PNG\r\n\x1a\n", 8) != 0) {
    return false;
  }
  for (size_t at = 8; at + 12 <= bytes;) {
    const size_t length = (size_t)p[at] << 24 | (size_t)p[at + 1] << 16 | (size_t)p[at + 2] << 8 | p[at + 3];
    began = began || memcmp(data + at + 4, "IDAT", 4) == 0;
    if (memcmp(data + at + 4, "eXIf", 4) == 0) {
      return began;
    }
    if (length > bytes - at - 12) {
      return false;
    }
    at += 12 + length;
  }
  return false;
}

/** The picture `/images/NAME` names, decoded once; NULL when it is not one of the corpus's files or fails to decode. */
static RiImage * ri_find_file(const char * url, size_t length) {
  char name[512], path[4800];
  size_t n;
  const bool data_url = length > 5 && memcmp(url, "data:", 5) == 0;
  const char * hash = memchr(url, '#', length);
  if (hash) {
    length = (size_t)(hash - url); /* a fragment is no part of the file's name, nor of the data of a `data:` URL */
  }
  if (data_url) {
    if (!ri_data_file(url, length, name, sizeof name, path, sizeof path)) {
      return NULL;
    }
    n = strlen(name);
  }
  else if (g_ri_local) {
    if (length >= sizeof name || !g_ri_local(url, length, path, sizeof path)) {
      return NULL;
    }
    n = length;
    memcpy(name, url, n);
  }
  else if (g_wpt_root) {
    /* A test's pictures are named by their whole URL. */
    if (length >= sizeof name || !wpt_path(url, length, path, sizeof path)) {
      return NULL;
    }
    n = length;
    memcpy(name, url, n);
  }
  else if (length < 8 || memcmp(url, "/images/", 8) != 0 || length - 8 >= 96 || memchr(url + 8, '/', length - 8)) {
    return NULL;
  }
  else {
    n = length - 8;
    memcpy(name, url + 8, n);
  }
  name[n] = '\0';
  for (size_t i = 0; i < g_ri_count; i++) {
    if (strcmp(g_ri[i].name, name) == 0) {
      return g_ri[i].loaded ? &g_ri[i] : NULL;
    }
  }
  if (g_ri_count == RI_MAX) {
    die("the case draws more pictures than render keeps", name);
  }
  {
    RiImage * ri = &g_ri[g_ri_count++];
    size_t bytes = 0;
    char * data;
    bool late = false;
    FILE * f;
    GIMG_Stream * stream = NULL;
    GIMG_Diagnostics diag = GIMG_DIAGNOSTICS_INIT;
    memset(ri, 0, sizeof *ri);
    memcpy(ri->name, name, n + 1);
    if (!g_wpt_root && !g_ri_local && !data_url) {
      snprintf(path, sizeof path, "%s/%s", g_ri_dir, name);
    }
    if (!(f = fopen(path, "rb"))) {
      return NULL;
    }
    fclose(f);
    memcpy(ri->path, path, sizeof ri->path);
    if (strlen(path) > 4 && strcmp(path + strlen(path) - 4, ".svg") == 0) {
      ri->loaded = ri_svg_load(ri, path);
      return ri->loaded ? ri : NULL;
    }
    data = read_file(path, &bytes);
    if (gimg_stream_create_memory(data, bytes, &stream) == GIMG_OK && gimg_doc_load(stream, NULL, &diag, &ri->doc) == GIMG_OK &&
        gimg_doc_item_count(ri->doc) >= 1 && gimg_item_decode(gimg_doc_item(ri->doc, 0), NULL, &ri->raster) == GIMG_OK && ri->raster) {
      GIMG_Meta_Common * meta = gimg_item_meta_common(gimg_doc_item(ri->doc, 0));
      uint32_t dx = 0, dy = 0;
      if (!meta) {
        meta = gimg_doc_meta_common(ri->doc);
      }
      ri->orientation = meta ? (int)gimg_meta_common_orientation(meta) : 0;
      late = ri_late_exif(data, bytes);
      /* The decoder turns a PNG's samples by its eXIf datum; the painter is given the samples as stored, with the datum. */
      if (ri->orientation >= 2 && ri->orientation <= 8) {
        int inverse = ri->orientation == 6 ? 8 : ri->orientation == 8 ? 6 : ri->orientation;
        if (gimg_ops_apply_orientation(ri->raster, (GIMG_Orientation)inverse) != GIMG_OK) {
          ri->orientation = 0;
        }
      }
      if (late) {
        ri->orientation = 0; /* (the samples are as stored, and the datum is not to be seen) */
      }
      if (meta && gimg_meta_common_dpi(meta, &dx, &dy) == GIMG_OK && dx > 0 && dx == dy) {
        ri->resolution = (double)dx / 96.0;
      }
      ri->loaded = true;
      ri->stopped = ri->paused = ri->playing = ri->running = ri->raster;
      ri_animation_frames(ri);
    }
    gimg_diagnostics_destroy(&diag);
    gimg_stream_destroy(stream);
    free(data);
    return ri->loaded ? ri : NULL;
  }
}

static RiImage * ri_find(const char * url, size_t length) {
  RiImage * ri = ri_find_file(url, length);
  if (ri && ri->svg) {
    const char * hash = memchr(url, '#', length);
    return ri_svg_view(ri, hash ? hash + 1 : "", hash ? length - (size_t)(hash + 1 - url) : 0) ? ri : NULL;
  }
  return ri;
}

static const char * ri_attribute(const GMARK_Tree_Node * e, const char * name, size_t * length) {
  GMARK_Tree_Attribute a;
  if (!gmark_tree_element_get_attribute(e, NULL, name, &a)) {
    return NULL;
  }
  *length = a.value_length;
  return a.value;
}

static void ri_describe_natural(double w, double h, double ratio, GLAY_Replaced * out) {
  bool clamped = false;
  out->has_natural_width = w > 0;
  out->has_natural_height = h > 0;
  out->has_natural_ratio = ratio > 0;
  if (w > 0) {
    out->natural_width = glay_unit_from_raw((int64_t)(w * 64 + 0.5), &clamped);
  }
  if (h > 0) {
    out->natural_height = glay_unit_from_raw((int64_t)(h * 64 + 0.5), &clamped);
  }
  if (ratio > 0) {
    out->ratio_width = w > 0 && h > 0 ? w : ratio;
    out->ratio_height = w > 0 && h > 0 ? h : 1;
  }
  out->version = 1;
}

static void ri_describe(const RiImage * ri, GLAY_Replaced * out) {
  if (ri->svg) {
    ri_describe_natural(ri->natural_w, ri->natural_h, ri->ratio, out);
    out->has_natural_width = out->has_natural_width || ri->empty;
    out->has_natural_height = out->has_natural_height || ri->empty;
    return;
  }
  uint32_t w = gimg_raster_width(ri->raster), h = gimg_raster_height(ri->raster);
  bool clamped = false;
  out->has_natural_width = out->has_natural_height = out->has_natural_ratio = true;
  out->natural_width = glay_unit_from_raw((int64_t)w * 64, &clamped);
  out->natural_height = glay_unit_from_raw((int64_t)h * 64, &clamped);
  out->ratio_width = (double)w;
  out->ratio_height = (double)h;
  out->orientation_swaps = ri->orientation >= 5 && ri->orientation <= 8;
  out->raster = true;
  if (ri->resolution > 0) {
    out->has_resolution = true;
    out->resolution = ri->resolution;
  }
  out->version = 1;
}

/** The URL of what an element embeds: the `data` of an `object`, and the `src` of the others. */
static const char * ri_source(const GMARK_Tree_Node * element, size_t * length) {
  const char * local = gmark_tree_element_local_name(element);
  return ri_attribute(element, local && strcmp(local, "object") == 0 ? "data" : "src", length);
}

/** The SVG document an `object`, `embed` or `iframe` shows, or NULL: another document is not read, and the element is as if it had none. */
static RiImage * ri_embedded_svg(const GMARK_Tree_Node * element) {
  const char * local = gmark_tree_element_local_name(element);
  size_t length = 0;
  const char * src;
  RiImage * ri;
  if (!local || (strcmp(local, "object") != 0 && strcmp(local, "embed") != 0 && strcmp(local, "iframe") != 0 && strcmp(local, "frame") != 0) ||
      (strcmp(local, "iframe") == 0 && ri_attribute(element, "srcdoc", &length)) || !(src = ri_source(element, &length))) {
    return NULL;
  }
  ri = ri_find(src, length);
  return ri && ri->svg ? ri : NULL;
}

/** The raster picture an `object` or `embed` shows, or NULL: "the object element represents an image" (HTML), replaced content of the
    image's natural size. */
static RiImage * ri_embedded_raster(const GMARK_Tree_Node * element) {
  const char * local = gmark_tree_element_local_name(element);
  size_t length = 0;
  const char * src;
  RiImage * ri;
  if (!local || (strcmp(local, "object") != 0 && strcmp(local, "embed") != 0) || !(src = ri_source(element, &length))) {
    return NULL;
  }
  ri = ri_find(src, length);
  return ri && !ri->svg ? ri : NULL;
}

/** The file of the HTML or XHTML document an `iframe` (without `srcdoc`), `object` or `embed` of a web-platform-tests page shows, in `path`; false when
    it names none that is there. */
static bool ri_embedded_html(const GMARK_Tree_Node * element, char * path, size_t size) {
  static const char * const types[] = {".html", ".htm", ".xht", ".xhtml"};
  const char * local = gmark_tree_element_local_name(element);
  size_t length = 0, n;
  const char * src;
  const char * dot;
  FILE * f;
  bool html = false;
  if (!g_wpt_root || !local || (strcmp(local, "object") != 0 && strcmp(local, "embed") != 0 && strcmp(local, "iframe") != 0 && strcmp(local, "frame") != 0) ||
      (strcmp(local, "iframe") == 0 && ri_attribute(element, "srcdoc", &n)) || !(src = ri_source(element, &length))) {
    return false;
  }
  if (length > 14 && memcmp(src, "data:text/html", 14) == 0) {
    char name[64];
    if (!ri_data_file(src, length, name, sizeof name, path, size)) {
      return false;
    }
  }
  else if (!wpt_frame_path(src, length, path, size)) {
    return false;
  }
  dot = strrchr(path, '.');
  for (size_t i = 0; dot && i < sizeof types / sizeof *types; i++) {
    html = html || strcmp(dot, types[i]) == 0;
  }
  if (!html || !(f = fopen(path, "rb"))) {
    return false;
  }
  fclose(f);
  return true;
}

/** layout-paint's `shows_document`: an `object` or `embed` is replaced here only for a document. */
static bool ri_shows_document(void * user, GLAY_Node element) {
  char path[4800];
  (void)user;
  return ri_embedded_svg((const GMARK_Tree_Node *)element) != NULL || ri_embedded_html((const GMARK_Tree_Node *)element, path, sizeof path);
}

/**
 * The picture an `img` shows and its density in `*density`: of `srcset`'s candidates and `src`, which is one of 1x, the one whose density is the
 * smallest at or above the page's, else the largest. A candidate by width is measured against a line as wide as the page, `sizes` not being read.
 */
static const char * ri_img_source(const GMARK_Tree_Node * e, size_t * length, double * density) {
  const char * best = ri_attribute(e, "src", length);
  size_t n = 0, at = 0;
  const char * set = ri_attribute(e, "srcset", &n);
  double have = 1;
  const double want = g_ri_ratio;
  bool one = best != NULL;
  *density = 1;
  while (set && at < n) {
    size_t start, end, used = 0;
    double d = 1, v;
    while (at < n && (isspace((unsigned char)set[at]) || set[at] == ',')) {
      at++;
    }
    start = at;
    while (at < n && !isspace((unsigned char)set[at])) {
      at++;
    }
    end = at;
    if (end > start && set[end - 1] == ',') {
      while (end > start && set[end - 1] == ',') {
        end--;
      }
    }
    else {
      while (at < n && set[at] != ',') {
        if (!isspace((unsigned char)set[at]) && gmath_decimal_parse(set + at, n - at, &v, &used, NULL) == GMATH_OK && at + used < n) {
          at += used;
          d = set[at] == 'x' ? v : set[at] == 'w' ? v / g_ri_width : d;
        }
        at++;
      }
    }
    if (end > start && d > 0 && (!one || d == have || (have < want ? d > have : d >= want && d < have))) {
      best = set + start;
      *length = end - start;
      have = d;
      one = true;
    }
  }
  *density = have;
  return best;
}

/** The natural size of a picture shown at a density: its pixels are smaller or larger by it, whatever the file says of its own resolution. */
static void ri_at_density(double density, GLAY_Replaced * out) {
  bool clamped = false;
  out->natural_width = glay_unit_from_raw((int64_t)((double)glay_unit_to_raw(out->natural_width) / density), &clamped);
  out->natural_height = glay_unit_from_raw((int64_t)((double)glay_unit_to_raw(out->natural_height) / density), &clamped);
}

/** layout's `replaced`: an `img` whose src is a picture of the corpus is replaced and has its size. */
/* The frames of the page that `frame-sizing` sizes by their documents (pg_size_frames()): each document's internal size, and the size of
   the frame it was first laid out in, which its initial containing block stays locked to in the axis that is sized. */
#define RI_SIZED_MAX 32
static struct {
  const GMARK_Tree_Node * element;
  GLAY_FrameSizing axis;
  GLAY_Unit width, height;         /* the content's */
  double initial_width, initial_height;
} g_ri_sized[RI_SIZED_MAX];
static size_t g_ri_sized_count;

static size_t ri_sized(const GMARK_Tree_Node * element) {
  size_t i = 0;
  while (i < g_ri_sized_count && g_ri_sized[i].element != element) {
    i++;
  }
  return i;
}

static GLAY_Result ri_replaced(void * user, const GMARK_Tree_Node * element, bool * is_replaced, GLAY_Replaced * out, GLAY_Error * error) {
  const char * local = gmark_tree_element_local_name(element);
  size_t length = 0;
  const char * src;
  RiImage * ri;
  (void)user;
  (void)error;
  *is_replaced = false;
  if (local && strcmp(local, "svg") == 0 && gmark_tree_element_namespace(element) &&
      strcmp(gmark_tree_element_namespace(element), "http://www.w3.org/2000/svg") == 0) {
    double w = 0, h = 0, ratio = 0;
    *is_replaced = true;
    ri_svg_natural(element, &w, &h, &ratio);
    ri_describe_natural(w, h, ratio, out);
    /* `width="0"` is a natural width of 0, with the height it has beside it or none: one of no size only holds what `url(#id)`
       names. */
    if ((src = ri_attribute(element, "width", &length)) && length == 1 && *src == '0') {
      out->has_natural_width = out->has_natural_height = true;
    }
    return GLAY_OK;
  }
  if (local && (strcmp(local, "iframe") == 0 || strcmp(local, "frame") == 0)) {
    *is_replaced = true;
    ri_describe_natural(300, 150, 0, out);
    out->has_natural_ratio = false;
    {
      const size_t i = ri_sized(element);
      if (i < g_ri_sized_count) {
        out->has_frame_size = true;
        out->frame_width = g_ri_sized[i].width;
        out->frame_height = g_ri_sized[i].height;
        out->version++;
      }
    }
    return GLAY_OK;
  }
  if (local && (strcmp(local, "object") == 0 || strcmp(local, "embed") == 0) &&
      ((ri = ri_embedded_svg(element)) || (ri = ri_embedded_raster(element)))) {
    *is_replaced = true;
    ri_describe(ri, out);
    return GLAY_OK;
  }
  if (local && (strcmp(local, "object") == 0 || strcmp(local, "embed") == 0)) {
    char path[4800];
    if (ri_embedded_html(element, path, sizeof path)) { /* a document has no natural size: the default object's, as a frame */
      *is_replaced = true;
      ri_describe_natural(300, 150, 0, out);
      out->has_natural_ratio = false;
      return GLAY_OK;
    }
  }
  if (local && strcmp(local, "canvas") == 0) {
    /* HTML, "canvas": its bitmap's size is its `width` and `height` attributes, 300 by 150 where they are missing or invalid; the page
       draws nothing on it here, so it paints as the transparent bitmap it starts as. */
    double w = 300, h = 150, v;
    char * end;
    size_t n = 0;
    const char * a;
    *is_replaced = true;
    if ((a = ri_attribute(element, "width", &n)) && n && n < 16) {
      char t[16];
      memcpy(t, a, n);
      t[n] = '\0';
      v = strtod(t, &end);
      w = *end == '\0' && v >= 0 ? v : 300;
    }
    if ((a = ri_attribute(element, "height", &n)) && n && n < 16) {
      char t[16];
      memcpy(t, a, n);
      t[n] = '\0';
      v = strtod(t, &end);
      h = *end == '\0' && v >= 0 ? v : 150;
    }
    ri_describe_natural(w, h, w > 0 && h > 0 ? w / h : 0, out);
    out->has_natural_width = out->has_natural_height = true;
    return GLAY_OK;
  }
  if (local && strcmp(local, "video") == 0) {
    /* HTML, "video": with nothing loaded it shows its poster frame, whose size is its natural size, and without one it is 300 by 150. */
    *is_replaced = true;
    if ((src = ri_attribute(element, "poster", &length)) && (ri = ri_find(src, length))) {
      ri_describe(ri, out);
    }
    else {
      ri_describe_natural(300, 150, 2, out);
    }
    return GLAY_OK;
  }
  if (!local || strcmp(local, "img") != 0) {
    return GLAY_OK;
  }
  *is_replaced = true;
  double density = 1;
  if (!(src = ri_img_source(element, &length, &density))) {
    /* It represents nothing (HTML, "Images" in the rendering): it takes no room of its own. */
    out->has_natural_width = out->has_natural_height = true;
    out->version = 1;
  }
  else if ((ri = ri_find(src, length))) {
    ri_describe(ri, out);
    ri_at_density(density, out);
  }
  return GLAY_OK;
}

/** layout's `html_rendering`: an `img` whose picture there is not represents its `alt` text (HTML, "Images" in the rendering). */
static GLAY_Result ri_html_rendering(void * user, const GMARK_Tree_Node * element, GLAY_HtmlRendering * out, GLAY_Error * error) {
  const char * local = gmark_tree_element_local_name(element);
  size_t length = 0, alt_length = 0;
  double density = 1;
  const char * src, * alt;
  (void)user;
  (void)error;
  if (local && strcmp(local, "img") == 0 && (alt = ri_attribute(element, "alt", &alt_length)) && alt_length &&
      (src = ri_img_source(element, &length, &density)) && !ri_find(src, length)) {
    out->represents_text = true;
    out->text = alt;
    out->text_length = alt_length;
  }
  return GLAY_OK;
}

static bool ri_value_url(const GMARK_CSS_Value * v, const char ** url, size_t * length) {
  if (v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1) {
    v = &v->children[0];
  }
  if (!v || v->kind != GMARK_CSS_VAL_URL || !v->text.data) {
    return false;
  }
  *url = v->text.data;
  *length = v->text.length;
  return true;
}

/** The `url()` of an image that ri_value_url() or ri_image_set() reads. */
static const GMARK_CSS_Value * ri_url_of(const GMARK_CSS_Value * v, int depth) {
  const GMARK_CSS_Value * found = v && v->kind == GMARK_CSS_VAL_URL ? v : NULL;
  for (size_t i = 0; v && !found && depth < 6 && i < v->child_count; i++) {
    found = ri_url_of(&v->children[i], depth + 1);
  }
  return found;
}

/**
 * The picture a `url()` names, if it is what the modifiers of the `url()` ask for. All a page names here is of its own origin, so
 * `cross-origin()` and `referrer-policy()` change nothing of what is loaded.
 */
static RiImage * ri_find_asked(const char * url, size_t length, const GMARK_CSS_Url_Request * request) {
  RiImage * ri = ri_find(url, length);
  return ri && request && request->has_integrity && !ig_matches(ri->path, request->integrity.data, request->integrity.length) ? NULL : ri;
}

static RiImage * ri_find_value(const GMARK_CSS_Value * image, const char * url, size_t length) {
  const GMARK_CSS_Value * v = ri_url_of(image, 0);
  GMARK_CSS_Url_Request * request = NULL;
  RiImage * ri;
  if (v && gmark_css_url_request_from_value(v, &request) != GMARK_CSS_OK) {
    die("a url()", "reading its modifiers");
  }
  ri = ri_find_asked(url, length, request);
  gmark_css_url_request_free(request);
  return ri;
}

/** The leaves of one `image-set()` option: its `url()` (one) and its resolution. */
static bool ri_set_option(const GMARK_CSS_Value * v, int depth, const char ** url, size_t * length, double * resolution) {
  if (v->kind == GMARK_CSS_VAL_LIST && depth < 4 && !(v->separator == GMARK_CSS_SEP_COMMA && v->child_count > 1)) {
    for (size_t i = 0; i < v->child_count; i++) {
      if (!ri_set_option(&v->children[i], depth + 1, url, length, resolution)) {
        return false;
      }
    }
    return true;
  }
  if (v->kind == GMARK_CSS_VAL_DIMENSION && (v->unit == GMARK_CSS_UNIT_X || v->unit == GMARK_CSS_UNIT_DPPX)) {
    *resolution = v->number;
    return true;
  }
  return !*url && v->kind == GMARK_CSS_VAL_URL && ri_value_url(v, url, length);
}

/** The `url()` of an `image-set()` with one option, and that option's resolution; false for any other value. */
static bool ri_image_set(const GMARK_CSS_Value * v, const char ** url, size_t * length, double * resolution) {
  *url = NULL;
  *resolution = 1;
  return v && v->kind == GMARK_CSS_VAL_FUNCTION &&
      ((v->text.length == 9 && memcmp(v->text.data, "image-set", 9) == 0) ||
          (v->text.length == 17 && memcmp(v->text.data, "-webkit-image-set", 17) == 0)) && v->child_count == 1 &&
      ri_set_option(&v->children[0], 0, url, length, resolution) && *url;
}

/** The image that a `filter()` filters (Filter Effects 1: "the dimension and origin of the original image must be preserved"); any other value is its own. */
static const GMARK_CSS_Value * ri_filtered(const GMARK_CSS_Value * v) {
  while (v && v->kind == GMARK_CSS_VAL_FUNCTION && v->text.length == 6 && memcmp(v->text.data, "filter", 6) == 0 && v->child_count) {
    v = &v->children[0];
    while (v->kind == GMARK_CSS_VAL_LIST && v->child_count) {
      v = &v->children[0];
    }
  }
  return v;
}

/** The natural size in CSS px of a `url()` or a `cross-fade()` of them (CSS Images 4, "cross-fade() Sizing": the average of the sizes of the images
    that have one, by their normalized weights); false for one with none. */
static bool ri_natural(const GMARK_CSS_Value * image, int depth, double * w, double * h) {
  const char * url;
  size_t length;
  if (ri_value_url(image, &url, &length)) {
    const RiImage * ri = ri_find_value(image, url, length);
    if (!ri) {
      return false;
    }
    if (ri->svg) {
      *w = ri->natural_w > 0 ? ri->natural_w : ri->natural_h * ri->ratio;
      *h = ri->natural_h > 0 ? ri->natural_h : ri->ratio > 0 ? ri->natural_w / ri->ratio : 0;
    }
    else {
      const bool swaps = ri->orientation >= 5 && ri->orientation <= 8;
      *w = swaps ? gimg_raster_height(ri->raster) : gimg_raster_width(ri->raster);
      *h = swaps ? gimg_raster_width(ri->raster) : gimg_raster_height(ri->raster);
    }
    return *w > 0 && *h > 0;
  }
  if (!image || image->kind != GMARK_CSS_VAL_FUNCTION || image->text.length != 10 || memcmp(image->text.data, "cross-fade", 10) != 0 || depth > 6) {
    return false;
  }
  const GMARK_CSS_Value * args = image->children;
  size_t count = image->child_count;
  if (count == 1 && args->kind == GMARK_CSS_VAL_LIST && args->separator == GMARK_CSS_SEP_COMMA) {
    count = args->child_count;
    args = args->children;
  }
  double given = 0, omitted = 0, sum = 0, sw = 0, sh = 0;
  for (int pass = 0; pass < 2; pass++) {
    const double share = omitted > 0 && given < 100 ? (100 - given) / omitted : 0;
    for (size_t i = 0; i < count; i++) {
      const bool list = args[i].kind == GMARK_CSS_VAL_LIST;
      const GMARK_CSS_Value * part = list ? args[i].children : &args[i], * item = NULL;
      double percent = -1, iw, ih;
      for (size_t j = 0; j < (list ? args[i].child_count : 1); j++) {
        if (part[j].kind == GMARK_CSS_VAL_PERCENTAGE) {
          percent = part[j].number;
        }
        else {
          item = &part[j];
        }
      }
      if (pass == 0) {
        given += percent < 0 ? 0 : percent;
        omitted += percent < 0 ? 1 : 0;
      }
      else if (item && ri_natural(item, depth + 1, &iw, &ih)) {
        const double weight = percent < 0 ? share : percent;
        sum += weight;
        sw += weight * iw;
        sh += weight * ih;
      }
    }
  }
  if (!(sum > 0)) {
    return false;
  }
  *w = sw / sum;
  *h = sh / sum;
  return true;
}

/** layout's `image`: a url() in generated content or a marker image is measured, alone, in a filter() or the one option of an image-set(), and a
    cross-fade() by its images; any other image function has no size. */
static GLAY_Result ri_image(void * user, const GMARK_Tree_Node * element, GLAY_Pseudo pseudo, const GMARK_CSS_Value * image, bool * valid,
    GLAY_Replaced * out, GLAY_Error * error) {
  const char * url;
  size_t length;
  RiImage * ri;
  (void)user;
  (void)element;
  (void)pseudo;
  (void)error;
  double resolution = 0;
  *valid = true;
  image = ri_filtered(image);
  {
    double w, h;
    if (image->kind == GMARK_CSS_VAL_FUNCTION && image->text.length == 10 && memcmp(image->text.data, "cross-fade", 10) == 0 && ri_natural(image, 0, &w, &h)) {
      ri_describe_natural(w, h, w / h, out);
      return GLAY_OK;
    }
  }
  if (ri_value_url(image, &url, &length) || ri_image_set(image, &url, &length, &resolution)) {
    if ((ri = ri_find_value(image, url, length))) {
      ri_describe(ri, out);
      /* The resolution is a raster's; an SVG image keeps its dimensions (CSS Images 4, "image-set()"). */
      if (resolution > 0 && !ri->svg) {
        ri_at_density(resolution, out);
      }
    }
    else {
      *valid = false;
    }
  }
  return GLAY_OK;
}

static void ri_fill(const RiImage * ri, GLAYPAINT_ContentImage * out) {
  int animation = out->animation;
  memset(out, 0, sizeof *out);
  out->size = sizeof *out;
  out->animation = animation;
  if (ri->svg) {
    out->svg = ri->svg;
    out->svg_length = ri->svg_length;
    out->natural_width = ri->natural_w;
    out->natural_height = ri->natural_h;
    out->natural_ratio = ri->ratio;
    out->key = 1;
    return;
  }
  out->raster = animation == GLAYPAINT_ANIMATION_STOPPED ? ri->stopped : animation == GLAYPAINT_ANIMATION_PAUSED ? ri->paused :
      animation == GLAYPAINT_ANIMATION_RUNNING ? ri->running : ri->playing;
  out->orientation = ri->orientation;
  out->resolution = ri->resolution;
  out->key = 1;
}

static GLAYPAINT_Result ri_content_replaced(void * user, GLAY_Node element, int pseudo, GLAYPAINT_ContentImage * out, bool * found) {
  size_t length = 0;
  const char * src;
  RiImage * ri;
  (void)user;
  (void)pseudo;
  *found = false;
  const char * local = gmark_tree_element_local_name((const GMARK_Tree_Node *)element);
  const bool video = local && strcmp(local, "video") == 0;
  const bool embedded = local && (strcmp(local, "object") == 0 || strcmp(local, "embed") == 0);
  double density = 1;
  src = video ? ri_attribute((const GMARK_Tree_Node *)element, "poster", &length)
      : embedded ? ri_source((const GMARK_Tree_Node *)element, &length)
      : ri_img_source((const GMARK_Tree_Node *)element, &length, &density);
  /* A picture with a natural size of nothing but a ratio is drawn at the size the ratio gives its object (object-fit): neither browser is
     empty in both of an `img` and an `object` of one. */
  if (!src || !(ri = ri_find(src, length)) || (ri->empty && !(ri->ratio > 0))) {
    return GLAYPAINT_OK;
  }
  ri_fill(ri, out);
  {
    static char fragment[4096];
    const char * hash = memchr(src, '#', length);
    size_t n = hash ? length - (size_t)(hash + 1 - src) : 0;
    if (n && n < sizeof fragment && out->svg) {
      memcpy(fragment, hash + 1, n);
      fragment[n] = '\0';
      out->svg_fragment = fragment;
    }
  }
  *found = true;
  return GLAYPAINT_OK;
}

static GLAYPAINT_Result ri_content_request(void * user, const char * url, size_t length, const GMARK_CSS_Url_Request * request,
    GLAYPAINT_ContentImage * out, bool * found) {
  RiImage * ri = ri_find_asked(url, length, request);
  (void)user;
  *found = ri && !ri->empty;
  if (*found) {
    ri_fill(ri, out);
  }
  return GLAYPAINT_OK;
}

/** The bytes of the files and `data:` URLs the page's effects and inline `svg` elements name, each read once. */
enum { RI_RESOURCES = 64 };
static struct {
  char * url;
  char * bytes;
  size_t size;
  GMARK_Tree_Document * tree; /**< Parsed when an element of it was asked for. */
} g_ri_resources[RI_RESOURCES];
static size_t g_ri_resource_count;

static size_t ri_resource_at(const char * url, size_t length) {
  char name[512], path[4800];
  FILE * f;
  for (size_t i = 0; i < g_ri_resource_count; i++) {
    if (strlen(g_ri_resources[i].url) == length && memcmp(g_ri_resources[i].url, url, length) == 0) {
      return i;
    }
  }
  if (length > 5 && memcmp(url, "data:", 5) == 0) {
    if (!ri_data_file(url, length, name, sizeof name, path, sizeof path)) {
      return RI_RESOURCES;
    }
  }
  else if (g_ri_local) {
    if (!g_ri_local(url, length, path, sizeof path)) {
      return RI_RESOURCES;
    }
  }
  else if (g_wpt_root) {
    if (!wpt_path(url, length, path, sizeof path)) {
      return RI_RESOURCES;
    }
  }
  else if (length < 9 || memcmp(url, "/images/", 8) != 0 || length > 100) {
    return RI_RESOURCES;
  }
  else {
    snprintf(path, sizeof path, "%s/%.*s", g_ri_dir, (int)(length - 8), url + 8);
  }
  if (g_ri_resource_count == RI_RESOURCES || !(f = fopen(path, "rb"))) {
    return RI_RESOURCES;
  }
  fclose(f);
  if (!(g_ri_resources[g_ri_resource_count].url = calloc(1, length + 1))) {
    return RI_RESOURCES;
  }
  memcpy(g_ri_resources[g_ri_resource_count].url, url, length);
  g_ri_resources[g_ri_resource_count].bytes = read_file(path, &g_ri_resources[g_ri_resource_count].size);
  return g_ri_resource_count++;
}

static GLAYPAINT_Result ri_resource(void * user, const char * url, size_t length, const void ** bytes, size_t * size, bool * found) {
  const size_t i = ri_resource_at(url, length);
  (void)user;
  *found = i < RI_RESOURCES;
  if (*found) {
    *bytes = g_ri_resources[i].bytes;
    *size = g_ri_resources[i].size;
  }
  return GLAYPAINT_OK;
}

/** `url`#`id` in a test's own file or `data:` URL; the corpus's `/images/` documents are content_document_element's. */
static const GMARK_Tree_Node * ri_document_element(void * user, const char * url, size_t url_length, const char * id, size_t length) {
  size_t i;
  if (!g_wpt_root && !g_ri_local && !(url_length > 5 && memcmp(url, "data:", 5) == 0)) {
    return content_document_element(user, url, url_length, id, length);
  }
  if ((i = ri_resource_at(url, url_length)) == RI_RESOURCES) {
    return NULL;
  }
  if (!g_ri_resources[i].tree) {
    GMARK_XML_Error error;
    memset(&error, 0, sizeof error);
    if (gmark_xml_parse(g_ri_resources[i].bytes, g_ri_resources[i].size, NULL, &g_ri_resources[i].tree, &error) != GMARK_XML_OK) {
      g_ri_resources[i].tree = NULL;
      return NULL;
    }
  }
  return element_by_id(g_ri_resources[i].tree, id, length);
}

static GLAYPAINT_Result ri_content_image(void * user, const char * url, size_t length, GLAYPAINT_ContentImage * out, bool * found) {
  return ri_content_request(user, url, length, NULL, out, found);
}

static const GLAYPAINT_Content g_ri_content = {sizeof(GLAYPAINT_Content), NULL, &ri_content_replaced, &ri_content_image, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &ri_resource,
    &ri_content_request, &ri_shows_document};

static void ri_free(void) {
  for (size_t i = 0; i < g_ri_resource_count; i++) {
    free(g_ri_resources[i].url);
    free(g_ri_resources[i].bytes);
    gmark_tree_document_free(g_ri_resources[i].tree);
  }
  for (size_t i = 0; i < g_ri_count; i++) {
    gimg_raster_destroy(g_ri[i].raster);
    for (size_t k = 0; k < g_ri[i].extra_count; k++) {
      gimg_raster_destroy(g_ri[i].extra[k]);
    }
    gimg_doc_destroy(g_ri[i].doc);
    free(g_ri[i].svg);
  }
}
