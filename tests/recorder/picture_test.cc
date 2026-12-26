// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "picture.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "samples.h"

namespace t1000::recorder {
namespace {

// Each pixel that is lighter than the first, as '#'.
std::string Sketch(const Picture& picture) {
  std::string sketch;
  for (int y = 0; y < picture.height; ++y) {
    std::string row;
    for (int x = 0; x < picture.width; ++x) {
      const uint8_t pixel = picture.pixels.get()[y * picture.stride + x * 4];
      row += pixel > picture.pixels.get()[0] ? '#' : ' ';
    }
    row.erase(row.find_last_not_of(' ') + 1);
    sketch += row + "\n";
  }
  return sketch;
}

TEST(RecorderPictureTest, SaysNotRecorded) {
  EXPECT_EQ(Sketch(DrawNotRecorded(71, 9)), R"(
 #   #        #                                          #           #
 ##  #        #                                          #           #
 # # #  ###  ###       # ##   ###   ###   ###  # ##   ## #  ###   ## #
 #  ## #   #  #        ##  # #   # #   # #   # ##  # #  ## #   # #  ##
 #   # #   #  #        #     ##### #     #   # #     #   # ##### #   #
 #   # #   #  #  #     #     #     #   # #   # #     #   # #     #   #
 #   #  ###    ##      #      ###   ###   ###  #      ####  ###   ####

)");
}

TEST(RecorderPictureTest, SaysItLargerInALargerPicture) {
  const Picture picture = DrawNotRecorded(1280, 800);
  EXPECT_TRUE(IsUsable(picture));
  const std::string sketch = Sketch(picture);
  // 9 times as large: the first row of the "N", which is 9 pixels wide.
  const size_t first = sketch.find('#');
  EXPECT_EQ(sketch.substr(first, 10), "######### ");
}

TEST(RecorderPictureTest, FitsIntoATinyPicture) {
  EXPECT_TRUE(IsUsable(DrawNotRecorded(1, 1)));
  EXPECT_TRUE(IsUsable(DrawNotRecorded(20, 3)));
}

TEST(RecorderPictureTest, CopiesPixelsAndTheLastOfEachRowAgain) {
  const Picture picture = PaintAtTheEnd(0x112233, 3, 2);
  std::vector<uint8_t> copy(2 * 20, 0);
  CopyPixels(picture, copy.data(), 20);
  const std::string pixel = "\x33\x22\x11\xff";
  const std::string row = pixel + pixel + pixel + pixel + std::string(4, '\0');
  EXPECT_EQ(std::string(copy.begin(), copy.end()), row + row);
  copy.assign(2 * 12, 0);
  CopyPixels(picture, copy.data(), 12);
  EXPECT_EQ(std::string(copy.begin(), copy.end()),
            pixel + pixel + pixel + pixel + pixel + pixel);
}

// One row of pixels.
Picture Row(std::vector<uint8_t> bytes) {
  const auto kept = std::make_shared<std::vector<uint8_t>>(std::move(bytes));
  const int width = static_cast<int>(kept->size() / 4);
  return {{kept, kept->data()}, width, 1, width * 4};
}

std::vector<uint8_t> Copied(const Picture& picture) {
  std::vector<uint8_t> copy(static_cast<size_t>(picture.width) * 4 *
                            picture.height);
  CopyPixels(picture, copy.data(), picture.width * 4);
  return copy;
}

TEST(RecorderPictureTest, ShowsWhatIsTransparentOnWhite) {
  EXPECT_EQ(Copied(Row({0, 0, 0, 0, 10, 20, 30, 255, 10, 20, 100, 155})),
            (std::vector<uint8_t>{255, 255, 255, 255, 10, 20, 30, 255, 110, 120,
                                  200, 255}));
}

TEST(RecorderPictureTest, DrawsAListOverAPage) {
  const Picture page = Row({9, 9, 9, 255, 9, 9, 9, 255, 9, 9, 9, 255});
  const Picture list = Row({1, 2, 3, 255, 100, 100, 100, 155});
  const auto drawn = [&](int x, int y) {
    return Copied(DrawOver(page, list, x, y));
  };
  EXPECT_EQ(drawn(1, 0), (std::vector<uint8_t>{9, 9, 9, 255, 1, 2, 3, 255, 104,
                                               104, 104, 255}));
  // It may stick out, or be somewhere else altogether.
  EXPECT_EQ(drawn(-1, 0), (std::vector<uint8_t>{104, 104, 104, 255, 9, 9, 9,
                                                255, 9, 9, 9, 255}));
  EXPECT_EQ(drawn(2, 0),
            (std::vector<uint8_t>{9, 9, 9, 255, 9, 9, 9, 255, 1, 2, 3, 255}));
  for (const auto& [x, y] :
       {std::pair(5, 0), std::pair(0, 1), std::pair(0, -1), std::pair(-9, 0)}) {
    EXPECT_EQ(drawn(x, y), Copied(page));
  }
}

TEST(RecorderPictureTest, KnowsWhatIsNoPicture) {
  EXPECT_TRUE(IsUsable(Paint(0, 1, 1)));
  EXPECT_FALSE(IsUsable(Picture{}));
  Picture picture = Paint(0, 10, 10);
  picture.stride = 39;
  EXPECT_FALSE(IsUsable(picture));
  picture = Paint(0, 10, 10);
  picture.height = 0;
  EXPECT_FALSE(IsUsable(picture));
  picture.height = 16385;
  EXPECT_FALSE(IsUsable(picture));
}

}  // namespace
}  // namespace t1000::recorder
