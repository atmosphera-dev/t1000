// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "alloy/abi_check.h"

#include <gtest/gtest.h>

namespace t1000 {
namespace {

TEST(AbiMatchesTest, ComparesHashes) {
  EXPECT_TRUE(AbiMatches("abc", "abc"));
  EXPECT_FALSE(AbiMatches("abc", "abd"));
  EXPECT_FALSE(AbiMatches("abc", "abcd"));
}

TEST(AbiMatchesTest, NullNeverMatches) {
  EXPECT_FALSE(AbiMatches(nullptr, "abc"));
  EXPECT_FALSE(AbiMatches("abc", nullptr));
  EXPECT_FALSE(AbiMatches(nullptr, nullptr));
}

TEST(MakeAbiStatusTest, KeepsBothHashes) {
  const AbiStatus abi = MakeAbiStatus("aaa", "bbb");
  EXPECT_FALSE(abi.matches);
  EXPECT_EQ(abi.actual, "aaa");
  EXPECT_EQ(abi.expected, "bbb");
}

TEST(AbiMismatchMessageTest, NamesBothHashes) {
  const std::string message = AbiMismatchMessage(MakeAbiStatus("aaa", "bbb"));
  EXPECT_NE(message.find("aaa"), std::string::npos);
  EXPECT_NE(message.find("bbb"), std::string::npos);
}

TEST(AbiMismatchMessageTest, SaysWhenTheLibraryReportsNoHash) {
  const std::string message = AbiMismatchMessage(MakeAbiStatus(nullptr, "bbb"));
  EXPECT_NE(message.find("(none)"), std::string::npos);
}

TEST(CheckAlloyAbiTest, MatchesThePinnedSdk) {
  const AbiStatus abi = CheckAlloyAbi();
  EXPECT_TRUE(abi.matches) << AbiMismatchMessage(abi);
  EXPECT_FALSE(abi.expected.empty());
}

}  // namespace
}  // namespace t1000
