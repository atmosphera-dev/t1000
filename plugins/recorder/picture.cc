// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "picture.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <string_view>
#include <vector>

namespace t1000::recorder {
namespace {

constexpr int kMaxSide = 16384;  // What VP9 and its players take.

constexpr uint8_t kBackground = 0x60;
constexpr uint8_t kInk = 0xe0;

// "Not recorded", 7 rows. A font would be one more thing to depend on.
constexpr std::array<std::string_view, 7> kText = {
    "#...#........#..........................................#...........#",
    "##..#........#..........................................#...........#",
    "#.#.#..###..###.......#.##...###...###...###..#.##...##.#..###...##.#",
    "#..##.#...#..#........##..#.#...#.#...#.#...#.##..#.#..##.#...#.#..##",
    "#...#.#...#..#........#.....#####.#.....#...#.#.....#...#.#####.#...#",
    "#...#.#...#..#..#.....#.....#.....#...#.#...#.#.....#...#.#.....#...#",
    "#...#..###....##......#......###...###...###..#......####..###...####",
};

}  // namespace

bool IsUsable(const Picture& picture) {
  return picture.pixels && picture.width > 0 && picture.height > 0 &&
         picture.width <= kMaxSide && picture.height <= kMaxSide &&
         picture.stride >= picture.width * 4;
}

void CopyPixels(const Picture& picture, uint8_t* to, int stride) {
  const int size = picture.width * 4;
  for (int y = 0; y < picture.height; ++y) {
    const uint8_t* const from =
        picture.pixels.get() + static_cast<ptrdiff_t>(y) * picture.stride;
    uint8_t* const row = to + static_cast<ptrdiff_t>(y) * stride;
    for (int x = 0; x < size; x += 4) {
      const int white = 255 - from[x + 3];
      row[x] = static_cast<uint8_t>(std::min(from[x] + white, 255));
      row[x + 1] = static_cast<uint8_t>(std::min(from[x + 1] + white, 255));
      row[x + 2] = static_cast<uint8_t>(std::min(from[x + 2] + white, 255));
      row[x + 3] = 255;
    }
    if (stride >= size + 4) {
      std::memcpy(row + size, row + size - 4, 4);
    }
  }
}

Picture DrawOver(const Picture& page, const Picture& list, int x, int y) {
  const int stride = page.width * 4;
  const auto pixels = std::make_shared<std::vector<uint8_t>>(
      static_cast<size_t>(stride) * page.height);
  CopyPixels(page, pixels->data(), stride);
  for (int row = std::max(0, -y); row < std::min(list.height, page.height - y);
       ++row) {
    const uint8_t* const from =
        list.pixels.get() + static_cast<ptrdiff_t>(row) * list.stride;
    uint8_t* const to =
        pixels->data() + static_cast<ptrdiff_t>(y + row) * stride;
    for (int column = std::max(0, -x);
         column < std::min(list.width, page.width - x); ++column) {
      const uint8_t* const above = from + column * 4;
      uint8_t* const below = to + (x + column) * 4;
      for (int color = 0; color < 3; ++color) {
        const int seen = (below[color] * (255 - above[3]) + 127) / 255;
        below[color] = static_cast<uint8_t>(std::min(above[color] + seen, 255));
      }
    }
  }
  return {std::shared_ptr<const uint8_t>(pixels, pixels->data()), page.width,
          page.height, stride};
}

Picture DrawNotRecorded(int width, int height) {
  const auto pixels = std::make_shared<std::vector<uint8_t>>(
      static_cast<size_t>(width) * height * 4, kBackground);
  constexpr int kColumns = static_cast<int>(kText[0].size());
  constexpr int kRows = static_cast<int>(kText.size());
  // Half as wide as the picture, if that is possible.
  const int scale = std::max(1, width / (2 * kColumns));
  const int left = (width - kColumns * scale) / 2;
  const int top = (height - kRows * scale) / 2;
  for (int y = std::max(0, top); y < std::min(height, top + kRows * scale);
       ++y) {
    for (int x = std::max(0, left);
         x < std::min(width, left + kColumns * scale); ++x) {
      if (kText[(y - top) / scale][(x - left) / scale] == '#') {
        const size_t pixel = (static_cast<size_t>(y) * width + x) * 4;
        std::fill_n(pixels->begin() + pixel, 4, kInk);
      }
    }
  }
  for (size_t alpha = 3; alpha < pixels->size(); alpha += 4) {
    (*pixels)[alpha] = 0xff;
  }
  return {std::shared_ptr<const uint8_t>(pixels, pixels->data()), width, height,
          width * 4};
}

}  // namespace t1000::recorder
