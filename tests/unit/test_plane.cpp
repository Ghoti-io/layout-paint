/**
 * @file
 *
 * The geometry of 3D rendering contexts (CSS Transforms 2, "3D Rendering Contexts"): the equation of a plane under a matrix, the cutting
 * of a convex polygon, and the order in which the planes of a context are drawn, with where they are cut. What the painter draws with it
 * is checked by the pixel cases transform-3d-* and transform-perspective-*, against both pinned browsers.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/layout-paint/allocator.h>

#include "../../src/plane.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

const double kPi = 3.14159265358979323846;

void identity(double m[16]) {
  std::memset(m, 0, 16 * sizeof(double));
  m[0] = m[5] = m[10] = m[15] = 1;
}

void rotate_y(double m[16], double deg) {
  double c = std::cos(deg * kPi / 180), s = std::sin(deg * kPi / 180);
  identity(m);
  m[0] = c;
  m[2] = -s;
  m[8] = s;
  m[10] = c;
}

void rotate_x(double m[16], double deg) {
  double c = std::cos(deg * kPi / 180), s = std::sin(deg * kPi / 180);
  identity(m);
  m[5] = c;
  m[6] = s;
  m[9] = -s;
  m[10] = c;
}

void translate_z(double m[16], double z) {
  identity(m);
  m[14] = z;
}

/** A perspective of distance d, as a matrix: w = 1 - z / d. */
void with_perspective(double m[16], double d) {
  double p[16], r[16];
  identity(p);
  p[11] = -1 / d;
  for (int c = 0; c < 4; c++) {
    for (int row = 0; row < 4; row++) {
      r[4 * c + row] = p[row] * m[4 * c] + p[4 + row] * m[4 * c + 1] + p[8 + row] * m[4 * c + 2] + p[12 + row] * m[4 * c + 3];
    }
  }
  std::memcpy(m, r, sizeof r);
}

GLAYPAINT_Poly square(double x0, double y0, double x1, double y1) {
  GLAYPAINT_Poly p;
  std::memset(&p, 0, sizeof p);
  p.n = 4;
  p.v[0][0] = x0; p.v[0][1] = y0;
  p.v[1][0] = x1; p.v[1][1] = y0;
  p.v[2][0] = x1; p.v[2][1] = y1;
  p.v[3][0] = x0; p.v[3][1] = y1;
  return p;
}

struct Sorted {
  std::vector<GLAYPAINT_Sorted> pieces;
  bool limited = false;
  GLAYPAINT_Result result = GLAYPAINT_OK;
};

Sorted sort(const std::vector<std::vector<double>> & m, const std::vector<GLAYPAINT_Poly> & polys, size_t max_pieces = 64) {
  Sorted s;
  std::vector<double> flat;
  for (const auto & one : m) {
    flat.insert(flat.end(), one.begin(), one.end());
  }
  GLAYPAINT_Sorted * out = nullptr;
  size_t n = 0;
  const GLAYPAINT_Allocator * a = glaypaint_allocator_default();
  s.result = glaypaint__planes_sort(a, m.size(), reinterpret_cast<const double (*)[16]>(flat.data()), polys.data(), max_pieces, &out, &n, &s.limited);
  for (size_t i = 0; i < n; i++) {
    s.pieces.push_back(out[i]);
  }
  a->free_fn(a->ctx, out);
  return s;
}

std::vector<double> vec(const double m[16]) {
  return std::vector<double>(m, m + 16);
}

double area_of(const Sorted & s, size_t plane) {
  double total = 0;
  for (const auto & p : s.pieces) {
    if (p.plane == plane) {
      total += glaypaint__poly_area(&p.poly);
    }
  }
  return total;
}

size_t count_of(const Sorted & s, size_t plane) {
  size_t k = 0;
  for (const auto & p : s.pieces) {
    k += p.plane == plane;
  }
  return k;
}

} // namespace

