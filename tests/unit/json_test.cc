// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/json.h"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace t1000 {
namespace {

TEST(ToTextTest, ReplacesWhatIsNotUtf8) {
  EXPECT_EQ(ToText({{"title",
                     "a\xff"
                     "b"}}),
            "{\"title\":\"a\xef\xbf\xbd"
            "b\"}");
  EXPECT_EQ(ToText("caf\xc3\xa9"), "\"caf\xc3\xa9\"");
}

TEST(ParseJsonTest, RefusesNulBytesAndNumbersThatAreTooBig) {
  using std::string_view_literals::operator""sv;
  EXPECT_FALSE(ParseJson("{}\0{}"sv));
  EXPECT_FALSE(ParseJson("{}\0"sv));
  EXPECT_FALSE(ParseJson("1e1000"));
  EXPECT_EQ(ParseJson("\"\\u0000\""), Json(std::string(1, '\0')));
}

TEST(ParseJsonTest, RefusesWhatIsNestedTooDeeply) {
  const auto nested = [](size_t depth) {
    return std::string(depth, '[') + std::string(depth, ']');
  };
  EXPECT_TRUE(ParseJson(nested(kMostJsonDepth)));
  EXPECT_FALSE(ParseJson(nested(kMostJsonDepth + 1)));
  EXPECT_FALSE(ParseJson(nested(5'000'000)));
  // Neither what is in a text nor what comes after another counts.
  const std::string text = std::string(5000, '[') + "\\\"{\\\\";
  EXPECT_TRUE(ParseJson("[\"" + text + "\", {\"" + text + "\": [[]]}]"));
  std::string wide = "[[]";
  for (int i = 0; i < 5000; ++i) {
    wide += ",[{}]";
  }
  EXPECT_TRUE(ParseJson(wide + "]"));
}

TEST(ParseJsonTest, TakesOneValueOnly) {
  EXPECT_EQ(ParseJson("{\"a\": [1, null]}"), Json({{"a", {1, nullptr}}}));
  EXPECT_EQ(ParseJson("null"), Json());
  for (const char* wrong : {"", "{", "{} {}", "{'a':1}", "\"\xff\"", "// a"}) {
    EXPECT_FALSE(ParseJson(wrong)) << wrong;
  }
}

}  // namespace
}  // namespace t1000
