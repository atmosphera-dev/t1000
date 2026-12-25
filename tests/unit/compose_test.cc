// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "feed/compose.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <vector>

namespace t1000 {
namespace {

using Pixel = std::vector<uint8_t>;

// A picture of one color, with two unused bytes after each row.
std::shared_ptr<const Picture> Plain(int width,
                                     int height,
                                     const Pixel& color,
                                     double scale = 1) {
  PictureInfo info;
  info.width = width;
  info.height = height;
  info.stride = static_cast<size_t>(width) * 4 + 2;
  info.scale = scale;
  PicturePool pool("t-1");
  return pool.Copy(info, [&](uint8_t* pixels, size_t size) {
    std::fill_n(pixels, size, uint8_t{99});
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        std::copy(color.begin(), color.end(),
                  pixels + info.stride * y + size_t{4} * x);
      }
    }
    return true;
  });
}

Pixel At(const Image& image, int x, int y) {
  const auto begin = image.pixels.begin() + 4 * (y * image.width + x);
  return Pixel(begin, begin + 4);
}

const Pixel kPage{10, 20, 30, 255};
const Pixel kList{40, 50, 60, 255};

// How many pixels show the list.
int64_t CountList(const Image& image) {
  int64_t count = 0;
  for (int y = 0; y < image.height; ++y) {
    for (int x = 0; x < image.width; ++x) {
      count += At(image, x, y) == kList;
    }
  }
  return count;
}

TEST(ComposeTest, CopiesThePage) {
  FeedPicture picture;
  picture.page = Plain(5, 3, kPage);
  const Image image = Compose(picture);
  EXPECT_EQ(image.width, 5);
  EXPECT_EQ(image.height, 3);
  ASSERT_EQ(image.pixels.size(), 60u);
  EXPECT_EQ(At(image, 0, 0), kPage);
  EXPECT_EQ(At(image, 4, 2), kPage);
}

TEST(ComposeTest, DrawsTheListWhereItIs) {
  FeedPicture picture;
  picture.page = Plain(10, 10, kPage);
  picture.drop_down = Plain(3, 2, kList);
  picture.drop_down_bounds = {4, 5, 3, 2};
  const Image image = Compose(picture);
  EXPECT_EQ(CountList(image), 6);
  EXPECT_EQ(At(image, 4, 5), kList);
  EXPECT_EQ(At(image, 6, 6), kList);
}

TEST(ComposeTest, PlacesTheListByTheScale) {
  FeedPicture picture;
  picture.page = Plain(20, 20, kPage, 1.5);
  picture.drop_down = Plain(3, 3, kList, 1.5);
  picture.drop_down_bounds = {4, 6, 2, 2};
  const Image image = Compose(picture);
  EXPECT_EQ(CountList(image), 9);
  EXPECT_EQ(At(image, 6, 9), kList);
  EXPECT_EQ(At(image, 8, 11), kList);
}

TEST(ComposeTest, CutsOffWhatSticksOut) {
  FeedPicture picture;
  picture.page = Plain(10, 10, kPage);
  picture.drop_down = Plain(4, 4, kList);
  picture.drop_down_bounds = {8, -1, 4, 4};
  Image image = Compose(picture);
  EXPECT_EQ(CountList(image), 6);
  EXPECT_EQ(At(image, 9, 2), kList);
  picture.drop_down_bounds = {-3, 9, 4, 4};
  image = Compose(picture);
  EXPECT_EQ(CountList(image), 1);
  EXPECT_EQ(At(image, 0, 9), kList);
  for (const ViewRect outside : {ViewRect{10, 0, 4, 4}, ViewRect{0, -4, 4, 4},
                                 ViewRect{2000000000, 2000000000, 4, 4}}) {
    picture.drop_down_bounds = outside;
    EXPECT_EQ(CountList(Compose(picture)), 0);
  }
  picture.drop_down = Plain(30, 30, kList);
  picture.drop_down_bounds = {-5, -5, 30, 30};
  EXPECT_EQ(CountList(Compose(picture)), 100);
}

TEST(ComposeTest, ShowsThePageThroughAList) {
  FeedPicture picture;
  picture.page = Plain(1, 1, {200, 100, 0, 255});
  picture.drop_down = Plain(1, 1, {0, 0, 128, 128});
  EXPECT_EQ(At(Compose(picture), 0, 0), (Pixel{100, 50, 128, 255}));
  picture.drop_down = Plain(1, 1, {0, 0, 0, 0});
  EXPECT_EQ(At(Compose(picture), 0, 0), (Pixel{200, 100, 0, 255}));
}

}  // namespace
}  // namespace t1000
