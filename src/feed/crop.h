// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_FEED_CROP_H_
#define T1000_FEED_CROP_H_

#include "feed/compose.h"

namespace t1000 {

// The part of |image| that lies in this rectangle, which may stick out of it.
// Empty if no part does.
Image Crop(const Image& image, int x, int y, int width, int height);

// |image| made smaller, if need be, so that neither side is longer than
// |max_side|, which must be at least 1. Every new pixel is the average of those
// it covers.
Image Shrink(Image image, int max_side);

}  // namespace t1000

#endif  // T1000_FEED_CROP_H_
