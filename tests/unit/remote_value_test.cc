// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/remote_value.h"

#include <gtest/gtest.h>

#include <string>

namespace t1000 {
namespace {

std::string Value(const char* json) {
  return DescribeRemote(Json::parse(json));
}
std::string Arguments(const char* json) {
  return DescribeArguments(Json::parse(json));
}

TEST(RemoteValueTest, DescribesPlainValues) {
  EXPECT_EQ(Value(R"js({"type":"string","value":"a \"b\""})js"), "a \"b\"");
  EXPECT_EQ(Value(R"js({"type":"number","value":1.5,"description":"1.5"})js"),
            "1.5");
  EXPECT_EQ(Value(R"js({"type":"number","unserializableValue":"-0"})js"), "-0");
  EXPECT_EQ(Value(R"js({"type":"object","subtype":"null","value":null})js"),
            "null");
  EXPECT_EQ(Value(R"js({"type":"undefined"})js"), "undefined");
  EXPECT_EQ(Value("5"), "");
}

TEST(RemoteValueTest, DescribesObjectsWithTheirFirstProperties) {
  EXPECT_EQ(Value(R"js({"type":"object","description":"Object","preview":{
        "description":"Object","overflow":true,"properties":[
        {"name":"a","type":"number","value":"1"},
        {"name":"b","type":"string","value":"x"},
        {"name":"c","type":"function","value":""},
        {"name":"d","type":"object","value":"Shop"}]}})js"),
            "{a: 1, b: \"x\", c: function, d: Shop, ...}");
  EXPECT_EQ(Value(R"js({"type":"object","subtype":"array","preview":{
        "subtype":"array","description":"Array(2)","properties":[
        {"name":"0","type":"number","value":"1"},
        {"name":"1","type":"undefined","value":"undefined"}]}})js"),
            "[1, undefined]");
  EXPECT_EQ(Value(R"js({"type":"object","subtype":"map","preview":{
        "subtype":"map","description":"Map(1)","properties":[],"entries":[
        {"key":{"type":"string","description":"a"},
         "value":{"type":"number","description":"1"}}]}})js"),
            "Map(1) {\"a\" => 1}");
  EXPECT_EQ(Value(R"js({"type":"object","subtype":"set","preview":{
        "subtype":"set","description":"Set(2)","properties":[],"entries":[
        {"value":{"type":"object","description":"Object","properties":[
            {"name":"n","type":"number","value":"1"}]}},
        {"value":{"type":"object","subtype":"null","description":"null"}}
        ]}})js"),
            "Set(2) {{n: 1}, null}");
  // The description of an error has its text.
  EXPECT_EQ(Value(R"js({"type":"object","subtype":"error",
        "description":"Error: no\n    at x","preview":{"properties":[]}})js"),
            "Error: no\n    at x");
}

TEST(RemoteValueTest, PutsArgumentsTogether) {
  EXPECT_EQ(Arguments("[]"), "");
  EXPECT_EQ(Arguments(R"js([{"type":"string","value":"a"},
                          {"type":"number","value":2}])js"),
            "a 2");
  EXPECT_EQ(
      Arguments(R"js([{"type":"string","value":"%c%s has %d of 100%%, %s"},
                          {"type":"string","value":"color:red"},
                          {"type":"string","value":"Ann"},
                          {"type":"number","value":3}])js"),
      "Ann has 3 of 100%, %s");
  EXPECT_EQ(Arguments(R"js([{"type":"string","value":"100%s"}])js"), "100%s");
}

TEST(RemoteValueTest, ATextThatIsPutInMayHavePlacesItself) {
  EXPECT_EQ(Arguments(R"js([{"type":"string","value":"%s"},
      {"type":"string","value":"%s"}, {"type":"string","value":"ok"}])js"),
            "ok");
  EXPECT_EQ(Arguments(R"js([{"type":"string","value":"<%s> %d"},
      {"type":"string","value":"a %d b %s"}, {"type":"number","value":1},
      {"type":"string","value":"c"}, {"type":"number","value":2}])js"),
            "<a 1 b c> 2");
  EXPECT_EQ(Arguments(R"js([{"type":"string","value":"%s"},
      {"type":"string","value":"%s %d"}])js"),
            "%s %d")
      << "there is nothing left for them";
}

TEST(RemoteValueTest, TurnsArgumentsIntoNumbers) {
  const auto format = [](const std::string& kind, const Json& argument) {
    return DescribeArguments(
        {{{"type", "string"}, {"value", "%" + kind}}, argument});
  };
  const auto number = [](double value) {
    return Json({{"type", "number"}, {"value", value}});
  };
  const auto text = [](const char* value) {
    return Json({{"type", "string"}, {"value", value}});
  };
  EXPECT_EQ(format("i", number(1.9)), "1");
  EXPECT_EQ(format("d", number(-1.9)), "-1");
  EXPECT_EQ(format("d", text("42px")), "42");
  EXPECT_EQ(format("d", text("no")), "NaN");
  EXPECT_EQ(format("f", text("12.5ms")), "12.5");
  EXPECT_EQ(format("f", number(3)), "3");
  EXPECT_EQ(format("f", {{"type", "undefined"}}), "NaN");
  EXPECT_EQ(format("s", number(1.9)), "1.9");
  const Json infinity = {{"type", "number"},
                         {"unserializableValue", "Infinity"}};
  EXPECT_EQ(format("f", infinity), "Infinity");
  EXPECT_EQ(format("f", text("-Infinity!")), "-Infinity");
  EXPECT_EQ(format("d", infinity), "NaN");
  EXPECT_EQ(format("f", text("\r +2.5")), "2.5");
  EXPECT_EQ(format("d", text("+7")), "7");
  EXPECT_EQ(format("f", text("+-7")), "NaN");
  EXPECT_EQ(format("f", text("inf")), "NaN");
  EXPECT_EQ(format("f", text("nan")), "NaN");
  EXPECT_EQ(format("f", text(".5")), "0.5");
  EXPECT_EQ(format("d", text("1e3")), "1") << "parseInt() knows no exponents";
  EXPECT_EQ(format("f", text("1e3")), "1000");
}

}  // namespace
}  // namespace t1000
