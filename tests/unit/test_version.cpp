/**
 * @file
 *
 * The version the library reports.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/layout-paint/layout-paint.h>

#include <string>

TEST(Version, LinkedLibraryMatchesTheHeaders) {
  EXPECT_STREQ(glaypaint_version_string(), GLAYPAINT_VERSION_STRING);
  EXPECT_EQ(glaypaint_version_number(), GLAYPAINT_VERSION_NUMBER);
}

TEST(Version, NumberPacksOneBytePerComponent) {
  EXPECT_EQ(GLAYPAINT_MAKE_VERSION(1, 2, 3), 0x010203u);
  EXPECT_EQ(glaypaint_version_number(),
      GLAYPAINT_MAKE_VERSION(GLAYPAINT_VERSION_MAJOR, GLAYPAINT_VERSION_MINOR,
          GLAYPAINT_VERSION_PATCH));
}

TEST(Version, StringBeginsWithTheNumericComponents) {
  const std::string numbers = std::to_string(GLAYPAINT_VERSION_MAJOR) + "." +
      std::to_string(GLAYPAINT_VERSION_MINOR) + "." +
      std::to_string(GLAYPAINT_VERSION_PATCH);
  EXPECT_EQ(std::string(glaypaint_version_string()).rfind(numbers, 0), 0u);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
