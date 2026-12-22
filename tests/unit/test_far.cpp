/**
 * @file
 *
 * What the finished list draws far outside the picture (far.h): what is left out, what is brought in and what is left alone. That a page
 * keeps its pixels is `make check-page`'s to say.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include "../../src/far.h"

#include <ghoti.io/shape-geometry/arc.h>
#include <ghoti.io/shape-geometry/map.h>
#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-geometry/shapes.h>
#include <ghoti.io/shape-scene/filter.h>
#include <ghoti.io/shape-scene/list.h>
#include <ghoti.io/shape-scene/resource.h>
#include <ghoti.io/shape-scene/stroke.h>

#include <cmath>
#include <cstring>
#include <functional>
#include <vector>

namespace {

using Points = std::vector<std::pair<double, double>>;

constexpr double kFar = GLAYPAINT_FAR;

GSHGEOM_Map affine(double a, double b, double c, double d, double e, double f) {
  GSHGEOM_Map m;
  const double lin[4] = {a, b, c, d}, t[2] = {e, f};
  EXPECT_EQ(gshgeom_map_from_matrix(2, lin, t, &m), GSHGEOM_OK);
  return m;
}

const GSHGEOM_Map kSame = affine(1, 0, 0, 1, 0, 0);

/** A list being made, trimmed at the end. */
class Scene {
 public:
  GSHSCENE_Store * store = nullptr;
  GSHSCENE_List * list = nullptr;

