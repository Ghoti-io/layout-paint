/**
 * @file
 *
 * The corners of `stroke-linejoin` that the scene has no join for.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <cmath>

#include <gtest/gtest.h>

extern "C" {
#include "../../src/join.h"
}

namespace {
/** A right angle at the origin: arriving along +x, leaving along +y, with the given curvatures. */
GLAYPAINT_Vertex corner(double in_k, double out_k) {
  return {0, 0, 1, 0, 0, 1, in_k, out_k};
}
double farthest(const double * p, size_t n) {
  double f = 0;
  for (size_t i = 0; i < n; i++) {
    f = std::fmax(f, (p[2 * i] - p[2 * i + 1]) / std::sqrt(2.0));
  }
  return f;
}
} // namespace

TEST(Join, ARoundedMiterReachesTheLimitAndNoFarther) {
  double p[2 * GLAYPAINT_CORNER_POINTS];
  const GLAYPAINT_Vertex v = corner(0, 0);
  const size_t n = glaypaint__corner(GLAYPAINT_CORNER_MITER_ROUND, &v, 10, 1.2, p);
  ASSERT_GT(n, 3u);
  EXPECT_NEAR(farthest(p, n), 12, 0.02);
}

TEST(Join, ArcsWithinTheLimitMeetWhereTheEdgeCirclesDo) {
  double p[2 * GLAYPAINT_CORNER_POINTS];
  const GLAYPAINT_Vertex v = corner(0.02, 0.02);
  const size_t n = glaypaint__corner(GLAYPAINT_CORNER_ARCS_FALLBACK, &v, 10, 4, p);
  ASSERT_GT(n, 3u);
  /* The arriving edge is the circle about (0, 50) of radius 60; every point before the tip is on it. */
  EXPECT_NEAR(std::hypot(p[2], p[3] - 50), 60, 1e-9);
  EXPECT_EQ(glaypaint__corner(GLAYPAINT_CORNER_ARCS_FALLBACK, &v, 10, 1, p), 0u);
}

TEST(Join, RoundedArcsStayWithinBothEdgesAndTheLimit) {
  double p[2 * GLAYPAINT_CORNER_POINTS], q[2 * GLAYPAINT_CORNER_POINTS];
  const GLAYPAINT_Vertex v = corner(0.02, 0.02);
  const size_t full = glaypaint__corner(GLAYPAINT_CORNER_ARCS_ROUND, &v, 10, 4, q);
  const size_t n = glaypaint__corner(GLAYPAINT_CORNER_ARCS_ROUND, &v, 10, 1.2, p);
  ASSERT_GT(n, 3u);
  EXPECT_LT(farthest(p, n), farthest(q, full));
  EXPECT_LT(farthest(p, n), 13);
  for (size_t i = 1; i < n; i++) {
    EXPECT_LE(std::hypot(p[2 * i], p[2 * i + 1] - 50), 60 + 1e-6) << i;
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
