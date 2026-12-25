// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_READ_PNG_H_
#define T1000_TESTS_READ_PNG_H_

#include <png.h>

#include <cstdint>
#include <vector>

#include "feed/compose.h"

namespace t1000 {

// An empty image if |file| is no complete PNG.
inline Image ReadPng(const std::vector<uint8_t>& file) {
  png_image png{};
  png.version = PNG_IMAGE_VERSION;
  if (!png_image_begin_read_from_memory(&png, file.data(), file.size())) {
    return {};
  }
  png.format = PNG_FORMAT_BGRA;
  Image image;
  image.width = static_cast<int>(png.width);
  image.height = static_cast<int>(png.height);
  image.pixels.resize(PNG_IMAGE_SIZE(png));
  if (!png_image_finish_read(&png, nullptr, image.pixels.data(), 0, nullptr)) {
    return {};
  }
  return image;
}

}  // namespace t1000

#endif  // T1000_TESTS_READ_PNG_H_
