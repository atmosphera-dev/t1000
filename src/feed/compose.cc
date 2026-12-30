// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "feed/compose.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace t1000 {
namespace {

// Nothing if the pixels are lost.
Image CopyOf(const Picture& picture) {
  const PictureInfo& info = picture.info();
  const uint8_t* const pixels = picture.pixels();
  Image image;
  if (!pixels) {
    return image;
  }
  image.width = info.width;
  image.height = info.height;
  const size_t row = size_t{4} * info.width;
  image.pixels.resize(row * info.height);
  for (int y = 0; y < info.height; ++y) {
    std::copy_n(pixels + info.stride * y, row, image.pixels.data() + row * y);
  }
  return image;
}

// Draws |count| pixels over others. The colors contain their alpha.
void DrawOver(const uint8_t* from, uint8_t* to, int64_t count) {
  for (int64_t pixel = 0; pixel < count; ++pixel, from += 4, to += 4) {
    const int see_through = 255 - from[3];
    for (int part = 0; part < 4; ++part) {
      const int below = (to[part] * see_through + 127) / 255;
      to[part] = static_cast<uint8_t>(std::min(from[part] + below, 255));
    }
  }
}

// The pixels of a line of |length| at |offset| that lie on one of |available|.
struct Span {
  int64_t begin;
  int64_t end;
};

Span Clip(int64_t offset, int64_t length, int64_t available) {
  const int64_t begin = std::clamp<int64_t>(-offset, 0, length);
  return {begin, std::clamp<int64_t>(available - offset, begin, length)};
}

// False if the pixels are lost.
bool DrawAt(int64_t x, int64_t y, const Picture& picture, Image& image) {
  const PictureInfo& info = picture.info();
  const uint8_t* const pixels = picture.pixels();
  if (!pixels) {
    return false;
  }
  const Span columns = Clip(x, info.width, image.width);
  const Span rows = Clip(y, info.height, image.height);
  if (columns.begin == columns.end) {
    return true;
  }
  for (int64_t row = rows.begin; row < rows.end; ++row) {
    DrawOver(
        pixels + info.stride * row + 4 * columns.begin,
        image.pixels.data() + 4 * ((y + row) * image.width + x + columns.begin),
        columns.end - columns.begin);
  }
  return true;
}

}  // namespace

Image Compose(const FeedPicture& picture) {
  Image image = CopyOf(*picture.page);
  if (picture.drop_down && !image.pixels.empty()) {
    const double scale = picture.page->info().scale;
    if (!DrawAt(std::llround(picture.drop_down_bounds.x * scale),
                std::llround(picture.drop_down_bounds.y * scale),
                *picture.drop_down, image)) {
      return Image();
    }
  }
  return image;
}

}  // namespace t1000
