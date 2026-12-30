// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "feed/encode.h"

#include <gtest/gtest.h>
#include <turbojpeg.h>

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "read_png.h"

namespace t1000 {
namespace {

using Bytes = std::vector<uint8_t>;

// Every pixel has a color of its own. The odd width needs unaligned rows.
Image Colorful() {
  Image image;
  image.width = 101;
  image.height = 67;
  for (int y = 0; y < image.height; ++y) {
    for (int x = 0; x < image.width; ++x) {
      for (const int part : {x * 2, y * 3, (x + y) % 256, 255}) {
        image.pixels.push_back(static_cast<uint8_t>(part));
      }
    }
  }
  return image;
}

TEST(EncodePngTest, KeepsEveryColor) {
  const Image image = Colorful();
  const Image read = ReadPng(EncodePng(image));
  EXPECT_EQ(read.width, image.width);
  EXPECT_EQ(read.height, image.height);
  EXPECT_EQ(read.pixels, image.pixels);
}

TEST(EncodePngTest, PutsTransparentPagesOnWhite) {
  Image image;
  image.width = 3;
  image.height = 1;
  image.pixels = {0, 0, 0, 0, 0, 0, 128, 128, 1, 2, 3, 255};
  EXPECT_EQ(ReadPng(EncodePng(image)).pixels,
            (Bytes{255, 255, 255, 255, 127, 127, 255, 255, 1, 2, 3, 255}));
}

TEST(EncodeJpegTest, KeepsTheSizeAndNearlyTheColors) {
  Image image;
  image.width = 101;
  image.height = 67;
  for (int i = 0; i < image.width * image.height; ++i) {
    for (const int part : {220, 80, 40, 255}) {
      image.pixels.push_back(static_cast<uint8_t>(part));
    }
  }
  const Bytes file = EncodeJpeg(image, 90);
  const std::unique_ptr<void, decltype(&tjDestroy)> decoder(tjInitDecompress(),
                                                            &tjDestroy);
  int width = 0;
  int height = 0;
  int sampling = 0;
  int space = 0;
  ASSERT_EQ(tjDecompressHeader3(decoder.get(), file.data(), file.size(), &width,
                                &height, &sampling, &space),
            0);
  EXPECT_EQ(width, 101);
  EXPECT_EQ(height, 67);
  Bytes colors(size_t{4} * width * height);
  ASSERT_EQ(tjDecompress2(decoder.get(), file.data(), file.size(),
                          colors.data(), width, 0, height, TJPF_BGRA, 0),
            0);
  for (size_t i = 0; i < colors.size(); ++i) {
    ASSERT_LE(std::abs(colors[i] - image.pixels[i]), 3) << i;
  }
}

// Opaque pixels are packed as they are, others are put on white before.
TEST(EncodeJpegTest, ShowsTheSameWithOrWithoutACopy) {
  Image opaque = Colorful();
  Image transparent = opaque;
  const size_t pixel = size_t{4} * (30 * opaque.width + 40);
  for (size_t part = 0; part < 4; ++part) {
    opaque.pixels[pixel + part] = 255;
    transparent.pixels[pixel + part] = 0;
  }
  const Bytes file = EncodeJpeg(opaque);
  ASSERT_FALSE(file.empty());
  EXPECT_EQ(EncodeJpeg(transparent), file);
}

TEST(EncodeJpegTest, LeavesOutTheSpaceBetweenRows) {
  const Image image = Colorful();
  const size_t row = size_t{4} * image.width;
  const size_t stride = row + 12;
  Bytes spaced(stride * image.height, 77);
  for (size_t y = 0; y < size_t(image.height); ++y) {
    std::copy_n(image.pixels.begin() + long(row * y), row,
                spaced.begin() + long(stride * y));
  }
  EXPECT_EQ(EncodeJpeg({spaced.data(), image.width, image.height, stride}),
            EncodeJpeg(image));
  EXPECT_TRUE(
      EncodeJpeg({spaced.data(), image.width, image.height, row - 1}).empty());
  EXPECT_TRUE(EncodeJpeg({nullptr, image.width, image.height, row}).empty());
}

TEST(EncodeJpegTest, IsSmallerWithLessQuality) {
  const Image image = Colorful();
  const size_t good = EncodeJpeg(image, 95).size();
  const size_t bad = EncodeJpeg(image, 20).size();
  EXPECT_GT(bad, 0u);
  EXPECT_LT(bad, good);
  EXPECT_GT(EncodeJpeg(image, 1000).size(), good) << "taken as 100";
}

TEST(EncodeWebpTest, MakesAFileIfItCan) {
  const std::vector<uint8_t> file = EncodeWebp(Colorful());
  if (!CanEncodeWebp()) {
    EXPECT_TRUE(file.empty());
    return;
  }
  ASSERT_GT(file.size(), 30u);
  const std::string start(file.begin(), file.begin() + 16);
  EXPECT_EQ(start.substr(0, 4) + start.substr(8), "RIFFWEBPVP8 ");
  // The size, as the format has it for a lossy picture.
  EXPECT_EQ(file[26] | (file[27] & 0x3f) << 8, Colorful().width);
  EXPECT_EQ(file[28] | (file[29] & 0x3f) << 8, Colorful().height);
  EXPECT_LT(EncodeWebp(Colorful(), 5).size(),
            EncodeWebp(Colorful(), 95).size());
}

TEST(EncodeTest, MakesNoFileOfWhatIsNoImage) {
  EXPECT_TRUE(EncodePng(Image()).empty());
  EXPECT_TRUE(EncodeJpeg(Image()).empty());
  Image cut = Colorful();
  cut.pixels.pop_back();
  EXPECT_TRUE(EncodePng(cut).empty());
  EXPECT_TRUE(EncodeJpeg(cut).empty());
  EXPECT_TRUE(EncodeWebp(cut).empty());
}

}  // namespace
}  // namespace t1000
