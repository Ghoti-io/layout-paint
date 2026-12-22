/**
 * @file
 *
 * How dots and dashes are laid out along a side: the figures are those measured on the recorded cases of
 * tools/pixels/cases (PROBES.md section 10).
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <string>

extern "C" {
#include "../../src/dash.h"
}

TEST(Dash, DashedSideOfAThickBorderFitsWholeDashes) {
  /* 10 px dashed along 120: a dash of 20 under a gap of 10; four dashes fit, under gaps of 13.33. */
  GLAYPAINT_DashPlan plan = glaypaint__dash_plan(false, 10, 120, false);
  EXPECT_FALSE(plan.solid);
  EXPECT_FALSE(plan.square);
  EXPECT_DOUBLE_EQ(plan.dash, 20);
  EXPECT_NEAR(plan.gap, 40.0 / 3, 1e-9);
  /* ... and along 80, three dashes under gaps of 10. */
  plan = glaypaint__dash_plan(false, 10, 80, false);
  EXPECT_NEAR(plan.gap, 10, 1e-9);
}

TEST(Dash, DashesUnderThreePixelsAreLongerAndFartherApart) {
  GLAYPAINT_DashPlan plan = glaypaint__dash_plan(false, 2, 100, false);
  EXPECT_DOUBLE_EQ(plan.dash, 6);
  EXPECT_GT(plan.gap, 3.0);
  EXPECT_LT(plan.gap, 5.0);
}

TEST(Dash, DotsAreSpacedByCenters) {
  /* 10 px dots, centers 110 apart end to end: six intervals of 18.33, not five of 22. */
  GLAYPAINT_DashPlan plan = glaypaint__dash_plan(true, 10, 110, false);
  EXPECT_DOUBLE_EQ(plan.dash, 0);
  EXPECT_NEAR(plan.gap, 110.0 / 6 - 0.01, 1e-9); /* a hundredth short, as the reference has it */
  /* 70 gives four intervals of 17.5. */
  plan = glaypaint__dash_plan(true, 10, 70, false);
  EXPECT_NEAR(plan.gap, 17.49, 1e-9);
}

TEST(Dash, ClosedLineHasAsManyGapsAsDashes) {
  /* The centerline of a 100 by 60 box with a radius of 30 and a 6 px border is 297.65 long: 17 dashes of 12. */
  GLAYPAINT_DashPlan plan = glaypaint__dash_plan(false, 6, 297.65, true);
  EXPECT_DOUBLE_EQ(plan.dash, 12);
  EXPECT_NEAR(plan.gap, (297.65 - 17 * 12) / 17, 1e-9);
}

TEST(Dash, ACornerIsMeasuredAlongChords) {
  /* The line of an 8 px border under a radius of 16 has corners of 12, measured 0.12 px short of the curve's 18.85. */
  EXPECT_NEAR(glaypaint__dash_corner_length(12, 12, 1.0 / 1024), 18.8496, 0.01);
  EXPECT_NEAR(glaypaint__dash_corner_length(12, 12, 0.5), 18.7281, 0.001);
  EXPECT_NEAR(glaypaint__dash_corner_length(20, 12, 0.5), glaypaint__dash_corner_length(12, 20, 0.5), 1e-9);
}

TEST(Dash, ThinDotsKeepTheirDistanceAlongAClosedLine) {
  GLAYPAINT_DashPlan plan = glaypaint__dash_plan(true, 3, 331, true);
  EXPECT_TRUE(plan.square);
  EXPECT_DOUBLE_EQ(plan.dash, 3);
  EXPECT_DOUBLE_EQ(plan.gap, 3);
  EXPECT_TRUE(glaypaint__dash_plan(true, 3, 6, true).solid);
}

