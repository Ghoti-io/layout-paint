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
 * `text-indent: -9999999em`, `left: -99999999999px` and a box of a billion pixels are how pages hide things. Layout holds a length to 2^25 px,
 * and a sink holds a coordinate to 2^24 device pixels and refuses an item with one past it, wherever the rest of it is. So the
 * finished list is brought within 2^23 (far.h): at that distance nothing can be seen, and an outline moved there keeps the same
 * winding number at every point nearer, which is all that a fill or a clip asks of it.
 *
 * The rule for an outline: each point goes to the nearest point of the square of that half-width. A segment that is inside the square stays; an
 * axis-aligned line, clamped, is the same line inside the square; a segment beyond one side of it, its control points
 * all there, stays beyond that side. Any other segment would change inside the square, and then the outline is not touched.
 */

#include "far.h"

#include <ghoti.io/shape-geometry/arc.h>
#include <ghoti.io/shape-geometry/map.h>
#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-scene/filter.h>
#include <ghoti.io/shape-scene/projective.h>
#include <ghoti.io/shape-scene/stroke.h>

#include <string.h>

/** Items of pictures looked into, over one list: past it a picture is taken as near. */
#define PICTURE_ITEMS 65536

/** How far from its origin a glyph is taken to reach, in ems. */
#define GLYPH_EMS 64

/** Which sides of the square a point is beyond. */
enum { LEFT = 1, RIGHT = 2, OVER = 4, UNDER = 8 };

static double magnitude(double v) {
  return v < 0 ? -v : v;
}

static double larger(double a, double b) {
  return a > b ? a : b;
}

static unsigned sides(GSHGEOM_Point q, double at) {
  return (q.x < -at ? LEFT : 0u) | (q.x > at ? RIGHT : 0u) | (q.y < -at ? OVER : 0u) | (q.y > at ? UNDER : 0u);
}

/** The most `map` makes of a length: a bound, by the sum of the parts. */
static double stretch(const GSHGEOM_Map * map) {
  return magnitude(map->m[0][0]) + magnitude(map->m[0][1]) + magnitude(map->m[1][0]) + magnitude(map->m[1][1]);
}

typedef enum Reach {
  NEAR,    ///< Within the square, or nothing can be said.
  CROSSES, ///< Partly past it.
  BEYOND   ///< Wholly past one side of it.
} Reach;

/** An element of a path, and points on the device that its segment is within the hull of. */
typedef struct Segment {
  GSHGEOM_Verb verb;
  GSHGEOM_Curve curve; ///< The segment, unless it is an arc.
  GSHGEOM_Arc arc;
  GSHGEOM_Point p[4];  ///< Its control points, or for an arc two opposite corners of a box round its ellipse.
  int count;
  GSHGEOM_Point first, last; ///< Its ends, on the device.
} Segment;

/** Element `i` of `path` under `map`; false for what a map cannot take. */
static bool segment_read(const GSHGEOM_Path * path, size_t i, const GSHGEOM_Map * map, Segment * out) {
  GSHGEOM_Element e;
  GSHGEOM_Curve c;
  if (gshgeom_path_verb(path, i, &out->verb) != GSHGEOM_OK) {
    return false;
  }
  if (out->verb == GSHGEOM_VERB_ARC) {
    GSHGEOM_Point o, u, v;
    if (gshgeom_path_arc(path, i, &out->arc) != GSHGEOM_OK || gshgeom_map_apply_point(map, out->arc.center, &o) != GSHGEOM_OK ||
        gshgeom_map_apply_vector(map, out->arc.u, &u) != GSHGEOM_OK || gshgeom_map_apply_vector(map, out->arc.v, &v) != GSHGEOM_OK ||
        gshgeom_map_apply_point(map, out->arc.start, &out->first) != GSHGEOM_OK ||
        gshgeom_map_apply_point(map, out->arc.end, &out->last) != GSHGEOM_OK) {
      return false;
    }
    out->p[0] = out->p[1] = o;
    out->p[0].x -= magnitude(u.x) + magnitude(v.x);
    out->p[0].y -= magnitude(u.y) + magnitude(v.y);
    out->p[1].x += magnitude(u.x) + magnitude(v.x);
    out->p[1].y += magnitude(u.y) + magnitude(v.y);
    out->count = 2;
    return true;
  }
  if (gshgeom_path_element(path, i, &e) != GSHGEOM_OK || gshgeom_map_apply_curve(map, &e.curve, &c) != GSHGEOM_OK) {
    return false;
  }
  out->curve = e.curve;
  out->count = gshgeom_curve_point_count(c.kind);
  memcpy(out->p, c.p, sizeof out->p);
  out->first = c.p[0];
  out->last = c.p[out->count - 1];
  return true;
}

