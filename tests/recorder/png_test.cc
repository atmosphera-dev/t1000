// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "png.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "read_video.h"
#include "samples.h"

namespace t1000::recorder {
namespace {

TEST(RecorderPngTest, KeepsEveryPixel) {
  const TemporaryFolder folder;
  // An odd size, and no memory after the last pixel.
  const Picture picture = PaintNoise(7, 131, 77);
  const auto png = EncodePng(picture);
  ASSERT_TRUE(png);
  EXPECT_EQ(png->substr(1, 3), "PNG");
  std::ofstream(folder / "a.png", std::ios::binary) << *png;
  // FFmpeg reads a picture as a video with one of them.
  const ReadVideo read = ReadVideoFile(folder / "a.png");
  ASSERT_EQ(read.pictures.size(), 1U);
  ASSERT_EQ(read.pictures[0].width, 131);
  ASSERT_EQ(read.pictures[0].height, 77);
  for (int y = 0; y < 77; ++y) {
    for (int x = 0; x < 131; ++x) {
      const uint8_t* const pixel =
          picture.pixels.get() + y * picture.stride + x * 4;
      const uint32_t color = pixel[2] << 16 | pixel[1] << 8 | pixel[0];
      ASSERT_EQ(read.pictures[0].ColorAt(x, y), color) << x << ", " << y;
    }
  }
  EXPECT_TRUE(EncodePng(PaintAtTheEnd(0x123456, 33, 5)));
}

TEST(RecorderPngTest, MakesNoFileOfNoPicture) {
  EXPECT_FALSE(EncodePng(Picture{}));
}

TEST(RecorderPngTest, HashesAsSha256) {
  EXPECT_EQ(Hash("abc"),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(RecorderPngTest, HashesOnlyThePixels) {
  // The same picture, once with bytes between its rows.
  EXPECT_EQ(HashPixels(Paint(0x123456, 10, 10)),
            HashPixels(PaintAtTheEnd(0x123456, 10, 10)));
  // The fourth byte of a pixel is not part of the picture.
  const auto pixels = std::make_shared<std::vector<uint8_t>>(
      std::vector<uint8_t>{1, 2, 3, 0, 4, 5, 6, 7});
  const std::shared_ptr<const uint8_t> two(pixels, pixels->data());
  const auto others = std::make_shared<std::vector<uint8_t>>(
      std::vector<uint8_t>{1, 2, 3, 9, 4, 5, 6, 8});
  const std::shared_ptr<const uint8_t> same(others, others->data());
  EXPECT_EQ(HashPixels({two, 2, 1, 8}), HashPixels({same, 2, 1, 8}));
  EXPECT_NE(HashPixels(Paint(0x123456, 10, 10)),
            HashPixels(Paint(0x123457, 10, 10)));
  EXPECT_NE(HashPixels(Paint(0x123456, 10, 10)),
            HashPixels(Paint(0x123456, 20, 5)));
}

}  // namespace
}  // namespace t1000::recorder