  Scene() {
    EXPECT_EQ(gshscene_store_create(nullptr, nullptr, &store), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_create(nullptr, nullptr, store, &list), GSHSCENE_OK);
  }
  ~Scene() {
    for (const GSHSCENE_Resource * r : held) {
      gshscene_resource_release(r);
    }
    gshscene_list_destroy(list);
    gshscene_store_destroy(store);
  }
  const GSHSCENE_Resource * path(const std::function<void(GSHGEOM_Path *)> & make) {
    GSHGEOM_Path * p = nullptr;
    const GSHSCENE_Resource * r = nullptr;
    EXPECT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &p), GSHGEOM_OK);
    make(p);
    EXPECT_EQ(gshscene_store_intern_path(store, p, &r), GSHSCENE_OK);
    gshgeom_path_destroy(p);
    held.push_back(r);
    return r;
  }
  const GSHSCENE_Resource * polygon(const Points & at, bool close = true) {
    return path([&](GSHGEOM_Path * p) {
      for (size_t i = 0; i < at.size(); i++) {
        const GSHGEOM_Point q = {at[i].first, at[i].second, 0};
        EXPECT_EQ(i ? gshgeom_path_line_to(p, q) : gshgeom_path_move_to(p, q), GSHGEOM_OK);
      }
      if (close) {
        EXPECT_EQ(gshgeom_path_close(p), GSHGEOM_OK);
      }
    });
  }
  const GSHSCENE_Resource * rect(double x0, double y0, double x1, double y1) {
    return polygon({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
  }
  void fill(const GSHSCENE_Resource * r, const GSHGEOM_Map & m = kSame) {
    EXPECT_EQ(gshscene_list_fill(list, r, &m, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK);
  }
  void stroke(const GSHSCENE_Resource * r, double width) {
    GSHSCENE_Stroke_Style style;
    const GSHSCENE_Resource * s = nullptr;
    gshscene_stroke_style_init(&style);
    style.width = width;
    EXPECT_EQ(gshscene_store_intern_stroke_style(store, &style, &s), GSHSCENE_OK);
    held.push_back(s);
    EXPECT_EQ(gshscene_list_stroke(list, r, s, &kSame, nullptr, 0, 0.0), GSHSCENE_OK);
  }
  void dashed(const GSHSCENE_Resource * r, const std::vector<double> & dashes, double phase) {
    GSHSCENE_Stroke_Style style;
    const GSHSCENE_Resource * s = nullptr;
    gshscene_stroke_style_init(&style);
    style.width = 4;
    style.dashes = dashes.data();
    style.dash_count = dashes.size();
    style.dash_offset = phase;
    EXPECT_EQ(gshscene_store_intern_stroke_style(store, &style, &s), GSHSCENE_OK);
    held.push_back(s);
    EXPECT_EQ(gshscene_list_stroke(list, r, s, &kSame, nullptr, 0, 0.0), GSHSCENE_OK);
  }
  void filtered(uint32_t kind, double dx, unsigned steps) {
    static const GSHSCENE_Filter_Input previous = {GSHSCENE_FILTER_INPUT_PREVIOUS, 0};
    std::vector<GSHSCENE_Filter_Primitive> p(steps);
    GSHSCENE_Filter f;
    GSHSCENE_Group g;
    const GSHSCENE_Resource * r = nullptr;
    for (GSHSCENE_Filter_Primitive & one : p) {
      std::memset(&one, 0, sizeof one);
      one.kind = kind;
      one.dx = dx;
      one.input_count = 1;
      one.inputs = &previous;
    }
    std::memset(&f, 0, sizeof f);
    std::memset(&g, 0, sizeof g);
    f.region_mode = GSHSCENE_FILTER_REGION_AUTO;
    f.color_space = GSHSCENE_FILTER_SPACE_SRGB;
    f.primitive_count = steps;
    f.primitives = p.data();
    ASSERT_EQ(gshscene_store_intern_filter(store, &f, &r), GSHSCENE_OK);
    held.push_back(r);
    g.opacity = 1;
    g.filter = r;
    ASSERT_EQ(gshscene_list_group_push(list, &g, 0, 0.0), GSHSCENE_OK);
  }
  void pop() {
    EXPECT_EQ(gshscene_list_group_pop(list), GSHSCENE_OK);
  }
  void instance(const std::function<void()> & draw, const GSHGEOM_Map & m) {
    GSHSCENE_List * outer = list;
    const GSHSCENE_Resource * r = nullptr;
    list = nullptr;
    EXPECT_EQ(gshscene_list_create(nullptr, nullptr, store, &list), GSHSCENE_OK);
    draw();
    EXPECT_EQ(gshscene_list_close(list), GSHSCENE_OK);
    EXPECT_EQ(gshscene_store_intern_picture(store, list, &r), GSHSCENE_OK);
    gshscene_list_destroy(list);
    list = outer;
    held.push_back(r);
    EXPECT_EQ(gshscene_list_instance(list, r, &m, 0, 0.0), GSHSCENE_OK);
  }
  /** Close the list and trim it; whether that changed it. */
  bool trim() {
    const GSHSCENE_List * before = list;
    EXPECT_EQ(gshscene_list_close(list), GSHSCENE_OK);
    EXPECT_EQ(glaypaint__far_trim(glaypaint_allocator_default(), store, &list), GLAYPAINT_OK);
    EXPECT_TRUE(gshscene_list_is_closed(list));
    return list != before;
  }
  const GSHSCENE_Item * item(size_t i) const {
    const GSHSCENE_Item * it = nullptr;
    EXPECT_EQ(gshscene_list_item(list, i, &it), GSHSCENE_OK);
    return it;
  }
  size_t count() const {
    return gshscene_list_count(list);
  }
  /** The points of item `i`'s path on the device. */
  Points at(size_t i) const {
    Points out;
    const GSHSCENE_Item * it = item(i);
    const GSHGEOM_Path * p = gshscene_resource_path(it->resource);
    for (size_t k = 0; k < gshgeom_path_element_count(p); k++) {
      GSHGEOM_Element e;
      GSHGEOM_Point q;
      if (gshgeom_path_element(p, k, &e) != GSHGEOM_OK || e.verb == GSHGEOM_VERB_CLOSE) {
        continue;
      }
      EXPECT_EQ(gshgeom_map_apply_point(&it->map, e.curve.p[gshgeom_curve_point_count(e.curve.kind) - 1], &q), GSHGEOM_OK);
      out.push_back({q.x, q.y});
    }
    return out;
  }

 private:
  std::vector<const GSHSCENE_Resource *> held;
};

}  // namespace

TEST(Far, AListOfNearThingsIsTheOneItWas) {
  Scene s;
  s.fill(s.rect(-kFar, -kFar, kFar, kFar));
  s.fill(s.polygon({{0, 0}, {kFar, 5}, {0, kFar}}));
  EXPECT_FALSE(s.trim());
}

TEST(Far, WhatIsWhollyPastOneSideIsLeftOut) {
  Scene s;
  s.fill(s.rect(0, 0, 10, 10));
  s.fill(s.rect(3e7, 0, 3.1e7, 10));
  s.fill(s.polygon({{-3e7, 0}, {-2e7, 7}, {-2e7, 3e7}}));
  s.fill(s.rect(0, 0, 10, 10), affine(1, 0, 0, 1, 0, -2e7));
  s.fill(s.rect(20, 0, 30, 10));
  ASSERT_TRUE(s.trim());
  ASSERT_EQ(s.count(), 2u);
  EXPECT_EQ(s.at(0), (Points{{0, 0}, {10, 0}, {10, 10}, {0, 10}}));
  EXPECT_EQ(s.at(1), (Points{{20, 0}, {30, 0}, {30, 10}, {20, 10}}));
}

TEST(Far, AnOutlinePastTwoSidesMayCrossThePicture) {
  // From left of the square to under it: no point is inside, and the edge may be.
  Scene s;
  s.fill(s.polygon({{-3e7, 0}, {0, 3e7}, {-3e7, 3e7}}));
  EXPECT_FALSE(s.trim());
}

TEST(Far, ALongRectangleEndsAtTheLimit) {
  Scene s;
  s.fill(s.rect(5, 7, 105, 3e7));
  s.fill(s.rect(-3e7, -3e7, 3e7, 3e7));
  ASSERT_TRUE(s.trim());
  EXPECT_EQ(s.at(0), (Points{{5, 7}, {105, 7}, {105, kFar}, {5, kFar}}));
  EXPECT_EQ(s.at(1), (Points{{-kFar, -kFar}, {kFar, -kFar}, {kFar, kFar}, {-kFar, kFar}}));
}

TEST(Far, TheLimitIsOnTheDeviceUnderAMapThatKeepsTheAxes) {
  Scene s;
  s.fill(s.rect(0, 0, 10, 2e7), affine(2, 0, 0, 4, 3, 100));
  s.fill(s.rect(0, 0, 10, 2e7), affine(0, -1, 1, 0, 50, 6)); // a quarter turn
  s.fill(s.rect(0, 0, 10, 2e7), affine(1, 1, -1, 1, 0, 0));  // an eighth
  s.fill(s.polygon({{0, 0}, {10, 0}, {10 - 2e7, 2e7}, {-2e7, 2e7}}), affine(1, 1, 0, 1, 0, 0)); // upright once it is sheared
  ASSERT_TRUE(s.trim());
  EXPECT_EQ(s.at(0), (Points{{3, 100}, {23, 100}, {23, kFar}, {3, kFar}}));
  EXPECT_EQ(s.at(1), (Points{{50, 6}, {50, 16}, {-kFar, 16}, {-kFar, 6}}));
  EXPECT_EQ(s.at(2)[2], (std::pair<double, double>{10 + 2e7, 2e7 - 10})) << "not moved";
  EXPECT_EQ(s.at(3), (Points{{0, 0}, {10, 0}, {10, 2e7}, {0, 2e7}})) << "not moved";
}

TEST(Far, ASlantedEdgeThatCrossesIsLeftAsItIs) {
  Scene s;
  s.fill(s.polygon({{0, 0}, {100, 0}, {0, 3e7}}));
  s.fill(s.polygon({{0, 0}, {100, 0}, {100, 3e7}}, false)); // the line back to the start is the slanted one
  s.fill(s.polygon({{0, 0}, {0, 3e7}, {100, 3e7}, {100, 0}}, false));
  ASSERT_TRUE(s.trim());
  EXPECT_EQ(s.at(0)[2].second, 3e7);
  EXPECT_EQ(s.at(1)[2].second, 3e7);
  EXPECT_EQ(s.at(2)[2].second, kFar) << "and this one's is not";
}

TEST(Far, RoundCornersNearAreKeptAndFarOnesAreNot) {
  Scene s;
  GSHGEOM_Corner c[4];
  for (GSHGEOM_Corner & one : c) {
    one.rx = one.ry = 20;
  }
  s.fill(s.path([&](GSHGEOM_Path * p) { EXPECT_EQ(gshgeom_path_add_rounded_rect(p, 0, 0, 100, 3e7, c, 0, 0), GSHGEOM_OK); }));
  // A corner that is itself cut by the limit.
  s.fill(s.path([&](GSHGEOM_Path * p) { EXPECT_EQ(gshgeom_path_add_rounded_rect(p, 0, 0, 100, kFar + 10, c, 0, 0), GSHGEOM_OK); }));
  ASSERT_TRUE(s.trim());
  const GSHGEOM_Path * p = gshscene_resource_path(s.item(0)->resource);
  GSHGEOM_Bounds b;
  size_t arcs = 0;
  for (size_t i = 0; i < gshgeom_path_element_count(p); i++) {
    GSHGEOM_Arc arc;
    if (gshgeom_path_arc(p, i, &arc) == GSHGEOM_OK) {
      arcs++;
      EXPECT_EQ(std::abs(arc.u.x) + std::abs(arc.u.y), 20);
      EXPECT_EQ(arc.center.y, 20);
    }
  }
  EXPECT_EQ(arcs, 2u);
  ASSERT_EQ(gshgeom_path_bounds(p, &b), GSHGEOM_OK);
  EXPECT_EQ(b.max.y, kFar);
  ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(s.item(1)->resource), &b), GSHGEOM_OK);
  EXPECT_EQ(b.max.y, kFar + 10);
}