/** Where the points of `path` are under `map`, with `more` device pixels round them. */
static Reach path_reach(const GSHGEOM_Path * path, const GSHGEOM_Map * map, double more) {
  const size_t n = gshgeom_path_element_count(path);
  unsigned all = LEFT | RIGHT | OVER | UNDER, any = 0;
  for (size_t i = 0; i < n; i++) {
    Segment g;
    if (!segment_read(path, i, map, &g)) {
      return NEAR;
    }
    for (int k = 0; k < g.count; k++) {
      all &= sides(g.p[k], GLAYPAINT_FAR + more);
      any |= sides(g.p[k], GLAYPAINT_FAR);
    }
  }
  return !n ? NEAR : all ? BEYOND : any ? CROSSES : NEAR;
}

/** The coordinate of `p` that `map` takes to device coordinate `axis`, with the clamped value it comes from; the map keeps the axes. */
static void clamp_point(const GSHGEOM_Map * map, GSHGEOM_Point * p, GSHGEOM_Point q) {
  const double at[2] = {q.x, q.y};
  for (int axis = 0; axis < 2; axis++) {
    if (magnitude(at[axis]) > GLAYPAINT_FAR) {
      const double to = (at[axis] < 0 ? -GLAYPAINT_FAR : GLAYPAINT_FAR) - map->t[axis];
      if (map->m[axis][0] != 0) {
        p->x = to / map->m[axis][0];
      }
      else {
        p->y = to / map->m[axis][1];
      }
    }
  }
}

/** Whether a segment is the same inside the square once its points are in it. */
static bool keeps(const GSHGEOM_Point * p, int count, bool line) {
  unsigned all = LEFT | RIGHT | OVER | UNDER, any = 0;
  for (int k = 0; k < count; k++) {
    all &= sides(p[k], GLAYPAINT_FAR);
    any |= sides(p[k], GLAYPAINT_FAR);
  }
  return !any || all || (line && (p[0].x == p[1].x || p[0].y == p[1].y));
}

