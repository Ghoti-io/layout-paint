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
 * `border-image` (CSS Backgrounds 3, 6): the picture cut into nine pieces by `border-image-slice`, the four corners put in the
 * corners of the border image area at the sizes of `border-image-width`, the four edges stretched, repeated, rounded or
 * spaced between them, and with `fill` the middle piece inside. The picture takes the place of the border; the radii of
 * the box do not clip it.
 */

#include <ghoti.io/layout-paint/macros.h>
#include <ghoti.io/math/basic.h>

#include "paintimg.h"

#include <stdint.h>
#include <string.h>

enum { RM_STRETCH, RM_REPEAT, RM_ROUND, RM_SPACE };

typedef struct Dim {
  bool automatic;
  double value; ///< Device px: the size of a side; for a slice, a fraction of the picture.
} Dim;

static double floor_d(double v) {
  double f;
  if (!(v > -4.0e15 && v < 4.0e15)) {
    return v;
  }
  f = gmath_trunc(v);
  return f > v ? f - 1.0 : f;
}

static double round_d(double v) {
  return floor_d(v + 0.5);
}

/** The four values of a `<top> <right> <bottom> <left>` shorthand list from one to four tokens. */
static bool expand4(size_t n, size_t from[4]) {
  switch (n) {
    case 1: from[0] = from[1] = from[2] = from[3] = 0; return true;
    case 2: from[0] = from[2] = 0; from[1] = from[3] = 1; return true;
    case 3: from[0] = 0; from[1] = from[3] = 1; from[2] = 2; return true;
    case 4: from[0] = 0; from[1] = 1; from[2] = 2; from[3] = 3; return true;
    default: return false;
  }
}

static bool is_number(const GMARK_CSS_Value * v) {
  return v && (v->kind == GMARK_CSS_VAL_NUMBER || v->kind == GMARK_CSS_VAL_INTEGER || v->kind == GMARK_CSS_VAL_ZERO);
}

static double number_of(const GMARK_CSS_Value * v) {
  return v->kind == GMARK_CSS_VAL_ZERO ? 0 : v->number;
}

static int read_mode(const GLAYPAINT_Tok * t) {
  if (glaypaint__tok_is(t, "repeat")) return RM_REPEAT;
  if (glaypaint__tok_is(t, "round")) return RM_ROUND;
  if (glaypaint__tok_is(t, "space")) return RM_SPACE;
  return RM_STRETCH;
}

/**
 * The tiles of one axis of an edge piece: the region [r0, r0 + rl) is filled with tiles `tile` long. `stretch` has one tile
 * as long as the region; `round` fits a whole number by changing the tile length (returned in `*tile`); `space` fits a
 * whole number at the tile's own length and spreads the room; `repeat` keeps the length and centers the run.
 */
static size_t axis_runs(int mode, double r0, double rl, double * tile, double * first, double * step) {
  double t = *tile;
  if (mode == RM_STRETCH || !(t > 0)) {
    *tile = rl;
    *first = r0;
    *step = rl;
    return rl > 0 ? 1 : 0;
  }
  switch (mode) {
    case RM_ROUND: {
      double k = round_d(rl / t);
      if (k < 1) {
        k = 1;
      }
      *tile = rl / k;
      *first = r0;
      *step = *tile;
      return (size_t)k;
    }
    case RM_SPACE: {
      double k = floor_d(rl / t + 1e-9);
      if (k < 1) {
        return 0;
      }
      *step = (rl - k * t) / (k + 1);
      *first = r0 + *step;
      *step += t;
      return (size_t)k;
    }
    default: {
      /* The run is centered on the region and is cut at its ends. */
      double mid = r0 + rl / 2, start = mid - t / 2, k;
      k = -floor_d(-(start - r0) / t + 1e-9);
      *first = start - k * t;
      *step = t;
      k = floor_d((r0 + rl - *first) / t - 1e-9) + 1;
      return k > 0 ? (size_t)k : 0;
    }
  }
}

typedef struct Piece {
  double sx, sy, sw, sh; ///< In the picture at its concrete size.
} Piece;

