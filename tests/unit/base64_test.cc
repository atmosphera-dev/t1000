// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/base64.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace t1000 {
namespace {

TEST(Base64Test, GoesThereAndBack) {
  // From RFC 4648, section 10.
  const std::vector<std::pair<std::string, std::string>> pairs = {
      {"", ""},
      {"f", "Zg=="},
      {"fo", "Zm8="},
      {"foo", "Zm9v"},
      {"foob", "Zm9vYg=="},
      {"fooba", "Zm9vYmE="},
      {"foobar", "Zm9vYmFy"},
      {"\xfb\xff", "+/8="},
  };
  for (const auto& [bytes, text] : pairs) {
    EXPECT_EQ(ToBase64(bytes), text);
    EXPECT_EQ(FromBase64(text), bytes);
  }
  std::string all;
  for (int i = 0; i < 256; ++i) {
    all += static_cast<char>(i);
  }
  EXPECT_EQ(FromBase64(ToBase64(all)), all);
}

TEST(Base64Test, TakesWhatProgramsWrite) {
  EXPECT_EQ(FromBase64("Zm9v\r\nYmFy\n"), "foobar");
  EXPECT_EQ(FromBase64("Zg"), "f");
}

TEST(Base64Test, RefusesWhatIsNotBase64) {
  for (const char* text :
       {"Z", "Zm9vY", "Zg=", "Zg===", "Z===", "Zg==Zg==", "Zm-_", "data:"}) {
    EXPECT_EQ(FromBase64(text), std::nullopt) << text;
  }
}

}  // namespace
}  // namespace t1000
