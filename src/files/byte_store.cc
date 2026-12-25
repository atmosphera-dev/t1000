// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "files/byte_store.h"

#include <algorithm>

namespace t1000 {

void ByteStore::Resize(uint64_t size) {
  blocks_.resize((size + kBlock - 1) / kBlock);
  for (uint64_t i = std::min(size, size_) / kBlock; i < blocks_.size(); ++i) {
    blocks_[i].resize(std::min(kBlock, size - i * kBlock));
  }
  size_ = size;
}

void ByteStore::Write(uint64_t offset, std::string_view bytes) {
  Resize(std::max(size_, offset + bytes.size()));
  while (!bytes.empty()) {
    const uint64_t start = offset % kBlock;
    const uint64_t count = std::min<uint64_t>(kBlock - start, bytes.size());
    blocks_[offset / kBlock].replace(start, count, bytes.substr(0, count));
    bytes.remove_prefix(count);
    offset += count;
  }
}

std::string ByteStore::Read(uint64_t offset, uint64_t size) const {
  std::string bytes;
  if (offset >= size_) {
    return bytes;
  }
  uint64_t left = std::min(size, size_ - offset);
  bytes.reserve(left);
  while (left > 0) {
    const uint64_t start = offset % kBlock;
    const uint64_t count = std::min(kBlock - start, left);
    bytes.append(blocks_[offset / kBlock], start, count);
    offset += count;
    left -= count;
  }
  return bytes;
}

}  // namespace t1000
