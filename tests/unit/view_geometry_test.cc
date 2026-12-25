// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/view_geometry.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

namespace t1000 {
namespace {

TEST(PixelsOfTest, MultipliesByTheScaleAndRoundsUp) {
  const auto plain = PixelsOf({1280, 800});
  ASSERT_TRUE(plain);
  EXPECT_EQ(plain->width, 1280);
  EXPECT_EQ(plain->height, 800);
  const auto scaled = PixelsOf({101, 50, 1.5});
  ASSERT_TRUE(scaled);
  EXPECT_EQ(scaled->width, 152);
  EXPECT_EQ(scaled->height, 75);
}

TEST(PixelsOfTest, RefusesWhatIsNoSize) {
  EXPECT_FALSE(PixelsOf({0, 800}));
  EXPECT_FALSE(PixelsOf({1280, -1}));
  EXPECT_FALSE(PixelsOf({1280, 800, 0}));
  EXPECT_FALSE(PixelsOf({1280, 800, -1}));
  EXPECT_FALSE(PixelsOf({1280, 800, std::nan("")}));
  EXPECT_FALSE(PixelsOf({1280, 800, std::numeric_limits<double>::infinity()}));
  EXPECT_FALSE(PixelsOf({1280, 800, 1e-300}));
}

TEST(PixelsOfTest, RefusesWhatDoesNotFitTheBudget) {
  EXPECT_TRUE(PixelsOf({4096, 4096}));
  EXPECT_FALSE(PixelsOf({4096, 4097}));
  EXPECT_FALSE(PixelsOf({2048, 2049, 2}));
  EXPECT_TRUE(PixelsOf({1024, kMaxPictureSide}));
  EXPECT_FALSE(PixelsOf({1, kMaxPictureSide + 1}));
  EXPECT_FALSE(PixelsOf({std::numeric_limits<int>::max(),
                         std::numeric_limits<int>::max(), 1e30}));
}

TEST(ViewGeometryTest, HasReachedOnlyTheWantedSize) {
  ViewGeometry geometry({640, 480, 1.1});
  EXPECT_FALSE(geometry.Reached({640, 480, 1}));
  EXPECT_FALSE(geometry.Reached({641, 480, 1.1}));
  EXPECT_FALSE(geometry.Reached({640, 481, 1.1}));
  EXPECT_TRUE(geometry.Reached({640, 480, 1.1}));
  EXPECT_TRUE(geometry.Reached({640, 480, static_cast<float>(1.1)}));
}

TEST(ViewGeometryTest, AsksOnceAndThenWaitsForTheReport) {
  ViewGeometry geometry({640, 480});
  EXPECT_FALSE(geometry.Want({800, 600})) << "it still starts";
  EXPECT_FALSE(geometry.Reached({640, 480}));
  EXPECT_FALSE(geometry.Want({1024, 768})) << "asked already";
  EXPECT_FALSE(geometry.Reached({800, 600})) << "only the last one counts";
  EXPECT_TRUE(geometry.Reached({1024, 768}));
  EXPECT_TRUE(geometry.Want({1024, 768})) << "asks again, for a new picture";
  EXPECT_TRUE(geometry.Reached({1024, 768}));
}

TEST(ViewGeometryTest, AsksAgainIfTheRequestGotLost) {
  ViewGeometry geometry({640, 480});
  EXPECT_TRUE(geometry.Reached({640, 480}));
  EXPECT_TRUE(geometry.Want({800, 600}));
  EXPECT_FALSE(geometry.Reached({640, 480})) << "the page changed meanwhile";
  EXPECT_TRUE(geometry.Reached({800, 600}));
}

}  // namespace
}  // namespace t1000