/** `path` with every point in the square, into `*out`; NULL when a segment would change inside it, or `map` turns by less than a quarter. */
static GLAYPAINT_Result path_clamped(const GSHGEOM_Path * path, const GSHGEOM_Map * map, GSHGEOM_Path ** out) {
  const size_t n = gshgeom_path_element_count(path);
  const bool straight = map->m[0][1] == 0 && map->m[1][0] == 0 && map->m[0][0] != 0 && map->m[1][1] != 0;
  const bool turned = map->m[0][0] == 0 && map->m[1][1] == 0 && map->m[0][1] != 0 && map->m[1][0] != 0;
  GSHGEOM_Path * made = NULL;
  GSHGEOM_Point ends[2] = {{0, 0, 0}, {0, 0, 0}}; /* the subpath's start, and where it is */
  GSHGEOM_Result g;
  *out = NULL;
  if (!straight && !turned) {
    return GLAYPAINT_OK;
  }
  g = gshgeom_path_create(NULL, NULL, 2, &made);
  for (size_t i = 0; g == GSHGEOM_OK && i <= n; i++) {
    Segment e;
    const bool read = i == n || segment_read(path, i, map, &e);
    /* A subpath that is not closed is filled as if it were: the line back is one of its segments. */
    bool kept = read && (!(i == n || e.verb == GSHGEOM_VERB_MOVE) || keeps(ends, 2, true));
    if (kept && i < n) {
      kept = keeps(e.p, e.count, e.verb != GSHGEOM_VERB_ARC && e.curve.kind == GSHGEOM_CURVE_LINE);
      ends[0] = e.verb == GSHGEOM_VERB_MOVE ? e.first : ends[0];
      ends[1] = e.last;
    }
    if (!kept) {
      gshgeom_path_destroy(made);
      return GLAYPAINT_OK;
    }
    if (i == n) {
      break;
    }
    if (e.verb == GSHGEOM_VERB_ARC) {
      if (sides(e.p[0], GLAYPAINT_FAR) | sides(e.p[1], GLAYPAINT_FAR)) { /* beyond one side: any way between its ends will do there */
        clamp_point(map, &e.arc.end, e.last);
        g = gshgeom_path_line_to(made, e.arc.end);
      }
      else {
        g = gshgeom_path_append_arc(made, &e.arc);
      }
      continue;
    }
    for (int k = 0; k < e.count; k++) {
      clamp_point(map, &e.curve.p[k], e.p[k]);
    }
    switch (e.verb) {
      case GSHGEOM_VERB_MOVE: g = gshgeom_path_move_to(made, e.curve.p[0]); break;
      case GSHGEOM_VERB_LINE: g = gshgeom_path_line_to(made, e.curve.p[1]); break;
      case GSHGEOM_VERB_QUADRATIC: g = gshgeom_path_quadratic_to(made, e.curve.p[1], e.curve.p[2]); break;
      case GSHGEOM_VERB_CUBIC: g = gshgeom_path_cubic_to(made, e.curve.p[1], e.curve.p[2], e.curve.p[3]); break;
      case GSHGEOM_VERB_RATIONAL_QUADRATIC:
        g = gshgeom_path_rational_quadratic_to(made, e.curve.p[1], e.curve.p[2], e.curve.w);
        break;
      case GSHGEOM_VERB_RATIONAL_CUBIC:
        g = gshgeom_path_rational_cubic_to(made, e.curve.p[1], e.curve.p[2], e.curve.p[3], e.curve.w);
        break;
      case GSHGEOM_VERB_CLOSE: g = gshgeom_path_close(made); break;
      default: g = GSHGEOM_ERR_INTERNAL; break;
    }
  }
  if (g != GSHGEOM_OK) {
    gshgeom_path_destroy(made);
    return g == GSHGEOM_ERR_OOM ? GLAYPAINT_ERR_OOM : GLAYPAINT_ERR_INTERNAL;
  }
  *out = made;
  return GLAYPAINT_OK;
}

/** Whether a glyph of a run of `size` at `p` is out of sight: its origin is past the square by GLYPH_EMS, which no outline reaches back over. */
static bool glyph_beyond(const GSHGEOM_Map * map, const GSHSCENE_Glyph * g, double size, double more) {
  const GSHGEOM_Point p = {g->x, g->y, 0};
  GSHGEOM_Point q;
  return gshgeom_map_apply_point(map, p, &q) == GSHGEOM_OK && sides(q, GLAYPAINT_FAR + GLYPH_EMS * size * stretch(map) + more) != 0;
}

/** How far a stroke is drawn from its centerline, in device pixels. */
static double stroke_more(const GSHSCENE_Item * it, const GSHGEOM_Map * map) {
  GSHSCENE_Stroke_Style style;
  if (it->kind != GSHSCENE_ITEM_STROKE) {
    return 0;
  }
  if (gshscene_resource_stroke_style(it->style, &style) != GSHSCENE_OK || style.width_profile || style.linetype) {
    return 0x1p60; /* nothing is beyond that */
  }
  return style.width * larger(style.miter_limit, 2) * larger(stretch(map), 1);
}

/**
 * Whether a filter leaves far things far: every step of it takes a pixel from nearer than a quarter of the square's width, so what is
 * drawn near the origin is made of what is inside the square.
 */
