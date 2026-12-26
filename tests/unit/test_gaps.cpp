/**
 * @file
 *
 * Which value of its list each gap's rule takes, and where along the gap it is drawn (src/gaps.h). Every offset is
 * worked by hand from css-gaps-1.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <deque>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "../../src/gaps.h"

namespace {

/* Computed values, made by hand in the shapes markup gives them. */
struct Values {
  std::deque<GMARK_CSS_Value> held;
  std::deque<std::vector<GMARK_CSS_Value>> kids;
  std::deque<std::string> words;

  GMARK_CSS_Value word(GMARK_CSS_Val_Kind kind, const std::string & s) {
    GMARK_CSS_Value v{};
    words.push_back(s);
    v.kind = kind;
    v.text.data = words.back().c_str();
    v.text.length = s.size();
    return v;
  }
  GMARK_CSS_Value key(const std::string & s) { return word(GMARK_CSS_VAL_KEYWORD, s); }
  GMARK_CSS_Value list(std::vector<GMARK_CSS_Value> of) {
    GMARK_CSS_Value v{};
    kids.push_back(std::move(of));
    v.kind = GMARK_CSS_VAL_LIST;
    v.children = kids.back().data();
    v.child_count = kids.back().size();
    return v;
  }
  /* "a b": a list of one-letter keywords. */
  GMARK_CSS_Value letters(const std::string & s) {
    std::vector<GMARK_CSS_Value> of;
    for (char c : s) {
      of.push_back(key(std::string(1, c)));
    }
    return list(of);
  }
  GMARK_CSS_Value repeat(double times, const std::string & s) {
    GMARK_CSS_Value n{};
    n.kind = GMARK_CSS_VAL_INTEGER;
    n.number = times;
    GMARK_CSS_Value v = word(GMARK_CSS_VAL_FUNCTION, "repeat"), args = list({times > 0 ? n : key("auto"), letters(s)});
    kids.push_back({args});
    v.children = kids.back().data();
    v.child_count = 1;
    return v;
  }
  GMARK_CSS_Value px(double n) {
    GMARK_CSS_Value v{};
    v.kind = GMARK_CSS_VAL_DIMENSION;
    v.unit = GMARK_CSS_UNIT_PX;
    v.number = n;
    return v;
  }
  GMARK_CSS_Value percent(double n) {
    GMARK_CSS_Value v{};
    v.kind = GMARK_CSS_VAL_PERCENTAGE;
    v.number = n;
    return v;
  }
  const GMARK_CSS_Value * keep(GMARK_CSS_Value v) {
    held.push_back(v);
    return &held.back();
  }
};

/* What each of `gaps` gaps takes. */
std::string assigned(const GMARK_CSS_Value & value, size_t gaps) {
  const GLAYPAINT_Allocator * a = glaypaint_allocator_default();
  GLAYPAINT_RuleList l;
  std::string s;
  EXPECT_EQ(glaypaint__rule_list_read(a, &value, &l), GLAYPAINT_OK);
  for (size_t i = 0; i < gaps; i++) {
    const GMARK_CSS_Value * v = glaypaint__rule_list_at(&l, i, gaps);
    s += v ? std::string(v->text.data, v->text.length) : "?";
  }
  glaypaint__rule_list_free(a, &l);
  return s;
}

constexpr unsigned kBoth = GLAY_GAP_BEFORE | GLAY_GAP_AFTER, kCrossed = kBoth | GLAY_GAP_CROSSED;

GLAY_GapJunction at(int start, int end, size_t crossing) {
  return {glay_unit_from_px_int(start, nullptr), glay_unit_from_px_int(end, nullptr), crossing, GLAY_GAP_NONE};
}

/* Two columns and two rows of 100 with gaps of 20: one gap of each axis, each crossing the other from 100 to 120. The
   column rule is 4 wide and the row rule 6. */
struct Cross {
  Values v;
  GLAY_GapJunction junction = at(100, 120, 0);
  std::vector<GLAY_GapRun> runs[2] = {{{2, kBoth}}, {{2, kBoth}}};
  GLAY_Gap gap[2] = {};
  GLAY_FragmentGaps gaps{};
  double width[2] = {4, 6};
  GLAYPAINT_RuleInput in{};

