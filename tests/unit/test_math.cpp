/**
 * @file
 *
 * The shapes of a formula's bars and strokes (src/math.h), in every writing mode. Layout gives the items of a fraction and of a root;
 * the straight and round strokes of an enclosure have no element yet, so the items here are made by hand, and what each covers is
 * worked from its place in the fragment's flow.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/shape-geometry/flatten.h>
#include <ghoti.io/shape-geometry/hit.h>

#include "../../src/math.h"

namespace {

GLAY_Unit u(double px) { return glay_unit_from_raw((int64_t)(px * 64), nullptr); }

GMARK_CSS_Flow flow(GMARK_CSS_Writing_Mode mode, GMARK_CSS_Direction direction = GMARK_CSS_DIRECTION_LTR) {
  GMARK_CSS_Flow f{};
  f.writing_mode = mode;
  f.direction = direction;
  return f;
}

/* The shape of an item of a fragment 100 px wide and 60 high at (10, 20) on the page. */
struct Shape {
  GSHGEOM_Path * path = nullptr;
  GLAYPAINT_Result result;

  Shape(const GLAY_MathItem & item, const GMARK_CSS_Flow & f, double dpr = 1, double x = 10, double y = 20) {
    EXPECT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &path), GSHGEOM_OK);
    result = glaypaint__math_shape(&item, &f, u(100), u(60), x, y, dpr, path);
    EXPECT_EQ(result, GLAYPAINT_OK);
  }
  ~Shape() { gshgeom_path_destroy(path); }
  void covers(double x0, double y0, double x1, double y1) {
    GSHGEOM_Bounds b{};
    ASSERT_EQ(gshgeom_path_bounds(path, &b), GSHGEOM_OK);
    EXPECT_FALSE(b.empty);
    EXPECT_NEAR(b.min.x, x0, 1e-9);
    EXPECT_NEAR(b.min.y, y0, 1e-9);
    EXPECT_NEAR(b.max.x, x1, 1e-9);
    EXPECT_NEAR(b.max.y, y1, 1e-9);
  }
  bool at(double x, double y) {
    GSHGEOM_Flat_Path * flat = nullptr;
    GSHGEOM_Hit hit = GSHGEOM_HIT_OUTSIDE;
    GSHGEOM_Map same{};
    EXPECT_EQ(gshgeom_map_identity(2, &same), GSHGEOM_OK);
    EXPECT_EQ(gshgeom_path_flatten(path, &same, nullptr, nullptr, &flat), GSHGEOM_OK);
    EXPECT_EQ(gshgeom_flat_path_hit(flat, {(int32_t)(x * 64), (int32_t)(y * 64)}, GSHGEOM_FILL_EVEN_ODD, &hit), GSHGEOM_OK);
    gshgeom_flat_path_destroy(flat);
    return hit == GSHGEOM_HIT_INSIDE;
  }
};

GLAY_MathItem item(GLAY_MathItemKind kind, double inline_offset, double block_offset, double inline_size, double block_size) {
  GLAY_MathItem i{};
  i.kind = kind;
  i.rect.offset = {u(inline_offset), u(block_offset)};
  i.rect.size = {u(inline_size), u(block_size)};
  return i;
}

} // namespace

TEST(MathShape, ABarIsItsRectangleInTheFlowOnDevicePixels) {
  GLAY_MathItem bar = item(GLAY_MATH_ITEM_BAR, 5, 30, 40, 2);
  Shape(bar, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB)).covers(15, 50, 55, 52);
  Shape(bar, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, GMARK_CSS_DIRECTION_RTL)).covers(65, 50, 105, 52);
  Shape(bar, flow(GMARK_CSS_WRITING_MODE_VERTICAL_RL)).covers(78, 25, 80, 65);
  Shape(bar, flow(GMARK_CSS_WRITING_MODE_VERTICAL_LR)).covers(40, 25, 42, 65);
  Shape(bar, flow(GMARK_CSS_WRITING_MODE_SIDEWAYS_LR)).covers(40, 35, 42, 75);
  Shape(bar, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB), 2).covers(30, 100, 110, 104);
  /* Between pixels it is Chromium's: its ends at the nearest, its middle on an edge of a pixel, or in the middle of one where it
     covers an odd number, and never thinner than one. */
  bar = item(GLAY_MATH_ITEM_BAR, 5, 30, 40, 1.5);
  Shape(bar, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB), 1, 10.25, 20.25).covers(15, 50, 55, 52);
  Shape(bar, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB), 1, 10.5, 20.5).covers(16, 50, 56, 52);
  Shape(bar, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB), 1, 10, 20.75).covers(15, 52, 55, 53);
  Shape(bar, flow(GMARK_CSS_WRITING_MODE_VERTICAL_LR), 1, 10.75, 20).covers(42, 25, 43, 65);
  bar = item(GLAY_MATH_ITEM_BAR, 5, 30, 40, 0.25);
  Shape(bar, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB)).covers(15, 50, 55, 51);
  /* One of no width (the root of nothing) is nothing. */
  bar = item(GLAY_MATH_ITEM_BAR, 5, 30, 0, 2);
  EXPECT_EQ(gshgeom_path_element_count(Shape(bar, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB)).path), 0u);
}

