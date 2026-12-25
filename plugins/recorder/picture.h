// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_PICTURE_H_
#define T1000_RECORDER_PICTURE_H_

#include <cstdint>
#include <memory>

namespace t1000::recorder {

// What a page looked like. The pixels must not change while anybody holds them.
struct Picture {
  // Rows from the top, 4 bytes for each pixel: blue, green, red and one that is
  // ignored.
  std::shared_ptr<const uint8_t> pixels;
  int width = 0;
  int height = 0;
  int stride = 0;  // Bytes from one row to the next.
};

// False for a picture without pixels or with a size that cannot be.
bool IsUsable(const Picture& picture);

// Copies the pixels to rows that are |stride| bytes apart. If there is room for
// one more in a row, the last is there twice: an odd width has no pair for it.
void CopyPixels(const Picture& picture, uint8_t* to, int stride);

// A grey picture that says "Not recorded".
Picture DrawNotRecorded(int width, int height);

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_PICTURE_H_