TEST(PolyClip, KeepsTheHalfPlaneAndItsArea) {
  GLAYPAINT_Poly p = square(0, 0, 10, 10);
  EXPECT_DOUBLE_EQ(glaypaint__poly_area(&p), 100);
  ASSERT_TRUE(glaypaint__poly_clip(&p, 1, 0, -4)); /* x >= 4 */
  EXPECT_DOUBLE_EQ(glaypaint__poly_area(&p), 60);
  ASSERT_TRUE(glaypaint__poly_clip(&p, 1, 1, -14)); /* x + y >= 14: a corner triangle of the 6 by 10 rest */
  EXPECT_NEAR(glaypaint__poly_area(&p), 6 * 6 / 2.0 + 0, 6 * 6 / 2.0);
  EXPECT_GT(p.n, 2u);
}

TEST(PolyClip, AllOutsideLeavesNothing) {
  GLAYPAINT_Poly p = square(0, 0, 10, 10);
  ASSERT_TRUE(glaypaint__poly_clip(&p, 1, 0, -20));
  EXPECT_EQ(p.n, 0u);
  EXPECT_DOUBLE_EQ(glaypaint__poly_area(&p), 0);
}

TEST(PlaneEquation, FacesTheViewerForAPlaneNotTurned) {
  double m[16], h[4];
  identity(m);
  ASSERT_TRUE(glaypaint__plane_equation(m, h));
  EXPECT_NEAR(h[0], 0, 1e-12);
  EXPECT_NEAR(h[1], 0, 1e-12);
  EXPECT_GT(h[2], 0);
  /* A point nearer the viewer is on the positive side. */
  EXPECT_GT(h[0] * 0 + h[1] * 0 + h[2] * 1 + h[3], 0 - 1e-12);
}

TEST(PlaneEquation, EdgeOnAndCrushedPlanesHaveNone) {
  double m[16], h[4];
  rotate_x(m, 90);
  EXPECT_FALSE(glaypaint__plane_equation(m, h));
  identity(m);
  m[0] = m[5] = 0;
  EXPECT_FALSE(glaypaint__plane_equation(m, h));
}

TEST(Homography, TakesRowsAndColumnsZeroOneAndThree) {
  double m[16], h[9];
  identity(m);
  m[12] = 5;
  m[13] = 7;
  glaypaint__homography(m, h);
  EXPECT_DOUBLE_EQ(h[0], 1);
  EXPECT_DOUBLE_EQ(h[2], 5);
  EXPECT_DOUBLE_EQ(h[5], 7);
  EXPECT_DOUBLE_EQ(h[8], 1);
  EXPECT_DOUBLE_EQ(glaypaint__homography_stretch(h, 3, 4), 1);
}

TEST(PlanesSort, ParallelPlanesAreDrawnFarthestFirstWhateverThePaintOrder) {
  double near_m[16], far_m[16];
  translate_z(near_m, 40);
  translate_z(far_m, -40);
  /* Paint order: the near one first. */
  Sorted s = sort({vec(near_m), vec(far_m)}, {square(0, 0, 100, 100), square(20, 20, 120, 120)});
  ASSERT_EQ(s.result, GLAYPAINT_OK);
  ASSERT_EQ(s.pieces.size(), 2u);
  EXPECT_EQ(s.pieces[0].plane, 1u);
  EXPECT_EQ(s.pieces[1].plane, 0u);
}

TEST(PlanesSort, PlanesInOneSurfaceKeepPaintOrder) {
  double a[16], b[16], c[16];
  identity(a);
  identity(b);
  identity(c);
  Sorted s = sort({vec(a), vec(b), vec(c)}, {square(0, 0, 50, 50), square(10, 10, 60, 60), square(20, 20, 70, 70)});
  ASSERT_EQ(s.pieces.size(), 3u);
  EXPECT_EQ(s.pieces[0].plane, 0u);
  EXPECT_EQ(s.pieces[1].plane, 1u);
  EXPECT_EQ(s.pieces[2].plane, 2u);
}