/* The dots of a line, one character for each pixel of it. */
static std::string squares(double width, double length) {
  std::string line((size_t)length, '.');
  double at, size;
  for (size_t k = 0; glaypaint__dash_square_dot(width, length, k, &at, &size); k++) {
    for (double x = at; x < at + size; x++) {
      line.at((size_t)x) = '#';
    }
  }
  return line;
}

TEST(Dash, SquareDotsAreOnWholePixels) {
  EXPECT_EQ(squares(1, 9), "#.#.#.#.#");
  EXPECT_EQ(squares(1, 10), "##.#.#.#.#");
  EXPECT_EQ(squares(2, 13), "##.##..##..##"); /* one short: the first gap */
  EXPECT_EQ(squares(2, 14), "##..##..##..##");
  EXPECT_EQ(squares(2, 15), "##...##..##..##"); /* one over: the first gap */
  EXPECT_EQ(squares(2, 16), "##.##..##..##.##"); /* two short: the first and the last */
  EXPECT_EQ(squares(3, 20), "###..###...###...###");
  EXPECT_EQ(squares(3, 23), "###....###...###....###");
  EXPECT_EQ(squares(3, 24), "####...###...###....####"); /* half a period: the ends are longer too */
  EXPECT_EQ(squares(3, 25), "###..###...###...###..###");
  EXPECT_EQ(squares(3, 8), "###..###");
  EXPECT_EQ(squares(3, 12), "####....####");
  EXPECT_TRUE(glaypaint__dash_plan(true, 3, 7, false).solid);
}

TEST(Dash, ThinDotsAreSquaresOverTheWholeLine) {
  EXPECT_TRUE(glaypaint__dash_square(true, 1));
  EXPECT_TRUE(glaypaint__dash_square(true, 3));
  EXPECT_FALSE(glaypaint__dash_square(true, 3.5));
  EXPECT_FALSE(glaypaint__dash_square(false, 1));
  /* 1 px along 62: thirty-two dots under gaps of 0.9677, which is nearer 1 than the 1.0333 of thirty-one. */
  GLAYPAINT_DashPlan plan = glaypaint__dash_plan(true, 1, 62, false);
  EXPECT_TRUE(plan.square);
  EXPECT_DOUBLE_EQ(plan.dash, 1);
  EXPECT_NEAR(plan.gap, (62.0 - 32) / 31, 1e-9);
}

TEST(Dash, ALineOfTwoDashesOrLessIsSolid) {
  EXPECT_TRUE(glaypaint__dash_plan(false, 10, 40, false).solid);
  EXPECT_FALSE(glaypaint__dash_plan(false, 10, 41, false).solid);
  EXPECT_TRUE(glaypaint__dash_plan(true, 10, 20, true).solid);
}

TEST(Dash, AShortLineHasTwoShorterDashes) {
  /* Room for two dashes of 6 but not for the gap of 3 between them: 13 of 15 of each. */
  GLAYPAINT_DashPlan plan = glaypaint__dash_plan(false, 3, 13, false);
  EXPECT_FALSE(plan.solid);
  EXPECT_NEAR(plan.dash, 5.2, 1e-9);
  EXPECT_NEAR(plan.gap, 2.6, 1e-9);
  plan = glaypaint__dash_plan(false, 3, 15, false);
  EXPECT_NEAR(plan.dash, 6, 1e-9);
  EXPECT_NEAR(plan.gap, 3, 1e-9);
}

TEST(Dash, AShortLineHasOneDotOrTwo) {
  /* The length is from the center of the first dot to that of the last. */
  EXPECT_GT(glaypaint__dash_plan(true, 10, 9, false).gap, 9);
  EXPECT_FALSE(glaypaint__dash_plan(true, 10, 9, false).solid);
  EXPECT_TRUE(glaypaint__dash_plan(true, 10, 10, false).solid);
  EXPECT_FALSE(glaypaint__dash_plan(true, 10, 11, false).solid);
  EXPECT_NEAR(glaypaint__dash_plan(true, 10, 11, false).gap, 10.99, 1e-9);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
