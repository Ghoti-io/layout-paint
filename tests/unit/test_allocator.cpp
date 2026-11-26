/**
 * @file
 *
 * The default allocator.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/layout-paint/layout-paint.h>

#include <ghoti.io/cutil/allocator.h>

TEST(Allocator, DefaultIsCutilsDefault) {
  ASSERT_NE(glaypaint_allocator_default(), nullptr);
  EXPECT_EQ(glaypaint_allocator_default(), gcu_allocator_default());
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
