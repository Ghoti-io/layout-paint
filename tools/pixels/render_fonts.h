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
 * @file render_fonts.h
 * @brief The faces the `@font-face` rules of a page describe (CSS Fonts 4), given to layout as any application gives them: through
 *   GLAY_Fonts::match, chosen by font's own matching.
 *
 * A face that has no source which can be read is not in its family; a family all of whose faces are so is missing, and no pinned font
 * of the same name stands in for it (CSS Fonts 4, "Matching font styles"). Every source is read when the page is opened, whether or not
 * text needs it.
 */

/** What the renderer can load and draw, for `format()` and `tech()`. */
#define WF_FORMATS (GMARK_CSS_FONT_FORMAT_COLLECTION | GMARK_CSS_FONT_FORMAT_OPENTYPE | GMARK_CSS_FONT_FORMAT_TRUETYPE | \
    GMARK_CSS_FONT_FORMAT_WOFF | GMARK_CSS_FONT_FORMAT_WOFF2)
#define WF_TECHS (GMARK_CSS_FONT_TECH_FEATURES_OPENTYPE | GMARK_CSS_FONT_TECH_FEATURES_AAT | GMARK_CSS_FONT_TECH_COLOR_COLRV0 | \
    GMARK_CSS_FONT_TECH_COLOR_COLRV1 | GMARK_CSS_FONT_TECH_COLOR_SVG | GMARK_CSS_FONT_TECH_COLOR_SBIX | \
    GMARK_CSS_FONT_TECH_COLOR_CBDT | GMARK_CSS_FONT_TECH_VARIATIONS | GMARK_CSS_FONT_TECH_PALETTES)

/** The same, for `font-format()` and `font-tech()` of `@supports`. */
static const GMARK_CSS_Support_Policy g_wf_policy = {.font_tech = WF_TECHS, .font_format = WF_FORMATS};

/** One rule: its family, folded as rules and references are compared, and its face, NULL when no source gave one. */
typedef struct WebFace {
  char * family;
  char * key;
  GFNT_Blob * blob;
  GFNT_Face * face;
  GFNT_FaceDescriptors described;
  GMARK_CSS_Font_Setting * variations;   ///< `font-variation-settings`.
  size_t variation_count;
  GFNT_ShapeFeature * features;          ///< `font-feature-settings`.
  size_t feature_count;
  const char * unbuilt;                  ///< A descriptor layout has no way to be given, or NULL.
} WebFace;

/** A list of faces given to layout, which keeps it for as long as its context lives. */
typedef struct WebList {
  struct WebList * next;
  size_t count;
  const GFNT_Face ** faces;
  const GFNT_Variation ** variations;
  const GFNT_ShapeFeature ** features;
  size_t * feature_counts;
  GFNT_Variation * located;
  GFNT_F2Dot14 * coords;
  const GFNT_F16Dot16 ** axes;           ///< Each face's place in user coordinates.
  GFNT_F16Dot16 * user;
  bool * opsz;                           ///< Whether the rule sets `opsz`.
} WebList;

/** The fonts of one document. The last rule is the first face, because the later of two alike wins. */
typedef struct WebFonts {
  WebFace * faces;
  size_t count;
  GFNT_FontSet * set;      ///< Of the faces that loaded.
  size_t * members;        ///< Which face each record of the set is.
  WebList * lists;
} WebFonts;

static WebFonts g_wf;                 ///< The page's.
static GFNT_FontSet * g_wf_local;     ///< The pinned fonts by the names `local()` has them by, scanned when one asks.

static char * wf_copy(const char * text, size_t length) {
  char * out = (char *)xrealloc(NULL, length + 1);
  if (length) {
    memcpy(out, text, length);
  }
  out[length] = '\0';
  return out;
}

/** The file a `src` URL names; false for none. A case's are the pinned fonts, `/fonts/NAME`, and files beside it. */
static bool wf_path(const char * base, const char * url, size_t length, const char * case_path, char * out, size_t size) {
  const char * from = base ? base : case_path, * slash = strrchr(from, '/');
  const int directory = slash ? (int)(slash - from) : 1;
  if (length > 5 && memcmp(url, "data:", 5) == 0) {
    char name[64];
    return ri_data_file(url, length, name, sizeof name, out, size);
  }
  for (size_t i = 0; i < length; i++) {
    if (url[i] == ':') {
      return false;
    }
    if (url[i] == '?' || url[i] == '#') {
      length = i;
    }
  }
  if (!length) {
    return false;
  }
  if (url[0] == '/') {
    if (g_wpt_root) {
      return (size_t)snprintf(out, size, "%s%.*s", g_wpt_root, (int)length, url) < size;
    }
    return length > 7 && memcmp(url, "/fonts/", 7) == 0 && !memchr(url + 7, '/', length - 7) &&
        (size_t)snprintf(out, size, "%s/%.*s", g_fonts_dir, (int)(length - 7), url + 7) < size;
  }
  return (size_t)snprintf(out, size, "%.*s/%.*s", directory, slash ? from : ".", (int)length, url) < size;
}

