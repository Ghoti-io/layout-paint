/**
 * @file
 *
 * A number written into CSS or SVG (src/number.h): digits and an exponent, with no decimal point, so the caller's locale has no part in it. The numbers
 * of the document around a glyph of the SVG table are written with it as well, and no font of the checkout has one there with a fraction.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>

extern "C" {
#include "../../src/number.h"
}

TEST(Number, IsWrittenWithNoDecimalPoint) {
  const struct {
    double v;
    unsigned digits;
    const char * text;
  } rows[] = {
      {0.0, 9, "0"}, {-0.0, 9, "0"}, {1.0, 9, "1"}, {12.5, 9, "125e-1"}, {-0.25, 9, "-25e-2"}, {1.0 / 3.0, 9, "333333333e-9"}, {2.0 / 3.0, 6, "666667e-6"},
      {1500.0, 9, "15e2"}, {1e300, 9, "1e300"}, {5e-324, 17, "49406564584124654e-340"}, {-1.7976931348623157e308, 17, "-17976931348623157e292"},
      {HUGE_VAL, 9, "nan"}, {-HUGE_VAL, 9, "nan"}, {std::nan(""), 9, "nan"},
  };
  for (const auto & r : rows) {
    char out[NUMBER_TEXT];
    std::memset(out, 'x', sizeof out);
    EXPECT_STREQ(glaypaint__format_number(out, r.v, r.digits), r.text);
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
