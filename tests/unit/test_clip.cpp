/**
 * @file
 *
 * The corner of an overflow clip edge that lies outside the border edge: the radius of CSS Backgrounds 3, 5.5 grown by an
 * outset the way an outer box shadow's spread grows it. The figures are the text's formula worked by hand.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include "../../src/clipmath.h"

TEST(Clip, ARadiusLargerThanTheOutsetGrowsByIt) {
  EXPECT_DOUBLE_EQ(glaypaint__adjusted_radius(0.2, 10, 4), 14);
}

TEST(Clip, AnInsideEdgeShrinksTheRadiusAndStopsAtZero) {
  EXPECT_DOUBLE_EQ(glaypaint__adjusted_radius(0.2, 10, -4), 6);
  EXPECT_DOUBLE_EQ(glaypaint__adjusted_radius(0.2, 3, -4), 0);
  EXPECT_DOUBLE_EQ(glaypaint__adjusted_radius(0.2, 4, -4), 0);
}

TEST(Clip, ASmallRadiusUnderALargeOutsetGrowsLess) {
  /* ratio 0.2, so (1 - ratio)^3 = 0.512; coverage^3 = 0.008: the radius gains 10 * (1 - 0.512 * 0.992) = 4.92096. */
  EXPECT_NEAR(glaypaint__adjusted_radius(0.2, 2, 10), 2 + 4.92096, 1e-9);
  /* The smaller the radius, the nearer it stays to a sharp corner: a radius of 0.5 gains 10 * (1 - 0.857375 * 0.992). */
  EXPECT_LT(glaypaint__adjusted_radius(0.2, 0.5, 10), glaypaint__adjusted_radius(0.2, 2, 10));
}

TEST(Clip, ARadiusThatCoversTheWholeSideDoesNotUseTheEase) {
  EXPECT_DOUBLE_EQ(glaypaint__adjusted_radius(1.5, 2, 10), 12);
}

TEST(Clip, AnOutsetOfZeroLeavesTheRadius) {
  EXPECT_DOUBLE_EQ(glaypaint__adjusted_radius(0.2, 7, 0), 7);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
