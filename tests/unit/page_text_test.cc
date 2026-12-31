// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/text.h"

#include <gtest/gtest.h>

namespace t1000 {
namespace {

TEST(PageTextTest, CountsCharactersNotBytes) {
  EXPECT_EQ(CountCharacters(""), 0u);
  EXPECT_EQ(CountCharacters("a\u05d0\u4e2d\U0001f600"), 4u);
}

TEST(PageTextTest, CutsBetweenCharacters) {
  EXPECT_EQ(FirstCharacters("a\u05d0b", 0), "");
  EXPECT_EQ(FirstCharacters("a\u05d0b", 1), "a");
  EXPECT_EQ(FirstCharacters("a\u05d0b", 2), "a\u05d0");
  EXPECT_EQ(FirstCharacters("a\u05d0b", 9), "a\u05d0b");
}

TEST(PageTextTest, SqueezesWhiteSpace) {
  EXPECT_EQ(Squeeze(""), "");
  EXPECT_EQ(Squeeze(" \n\t "), "");
  EXPECT_EQ(Squeeze("  a \r\n b\u00a0\u2028c\x01"
                    "d "),
            "a b c d");
  EXPECT_EQ(Squeeze("\u05e9\u05dc\u05d5\u05dd \u05e2\u05d5\u05dc\u05dd"),
            "\u05e9\u05dc\u05d5\u05dd \u05e2\u05d5\u05dc\u05dd");
}

TEST(PageTextTest, QuotesOnOneLine) {
  EXPECT_EQ(Quote("a \"b\" \\ c"), R"("a \"b\" \\ c")");
  EXPECT_EQ(Quote("one\ntwo\tx"), R"("one\ntwo x")");
  EXPECT_EQ(Quote("a  b"), R"("a  b")") << "the text itself stays as it is";
}

TEST(PageTextTest, FindsWholeWords) {
  EXPECT_TRUE(HasWords("Save the file", "Save"));
  EXPECT_TRUE(HasWords("Save the file", "the file"));
  EXPECT_TRUE(HasWords("Save", ""));
  EXPECT_FALSE(HasWords("Next", "x"));
  EXPECT_TRUE(HasWords("exit x", "x")) << "not the first place it is found in";
  EXPECT_FALSE(HasWords("Save", "Save all"));
  EXPECT_TRUE(HasWords("\u05e9\u05dc\u05d5\u05dd 3", "3"));
}

TEST(PageTextTest, FormatsNumbers) {
  EXPECT_EQ(FormatNumber(3), "3");
  EXPECT_EQ(FormatNumber(-0.5), "-0.5");
  EXPECT_EQ(FormatNumber(0.4000000059604645), "0.4");
}

TEST(PageTextTest, FindsWhatTellsBestWhereALinkLeads) {
  EXPECT_EQ(EndOfAddress("https://a.b/c/vote?id=1&goto=x/y"), "vote");
  EXPECT_EQ(EndOfAddress("https://a.b/wiki/File:K%C3%B6hler_1.jpg"),
            "File:K\u00f6hler_1.jpg");
  EXPECT_EQ(EndOfAddress("https://a.b/help/"), "help");
  EXPECT_EQ(EndOfAddress("https://a.b:80/?q=1"), "a.b:80");
  EXPECT_EQ(EndOfAddress("https://a.b/wiki/Tea#History"), "#History");
  EXPECT_EQ(EndOfAddress("https://a.b/wiki/Tea#"), "Tea");
  EXPECT_EQ(EndOfAddress("https://a.b/%FF%zz%4"), "%FF%zz%4") << "no text";
  EXPECT_EQ(EndOfAddress("https://a.b/%0Aa"), "a");
  EXPECT_EQ(EndOfAddress("javascript:void(0)"), "");
  EXPECT_EQ(EndOfAddress(""), "");
}

}  // namespace
}  // namespace t1000
