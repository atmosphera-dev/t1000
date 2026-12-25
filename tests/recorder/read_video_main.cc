// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// t1000_read_video FILE: prints a line for each picture of a video: its time in
// milliseconds, and "page" or "not-recorded". For tests that cannot use FFmpeg.
#include <algorithm>
#include <iostream>

#include "read_video.h"
#include "samples.h"

namespace t1000::recorder {
namespace {

// How many pixels are about the same as in the picture that says so.
bool SaysNotRecorded(const ReadPicture& picture) {
  const Picture expected = DrawNotRecorded(picture.width, picture.height);
  int same = 0;
  for (int y = 0; y < picture.height; ++y) {
    for (int x = 0; x < picture.width; ++x) {
      const uint8_t* const pixel =
          expected.pixels.get() + y * expected.stride + x * 4;
      const uint32_t color = pixel[2] << 16 | pixel[1] << 8 | pixel[0];
      same += Difference(picture.ColorAt(x, y), color) < 40;
    }
  }
  return same > picture.width * picture.height * 0.98;
}

}  // namespace
}  // namespace t1000::recorder

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: t1000_read_video FILE\n";
    return 2;
  }
  const auto video = t1000::recorder::ReadVideoFile(argv[1]);
  for (const auto& picture : video.pictures) {
    std::cout << picture.ms << " "
              << (t1000::recorder::SaysNotRecorded(picture) ? "not-recorded"
                                                            : "page")
              << "\n";
  }
  return video.opened ? 0 : 1;
}