/** Whether a loaded face is one a browser takes from a style sheet: an OpenType font whose first tables can be read. */
static bool wf_usable(const GFNT_Face * face) {
  const GFNT_Tag flavour = gfnt_face_flavour(face);
  size_t glyphs = 0;
  uint16_t upem = 0;
  return (flavour == GFNT_FLAVOUR_TRUETYPE || flavour == GFNT_FLAVOUR_CFF || flavour == GFNT_FLAVOUR_APPLE_TRUE) &&
      gfnt_face_units_per_em(face, &upem, NULL) == GFNT_OK && upem && gfnt_face_num_glyphs(face, &glyphs, NULL) == GFNT_OK && glyphs;
}

/** Load the face `src` names into `w`. False: it cannot be, and the next source is tried. */
static bool wf_source(WebFace * w, const GMARK_CSS_Font_Src * src, const char * base, const char * case_path) {
  char path[4800];
  size_t index = 0;
  if ((src->has_format && !(src->format_bit & WF_FORMATS)) || (src->tech & ~(uint32_t)WF_TECHS)) {
    return false;
  }
  if (src->kind == GMARK_CSS_FONT_SRC_LOCAL) {
    char * name = wf_copy(src->local.data, src->local.length);
    bool found = false;
    if (!g_wf_local && gfnt_fontset_scan(&g_fonts_dir, 1, NULL, 0, NULL, &g_wf_local, NULL) != GFNT_OK) {
      die(g_fonts_dir, "cannot be scanned for fonts");
    }
    if (gfnt_fontset_match_local(g_wf_local, name, &index, &found, NULL) != GFNT_OK || !found) {
      free(name);
      return false;
    }
    free(name);
    snprintf(path, sizeof path, "%s", gfnt_fontset_at(g_wf_local, index)->path);
    index = gfnt_fontset_at(g_wf_local, index)->index;
  }
  else if (!wf_path(base, src->url.data, src->url.length, case_path, path, sizeof path)) {
    return false;
  }
  else if (src->request.has_integrity && !ig_matches(path, src->request.integrity.data, src->request.integrity.length)) {
    return false; /* a source that fails to load: the next one is tried */
  }
  if (gfnt_blob_create_file(path, NULL, NULL, &w->blob, NULL) != GFNT_OK) {
    w->blob = NULL;
    return false;
  }
  if (gfnt_face_load_described(w->blob, index, &w->described, NULL, NULL, &w->face, NULL) == GFNT_OK && wf_usable(w->face)) {
    return true;
  }
  gfnt_face_free(w->face);
  gfnt_blob_destroy(w->blob);
  w->face = NULL;
  w->blob = NULL;
  return false;
}

static GFNT_F16Dot16 wf_fixed(double v) {
  return v >= 32767.0 ? INT32_MAX : v <= -32767.0 ? -INT32_MAX : (GFNT_F16Dot16)(v * 65536.0 + (v < 0 ? -0.5 : 0.5));
}

/** A metric override: whether it is a percentage, and that. */
static bool wf_override(const GMARK_CSS_Font_Override o[2], GFNT_F16Dot16 * out) {
  *out = o[0].kind == 2 ? wf_fixed(o[0].percent / 100.0) : 0;
  return o[0].kind == 2;
}