TEST(Far, AClipOfWhatIsFarHidesWhatItHid) {
  Scene s;
  EXPECT_EQ(gshscene_list_clip_push(s.list, s.rect(3e7, 0, 3.1e7, 10), &kSame, GSHGEOM_FILL_NONZERO, 0, 0.0), GSHSCENE_OK);
  s.fill(s.rect(0, 0, 10, 10));
  EXPECT_EQ(gshscene_list_clip_pop(s.list), GSHSCENE_OK);
  ASSERT_TRUE(s.trim());
  ASSERT_EQ(s.count(), 3u);
  EXPECT_EQ(s.item(0)->kind, GSHSCENE_ITEM_CLIP_PUSH);
  EXPECT_EQ(gshgeom_path_element_count(gshscene_resource_path(s.item(0)->resource)), 0u);
}

TEST(Far, AStrokeIsAsFarAsItsWidthLets) {
  Scene s;
  s.stroke(s.polygon({{2e7, 0}, {2e7, 100}}, false), 10);
  s.stroke(s.polygon({{2e7, 0}, {2e7, 100}}, false), 3e7);
  s.stroke(s.polygon({{0, 0}, {0, 3e7}}, false), 10); // it crosses: its dashes would be others
  ASSERT_TRUE(s.trim());
  ASSERT_EQ(s.count(), 2u);
  EXPECT_EQ(s.at(0)[0].first, 2e7);
  EXPECT_EQ(s.at(1)[1].second, 3e7);
}

