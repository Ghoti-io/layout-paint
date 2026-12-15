/**
 * @file
 *
 * The stretches of a border that a partial border draws (CSS Borders 4, "border-limit" and "border-clip"): the
 * arithmetic of intersecting two lists of stretches, which is what a side limited by both properties is. The reading of
 * the properties is checked by the pixel cases border-limit-* and border-clip-*, each against a page that masks a full
 * border.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include "../../src/partial.h"

#include <vector>

namespace {

std::vector<double> meet(const std::vector<double> & a, const std::vector<double> & b) {
  std::vector<double> out(a.size() + b.size(), -1);
  size_t n = glaypaint__spans_intersect(a.data(), a.size() / 2, b.data(), b.size() / 2, out.data());
  out.resize(2 * n);
  return out;
}

}  // namespace

TEST(Partial, TwoListsMeetWhereBothDraw) {
  EXPECT_EQ(meet({0, 10, 30, 40}, {5, 35}), (std::vector<double>{5, 10, 30, 35}));
  EXPECT_EQ(meet({0, 10}, {10, 20}), (std::vector<double>{}));
  EXPECT_EQ(meet({0, 100}, {20, 30, 50, 60}), (std::vector<double>{20, 30, 50, 60}));
  EXPECT_EQ(meet({}, {0, 5}), (std::vector<double>{}));
}

TEST(Partial, AStretchThatStraddlesTwoOfTheOtherListIsCutIntoTwo) {
  EXPECT_EQ(meet({0, 100}, {10, 20, 30, 40, 50, 60}), (std::vector<double>{10, 20, 30, 40, 50, 60}));
  EXPECT_EQ(meet({10, 20, 30, 40, 50, 60}, {15, 55}), (std::vector<double>{15, 20, 30, 40, 50, 55}));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