/** What the rule says of its face, as font takes it. The ranges stay the rule's. */
static void wf_describe(const GMARK_CSS_Font_Face * rule, GFNT_FaceDescriptors * d) {
  memset(d, 0, sizeof *d);
  if (rule->present & GMARK_CSS_FACE_HAS_UNICODE_RANGE) {
    GFNT_CodeRange * ranges = (GFNT_CodeRange *)xrealloc(NULL, (rule->range_count ? rule->range_count : 1) * sizeof *ranges);
    for (size_t i = 0; i < rule->range_count; i++) {
      ranges[i].first = rule->ranges[i].first;
      ranges[i].last = rule->ranges[i].last;
    }
    d->ranges = ranges;
    d->range_count = rule->range_count;
  }
  d->has_ascent = wf_override(rule->ascent, &d->ascent);
  d->has_descent = wf_override(rule->descent, &d->descent);
  d->has_line_gap = wf_override(rule->line_gap, &d->line_gap);
  if (rule->present & GMARK_CSS_FACE_HAS_SIZE_ADJUST) {
    d->has_size_adjust = true;
    d->size_adjust = wf_fixed(rule->size_adjust / 100.0);
  }
  d->has_style = true;
  if ((rule->present & GMARK_CSS_FACE_HAS_WEIGHT) && !rule->weight_auto) {
    d->weight_min = wf_fixed(rule->weight_min);
    d->weight_max = wf_fixed(rule->weight_max);
  }
  if ((rule->present & GMARK_CSS_FACE_HAS_WIDTH) && !rule->width_auto) {
    d->width_min = wf_fixed(rule->width_min);
    d->width_max = wf_fixed(rule->width_max);
  }
  switch (rule->present & GMARK_CSS_FACE_HAS_STYLE ? rule->style : GMARK_CSS_FACE_STYLE_AUTO) {
    case GMARK_CSS_FACE_STYLE_NORMAL: d->slope = GFNT_FACE_SLOPE_UPRIGHT; break;
    case GMARK_CSS_FACE_STYLE_ITALIC: d->slope = GFNT_FACE_SLOPE_ITALIC; break;
    case GMARK_CSS_FACE_STYLE_OBLIQUE:
      d->slope = GFNT_FACE_SLOPE_OBLIQUE;
      d->oblique_min = wf_fixed(rule->oblique_min);
      d->oblique_max = wf_fixed(rule->oblique_max);
      break;
    default: break;
  }
}

/** The descriptor of the rule that layout has no way to be given, or NULL. */
static const char * wf_unbuilt(const GMARK_CSS_Font_Face * rule) {
  const GMARK_CSS_Font_Override * const pairs[] = {rule->ascent, rule->descent, rule->line_gap};
  for (size_t i = 0; i < 3; i++) {
    if (pairs[i][0].kind != pairs[i][1].kind || pairs[i][0].percent != pairs[i][1].percent) {
      return "a metric override of @font-face with a value for the other axis";
    }
  }
  return (rule->present & GMARK_CSS_FACE_HAS_LANGUAGE_OVERRIDE) && !rule->language_override_normal ? "font-language-override of @font-face"
      : (rule->present & GMARK_CSS_FACE_HAS_NAMED_INSTANCE) && !rule->named_instance_auto ? "font-named-instance of @font-face"
      : (rule->present & GMARK_CSS_FACE_HAS_FONT_SIZE) && !rule->font_size_auto ? "font-size of @font-face"
      : rule->present & GMARK_CSS_FACE_HAS_STYLE && (rule->style == GMARK_CSS_FACE_STYLE_LEFT || rule->style == GMARK_CSS_FACE_STYLE_RIGHT)
      ? "font-style: left or right of @font-face"
      : rule->present & (GMARK_CSS_FACE_HAS_SUPERSCRIPT_POSITION | GMARK_CSS_FACE_HAS_SUBSCRIPT_POSITION |
            GMARK_CSS_FACE_HAS_SUPERSCRIPT_SIZE | GMARK_CSS_FACE_HAS_SUBSCRIPT_SIZE) ? "a superscript or subscript override of @font-face"
      : NULL;
}

/** The record matching chooses the face by: the ranges the rule states, `auto` as the normal value. */
static void wf_record(const WebFace * w, GFNT_FontRecord * r) {
  const GFNT_FaceDescriptors * d = &w->described;
  memset(r, 0, sizeof *r);
  r->family = w->family;
  r->wght_axis.present = r->wdth_axis.present = true;
  r->wght_axis.min = d->weight_min ? d->weight_min : 400 * 65536;
  r->wght_axis.max = d->weight_min ? d->weight_max : 400 * 65536;
  r->wdth_axis.min = d->width_min ? d->width_min : 100 * 65536;
  r->wdth_axis.max = d->width_min ? d->width_max : 100 * 65536;
  if (d->slope == GFNT_FACE_SLOPE_ITALIC) {
    r->slant = GFNT_SLANT_ITALIC;
  }
  else if (d->slope == GFNT_FACE_SLOPE_OBLIQUE) {
    r->slant = GFNT_SLANT_OBLIQUE;
    r->slnt_axis.present = true;   /* the axis has the other sign */
    r->slnt_axis.min = -d->oblique_max;
    r->slnt_axis.max = -d->oblique_min;
  }
}