static bool filter_is_short(const GSHSCENE_Resource * resource) {
  GSHSCENE_Filter f;
  double reach = 0;
  if (gshscene_resource_filter(resource, &f) != GSHSCENE_OK) {
    return false;
  }
  for (size_t i = 0; i < f.primitive_count; i++) {
    const GSHSCENE_Filter_Primitive * p = &f.primitives[i];
    switch (p->kind) {
      case GSHSCENE_FILTER_FLOOD: case GSHSCENE_FILTER_MERGE: case GSHSCENE_FILTER_BLEND: case GSHSCENE_FILTER_COMPOSITE:
      case GSHSCENE_FILTER_COLOR_MATRIX: case GSHSCENE_FILTER_COMPONENT_TRANSFER:
        break;
      case GSHSCENE_FILTER_OFFSET: case GSHSCENE_FILTER_DROP_SHADOW: case GSHSCENE_FILTER_GAUSSIAN_BLUR: case GSHSCENE_FILTER_MORPHOLOGY:
        if (p->kind == GSHSCENE_FILTER_GAUSSIAN_BLUR && p->edge_mode != GSHSCENE_FILTER_EDGE_NONE) {
          return false; /* it repeats what is at an edge, which may be moved */
        }
        reach += magnitude(p->dx) + magnitude(p->dy) + 8 * (p->sx + p->sy);
        break;
      default: return false;
    }
  }
  return reach < GLAYPAINT_FAR / 2;
}

typedef struct Trim {
  const GLAYPAINT_Allocator * al;
  GSHSCENE_Store * store;
  size_t looked; ///< Items of pictures looked into.
} Trim;

static Reach item_reach(Trim * t, const GSHSCENE_Item * it, const GSHGEOM_Map * map);

/** Whether everything `picture` draws under `map` is out of sight. */
static bool picture_beyond(Trim * t, const GSHSCENE_Resource * picture, const GSHGEOM_Map * map) {
  const GSHSCENE_List * list = gshscene_resource_picture(picture);
  const size_t n = gshscene_list_count(list);
  if (magnitude(map->t[0]) <= GLAYPAINT_FAR && magnitude(map->t[1]) <= GLAYPAINT_FAR) {
    return false; /* its origin is near, so what it draws is taken to be */
  }
  for (size_t i = 0; i < n; i++) {
    const GSHSCENE_Item * it = NULL;
    GSHGEOM_Map inner;
    if (++t->looked > PICTURE_ITEMS || gshscene_list_item(list, i, &it) != GSHSCENE_OK) {
      return false;
    }
    switch (it->kind) {
      case GSHSCENE_ITEM_CLIP_PUSH: case GSHSCENE_ITEM_CLIP_POP: case GSHSCENE_ITEM_GROUP_POP: break; /* they draw nothing */
      case GSHSCENE_ITEM_GROUP_PUSH:
        if (it->group.filter && !filter_is_short(it->group.filter)) {
          return false;
        }
        break;
      case GSHSCENE_ITEM_FILL: case GSHSCENE_ITEM_STROKE: case GSHSCENE_ITEM_INSTANCE:
        if (gshgeom_map_compose(map, &it->map, &inner) != GSHGEOM_OK || item_reach(t, it, &inner) != BEYOND) {
          return false;
        }
        break;
      default: return false;
    }
  }
  return true;
}

/** Where item `it` (a fill, a stroke, a clip or an instance) is drawn under `map`. */
static Reach item_reach(Trim * t, const GSHSCENE_Item * it, const GSHGEOM_Map * map) {
  if (map->dim != 2) {
    return NEAR;
  }
  switch (gshscene_resource_kind(it->resource)) {
    case GSHSCENE_RESOURCE_PATH: return path_reach(gshscene_resource_path(it->resource), map, stroke_more(it, map));
    case GSHSCENE_RESOURCE_PICTURE: return picture_beyond(t, it->resource, map) ? BEYOND : NEAR;
    case GSHSCENE_RESOURCE_GLYPH_RUN: {
      GSHSCENE_Glyph_Run run;
      const double more = stroke_more(it, map);
      size_t out = 0;
      if (gshscene_resource_glyph_run(it->resource, &run) != GSHSCENE_OK || run.source != GSHSCENE_GLYPHS_FROM_FONT) {
        return NEAR;
      }
      for (size_t i = 0; i < run.glyph_count; i++) {
        out += glyph_beyond(map, &run.glyphs[i], run.size, more);
      }
      return !out ? NEAR : out == run.glyph_count ? BEYOND : CROSSES;
    }
    default: return NEAR;
  }
}

