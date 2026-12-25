/**
 * @file
 *
 * The corners of a box with shaped corners (CSS Borders 4, "corner-shape"): the points of one corner at the box itself and at
 * the inner edge of a border, and the factor that keeps two opposite concave corners apart. The pictures are the pixel
 * cases corner-shape-*, each against Chromium's.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include "../../src/contour.h"

#include <cmath>
#include <vector>

namespace {

std::vector<std::pair<double, double>> corner(double k, double sr, double er, double wx, double wy) {
  double pts[2 * GLAYPAINT_CONTOUR_MAX + 12][2];
  size_t n = glaypaint__corner_points(k, sr, er, wx, wy, 2 * std::fmin(sr, er) / 100, pts); /* a box 100 by 100 */
  std::vector<std::pair<double, double>> out;
  for (size_t i = 0; i < n; i++) {
    out.push_back({pts[i][0], pts[i][1]});
  }
  return out;
}

}  // namespace

TEST(Contour, ABevelIsTheLineBetweenTheTwoEdgePoints) {
  auto p = corner(0, 30, 20, 0, 0);
  ASSERT_EQ(p.size(), 2u);
  EXPECT_NEAR(p[0].first, 30, 1e-9);
  EXPECT_NEAR(p[0].second, 0, 1e-9);
  EXPECT_NEAR(p[1].first, 0, 1e-9);
  EXPECT_NEAR(p[1].second, 20, 1e-9);
}

TEST(Contour, TheInnerEdgeOfABevelIsMovedAlongTheNormalByTheBorderWidth) {
  /* Equal radii: the line x + y = r moves to x + y = r + w sqrt(2), so it meets the inner edges at (r + w (sqrt(2) - 1), w). */
  auto p = corner(0, 40, 40, 10, 10);
  ASSERT_EQ(p.size(), 2u);
  EXPECT_NEAR(p[0].first, 40 + 10 * (std::sqrt(2.0) - 1), 1e-6);
  EXPECT_NEAR(p[0].second, 10, 1e-9);
  EXPECT_NEAR(p[1].first, 10, 1e-9);
  EXPECT_NEAR(p[1].second, 40 + 10 * (std::sqrt(2.0) - 1), 1e-6);
}

TEST(Contour, ARoundCornerKeepsItsCenterAndLosesTheBorderFromItsRadius) {
  auto p = corner(1, 30, 30, 8, 8);
  ASSERT_GT(p.size(), 8u);
  EXPECT_NEAR(p.front().first, 30, 1e-9);
  EXPECT_NEAR(p.front().second, 8, 1e-9);
  EXPECT_NEAR(p.back().first, 8, 1e-9);
  EXPECT_NEAR(p.back().second, 30, 1e-9);
  for (auto & q : p) {
    EXPECT_NEAR(std::hypot(q.first - 30, q.second - 30), 22, 1e-3);
  }
}

TEST(Contour, ANotchIsCutOutOfTheCornerAndItsInnerEdgeGrowsByTheBorder) {
  auto p = corner(-1e308, 30, 20, 0, 0);
  ASSERT_EQ(p.size(), 3u);
  EXPECT_NEAR(p[1].first, 30, 1e-9);
  EXPECT_NEAR(p[1].second, 20, 1e-9);
  p = corner(-1e308, 30, 20, 6, 6);
  ASSERT_EQ(p.size(), 3u);
  EXPECT_NEAR(p[0].first, 36, 1e-9);
  EXPECT_NEAR(p[0].second, 6, 1e-9);
  EXPECT_NEAR(p[1].first, 36, 1e-9);
  EXPECT_NEAR(p[1].second, 26, 1e-9);
}

TEST(Contour, ABevelGrownOutwardRunsOnAlongItsChordToTheNewEdges) {
  /* The outset of the wpt test corner-shape-box-shadow-spread-bevel: radii 8 by 30, grown by 15. The chord moves 15 along its
     normal and is carried on to the new edges at x = -15 and y = -15: the reference's points (123.524, 25) and (135, 68.034),
     mirrored into the top-left corner of the box at (40, 40). */
  auto p = corner(0, 8, 30, -15, -15);
  ASSERT_GE(p.size(), 2u);
  EXPECT_NEAR(p.front().first, 120 - 123.524, 0.001);
  EXPECT_NEAR(p.front().second, -15, 1e-9);
  EXPECT_NEAR(p.back().first, -15, 1e-9);
  EXPECT_NEAR(p.back().second, 68.034 - 40, 0.001);
}

TEST(Contour, ASquareCornerOrNoRadiusIsTheCornerOfTheBox) {
  EXPECT_EQ(corner(1e308, 30, 30, 4, 5).size(), 1u);
  auto p = corner(1, 0, 30, 4, 5);
  ASSERT_EQ(p.size(), 1u);
  EXPECT_NEAR(p[0].first, 4, 1e-9);
  EXPECT_NEAR(p[0].second, 5, 1e-9);
}

TEST(Contour, OppositeConcaveCornersAreScaledUntilTheirHullsTouch) {
  GSHGEOM_Corner c[4] = {{128, 80}, {0, 0}, {128, 80}, {0, 0}};
  const double scoop[4] = {-1, 1, -1, 1}, round[4] = {1, 1, 1, 1};
  /* Two scoops: the hulls meet where each reaches 1 / (2 (1 - 0.2929)) of the width, 0.7071; 0.8 of the width is scaled to it. */
  EXPECT_NEAR(glaypaint__opposite_scale(160, 100, c, scoop), 0.7071067811865476 / 0.8, 1e-6);
  EXPECT_EQ(glaypaint__opposite_scale(160, 100, c, round), 1.0);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