/** Read the `@font-face` rules of `doc` and their files. */
static void wf_open(WebFonts * wf, GMARK_CSSOM_Document * doc, const char * case_path) {
  const GMARK_CSS_Atrule_Set * set = NULL;
  GFNT_FontRecord * records;
  size_t rules, loaded = 0;
  memset(wf, 0, sizeof *wf);
  if (gmark_cssom_document_resource_rules(doc, 0, &set, NULL) != GMARK_CSS_OK) {
    die(case_path, "the @font-face rules");
  }
  rules = set ? gmark_css_atrule_set_count(set) : 0;
  wf->faces = (WebFace *)xrealloc(NULL, (rules ? rules : 1) * sizeof *wf->faces);
  for (size_t i = rules; i-- > 0;) {
    GMARK_CSS_Atrule_Entry entry;
    GMARK_CSS_Font_Face * rule = NULL;
    WebFace * w = &wf->faces[wf->count];
    if (!gmark_css_atrule_set_entry(set, i, &entry) || gmark_css_font_face_from_atrule(entry.rule, &rule) != GMARK_CSS_OK) {
      continue;
    }
    if (gmark_css_font_face_defined(rule)) {
      memset(w, 0, sizeof *w);
      w->family = wf_copy(rule->family.data, rule->family.length);
      w->key = wf_copy(rule->family_key.data, rule->family_key.length);
      w->unbuilt = wf_unbuilt(rule);
      wf_describe(rule, &w->described);
      if (rule->variation_count) {
        w->variations = (GMARK_CSS_Font_Setting *)xrealloc(NULL, rule->variation_count * sizeof *w->variations);
        memcpy(w->variations, rule->variations, rule->variation_count * sizeof *w->variations);
        w->variation_count = rule->variation_count;
      }
      if (rule->feature_count) {
        w->features = (GFNT_ShapeFeature *)xrealloc(NULL, rule->feature_count * sizeof *w->features);
        for (size_t k = 0; k < rule->feature_count; k++) {
          const char * t = rule->features[k].tag;
          const double v = rule->features[k].value;
          w->features[k] = (GFNT_ShapeFeature){.tag = GFNT_TAG(t[0], t[1], t[2], t[3]),
              .value = v >= UINT32_MAX ? UINT32_MAX : v > 0 ? (uint32_t)v : 0};
        }
        w->feature_count = rule->feature_count;
      }
      for (size_t k = 0; k < rule->src_count && !w->face; k++) {
        (void)wf_source(w, &rule->src[k], entry.base_url, case_path);
      }
      wf->count++;
    }
    gmark_css_font_face_free(rule);
  }
  records = (GFNT_FontRecord *)xrealloc(NULL, (wf->count ? wf->count : 1) * sizeof *records);
  wf->members = (size_t *)xrealloc(NULL, (wf->count ? wf->count : 1) * sizeof *wf->members);
  for (size_t i = 0; i < wf->count; i++) {
    if (wf->faces[i].face) {
      wf_record(&wf->faces[i], &records[loaded]);
      wf->members[loaded++] = i;
    }
  }
  if (gfnt_fontset_from_records(records, loaded, NULL, &wf->set, NULL) != GFNT_OK) {
    die(case_path, "the set of the page's own faces");
  }
  free(records);
}

/** Whether two faces of a family differ in nothing that chooses a face, so that they are one composite face. */
static bool wf_alike(const GFNT_FaceDescriptors * a, const GFNT_FaceDescriptors * b) {
  return (a->weight_min ? a->weight_min : 400 * 65536) == (b->weight_min ? b->weight_min : 400 * 65536) &&
      (a->weight_min ? a->weight_max : 400 * 65536) == (b->weight_min ? b->weight_max : 400 * 65536) &&
      (a->width_min ? a->width_min : 100 * 65536) == (b->width_min ? b->width_min : 100 * 65536) &&
      (a->width_min ? a->width_max : 100 * 65536) == (b->width_min ? b->width_max : 100 * 65536) &&
      (a->slope ? a->slope : GFNT_FACE_SLOPE_UPRIGHT) == (b->slope ? b->slope : GFNT_FACE_SLOPE_UPRIGHT) &&
      a->oblique_min == b->oblique_min && a->oblique_max == b->oblique_max;
}

