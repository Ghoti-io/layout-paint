/**
 * @file
 *
 * The painter object: its options, its limits, and what its entry point refuses before it looks at a page. The page
 * path is run end to end by the pixel harness (tools/pixels/render.c), which has a real layout to give it.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/layout-paint/layout-paint.h>

extern "C" { // read as C elsewhere
#include "../../src/internal.h"
}

#include <cstring>
#include <map>
#include <string>

namespace {

/// The registry a painter reads computed values through: made once, as every test needs one.
struct Registry {
  GMARK_CSS_Registry * r = nullptr;
  Registry() { EXPECT_EQ(gmark_css_registry_new(nullptr, &r), GMARK_CSS_OK); }
  ~Registry() { gmark_css_registry_free(r); }
};

GLAYPAINT_Options options(const Registry & registry) {
  GLAYPAINT_Options o = glaypaint_options_default();
  o.registry = registry.r;
  return o;
}

} // namespace

// Layout's kinds of paint items: each is drawn, or refused by the slice that draws it.
TEST(Painter, EveryKindOfItemIsDrawnOrRefusedByItsSlice) {
  std::map<int, std::string> later;
  for (int k = GLAY_PAINT_CONTEXT_BEGIN; k <= GLAY_PAINT_LAST; k++) {
    const char * feature = nullptr, * owner = nullptr;
    if (glaypaint__later_item(static_cast<GLAY_PaintKind>(k), &feature, &owner)) {
      later[k] = std::string(feature) + " (" + owner + ")";
    }
  }
  const std::map<int, std::string> want = {
      {GLAY_PAINT_PAGE_MARKS, "marks (7.PT4)"},
      {GLAY_PAINT_PAGE_BACKGROUND, "the background of a page (7.PT4)"},
      {GLAY_PAINT_PAGE_BORDERS, "the borders of a page (7.PT4)"},
  };
  EXPECT_EQ(later, want);
  EXPECT_EQ(GLAY_PAINT_LAST, 19) << "a kind was added: draw it in the walk of the list, or refuse it by its slice";
}

TEST(Painter, DefaultOptionsNameTheirOwnSize) {
  GLAYPAINT_Options o = glaypaint_options_default();
  EXPECT_EQ(o.size, sizeof o);
  EXPECT_FALSE(o.strict);
  EXPECT_EQ(o.allocator, nullptr);
}

TEST(Painter, ResolvesItsLimitsAndKeepsThem) {
  Registry registry;
  GLAYPAINT_Options o = options(registry);
  o.limits.max_items = 99;
  GLAYPAINT_Painter * p = nullptr;
  GLAYPAINT_Error e{};
  ASSERT_EQ(glaypaint_painter_create(&o, &p, &e), GLAYPAINT_OK);
  const GLAYPAINT_Limits * l = glaypaint_painter_limits(p);
  ASSERT_NE(l, nullptr);
  EXPECT_EQ(l->max_items, 99u);
  EXPECT_EQ(l->max_depth, 1ull << 20);
  glaypaint_painter_destroy(p);
  glaypaint_painter_destroy(nullptr);
  EXPECT_EQ(glaypaint_painter_limits(nullptr), nullptr);
  EXPECT_EQ(glaypaint_painter_create(nullptr, &p, nullptr), GLAYPAINT_ERR_INVALID) << "the registry has no default";
}

TEST(Painter, ALimitAboveItsMaximumNamesTheField) {
  Registry registry;
  GLAYPAINT_Options o = options(registry);
  o.limits.max_planes = (1ull << 20) + 1;
  GLAYPAINT_Painter * p = nullptr;
  GLAYPAINT_Error e{};
  EXPECT_EQ(glaypaint_painter_create(&o, &p, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_EQ(p, nullptr);
  EXPECT_EQ(e.result, GLAYPAINT_ERR_INVALID);
  ASSERT_NE(e.field, nullptr);
  EXPECT_STREQ(e.field, "max_planes");
  EXPECT_STRNE(e.message, "");
}

TEST(Painter, ATargetSpaceIsOneOfTheThree) {
  Registry registry;
  for (int space = -1; space <= GLAYPAINT_TARGET_REC2020 + 1; space++) {
    GLAYPAINT_Options o = options(registry);
    o.target_space = space;
    GLAYPAINT_Painter * p = nullptr;
    GLAYPAINT_Error e{};
    const bool known = space >= GLAYPAINT_TARGET_SRGB && space <= GLAYPAINT_TARGET_REC2020;
    EXPECT_EQ(glaypaint_painter_create(&o, &p, &e), known ? GLAYPAINT_OK : GLAYPAINT_ERR_INVALID) << space;
    if (!known) {
      EXPECT_STREQ(e.field, "target_space");
    }
    glaypaint_painter_destroy(p);
  }
}

TEST(Painter, ABadCreateIsRefusedWithAReason) {
  GLAYPAINT_Error e{};
  EXPECT_EQ(glaypaint_painter_create(nullptr, nullptr, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_STREQ(e.field, "out");
  Registry registry;
  GLAYPAINT_Options o = options(registry);
  o.size = 3;
  GLAYPAINT_Painter * p = nullptr;
  EXPECT_EQ(glaypaint_painter_create(&o, &p, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_STREQ(e.field, "size");
  EXPECT_EQ(glaypaint_painter_create(&o, &p, nullptr), GLAYPAINT_ERR_INVALID) << "a NULL error is accepted";
}

TEST(Painter, PaintNamesTheFirstMissingArgument) {
  Registry registry;
  GLAYPAINT_Options o = options(registry);
  GLAYPAINT_Painter * p = nullptr;
  ASSERT_EQ(glaypaint_painter_create(&o, &p, nullptr), GLAYPAINT_OK);
  // The pointers are never read before the first argument that is missing is found.
  GLAY_Context * context = reinterpret_cast<GLAY_Context *>(std::uintptr_t{16});
  const GLAY_LayoutResult * result = reinterpret_cast<const GLAY_LayoutResult *>(std::uintptr_t{16});
  GLAY_Environment env{};
  GSHSCENE_Store * store = reinterpret_cast<GSHSCENE_Store *>(std::uintptr_t{16});
  GSHSCENE_List * list = nullptr;
  GLAYPAINT_Error e{};
  EXPECT_EQ(glaypaint_paint(nullptr, context, result, &env, store, &list, nullptr, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_STREQ(e.field, "painter");
  EXPECT_EQ(glaypaint_paint(p, nullptr, result, &env, store, &list, nullptr, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_STREQ(e.field, "context");
  EXPECT_EQ(glaypaint_paint(p, context, nullptr, &env, store, &list, nullptr, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_STREQ(e.field, "result");
  EXPECT_EQ(glaypaint_paint(p, context, result, nullptr, store, &list, nullptr, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_STREQ(e.field, "environment");
  EXPECT_EQ(glaypaint_paint(p, context, result, &env, nullptr, &list, nullptr, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_STREQ(e.field, "store");
  EXPECT_EQ(glaypaint_paint(p, context, result, &env, store, nullptr, nullptr, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_STREQ(e.field, "list");
  EXPECT_EQ(list, nullptr);
  glaypaint_painter_destroy(p);
}

TEST(Painter, TheNamedPagesAreChecked) {
  Registry registry;
  GLAYPAINT_Options o = options(registry);
  GLAYPAINT_Painter * p = nullptr;
  ASSERT_EQ(glaypaint_painter_create(&o, &p, nullptr), GLAYPAINT_OK);
  // The context is not read before the pages are found to be some.
  GLAY_Context * context = reinterpret_cast<GLAY_Context *>(std::uintptr_t{16});
  const GLAY_LayoutResult * none[1] = {nullptr};
  GLAYPAINT_Error e{};
  EXPECT_EQ(glaypaint_painter_set_pages(nullptr, context, none, 1, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_STREQ(e.field, "painter");
  EXPECT_EQ(glaypaint_painter_set_pages(p, nullptr, none, 1, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_STREQ(e.field, "context");
  EXPECT_EQ(glaypaint_painter_set_pages(p, context, nullptr, 1, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_STREQ(e.field, "pages");
  EXPECT_EQ(glaypaint_painter_set_pages(p, context, none, 1, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_STREQ(e.field, "pages");
  EXPECT_EQ(glaypaint_painter_set_pages(p, nullptr, nullptr, 0, nullptr), GLAYPAINT_OK) << "none any more";
  glaypaint_painter_destroy(p);
}

TEST(Painter, NeedsTheRegistryTheLayoutUsed) {
  GLAYPAINT_Options o = glaypaint_options_default();
  GLAYPAINT_Painter * p = nullptr;
  GLAYPAINT_Error e{};
  EXPECT_EQ(glaypaint_painter_create(&o, &p, &e), GLAYPAINT_ERR_INVALID);
  EXPECT_EQ(p, nullptr);
  ASSERT_NE(e.field, nullptr);
  EXPECT_STREQ(e.field, "registry");
}

TEST(Painter, EveryPropertyItDoesNotDrawYetIsKnownToTheRegistry) {
  // Creating the painter looks up each row of its table of refused properties and fails, naming it, when the registry has no
  // such property: a row that was misspelled would otherwise never refuse anything.
  Registry registry;
  GLAYPAINT_Options o = options(registry);
  GLAYPAINT_Painter * p = nullptr;
  GLAYPAINT_Error e{};
  ASSERT_EQ(glaypaint_painter_create(&o, &p, &e), GLAYPAINT_OK) << (e.field ? e.field : "") << ": " << e.message;
  glaypaint_painter_destroy(p);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
