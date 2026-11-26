/**
 * @file
 *
 * Result strings.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/layout-paint/layout-paint.h>

#include <set>
#include <string>

TEST(ResultString, EveryResultHasItsOwnDescription) {
  std::set<std::string> seen;
  const std::string unknown = glaypaint_result_string(GLAYPAINT_RESULT_COUNT);
  for (int i = GLAYPAINT_OK; i < GLAYPAINT_RESULT_COUNT; i++) {
    const char * text = glaypaint_result_string((GLAYPAINT_Result)i);
    ASSERT_NE(text, nullptr) << i;
    EXPECT_STRNE(text, "") << i;
    EXPECT_NE(text, unknown) << i;
    EXPECT_TRUE(seen.insert(text).second) << i << " repeats " << text;
  }
}

TEST(ResultString, ValuesOutsideTheEnumAreDescribedAsUnknown) {
  EXPECT_STREQ(
      glaypaint_result_string(GLAYPAINT_RESULT_COUNT), "Unknown error");
  EXPECT_STREQ(
      glaypaint_result_string((GLAYPAINT_Result)(GLAYPAINT_RESULT_COUNT + 1)),
      "Unknown error");
}

TEST(ResultString, SuccessIsZero) {
  EXPECT_EQ(GLAYPAINT_OK, 0);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