TEST(MathShape, ALineIsAStrokeWithSquareEnds) {
  GLAY_MathItem line = item(GLAY_MATH_ITEM_LINE, 0, 0, 0, 0);
  line.thickness = u(4);
  line.from = {u(10), u(20)};
  line.to = {u(50), u(20)};
  Shape(line, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB)).covers(20, 38, 60, 42);
  Shape(line, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, GMARK_CSS_DIRECTION_RTL)).covers(60, 38, 100, 42);
  Shape(line, flow(GMARK_CSS_WRITING_MODE_VERTICAL_RL)).covers(88, 30, 92, 70);
  /* A diagonal of 3, 4, 5: half the thickness reaches 1.6 px along one axis and 1.2 along the other. */
  line.to = {u(40), u(60)};
  Shape diagonal(line, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB));
  diagonal.covers(18.4, 38.8, 51.6, 81.2);
  EXPECT_TRUE(diagonal.at(35, 60));
  EXPECT_FALSE(diagonal.at(30, 60));
  EXPECT_FALSE(diagonal.at(20, 80));
  line.to = line.from;
  EXPECT_EQ(gshgeom_path_element_count(Shape(line, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB)).path), 0u);
}

TEST(MathShape, ARoundStrokeRunsAlongTheInsideOfItsRectangle) {
  GLAY_MathItem round = item(GLAY_MATH_ITEM_ROUND, 0, 0, 100, 60);
  round.thickness = u(4);
  round.radius = {u(50), u(30)};
  Shape ellipse(round, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB));
  ellipse.covers(10, 20, 110, 80);
  EXPECT_TRUE(ellipse.at(12, 50));
  EXPECT_TRUE(ellipse.at(60, 78));
  EXPECT_FALSE(ellipse.at(60, 50));
  EXPECT_FALSE(ellipse.at(15, 50));
  EXPECT_FALSE(ellipse.at(12, 22));
  /* The radii are of the flow's axes: in a column the inline one is down the page. */
  round = item(GLAY_MATH_ITEM_ROUND, 0, 0, 60, 100);
  round.thickness = u(4);
  round.radius = {u(5), u(40)};
  Shape column(round, flow(GMARK_CSS_WRITING_MODE_VERTICAL_RL));
  column.covers(10, 20, 110, 80);
  EXPECT_TRUE(column.at(12, 30));
  EXPECT_FALSE(column.at(12, 21));
  EXPECT_TRUE(column.at(40, 21.5));
  /* A stroke as thick as half the box leaves no hole. */
  round.thickness = u(30);
  EXPECT_TRUE(Shape(round, flow(GMARK_CSS_WRITING_MODE_VERTICAL_RL)).at(60, 50));
}

TEST(MathShape, AnItemOfGlyphsHasNoShape) {
  GLAY_MathItem sign = item(GLAY_MATH_ITEM_GLYPHS, 0, 0, 1, 1);
  GSHGEOM_Path * path = nullptr;
  GMARK_CSS_Flow f = flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB);
  ASSERT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &path), GSHGEOM_OK);
  EXPECT_EQ(glaypaint__math_shape(&sign, &f, u(1), u(1), 0, 0, 1, path), GLAYPAINT_ERR_INTERNAL);
  gshgeom_path_destroy(path);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
