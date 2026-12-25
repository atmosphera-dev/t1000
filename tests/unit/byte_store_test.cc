// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "files/byte_store.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace t1000 {
namespace {

constexpr uint64_t kBlock = ByteStore::kBlock;
constexpr uint64_t kAll = ~uint64_t{0};

// Differs from block to block.
std::string SomeBytes(uint64_t size) {
  std::string bytes(size, '\0');
  for (uint64_t i = 0; i < size; ++i) {
    bytes[i] = static_cast<char>(i % 251);
  }
  return bytes;
}

TEST(ByteStoreTest, StartsEmpty) {
  const ByteStore store;
  EXPECT_EQ(store.size(), 0u);
  EXPECT_EQ(store.Read(0, kAll), "");
}

TEST(ByteStoreTest, KeepsWhatArrivesInPieces) {
  const std::string bytes = SomeBytes(2 * kBlock + 1234);
  ByteStore store;
  constexpr uint64_t kPiece = 300'007;
  for (uint64_t offset = 0; offset < bytes.size(); offset += kPiece) {
    store.Write(offset, std::string_view(bytes).substr(offset, kPiece));
  }
  EXPECT_EQ(store.size(), bytes.size());
  EXPECT_TRUE(store.Read(0, kAll) == bytes);
}

TEST(ByteStoreTest, WritesAcrossSeveralBlocksAtOnce) {
  const std::string bytes = SomeBytes(3 * kBlock);
  ByteStore store;
  store.Write(0, bytes);
  EXPECT_TRUE(store.Read(0, kAll) == bytes);
}

TEST(ByteStoreTest, ReadsAnyPart) {
  const std::string bytes = SomeBytes(2 * kBlock + 10);
  ByteStore store;
  store.Write(0, bytes);
  EXPECT_EQ(store.Read(kBlock - 3, 6), bytes.substr(kBlock - 3, 6));
  EXPECT_EQ(store.Read(kBlock, 1), bytes.substr(kBlock, 1));
  EXPECT_EQ(store.Read(bytes.size() - 2, 100), bytes.substr(bytes.size() - 2));
  EXPECT_EQ(store.Read(bytes.size(), 1), "");
  EXPECT_EQ(store.Read(kAll, kAll), "");
}

TEST(ByteStoreTest, OverwritesWithoutGrowing) {
  ByteStore store;
  store.Write(0, "hello world");
  store.Write(6, "W");
  EXPECT_EQ(store.Read(0, kAll), "hello World");
}

TEST(ByteStoreTest, FillsAGapWithZeros) {
  ByteStore store;
  store.Write(0, "ab");
  store.Write(kBlock + 1, "c");
  EXPECT_EQ(store.size(), kBlock + 2);
  EXPECT_TRUE(store.Read(0, kAll) ==
              "ab" + std::string(kBlock - 1, '\0') + "c");
}

TEST(ByteStoreTest, ForgetsWhatIsCutOff) {
  ByteStore store;
  store.Write(0, SomeBytes(kBlock + 5));
  store.Resize(2);
  EXPECT_EQ(store.Read(0, kAll), SomeBytes(2));
  store.Resize(4);
  EXPECT_EQ(store.Read(0, kAll), SomeBytes(2) + std::string(2, '\0'));
  store.Resize(0);
  EXPECT_EQ(store.size(), 0u);
}

}  // namespace
}  // namespace t1000
