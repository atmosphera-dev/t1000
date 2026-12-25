// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "feed/crop.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace t1000 {
namespace {

// Every channel of a pixel has the value of its place: 0, 1, 2 ...
Image Numbered(int width, int height) {
  Image image{width, height, {}};
  for (int i = 0; i < width * height; ++i) {
    image.pixels.insert(image.pixels.end(), 4, static_cast<uint8_t>(i));
  }
  return image;
}

std::vector<int> ValuesOf(const Image& image) {
  std::vector<int> values;
  for (size_t i = 0; i < image.pixels.size(); i += 4) {
    values.push_back(image.pixels[i]);
  }
  return values;
}

using Values = std::vector<int>;

TEST(CropTest, TakesThePart) {
  const Image part = Crop(Numbered(4, 3), 1, 1, 2, 2);
  EXPECT_EQ(part.width, 2);
  EXPECT_EQ(part.height, 2);
  EXPECT_EQ(ValuesOf(part), (Values{5, 6, 9, 10}));
}

TEST(CropTest, LeavesOutWhatSticksOut) {
  EXPECT_EQ(ValuesOf(Crop(Numbered(3, 2), -5, 1, 7, 90)), (Values{3, 4}));
  for (const Image& nothing :
       {Crop(Numbered(3, 2), 3, 0, 1, 1), Crop(Numbered(3, 2), -2, 0, 2, 2),
        Crop(Numbered(3, 2), 0, 0, 0, 2)}) {
    EXPECT_EQ(nothing.width, 0);
    EXPECT_TRUE(nothing.pixels.empty());
  }
}

TEST(ShrinkTest, AveragesThePixels) {
  const Image small = Shrink(Numbered(4, 2), 2);
  EXPECT_EQ(small.width, 2);
  EXPECT_EQ(small.height, 1);
  EXPECT_EQ(ValuesOf(small), (Values{3, 5}));  // 2.5 and 4.5, rounded.
}

TEST(ShrinkTest, KeepsWhatIsSmallEnoughAndAtLeastOnePixel) {
  EXPECT_EQ(ValuesOf(Shrink(Numbered(2, 1), 2)), (Values{0, 1}));
  const Image line = Shrink(Numbered(200, 1), 10);
  EXPECT_EQ(line.width, 10);
  EXPECT_EQ(line.height, 1);
}

}  // namespace
}  // namespace t1000
