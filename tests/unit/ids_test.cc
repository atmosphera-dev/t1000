// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/ids.h"

#include <gtest/gtest.h>

#include <set>

namespace t1000 {
namespace {

TEST(FormatHandleTest, WritesEveryByteInHexadecimal) {
  EXPECT_EQ(
      FormatHandle("s-", {0x00, 0x01, 0x0f, 0x10, 0x7f, 0x80, 0xab, 0xff, 0xde,
                          0xad, 0xbe, 0xef, 0x12, 0x34, 0x56, 0x78}),
      "s-00010f107f80abffdeadbeef12345678");
}

TEST(NewHandleTest, SaysWhatItIsForAndHas128Bits) {
  EXPECT_TRUE(NewSessionHandle().starts_with("s-"));
  EXPECT_TRUE(NewTabHandle().starts_with("t-"));
  EXPECT_TRUE(NewPopupHandle().starts_with("p-"));
  EXPECT_EQ(NewSessionHandle().size(), 2u + 32u);
  EXPECT_EQ(NewTabHandle().size(), 2u + 32u);
  EXPECT_EQ(NewPopupHandle().size(), 2u + 32u);
}

TEST(NewHandleTest, NeverRepeats) {
  std::set<std::string> handles;
  for (int i = 0; i < 1000; ++i) {
    handles.insert(NewSessionHandle());
  }
  EXPECT_EQ(handles.size(), 1000u);
}

}  // namespace
}  // namespace t1000
