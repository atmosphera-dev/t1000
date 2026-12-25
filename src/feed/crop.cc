// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "feed/crop.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace t1000 {
namespace {

constexpr size_t kChannels = 4;

const uint8_t* PixelAt(const Image& image, int x, int y) {
  return image.pixels.data() +
         (static_cast<size_t>(y) * image.width + x) * kChannels;
}

// Where the new pixel |index| of |count| starts in a side of |size| pixels.
int StartOf(int index, int count, int size) {
  return static_cast<int>(int64_t{index} * size / count);
}

int ShrinkSide(int side, int longest, int max_side) {
  return std::max(1, static_cast<int>(int64_t{side} * max_side / longest));
}

void AddAverage(const Image& image,
                int left,
                int top,
                int right,
                int bottom,
                std::vector<uint8_t>& pixels) {
  std::array<uint64_t, kChannels> sums{};
  for (int y = top; y < bottom; ++y) {
    const uint8_t* pixel = PixelAt(image, left, y);
    for (int x = left; x < right; ++x) {
      for (uint64_t& sum : sums) {
        sum += *pixel++;
      }
    }
  }
  const uint64_t count = uint64_t(right - left) * (bottom - top);
  for (const uint64_t sum : sums) {
    pixels.push_back(static_cast<uint8_t>((sum + count / 2) / count));
  }
}

}  // namespace

Image Crop(const Image& image, int x, int y, int width, int height) {
  const int64_t right = std::min<int64_t>(int64_t{x} + width, image.width);
  const int64_t bottom = std::min<int64_t>(int64_t{y} + height, image.height);
  x = std::max(x, 0);
  y = std::max(y, 0);
  Image part;
  if (right <= x || bottom <= y) {
    return part;
  }
  part.width = static_cast<int>(right - x);
  part.height = static_cast<int>(bottom - y);
  part.pixels.reserve(static_cast<size_t>(part.width) * part.height *
                      kChannels);
  for (int row = y; row < bottom; ++row) {
    const uint8_t* const start = PixelAt(image, x, row);
    part.pixels.insert(part.pixels.end(), start,
                       start + static_cast<size_t>(part.width) * kChannels);
  }
  return part;
}

Image Shrink(Image image, int max_side) {
  const int longest = std::max(image.width, image.height);
  if (longest <= max_side) {
    return image;
  }
  Image small;
  small.width = ShrinkSide(image.width, longest, max_side);
  small.height = ShrinkSide(image.height, longest, max_side);
  small.pixels.reserve(static_cast<size_t>(small.width) * small.height *
                       kChannels);
  for (int y = 0; y < small.height; ++y) {
    for (int x = 0; x < small.width; ++x) {
      AddAverage(image, StartOf(x, small.width, image.width),
                 StartOf(y, small.height, image.height),
                 StartOf(x + 1, small.width, image.width),
                 StartOf(y + 1, small.height, image.height), small.pixels);
    }
  }
  return small;
}

}  // namespace t1000
