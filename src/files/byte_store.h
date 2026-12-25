// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_FILES_BYTE_STORE_H_
#define T1000_FILES_BYTE_STORE_H_

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace t1000 {

// Bytes in memory that can grow to a large size without ever being copied as a
// whole.
class ByteStore {
 public:
  static constexpr uint64_t kBlock = 1 << 20;

  uint64_t size() const { return size_; }

  // Fills what is new with zeros.
  void Resize(uint64_t size);
  // Grows as needed. |offset| plus the size of |bytes| must not overflow.
  void Write(uint64_t offset, std::string_view bytes);
  // As much of the range as there is.
  std::string Read(uint64_t offset, uint64_t size) const;

 private:
  std::vector<std::string> blocks_;  // All full but the last.
  uint64_t size_ = 0;
};

}  // namespace t1000

#endif  // T1000_FILES_BYTE_STORE_H_
