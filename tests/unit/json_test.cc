// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/json.h"

#include <gtest/gtest.h>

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

TEST(ParseJsonTest, TakesOneValueOnly) {
  EXPECT_EQ(ParseJson("{\"a\": [1, null]}"), Json({{"a", {1, nullptr}}}));
  EXPECT_EQ(ParseJson("null"), Json());
  for (const char* wrong : {"", "{", "{} {}", "{'a':1}", "\"\xff\"", "// a"}) {
    EXPECT_FALSE(ParseJson(wrong)) << wrong;
  }
}

}  // namespace
}  // namespace t1000
