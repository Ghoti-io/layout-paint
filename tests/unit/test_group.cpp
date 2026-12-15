/**
 * @file
 *
 * The arithmetic of groups: the operator a blend mode names (Compositing and Blending 1) and the weights of a cross-fade (CSS
 * Images 4, "Normalize mix percentages"). What a group does to a picture is checked by the pixel cases group-*, against both
 * pinned browsers and, for cross-fade(), against a page of plus-lighter groups.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include "../../src/group.h"

#include <cmath>
#include <vector>

namespace {

struct Weights {
  std::vector<double> w;
  double leftover;
};

Weights weigh(const std::vector<double> & given, const std::vector<bool> & has) {
  Weights out;
  bool h[16];
  out.w.assign(given.size(), 0);
  for (size_t i = 0; i < given.size(); i++) {
    h[i] = has[i];
  }
  glaypaint__crossfade_weights(given.data(), h, given.size(), out.w.data(), &out.leftover);
  return out;
}

}  // namespace

TEST(Group, EveryBlendModeNamesItsOperator) {
  GSHSCENE_Composite op;
  EXPECT_TRUE(glaypaint__blend_mode_from_name("normal", 6, &op));
  EXPECT_EQ(op, GSHSCENE_COMPOSITE_SRC_OVER);
  EXPECT_TRUE(glaypaint__blend_mode_from_name("multiply", 8, &op));
  EXPECT_EQ(op, GSHSCENE_COMPOSITE_MULTIPLY);
  EXPECT_TRUE(glaypaint__blend_mode_from_name("color-dodge", 11, &op));
  EXPECT_EQ(op, GSHSCENE_COMPOSITE_COLOR_DODGE);
  EXPECT_TRUE(glaypaint__blend_mode_from_name("luminosity", 10, &op));
  EXPECT_EQ(op, GSHSCENE_COMPOSITE_LUMINOSITY);
  EXPECT_TRUE(glaypaint__blend_mode_from_name("plus-lighter", 12, &op));
  EXPECT_EQ(op, GSHSCENE_COMPOSITE_PLUS);
}

TEST(Group, AKeywordIsReadWhateverItsCaseAndAWordThatIsNoneIsRefused) {
  GSHSCENE_Composite op;
  EXPECT_TRUE(glaypaint__blend_mode_from_name("SCREEN", 6, &op));
  EXPECT_EQ(op, GSHSCENE_COMPOSITE_SCREEN);
  EXPECT_FALSE(glaypaint__blend_mode_from_name("multipl", 7, &op));
  EXPECT_FALSE(glaypaint__blend_mode_from_name("multiplyx", 9, &op));
  EXPECT_FALSE(glaypaint__blend_mode_from_name("", 0, &op));
}

TEST(Group, OmittedPercentagesShareWhatTheOthersLeave) {
  Weights w = weigh({20, 0, 0}, {true, false, false});
  EXPECT_NEAR(w.w[0], 0.2, 1e-12);
  EXPECT_NEAR(w.w[1], 0.4, 1e-12);
  EXPECT_NEAR(w.w[2], 0.4, 1e-12);
  EXPECT_NEAR(w.leftover, 0, 1e-12);
  w = weigh({0, 0, 0}, {false, false, false});
  for (double x : w.w) {
    EXPECT_NEAR(x, 1.0 / 3, 1e-12);
  }
}

TEST(Group, ASumOverAHundredIsScaledAndOneUnderLeavesTheRestTransparent) {
  Weights w = weigh({60, 60}, {true, true});
  EXPECT_NEAR(w.w[0], 0.5, 1e-12);
  EXPECT_NEAR(w.w[1], 0.5, 1e-12);
  EXPECT_NEAR(w.leftover, 0, 1e-12);
  w = weigh({20, 30}, {true, true});
  EXPECT_NEAR(w.w[0], 0.2, 1e-12);
  EXPECT_NEAR(w.w[1], 0.3, 1e-12);
  EXPECT_NEAR(w.leftover, 0.5, 1e-12);
}

TEST(Group, OmittedPercentagesGetNothingWhenTheOthersTakeEverything) {
  Weights w = weigh({100, 0}, {true, false});
  EXPECT_NEAR(w.w[0], 1.0, 1e-12);
  EXPECT_NEAR(w.w[1], 0.0, 1e-12);
  w = weigh({70, 70, 0}, {true, true, false});
  EXPECT_NEAR(w.w[0], 0.5, 1e-12);
  EXPECT_NEAR(w.w[1], 0.5, 1e-12);
  EXPECT_NEAR(w.w[2], 0.0, 1e-12);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