TEST(Far, ADashedLineKeepsItsLengthAndItsPhase) {
  Scene s;
  const std::vector<double> dashes = {7, 3};
  s.dashed(s.polygon({{0, 3e7}, {0, 0}}, false), dashes, 2.5); // the dashes near the picture are counted from the far end
  s.dashed(s.polygon({{-3e7, 0}, {3e7, 0}}, false), dashes, 1);
  s.fill(s.rect(2e7, 0, 3e7, 10));
  ASSERT_TRUE(s.trim());
  ASSERT_EQ(s.count(), 2u);
  EXPECT_EQ(s.at(0), (Points{{0, 3e7}, {0, 0}}));
  EXPECT_EQ(s.at(1), (Points{{-3e7, 0}, {3e7, 0}}));
  for (size_t i = 0; i < 2; i++) {
    GSHSCENE_Stroke_Style style;
    ASSERT_EQ(gshscene_resource_stroke_style(s.item(i)->style, &style), GSHSCENE_OK);
    ASSERT_EQ(style.dash_count, 2u);
    EXPECT_EQ(style.dashes[0], 7);
    EXPECT_EQ(style.dash_offset, i ? 1 : 2.5);
  }
}

TEST(Far, AFilterThatReachesFarKeepsWhatItMayBringBack) {
  struct Row {
    uint32_t kind;
    double dx;
    unsigned steps;
    bool changed;
  };
  for (const Row & k : {Row{GSHSCENE_FILTER_OFFSET, 100, 1, true}, Row{GSHSCENE_FILTER_OFFSET, 65536, 63, true},
           Row{GSHSCENE_FILTER_OFFSET, 65536, 64, false}, Row{GSHSCENE_FILTER_TILE, 0, 1, false}}) {
    SCOPED_TRACE(::testing::Message() << k.kind << " by " << k.dx << ", " << k.steps << " times");
    Scene s;
    s.filtered(k.kind, k.dx, k.steps);
    s.filtered(GSHSCENE_FILTER_OFFSET, 1, 1);
    s.fill(s.rect(-2e7, 0, -1.9e7, 10));
    s.pop();
    s.fill(s.rect(0, 0, 10, 10));
    s.pop();
    EXPECT_EQ(s.trim(), k.changed);
    EXPECT_EQ(s.count(), k.changed ? 5u : 6u);
  }
  // After such a group what is far is left out again.
  Scene s;
  s.filtered(GSHSCENE_FILTER_TILE, 0, 1);
  s.fill(s.rect(-2e7, 0, -1.9e7, 10));
  s.pop();
  s.fill(s.rect(-2e7, 0, -1.9e7, 10));
  EXPECT_TRUE(s.trim());
  EXPECT_EQ(s.count(), 3u);
}

TEST(Far, APictureIsLeftOutWhenAllOfItIsFar) {
  const GSHGEOM_Map away = affine(1, 0, 0, 1, -2e7, 0);
  Scene s;
  s.instance([&] { s.fill(s.rect(0, 0, 10, 10)); }, away);
  s.instance([&] { s.fill(s.rect(0, 0, 10, 10)); s.fill(s.rect(2e7, 0, 2.1e7, 10)); }, away); // its second part is in the picture
  s.instance([&] { s.instance([&] { s.fill(s.rect(0, 0, 10, 10)); }, affine(1, 0, 0, 1, 2e7, 0)); }, away); // and so is this one's
  s.instance([&] { s.instance([&] { s.fill(s.rect(0, 0, 10, 10)); }, kSame); }, away);
  ASSERT_TRUE(s.trim());
  EXPECT_EQ(s.count(), 2u);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