  Cross() {
    gaps.container = GLAY_GAPS_GRID;
    in.gaps = &gaps;
    in.zoom = 1;
    for (int x = 0; x < 2; x++) {
      gap[x].junctions = &junction;
      gap[x].junction_count = 1;
      gap[x].before = at(0, 0, GLAY_GAP_NONE);
      gap[x].after = at(220, 220, GLAY_GAP_NONE);
      gaps.gaps[x] = &gap[x];
      gaps.count[x] = 1;
      in.spec[x].width = &width[x];
      inset(x, v.px(0), v.px(0));
    }
  }
  void inset(int axis, GMARK_CSS_Value cap, GMARK_CSS_Value junction_inset) {
    in.spec[axis].inset[0][0] = in.spec[axis].inset[0][1] = v.keep(cap);
    in.spec[axis].inset[1][0] = in.spec[axis].inset[1][1] = v.keep(junction_inset);
  }
  GLAYPAINT_Result run(int axis, uint64_t limit, std::string * out) {
    std::ostringstream s;
    uint64_t work = 0;
    for (int x = 0; x < 2; x++) {
      gap[x].runs = runs[x].data();
      gap[x].run_count = runs[x].size();
    }
    GLAYPAINT_Result r = glaypaint__rule_stretches(&in, (GLAY_GapAxis)axis, 0, limit, &work,
        [](void * ctx, double start, double end) {
          *static_cast<std::ostringstream *>(ctx) << start << "-" << end << " ";
          return GLAYPAINT_OK;
        },
        &s);
    *out = s.str();
    return r;
  }
  std::string column() {
    std::string s;
    EXPECT_EQ(run(GLAY_GAP_COLUMN, 100, &s), GLAYPAINT_OK);
    return s;
  }
};

} // namespace

TEST(Gaps, AListWithoutAnAutoRepeaterCycles) {
  Values v;
  EXPECT_EQ(assigned(v.letters("abc"), 7), "abcabca");
  EXPECT_EQ(assigned(v.key("a"), 3), "aaa");
  EXPECT_EQ(assigned(v.list({v.key("a"), v.repeat(2, "bc"), v.key("d")}), 8), "abcbcdab");
}

TEST(Gaps, AnAutoRepeaterFillsWhatIsBetweenTheEnds) {
  Values v;
  const GMARK_CSS_Value l = v.list({v.key("a"), v.repeat(0, "xy"), v.letters("bc")});
  EXPECT_EQ(assigned(l, 7), "axyxybc");
  EXPECT_EQ(assigned(l, 3), "abc") << "nothing is left for the repeater";
  EXPECT_EQ(assigned(l, 2), "ab") << "the entries after it are taken from the first";
  EXPECT_EQ(assigned(l, 1), "a");
  EXPECT_EQ(assigned(v.repeat(0, "xyz"), 5), "xyzxy");
}

// A fragment of a container that breaks has the third and the fifth of seven gaps: the fourth went with a break.
TEST(Gaps, AFragmentsGapsTakeTheValuesOfTheirNumbers) {
  Values v;
  GLAY_Gap in[2] = {};
  GLAY_FragmentGaps gaps{};
  in[0].number = 2;
  in[1].number = 4;
  gaps.gaps[GLAY_GAP_ROW] = in;
  gaps.count[GLAY_GAP_ROW] = 2;
  gaps.total[GLAY_GAP_ROW] = 7;
  auto taken = [&](const GMARK_CSS_Value & value) {
    GLAYPAINT_RuleList l;
    std::string s;
    EXPECT_EQ(glaypaint__rule_list_read(glaypaint_allocator_default(), &value, &l), GLAYPAINT_OK);
    for (size_t i = 0; i < 2; i++) {
      const GMARK_CSS_Value * at = glaypaint__rule_value(&l, &gaps, GLAY_GAP_ROW, i);
      s += at ? std::string(at->text.data, at->text.length) : "?";
    }
    glaypaint__rule_list_free(glaypaint_allocator_default(), &l);
    return s;
  };
  EXPECT_EQ(taken(v.letters("abcdefg")), "ce");
  EXPECT_EQ(taken(v.letters("ab")), "aa");
  EXPECT_EQ(taken(v.list({v.key("a"), v.repeat(0, "xyz"), v.key("b"), v.key("c"), v.key("d")})), "yb"); // of a, xyz, bcd
  /* A gap of one track of grid lanes counts among its track's. */
  in[1].among = 5;
  EXPECT_EQ(taken(v.list({v.key("a"), v.repeat(0, "xyz"), v.key("b"), v.key("c"), v.key("d")})), "yd");
}

TEST(Gaps, ACommaKeptAsATokenIsNoValue) {
  Values v;
  EXPECT_EQ(assigned(v.list({v.repeat(0, "x"), v.list({v.word(GMARK_CSS_VAL_TOKEN, ","), v.letters("b")})}), 3), "xxb");
}

TEST(Gaps, AHugeRepeatIsNotWrittenOut) {
  Values v;
  EXPECT_EQ(assigned(v.list({v.repeat(1e9, "ab"), v.repeat(1e300, "c"), v.key("d")}), 5), "ababa");
  EXPECT_EQ(assigned(v.list({v.repeat(0, "x"), v.repeat(1e300, "ab")}), 4), "abab");
}