/** Draw one piece of the picture stretched into `dest`, or tiled in it at `tw` by `th` by the modes. */
static GLAYPAINT_Result draw_piece(const GLAYPAINT_Surface * s, GLAYPAINT_Picture * pic, double pw, double ph, Piece src, GLAYPAINT_Rect dest,
    int mode_x, int mode_y, double scale_x, double scale_y) {
  double tw = src.sw * scale_x, th = src.sh * scale_y, fx, sx, fy, sy;
  size_t nx, ny;
  GLAYPAINT_Result r;
  if (!(src.sw > 0 && src.sh > 0 && dest.w > 0 && dest.h > 0)) {
    return GLAYPAINT_OK;
  }
  nx = axis_runs(mode_x, dest.x, dest.w, &tw, &fx, &sx);
  ny = axis_runs(mode_y, dest.y, dest.h, &th, &fy, &sy);
  if (nx * ny > (size_t)1 << 16) {
    return glaypaint_report_note(s->report, GLAYPAINT_DIAGNOSTIC_LIMIT, 0, "a border image has too many tiles"), GLAYPAINT_OK;
  }
  for (size_t j = 0; j < ny; j++) {
    for (size_t i = 0; i < nx; i++) {
      double kx = tw / src.sw, ky = th / src.sh, x = fx + (double)i * sx, y = fy + (double)j * sy;
      GLAYPAINT_Rect clip = dest, window;
      /* A tile covers the pixels whose centers it holds (an edge at a center is the start of the tile after it), cut by the region;
         it is sampled at its exact place. */
      double ax = -glaypaint__snap(-x), ay = -glaypaint__snap(-y), bx = -glaypaint__snap(-(x + tw)), by = -glaypaint__snap(-(y + th));
      double cx1 = clip.x + clip.w, cy1 = clip.y + clip.h;
      if (ax > clip.x) clip.x = ax;
      if (ay > clip.y) clip.y = ay;
      if (bx < cx1) cx1 = bx;
      if (by < cy1) cy1 = by;
      clip.w = cx1 - clip.x;
      clip.h = cy1 - clip.y;
      if (!(clip.w > 0 && clip.h > 0)) {
        continue;
      }
      window.x = src.sx * kx;
      window.y = src.sy * ky;
      window.w = tw;
      window.h = th;
      if ((r = s->count(s->ctx)) != GLAYPAINT_OK) {
        return r;
      }
      /* An SVG image is drawn once at its size and the slices are scaled from it: its `viewBox` does not fit each slice anew. */
      const GLAYPAINT_Picture * const source = glaypaint__picture_source(pic);
      if (source->kind == GLAYPAINT_PIC_SVG || source->kind == GLAYPAINT_PIC_ELEMENT) {
        GLAYPAINT_Rect part = {src.sx, src.sy, tw / kx, th / ky};
        r = glaypaint__picture_draw(s, s->map, pic, pw, ph,
            glaypaint__aff_compose(glaypaint__aff_translate(x - window.x, y - window.y), glaypaint__aff_scale(kx, ky)), clip, &part);
      }
      else {
        r = glaypaint__picture_draw(s, s->map, pic, pw * kx, ph * ky, glaypaint__aff_translate(x - window.x, y - window.y), clip, &window);
      }
      if (r != GLAYPAINT_OK) {
        return r;
      }
    }
  }
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__border_image_reach(GLAYPAINT_Painter * painter, const GMARK_CSS_Computed_Style * style, double zoom, double border, double * reach) {
  const char * missing = NULL;
  const GLAYPAINT_ImageProps * P = glaypaint__image_props(painter, &missing);
  GLAYPAINT_Tok * t = NULL;
  size_t n = 0;
  GLAYPAINT_Result r;
  *reach = 0;
  if (!P || glaypaint__is_keyword(gmark_css_computed_root(style, P->border_image_source), "none")) {
    return GLAYPAINT_OK;
  }
  r = glaypaint__toks_make(painter, gmark_css_computed_root(style, P->border_image_outset), &t, &n);
  for (size_t i = 0; i < n && r == GLAYPAINT_OK; i++) {
    double by = 0;
    if (is_number(t[i].v)) {
      by = number_of(t[i].v) * border;
    }
    else if (!glaypaint__read_length(t[i].v, zoom, 0, &by)) {
      by = 0; /* (drawing it is refused) */
    }
    *reach = by > *reach ? by : *reach;
  }
  glaypaint__toks_free(painter, t);
  return r;
}

GLAYPAINT_Result glaypaint__draw_border_image(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, bool * drawn) {
  const char * missing = NULL;
  const GLAYPAINT_ImageProps * P = glaypaint__image_props(s->painter, &missing);
  GLAYPAINT_BorderImageIds ids;
  *drawn = false;
  if (!P) {
    return GLAYPAINT_ERR_INVALID;
  }
  ids.source = P->border_image_source;
  ids.slice = P->border_image_slice;
  ids.width = P->border_image_width;
  ids.outset = P->border_image_outset;
  ids.repeat = P->border_image_repeat;
  ids.mask = false;
  return glaypaint__draw_border_image_of(s, g, &ids, drawn);
}

GLAYPAINT_Result glaypaint__draw_border_image_of(const GLAYPAINT_Surface * s, const GLAYPAINT_BoxGeometry * g, const GLAYPAINT_BorderImageIds * P,
    bool * drawn) {
  GLAYPAINT_Picture pic;
  GLAYPAINT_Tok * st = NULL, * wt = NULL, * ot = NULL, * rt = NULL;
  size_t sn = 0, wn = 0, on = 0, rn = 0, map[4];
  GLAYPAINT_Result r = GLAYPAINT_OK;
  GLAYPAINT_Rect area;
  double outset[4], width[4], slice[4], pw, ph;
  bool fill = false, auto_w[4] = {false, false, false, false};
  int mode_x = RM_STRETCH, mode_y = RM_STRETCH;
  const GMARK_CSS_Value * src;
  double zoom = g->zoom;
  *drawn = false;
  src = gmark_css_computed_root(g->style, P->source);
  if (!src || glaypaint__is_keyword(src, "none")) {
    return GLAYPAINT_OK;
  }
  if ((r = glaypaint__picture_resolve(s, g->style, zoom, src, &pic)) != GLAYPAINT_OK) {
    return r;
  }
  if (pic.kind == GLAYPAINT_PIC_NONE) {
    /* An image that is not valid is as `none`: the border is drawn. */
    return GLAYPAINT_OK;
  }
  *drawn = true;
  if ((r = glaypaint__toks_make(s->painter, gmark_css_computed_root(g->style, P->slice), &st, &sn)) != GLAYPAINT_OK ||
      (r = glaypaint__toks_make(s->painter, gmark_css_computed_root(g->style, P->width), &wt, &wn)) != GLAYPAINT_OK ||
      (r = glaypaint__toks_make(s->painter, gmark_css_computed_root(g->style, P->outset), &ot, &on)) != GLAYPAINT_OK ||
      (r = glaypaint__toks_make(s->painter, gmark_css_computed_root(g->style, P->repeat), &rt, &rn)) != GLAYPAINT_OK) {
    goto done;
  }
  /* The picture's concrete size: natural for a raster; the border image area for what has none (CSS Backgrounds 3, 6.1). */
  {
    double ox[4];
    bool ok = true;
    if (on == 0) {
      for (int k = 0; k < 4; k++) outset[k] = 0;
    }
    else if (!expand4(on, map)) {
      ok = false;
    }
    else {
      for (int k = 0; k < 4 && ok; k++) {
        const GMARK_CSS_Value * v = ot[map[k]].v;
        if (is_number(v)) {
          outset[k] = number_of(v) * g->bw[k];
        }
        else if (!glaypaint__read_length(v, zoom, 0, &outset[k])) {
          ok = false;
        }
      }
    }
    if (!ok) {
      r = glaypaint_report_refuse(s->report, "border-image-outset", "5.4.2");
      goto done;
    }
    for (int k = 0; k < 4; k++) {
      ox[k] = outset[k];
    }
    area.x = g->border.r.x - ox[3];
    area.y = g->border.r.y - ox[0];
    area.w = g->border.r.w + ox[1] + ox[3];
    area.h = g->border.r.h + ox[0] + ox[2];
  }
  if (!(area.w > 0 && area.h > 0)) {
    goto done;
  }
  pw = pic.has_w ? pic.w : area.w;
  ph = pic.has_h ? pic.h : area.h;
  /* An SVG image of a size of its own is sliced as an image of that size is; a generated image takes the area's. */
  const GLAYPAINT_Picture * const source = glaypaint__picture_source(&pic); /* a filter() is sliced as its image is */
  if (source->kind != GLAYPAINT_PIC_RASTER && source->kind != GLAYPAINT_PIC_SVG && source->kind != GLAYPAINT_PIC_ELEMENT) {
    pw = area.w;
    ph = area.h;
  }
  if (!(pw > 0 && ph > 0)) {
    goto done;
  }
  /* The slice, in fractions of the picture. A raster's numbers are image pixels; a picture with none, CSS px of its size. */
  {
    size_t nums[4], nn = 0;
    double tw = source->kind == GLAYPAINT_PIC_RASTER ? (double)(source->orientation >= 5 ? source->ih : source->iw) : pw / zoom;
    double th = source->kind == GLAYPAINT_PIC_RASTER ? (double)(source->orientation >= 5 ? source->iw : source->ih) : ph / zoom;
    for (size_t i = 0; i < sn; i++) {
      if (glaypaint__tok_is(&st[i], "fill")) {
        fill = true;
      }
      else if (nn < 4) {
        nums[nn++] = i;
      }
      else {
        nn = 5;
      }
    }
    if (sn == 0) {
      for (int k = 0; k < 4; k++) slice[k] = 1;
    }
    else if (nn > 4 || !expand4(nn, map)) {
      r = glaypaint_report_refuse(s->report, (P->mask ? "mask-border-slice" : "border-image-slice"), "5.4.2");
      goto done;
    }
    else {
      for (int k = 0; k < 4; k++) {
        const GMARK_CSS_Value * v = st[nums[map[k]]].v;
        double basis = (k % 2 == 0) ? th : tw, f;
        if (v->kind == GMARK_CSS_VAL_PERCENTAGE) {
          f = v->number / 100.0;
        }
        else if (is_number(v)) {
          f = number_of(v) / basis;
        }
        else {
          r = glaypaint_report_refuse(s->report, (P->mask ? "mask-border-slice" : "border-image-slice"), "5.4.2");
          goto done;
        }
        slice[k] = f < 0 ? 0 : f > 1 ? 1 : f;
      }
    }
  }
  /* Slice sizes in the concrete picture: top, right, bottom, left. */
  {
    double sl_px[4] = {slice[0] * ph, slice[1] * pw, slice[2] * ph, slice[3] * pw};
    double bl, br, bt, bb, f = 1;
    if (wn == 0) {
      for (int k = 0; k < 4; k++) width[k] = g->bw[k];
    }
    else if (!expand4(wn, map)) {
      r = glaypaint_report_refuse(s->report, (P->mask ? "mask-border-width" : "border-image-width"), "5.4.2");
      goto done;
    }
    else {
      for (int k = 0; k < 4; k++) {
        const GMARK_CSS_Value * v = wt[map[k]].v;
        double basis = (k % 2 == 0) ? area.h : area.w;
        if (glaypaint__tok_is(&wt[map[k]], "auto")) {
          auto_w[k] = true;
          width[k] = sl_px[k];
        }
        else if (is_number(v)) {
          width[k] = number_of(v) * g->bw[k];
        }
        else if (!glaypaint__read_length(v, zoom, basis, &width[k])) {
          r = glaypaint_report_refuse(s->report, (P->mask ? "mask-border-width" : "border-image-width"), "5.4.2");
          goto done;
        }
      }
    }
    /* Sides that would overlap are all made smaller by the same factor. */
    bt = width[0];
    br = width[1];
    bb = width[2];
    bl = width[3];
    if (bl + br > area.w && bl + br > 0) f = area.w / (bl + br);
    if (bt + bb > area.h && bt + bb > 0 && area.h / (bt + bb) < f) f = area.h / (bt + bb);
    if (f < 1) {
      bt *= f;
      br *= f;
      bb *= f;
      bl *= f;
    }
    /* The pieces are put on device pixels, as the boxes are. */
    bt = glaypaint__snap(bt);
    br = glaypaint__snap(br);
    bb = glaypaint__snap(bb);
    bl = glaypaint__snap(bl);
    if (rn >= 1) {
      mode_x = read_mode(&rt[0]);
      mode_y = rn >= 2 ? read_mode(&rt[1]) : mode_x;
    }
    {
      /* The columns and rows of the picture and of the area. */
      double sx[3] = {0, sl_px[3], pw - sl_px[1]}, sw_[3] = {sl_px[3], pw - sl_px[3] - sl_px[1], sl_px[1]};
      double sy[3] = {0, sl_px[0], ph - sl_px[2]}, sh_[3] = {sl_px[0], ph - sl_px[0] - sl_px[2], sl_px[2]};
      double dx[3] = {area.x, area.x + bl, area.x + area.w - br}, dw[3] = {bl, area.w - bl - br, br};
      double dy[3] = {area.y, area.y + bt, area.y + area.h - bb}, dh[3] = {bt, area.h - bt - bb, bb};
      double sc_top = sh_[0] > 0 ? bt / sh_[0] : 0, sc_bottom = sh_[2] > 0 ? bb / sh_[2] : 0;
      double sc_left = sw_[0] > 0 ? bl / sw_[0] : 0, sc_right = sw_[2] > 0 ? br / sw_[2] : 0;
      (void)auto_w;
      if (sw_[1] < 0) sw_[1] = 0;
      if (sh_[1] < 0) sh_[1] = 0;
      for (int j = 0; j < 3; j++) {
        for (int i = 0; i < 3; i++) {
          Piece p;
          GLAYPAINT_Rect dest;
          double kx, ky;
          int mx = RM_STRETCH, my = RM_STRETCH;
          if (i == 1 && j == 1 && !fill) {
            /* The middle of a mask border image is not part of the image: it is opaque white, the content shows through it (CSS
               Masking 1, mask-border-slice). */
            if (P->mask && dw[1] > 0 && dh[1] > 0) {
              static const double white[4] = {1, 1, 1, 1};
              GLAYPAINT_Rect mid;
              mid.x = dx[1];
              mid.y = dy[1];
              mid.w = dw[1];
              mid.h = dh[1];
              if ((r = glaypaint__fill_rect(s, s->map, mid, white)) != GLAYPAINT_OK) {
                goto done;
              }
            }
            continue;
          }
          p.sx = sx[i];
          p.sy = sy[j];
          p.sw = sw_[i];
          p.sh = sh_[j];
          dest.x = dx[i];
          dest.y = dy[j];
          dest.w = dw[i];
          dest.h = dh[j];
          if (!(p.sw > 0 && p.sh > 0 && dest.w > 0 && dest.h > 0)) {
            continue;
          }
          /* Scale of the piece: a corner is stretched to its cell; an edge is scaled by the factor of the side it lies on; the
             middle by those of the top and the left. */
          kx = dest.w / p.sw;
          ky = dest.h / p.sh;
          if (j == 0 && i == 1) {
            ky = sc_top;
            kx = ky;
            mx = mode_x;
          }
          else if (j == 2 && i == 1) {
            ky = sc_bottom;
            kx = ky;
            mx = mode_x;
          }
          else if (i == 0 && j == 1) {
            kx = sc_left;
            ky = kx;
            my = mode_y;
          }
          else if (i == 2 && j == 1) {
            kx = sc_right;
            ky = kx;
            my = mode_y;
          }
          else if (i == 1 && j == 1) {
            kx = sc_top > 0 ? sc_top : sc_bottom > 0 ? sc_bottom : 1;
            ky = sc_left > 0 ? sc_left : sc_right > 0 ? sc_right : 1;
            mx = mode_x;
            my = mode_y;
          }
          if (mx == RM_STRETCH) {
            kx = dest.w / p.sw;
          }
          if (my == RM_STRETCH) {
            ky = dest.h / p.sh;
          }
          if ((r = draw_piece(s, &pic, pw, ph, p, dest, mx, my, kx, ky)) != GLAYPAINT_OK) {
            goto done;
          }
        }
      }
    }
  }
done:
  glaypaint__toks_free(s->painter, st);
  glaypaint__toks_free(s->painter, wt);
  glaypaint__toks_free(s->painter, ot);
  glaypaint__toks_free(s->painter, rt);
  glaypaint__picture_release(s, &pic);
  return r;
}
