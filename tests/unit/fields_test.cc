// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/fields.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>

namespace t1000 {
namespace {

TEST(FieldsTest, ReadsWhatIsThere) {
  const Json message = Json::parse(R"({"text": "a", "flag": true, "number": 1.5,
      "whole": 7, "list": [1], "object": {"inner": {"text": "b"}}})");
  EXPECT_EQ(TextOf(message, "text"), "a");
  EXPECT_TRUE(FlagOf(message, "flag"));
  EXPECT_EQ(NumberOf(message, "number"), 1.5);
  EXPECT_EQ(IntOf(message, "whole"), 7);
  EXPECT_EQ(IntOf(message, "number"), 1);
  EXPECT_EQ(CountOf(message, "whole"), 7u);
  EXPECT_EQ(ListOf(message, "list").size(), 1u);
  EXPECT_EQ(ObjectOf(message, "object").size(), 1u);
  EXPECT_EQ(AsText(Inside(message, {"object", "inner", "text"})), "b");
  EXPECT_TRUE(Inside(message, {"object", "other", "text"}).is_null());
  EXPECT_TRUE(Inside(message, {"text", "inner"}).is_null());
}

TEST(FieldsTest, AnythingElseIsEmpty) {
  for (const Json& other : {Json(), Json(true), Json(5), Json("x"),
                            Json::array({1}), Json::object({{"b", 1}})}) {
    const Json message = {{"a", other}};
    EXPECT_EQ(TextOf(message, "a"), other.is_string() ? "x" : "");
    EXPECT_EQ(FlagOf(message, "a"), other.is_boolean());
    EXPECT_EQ(NumberOf(message, "a"), other.is_number() ? 5 : 0);
    EXPECT_EQ(IntOf(message, "a"), other.is_number() ? 5 : 0);
    EXPECT_TRUE(ObjectOf(message, "a").is_object());
    EXPECT_TRUE(ListOf(message, "a").is_array());
    EXPECT_EQ(TextOf(other, "a"), "");
    EXPECT_TRUE(ListOf(other, "a").empty());
  }
}

TEST(FieldsTest, NumbersMayBeAsLargeAsTheyLike) {
  EXPECT_EQ(AsInt(std::numeric_limits<int>::max()),
            std::numeric_limits<int>::max());
  EXPECT_EQ(AsInt(std::numeric_limits<int>::min()),
            std::numeric_limits<int>::min());
  EXPECT_EQ(AsInt(2147483648), 0);
  EXPECT_EQ(AsInt(1e300), 0);
  EXPECT_EQ(AsInt(-1e300), 0);
  EXPECT_EQ(AsCount(-1), 0u);
  EXPECT_EQ(AsCount(1e300), uint64_t{1} << 53);
  EXPECT_EQ(AsCount(std::numeric_limits<uint64_t>::max()), uint64_t{1} << 53);
}

}  // namespace
}  // namespace t1000
