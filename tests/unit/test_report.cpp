/**
 * @file
 *
 * The report of a painting: refusals once each, diagnostics copied, and every failure path.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/layout-paint/layout-paint.h>

#include <cstdlib>
#include <string>

TEST(Report, StartsEmpty) {
  GLAYPAINT_Report * r = nullptr;
  ASSERT_EQ(glaypaint_report_create(nullptr, &r), GLAYPAINT_OK);
  EXPECT_EQ(glaypaint_report_refusal_count(r), 0u);
  EXPECT_EQ(glaypaint_report_diagnostic_count(r), 0u);
  EXPECT_EQ(glaypaint_report_refusal(r, 0), nullptr);
  EXPECT_EQ(glaypaint_report_diagnostic(r, 0), nullptr);
  glaypaint_report_destroy(r);
  glaypaint_report_destroy(nullptr);
  EXPECT_EQ(glaypaint_report_refusal_count(nullptr), 0u);
  EXPECT_EQ(glaypaint_report_diagnostic_count(nullptr), 0u);
  EXPECT_EQ(glaypaint_report_create(nullptr, nullptr), GLAYPAINT_ERR_INVALID);
}

TEST(Report, ARefusalIsRecordedOnceInTheOrderMetAndManyGrowTheArray) {
  GLAYPAINT_Report * r = nullptr;
  ASSERT_EQ(glaypaint_report_create(nullptr, &r), GLAYPAINT_OK);
  EXPECT_EQ(glaypaint_report_refuse(r, "filter", "5.9"), GLAYPAINT_OK);
  EXPECT_EQ(glaypaint_report_refuse(r, "mask-image", "5.10"), GLAYPAINT_OK);
  EXPECT_EQ(glaypaint_report_refuse(r, "filter", "5.9"), GLAYPAINT_OK);
  EXPECT_EQ(glaypaint_report_refuse(r, "filter", "5.10"), GLAYPAINT_OK) << "same property, another owner, is another row";
  ASSERT_EQ(glaypaint_report_refusal_count(r), 3u);
  EXPECT_STREQ(glaypaint_report_refusal(r, 0)->property, "filter");
  EXPECT_STREQ(glaypaint_report_refusal(r, 1)->property, "mask-image");
  EXPECT_STREQ(glaypaint_report_refusal(r, 2)->owner, "5.10");
  static const char * const names[] = {"a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l"};
  for (const char * n : names) {
    ASSERT_EQ(glaypaint_report_refuse(r, n, "9"), GLAYPAINT_OK);
  }
  EXPECT_EQ(glaypaint_report_refusal_count(r), 3u + 12u);
  EXPECT_STREQ(glaypaint_report_refusal(r, 14)->property, "l");
  EXPECT_EQ(glaypaint_report_refusal(r, 15), nullptr);
  glaypaint_report_destroy(r);
}

TEST(Report, ADiagnosticIsCopied) {
  GLAYPAINT_Report * r = nullptr;
  ASSERT_EQ(glaypaint_report_create(nullptr, &r), GLAYPAINT_OK);
  std::string text = "corner-top-left-shape: superellipse flattened";
  ASSERT_EQ(glaypaint_report_note(r, GLAYPAINT_DIAGNOSTIC_APPROXIMATION, 1.0 / 256, text.c_str()), GLAYPAINT_OK);
  text.assign(text.size(), 'x');
  ASSERT_EQ(glaypaint_report_diagnostic_count(r), 1u);
  const GLAYPAINT_Diagnostic * d = glaypaint_report_diagnostic(r, 0);
  EXPECT_EQ(d->kind, GLAYPAINT_DIAGNOSTIC_APPROXIMATION);
  EXPECT_EQ(d->bound, 1.0 / 256);
  EXPECT_STREQ(d->message, "corner-top-left-shape: superellipse flattened");
  for (int i = 0; i < 20; i++) {
    ASSERT_EQ(glaypaint_report_note(r, GLAYPAINT_DIAGNOSTIC_MISSING, 0, "no image"), GLAYPAINT_OK);
  }
  EXPECT_EQ(glaypaint_report_diagnostic_count(r), 21u);
  EXPECT_STREQ(glaypaint_report_diagnostic(r, 0)->message, "corner-top-left-shape: superellipse flattened");
  glaypaint_report_destroy(r);
}

TEST(Report, InvalidArgumentsAreRefusedAndRecordNothing) {
  GLAYPAINT_Report * r = nullptr;
  ASSERT_EQ(glaypaint_report_create(nullptr, &r), GLAYPAINT_OK);
  EXPECT_EQ(glaypaint_report_refuse(nullptr, "a", "b"), GLAYPAINT_ERR_INVALID);
  EXPECT_EQ(glaypaint_report_refuse(r, nullptr, "b"), GLAYPAINT_ERR_INVALID);
  EXPECT_EQ(glaypaint_report_refuse(r, "a", nullptr), GLAYPAINT_ERR_INVALID);
  EXPECT_EQ(glaypaint_report_note(nullptr, GLAYPAINT_DIAGNOSTIC_CLAMP, 0, "m"), GLAYPAINT_ERR_INVALID);
  EXPECT_EQ(glaypaint_report_note(r, GLAYPAINT_DIAGNOSTIC_CLAMP, 0, nullptr), GLAYPAINT_ERR_INVALID);
  EXPECT_EQ(glaypaint_report_note(r, GLAYPAINT_DIAGNOSTIC_KIND_COUNT, 0, "m"), GLAYPAINT_ERR_INVALID);
  EXPECT_EQ(glaypaint_report_note(r, (GLAYPAINT_DiagnosticKind)-1, 0, "m"), GLAYPAINT_ERR_INVALID);
  EXPECT_EQ(glaypaint_report_note(r, GLAYPAINT_DIAGNOSTIC_CLAMP, -1, "m"), GLAYPAINT_ERR_INVALID);
  EXPECT_EQ(glaypaint_report_note(r, GLAYPAINT_DIAGNOSTIC_CLAMP, std::strtod("nan", nullptr), "m"), GLAYPAINT_ERR_INVALID);
  EXPECT_EQ(glaypaint_report_note(r, GLAYPAINT_DIAGNOSTIC_CLAMP, std::strtod("inf", nullptr), "m"), GLAYPAINT_ERR_INVALID);
  EXPECT_EQ(glaypaint_report_refusal_count(r), 0u);
  EXPECT_EQ(glaypaint_report_diagnostic_count(r), 0u);
  glaypaint_report_destroy(r);
}

namespace {
// An allocator that fails its Nth request, so that each allocation of a report is made to fail once.
struct Failing {
  int budget;
};
void * f_malloc(void * ctx, size_t n) {
  Failing * f = static_cast<Failing *>(ctx);
  return f->budget-- > 0 ? std::malloc(n) : nullptr;
}
void * f_calloc(void * ctx, size_t a, size_t b) {
  Failing * f = static_cast<Failing *>(ctx);
  return f->budget-- > 0 ? std::calloc(a, b) : nullptr;
}
void * f_realloc(void * ctx, void * p, size_t n) {
  Failing * f = static_cast<Failing *>(ctx);
  return f->budget-- > 0 ? std::realloc(p, n) : nullptr;
}
void f_free(void *, void * p) {
  std::free(p);
}
} // namespace

TEST(Report, EveryAllocationFailingOnceIsOutOfMemoryAndLeavesTheReportUsable) {
  for (int budget = 0; budget < 6; budget++) {
    Failing f{budget};
    GLAYPAINT_Allocator a{&f, f_malloc, f_calloc, f_realloc, f_free};
    GLAYPAINT_Report * r = nullptr;
    GLAYPAINT_Result made = glaypaint_report_create(&a, &r);
    if (made != GLAYPAINT_OK) {
      EXPECT_EQ(made, GLAYPAINT_ERR_OOM);
      EXPECT_EQ(r, nullptr);
      continue;
    }
    GLAYPAINT_Result ref = glaypaint_report_refuse(r, "filter", "5.9");
    GLAYPAINT_Result note = glaypaint_report_note(r, GLAYPAINT_DIAGNOSTIC_CLAMP, 0, "clamped");
    EXPECT_TRUE(ref == GLAYPAINT_OK || ref == GLAYPAINT_ERR_OOM);
    EXPECT_TRUE(note == GLAYPAINT_OK || note == GLAYPAINT_ERR_OOM);
    EXPECT_EQ(glaypaint_report_refusal_count(r), ref == GLAYPAINT_OK ? 1u : 0u);
    EXPECT_EQ(glaypaint_report_diagnostic_count(r), note == GLAYPAINT_OK ? 1u : 0u);
    glaypaint_report_destroy(r);
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