static GLAYPAINT_Result from_scene(GSHSCENE_Result r) {
  switch (r) {
    case GSHSCENE_OK: return GLAYPAINT_OK;
    case GSHSCENE_ERR_OOM: return GLAYPAINT_ERR_OOM;
    case GSHSCENE_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

/** The resource of `it`, which crosses the square, brought into it; NULL when it is to stay. A clip that is `beyond` it is an empty one. */
static GLAYPAINT_Result brought_in(Trim * t, const GSHSCENE_Item * it, bool beyond, const GSHSCENE_Resource ** out,
    const GSHSCENE_Resource ** text) {
  GSHGEOM_Path * path = NULL;
  GSHSCENE_Glyph_Run run;
  GSHSCENE_Glyph * kept;
  GSHSCENE_Result s;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  size_t n = 0, * from = NULL;
  *out = NULL;
  *text = NULL;
  if (beyond || gshscene_resource_kind(it->resource) == GSHSCENE_RESOURCE_PATH) {
    if (beyond) {
      r = gshgeom_path_create(NULL, NULL, 2, &path) == GSHGEOM_OK ? GLAYPAINT_OK : GLAYPAINT_ERR_OOM;
    }
    else if (it->kind != GSHSCENE_ITEM_STROKE) { /* a stroke's dashes are reckoned along its whole centerline */
      r = path_clamped(gshscene_resource_path(it->resource), &it->map, &path);
    }
    if (r == GLAYPAINT_OK && path) {
      r = from_scene(gshscene_store_intern_path(t->store, path, out));
    }
    gshgeom_path_destroy(path);
    return r;
  }
  if (gshscene_resource_glyph_run(it->resource, &run) != GSHSCENE_OK) {
    return GLAYPAINT_ERR_INTERNAL;
  }
  if (!(kept = t->al->calloc_fn(t->al->ctx, run.glyph_count, sizeof *kept))) {
    return GLAYPAINT_ERR_OOM;
  }
  if (it->text && !(from = t->al->calloc_fn(t->al->ctx, run.glyph_count, sizeof *from))) {
    t->al->free_fn(t->al->ctx, kept);
    return GLAYPAINT_ERR_OOM;
  }
  for (size_t i = 0; i < run.glyph_count; i++) {
    if (!glyph_beyond(&it->map, &run.glyphs[i], run.size, stroke_more(it, &it->map))) {
      if (from) {
        from[n] = i;
      }
      kept[n++] = run.glyphs[i];
    }
  }
  run.glyphs = kept;
  run.glyph_count = n;
  s = gshscene_store_intern_glyph_run(t->store, &run, out);
  if (s == GSHSCENE_OK && from && n) {
    s = gshscene_store_intern_run_text_subset(t->store, it->text, from, n, text);
  }
  t->al->free_fn(t->al->ctx, from);
  t->al->free_fn(t->al->ctx, kept);
  return from_scene(s);
}

static GSHSCENE_Result record(GSHSCENE_List * list, const GSHSCENE_Item * it, const GSHSCENE_Resource * resource) {
  const GSHSCENE_Projective * p = &it->projective;
  switch (it->kind) {
    case GSHSCENE_ITEM_FILL:
      return gshscene_list_fill_antialias(list, resource, &it->map, it->fill_rule, &it->paint, (GSHSCENE_Antialias)it->antialias, it->layer, it->depth);
    case GSHSCENE_ITEM_STROKE:
      return gshscene_list_stroke_antialias(list, resource, it->style, &it->map, &it->paint, (GSHSCENE_Antialias)it->antialias, it->layer, it->depth);
    case GSHSCENE_ITEM_CLIP_PUSH: return gshscene_list_clip_push(list, resource, &it->map, it->fill_rule, it->layer, it->depth);
    case GSHSCENE_ITEM_CLIP_POP: return gshscene_list_clip_pop(list);
    case GSHSCENE_ITEM_GROUP_PUSH: return gshscene_list_group_push(list, &it->group, it->layer, it->depth);
    case GSHSCENE_ITEM_GROUP_POP: return gshscene_list_group_pop(list);
    case GSHSCENE_ITEM_INSTANCE: return gshscene_list_instance(list, resource, &it->map, it->layer, it->depth);
    case GSHSCENE_ITEM_PLACEHOLDER:
      return gshscene_list_placeholder(list, it->placeholder.source, it->placeholder.code, it->placeholder.approximated,
          it->placeholder.has_box ? it->placeholder.box : NULL, &it->map, it->layer, it->depth);
    case GSHSCENE_ITEM_PROJECTIVE:
      return gshscene_list_projective(list, resource, p->window, p->h, p->polygon, p->vertex_count, (GSHSCENE_Image_Filter)p->magnify,
          (GSHSCENE_Image_Filter)p->minify, it->layer, it->depth);
    default: return GSHSCENE_ERR_UNSUPPORTED;
  }
}

GSHSCENE_Result glaypaint__record(GSHSCENE_List * list, const GSHSCENE_Item * it, const GSHSCENE_Resource * resource) {
  GSHSCENE_Result s = record(list, it, resource);
  /* The characters beside a run go with it. A run brought into the square has fewer glyphs: its text is cut by the caller. */
  if (s == GSHSCENE_OK && it->text && resource == it->resource) {
    s = gshscene_list_set_text(list, gshscene_list_count(list) - 1, it->text);
  }
  if (s == GSHSCENE_OK && it->tag) {
    s = gshscene_list_set_tag(list, gshscene_list_count(list) - 1, it->tag);
  }
  return s;
}

GLAYPAINT_Result glaypaint__far_trim(const GLAYPAINT_Allocator * al, GSHSCENE_Store * store, GSHSCENE_List ** list) {
  const size_t n = gshscene_list_count(*list);
  Trim t = {al, store, 0};
  GSHSCENE_List * made = NULL;
  size_t open = 0, filtered = 0; /* the groups open, and the first of them whose filter moves things far, counted from 1 */
  GLAYPAINT_Result r = GLAYPAINT_OK;
  for (size_t i = 0; r == GLAYPAINT_OK && i < n; i++) {
    const GSHSCENE_Item * it = NULL;
    const GSHSCENE_Resource * instead = NULL;
    const GSHSCENE_Resource * instead_text = NULL;
    Reach reach = NEAR;
    if (gshscene_list_item(*list, i, &it) != GSHSCENE_OK) {
      r = GLAYPAINT_ERR_INTERNAL;
      break;
    }
    if (it->kind == GSHSCENE_ITEM_GROUP_PUSH) {
      open++;
      filtered = !filtered && it->group.filter && !filter_is_short(it->group.filter) ? open : filtered;
    }
    else if (it->kind == GSHSCENE_ITEM_GROUP_POP) {
      filtered = filtered == open ? 0 : filtered;
      open--;
    }
    else if (!filtered && (it->kind == GSHSCENE_ITEM_FILL || it->kind == GSHSCENE_ITEM_STROKE || it->kind == GSHSCENE_ITEM_CLIP_PUSH ||
                              it->kind == GSHSCENE_ITEM_INSTANCE)) {
      reach = item_reach(&t, it, &it->map);
    }
    if (reach == CROSSES || (reach == BEYOND && it->kind == GSHSCENE_ITEM_CLIP_PUSH)) {
      r = brought_in(&t, it, reach == BEYOND, &instead, &instead_text);
    }
    if (r == GLAYPAINT_OK && !made && (instead || reach == BEYOND)) {
      /* The first one: what is before it is as it was. */
      r = from_scene(gshscene_list_create(NULL, NULL, store, &made));
      for (size_t k = 0; r == GLAYPAINT_OK && k < i; k++) {
        const GSHSCENE_Item * before = NULL;
        r = gshscene_list_item(*list, k, &before) == GSHSCENE_OK ? from_scene(glaypaint__record(made, before, before->resource)) : GLAYPAINT_ERR_INTERNAL;
      }
    }
    if (r == GLAYPAINT_OK && made && (reach != BEYOND || it->kind == GSHSCENE_ITEM_CLIP_PUSH)) {
      r = from_scene(glaypaint__record(made, it, instead ? instead : it->resource));
      if (r == GLAYPAINT_OK && instead_text) {
        r = from_scene(gshscene_list_set_text(made, gshscene_list_count(made) - 1, instead_text));
      }
    }
    gshscene_resource_release(instead);
    gshscene_resource_release(instead_text);
  }
  if (r == GLAYPAINT_OK && made) {
    r = from_scene(gshscene_list_close(made));
  }
  if (r != GLAYPAINT_OK) {
    gshscene_list_destroy(made);
    return r;
  }
  if (made) {
    gshscene_list_destroy(*list);
    *list = made;
  }
  return GLAYPAINT_OK;
}