/** Whether a rule of the page describes `family`, whether or not its face loaded. */
static bool wf_describes(const WebFonts * wf, const char * family) {
  char key[512];
  const size_t length = gmark_css_atrule_set_family_key(family, strlen(family), key, sizeof key);
  for (size_t i = 0; (length || !*family) && i < wf->count; i++) { /* a name of no characters is a name */
    if (strlen(wf->faces[i].key) == length && memcmp(wf->faces[i].key, key, length) == 0) {
      return true;
    }
  }
  return false;
}

/**
 * The faces of `family` for `query`, added to `found`: the one matching chooses, with those that differ from it only in the characters
 * they are for. False: no rule describes the family, which is then the pinned fonts' to have.
 */
static bool wf_match(const WebFonts * wf, const char * family, const GFNT_FontQuery * query, const WebFace ** found, size_t * n,
    size_t capacity) {
  GFNT_FontMatch m;
  bool chosen = false;
  if (!wf_describes(wf, family)) {
    return false;
  }
  if (gfnt_fontset_match_family(wf->set, family, query, NULL, &m, &chosen, NULL) != GFNT_OK) {
    die(family, "matching the page's own faces");
  }
  for (size_t i = 0; chosen && i < wf->count; i++) {
    const WebFace * w = &wf->faces[i], * best = &wf->faces[wf->members[m.index]];
    bool dup = !w->face || strcmp(w->key, best->key) != 0 || !wf_alike(&w->described, &best->described);
    for (size_t k = 0; k < *n && !dup; k++) {
      dup = found[k] == w;
    }
    if (dup) {
      continue;
    }
    if (*n == capacity) {
      die(family, "more faces in one list than render keeps");
    }
    if (w->unbuilt) {
      const GLAY_Refusal refusal = {.feature = w->unbuilt, .step = "?"};
      layout_refused(NULL, &refusal);
    }
    found[(*n)++] = w;
  }
  return true;
}

/** Where on its axes a described face is set for `query`: matching's values, then the rule's `font-variation-settings`. */
static void wf_locate(const WebFace * w, const GFNT_FontQuery * query, GFNT_F16Dot16 * user, GFNT_F2Dot14 * coords, size_t axes, bool * opsz) {
  GFNT_FontMatch m;
  size_t count = 0;
  gfnt_face_match(w->face, query, &m);
  if (gfnt_fontmatch_axes(w->face, &m, user, axes, &count, NULL) != GFNT_OK) {
    die(w->family, "the place of a variable face on its axes");
  }
  for (size_t i = 0; w->variation_count && i < axes; i++) {
    GFNT_Axis axis;
    if (gfnt_face_axis_at(w->face, i, &axis, NULL) != GFNT_OK) {
      die(w->family, "an axis of a variable face");
    }
    for (size_t k = 0; k < w->variation_count; k++) {
      const char * t = w->variations[k].tag;
      if (GFNT_TAG(t[0], t[1], t[2], t[3]) == axis.tag) {
        user[i] = wf_fixed(w->variations[k].value);
        *opsz = *opsz || axis.tag == GFNT_TAG('o', 'p', 's', 'z');
      }
    }
  }
  if (gfnt_face_normalize(w->face, user, axes, coords, axes, NULL) != GFNT_OK) {
    die(w->family, "the location of a variable face");
  }
}

static void wf_list_free(WebList * list) {
  free(list->faces);
  free(list->variations);
  free(list->features);
  free(list->feature_counts);
  free(list->located);
  free(list->coords);
  free(list->axes);
  free(list->user);
  free(list->opsz);
  free(list);
}

