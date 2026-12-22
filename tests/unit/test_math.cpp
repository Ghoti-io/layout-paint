/**
 * @file
 *
 * The shapes of a formula's bars and strokes (src/math.h), in every writing mode. Layout gives the items of a fraction and of a root;
 * an enclosure has straight and round strokes too. The items here are made by hand, and what each covers is
 * worked from its place in the fragment's flow.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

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
    const GLAY_FragmentMath math{&item, 1};
    result = glaypaint__math_shape(&math, 0, &f, u(100), u(60), x, y, dpr, path);
    EXPECT_EQ(result, GLAYPAINT_OK);
  }
  /* One of several items of the fragment. */
  Shape(const std::vector<GLAY_MathItem> & items, size_t index, const GMARK_CSS_Flow & f, double dpr, double x, double y) {
    const GLAY_FragmentMath math{items.data(), items.size()};
    EXPECT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &path), GSHGEOM_OK);
    result = glaypaint__math_shape(&math, index, &f, u(100), u(60), x, y, dpr, path);
    EXPECT_EQ(result, GLAYPAINT_OK);
  }
  Shape(const Shape &) = delete;
  Shape & operator=(const Shape &) = delete;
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

/* A bar across the line is thin along it: it is a line there, and never gone. */
TEST(MathShape, AnUprightBarIsThinAlongTheLine) {
  GLAY_MathItem bar = item(GLAY_MATH_ITEM_BAR, 30, 5, 0.25, 40);
  bar.upright = true;
  for (double x = 10; x < 11; x += 0.125) {
    GSHGEOM_Bounds b{};
    Shape shape(bar, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB), 1, x);
    ASSERT_EQ(gshgeom_path_bounds(shape.path, &b), GSHGEOM_OK);
    EXPECT_EQ(b.max.x - b.min.x, 1) << x;
  }
  bar = item(GLAY_MATH_ITEM_BAR, 30, 5, 1.5, 40);
  bar.upright = true;
  Shape(bar, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB), 1, 10.25, 20.25).covers(40, 25, 42, 65);
  Shape(bar, flow(GMARK_CSS_WRITING_MODE_VERTICAL_LR), 1, 10.25, 20.25).covers(15, 50, 55, 52);
}

/* Sides that meet in layout meet on the page, wherever between two pixels they are and as thin as they are. */
TEST(MathShape, BarsThatMeetEndWhereTheOtherIsDrawn) {
  for (const double t : {0.25, 0.75, 1.5, 3.390625, 4.0}) {
    std::vector<GLAY_MathItem> sides = {item(GLAY_MATH_ITEM_BAR, 5, 10, 60, t), item(GLAY_MATH_ITEM_BAR, 5, 10 + t, t, 40), item(GLAY_MATH_ITEM_BAR, 65 - t, 10 + t, t, 40)};
    sides[1].upright = sides[2].upright = true;
    for (const double dpr : {1.0, 1.5, 2.0}) {
      for (double at = 10; at < 11; at += 0.09375) {
        GSHGEOM_Bounds b[3];
        for (size_t i = 0; i < 3; i++) {
          Shape shape(sides, i, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB), dpr, at, at + 0.3);
          ASSERT_EQ(gshgeom_path_bounds(shape.path, &b[i]), GSHGEOM_OK);
        }
        EXPECT_EQ(b[0].min.x, b[1].min.x) << t << " " << dpr << " " << at;
        EXPECT_EQ(b[0].max.x, b[2].max.x) << t << " " << dpr << " " << at;
        EXPECT_EQ(b[0].max.y, b[1].min.y) << t << " " << dpr << " " << at;
        EXPECT_EQ(b[0].max.y, b[2].min.y) << t << " " << dpr << " " << at;
        EXPECT_GE(b[1].max.x - b[1].min.x, 1);
      }
    }
  }
}

/* The box of all four is as sharp as they are, and stands where they do; an ellipse stays between pixels. */
TEST(MathShape, ABoxHasItsSidesOnDevicePixels) {
  GLAY_MathItem box = item(GLAY_MATH_ITEM_ROUND, 5, 10, 60, 40);
  box.thickness = u(1.5);
  const GLAY_MathItem top = item(GLAY_MATH_ITEM_BAR, 5, 10, 60, 1.5), bottom = item(GLAY_MATH_ITEM_BAR, 5, 48.5, 60, 1.5);
  for (const double radius : {0.0, 8.0}) {
    box.radius = {u(radius), u(radius)};
    for (double at = 10; at < 11; at += 0.09375) {
      GSHGEOM_Bounds b{}, over{}, under{};
      Shape shape(box, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB), 1, at, at), a(top, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB), 1, at, at),
          c(bottom, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB), 1, at, at);
      ASSERT_EQ(gshgeom_path_bounds(shape.path, &b), GSHGEOM_OK);
      ASSERT_EQ(gshgeom_path_bounds(a.path, &over), GSHGEOM_OK);
      ASSERT_EQ(gshgeom_path_bounds(c.path, &under), GSHGEOM_OK);
      EXPECT_EQ(b.min.y, over.min.y) << at;
      EXPECT_EQ(b.max.y, under.max.y) << at;
      EXPECT_EQ(b.min.x, std::floor(b.min.x)) << at;
      EXPECT_EQ(b.max.x, std::floor(b.max.x)) << at;
      EXPECT_TRUE(shape.at(40, over.max.y - 0.25)) << at;
      EXPECT_FALSE(shape.at(40, over.max.y + 0.25)) << at;
      EXPECT_FALSE(shape.at(40, under.min.y - 0.25)) << at;
    }
  }
  box.radius = {u(30), u(20)};
  Shape(box, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB), 1, 10.25, 20.25).covers(15.25, 30.25, 75.25, 70.25);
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
  const GLAY_FragmentMath math{&sign, 1};
  EXPECT_EQ(glaypaint__math_shape(&math, 0, &f, u(1), u(1), 0, 0, 1, path), GLAYPAINT_ERR_INTERNAL);
  gshgeom_path_destroy(path);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