TEST(PlanesSort, PlanesThatCrossAreCutAlongTheLineWhereTheyMeet) {
  double a[16], b[16];
  rotate_y(a, 40);
  rotate_y(b, -40);
  with_perspective(a, 500);
  with_perspective(b, 500);
  Sorted s = sort({vec(a), vec(b)}, {square(-50, -50, 50, 50), square(-50, -50, 50, 50)});
  ASSERT_EQ(s.result, GLAYPAINT_OK);
  /* The first plane in paint order is the root: it is whole, and the other is cut by it into the part behind it and the part in front. */
  ASSERT_EQ(s.pieces.size(), 3u);
  EXPECT_EQ(count_of(s, 0), 1u);
  EXPECT_EQ(count_of(s, 1), 2u);
  /* The pieces of one plane together are the plane. */
  EXPECT_NEAR(area_of(s, 0), 10000, 1e-6);
  EXPECT_NEAR(area_of(s, 1), 10000, 1e-6);
  /* One part of the cut plane is drawn before the root and the other after it. */
  EXPECT_EQ(s.pieces[0].plane, 1u);
  EXPECT_EQ(s.pieces[1].plane, 0u);
  EXPECT_EQ(s.pieces[2].plane, 1u);
}

TEST(PlanesSort, TheSameCrossingInTheOtherPaintOrderCutsTheOtherPlane) {
  double a[16], b[16];
  rotate_y(a, 40);
  rotate_y(b, -40);
  Sorted one = sort({vec(a), vec(b)}, {square(-50, -50, 50, 50), square(-50, -50, 50, 50)});
  Sorted two = sort({vec(b), vec(a)}, {square(-50, -50, 50, 50), square(-50, -50, 50, 50)});
  ASSERT_EQ(one.pieces.size(), 3u);
  ASSERT_EQ(two.pieces.size(), 3u);
  EXPECT_EQ(count_of(one, 1), 2u);
  EXPECT_EQ(count_of(two, 1), 2u);
  EXPECT_EQ(count_of(two, 0), 1u);
}

TEST(PlanesSort, PlanesThatDoNotShareAnyOfTheScreenAreNotCut) {
  /* The second plane is turned almost edge on and passes through the surface of the first, but is 300 to the right of it. */
  double a[16], b[16];
  identity(a);
  rotate_y(b, 80);
  b[12] = 300;
  Sorted s = sort({vec(a), vec(b)}, {square(0, 0, 50, 50), square(-50, -50, 50, 50)});
  ASSERT_EQ(s.result, GLAYPAINT_OK);
  ASSERT_EQ(s.pieces.size(), 2u);
  EXPECT_EQ(count_of(s, 0), 1u);
  EXPECT_EQ(count_of(s, 1), 1u);
  /* The control: the first plane reaching under the second, the same planes are cut. */
  Sorted t = sort({vec(a), vec(b)}, {square(0, -50, 400, 50), square(-50, -50, 50, 50)});
  ASSERT_EQ(t.result, GLAYPAINT_OK);
  EXPECT_EQ(t.pieces.size(), 3u);
}

TEST(PlanesSort, ThePieceLimitDrawsWhatWouldBeCutWhole) {
  double a[16], b[16];
  rotate_y(a, 40);
  rotate_y(b, -40);
  Sorted s = sort({vec(a), vec(b)}, {square(-50, -50, 50, 50), square(-50, -50, 50, 50)}, 2);
  ASSERT_EQ(s.result, GLAYPAINT_OK);
  EXPECT_TRUE(s.limited);
  EXPECT_EQ(s.pieces.size(), 2u);
  /* The control: with room the same planes are cut and nothing is reported. */
  Sorted t = sort({vec(a), vec(b)}, {square(-50, -50, 50, 50), square(-50, -50, 50, 50)}, 64);
  EXPECT_FALSE(t.limited);
  EXPECT_EQ(t.pieces.size(), 3u);
}

TEST(PlanesSort, APlaneSeenEdgeOnDrawsNothing) {
  double a[16], b[16];
  identity(a);
  rotate_x(b, 90);
  Sorted s = sort({vec(a), vec(b)}, {square(0, 0, 50, 50), square(0, 0, 50, 50)});
  ASSERT_EQ(s.pieces.size(), 1u);
  EXPECT_EQ(s.pieces[0].plane, 0u);
}

TEST(PlanesSort, NoPlanesIsNothing) {
  Sorted s = sort({}, {});
  EXPECT_EQ(s.result, GLAYPAINT_OK);
  EXPECT_TRUE(s.pieces.empty());
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