TEST(Gaps, ARuleRunsThroughACrossingUnlessItBreaksThere) {
  Cross c;
  EXPECT_EQ(c.column(), "0-220 ");
  c.in.spec[0].brk = GLAYPAINT_BREAK_INTERSECTION;
  EXPECT_EQ(c.column(), "0-100 120-220 ");
}

TEST(Gaps, OverlapJoinReachesTheFarEdgeOfTheCrossingRule) {
  Cross c;
  c.in.spec[0].brk = GLAYPAINT_BREAK_INTERSECTION;
  c.inset(0, c.v.key("overlap-join"), c.v.key("overlap-join"));
  EXPECT_EQ(c.column(), "0-113 107-220 ") << "the middle of the crossing is 110, the row rule 6 wide; 0 at the container's edge";
  c.width[1] = 0;
  EXPECT_EQ(c.column(), "0-110 110-220 ");
}

TEST(Gaps, OverlapJoinCoversTheWiderOfTwoRulesAtOneJunction) {
  Cross c;
  double width[3] = {4, 6, 12};
  c.in.spec[0].brk = GLAYPAINT_BREAK_INTERSECTION;
  c.in.spec[1].width = width;
  c.junction.beside = 2;
  c.inset(0, c.v.key("overlap-join"), c.v.key("overlap-join"));
  EXPECT_EQ(c.column(), "0-116 104-220 ") << "the second gap there has a rule 12 wide";
  width[0] = 12;
  width[2] = 6;
  EXPECT_EQ(c.column(), "0-116 104-220 ") << "whichever of the two is the wider";
}

TEST(Gaps, InsetsArePercentagesOfTheCrossing) {
  Cross c;
  c.in.spec[0].brk = GLAYPAINT_BREAK_INTERSECTION;
  c.inset(0, c.v.percent(50), c.v.percent(50));
  EXPECT_EQ(c.column(), "0-90 130-220 ");
  c.inset(0, c.v.px(-5), c.v.px(3));
  EXPECT_EQ(c.column(), "-5-97 123-225 ");
  c.inset(0, c.v.px(60), c.v.px(60));
  EXPECT_EQ(c.column(), "") << "an inset past the other end leaves nothing";
}

TEST(Gaps, AnItemAcrossTheGapStopsTheRule) {
  Cross c;
  c.runs[0] = {{1, kBoth}, {2, kCrossed}};
  c.inset(0, c.v.px(5), c.v.px(3));
  EXPECT_EQ(c.column(), "5-97 ") << "the row rule touches the crossing, so the end there is a junction";
  c.in.spec[0].brk = GLAYPAINT_BREAK_NONE;
  EXPECT_EQ(c.column(), "5-215 ") << "a rule that breaks at nothing runs behind the item";
}

TEST(Gaps, ACrossingNoOtherRuleTouchesIsACap) {
  Cross c;
  c.runs[0] = {{1, kBoth}, {2, GLAY_GAP_BEFORE}};
  c.runs[1] = {{2, GLAY_GAP_BEFORE}};
  c.in.spec[0].items = c.in.spec[1].items = GLAYPAINT_ITEMS_BETWEEN;
  c.inset(0, c.v.px(5), c.v.px(3));
  EXPECT_EQ(c.column(), "5-95 ");
  c.in.spec[1].items = GLAYPAINT_ITEMS_AROUND;
  EXPECT_EQ(c.column(), "5-97 ");
}

// Grid lanes, the grid axis: items lie at their own places along the gap, and the record says where.
TEST(Gaps, GridLanesCutsTheGridAxisToWhereItemsAre) {
  Cross c;
  const GLAY_GapStretch both[] = {{glay_unit_from_px_int(0, nullptr), glay_unit_from_px_int(40, nullptr)},
      {glay_unit_from_px_int(90, nullptr), glay_unit_from_px_int(150, nullptr)}};
  c.gaps.container = GLAY_GAPS_LANES;
  c.gaps.stacking = GLAY_GAP_ROW;
  c.gap[0].both = both;
  c.gap[0].both_count = 2;
  EXPECT_EQ(c.column(), "0-220 ") << "normal is all";
  c.in.spec[0].items = GLAYPAINT_ITEMS_BETWEEN;
  EXPECT_EQ(c.column(), "0-40 90-150 ");
  c.in.spec[0].brk = GLAYPAINT_BREAK_INTERSECTION;
  EXPECT_EQ(c.column(), "0-40 90-100 120-150 ");
  c.in.spec[0].items = GLAYPAINT_ITEMS_AROUND;
  EXPECT_EQ(c.column(), "0-100 120-220 ") << "a segment's flags say it for `around`, not the positions";
  c.runs[0] = {{1, GLAY_GAP_AFTER}, {2, 0}};
  EXPECT_EQ(c.column(), "0-100 ");
  /* The stacking axis: the property does nothing there. */
  c.in.spec[1].items = GLAYPAINT_ITEMS_BETWEEN;
  c.runs[1] = {{2, 0}};
  std::string s;
  EXPECT_EQ(c.run(GLAY_GAP_ROW, 100, &s), GLAYPAINT_OK);
  EXPECT_EQ(s, "0-220 ");
}

