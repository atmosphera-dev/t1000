// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_FEED_ENCODE_H_
#define T1000_FEED_ENCODE_H_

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

inline constexpr int kDefaultWebpQuality = 80;

// WebP is not in every build. Without it EncodeWebp() returns nothing.
bool CanEncodeWebp();
// Made for speed: about as large as a JPEG of the default quality, or smaller.
std::vector<uint8_t> EncodeWebp(const Image& image,
                                int quality = kDefaultWebpQuality);

}  // namespace t1000

#endif  // T1000_FEED_ENCODE_H_