/** Keep a list for layout: `faces[i]` is `webs[i]`'s where that is not NULL. */
static void wf_give(WebFonts * wf, const GFNT_FontQuery * query, const GFNT_Face * const * faces, const WebFace * const * webs, size_t n,
    GLAY_FontMatch * out) {
  WebList * list = (WebList *)xrealloc(NULL, sizeof *list);
  size_t axes[64], total = 0, at = 0, featured = 0;
  if (n > sizeof axes / sizeof axes[0]) {
    die("the fonts", "more faces in one list than render keeps");
  }
  for (size_t i = 0; i < n; i++) {
    if (!webs[i] || gfnt_face_axis_count(faces[i], &axes[i], NULL) != GFNT_OK || axes[i] > 64) {
      axes[i] = 0;
    }
    total += axes[i];
  }
  list->faces = (const GFNT_Face **)xrealloc(NULL, n * sizeof *list->faces);
  list->variations = (const GFNT_Variation **)xrealloc(NULL, n * sizeof *list->variations);
  list->located = (GFNT_Variation *)xrealloc(NULL, n * sizeof *list->located);
  list->coords = (GFNT_F2Dot14 *)xrealloc(NULL, (total ? total : 1) * sizeof *list->coords);
  list->user = (GFNT_F16Dot16 *)xrealloc(NULL, (total ? total : 1) * sizeof *list->user);
  list->axes = (const GFNT_F16Dot16 **)xrealloc(NULL, n * sizeof *list->axes);
  list->opsz = (bool *)xrealloc(NULL, n * sizeof *list->opsz);
  list->features = (const GFNT_ShapeFeature **)xrealloc(NULL, n * sizeof *list->features);
  list->feature_counts = (size_t *)xrealloc(NULL, n * sizeof *list->feature_counts);
  for (size_t i = 0; i < n; i++) {
    list->features[i] = webs[i] ? webs[i]->features : NULL;
    list->feature_counts[i] = webs[i] ? webs[i]->feature_count : 0;
    featured += list->feature_counts[i];
    list->faces[i] = faces[i];
    list->variations[i] = NULL;
    list->axes[i] = NULL;
    list->opsz[i] = false;
    if (axes[i]) {
      wf_locate(webs[i], query, &list->user[at], &list->coords[at], axes[i], &list->opsz[i]);
      list->axes[i] = &list->user[at];
      memset(&list->located[i], 0, sizeof list->located[i]);
      list->located[i].coords = &list->coords[at];
      list->located[i].count = axes[i];
      list->variations[i] = &list->located[i];
      at += axes[i];
    }
  }
  list->count = n;
  /* One answer keeps one address, so that text of two elements with the same fonts is one run. */
  for (const WebList * l = wf->lists; l; l = l->next) {
    bool same = l->count == n;
    for (size_t i = 0; same && i < n; i++) {
      const GFNT_Variation * a = l->variations[i], * b = list->variations[i];
      same = l->faces[i] == list->faces[i] && l->opsz[i] == list->opsz[i] && !a == !b &&
          (!a || (memcmp(a->coords, b->coords, a->count * sizeof *a->coords) == 0 &&
                  memcmp(l->axes[i], list->axes[i], a->count * sizeof *list->user) == 0));
    }
    if (same) {
      out->faces = l->faces;
      out->variations = total ? l->variations : NULL;
      out->axes = total ? l->axes : NULL;
      out->optical_size_set = l->opsz;
      out->features = featured ? l->features : NULL;
      out->feature_counts = featured ? l->feature_counts : NULL;
      out->count = n;
      wf_list_free(list);
      return;
    }
  }
  list->next = wf->lists;
  wf->lists = list;
  out->faces = list->faces;
  out->variations = total ? list->variations : NULL;
  out->axes = total ? list->axes : NULL;
  out->optical_size_set = list->opsz;
  out->features = featured ? list->features : NULL;
  out->feature_counts = featured ? list->feature_counts : NULL;
  out->count = n;
}

/** The family the rule gives a face of the page, or NULL. */
static const char * wf_family(const GFNT_Face * face) {
  for (size_t i = 0; i < g_wf.count; i++) {
    if (g_wf.faces[i].face == face) {
      return g_wf.faces[i].family;
    }
  }
  return NULL;
}

/** Release the faces of a document, once nothing laid out with them is left. */
static void wf_close(WebFonts * wf) {
  while (wf->lists) {
    WebList * next = wf->lists->next;
    wf_list_free(wf->lists);
    wf->lists = next;
  }
  for (size_t i = 0; i < wf->count; i++) {
    gfnt_face_free(wf->faces[i].face);
    gfnt_blob_destroy(wf->faces[i].blob);
    free(wf->faces[i].family);
    free(wf->faces[i].key);
    free((void *)wf->faces[i].described.ranges);
    free(wf->faces[i].variations);
    free(wf->faces[i].features);
  }
  free(wf->faces);
  free(wf->members);
  gfnt_fontset_free(wf->set);
  memset(wf, 0, sizeof *wf);
}
