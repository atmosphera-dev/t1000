// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_FRAMES_H_
#define T1000_API_FRAMES_H_

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace t1000 {

// Messages on a stream of bytes: each has its length in front, in 4 bytes, the
// most significant first.

inline constexpr size_t kFrameHeaderSize = 4;

// |size| must fit into 4 bytes.
std::array<char, kFrameHeaderSize> FrameHeader(size_t size);

// Finds the messages in what comes in.
class FrameReader {
 public:
  void Add(std::string_view bytes) { bytes_ += bytes; }

  // The next message, or nothing if it is not complete.
  std::optional<std::string> Take();

  // Whether the next message says that it is longer than |limit|. It then must
  // not be waited for.
  bool IsNextLongerThan(size_t limit) const;

 private:
  // Nothing if the header is not complete.
  std::optional<size_t> NextSize() const;

  std::string bytes_;  // Those before |start_| have been taken.
  size_t start_ = 0;
};

}  // namespace t1000

#endif  // T1000_API_FRAMES_H_
