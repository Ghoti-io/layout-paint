/**
 * @file
 *
 * The limits table: a default and a hard maximum for every field, and what resolving does with them.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/layout-paint/layout-paint.h>

#include <cstdint>
#include <cstring>
#include <set>
#include <string>

TEST(Limits, EveryFieldOfTheStructHasARow) {
  EXPECT_EQ(glaypaint_limits_field_count() * sizeof(uint64_t), sizeof(GLAYPAINT_Limits));
}

TEST(Limits, EveryRowHasANameADefaultAndAMaximumAboveIt) {
  std::set<std::string> names;
  for (unsigned i = 0; i < glaypaint_limits_field_count(); i++) {
    const char * name = nullptr;
    uint64_t d = 0, h = 0;
    ASSERT_TRUE(glaypaint_limits_field_info(i, &name, &d, &h)) << i;
    ASSERT_NE(name, nullptr) << i;
    EXPECT_TRUE(names.insert(name).second) << name << " repeats";
    EXPECT_GT(d, 0u) << name;
    EXPECT_GE(h, d) << name;
  }
  EXPECT_FALSE(glaypaint_limits_field_info(glaypaint_limits_field_count(), nullptr, nullptr, nullptr));
}

TEST(Limits, ZeroFieldsBecomeTheirDefaultsAndTheOthersAreKept) {
  GLAYPAINT_Limits in{}, out{};
  in.max_planes = 7;
  ASSERT_EQ(glaypaint_limits_resolve(&in, &out, nullptr), GLAYPAINT_OK);
  EXPECT_EQ(out.max_planes, 7u);
  const uint64_t * fields = reinterpret_cast<const uint64_t *>(&out);
  for (unsigned i = 0; i < glaypaint_limits_field_count(); i++) {
    uint64_t d = 0;
    ASSERT_TRUE(glaypaint_limits_field_info(i, nullptr, &d, nullptr));
    if (&fields[i] != &out.max_planes) {
      EXPECT_EQ(fields[i], d) << i;
    }
  }
  GLAYPAINT_Limits none{};
  ASSERT_EQ(glaypaint_limits_resolve(nullptr, &none, nullptr), GLAYPAINT_OK);
  EXPECT_EQ(none.max_depth, 1ull << 20);
}

TEST(Limits, TheMaximumIsAcceptedAndOneAboveItIsRefusedByName) {
  for (unsigned i = 0; i < glaypaint_limits_field_count(); i++) {
    const char * name = nullptr;
    uint64_t h = 0;
    ASSERT_TRUE(glaypaint_limits_field_info(i, &name, nullptr, &h));
    GLAYPAINT_Limits in{}, out{};
    reinterpret_cast<uint64_t *>(&in)[i] = h;
    const char * field = "unset";
    EXPECT_EQ(glaypaint_limits_resolve(&in, &out, &field), GLAYPAINT_OK) << name;
    EXPECT_EQ(field, nullptr) << name;
    reinterpret_cast<uint64_t *>(&in)[i] = h + 1;
    GLAYPAINT_Limits before = out;
    EXPECT_EQ(glaypaint_limits_resolve(&in, &out, &field), GLAYPAINT_ERR_INVALID) << name;
    ASSERT_NE(field, nullptr) << name;
    EXPECT_STREQ(field, name);
    EXPECT_EQ(std::memcmp(&before, &out, sizeof out), 0) << name << ": out must be untouched on failure";
  }
}

TEST(Limits, NoOutputIsInvalid) {
  EXPECT_EQ(glaypaint_limits_resolve(nullptr, nullptr, nullptr), GLAYPAINT_ERR_INVALID);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
