// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_FEED_ENCODE_H_
#define T1000_FEED_ENCODE_H_

#include <cstddef>
#include <cstdint>
#include <vector>

#include "feed/compose.h"

namespace t1000 {

inline constexpr int kDefaultJpegQuality = 85;

// The bytes of an image file, or none if that failed. Where the page is
// transparent, it lies on white. PNG keeps the colors exactly. |quality| is
// from 1 to 100.
std::vector<uint8_t> EncodePng(const Image& image);
std::vector<uint8_t> EncodeJpeg(const Image& image,
                                int quality = kDefaultJpegQuality);

// The same for pixels that somebody else has. Nothing is copied before they are
// packed if the page is opaque, as almost all are.
struct PixelRows {
  const uint8_t* pixels = nullptr;  // As in Picture. Null: there are none.
  int width = 0;
  int height = 0;
  size_t stride = 0;  // Bytes from one row to the next.
};
std::vector<uint8_t> EncodeJpeg(const PixelRows& rows,
                                int quality = kDefaultJpegQuality);

inline constexpr int kDefaultWebpQuality = 80;

// WebP is not in every build. Without it EncodeWebp() returns nothing.
bool CanEncodeWebp();
// Made for speed: about as large as a JPEG of the default quality, or smaller.
std::vector<uint8_t> EncodeWebp(const Image& image,
                                int quality = kDefaultWebpQuality);

}  // namespace t1000

#endif  // T1000_FEED_ENCODE_H_