TEST(Gaps, ItemsDecideWhereARuleShows) {
  Cross c;
  c.runs[0] = {{1, GLAY_GAP_AFTER}, {2, 0}};
  EXPECT_EQ(c.column(), "0-220 ") << "normal is all in a grid";
  c.in.spec[0].items = GLAYPAINT_ITEMS_AROUND;
  EXPECT_EQ(c.column(), "0-100 ");
  c.in.spec[0].items = GLAYPAINT_ITEMS_BETWEEN;
  EXPECT_EQ(c.column(), "");
  c.gaps.container = GLAY_GAPS_FLEX;
  EXPECT_EQ(c.column(), "0-220 ") << "the property does not apply to a flex container";
}

TEST(Gaps, ARuleIsNotBrokenWhereItemsLieAcrossTheOtherGapOnBothSides) {
  Cross c;
  c.in.spec[0].brk = GLAYPAINT_BREAK_INTERSECTION;
  c.runs[1] = {{2, kCrossed}};
  EXPECT_EQ(c.column(), "0-220 ");
  for (const auto & runs : {std::vector<GLAY_GapRun>{{1, kCrossed}, {2, kBoth}}, {{1, kBoth}, {2, kCrossed}}}) {
    c.runs[1] = runs;
    EXPECT_EQ(c.column(), "0-100 120-220 ");
  }
}

TEST(Gaps, NormalInMultiColumnBreaksColumnRulesAndWantsBothSides) {
  Cross c;
  c.gaps.container = GLAY_GAPS_MULTICOL;
  EXPECT_EQ(c.column(), "0-100 120-220 ");
  c.runs[0] = {{1, kBoth}, {2, GLAY_GAP_BEFORE}};
  EXPECT_EQ(c.column(), "0-100 ");
  std::string s;
  EXPECT_EQ(c.run(GLAY_GAP_ROW, 100, &s), GLAYPAINT_OK);
  EXPECT_EQ(s, "0-220 ");
}

// A box that spans the columns lies across their gaps between two rows: it is no gap, so that the rules' ends at it are caps.
TEST(Gaps, WhatSpansTheColumnsBreaksTheirRules) {
  Cross c;
  const GLAY_GapJunction ends[] = {at(100, 100, GLAY_GAP_NONE), at(120, 120, GLAY_GAP_NONE)};
  c.gaps.container = GLAY_GAPS_MULTICOL;
  c.gap[0].junctions = ends;
  c.gap[0].junction_count = 2;
  c.inset(0, c.v.px(3), c.v.px(7));
  c.runs[0] = {{1, kBoth}, {2, kCrossed}, {3, kBoth}};
  EXPECT_EQ(c.column(), "3-97 123-217 ");
  c.in.spec[0].brk = GLAYPAINT_BREAK_NONE;
  EXPECT_EQ(c.column(), "3-217 ");
  c.runs[0] = {{1, 0}, {2, kCrossed}, {3, GLAY_GAP_BEFORE}};
  EXPECT_EQ(c.column(), "103-117 ");
  c.in.spec[0].items = GLAYPAINT_ITEMS_AROUND;
  EXPECT_EQ(c.column(), "103-217 ");
  c.in.spec[0].items = GLAYPAINT_ITEMS_ALL;
  EXPECT_EQ(c.column(), "3-217 ");
}

TEST(Gaps, BreakingAtEveryCrossingIsHeldToTheLimit) {
  Cross c;
  std::string s;
  EXPECT_EQ(c.run(GLAY_GAP_COLUMN, 0, &s), GLAYPAINT_ERR_LIMIT);
  EXPECT_EQ(c.run(GLAY_GAP_COLUMN, 1, &s), GLAYPAINT_OK);
  c.in.spec[0].brk = GLAYPAINT_BREAK_INTERSECTION;
  EXPECT_EQ(c.run(GLAY_GAP_COLUMN, 1, &s), GLAYPAINT_ERR_LIMIT);
  EXPECT_EQ(c.run(GLAY_GAP_COLUMN, 2, &s), GLAYPAINT_OK);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
