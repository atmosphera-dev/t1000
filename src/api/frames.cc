// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/frames.h"

#include <cstdint>

namespace t1000 {

std::array<char, kFrameHeaderSize> FrameHeader(size_t size) {
  std::array<char, kFrameHeaderSize> header;
  for (size_t i = 0; i < header.size(); ++i) {
    header[i] = static_cast<char>(size >> (8 * (header.size() - 1 - i)));
  }
  return header;
}

std::optional<std::string> FrameReader::Take() {
  const auto size = NextSize();
  if (!size || bytes_.size() - start_ - kFrameHeaderSize < *size) {
    // What is left is only moved once for each time more is needed.
    bytes_.erase(0, start_);
    start_ = 0;
    return std::nullopt;
  }
  std::string message = bytes_.substr(start_ + kFrameHeaderSize, *size);
  start_ += kFrameHeaderSize + *size;
  return message;
}

bool FrameReader::IsNextLongerThan(size_t limit) const {
  const auto size = NextSize();
  return size && *size > limit;
}

std::optional<size_t> FrameReader::NextSize() const {
  if (bytes_.size() - start_ < kFrameHeaderSize) {
    return std::nullopt;
  }
  size_t size = 0;
  for (size_t i = 0; i < kFrameHeaderSize; ++i) {
    size = size << 8 | static_cast<uint8_t>(bytes_[start_ + i]);
  }
  return size;
}

}  // namespace t1000
