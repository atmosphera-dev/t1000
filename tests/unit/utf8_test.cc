// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/utf8.h"

#include <gtest/gtest.h>

#include <string>

namespace t1000 {
namespace {

TEST(Utf8Test, TakesTextInAnyScript) {
  for (const std::string text :
       {"", "a b", "\u00e9\u20ac\U0001F600", "\u05e9",
        "\u007f\u0080\u07ff\u0800", "\ud7ff\ue000\uffff\U00010000\U0010ffff"}) {
    EXPECT_TRUE(IsUtf8(text)) << text;
  }
  EXPECT_TRUE(IsUtf8(std::string("a\0b", 3)));
}

TEST(Utf8Test, RefusesWhatIsNotText) {
  const std::string bad[] = {"\xff",
                             "\x80",
                             "a\xc3",         // Cut off.
                             "\xc0\xaf",      // Longer than needed.
                             "\xe0\x80\xaf",  // The same.
                             "\xf0\x80\x80\xaf",
                             "\xed\xa0\x80",  // Half a pair.
                             "\xf4\x90\x80\x80"};
  for (const std::string& text : bad) {
    EXPECT_FALSE(IsUtf8(text)) << testing::PrintToString(text);
  }
}

TEST(Utf8Test, CountsAsPagesDo) {
  EXPECT_EQ(CountUtf16(""), 0u);
  EXPECT_EQ(CountUtf16("abc"), 3u);
  EXPECT_EQ(CountUtf16("\u00e9\u20ac"), 2u);
  EXPECT_EQ(CountUtf16("\U0001F600!"), 3u);
}

TEST(IsCutCharacterTest, TellsAStartFromABadByte) {
  for (const char* start :
       {"\xC3", "\xE2", "\xE2\x82", "\xE0", "\xE0\xA4", "\xED", "\xF0",
        "\xF0\x9F", "\xF0\x9F\x98", "\xF4", "\xF4\x8F"}) {
    EXPECT_TRUE(IsCutCharacter(start));
  }
  for (const char* other : {"", "a", "\xFF", "\x80", "\xC3\xA9",
                            "\xC3"
                            "a",
                            "\xE0\x80", "\xED\xA0", "\xF5", "\xF4\x90"}) {
    EXPECT_FALSE(IsCutCharacter(other)) << testing::PrintToString(other);
  }
}

TEST(ValidUtf8SizeTest, StopsBeforeTheFirstBadCharacter) {
  EXPECT_EQ(ValidUtf8Size(""), 0u);
  EXPECT_EQ(ValidUtf8Size("caf\xc3\xa9"), 5u);
  EXPECT_EQ(ValidUtf8Size("caf\xc3"), 3u);
  EXPECT_EQ(ValidUtf8Size("a\xff"
                          "b"),
            1u);
}

}  // namespace
}  // namespace t1000
