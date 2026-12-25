// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_RECORDER_READ_VIDEO_H_
#define T1000_TESTS_RECORDER_READ_VIDEO_H_

#include <cstdint>
#include <string>
#include <vector>

namespace t1000::recorder {

struct ReadPicture {
  int64_t ms = 0;
  int width = 0;
  int height = 0;
  std::vector<uint8_t> bgra;

  // 0xRRGGBB
  uint32_t ColorAt(int x, int y) const;
};

struct ReadSound {
  int64_t ms = 0;
  std::vector<float> left;
  std::vector<float> right;
};

struct ReadVideo {
  bool opened = false;
  std::string format;  // As the file calls itself: "webm" or "matroska".
  std::vector<std::string> codecs;
  int64_t duration_ms = 0;  // 0 if the file does not say.
  std::vector<ReadPicture> pictures;
  std::vector<ReadSound> sounds;
  // The times of all packets, in milliseconds, in the order they are in the
  // file.
  std::vector<int64_t> packets;

  std::vector<int64_t> Times() const;
  // When the left channel first is louder than |level|, or -1.
  double FindSoundMs(float level) const;
};

// Reads as much of a video file as can be read, with FFmpeg.
ReadVideo ReadVideoFile(const std::string& path);

}  // namespace t1000::recorder

#endif  // T1000_TESTS_RECORDER_READ_VIDEO_H_
