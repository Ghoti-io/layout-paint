/**
 * @file
 *
 * The arithmetic of transform nodes (CSS Transforms 1 and 2): the product of two matrices, a node's matrix in device pixels, the
 * map a matrix gives the plane z = 0, and the test of which way a plane faces. What the painter draws with them is checked by the
 * pixel cases transform-*, backface-* and offset-*, against both pinned browsers.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include "../../src/transform.h"

#include <cmath>
#include <cstring>

namespace {

const double kPi = 3.14159265358979323846;

void identity(double m[16]) {
  std::memset(m, 0, 16 * sizeof(double));
  m[0] = m[5] = m[10] = m[15] = 1;
}

/** rotateY(deg) as the paint list has it (column-major). */
void rotate_y(double m[16], double deg) {
  double c = std::cos(deg * kPi / 180), s = std::sin(deg * kPi / 180);
  identity(m);
  m[0] = c;
  m[2] = -s;
  m[8] = s;
  m[10] = c;
}

void rotate_x(double m[16], double deg) {
  double c = std::cos(deg * kPi / 180), s = std::sin(deg * kPi / 180);
  identity(m);
  m[5] = c;
  m[6] = s;
  m[9] = -s;
  m[10] = c;
}

}  // namespace

TEST(Transform, ThePlaneMatrixesAreTheOnesWithTheThirdRowAndColumnOfTheIdentity) {
  double m[16];
  identity(m);
  EXPECT_TRUE(glaypaint__matrix_is_2d(m));
  m[12] = 7;
  m[1] = 0.5;
  EXPECT_TRUE(glaypaint__matrix_is_2d(m));
  m[14] = 1;  // a translation along z
  EXPECT_FALSE(glaypaint__matrix_is_2d(m));
  identity(m);
  m[11] = -0.01;  // a perspective
  EXPECT_FALSE(glaypaint__matrix_is_2d(m));
  identity(m);
  m[3] = 0.1;
  EXPECT_FALSE(glaypaint__matrix_is_2d(m));
  identity(m);
  m[15] = 2;
  EXPECT_FALSE(glaypaint__matrix_is_2d(m));
}

TEST(Transform, TheProductAppliesTheRightFactorFirstAndMayOverwriteAnArgument) {
  double a[16], b[16], out[16];
  identity(a);
  identity(b);
  a[0] = 2;       // scale x by 2
  b[12] = 10;     // translate x by 10
  glaypaint__matrix_multiply(out, a, b);
  EXPECT_DOUBLE_EQ(out[0], 2);
  EXPECT_DOUBLE_EQ(out[12], 20);  // the translation was applied first, then doubled
  glaypaint__matrix_multiply(b, b, a);
  EXPECT_DOUBLE_EQ(b[0], 2);
  EXPECT_DOUBLE_EQ(b[12], 10);    // the scale first, then the translation
}

TEST(Transform, ADeviceMatrixScalesATranslationAndAPerspectiveByTheRatioAndLeavesTheRest) {
  double m[16], out[16];
  identity(m);
  m[12] = 10;
  m[13] = -4;
  m[14] = 6;
  m[11] = -0.01;
  m[0] = 0.5;
  glaypaint__matrix_device(out, m, 2, false);
  EXPECT_DOUBLE_EQ(out[12], 20);
  EXPECT_DOUBLE_EQ(out[13], -8);
  EXPECT_DOUBLE_EQ(out[14], 12);
  EXPECT_DOUBLE_EQ(out[11], -0.005);
  EXPECT_DOUBLE_EQ(out[0], 0.5);
  EXPECT_DOUBLE_EQ(out[15], 1);
}

TEST(Transform, AMatrixThatFlattensDropsTheDepthOfThePointsItMaps) {
  double m[16], out[16];
  rotate_y(m, 40);
  m[14] = 9;
  glaypaint__matrix_device(out, m, 1, true);
  EXPECT_EQ(out[2], 0);
  EXPECT_EQ(out[6], 0);
  EXPECT_EQ(out[10], 0);
  EXPECT_EQ(out[14], 0);
  EXPECT_DOUBLE_EQ(out[8], m[8]);  // the column that z multiplies is not what is dropped: x and y still turn
}

TEST(Transform, ARotationAboutYWithNoPerspectiveIsANarrowerPlane) {
  double m[16], a[6];
  rotate_y(m, 60);
  ASSERT_TRUE(glaypaint__matrix_plane_affine(m, a));
  EXPECT_NEAR(a[0], 0.5, 1e-12);
  EXPECT_EQ(a[1], 0);
  EXPECT_EQ(a[2], 0);
  EXPECT_DOUBLE_EQ(a[3], 1);
  EXPECT_EQ(a[4], 0);
  EXPECT_EQ(a[5], 0);
}

TEST(Transform, APerspectiveIsNotAnAffineMapAndAnEmptyWIsRefused) {
  double m[16], a[6];
  identity(m);
  m[11] = -1.0 / 200;
  EXPECT_TRUE(glaypaint__matrix_plane_affine(m, a));  // w = 1 + z * (-1/200) is 1 on the plane z = 0
  identity(m);
  m[3] = -1.0 / 200;
  EXPECT_FALSE(glaypaint__matrix_plane_affine(m, a));  // w varies with x
  identity(m);
  m[15] = 0;
  EXPECT_FALSE(glaypaint__matrix_plane_affine(m, a));
  identity(m);
  m[15] = 4;
  m[12] = 8;
  ASSERT_TRUE(glaypaint__matrix_plane_affine(m, a));
  EXPECT_DOUBLE_EQ(a[4], 2);  // a point is divided by its w
}

TEST(Transform, AHalfTurnAboutAnAxisShowsTheBackAndAQuarterTurnLessDoesNot) {
  double m[16];
  rotate_y(m, 180);
  EXPECT_TRUE(glaypaint__matrix_back_faces(m));
  rotate_y(m, 91);
  EXPECT_TRUE(glaypaint__matrix_back_faces(m));
  rotate_y(m, 89);
  EXPECT_FALSE(glaypaint__matrix_back_faces(m));
  rotate_x(m, 180);
  EXPECT_TRUE(glaypaint__matrix_back_faces(m));
  rotate_x(m, -135);
  EXPECT_TRUE(glaypaint__matrix_back_faces(m));
  rotate_y(m, 0);
  EXPECT_FALSE(glaypaint__matrix_back_faces(m));
}

TEST(Transform, AMirrorOfThePlaneIsNotABackAndAMatrixThatCannotBeInvertedHasNoBackThatFaces) {
  double m[16];
  identity(m);
  m[0] = -1;  // scaleX(-1): the plane is mirrored, still facing the viewer
  EXPECT_FALSE(glaypaint__matrix_back_faces(m));
  identity(m);
  m[0] = 0;   // scaleX(0)
  EXPECT_FALSE(glaypaint__matrix_back_faces(m));
  rotate_y(m, 90);  // edge on: no area
  EXPECT_FALSE(glaypaint__matrix_back_faces(m));
}

TEST(Transform, ABackIsJudgedByTheInverseWhenThePlaneIsTurnedPastAPerspectiveToo) {
  double m[16], persp[16], out[16];
  identity(persp);
  persp[11] = -1.0 / 300;
  rotate_y(m, 120);
  glaypaint__matrix_multiply(out, persp, m);
  EXPECT_TRUE(glaypaint__matrix_back_faces(out));
  rotate_y(m, 20);
  glaypaint__matrix_multiply(out, persp, m);
  EXPECT_FALSE(glaypaint__matrix_back_faces(out));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
