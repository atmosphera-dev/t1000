// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_RECORDER_SAMPLES_H_
#define T1000_TESTS_RECORDER_SAMPLES_H_

#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include "picture.h"
#include "sound.h"

namespace t1000::recorder {

// A picture of one color, 0xRRGGBB. Its rows have some bytes between them, as a
// graphics buffer may.
inline Picture Paint(uint32_t color, int width = 64, int height = 48) {
  const int stride = width * 4 + 12;
  const auto pixels = std::make_shared<std::vector<uint8_t>>(
      static_cast<size_t>(stride) * height, 0x5a);
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      uint8_t* const pixel = pixels->data() + y * stride + x * 4;
      pixel[0] = color & 0xff;
      pixel[1] = color >> 8 & 0xff;
      pixel[2] = color >> 16 & 0xff;
      pixel[3] = 0xff;
    }
  }
  return {std::shared_ptr<const uint8_t>(pixels, pixels->data()), width, height,
          stride};
}

// The same with no memory after its last pixel: reading on would crash.
inline Picture PaintAtTheEnd(uint32_t color, int width, int height) {
  const size_t size = static_cast<size_t>(width) * height * 4;
  const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
  const size_t mapped = (size + page - 1) / page * page;
  void* const memory = mmap(nullptr, mapped + page, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (memory == MAP_FAILED ||
      mprotect(static_cast<uint8_t*>(memory) + mapped, page, PROT_NONE) != 0) {
    std::abort();
  }
  uint8_t* const pixels = static_cast<uint8_t*>(memory) + mapped - size;
  for (size_t i = 0; i < size; ++i) {
    pixels[i] = i % 4 == 3 ? 0xff : color >> 8 * (i % 4) & 0xff;
  }
  return {std::shared_ptr<const uint8_t>(
              pixels, [memory, mapped, page](
                          const uint8_t*) { munmap(memory, mapped + page); }),
          width, height, width * 4};
}

// A picture that no encoder can make small, another one for each |seed|.
inline Picture PaintNoise(uint32_t seed, int width, int height) {
  const auto pixels = std::make_shared<std::vector<uint8_t>>(
      static_cast<size_t>(width) * height * 4);
  uint32_t state = seed * 2654435761U + 1;
  for (uint8_t& byte : *pixels) {
    state = state * 1664525 + 1013904223;
    byte = state >> 24;
  }
  for (size_t alpha = 3; alpha < pixels->size(); alpha += 4) {
    (*pixels)[alpha] = 0xff;
  }
  return {std::shared_ptr<const uint8_t>(pixels, pixels->data()), width, height,
          width * 4};
}

// The largest difference in red, green or blue.
inline int Difference(uint32_t a, uint32_t b) {
  int largest = 0;
  for (const int shift : {0, 8, 16}) {
    largest = std::max(largest, std::abs(static_cast<int>(a >> shift & 0xff) -
                                         static_cast<int>(b >> shift & 0xff)));
  }
  return largest;
}

inline Sound Silence(int samples, int channels = 2) {
  return {channels,
          std::vector<float>(static_cast<size_t>(samples) * channels)};
}

// A tone of 1 kHz.
inline Sound Beep(int samples, int channels = 2) {
  Sound sound = Silence(samples, channels);
  for (size_t i = 0; i < sound.samples.size(); ++i) {
    const auto sample = static_cast<double>(i % samples);
    sound.samples[i] = static_cast<float>(
        0.5 * std::cos(2 * std::numbers::pi * 1000 * sample / kSoundRate));
  }
  return sound;
}

// A folder that is gone after the test.
class TemporaryFolder {
 public:
  TemporaryFolder() {
    path_ = (std::filesystem::temp_directory_path() / "recorder.XXXXXX");
    if (!mkdtemp(path_.data())) {
      std::abort();
    }
  }
  TemporaryFolder(const TemporaryFolder&) = delete;
  TemporaryFolder& operator=(const TemporaryFolder&) = delete;
  ~TemporaryFolder() { std::filesystem::remove_all(path_); }

  const std::string& path() const { return path_; }
  std::string operator/(const std::string& name) const {
    return path_ + "/" + name;
  }

 private:
  std::string path_;
};

}  // namespace t1000::recorder

#endif  // T1000_TESTS_RECORDER_SAMPLES_H_
